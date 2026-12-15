#include "sol/contract_view.h"

#include "sol/contract_vacuity.h"

#include "sol/declaration_index.h"
#include "sol/parser.h"
#include "sol/token.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    /* Shown byte range end; tests end at their name. */
    size_t end;
    bool shown;
    bool scanned;
} SolViewMark;

typedef struct {
    const SolDeclarationIndex *index;
    SolViewMark *marks;
} SolViewState;

static bool sol_view_is_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r';
}

static void sol_view_trim_end(SolText *text) {
    while (text->length != 0
        && (sol_view_is_space(text->text[text->length - 1])
            || text->text[text->length - 1] == '\n')) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

static const SolIndexDeclaration *sol_view_declaration(const SolViewState *state, size_t index) {
    return &state->index->declarations[index];
}

static const SolIndexFile *sol_view_file(const SolViewState *state, size_t index) {
    return &state->index->files[state->index->declarations[index].file];
}

static const SolSyntaxItem *sol_view_item(const SolViewState *state, size_t index) {
    return sol_declaration_item(state->index, sol_view_declaration(state, index));
}

/* Returns the next declaration token outside every implementation body. */
static const SolToken *sol_view_next_token(
    const SolViewState *state,
    size_t declaration,
    size_t *index,
    bool *skipped_body
) {
    const SolIndexFile *file = sol_view_file(state, declaration);
    size_t end = state->marks[declaration].end;
    *skipped_body = false;
    while (*index < file->tokens.count) {
        const SolToken *token = &file->tokens.items[*index];
        if (token->kind == SOL_TOKEN_EOF || token->span.start >= end) return NULL;
        ++*index;
        if (sol_declaration_in_body(state->index, sol_view_declaration(state, declaration),
            token->span.start)) {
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
    for (size_t index = 0; index < state->index->declaration_count; ++index) {
        const SolSyntaxItem *item = sol_view_item(state, index);
        if (!sol_view_is_type_declaration(item)
            || !sol_view_span_equal(source, name,
                &sol_view_file(state, index)->source, item->name)) continue;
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

static bool sol_view_scan_references(SolViewState *state, size_t declaration) {
    const SolIndexFile *file = sol_view_file(state, declaration);
    size_t index = sol_declaration_token_at(&file->tokens,
        sol_view_declaration(state, declaration)->start);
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
static SolSpan sol_view_type_name(const SolIndexFile *file, SolTypeId type) {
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

static bool sol_view_implementation_visible(SolViewState *state, size_t declaration) {
    const SolIndexFile *file = sol_view_file(state, declaration);
    const SolSyntaxItem *item = sol_view_item(state, declaration);
    bool trait_visible;
    bool target_visible;
    (void)sol_view_show_named(state, &file->source, item->trait_name, false, &trait_visible);
    SolSpan target = sol_view_type_name(file, item->implementation_type);
    (void)sol_view_show_named(state, &file->source, target, false, &target_visible);
    return trait_visible && target_visible;
}

static void sol_view_select(SolViewState *state, bool all) {
    size_t count = state->index->declaration_count;
    for (size_t index = 0; index < count; ++index) {
        state->marks[index].shown = all || sol_view_item(state, index)->is_public;
    }
    if (all) return;
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t index = 0; index < count; ++index) {
            if (!state->marks[index].shown || state->marks[index].scanned) continue;
            state->marks[index].scanned = true;
            if (sol_view_scan_references(state, index)) changed = true;
        }
        for (size_t index = 0; index < count; ++index) {
            if (state->marks[index].shown
                || sol_view_item(state, index)->kind != SOL_ITEM_IMPLEMENTATION
                || !sol_view_implementation_visible(state, index)) continue;
            state->marks[index].shown = true;
            changed = true;
        }
    }
}

static bool sol_view_line_is_blank(const SolText *text) {
    for (size_t cursor = text->length; cursor > 0; --cursor) {
        char byte = text->text[cursor - 1];
        if (byte == '\n') return true;
        if (!sol_view_is_space(byte)) return false;
    }
    return true;
}

static void sol_view_drop_line_indent(SolText *text) {
    while (text->length != 0 && sol_view_is_space(text->text[text->length - 1])) {
        --text->length;
    }
    if (text->text != NULL) text->text[text->length] = '\0';
}

/* Emits the declaration's kept tokens: no bodies and no ordinary comments. */
static void sol_view_emit_raw(const SolViewState *state, size_t declaration, SolText *raw) {
    const SolIndexFile *file = sol_view_file(state, declaration);
    size_t index = sol_declaration_token_at(&file->tokens,
        sol_view_declaration(state, declaration)->start);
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
            && !sol_declaration_is_doc_comment(&file->source, *token)) {
            if (sol_view_line_is_blank(raw)) {
                sol_view_drop_line_indent(raw);
                drop_line_end = true;
            }
            continue;
        }
        if (token->kind == SOL_TOKEN_NEWLINE) {
            sol_text_append(raw, "\n", 1);
        } else {
            sol_text_append(raw, file->source.text + token->span.start,
                token->span.end - token->span.start);
        }
    }
}

/* Appends text with trailing spaces removed and blank-line runs collapsed. */
static void sol_view_append_normalized(SolText *view, const SolText *raw) {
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
            if (pending_blank) sol_text_append(view, "\n", 1);
            pending_blank = false;
            started = true;
            sol_text_append(view, raw->text + cursor, trimmed - cursor);
            sol_text_append(view, "\n", 1);
        }
        cursor = end < raw->length ? end + 1 : end;
    }
}

static bool sol_view_has_clauses(const SolSyntaxItem *item) {
    return item->first_contract != SOL_AST_NONE;
}

static void sol_view_count_function(SolContractView *view, const SolSyntaxTree *tree,
    const SolSyntaxItem *item) {
    if (item->kind != SOL_ITEM_FUNCTION || !item->is_public) return;
    ++view->public_functions;
    bool requires = false;
    bool ensures = false;
    bool fails = false;
    size_t steps = 0;
    for (SolContractClauseId clause = item->first_contract;
         clause != SOL_AST_NONE && clause < tree->contract_clause_count
             && steps++ < tree->contract_clause_count;
         clause = tree->contract_clauses[clause].next) {
        SolContractClauseKind kind = tree->contract_clauses[clause].kind;
        if (kind == SOL_CONTRACT_REQUIRES) requires = true;
        else if (kind == SOL_CONTRACT_FAILS) fails = true;
        else if (kind == SOL_CONTRACT_ENSURES) ensures = true;
    }
    if (requires) ++view->public_functions_with_requires;
    if (ensures) ++view->public_functions_with_ensures;
    if (fails) ++view->public_functions_with_fails;
}

static bool sol_view_assemble(const SolViewState *state, bool targets,
    SolContractViewNote note, void *context, SolContractView *view) {
    SolText out = {0};
    SolText raw = {0};
    SolText lacking = {0};
    SolText vacuous = {0};
    size_t next = 0;
    const SolDeclarationIndex *index = state->index;
    for (size_t file_index = 0; file_index < index->file_count; ++file_index) {
        const SolIndexFile *file = &index->files[file_index];
        bool module_written = false;
        for (; next < index->declaration_count
            && index->declarations[next].file == file_index; ++next) {
            sol_view_count_function(view, &file->tree, sol_view_item(state, next));
            if (!state->marks[next].shown) continue;
            if (sol_contract_lacks_postcondition(index, &index->declarations[next])) {
                sol_text_append_string(&lacking, lacking.length == 0
                    ? "contracts: no postcondition: " : ", ");
                sol_declaration_append_path(&lacking, &index->declarations[next]);
            }
            sol_contract_vacuity_append(&vacuous, index, &index->declarations[next]);
            if (!module_written) {
                if (out.length != 0) sol_text_append(&out, "\n", 1);
                sol_text_append_string(&out, "module ");
                SolSpan name = file->tree.module_name;
                sol_text_append(&out, file->source.text + name.start, name.end - name.start);
                sol_text_append(&out, "\n", 1);
                module_written = true;
            }
            raw.length = 0;
            sol_view_emit_raw(state, next, &raw);
            sol_text_append(&out, "\n", 1);
            if (targets) sol_declaration_append_header(&out, &index->declarations[next]);
            const char *line = note == NULL ? NULL : note(context, &index->declarations[next],
                sol_view_has_clauses(sol_view_item(state, next)));
            if (line != NULL) {
                sol_text_append_string(&out, "// ");
                sol_text_append_string(&out, line);
                sol_text_append(&out, "\n", 1);
            }
            sol_view_append_normalized(&out, &raw);
        }
    }
    if (lacking.length != 0) sol_text_append(&lacking, "\n", 1);
    sol_text_append(&lacking, vacuous.text, vacuous.length);
    bool complete = !raw.failed && !vacuous.failed && sol_text_finish(&lacking)
        && sol_text_finish(&out);
    sol_text_free(&raw);
    sol_text_free(&vacuous);
    if (!complete) {
        sol_text_free(&lacking);
        sol_text_free(&out);
        return false;
    }
    view->findings = lacking.text;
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
    free(view->findings);
    sol_contract_view_init(view);
}

bool sol_contract_view_render_index(
    const SolDeclarationIndex *index,
    const SolPackage *package,
    bool all,
    bool targets,
    SolContractView *view
) {
    return sol_contract_view_render_noted(index, package, all, targets, NULL, NULL, view);
}

bool sol_contract_view_render_noted(
    const SolDeclarationIndex *index,
    const SolPackage *package,
    bool all,
    bool targets,
    SolContractViewNote note,
    void *context,
    SolContractView *view
) {
    if (index == NULL || package == NULL || view == NULL) return false;
    sol_contract_view_free(view);
    for (size_t position = 0; position < package->file_count; ++position) {
        view->source_bytes += package->files[position].source.length;
    }
    SolViewState state = {.index = index};
    bool complete = true;
    if (index->declaration_count != 0) {
        state.marks = calloc(index->declaration_count, sizeof(*state.marks));
        complete = state.marks != NULL;
    }
    for (size_t position = 0; complete && position < index->declaration_count; ++position) {
        const SolIndexDeclaration *declaration = &index->declarations[position];
        const SolSyntaxItem *item = sol_declaration_item(index, declaration);
        state.marks[position].end = item->kind == SOL_ITEM_TEST
            ? item->name.end : declaration->end;
    }
    if (complete) {
        sol_view_select(&state, all);
        complete = sol_view_assemble(&state, targets, note, context, view);
    }
    free(state.marks);
    if (!complete) sol_contract_view_free(view);
    return complete;
}

bool sol_contract_view_render(
    const SolPackage *package,
    bool all,
    SolContractView *view
) {
    if (package == NULL || view == NULL) return false;
    SolDeclarationIndex index;
    sol_declaration_index_init(&index);
    bool complete = sol_declaration_index_build(&index, package, NULL)
        && sol_contract_view_render_index(&index, package, all, false, view);
    sol_declaration_index_free(&index);
    if (!complete) sol_contract_view_free(view);
    return complete;
}
