#include "bone/contract_view.h"

#include "bone/boundary.h"

#include "bone/contract_vacuity.h"

#include "bone/declaration_index.h"
#include "bone/parser.h"
#include "bone/token.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    /* Shown byte range end; tests end at their name. */
    size_t end;
    bool shown;
    bool scanned;
    /* A target whose body's references count too (--calls). */
    bool calls;
} BoneViewMark;

typedef struct {
    const BoneDeclarationIndex *index;
    BoneViewMark *marks;
    /* Type declarations and functions by name: a chained hash table whose
       chains run through next, ending in SIZE_MAX. */
    size_t *heads;
    size_t *next;
    size_t bucket_mask;
} BoneViewState;

static bool bone_view_is_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r';
}

static void bone_view_trim_end(BoneText *text) {
    while (text->length != 0
        && (bone_view_is_space(text->text[text->length - 1])
            || text->text[text->length - 1] == '\n')) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

static const BoneIndexDeclaration *bone_view_declaration(const BoneViewState *state, size_t index) {
    return &state->index->declarations[index];
}

static const BoneIndexFile *bone_view_file(const BoneViewState *state, size_t index) {
    return &state->index->files[state->index->declarations[index].file];
}

static const BoneSyntaxItem *bone_view_item(const BoneViewState *state, size_t index) {
    return bone_declaration_item(state->index, bone_view_declaration(state, index));
}

/* Returns the next declaration token outside every implementation body. */
static const BoneToken *bone_view_next_token(
    const BoneViewState *state,
    size_t declaration,
    size_t *index,
    bool *skipped_body
) {
    const BoneIndexFile *file = bone_view_file(state, declaration);
    size_t end = state->marks[declaration].end;
    *skipped_body = false;
    while (*index < file->tokens.count) {
        const BoneToken *token = &file->tokens.items[*index];
        if (token->kind == BONE_TOKEN_EOF || token->span.start >= end) return NULL;
        ++*index;
        if (bone_declaration_in_body(state->index, bone_view_declaration(state, declaration),
            token->span.start)) {
            *skipped_body = true;
            continue;
        }
        return token;
    }
    return NULL;
}

static bool bone_view_span_equal(
    const BoneSource *left_source,
    BoneSpan left,
    const BoneSource *right_source,
    BoneSpan right
) {
    size_t length = left.end - left.start;
    return length == right.end - right.start
        && memcmp(left_source->text + left.start, right_source->text + right.start, length) == 0;
}

static bool bone_view_is_type_declaration(const BoneSyntaxItem *item) {
    return item->kind == BONE_ITEM_RECORD || item->kind == BONE_ITEM_ENUM
        || item->kind == BONE_ITEM_TYPE || item->kind == BONE_ITEM_CAPABILITY
        || item->kind == BONE_ITEM_TRAIT;
}

static size_t bone_view_name_hash(const BoneSource *source, BoneSpan name) {
    uint64_t hash = 1469598103934665603u;
    for (size_t offset = name.start; offset < name.end; ++offset) {
        hash = (hash ^ (unsigned char)source->text[offset]) * 1099511628211u;
    }
    return (size_t)hash;
}

/* Indexes the declarations a name can show; false when out of memory. */
static bool bone_view_index_names(BoneViewState *state) {
    size_t count = state->index->declaration_count;
    size_t buckets = 1;
    while (buckets < count * 2) buckets *= 2;
    state->heads = malloc(buckets * sizeof(*state->heads));
    state->next = malloc((count == 0 ? 1 : count) * sizeof(*state->next));
    if (state->heads == NULL || state->next == NULL) return false;
    state->bucket_mask = buckets - 1;
    for (size_t bucket = 0; bucket < buckets; ++bucket) state->heads[bucket] = SIZE_MAX;
    for (size_t index = count; index-- > 0;) {
        const BoneSyntaxItem *item = bone_view_item(state, index);
        state->next[index] = SIZE_MAX;
        if (!bone_view_is_type_declaration(item) && item->kind != BONE_ITEM_FUNCTION) continue;
        size_t bucket = bone_view_name_hash(&bone_view_file(state, index)->source, item->name)
            & state->bucket_mask;
        state->next[index] = state->heads[bucket];
        state->heads[bucket] = index;
    }
    return true;
}

/*
 * Marks every type declaration named like the given span as shown, and every
 * function too when the name is called. Reports whether one was newly shown,
 * and through visible whether any such declaration exists that is shown (or
 * none exists, as for built-in types).
 */
static bool bone_view_show_named(
    BoneViewState *state,
    const BoneSource *source,
    BoneSpan name,
    bool call,
    bool mark,
    bool *visible
) {
    bool changed = false;
    bool found = false;
    bool shown = false;
    size_t bucket = bone_view_name_hash(source, name) & state->bucket_mask;
    for (size_t index = state->heads[bucket]; index != SIZE_MAX; index = state->next[index]) {
        const BoneSyntaxItem *item = bone_view_item(state, index);
        if (!(bone_view_is_type_declaration(item) || (call && item->kind == BONE_ITEM_FUNCTION))
            || !bone_view_span_equal(source, name,
                &bone_view_file(state, index)->source, item->name)) continue;
        found = true;
        if (mark && !state->marks[index].shown) {
            state->marks[index].shown = true;
            changed = true;
        }
        if (state->marks[index].shown) shown = true;
    }
    if (visible != NULL) *visible = !found || shown;
    return changed;
}

static bool bone_view_is_trivia(const BoneToken *token) {
    return token->kind == BONE_TOKEN_WHITESPACE || token->kind == BONE_TOKEN_NEWLINE
        || token->kind == BONE_TOKEN_LINE_COMMENT || token->kind == BONE_TOKEN_BLOCK_COMMENT;
}

/* True when the next token after position that is not trivia opens a call. */
static bool bone_view_called(const BoneTokens *tokens, size_t position) {
    while (++position < tokens->count && bone_view_is_trivia(&tokens->items[position])) {}
    return position < tokens->count && tokens->items[position].kind == BONE_TOKEN_LEFT_PAREN;
}

/* Shows what the declaration's shown text names; with calls, its bodies too. */
static bool bone_view_scan_references(BoneViewState *state, size_t declaration) {
    const BoneIndexFile *file = bone_view_file(state, declaration);
    const BoneIndexDeclaration *entry = bone_view_declaration(state, declaration);
    bool bodies = state->marks[declaration].calls;
    size_t end = bodies ? entry->end : state->marks[declaration].end;
    bool changed = false;
    for (size_t position = bone_declaration_token_at(&file->tokens, entry->start);
         position < file->tokens.count; ++position) {
        const BoneToken *token = &file->tokens.items[position];
        if (token->kind == BONE_TOKEN_EOF || token->span.start >= end) break;
        if (token->kind != BONE_TOKEN_IDENTIFIER
            || (!bodies && bone_declaration_in_body(state->index, entry, token->span.start))) {
            continue;
        }
        if (bone_view_show_named(state, &file->source, token->span,
            bone_view_called(&file->tokens, position), true, NULL)) changed = true;
    }
    return changed;
}

/* Last component of a path type's name, which is how declarations are named. */
static BoneSpan bone_view_type_name(const BoneIndexFile *file, BoneTypeId type) {
    if (type == BONE_AST_NONE || type >= file->tree.type_count
        || file->tree.types[type].kind != BONE_SYNTAX_TYPE_PATH) {
        return (BoneSpan){0};
    }
    BoneSpan name = file->tree.types[type].name;
    for (size_t cursor = name.end; cursor > name.start; --cursor) {
        if (file->source.text[cursor - 1] == '.') {
            name.start = cursor;
            break;
        }
    }
    return name;
}

static bool bone_view_implementation_visible(BoneViewState *state, size_t declaration) {
    const BoneIndexFile *file = bone_view_file(state, declaration);
    const BoneSyntaxItem *item = bone_view_item(state, declaration);
    bool trait_visible;
    bool target_visible;
    (void)bone_view_show_named(state, &file->source, item->trait_name, false, false,
        &trait_visible);
    BoneSpan target = bone_view_type_name(file, item->implementation_type);
    (void)bone_view_show_named(state, &file->source, target, false, false, &target_visible);
    return trait_visible && target_visible;
}

/* Starts from the targets; false with view->unresolved set when one is not
   exactly one declaration. */
static bool bone_view_select_targets(BoneViewState *state,
    const BoneContractViewOptions *options, BoneContractView *view) {
    BoneText message = {0};
    for (size_t position = 0; position < options->target_count; ++position) {
        size_t matches[16];
        size_t capacity = sizeof(matches) / sizeof(matches[0]);
        const char *target = options->targets[position];
        size_t count = bone_declaration_resolve(state->index, target, matches, capacity);
        if (count == 1) {
            state->marks[matches[0]].shown = true;
            if (options->calls) state->marks[matches[0]].calls = true;
        } else {
            bone_declaration_append_unresolved(&message, state->index, target, matches,
                count, capacity);
        }
    }
    if (message.length == 0 && !message.failed) return true;
    if (bone_text_finish(&message)) view->unresolved = message.text;
    else bone_text_free(&message);
    return false;
}

static void bone_view_select(BoneViewState *state, const BoneContractViewOptions *options) {
    size_t count = state->index->declaration_count;
    if (options->target_count == 0) {
        for (size_t index = 0; index < count; ++index) {
            state->marks[index].shown = options->all || bone_view_item(state, index)->is_public;
        }
        if (options->all) return;
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t index = 0; index < count; ++index) {
            if (!state->marks[index].shown || state->marks[index].scanned) continue;
            state->marks[index].scanned = true;
            if (bone_view_scan_references(state, index)) changed = true;
        }
        for (size_t index = 0; index < count; ++index) {
            if (state->marks[index].shown
                || bone_view_item(state, index)->kind != BONE_ITEM_IMPLEMENTATION
                || !bone_view_implementation_visible(state, index)) continue;
            state->marks[index].shown = true;
            changed = true;
        }
    }
}

