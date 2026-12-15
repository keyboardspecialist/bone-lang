#include "sol/patch.h"

#include "sol/compilation.h"
#include "sol/contract_diff.h"
#include "sol/declaration_index.h"
#include "sol/diagnostic.h"
#include "sol/formatter.h"
#include "sol/lexer.h"
#include "sol/parser.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SOL_PATCH_NONE SIZE_MAX

typedef enum {
    SOL_PATCH_REPLACE,
    SOL_PATCH_ADD,
    SOL_PATCH_REMOVE,
} SolPatchKind;

/* One declaration found in an operation's text. */
typedef struct {
    SolItemKind kind;
    char *name;
    char *stable;
} SolPatchItem;

typedef struct {
    SolPatchKind kind;
    size_t line;
    /* Replace and remove: the target. Add: the module path. */
    char *target;
    char *in_path;
    size_t in_line;
    char *after;
    size_t after_line;
    bool has_base;
    char base[17];
    /* Literal declaration text; NULL for remove. */
    char *text;
    /* Resolution against the current package. */
    size_t declaration;
    size_t file;
    size_t after_declaration;
    /* Declarations parsed from the text; parsed is false when it does not parse. */
    bool parsed;
    SolPatchItem *items;
    size_t item_count;
} SolPatchOperation;

typedef struct {
    SolPatchOperation *items;
    size_t count;
    size_t capacity;
} SolPatchOperations;

typedef struct {
    size_t start;
    size_t end;
    char *text;
    size_t order;
} SolPatchEdit;

static const char *sol_patch_verb(SolPatchKind kind) {
    return kind == SOL_PATCH_REPLACE ? "replace" : kind == SOL_PATCH_ADD ? "add" : "remove";
}

static char *sol_patch_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static void sol_patch_items_free(SolPatchOperation *operation) {
    for (size_t index = 0; index < operation->item_count; ++index) {
        free(operation->items[index].name);
        free(operation->items[index].stable);
    }
    free(operation->items);
    operation->items = NULL;
    operation->item_count = 0;
}

static void sol_patch_operations_free(SolPatchOperations *operations) {
    for (size_t index = 0; index < operations->count; ++index) {
        SolPatchOperation *operation = &operations->items[index];
        free(operation->target);
        free(operation->in_path);
        free(operation->after);
        free(operation->text);
        sol_patch_items_free(operation);
    }
    free(operations->items);
    memset(operations, 0, sizeof(*operations));
}

