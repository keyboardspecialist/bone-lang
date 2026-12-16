#include "bone/patch.h"

#include "bone/compilation.h"
#include "bone/contract_diff.h"
#include "bone/declaration_index.h"
#include "bone/diagnostic.h"
#include "bone/formatter.h"
#include "bone/lexer.h"
#include "bone/parser.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BONE_PATCH_NONE SIZE_MAX

typedef enum {
    BONE_PATCH_REPLACE,
    BONE_PATCH_ADD,
    BONE_PATCH_REMOVE,
} BonePatchKind;

/* One declaration found in an operation's text. */
typedef struct {
    BoneItemKind kind;
    char *name;
    char *stable;
} BonePatchItem;

typedef struct {
    BonePatchKind kind;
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
    BonePatchItem *items;
    size_t item_count;
} BonePatchOperation;

typedef struct {
    BonePatchOperation *items;
    size_t count;
    size_t capacity;
} BonePatchOperations;

typedef struct {
    size_t start;
    size_t end;
    char *text;
    size_t order;
} BonePatchEdit;

static const char *bone_patch_verb(BonePatchKind kind) {
    return kind == BONE_PATCH_REPLACE ? "replace" : kind == BONE_PATCH_ADD ? "add" : "remove";
}

static char *bone_patch_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static void bone_patch_items_free(BonePatchOperation *operation) {
    for (size_t index = 0; index < operation->item_count; ++index) {
        free(operation->items[index].name);
        free(operation->items[index].stable);
    }
    free(operation->items);
    operation->items = NULL;
    operation->item_count = 0;
}

static void bone_patch_operations_free(BonePatchOperations *operations) {
    for (size_t index = 0; index < operations->count; ++index) {
        BonePatchOperation *operation = &operations->items[index];
        free(operation->target);
        free(operation->in_path);
        free(operation->after);
        free(operation->text);
        bone_patch_items_free(operation);
    }
    free(operations->items);
    memset(operations, 0, sizeof(*operations));
}