static bool bone_view_line_is_blank(const BoneText *text) {
    for (size_t cursor = text->length; cursor > 0; --cursor) {
        char byte = text->text[cursor - 1];
        if (byte == '\n') return true;
        if (!bone_view_is_space(byte)) return false;
    }
    return true;
}

static void bone_view_drop_line_indent(BoneText *text) {
    while (text->length != 0 && bone_view_is_space(text->text[text->length - 1])) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

/* Emits the declaration's kept tokens: no bodies and no ordinary comments. */
static void bone_view_emit_raw(const BoneViewState *state, size_t declaration, BoneText *raw) {
    const BoneIndexFile *file = bone_view_file(state, declaration);
    size_t index = bone_declaration_token_at(&file->tokens,
        bone_view_declaration(state, declaration)->start);
    bool skipped;
    bool drop_line_end = false;
    const BoneToken *token;
    while ((token = bone_view_next_token(state, declaration, &index, &skipped)) != NULL) {
        if (skipped) bone_view_trim_end(raw);
        if (drop_line_end) {
            if (token->kind == BONE_TOKEN_WHITESPACE) continue;
            drop_line_end = false;
            if (token->kind == BONE_TOKEN_NEWLINE) continue;
        }
        if ((token->kind == BONE_TOKEN_LINE_COMMENT || token->kind == BONE_TOKEN_BLOCK_COMMENT)
            && !bone_declaration_is_doc_comment(&file->source, *token)) {
            if (bone_view_line_is_blank(raw)) {
                bone_view_drop_line_indent(raw);
                drop_line_end = true;
            }
            continue;
        }
        if (token->kind == BONE_TOKEN_NEWLINE) {
            bone_text_append(raw, "\n", 1);
        } else {
            bone_text_append(raw, file->source.text + token->span.start,
                token->span.end - token->span.start);
        }
    }
}

/* Appends text with trailing spaces removed and blank-line runs collapsed. */
static void bone_view_append_normalized(BoneText *view, const BoneText *raw) {
    size_t cursor = 0;
    bool started = false;
    bool pending_blank = false;
    while (cursor < raw->length) {
        size_t end = cursor;
        while (end < raw->length && raw->text[end] != '\n') ++end;
        size_t trimmed = end;
        while (trimmed > cursor && bone_view_is_space(raw->text[trimmed - 1])) --trimmed;
        if (trimmed == cursor) {
            if (started) pending_blank = true;
        } else {
            if (pending_blank) bone_text_append(view, "\n", 1);
            pending_blank = false;
            started = true;
            bone_text_append(view, raw->text + cursor, trimmed - cursor);
            bone_text_append(view, "\n", 1);
        }
        cursor = end < raw->length ? end + 1 : end;
    }
}

static bool bone_view_has_clauses(const BoneSyntaxItem *item) {
    return item->first_contract != BONE_AST_NONE;
}

static void bone_view_count_function(BoneContractView *view, const BoneSyntaxTree *tree,
    const BoneSyntaxItem *item) {
    if (item->kind != BONE_ITEM_FUNCTION || !item->is_public) return;
    ++view->public_functions;
    bool requires = false;
    bool ensures = false;
    bool fails = false;
    size_t steps = 0;
    for (BoneContractClauseId clause = item->first_contract;
         clause != BONE_AST_NONE && clause < tree->contract_clause_count
             && steps++ < tree->contract_clause_count;
         clause = tree->contract_clauses[clause].next) {
        BoneContractClauseKind kind = tree->contract_clauses[clause].kind;
        if (kind == BONE_CONTRACT_REQUIRES) requires = true;
        else if (kind == BONE_CONTRACT_FAILS) fails = true;
        else if (kind == BONE_CONTRACT_ENSURES) ensures = true;
    }
    if (requires) ++view->public_functions_with_requires;
    if (ensures) ++view->public_functions_with_ensures;
    if (fails) ++view->public_functions_with_fails;
}

static bool bone_view_assemble(const BoneViewState *state,
    const BoneContractViewOptions *options, BoneContractView *view) {
    BoneText out = {0};
    BoneText raw = {0};
    BoneText lacking = {0};
    BoneText vacuous = {0};
    size_t next = 0;
    const BoneDeclarationIndex *index = state->index;
    BoneVacuityTypes types = {0};
    bool indexed = bone_contract_vacuity_types_index(index, &types);
    for (size_t file_index = 0; file_index < index->file_count; ++file_index) {
        const BoneIndexFile *file = &index->files[file_index];
        bool module_written = false;
        for (; next < index->declaration_count
            && index->declarations[next].file == file_index; ++next) {
            bone_view_count_function(view, &file->tree, bone_view_item(state, next));
            if (!state->marks[next].shown) continue;
            if (bone_contract_lacks_postcondition(index, &index->declarations[next])) {
                bone_text_append_string(&lacking, lacking.length == 0
                    ? "contracts: no postcondition: " : ", ");
                bone_declaration_append_path(&lacking, &index->declarations[next]);
            }
            if (indexed) {
                bone_contract_vacuity_append(&vacuous, index, &index->declarations[next],
                    &types);
            }
            if (!module_written) {
                if (out.length != 0) bone_text_append(&out, "\n", 1);
                bone_text_append_string(&out, "module ");
                BoneSpan name = file->tree.module_name;
                bone_text_append(&out, file->source.text + name.start, name.end - name.start);
                bone_text_append(&out, "\n", 1);
                module_written = true;
            }
            raw.length = 0;
            bone_view_emit_raw(state, next, &raw);
            bone_text_append(&out, "\n", 1);
            if (options->headers) {
                bone_declaration_append_header(&out, &index->declarations[next]);
            }
            const char *line = options->note == NULL ? NULL
                : options->note(options->context, &index->declarations[next],
                bone_view_has_clauses(bone_view_item(state, next)));
            if (line != NULL) {
                bone_text_append_string(&out, "// ");
                bone_text_append_string(&out, line);
                bone_text_append(&out, "\n", 1);
            }
            bone_view_append_normalized(&out, &raw);
        }
    }
    if (lacking.length != 0) bone_text_append(&lacking, "\n", 1);
    bone_text_append(&lacking, vacuous.text, vacuous.length);
    bool complete = indexed && !raw.failed && !vacuous.failed && bone_text_finish(&lacking)
        && bone_text_finish(&out);
    bone_text_free(&raw);
    bone_text_free(&vacuous);
    bone_contract_vacuity_types_free(&types);
    if (!complete) {
        bone_text_free(&lacking);
        bone_text_free(&out);
        return false;
    }
    view->findings = lacking.text;
    view->text = out.text;
    view->length = out.length;
    view->capacity = out.capacity;
    return true;
}

void bone_contract_view_init(BoneContractView *view) {
    memset(view, 0, sizeof(*view));
}

void bone_contract_view_free(BoneContractView *view) {
    free(view->text);
    free(view->findings);
    free(view->unresolved);
    bone_contract_view_init(view);
}

/* The root manifest's boundary lines, as comments before the view. */
static bool bone_view_boundary_header(const BonePackage *package, BoneContractView *view) {
    if (package->package_count == 0 || package->packages[0].boundary_count == 0) return true;
    const BonePackageUnit *root = &package->packages[0];
    BoneText header = {0};
    for (size_t index = 0; index < root->boundary_count; ++index) {
        char *line = bone_boundary_line_text(root, &root->boundaries[index]);
        if (line == NULL) {
            bone_text_free(&header);
            return false;
        }
        bone_text_appendf(&header, "// %s\n", line);
        free(line);
    }
    bone_text_append_string(&header, "\n");
    if (view->length != 0) bone_text_append(&header, view->text, view->length);
    if (!bone_text_finish(&header)) {
        bone_text_free(&header);
        return false;
    }
    free(view->text);
    view->text = header.text;
    view->length = header.length;
    view->capacity = header.length + 1;
    return true;
}

bool bone_contract_view_render(
    const BoneDeclarationIndex *index,
    const BonePackage *package,
    const BoneContractViewOptions *options,
    BoneContractView *view
) {
    if (index == NULL || package == NULL || options == NULL || view == NULL) return false;
    bone_contract_view_free(view);
    for (size_t position = 0; position < package->file_count; ++position) {
        view->source_bytes += package->files[position].source.length;
    }
    BoneViewState state = {.index = index};
    bool complete = true;
    if (index->declaration_count != 0) {
        state.marks = calloc(index->declaration_count, sizeof(*state.marks));
        complete = state.marks != NULL;
    }
    complete = complete && bone_view_index_names(&state);
    for (size_t position = 0; complete && position < index->declaration_count; ++position) {
        const BoneIndexDeclaration *declaration = &index->declarations[position];
        const BoneSyntaxItem *item = bone_declaration_item(index, declaration);
        state.marks[position].end = item->kind == BONE_ITEM_TEST
            ? item->name.end : declaration->end;
    }
    if (complete && bone_view_select_targets(&state, options, view)) {
        bone_view_select(&state, options);
        complete = bone_view_assemble(&state, options, view)
            && bone_view_boundary_header(package, view);
    } else if (complete) {
        complete = view->unresolved != NULL;
    }
    free(state.marks);
    free(state.heads);
    free(state.next);
    if (!complete) bone_contract_view_free(view);
    return complete;
}
