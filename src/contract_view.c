#include "sol/contract_view.h"

#include "sol/diagnostic.h"
#include "sol/formatter.h"
#include "sol/lexer.h"
#include "sol/parser.h"
#include "sol/token.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *text;
    size_t length;
    size_t capacity;
    bool failed;
} SolViewText;

/* One package file, reparsed from its canonically formatted text. */
typedef struct {
    SolSource source;
    bool source_live;
    SolTokens tokens;
    SolSyntaxTree tree;
} SolViewFile;

typedef struct {
    size_t file;
    size_t item;
    /* Shown byte range in the file's view source, including leading `///` lines. */
    size_t start;
    size_t end;
    /* Implementation bodies inside the range, as indexes into the hole array. */
    size_t first_hole;
    size_t hole_count;
    bool shown;
    bool scanned;
} SolViewDeclaration;

typedef struct {
    SolViewFile *files;
    size_t file_count;
    SolViewDeclaration *declarations;
    size_t declaration_count;
    SolSpan *holes;
    size_t hole_count;
    size_t hole_capacity;
} SolViewState;

typedef enum {
    SOL_VIEW_PARSE_OK,
    SOL_VIEW_PARSE_REJECTED,
    SOL_VIEW_PARSE_NO_MEMORY,
} SolViewParseResult;

static bool sol_view_reserve(SolViewText *text, size_t additional) {
    if (text->failed) return false;
    if (additional > SIZE_MAX - text->length - 1) {
        text->failed = true;
        return false;
    }
    size_t required = text->length + additional + 1;
    if (required <= text->capacity) return true;
    size_t capacity = text->capacity == 0 ? 256 : text->capacity;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    char *grown = realloc(text->text, capacity);
    if (grown == NULL) {
        text->failed = true;
        return false;
    }
    text->text = grown;
    text->capacity = capacity;
    return true;
}

static void sol_view_append(SolViewText *text, const char *bytes, size_t length) {
    if (!sol_view_reserve(text, length)) return;
    if (length != 0) memcpy(text->text + text->length, bytes, length);
    text->length += length;
    text->text[text->length] = '\0';
}

static void sol_view_append_string(SolViewText *text, const char *string) {
    sol_view_append(text, string, strlen(string));
}

static bool sol_view_is_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r';
}

static void sol_view_trim_end(SolViewText *text) {
    while (text->length != 0
        && (sol_view_is_space(text->text[text->length - 1])
            || text->text[text->length - 1] == '\n')) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

static void sol_view_file_init(SolViewFile *file) {
    memset(file, 0, sizeof(*file));
    sol_tokens_init(&file->tokens);
    sol_syntax_tree_init(&file->tree);
}

static void sol_view_file_free(SolViewFile *file) {
    if (file->source_live) sol_source_free(&file->source);
    sol_tokens_free(&file->tokens);
    sol_syntax_tree_free(&file->tree);
    sol_view_file_init(file);
}

static SolViewParseResult sol_view_file_parse(
    SolViewFile *file,
    const char *path,
    const char *text
) {
    sol_view_file_free(file);
    if (!sol_source_from_text(&file->source, path, text)) {
        return SOL_VIEW_PARSE_NO_MEMORY;
    }
    file->source_live = true;
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    SolViewParseResult result = SOL_VIEW_PARSE_OK;
    bool lexed = sol_lex(&file->source, &file->tokens, &diagnostics);
    if (diagnostics.allocation_failed) {
        result = SOL_VIEW_PARSE_NO_MEMORY;
    } else if (sol_diagnostics_has_errors(&diagnostics)) {
        result = SOL_VIEW_PARSE_REJECTED;
    } else if (!lexed) {
        result = SOL_VIEW_PARSE_NO_MEMORY;
    } else if (!sol_parse(&file->source, &file->tokens, &file->tree, &diagnostics)) {
        result = SOL_VIEW_PARSE_NO_MEMORY;
    } else if (sol_diagnostics_has_errors(&diagnostics)) {
        result = SOL_VIEW_PARSE_REJECTED;
    }
    sol_diagnostics_free(&diagnostics);
    return result;
}

/* Prefers the canonical formatter layout and falls back to the author's text. */
static bool sol_view_file_load(SolViewFile *file, const SolSource *original) {
    SolFormatted formatted;
    SolDiagnostics diagnostics;
    sol_formatted_init(&formatted);
    sol_diagnostics_init(&diagnostics);
    bool formatted_ok = sol_format_source(original, &formatted, &diagnostics);
    bool out_of_memory = diagnostics.allocation_failed
        || (!formatted_ok && diagnostics.count == 0);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "SOL-INTERNAL-001") == 0) {
            out_of_memory = true;
        }
    }
    sol_diagnostics_free(&diagnostics);
    if (out_of_memory) {
        sol_formatted_free(&formatted);
        return false;
    }
    if (formatted_ok) {
        SolViewParseResult result = sol_view_file_parse(file, original->path, formatted.text);
        sol_formatted_free(&formatted);
        if (result == SOL_VIEW_PARSE_OK) return true;
        if (result == SOL_VIEW_PARSE_NO_MEMORY) return false;
    }
    sol_formatted_free(&formatted);
    /* The package compiled, so its own text parses; anything else is exhaustion. */
    return sol_view_file_parse(file, original->path, original->text) == SOL_VIEW_PARSE_OK;
}