static SolPatchOperation *sol_patch_operations_add(SolPatchOperations *operations) {
    if (operations->count == operations->capacity) {
        size_t capacity = operations->capacity == 0 ? 8 : operations->capacity * 2;
        SolPatchOperation *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(operations->items, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        operations->items = grown;
        operations->capacity = capacity;
    }
    SolPatchOperation *operation = &operations->items[operations->count++];
    memset(operation, 0, sizeof(*operation));
    operation->declaration = SOL_PATCH_NONE;
    operation->file = SOL_PATCH_NONE;
    operation->after_declaration = SOL_PATCH_NONE;
    return operation;
}

/* ---- Patch text ------------------------------------------------------------ */

typedef struct {
    const char *text;
    size_t length;
    size_t cursor;
    size_t line;
    /* The current line, without its line break or a trailing carriage return. */
    const char *current;
    size_t current_length;
} SolPatchLines;

static bool sol_patch_next_line(SolPatchLines *lines) {
    if (lines->cursor >= lines->length) return false;
    size_t start = lines->cursor;
    size_t end = start;
    while (end < lines->length && lines->text[end] != '\n') ++end;
    lines->cursor = end < lines->length ? end + 1 : end;
    ++lines->line;
    lines->current = lines->text + start;
    lines->current_length = end - start;
    if (lines->current_length != 0 && lines->current[lines->current_length - 1] == '\r') {
        --lines->current_length;
    }
    return true;
}

static size_t sol_patch_trimmed_length(const char *text, size_t length) {
    while (length != 0 && (text[length - 1] == ' ' || text[length - 1] == '\t')) --length;
    return length;
}

static bool sol_patch_line_is(const SolPatchLines *lines, const char *expected) {
    size_t length = sol_patch_trimmed_length(lines->current, lines->current_length);
    return length == strlen(expected) && memcmp(lines->current, expected, length) == 0;
}

static bool sol_patch_line_blank(const SolPatchLines *lines) {
    return sol_patch_trimmed_length(lines->current, lines->current_length) == 0;
}

/* Matches "<word> <rest>" and returns the trimmed rest. */
static bool sol_patch_line_word(
    const SolPatchLines *lines,
    const char *word,
    const char **rest,
    size_t *rest_length
) {
    size_t length = sol_patch_trimmed_length(lines->current, lines->current_length);
    size_t word_length = strlen(word);
    if (length <= word_length || memcmp(lines->current, word, word_length) != 0
        || (lines->current[word_length] != ' ' && lines->current[word_length] != '\t')) {
        return false;
    }
    size_t start = word_length;
    while (start < length && (lines->current[start] == ' ' || lines->current[start] == '\t')) {
        ++start;
    }
    *rest = lines->current + start;
    *rest_length = length - start;
    return true;
}

static bool sol_patch_operation_word(const SolPatchLines *lines, SolPatchKind *kind,
    const char **rest, size_t *rest_length) {
    static const SolPatchKind kinds[] = {SOL_PATCH_REPLACE, SOL_PATCH_ADD, SOL_PATCH_REMOVE};
    for (size_t index = 0; index < 3; ++index) {
        if (sol_patch_line_word(lines, sol_patch_verb(kinds[index]), rest, rest_length)) {
            *kind = kinds[index];
            return true;
        }
    }
    return false;
}

/* True when text's first line is a `sol show` target header comment. */
static size_t sol_patch_header_length(const char *text, size_t length) {
    size_t end = 0;
    while (end < length && text[end] != '\n') ++end;
    static const char marker[] = "  base fp:";
    if (end < 3 || memcmp(text, "// ", 3) != 0) return 0;
    for (size_t cursor = 0; cursor + sizeof(marker) - 1 <= end; ++cursor) {
        if (memcmp(text + cursor, marker, sizeof(marker) - 1) == 0) {
            return end < length ? end + 1 : end;
        }
    }
    return 0;
}

typedef struct {
    const char *name;
    SolText *errors;
    bool out_of_memory;
} SolPatchSyntax;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static bool sol_patch_syntax_error(SolPatchSyntax *syntax, size_t line, const char *format, ...) {
    sol_text_appendf(syntax->errors, "sol: patch syntax error at %s:%zu: ", syntax->name, line);
    va_list arguments;
    va_start(arguments, format);
    char message[256];
    (void)vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    sol_text_append_string(syntax->errors, message);
    sol_text_append_string(syntax->errors, "\n");
    return false;
}

static bool sol_patch_hex16(const char *text, size_t length, char *base) {
    if (length != 16) return false;
    for (size_t index = 0; index < 16; ++index) {
        char byte = text[index];
        if (byte >= 'A' && byte <= 'F') byte = (char)(byte - 'A' + 'a');
        if (!((byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f'))) return false;
        base[index] = byte;
    }
    base[16] = '\0';
    return true;
}

static bool sol_patch_parse_block(
    SolPatchSyntax *syntax,
    SolPatchLines *lines,
    SolPatchOperation *operation
) {
    size_t opened = lines->line;
    SolText text = {0};
    bool closed = false;
    while (sol_patch_next_line(lines)) {
        if (lines->current_length == 3 && memcmp(lines->current, ">>>", 3) == 0) {
            closed = true;
            break;
        }
        sol_text_append(&text, lines->current, lines->current_length);
        sol_text_append(&text, "\n", 1);
    }
    if (!closed) {
        sol_text_free(&text);
        return sol_patch_syntax_error(syntax, opened,
            "text block opened here is not closed by a '>>>' line");
    }
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        syntax->out_of_memory = true;
        return false;
    }
    size_t header = sol_patch_header_length(text.text, text.length);
    bool blank = true;
    for (size_t index = header; index < text.length && blank; ++index) {
        blank = text.text[index] == ' ' || text.text[index] == '\t'
            || text.text[index] == '\n' || text.text[index] == '\r';
    }
    if (blank) {
        sol_text_free(&text);
        return sol_patch_syntax_error(syntax, opened, "text block is empty");
    }
    if (header != 0) memmove(text.text, text.text + header, text.length - header + 1);
    operation->text = text.text;
    return true;
}

static bool sol_patch_parse(
    const char *patch,
    size_t length,
    SolPatchSyntax *syntax,
    SolPatchOperations *operations
) {
    SolPatchLines lines = {.text = patch, .length = length};
    if (memchr(patch, '\0', length) != NULL) {
        return sol_patch_syntax_error(syntax, 1, "patch contains a NUL byte");
    }
    if (!sol_patch_next_line(&lines) || !sol_patch_line_is(&lines, "sol-patch 1")) {
        return sol_patch_syntax_error(syntax, 1, "expected the header line 'sol-patch 1'");
    }
    bool have_line = sol_patch_next_line(&lines);
    while (have_line) {
        if (sol_patch_line_blank(&lines)) {
            have_line = sol_patch_next_line(&lines);
            continue;
        }
        SolPatchKind kind;
        const char *rest;
        size_t rest_length;
        if (!sol_patch_operation_word(&lines, &kind, &rest, &rest_length)) {
            return sol_patch_syntax_error(syntax, lines.line,
                "expected an operation: 'replace <target>', 'add <module>' or 'remove <target>'");
        }
        SolPatchOperation *operation = sol_patch_operations_add(operations);
        if (operation == NULL) {
            syntax->out_of_memory = true;
            return false;
        }
        operation->kind = kind;
        operation->line = lines.line;
        operation->target = sol_patch_copy(rest, rest_length);
        if (operation->target == NULL) {
            syntax->out_of_memory = true;
            return false;
        }
        bool block = false;
        have_line = sol_patch_next_line(&lines);
        while (have_line && !sol_patch_line_blank(&lines)) {
            SolPatchKind next_kind;
            if (sol_patch_operation_word(&lines, &next_kind, &rest, &rest_length)) break;
            if (lines.current_length == 3 && memcmp(lines.current, "<<<", 3) == 0) {
                if (kind == SOL_PATCH_REMOVE) {
                    return sol_patch_syntax_error(syntax, lines.line,
                        "remove does not take a text block");
                }
                if (!sol_patch_parse_block(syntax, &lines, operation)) return false;
                block = true;
                have_line = sol_patch_next_line(&lines);
                break;
            }
            if (sol_patch_line_word(&lines, "base", &rest, &rest_length)) {
                if (kind == SOL_PATCH_ADD) {
                    return sol_patch_syntax_error(syntax, lines.line,
                        "add does not take a base fingerprint");
                }
                if (operation->has_base) {
                    return sol_patch_syntax_error(syntax, lines.line, "duplicate base line");
                }
                if (rest_length < 3 || memcmp(rest, "fp:", 3) != 0
                    || !sol_patch_hex16(rest + 3, rest_length - 3, operation->base)) {
                    return sol_patch_syntax_error(syntax, lines.line,
                        "expected 'base fp:' followed by 16 hex digits");
                }
                operation->has_base = true;
            } else if (sol_patch_line_word(&lines, "in", &rest, &rest_length)) {
                if (kind != SOL_PATCH_ADD) {
                    return sol_patch_syntax_error(syntax, lines.line,
                        "only add takes an 'in' line");
                }
                if (operation->in_path != NULL) {
                    return sol_patch_syntax_error(syntax, lines.line, "duplicate in line");
                }
                operation->in_path = sol_patch_copy(rest, rest_length);
                operation->in_line = lines.line;
                if (operation->in_path == NULL) {
                    syntax->out_of_memory = true;
                    return false;
                }
            } else if (sol_patch_line_word(&lines, "after", &rest, &rest_length)) {
                if (kind != SOL_PATCH_ADD) {
                    return sol_patch_syntax_error(syntax, lines.line,
                        "only add takes an 'after' line");
                }
                if (operation->after != NULL) {
                    return sol_patch_syntax_error(syntax, lines.line, "duplicate after line");
                }
                operation->after = sol_patch_copy(rest, rest_length);
                operation->after_line = lines.line;
                if (operation->after == NULL) {
                    syntax->out_of_memory = true;
                    return false;
                }
            } else {
                return sol_patch_syntax_error(syntax, lines.line,
                    "unexpected line in %s operation (expected %s)",
                    sol_patch_verb(kind),
                    kind == SOL_PATCH_ADD ? "'in', 'after' or '<<<'"
                        : kind == SOL_PATCH_REPLACE ? "'base fp:' or '<<<'" : "'base fp:'");
            }
            have_line = sol_patch_next_line(&lines);
        }
        if (kind != SOL_PATCH_ADD && !operation->has_base) {
            return sol_patch_syntax_error(syntax, operation->line,
                "%s requires a 'base fp:<16 hex digits>' line", sol_patch_verb(kind));
        }
        if (kind != SOL_PATCH_REMOVE && !block) {
            return sol_patch_syntax_error(syntax, operation->line,
                "%s requires a text block between '<<<' and '>>>' lines", sol_patch_verb(kind));
        }
    }
    if (operations->count == 0) {
        return sol_patch_syntax_error(syntax, lines.line == 0 ? 1 : lines.line,
            "patch contains no operations");
    }
    return true;
}

/* ---- Resolution ------------------------------------------------------------ */

typedef struct {
    const SolPackage *package;
    const SolDeclarationIndex *index;
    const char *name;
    SolText *errors;
    bool rejected;
    bool out_of_memory;
} SolPatchResolver;

/* The file path relative to the package root. */
static const char *sol_patch_relative(const SolPackage *package, const char *path) {
    if (!package->is_directory) {
        const char *slash = strrchr(path, '/');
        return slash == NULL ? path : slash + 1;
    }
    size_t root = strlen(package->path);
    if (strncmp(path, package->path, root) != 0) return path;
    path += root;
    while (*path == '/') ++path;
    return path;
}

static bool sol_patch_path_matches(const SolPackage *package, const char *path,
    const char *requested) {
    while (requested[0] == '.' && requested[1] == '/') requested += 2;
    return strcmp(path, requested) == 0
        || strcmp(sol_patch_relative(package, path), requested) == 0;
}

static void sol_patch_declaration_text(SolText *text, const SolIndexDeclaration *declaration) {
    sol_text_appendf(text, "%s ", sol_declaration_kind_word(declaration->kind));
    sol_declaration_append_path(text, declaration);
}

static void sol_patch_reject_target(
    SolPatchResolver *resolver,
    size_t line,
    const char *target,
    size_t matches
) {
    resolver->rejected = true;
    if (matches == 0) {
        sol_text_appendf(resolver->errors, "sol: %s:%zu: no declaration matches target '%s'\n",
            resolver->name, line, target);
        SolText candidates = {0};
        sol_declaration_append_candidates(&candidates, resolver->index, target);
        if (candidates.failed) resolver->out_of_memory = true;
        if (candidates.length != 0) {
            sol_text_append_string(resolver->errors, "candidates:\n");
            sol_text_append(resolver->errors, candidates.text, candidates.length);
        }
        sol_text_free(&candidates);
        return;
    }
    sol_text_appendf(resolver->errors,
        "sol: %s:%zu: target '%s' is ambiguous; name it by kind, stable token or sem ID\n",
        resolver->name, line, target);
}

static size_t sol_patch_resolve_one(SolPatchResolver *resolver, size_t line, const char *target) {
    size_t matches[2];
    size_t count = sol_declaration_resolve(resolver->index, target, matches, 2);
    if (count == 1) return matches[0];
    sol_patch_reject_target(resolver, line, target, count);
    return SOL_PATCH_NONE;
}

/* Parses an operation's text as declarations of module, without checking it. */
static bool sol_patch_inspect_text(SolPatchOperation *operation, const char *module) {
    SolText text = {0};
    sol_text_appendf(&text, "module %s\n", module);
    sol_text_append_string(&text, operation->text);
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return false;
    }
    SolSource source;
    SolTokens tokens;
    SolSyntaxTree tree;
    SolDiagnostics diagnostics;
    sol_tokens_init(&tokens);
    sol_syntax_tree_init(&tree);
    sol_diagnostics_init(&diagnostics);
    bool complete = sol_source_from_text(&source, "<patch>", text.text);
    sol_text_free(&text);
    if (!complete) return false;
    bool parsed = sol_lex(&source, &tokens, &diagnostics)
        && !sol_diagnostics_has_errors(&diagnostics)
        && sol_parse(&source, &tokens, &tree, &diagnostics)
        && !sol_diagnostics_has_errors(&diagnostics);
    if (diagnostics.allocation_failed) complete = false;
    if (complete && parsed && tree.item_count != 0) {
        operation->items = calloc(tree.item_count, sizeof(*operation->items));
        complete = operation->items != NULL;
        for (size_t index = 0; complete && index < tree.item_count; ++index) {
            SolPatchItem *item = &operation->items[index];
            operation->item_count = index + 1;
            item->kind = tree.items[index].kind;
            item->name = sol_declaration_item_name(&source, &tree.items[index]);
            item->stable = sol_declaration_item_stable(&source, &tree.items[index]);
            complete = item->name != NULL && item->stable != NULL;
        }
    }
    operation->parsed = complete && parsed;
    sol_diagnostics_free(&diagnostics);
    sol_syntax_tree_free(&tree);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
    return complete;
}

static void sol_patch_resolve_replace_or_remove(
    SolPatchResolver *resolver,
    SolPatchOperation *operation
) {
    operation->declaration = sol_patch_resolve_one(resolver, operation->line, operation->target);
    if (operation->declaration == SOL_PATCH_NONE) return;
    const SolIndexDeclaration *declaration
        = &resolver->index->declarations[operation->declaration];
    operation->file = declaration->file;
    if (strcmp(declaration->fingerprint, operation->base) != 0) {
        resolver->rejected = true;
        sol_text_appendf(resolver->errors,
            "sol: %s:%zu: stale target '%s': the patch expects base fp:%s, "
            "the package has fp:%s\n",
            resolver->name, operation->line, operation->target, operation->base,
            declaration->fingerprint);
    }
    if (operation->kind != SOL_PATCH_REPLACE) return;
    if (!sol_patch_inspect_text(operation, declaration->module)) {
        resolver->out_of_memory = true;
        return;
    }
    /* Text that does not parse is left for the patched check to diagnose. */
    if (!operation->parsed) return;
    if (operation->item_count != 1) {
        resolver->rejected = true;
        sol_text_appendf(resolver->errors,
            "sol: %s:%zu: replace text must declare exactly one declaration, not %zu\n",
            resolver->name, operation->line, operation->item_count);
        return;
    }
    const SolPatchItem *item = &operation->items[0];
    const char *stable = declaration->stable == NULL ? "" : declaration->stable;
    bool same = strcmp(stable, item->stable) == 0
        && (stable[0] != '\0'
            || (item->kind == declaration->kind && strcmp(item->name, declaration->name) == 0));
    if (!same) {
        resolver->rejected = true;
        sol_text_appendf(resolver->errors,
            "sol: %s:%zu: replace would change the identity of '%s' (to %s %s::%s%s%s%s); "
            "use remove and add, or keep its %s\n",
            resolver->name, operation->line, operation->target,
            sol_declaration_kind_word(item->kind), declaration->module, item->name,
            item->stable[0] != '\0' ? " @stable(\"" : "", item->stable,
            item->stable[0] != '\0' ? "\")" : "",
            stable[0] != '\0' ? "@stable token" : "kind and name");
    }
}

static void sol_patch_resolve_add(SolPatchResolver *resolver, SolPatchOperation *operation) {
    const SolDeclarationIndex *index = resolver->index;
    size_t first = SOL_PATCH_NONE;
    for (size_t file = 0; file < index->file_count; ++file) {
        if (strcmp(index->files[file].module, operation->target) == 0) {
            first = file;
            break;
        }
    }
    if (first == SOL_PATCH_NONE) {
        resolver->rejected = true;
        sol_text_appendf(resolver->errors,
            "sol: %s:%zu: no file of the package declares module '%s'\n",
            resolver->name, operation->line, operation->target);
        return;
    }
    operation->file = first;
    if (operation->in_path != NULL) {
        operation->file = SOL_PATCH_NONE;
        for (size_t file = 0; file < index->file_count; ++file) {
            if (sol_patch_path_matches(resolver->package, index->files[file].path,
                operation->in_path)) {
                operation->file = file;
                break;
            }
        }
        if (operation->file == SOL_PATCH_NONE
            || strcmp(index->files[operation->file].module, operation->target) != 0) {
            resolver->rejected = true;
            sol_text_appendf(resolver->errors,
                "sol: %s:%zu: '%s' is not a file of the package that declares module '%s'\n",
                resolver->name, operation->in_line, operation->in_path, operation->target);
            operation->file = SOL_PATCH_NONE;
            return;
        }
    }
    if (operation->after != NULL) {
        operation->after_declaration
            = sol_patch_resolve_one(resolver, operation->after_line, operation->after);
        if (operation->after_declaration == SOL_PATCH_NONE) return;
        const SolIndexDeclaration *anchor = &index->declarations[operation->after_declaration];
        if (strcmp(anchor->module, operation->target) != 0) {
            resolver->rejected = true;
            sol_text_appendf(resolver->errors,
                "sol: %s:%zu: after target '%s' is not in module '%s'\n",
                resolver->name, operation->after_line, operation->after, operation->target);
            return;
        }
        if (operation->in_path != NULL && anchor->file != operation->file) {
            resolver->rejected = true;
            sol_text_appendf(resolver->errors,
                "sol: %s:%zu: after target '%s' is not in '%s'\n",
                resolver->name, operation->after_line, operation->after, operation->in_path);
            return;
        }
        operation->file = anchor->file;
    }
    if (!sol_patch_inspect_text(operation, operation->target)) resolver->out_of_memory = true;
}

static void sol_patch_resolve(SolPatchResolver *resolver, SolPatchOperations *operations) {
    for (size_t index = 0; index < operations->count && !resolver->out_of_memory; ++index) {
        SolPatchOperation *operation = &operations->items[index];
        if (operation->kind == SOL_PATCH_ADD) sol_patch_resolve_add(resolver, operation);
        else sol_patch_resolve_replace_or_remove(resolver, operation);
    }
    for (size_t index = 0; index < operations->count; ++index) {
        const SolPatchOperation *operation = &operations->items[index];
        if (operation->declaration == SOL_PATCH_NONE) continue;
        for (size_t other = 0; other < operations->count; ++other) {
            const SolPatchOperation *peer = &operations->items[other];
            if (other < index && peer->declaration == operation->declaration) {
                resolver->rejected = true;
                sol_text_appendf(resolver->errors,
                    "sol: %s:%zu: operations at lines %zu and %zu both target '%s'\n",
                    resolver->name, operation->line, peer->line, operation->line,
                    operation->target);
            }
            if (peer->after_declaration == operation->declaration
                && operation->kind == SOL_PATCH_REMOVE) {
                resolver->rejected = true;
                sol_text_appendf(resolver->errors,
                    "sol: %s:%zu: cannot add after '%s', which line %zu removes\n",
                    resolver->name, peer->after_line, peer->after, operation->line);
            }
        }
    }
}

/* ---- Splicing -------------------------------------------------------------- */

/* The operation's text without leading blank lines or trailing whitespace. */
static void sol_patch_trimmed_text(const char *text, const char **start, size_t *length) {
    const char *cursor = text;
    const char *line = text;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n') {
        if (*cursor == '\n') line = cursor + 1;
        ++cursor;
    }
    size_t size = strlen(line);
    while (size != 0 && (line[size - 1] == ' ' || line[size - 1] == '\t'
        || line[size - 1] == '\r' || line[size - 1] == '\n')) --size;
    *start = line;
    *length = size;
}

static bool sol_patch_line_blank_at(const char *text, size_t length, size_t start, size_t *next) {
    size_t cursor = start;
    while (cursor < length && (text[cursor] == ' ' || text[cursor] == '\t'
        || text[cursor] == '\r')) ++cursor;
    if (cursor < length && text[cursor] != '\n') return false;
    *next = cursor < length ? cursor + 1 : cursor;
    return true;
}

/* The removal range of a declaration: its lines and one adjoining blank line. */
static void sol_patch_removal(const SolIndexFile *file, const SolIndexDeclaration *declaration,
    size_t *start, size_t *end) {
    const char *text = file->source.text;
    size_t length = file->source.length;
    size_t first = declaration->start;
    while (first > 0 && text[first - 1] != '\n') --first;
    size_t last = declaration->end;
    while (last < length && text[last] != '\n') ++last;
    if (last < length) ++last;
    size_t next;
    if (sol_patch_line_blank_at(text, length, last, &next) && next != last) {
        last = next;
    } else if (first > 0) {
        /* Last declaration of the file: drop the blank line above instead. */
        size_t previous = first - 1;
        while (previous > 0 && text[previous - 1] != '\n') --previous;
        if (sol_patch_line_blank_at(text, length, previous, &next) && next == first) {
            first = previous;
        }
    }
    *start = first;
    *end = last;
}

static int sol_patch_compare_edits(const void *left, const void *right) {
    const SolPatchEdit *a = left;
    const SolPatchEdit *b = right;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

static char *sol_patch_join(const char *before, const char *text, size_t length,
    const char *after) {
    SolText joined = {0};
    sol_text_append_string(&joined, before);
    sol_text_append(&joined, text, length);
    sol_text_append_string(&joined, after);
    if (!sol_text_finish(&joined)) {
        sol_text_free(&joined);
        return NULL;
    }
    return joined.text;
}

/* Builds one file's spliced text; NULL with *overlap false means no memory. */
static char *sol_patch_splice_file(
    const SolDeclarationIndex *index,
    const SolPatchOperations *operations,
    size_t file_index,
    bool *overlap
) {
    const SolIndexFile *file = &index->files[file_index];
    *overlap = false;
    size_t count = 0;
    for (size_t position = 0; position < operations->count; ++position) {
        if (operations->items[position].file == file_index) ++count;
    }
    SolPatchEdit *edits = calloc(count, sizeof(*edits));
    if (edits == NULL) return NULL;
    size_t used = 0;
    bool complete = true;
    bool ends_with_newline = file->source.length != 0
        && file->source.text[file->source.length - 1] == '\n';
    for (size_t position = 0; position < operations->count && complete; ++position) {
        const SolPatchOperation *operation = &operations->items[position];
        if (operation->file != file_index) continue;
        SolPatchEdit *edit = &edits[used++];
        edit->order = position;
        const char *text = NULL;
        size_t length = 0;
        if (operation->text != NULL) sol_patch_trimmed_text(operation->text, &text, &length);
        if (operation->kind == SOL_PATCH_REMOVE) {
            sol_patch_removal(file, &index->declarations[operation->declaration],
                &edit->start, &edit->end);
            edit->text = sol_patch_copy("", 0);
        } else if (operation->kind == SOL_PATCH_REPLACE) {
            const SolIndexDeclaration *declaration = &index->declarations[operation->declaration];
            edit->start = declaration->start;
            edit->end = declaration->end;
            edit->text = sol_patch_copy(text, length);
        } else if (operation->after_declaration != SOL_PATCH_NONE) {
            const SolIndexDeclaration *anchor = &index->declarations[operation->after_declaration];
            edit->start = edit->end = anchor->end;
            edit->text = sol_patch_join("\n\n", text, length, "");
        } else {
            edit->start = edit->end = file->source.length;
            edit->text = sol_patch_join(ends_with_newline ? "\n" : "\n\n", text, length, "\n");
        }
        complete = edit->text != NULL;
    }
    char *result = NULL;
    if (complete) {
        qsort(edits, used, sizeof(*edits), sol_patch_compare_edits);
        SolText spliced = {0};
        size_t cursor = 0;
        for (size_t position = 0; position < used; ++position) {
            if (edits[position].start < cursor) {
                *overlap = true;
                break;
            }
            sol_text_append(&spliced, file->source.text + cursor, edits[position].start - cursor);
            sol_text_append_string(&spliced, edits[position].text);
            cursor = edits[position].end;
        }
        if (!*overlap) {
            sol_text_append(&spliced, file->source.text + cursor, file->source.length - cursor);
            if (sol_text_finish(&spliced)) result = spliced.text;
            else sol_text_free(&spliced);
        } else {
            sol_text_free(&spliced);
        }
    }
    for (size_t position = 0; position < used; ++position) free(edits[position].text);
    free(edits);
    return result;
}

/* Formats text in place when the formatter accepts it; false only on exhaustion. */
static bool sol_patch_format(char **text, const char *path) {
    SolSource source;
    if (!sol_source_from_text(&source, path, *text)) return false;
    SolFormatted formatted;
    SolDiagnostics diagnostics;
    sol_formatted_init(&formatted);
    sol_diagnostics_init(&diagnostics);
    bool accepted = sol_format_source(&source, &formatted, &diagnostics);
    bool exhausted = diagnostics.allocation_failed || (!accepted && diagnostics.count == 0);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "SOL-INTERNAL-001") == 0) exhausted = true;
    }
    if (accepted && !exhausted) {
        free(*text);
        *text = formatted.text;
        sol_formatted_init(&formatted);
    }
    sol_formatted_free(&formatted);
    sol_diagnostics_free(&diagnostics);
    sol_source_free(&source);
    return !exhausted;
}