static BonePatchOperation *bone_patch_operations_add(BonePatchOperations *operations) {
    if (operations->count == operations->capacity) {
        size_t capacity = operations->capacity == 0 ? 8 : operations->capacity * 2;
        BonePatchOperation *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(operations->items, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        operations->items = grown;
        operations->capacity = capacity;
    }
    BonePatchOperation *operation = &operations->items[operations->count++];
    memset(operation, 0, sizeof(*operation));
    operation->declaration = BONE_PATCH_NONE;
    operation->file = BONE_PATCH_NONE;
    operation->after_declaration = BONE_PATCH_NONE;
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
} BonePatchLines;

static bool bone_patch_next_line(BonePatchLines *lines) {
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

static size_t bone_patch_trimmed_length(const char *text, size_t length) {
    while (length != 0 && (text[length - 1] == ' ' || text[length - 1] == '\t')) --length;
    return length;
}

static bool bone_patch_line_is(const BonePatchLines *lines, const char *expected) {
    size_t length = bone_patch_trimmed_length(lines->current, lines->current_length);
    return length == strlen(expected) && memcmp(lines->current, expected, length) == 0;
}

static bool bone_patch_line_blank(const BonePatchLines *lines) {
    return bone_patch_trimmed_length(lines->current, lines->current_length) == 0;
}

/* Matches "<word> <rest>" and returns the trimmed rest. */
static bool bone_patch_line_word(
    const BonePatchLines *lines,
    const char *word,
    const char **rest,
    size_t *rest_length
) {
    size_t length = bone_patch_trimmed_length(lines->current, lines->current_length);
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

static bool bone_patch_operation_word(const BonePatchLines *lines, BonePatchKind *kind,
    const char **rest, size_t *rest_length) {
    static const BonePatchKind kinds[] = {BONE_PATCH_REPLACE, BONE_PATCH_ADD, BONE_PATCH_REMOVE};
    for (size_t index = 0; index < 3; ++index) {
        if (bone_patch_line_word(lines, bone_patch_verb(kinds[index]), rest, rest_length)) {
            *kind = kinds[index];
            return true;
        }
    }
    return false;
}

/* True when text's first line is a `bone show` target header comment. */
static size_t bone_patch_header_length(const char *text, size_t length) {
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
    BoneText *errors;
    bool out_of_memory;
} BonePatchSyntax;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static bool bone_patch_syntax_error(BonePatchSyntax *syntax, size_t line, const char *format, ...) {
    bone_text_appendf(syntax->errors, "bone: patch syntax error at %s:%zu: ", syntax->name, line);
    va_list arguments;
    va_start(arguments, format);
    char message[256];
    (void)vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    bone_text_append_string(syntax->errors, message);
    bone_text_append_string(syntax->errors, "\n");
    return false;
}

static bool bone_patch_hex16(const char *text, size_t length, char *base) {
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

static bool bone_patch_parse_block(
    BonePatchSyntax *syntax,
    BonePatchLines *lines,
    BonePatchOperation *operation
) {
    size_t opened = lines->line;
    BoneText text = {0};
    bool closed = false;
    while (bone_patch_next_line(lines)) {
        if (lines->current_length == 3 && memcmp(lines->current, ">>>", 3) == 0) {
            closed = true;
            break;
        }
        bone_text_append(&text, lines->current, lines->current_length);
        bone_text_append(&text, "\n", 1);
    }
    if (!closed) {
        bone_text_free(&text);
        return bone_patch_syntax_error(syntax, opened,
            "text block opened here is not closed by a '>>>' line");
    }
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        syntax->out_of_memory = true;
        return false;
    }
    size_t header = bone_patch_header_length(text.text, text.length);
    bool blank = true;
    for (size_t index = header; index < text.length && blank; ++index) {
        blank = text.text[index] == ' ' || text.text[index] == '\t'
            || text.text[index] == '\n' || text.text[index] == '\r';
    }
    if (blank) {
        bone_text_free(&text);
        return bone_patch_syntax_error(syntax, opened, "text block is empty");
    }
    if (header != 0) memmove(text.text, text.text + header, text.length - header + 1);
    operation->text = text.text;
    return true;
}

static bool bone_patch_parse(
    const char *patch,
    size_t length,
    BonePatchSyntax *syntax,
    BonePatchOperations *operations
) {
    BonePatchLines lines = {.text = patch, .length = length};
    if (memchr(patch, '\0', length) != NULL) {
        return bone_patch_syntax_error(syntax, 1, "patch contains a NUL byte");
    }
    if (!bone_patch_next_line(&lines) || !bone_patch_line_is(&lines, "bone-patch 1")) {
        return bone_patch_syntax_error(syntax, 1, "expected the header line 'bone-patch 1'");
    }
    bool have_line = bone_patch_next_line(&lines);
    while (have_line) {
        if (bone_patch_line_blank(&lines)) {
            have_line = bone_patch_next_line(&lines);
            continue;
        }
        BonePatchKind kind;
        const char *rest;
        size_t rest_length;
        if (!bone_patch_operation_word(&lines, &kind, &rest, &rest_length)) {
            return bone_patch_syntax_error(syntax, lines.line,
                "expected an operation: 'replace <target>', 'add <module>' or 'remove <target>'");
        }
        BonePatchOperation *operation = bone_patch_operations_add(operations);
        if (operation == NULL) {
            syntax->out_of_memory = true;
            return false;
        }
        operation->kind = kind;
        operation->line = lines.line;
        operation->target = bone_patch_copy(rest, rest_length);
        if (operation->target == NULL) {
            syntax->out_of_memory = true;
            return false;
        }
        bool block = false;
        have_line = bone_patch_next_line(&lines);
        while (have_line && !bone_patch_line_blank(&lines)) {
            BonePatchKind next_kind;
            if (bone_patch_operation_word(&lines, &next_kind, &rest, &rest_length)) break;
            if (lines.current_length == 3 && memcmp(lines.current, "<<<", 3) == 0) {
                if (kind == BONE_PATCH_REMOVE) {
                    return bone_patch_syntax_error(syntax, lines.line,
                        "remove does not take a text block");
                }
                if (!bone_patch_parse_block(syntax, &lines, operation)) return false;
                block = true;
                have_line = bone_patch_next_line(&lines);
                break;
            }
            if (bone_patch_line_word(&lines, "base", &rest, &rest_length)) {
                if (kind == BONE_PATCH_ADD) {
                    return bone_patch_syntax_error(syntax, lines.line,
                        "add does not take a base fingerprint");
                }
                if (operation->has_base) {
                    return bone_patch_syntax_error(syntax, lines.line, "duplicate base line");
                }
                if (rest_length < 3 || memcmp(rest, "fp:", 3) != 0
                    || !bone_patch_hex16(rest + 3, rest_length - 3, operation->base)) {
                    return bone_patch_syntax_error(syntax, lines.line,
                        "expected 'base fp:' followed by 16 hex digits");
                }
                operation->has_base = true;
            } else if (bone_patch_line_word(&lines, "in", &rest, &rest_length)) {
                if (kind != BONE_PATCH_ADD) {
                    return bone_patch_syntax_error(syntax, lines.line,
                        "only add takes an 'in' line");
                }
                if (operation->in_path != NULL) {
                    return bone_patch_syntax_error(syntax, lines.line, "duplicate in line");
                }
                operation->in_path = bone_patch_copy(rest, rest_length);
                operation->in_line = lines.line;
                if (operation->in_path == NULL) {
                    syntax->out_of_memory = true;
                    return false;
                }
            } else if (bone_patch_line_word(&lines, "after", &rest, &rest_length)) {
                if (kind != BONE_PATCH_ADD) {
                    return bone_patch_syntax_error(syntax, lines.line,
                        "only add takes an 'after' line");
                }
                if (operation->after != NULL) {
                    return bone_patch_syntax_error(syntax, lines.line, "duplicate after line");
                }
                operation->after = bone_patch_copy(rest, rest_length);
                operation->after_line = lines.line;
                if (operation->after == NULL) {
                    syntax->out_of_memory = true;
                    return false;
                }
            } else {
                return bone_patch_syntax_error(syntax, lines.line,
                    "unexpected line in %s operation (expected %s)",
                    bone_patch_verb(kind),
                    kind == BONE_PATCH_ADD ? "'in', 'after' or '<<<'"
                        : kind == BONE_PATCH_REPLACE ? "'base fp:' or '<<<'" : "'base fp:'");
            }
            have_line = bone_patch_next_line(&lines);
        }
        if (kind != BONE_PATCH_ADD && !operation->has_base) {
            return bone_patch_syntax_error(syntax, operation->line,
                "%s requires a 'base fp:<16 hex digits>' line", bone_patch_verb(kind));
        }
        if (kind != BONE_PATCH_REMOVE && !block) {
            return bone_patch_syntax_error(syntax, operation->line,
                "%s requires a text block between '<<<' and '>>>' lines", bone_patch_verb(kind));
        }
    }
    if (operations->count == 0) {
        return bone_patch_syntax_error(syntax, lines.line == 0 ? 1 : lines.line,
            "patch contains no operations");
    }
    return true;
}

/* ---- Resolution ------------------------------------------------------------ */

typedef struct {
    const BonePackage *package;
    const BoneDeclarationIndex *index;
    const char *name;
    BoneText *errors;
    bool rejected;
    bool out_of_memory;
} BonePatchResolver;

/* The file path relative to the package root. */
static const char *bone_patch_relative(const BonePackage *package, const char *path) {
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

static bool bone_patch_path_matches(const BonePackage *package, const char *path,
    const char *requested) {
    while (requested[0] == '.' && requested[1] == '/') requested += 2;
    return strcmp(path, requested) == 0
        || strcmp(bone_patch_relative(package, path), requested) == 0;
}

static void bone_patch_declaration_text(BoneText *text, const BoneIndexDeclaration *declaration) {
    bone_text_appendf(text, "%s ", bone_declaration_kind_word(declaration->kind));
    bone_declaration_append_path(text, declaration);
}

static void bone_patch_reject_target(
    BonePatchResolver *resolver,
    size_t line,
    const char *target,
    size_t matches
) {
    resolver->rejected = true;
    if (matches == 0) {
        bone_text_appendf(resolver->errors, "bone: %s:%zu: no declaration matches target '%s'\n",
            resolver->name, line, target);
        BoneText candidates = {0};
        bone_declaration_append_candidates(&candidates, resolver->index, target);
        if (candidates.failed) resolver->out_of_memory = true;
        if (candidates.length != 0) {
            bone_text_append_string(resolver->errors, "candidates:\n");
            bone_text_append(resolver->errors, candidates.text, candidates.length);
        }
        bone_text_free(&candidates);
        return;
    }
    bone_text_appendf(resolver->errors,
        "bone: %s:%zu: target '%s' is ambiguous; name it by kind, stable token or sem ID\n",
        resolver->name, line, target);
}

static size_t bone_patch_resolve_one(BonePatchResolver *resolver, size_t line, const char *target) {
    size_t matches[2];
    size_t count = bone_declaration_resolve(resolver->index, target, matches, 2);
    if (count == 1) return matches[0];
    bone_patch_reject_target(resolver, line, target, count);
    return BONE_PATCH_NONE;
}

/* Parses an operation's text as declarations of module, without checking it. */
static bool bone_patch_inspect_text(BonePatchOperation *operation, const char *module) {
    BoneText text = {0};
    bone_text_appendf(&text, "module %s\n", module);
    bone_text_append_string(&text, operation->text);
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        return false;
    }
    BoneSource source;
    BoneTokens tokens;
    BoneSyntaxTree tree;
    BoneDiagnostics diagnostics;
    bone_tokens_init(&tokens);
    bone_syntax_tree_init(&tree);
    bone_diagnostics_init(&diagnostics);
    bool complete = bone_source_from_text(&source, "<patch>", text.text);
    bone_text_free(&text);
    if (!complete) return false;
    bool parsed = bone_lex(&source, &tokens, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)
        && bone_parse(&source, &tokens, &tree, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics);
    if (diagnostics.allocation_failed) complete = false;
    if (complete && parsed && tree.item_count != 0) {
        operation->items = calloc(tree.item_count, sizeof(*operation->items));
        complete = operation->items != NULL;
        for (size_t index = 0; complete && index < tree.item_count; ++index) {
            /* A lambda is part of the declaration it is written in. */
            if (tree.items[index].is_lambda) continue;
            BonePatchItem *item = &operation->items[operation->item_count++];
            item->kind = tree.items[index].kind;
            item->name = bone_declaration_item_name(&source, &tree.items[index]);
            item->stable = bone_declaration_item_stable(&source, &tree.items[index]);
            complete = item->name != NULL && item->stable != NULL;
        }
    }
    operation->parsed = complete && parsed;
    bone_diagnostics_free(&diagnostics);
    bone_syntax_tree_free(&tree);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
    return complete;
}

static void bone_patch_resolve_replace_or_remove(
    BonePatchResolver *resolver,
    BonePatchOperation *operation
) {
    operation->declaration = bone_patch_resolve_one(resolver, operation->line, operation->target);
    if (operation->declaration == BONE_PATCH_NONE) return;
    const BoneIndexDeclaration *declaration
        = &resolver->index->declarations[operation->declaration];
    operation->file = declaration->file;
    if (strcmp(declaration->fingerprint, operation->base) != 0) {
        resolver->rejected = true;
        bone_text_appendf(resolver->errors,
            "bone: %s:%zu: stale target '%s': the patch expects base fp:%s, "
            "the package has fp:%s\n",
            resolver->name, operation->line, operation->target, operation->base,
            declaration->fingerprint);
    }
    if (operation->kind != BONE_PATCH_REPLACE) return;
    if (!bone_patch_inspect_text(operation, declaration->module)) {
        resolver->out_of_memory = true;
        return;
    }
    /* Text that does not parse is left for the patched check to diagnose. */
    if (!operation->parsed) return;
    if (operation->item_count != 1) {
        resolver->rejected = true;
        bone_text_appendf(resolver->errors,
            "bone: %s:%zu: replace text must declare exactly one declaration, not %zu\n",
            resolver->name, operation->line, operation->item_count);
        return;
    }
    const BonePatchItem *item = &operation->items[0];
    const char *stable = declaration->stable == NULL ? "" : declaration->stable;
    bool same = strcmp(stable, item->stable) == 0
        && (stable[0] != '\0'
            || (item->kind == declaration->kind && strcmp(item->name, declaration->name) == 0));
    if (!same) {
        resolver->rejected = true;
        bone_text_appendf(resolver->errors,
            "bone: %s:%zu: replace would change the identity of '%s' (to %s %s::%s%s%s%s); "
            "use remove and add, or keep its %s\n",
            resolver->name, operation->line, operation->target,
            bone_declaration_kind_word(item->kind), declaration->module, item->name,
            item->stable[0] != '\0' ? " @stable(\"" : "", item->stable,
            item->stable[0] != '\0' ? "\")" : "",
            stable[0] != '\0' ? "@stable token" : "kind and name");
    }
}

static void bone_patch_resolve_add(BonePatchResolver *resolver, BonePatchOperation *operation) {
    const BoneDeclarationIndex *index = resolver->index;
    size_t first = BONE_PATCH_NONE;
    for (size_t file = 0; file < index->file_count; ++file) {
        if (strcmp(index->files[file].module, operation->target) == 0) {
            first = file;
            break;
        }
    }
    if (first == BONE_PATCH_NONE) {
        resolver->rejected = true;
        bone_text_appendf(resolver->errors,
            "bone: %s:%zu: no file of the package declares module '%s'\n",
            resolver->name, operation->line, operation->target);
        return;
    }
    operation->file = first;
    if (operation->in_path != NULL) {
        operation->file = BONE_PATCH_NONE;
        for (size_t file = 0; file < index->file_count; ++file) {
            if (bone_patch_path_matches(resolver->package, index->files[file].path,
                operation->in_path)) {
                operation->file = file;
                break;
            }
        }
        if (operation->file == BONE_PATCH_NONE
            || strcmp(index->files[operation->file].module, operation->target) != 0) {
            resolver->rejected = true;
            bone_text_appendf(resolver->errors,
                "bone: %s:%zu: '%s' is not a file of the package that declares module '%s'\n",
                resolver->name, operation->in_line, operation->in_path, operation->target);
            operation->file = BONE_PATCH_NONE;
            return;
        }
    }
    if (operation->after != NULL) {
        operation->after_declaration
            = bone_patch_resolve_one(resolver, operation->after_line, operation->after);
        if (operation->after_declaration == BONE_PATCH_NONE) return;
        const BoneIndexDeclaration *anchor = &index->declarations[operation->after_declaration];
        if (strcmp(anchor->module, operation->target) != 0) {
            resolver->rejected = true;
            bone_text_appendf(resolver->errors,
                "bone: %s:%zu: after target '%s' is not in module '%s'\n",
                resolver->name, operation->after_line, operation->after, operation->target);
            return;
        }
        if (operation->in_path != NULL && anchor->file != operation->file) {
            resolver->rejected = true;
            bone_text_appendf(resolver->errors,
                "bone: %s:%zu: after target '%s' is not in '%s'\n",
                resolver->name, operation->after_line, operation->after, operation->in_path);
            return;
        }
        operation->file = anchor->file;
    }
    if (!bone_patch_inspect_text(operation, operation->target)) resolver->out_of_memory = true;
}

static void bone_patch_resolve(BonePatchResolver *resolver, BonePatchOperations *operations) {
    for (size_t index = 0; index < operations->count && !resolver->out_of_memory; ++index) {
        BonePatchOperation *operation = &operations->items[index];
        if (operation->kind == BONE_PATCH_ADD) bone_patch_resolve_add(resolver, operation);
        else bone_patch_resolve_replace_or_remove(resolver, operation);
    }
    for (size_t index = 0; index < operations->count; ++index) {
        const BonePatchOperation *operation = &operations->items[index];
        if (operation->declaration == BONE_PATCH_NONE) continue;
        for (size_t other = 0; other < operations->count; ++other) {
            const BonePatchOperation *peer = &operations->items[other];
            if (other < index && peer->declaration == operation->declaration) {
                resolver->rejected = true;
                bone_text_appendf(resolver->errors,
                    "bone: %s:%zu: operations at lines %zu and %zu both target '%s'\n",
                    resolver->name, operation->line, peer->line, operation->line,
                    operation->target);
            }
            if (peer->after_declaration == operation->declaration
                && operation->kind == BONE_PATCH_REMOVE) {
                resolver->rejected = true;
                bone_text_appendf(resolver->errors,
                    "bone: %s:%zu: cannot add after '%s', which line %zu removes\n",
                    resolver->name, peer->after_line, peer->after, operation->line);
            }
        }
    }
}

/* ---- Splicing -------------------------------------------------------------- */

/* The operation's text without leading blank lines or trailing whitespace. */
static void bone_patch_trimmed_text(const char *text, const char **start, size_t *length) {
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

static bool bone_patch_line_blank_at(const char *text, size_t length, size_t start, size_t *next) {
    size_t cursor = start;
    while (cursor < length && (text[cursor] == ' ' || text[cursor] == '\t'
        || text[cursor] == '\r')) ++cursor;
    if (cursor < length && text[cursor] != '\n') return false;
    *next = cursor < length ? cursor + 1 : cursor;
    return true;
}

/* The removal range of a declaration: its lines and one adjoining blank line. */
static void bone_patch_removal(const BoneIndexFile *file, const BoneIndexDeclaration *declaration,
    size_t *start, size_t *end) {
    const char *text = file->source.text;
    size_t length = file->source.length;
    size_t first = declaration->start;
    while (first > 0 && text[first - 1] != '\n') --first;
    size_t last = declaration->end;
    while (last < length && text[last] != '\n') ++last;
    if (last < length) ++last;
    size_t next;
    if (bone_patch_line_blank_at(text, length, last, &next) && next != last) {
        last = next;
    } else if (first > 0) {
        /* Last declaration of the file: drop the blank line above instead. */
        size_t previous = first - 1;
        while (previous > 0 && text[previous - 1] != '\n') --previous;
        if (bone_patch_line_blank_at(text, length, previous, &next) && next == first) {
            first = previous;
        }
    }
    *start = first;
    *end = last;
}

static int bone_patch_compare_edits(const void *left, const void *right) {
    const BonePatchEdit *a = left;
    const BonePatchEdit *b = right;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

static char *bone_patch_join(const char *before, const char *text, size_t length,
    const char *after) {
    BoneText joined = {0};
    bone_text_append_string(&joined, before);
    bone_text_append(&joined, text, length);
    bone_text_append_string(&joined, after);
    if (!bone_text_finish(&joined)) {
        bone_text_free(&joined);
        return NULL;
    }
    return joined.text;
}

/* Builds one file's spliced text; NULL with *overlap false means no memory. */
static char *bone_patch_splice_file(
    const BoneDeclarationIndex *index,
    const BonePatchOperations *operations,
    size_t file_index,
    bool *overlap
) {
    const BoneIndexFile *file = &index->files[file_index];
    *overlap = false;
    size_t count = 0;
    for (size_t position = 0; position < operations->count; ++position) {
        if (operations->items[position].file == file_index) ++count;
    }
    BonePatchEdit *edits = calloc(count, sizeof(*edits));
    if (edits == NULL) return NULL;
    size_t used = 0;
    bool complete = true;
    bool ends_with_newline = file->source.length != 0
        && file->source.text[file->source.length - 1] == '\n';
    for (size_t position = 0; position < operations->count && complete; ++position) {
        const BonePatchOperation *operation = &operations->items[position];
        if (operation->file != file_index) continue;
        BonePatchEdit *edit = &edits[used++];
        edit->order = position;
        const char *text = NULL;
        size_t length = 0;
        if (operation->text != NULL) bone_patch_trimmed_text(operation->text, &text, &length);
        if (operation->kind == BONE_PATCH_REMOVE) {
            bone_patch_removal(file, &index->declarations[operation->declaration],
                &edit->start, &edit->end);
            edit->text = bone_patch_copy("", 0);
        } else if (operation->kind == BONE_PATCH_REPLACE) {
            const BoneIndexDeclaration *declaration = &index->declarations[operation->declaration];
            edit->start = declaration->start;
            edit->end = declaration->end;
            edit->text = bone_patch_copy(text, length);
        } else if (operation->after_declaration != BONE_PATCH_NONE) {
            const BoneIndexDeclaration *anchor = &index->declarations[operation->after_declaration];
            edit->start = edit->end = anchor->end;
            edit->text = bone_patch_join("\n\n", text, length, "");
        } else {
            edit->start = edit->end = file->source.length;
            edit->text = bone_patch_join(ends_with_newline ? "\n" : "\n\n", text, length, "\n");
        }
        complete = edit->text != NULL;
    }
    char *result = NULL;
    if (complete) {
        qsort(edits, used, sizeof(*edits), bone_patch_compare_edits);
        BoneText spliced = {0};
        size_t cursor = 0;
        for (size_t position = 0; position < used; ++position) {
            if (edits[position].start < cursor) {
                *overlap = true;
                break;
            }
            bone_text_append(&spliced, file->source.text + cursor, edits[position].start - cursor);
            bone_text_append_string(&spliced, edits[position].text);
            cursor = edits[position].end;
        }
        if (!*overlap) {
            bone_text_append(&spliced, file->source.text + cursor, file->source.length - cursor);
            if (bone_text_finish(&spliced)) result = spliced.text;
            else bone_text_free(&spliced);
        } else {
            bone_text_free(&spliced);
        }
    }
    for (size_t position = 0; position < used; ++position) free(edits[position].text);
    free(edits);
    return result;
}

/* Formats text in place when the formatter accepts it; false only on exhaustion. */
static bool bone_patch_format(char **text, const char *path) {
    BoneSource source;
    if (!bone_source_from_text(&source, path, *text)) return false;
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    bool accepted = bone_format_source(&source, &formatted, &diagnostics);
    bool exhausted = diagnostics.allocation_failed || (!accepted && diagnostics.count == 0);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "BONE-INTERNAL-001") == 0) exhausted = true;
    }
    if (accepted && !exhausted) {
        free(*text);
        *text = formatted.text;
        bone_formatted_init(&formatted);
    }
    bone_formatted_free(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_source_free(&source);
    return !exhausted;
}

/* ---- Driver ---------------------------------------------------------------- */

void bone_patch_result_init(BonePatchResult *result) {
    memset(result, 0, sizeof(*result));
}

void bone_patch_result_free(BonePatchResult *result) {
    if (result->texts != NULL) {
        for (size_t index = 0; index < result->file_count; ++index) free(result->texts[index]);
    }
    free(result->texts);
    free(result->output);
    free(result->broken);
    bone_patch_result_init(result);
}

static void bone_patch_render_failure(FILE *errors, const BoneCompilationSession *session) {
    (void)bone_compilation_diagnostics_render_human(errors, session);
    const char *limit = bone_compilation_resource_limit(session);
    if (limit != NULL) {
        fprintf(errors, "bone: compilation stopped at a compiler resource limit: %s\n", limit);
    } else if (bone_compilation_diagnostic_count(session) == 0) {
        const char *error = bone_compilation_error(session);
        fprintf(errors, "bone: %s\n", error != NULL ? error
            : "compilation stopped because the compiler ran out of memory");
    }
}

static BoneCompilationSession *bone_patch_compile(
    const BonePackage *package,
    const char *const *texts,
    const char **paths,
    BoneCompilationOutcome *outcome
) {
    *outcome = BONE_COMPILATION_RESOURCE_FAILED;
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) return NULL;
    for (size_t index = 0; index < package->file_count; ++index) {
        paths[index] = package->files[index].path;
    }
    *outcome = bone_compilation_compile_files(session, package->path, package->is_directory,
        package->file_count, paths, texts);
    return session;
}

static const BoneIndexDeclaration *bone_patch_find_new(
    const BoneDeclarationIndex *index,
    const char *module,
    const BonePatchItem *item
) {
    for (size_t position = 0; position < index->declaration_count; ++position) {
        const BoneIndexDeclaration *declaration = &index->declarations[position];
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

static const BoneIndexDeclaration *bone_patch_find_id(
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *old_declaration
) {
    for (size_t position = 0; position < index->declaration_count; ++position) {
        const BoneIndexDeclaration *declaration = &index->declarations[position];
        if (declaration->has_id && old_declaration->has_id
            && declaration->id.high == old_declaration->id.high
            && declaration->id.low == old_declaration->id.low) return declaration;
    }
    return NULL;
}

static void bone_patch_report_operations(
    BoneText *out,
    const BonePackage *package,
    const BonePatchOperations *operations,
    const BoneDeclarationIndex *old_index,
    const BoneDeclarationIndex *new_index
) {
    for (size_t position = 0; position < operations->count; ++position) {
        const BonePatchOperation *operation = &operations->items[position];
        if (operation->kind == BONE_PATCH_ADD) {
            const char *path = bone_patch_relative(package, old_index->files[operation->file].path);
            for (size_t item = 0; item < operation->item_count; ++item) {
                const BoneIndexDeclaration *added = bone_patch_find_new(new_index,
                    operation->target, &operation->items[item]);
                bone_text_append_string(out, "added    ");
                if (added != NULL) bone_patch_declaration_text(out, added);
                else bone_text_appendf(out, "%s %s::%s",
                    bone_declaration_kind_word(operation->items[item].kind), operation->target,
                    operation->items[item].name);
                bone_text_appendf(out, "  in %s", path);
                if (added != NULL) bone_text_appendf(out, "  new fp:%s", added->fingerprint);
                bone_text_append_string(out, "\n");
            }
            continue;
        }
        const BoneIndexDeclaration *declaration = &old_index->declarations[operation->declaration];
        bone_text_append_string(out,
            operation->kind == BONE_PATCH_REPLACE ? "replaced " : "removed  ");
        bone_patch_declaration_text(out, declaration);
        bone_text_appendf(out, "  base fp:%s", declaration->fingerprint);
        if (operation->kind == BONE_PATCH_REPLACE) {
            const BoneIndexDeclaration *replaced = bone_patch_find_id(new_index, declaration);
            if (replaced != NULL) bone_text_appendf(out, "  new fp:%s", replaced->fingerprint);
        }
        bone_text_append_string(out, "\n");
    }
}

BonePatchStatus bone_patch_apply(
    const BonePackage *package,
    const char *patch,
    size_t patch_length,
    const char *patch_name,
    bool dry_run,
    bool check_behavior,
    uint64_t seed,
    BonePatchResult *result,
    FILE *errors
) {
    if (package == NULL || patch == NULL || patch_name == NULL || result == NULL
        || errors == NULL) return BONE_PATCH_NO_MEMORY;
    bone_patch_result_free(result);
    BoneText messages = {0};
    BonePatchOperations operations = {0};
    BonePatchStatus status = BONE_PATCH_APPLIED;
    BoneCompilationSession *old_session = NULL;
    BoneCompilationSession *new_session = NULL;
    BoneDeclarationIndex old_index;
    BoneDeclarationIndex new_index;
    bone_declaration_index_init(&old_index);
    bone_declaration_index_init(&new_index);
    const char **paths = NULL;
    const char **texts = NULL;
    char **changed = NULL;
    size_t file_count = package->file_count;
    BoneText out = {0};
    BoneText broken = {0};
    BoneContractDiffOptions report = {.source = BONE_DIFF_SOURCE_NONE, .newly_broken = &broken};

    BonePatchSyntax syntax = {.name = patch_name, .errors = &messages};
    if (!bone_patch_parse(patch, patch_length, &syntax, &operations)) {
        status = syntax.out_of_memory ? BONE_PATCH_NO_MEMORY : BONE_PATCH_SYNTAX_ERROR;
        goto finish;
    }

    paths = calloc(file_count + 1, sizeof(*paths));
    texts = calloc(file_count + 1, sizeof(*texts));
    changed = calloc(file_count + 1, sizeof(*changed));
    if (paths == NULL || texts == NULL || changed == NULL) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }
    for (size_t index = 0; index < file_count; ++index) {
        texts[index] = package->files[index].source.text;
    }
    BoneCompilationOutcome outcome;
    old_session = bone_patch_compile(package, texts, paths, &outcome);
    if (old_session == NULL) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        bone_text_appendf(&messages, "bone: '%s' does not check; the patch was not applied\n",
            package->path);
        if (!bone_text_finish(&messages)) {
            status = BONE_PATCH_NO_MEMORY;
            goto finish;
        }
        fputs(messages.text, errors);
        messages.length = 0;
        bone_patch_render_failure(errors, old_session);
        status = BONE_PATCH_REJECTED;
        goto finish;
    }
    if (!bone_compilation_declaration_index(old_session, &old_index)) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }

    BonePatchResolver resolver = {
        .package = package,
        .index = &old_index,
        .name = patch_name,
        .errors = &messages,
    };
    bone_patch_resolve(&resolver, &operations);
    if (resolver.out_of_memory || messages.failed) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }
    if (resolver.rejected) {
        bone_text_append_string(&messages, "bone: patch rejected; nothing was written\n");
        status = BONE_PATCH_REJECTED;
        goto finish;
    }

    for (size_t index = 0; index < file_count; ++index) {
        bool touched = false;
        for (size_t position = 0; position < operations.count; ++position) {
            if (operations.items[position].file == index) touched = true;
        }
        if (!touched) continue;
        bool overlap;
        changed[index] = bone_patch_splice_file(&old_index, &operations, index, &overlap);
        if (overlap) {
            bone_text_appendf(&messages, "bone: operations overlap in '%s'; patch rejected\n",
                package->files[index].path);
            status = BONE_PATCH_REJECTED;
            goto finish;
        }
        if (changed[index] == NULL || !bone_patch_format(&changed[index],
            package->files[index].path)) {
            status = BONE_PATCH_NO_MEMORY;
            goto finish;
        }
        texts[index] = changed[index];
    }

    new_session = bone_patch_compile(package, texts, paths, &outcome);
    if (new_session == NULL) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        fputs("bone: the patched package does not check; nothing was written\n"
            "bone: positions below refer to the patched text\n", errors);
        bone_patch_render_failure(errors, new_session);
        status = BONE_PATCH_REJECTED;
        goto finish;
    }
    if (!bone_compilation_declaration_index(new_session, &new_index)) {
        status = BONE_PATCH_NO_MEMORY;
        goto finish;
    }

    bone_patch_report_operations(&out, package, &operations, &old_index, &new_index);
    for (size_t index = 0; index < file_count; ++index) {
        const BoneSource *source = &package->files[index].source;
        if (changed[index] == NULL || (strlen(changed[index]) == source->length
            && memcmp(changed[index], source->text, source->length) == 0)) {
            free(changed[index]);
            changed[index] = NULL;
            continue;
        }
        bone_text_appendf(&out, "%s %s\n", dry_run ? "dry run, would write" : "wrote",
            package->files[index].path);
    }
    bone_text_append_string(&out, "\n");
    if (check_behavior) {
        report.behavior = bone_behavior_open(bone_compilation_program(old_session),
            bone_compilation_program(new_session), seed);
        if (report.behavior == NULL) {
            status = BONE_PATCH_NO_MEMORY;
            goto finish;
        }
    }
    if (!bone_contract_diff_render(&out, &old_index, &new_index, &report)
        || !bone_text_finish(&out) || (broken.length != 0 && !bone_text_finish(&broken))) {
        status = BONE_PATCH_NO_MEMORY;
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
    if (messages.length != 0 && bone_text_finish(&messages)) fputs(messages.text, errors);
    if (status == BONE_PATCH_NO_MEMORY) fputs("bone: out of memory while applying the patch\n", errors);
    bone_text_free(&messages);
    bone_text_free(&out);
    bone_behavior_close(report.behavior);
    bone_text_free(&broken);
    if (changed != NULL) {
        for (size_t index = 0; index < file_count; ++index) free(changed[index]);
    }
    free(changed);
    free(paths);
    free(texts);
    bone_declaration_index_free(&old_index);
    bone_declaration_index_free(&new_index);
    bone_compilation_free(old_session);
    bone_compilation_free(new_session);
    bone_patch_operations_free(&operations);
    return status;
}

bool bone_patch_read_stream(FILE *stream, char **text, size_t *length) {
    BoneText buffer = {0};
    char chunk[16384];
    size_t received;
    while ((received = fread(chunk, 1, sizeof(chunk), stream)) != 0) {
        bone_text_append(&buffer, chunk, received);
    }
    if (ferror(stream) || !bone_text_finish(&buffer)) {
        bone_text_free(&buffer);
        return false;
    }
    *text = buffer.text;
    *length = buffer.length;
    return true;
}