/* Index of the first token that starts at or after offset. */
static size_t sol_view_token_at(const SolTokens *tokens, size_t offset) {
    size_t low = 0;
    size_t high = tokens->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (tokens->items[middle].span.start < offset) low = middle + 1;
        else high = middle;
    }
    return low;
}

static bool sol_view_is_doc_comment(const SolSource *source, SolToken token) {
    return token.kind == SOL_TOKEN_LINE_COMMENT
        && token.span.end - token.span.start >= 3
        && memcmp(source->text + token.span.start, "///", 3) == 0;
}

/* Extends a declaration start over the `///` lines directly above it. */
static size_t sol_view_doc_start(const SolViewFile *file, size_t start) {
    const SolToken *tokens = file->tokens.items;
    size_t index = sol_view_token_at(&file->tokens, start);
    size_t result = start;
    while (index > 0) {
        size_t cursor = index;
        while (cursor > 0 && tokens[cursor - 1].kind == SOL_TOKEN_WHITESPACE) --cursor;
        if (cursor == 0 || tokens[cursor - 1].kind != SOL_TOKEN_NEWLINE) break;
        --cursor;
        while (cursor > 0 && tokens[cursor - 1].kind == SOL_TOKEN_WHITESPACE) --cursor;
        if (cursor == 0 || !sol_view_is_doc_comment(&file->source, tokens[cursor - 1])) break;
        --cursor;
        size_t before = cursor;
        while (before > 0 && tokens[before - 1].kind == SOL_TOKEN_WHITESPACE) --before;
        if (before > 0 && tokens[before - 1].kind != SOL_TOKEN_NEWLINE) break;
        result = tokens[cursor].span.start;
        index = cursor;
    }
    return result;
}