/* ---- Driver ---------------------------------------------------------------- */

void sol_patch_result_init(SolPatchResult *result) {
    memset(result, 0, sizeof(*result));
}

void sol_patch_result_free(SolPatchResult *result) {
    if (result->texts != NULL) {
        for (size_t index = 0; index < result->file_count; ++index) free(result->texts[index]);
    }
    free(result->texts);
    free(result->output);
    free(result->broken);
    sol_patch_result_init(result);
}

static void sol_patch_render_failure(FILE *errors, const SolCompilationSession *session) {
    (void)sol_compilation_diagnostics_render_human(errors, session);
    const char *limit = sol_compilation_resource_limit(session);
    if (limit != NULL) {
        fprintf(errors, "sol: compilation stopped at a compiler resource limit: %s\n", limit);
    } else if (sol_compilation_diagnostic_count(session) == 0) {
        const char *error = sol_compilation_error(session);
        fprintf(errors, "sol: %s\n", error != NULL ? error
            : "compilation stopped because the compiler ran out of memory");
    }
}

static SolCompilationSession *sol_patch_compile(
    const SolPackage *package,
    const char *const *texts,
    const char **paths,
    SolCompilationOutcome *outcome
) {
    *outcome = SOL_COMPILATION_RESOURCE_FAILED;
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) return NULL;
    for (size_t index = 0; index < package->file_count; ++index) {
        paths[index] = package->files[index].path;
    }
    *outcome = sol_compilation_compile_files(session, package->path, package->is_directory,
        package->file_count, paths, texts);
    return session;
}

static const SolIndexDeclaration *sol_patch_find_new(
    const SolDeclarationIndex *index,
    const char *module,
    const SolPatchItem *item
) {
    for (size_t position = 0; position < index->declaration_count; ++position) {
        const SolIndexDeclaration *declaration = &index->declarations[position];
        if (item->stable[0] != '\0') {
            if (declaration->stable != NULL && strcmp(declaration->stable, item->stable) == 0) {
                return declaration;
            }
        } else if (declaration->kind == item->kind && strcmp(declaration->module, module) == 0
            && strcmp(declaration->name, item->name) == 0) {
            return declaration;
        }
    }
    return NULL;
}

static const SolIndexDeclaration *sol_patch_find_id(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *old_declaration
) {
    for (size_t position = 0; position < index->declaration_count; ++position) {
        const SolIndexDeclaration *declaration = &index->declarations[position];
        if (declaration->has_id && old_declaration->has_id
            && declaration->id.high == old_declaration->id.high
            && declaration->id.low == old_declaration->id.low) return declaration;
    }
    return NULL;
}

static void sol_patch_report_operations(
    SolText *out,
    const SolPackage *package,
    const SolPatchOperations *operations,
    const SolDeclarationIndex *old_index,
    const SolDeclarationIndex *new_index
) {
    for (size_t position = 0; position < operations->count; ++position) {
        const SolPatchOperation *operation = &operations->items[position];
        if (operation->kind == SOL_PATCH_ADD) {
            const char *path = sol_patch_relative(package, old_index->files[operation->file].path);
            for (size_t item = 0; item < operation->item_count; ++item) {
                const SolIndexDeclaration *added = sol_patch_find_new(new_index,
                    operation->target, &operation->items[item]);
                sol_text_append_string(out, "added    ");
                if (added != NULL) sol_patch_declaration_text(out, added);
                else sol_text_appendf(out, "%s %s::%s",
                    sol_declaration_kind_word(operation->items[item].kind), operation->target,
                    operation->items[item].name);
                sol_text_appendf(out, "  in %s", path);
                if (added != NULL) sol_text_appendf(out, "  new fp:%s", added->fingerprint);
                sol_text_append_string(out, "\n");
            }
            continue;
        }
        const SolIndexDeclaration *declaration = &old_index->declarations[operation->declaration];
        sol_text_append_string(out,
            operation->kind == SOL_PATCH_REPLACE ? "replaced " : "removed  ");
        sol_patch_declaration_text(out, declaration);
        sol_text_appendf(out, "  base fp:%s", declaration->fingerprint);
        if (operation->kind == SOL_PATCH_REPLACE) {
            const SolIndexDeclaration *replaced = sol_patch_find_id(new_index, declaration);
            if (replaced != NULL) sol_text_appendf(out, "  new fp:%s", replaced->fingerprint);
        }
        sol_text_append_string(out, "\n");
    }
}