static bool sol_view_add_hole(SolViewState *state, SolSpan hole) {
    if (state->hole_count == state->hole_capacity) {
        size_t capacity = state->hole_capacity == 0 ? 16 : state->hole_capacity;
        if (capacity > SIZE_MAX / 2 / sizeof(*state->holes)) return false;
        capacity *= 2;
        SolSpan *grown = realloc(state->holes, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        state->holes = grown;
        state->hole_capacity = capacity;
    }
    state->holes[state->hole_count++] = hole;
    return true;
}

static bool sol_view_add_body(SolViewState *state, const SolSyntaxTree *tree, SolExprId body) {
    if (body == SOL_AST_NONE || body >= tree->expression_count) return true;
    return sol_view_add_hole(state, tree->expressions[body].span);
}

static bool sol_view_collect(SolViewState *state, size_t file_index) {
    const SolViewFile *file = &state->files[file_index];
    const SolSyntaxTree *tree = &file->tree;
    for (size_t item_index = 0; item_index < tree->item_count; ++item_index) {
        const SolSyntaxItem *item = &tree->items[item_index];
        SolViewDeclaration *declaration = &state->declarations[state->declaration_count++];
        *declaration = (SolViewDeclaration){
            .file = file_index,
            .item = item_index,
            .start = sol_view_doc_start(file, item->span.start),
            .end = item->kind == SOL_ITEM_TEST ? item->name.end : item->span.end,
            .first_hole = state->hole_count,
        };
        if (item->kind == SOL_ITEM_FUNCTION) {
            if (!sol_view_add_body(state, tree, item->body)) return false;
        } else if (item->kind == SOL_ITEM_CAPABILITY) {
            size_t steps = 0;
            for (SolCapabilityMemberId member = item->first_member;
                 member != SOL_AST_NONE && member < tree->capability_member_count
                     && steps++ < tree->capability_member_count;
                 member = tree->capability_members[member].next) {
                if (!sol_view_add_body(state, tree, tree->capability_members[member].body)) {
                    return false;
                }
            }
        } else if (item->kind == SOL_ITEM_TRAIT || item->kind == SOL_ITEM_IMPLEMENTATION) {
            size_t steps = 0;
            for (SolTraitMethodId method = item->first_trait_method;
                 method != SOL_AST_NONE && method < tree->trait_method_count
                     && steps++ < tree->trait_method_count;
                 method = tree->trait_methods[method].next) {
                if (!sol_view_add_body(state, tree, tree->trait_methods[method].body)) {
                    return false;
                }
            }
        }
        declaration->hole_count = state->hole_count - declaration->first_hole;
    }
    return true;
}

/* Returns the next declaration token outside every implementation body. */
static const SolToken *sol_view_next_token(
    const SolViewState *state,
    const SolViewDeclaration *declaration,
    size_t *index,
    bool *skipped_body
) {
    const SolViewFile *file = &state->files[declaration->file];
    *skipped_body = false;
    while (*index < file->tokens.count) {
        const SolToken *token = &file->tokens.items[*index];
        if (token->kind == SOL_TOKEN_EOF || token->span.start >= declaration->end) return NULL;
        ++*index;
        bool inside = false;
        for (size_t hole = 0; hole < declaration->hole_count && !inside; ++hole) {
            SolSpan span = state->holes[declaration->first_hole + hole];
            inside = token->span.start >= span.start && token->span.start < span.end;
        }
        if (inside) {
            *skipped_body = true;
            continue;
        }
        return token;
    }
    return NULL;
}

static bool sol_view_span_equal(
    const SolSource *left_source,
    SolSpan left,
    const SolSource *right_source,
    SolSpan right
) {
    size_t length = left.end - left.start;
    return length == right.end - right.start
        && memcmp(left_source->text + left.start, right_source->text + right.start, length) == 0;
}

static bool sol_view_is_type_declaration(const SolSyntaxItem *item) {
    return item->kind == SOL_ITEM_RECORD || item->kind == SOL_ITEM_ENUM
        || item->kind == SOL_ITEM_TYPE || item->kind == SOL_ITEM_CAPABILITY
        || item->kind == SOL_ITEM_TRAIT;
}

static const SolSyntaxItem *sol_view_item(
    const SolViewState *state,
    const SolViewDeclaration *declaration
) {
    return &state->files[declaration->file].tree.items[declaration->item];
}

/*
 * Marks every type declaration named like the given span as shown. Reports
 * whether one was newly shown, and through visible whether any such
 * declaration exists that is shown (or none exists, as for built-in types).
 */
static bool sol_view_show_named(
    SolViewState *state,
    const SolSource *source,
    SolSpan name,
    bool mark,
    bool *visible
) {
    bool changed = false;
    bool found = false;
    bool shown = false;
    for (size_t index = 0; index < state->declaration_count; ++index) {
        SolViewDeclaration *candidate = &state->declarations[index];
        const SolSyntaxItem *item = sol_view_item(state, candidate);
        if (!sol_view_is_type_declaration(item)
            || !sol_view_span_equal(source, name,
                &state->files[candidate->file].source, item->name)) continue;
        found = true;
        if (mark && !candidate->shown) {
            candidate->shown = true;
            changed = true;
        }
        if (candidate->shown) shown = true;
    }
    if (visible != NULL) *visible = !found || shown;
    return changed;
}

static bool sol_view_scan_references(SolViewState *state, SolViewDeclaration *declaration) {
    const SolViewFile *file = &state->files[declaration->file];
    size_t index = sol_view_token_at(&file->tokens, declaration->start);
    bool skipped;
    bool changed = false;
    const SolToken *token;
    while ((token = sol_view_next_token(state, declaration, &index, &skipped)) != NULL) {
        if (token->kind != SOL_TOKEN_IDENTIFIER) continue;
        if (sol_view_show_named(state, &file->source, token->span, true, NULL)) changed = true;
    }
    return changed;
}

/* Last component of a path type's name, which is how declarations are named. */
static SolSpan sol_view_type_name(const SolViewFile *file, SolTypeId type) {
    if (type == SOL_AST_NONE || type >= file->tree.type_count
        || file->tree.types[type].kind != SOL_SYNTAX_TYPE_PATH) {
        return (SolSpan){0};
    }
    SolSpan name = file->tree.types[type].name;
    for (size_t cursor = name.end; cursor > name.start; --cursor) {
        if (file->source.text[cursor - 1] == '.') {
            name.start = cursor;
            break;
        }
    }
    return name;
}

static bool sol_view_implementation_visible(
    SolViewState *state,
    const SolViewDeclaration *declaration
) {
    const SolViewFile *file = &state->files[declaration->file];
    const SolSyntaxItem *item = sol_view_item(state, declaration);
    bool trait_visible;
    bool target_visible;
    (void)sol_view_show_named(state, &file->source, item->trait_name, false, &trait_visible);
    SolSpan target = sol_view_type_name(file, item->implementation_type);
    (void)sol_view_show_named(state, &file->source, target, false, &target_visible);
    return trait_visible && target_visible;
}

static void sol_view_select(SolViewState *state, bool all) {
    for (size_t index = 0; index < state->declaration_count; ++index) {
        SolViewDeclaration *declaration = &state->declarations[index];
        declaration->shown = all || sol_view_item(state, declaration)->is_public;
    }
    if (all) return;
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t index = 0; index < state->declaration_count; ++index) {
            SolViewDeclaration *declaration = &state->declarations[index];
            if (!declaration->shown || declaration->scanned) continue;
            declaration->scanned = true;
            if (sol_view_scan_references(state, declaration)) changed = true;
        }
        for (size_t index = 0; index < state->declaration_count; ++index) {
            SolViewDeclaration *declaration = &state->declarations[index];
            if (declaration->shown
                || sol_view_item(state, declaration)->kind != SOL_ITEM_IMPLEMENTATION
                || !sol_view_implementation_visible(state, declaration)) continue;
            declaration->shown = true;
            changed = true;
        }
    }
}