SolPatchStatus sol_patch_apply(
    const SolPackage *package,
    const char *patch,
    size_t patch_length,
    const char *patch_name,
    bool dry_run,
    bool check_behavior,
    uint64_t seed,
    SolPatchResult *result,
    FILE *errors
) {
    if (package == NULL || patch == NULL || patch_name == NULL || result == NULL
        || errors == NULL) return SOL_PATCH_NO_MEMORY;
    sol_patch_result_free(result);
    SolText messages = {0};
    SolPatchOperations operations = {0};
    SolPatchStatus status = SOL_PATCH_APPLIED;
    SolCompilationSession *old_session = NULL;
    SolCompilationSession *new_session = NULL;
    SolDeclarationIndex old_index;
    SolDeclarationIndex new_index;
    sol_declaration_index_init(&old_index);
    sol_declaration_index_init(&new_index);
    const char **paths = NULL;
    const char **texts = NULL;
    char **changed = NULL;
    size_t file_count = package->file_count;
    SolText out = {0};
    SolText broken = {0};
    SolContractDiffOptions report = {.source = SOL_DIFF_SOURCE_NONE, .newly_broken = &broken};

    SolPatchSyntax syntax = {.name = patch_name, .errors = &messages};
    if (!sol_patch_parse(patch, patch_length, &syntax, &operations)) {
        status = syntax.out_of_memory ? SOL_PATCH_NO_MEMORY : SOL_PATCH_SYNTAX_ERROR;
        goto finish;
    }

    paths = calloc(file_count + 1, sizeof(*paths));
    texts = calloc(file_count + 1, sizeof(*texts));
    changed = calloc(file_count + 1, sizeof(*changed));
    if (paths == NULL || texts == NULL || changed == NULL) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }
    for (size_t index = 0; index < file_count; ++index) {
        texts[index] = package->files[index].source.text;
    }
    SolCompilationOutcome outcome;
    old_session = sol_patch_compile(package, texts, paths, &outcome);
    if (old_session == NULL) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        sol_text_appendf(&messages, "sol: '%s' does not check; the patch was not applied\n",
            package->path);
        if (!sol_text_finish(&messages)) {
            status = SOL_PATCH_NO_MEMORY;
            goto finish;
        }
        fputs(messages.text, errors);
        messages.length = 0;
        sol_patch_render_failure(errors, old_session);
        status = SOL_PATCH_REJECTED;
        goto finish;
    }
    if (!sol_compilation_declaration_index(old_session, &old_index)) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }

    SolPatchResolver resolver = {
        .package = package,
        .index = &old_index,
        .name = patch_name,
        .errors = &messages,
    };
    sol_patch_resolve(&resolver, &operations);
    if (resolver.out_of_memory || messages.failed) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }
    if (resolver.rejected) {
        sol_text_append_string(&messages, "sol: patch rejected; nothing was written\n");
        status = SOL_PATCH_REJECTED;
        goto finish;
    }

    for (size_t index = 0; index < file_count; ++index) {
        bool touched = false;
        for (size_t position = 0; position < operations.count; ++position) {
            if (operations.items[position].file == index) touched = true;
        }
        if (!touched) continue;
        bool overlap;
        changed[index] = sol_patch_splice_file(&old_index, &operations, index, &overlap);
        if (overlap) {
            sol_text_appendf(&messages, "sol: operations overlap in '%s'; patch rejected\n",
                package->files[index].path);
            status = SOL_PATCH_REJECTED;
            goto finish;
        }
        if (changed[index] == NULL || !sol_patch_format(&changed[index],
            package->files[index].path)) {
            status = SOL_PATCH_NO_MEMORY;
            goto finish;
        }
        texts[index] = changed[index];
    }

    new_session = sol_patch_compile(package, texts, paths, &outcome);
    if (new_session == NULL) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        fputs("sol: the patched package does not check; nothing was written\n"
            "sol: positions below refer to the patched text\n", errors);
        sol_patch_render_failure(errors, new_session);
        status = SOL_PATCH_REJECTED;
        goto finish;
    }
    if (!sol_compilation_declaration_index(new_session, &new_index)) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }

    sol_patch_report_operations(&out, package, &operations, &old_index, &new_index);
    for (size_t index = 0; index < file_count; ++index) {
        const SolSource *source = &package->files[index].source;
        if (changed[index] == NULL || (strlen(changed[index]) == source->length
            && memcmp(changed[index], source->text, source->length) == 0)) {
            free(changed[index]);
            changed[index] = NULL;
            continue;
        }
        sol_text_appendf(&out, "%s %s\n", dry_run ? "dry run, would write" : "wrote",
            package->files[index].path);
    }
    sol_text_append_string(&out, "\n");
    if (check_behavior) {
        report.behavior = sol_behavior_open(sol_compilation_program(old_session),
            sol_compilation_program(new_session), seed);
        if (report.behavior == NULL) {
            status = SOL_PATCH_NO_MEMORY;
            goto finish;
        }
    }
    if (!sol_contract_diff_render(&out, &old_index, &new_index, &report)
        || !sol_text_finish(&out) || (broken.length != 0 && !sol_text_finish(&broken))) {
        status = SOL_PATCH_NO_MEMORY;
        goto finish;
    }
    result->texts = changed;
    result->file_count = file_count;
    changed = NULL;
    result->output = out.text;
    result->output_length = out.length;
    out.text = NULL;
    if (broken.length != 0) {
        result->broken = broken.text;
        broken.text = NULL;
    }

finish:
    if (messages.length != 0 && sol_text_finish(&messages)) fputs(messages.text, errors);
    if (status == SOL_PATCH_NO_MEMORY) fputs("sol: out of memory while applying the patch\n", errors);
    sol_text_free(&messages);
    sol_text_free(&out);
    sol_behavior_close(report.behavior);
    sol_text_free(&broken);
    if (changed != NULL) {
        for (size_t index = 0; index < file_count; ++index) free(changed[index]);
    }
    free(changed);
    free(paths);
    free(texts);
    sol_declaration_index_free(&old_index);
    sol_declaration_index_free(&new_index);
    sol_compilation_free(old_session);
    sol_compilation_free(new_session);
    sol_patch_operations_free(&operations);
    return status;
}

bool sol_patch_read_stream(FILE *stream, char **text, size_t *length) {
    SolText buffer = {0};
    char chunk[16384];
    size_t received;
    while ((received = fread(chunk, 1, sizeof(chunk), stream)) != 0) {
        sol_text_append(&buffer, chunk, received);
    }
    if (ferror(stream) || !sol_text_finish(&buffer)) {
        sol_text_free(&buffer);
        return false;
    }
    *text = buffer.text;
    *length = buffer.length;
    return true;
}