static bool sol_view_line_is_blank(const SolViewText *text) {
    for (size_t cursor = text->length; cursor > 0; --cursor) {
        char byte = text->text[cursor - 1];
        if (byte == '\n') return true;
        if (!sol_view_is_space(byte)) return false;
    }
    return true;
}

static void sol_view_drop_line_indent(SolViewText *text) {
    while (text->length != 0 && sol_view_is_space(text->text[text->length - 1])) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

/* Emits the declaration's kept tokens: no bodies and no ordinary comments. */
static void sol_view_emit_raw(
    const SolViewState *state,
    const SolViewDeclaration *declaration,
    SolViewText *raw
) {
    const SolViewFile *file = &state->files[declaration->file];
    size_t index = sol_view_token_at(&file->tokens, declaration->start);
    bool skipped;
    bool drop_line_end = false;
    const SolToken *token;
    while ((token = sol_view_next_token(state, declaration, &index, &skipped)) != NULL) {
        if (skipped) sol_view_trim_end(raw);
        if (drop_line_end) {
            if (token->kind == SOL_TOKEN_WHITESPACE) continue;
            drop_line_end = false;
            if (token->kind == SOL_TOKEN_NEWLINE) continue;
        }
        if ((token->kind == SOL_TOKEN_LINE_COMMENT || token->kind == SOL_TOKEN_BLOCK_COMMENT)
            && !sol_view_is_doc_comment(&file->source, *token)) {
            if (sol_view_line_is_blank(raw)) {
                sol_view_drop_line_indent(raw);
                drop_line_end = true;
            }
            continue;
        }
        if (token->kind == SOL_TOKEN_NEWLINE) {
            sol_view_append(raw, "\n", 1);
        } else {
            sol_view_append(raw, file->source.text + token->span.start,
                token->span.end - token->span.start);
        }
    }
}

/* Appends text with trailing spaces removed and blank-line runs collapsed. */
static void sol_view_append_normalized(SolViewText *view, const SolViewText *raw) {
    size_t cursor = 0;
    bool started = false;
    bool pending_blank = false;
    while (cursor < raw->length) {
        size_t end = cursor;
        while (end < raw->length && raw->text[end] != '\n') ++end;
        size_t trimmed = end;
        while (trimmed > cursor && sol_view_is_space(raw->text[trimmed - 1])) --trimmed;
        if (trimmed == cursor) {
            if (started) pending_blank = true;
        } else {
            if (pending_blank) sol_view_append(view, "\n", 1);
            pending_blank = false;
            started = true;
            sol_view_append(view, raw->text + cursor, trimmed - cursor);
            sol_view_append(view, "\n", 1);
        }
        cursor = end < raw->length ? end + 1 : end;
    }
}

static void sol_view_count_function(SolContractView *view, const SolSyntaxTree *tree,
    const SolSyntaxItem *item) {
    if (item->kind != SOL_ITEM_FUNCTION || !item->is_public) return;
    ++view->public_functions;
    bool requires = false;
    bool ensures = false;
    size_t steps = 0;
    for (SolContractClauseId clause = item->first_contract;
         clause != SOL_AST_NONE && clause < tree->contract_clause_count
             && steps++ < tree->contract_clause_count;
         clause = tree->contract_clauses[clause].next) {
        if (tree->contract_clauses[clause].kind == SOL_CONTRACT_REQUIRES) requires = true;
        else ensures = true;
    }
    if (requires) ++view->public_functions_with_requires;
    if (ensures) ++view->public_functions_with_ensures;
}

static bool sol_view_assemble(
    const SolViewState *state,
    SolContractView *view
) {
    SolViewText out = {0};
    SolViewText raw = {0};
    size_t next = 0;
    for (size_t file_index = 0; file_index < state->file_count; ++file_index) {
        const SolViewFile *file = &state->files[file_index];
        bool module_written = false;
        for (; next < state->declaration_count
            && state->declarations[next].file == file_index; ++next) {
            const SolViewDeclaration *declaration = &state->declarations[next];
            sol_view_count_function(view, &file->tree, sol_view_item(state, declaration));
            if (!declaration->shown) continue;
            if (!module_written) {
                if (out.length != 0) sol_view_append(&out, "\n", 1);
                sol_view_append_string(&out, "module ");
                SolSpan name = file->tree.module_name;
                sol_view_append(&out, file->source.text + name.start, name.end - name.start);
                sol_view_append(&out, "\n", 1);
                module_written = true;
            }
            raw.length = 0;
            sol_view_emit_raw(state, declaration, &raw);
            sol_view_append(&out, "\n", 1);
            sol_view_append_normalized(&out, &raw);
        }
    }
    bool complete = !out.failed && !raw.failed;
    free(raw.text);
    if (!complete) {
        free(out.text);
        return false;
    }
    if (out.text == NULL) {
        out.text = malloc(1);
        if (out.text == NULL) return false;
        out.text[0] = '\0';
        out.capacity = 1;
    }
    view->text = out.text;
    view->length = out.length;
    view->capacity = out.capacity;
    return true;
}

void sol_contract_view_init(SolContractView *view) {
    memset(view, 0, sizeof(*view));
}

void sol_contract_view_free(SolContractView *view) {
    free(view->text);
    sol_contract_view_init(view);
}

bool sol_contract_view_render(
    const SolPackage *package,
    bool all,
    SolContractView *view
) {
    if (package == NULL || view == NULL) return false;
    sol_contract_view_free(view);
    SolViewState state = {0};
    bool complete = true;
    if (package->file_count != 0) {
        state.files = calloc(package->file_count, sizeof(*state.files));
        complete = state.files != NULL;
    }
    for (size_t index = 0; complete && index < package->file_count; ++index) {
        sol_view_file_init(&state.files[index]);
        state.file_count = index + 1;
        view->source_bytes += package->files[index].source.length;
        complete = sol_view_file_load(&state.files[index], &package->files[index].source);
    }
    size_t item_total = 0;
    for (size_t index = 0; complete && index < state.file_count; ++index) {
        item_total += state.files[index].tree.item_count;
    }
    if (complete && item_total != 0) {
        state.declarations = calloc(item_total, sizeof(*state.declarations));
        complete = state.declarations != NULL;
    }
    for (size_t index = 0; complete && index < state.file_count; ++index) {
        complete = sol_view_collect(&state, index);
    }
    if (complete) {
        sol_view_select(&state, all);
        complete = sol_view_assemble(&state, view);
    }
    for (size_t index = 0; index < state.file_count; ++index) {
        sol_view_file_free(&state.files[index]);
    }
    free(state.files);
    free(state.declarations);
    free(state.holes);
    if (!complete) sol_contract_view_free(view);
    return complete;
}
