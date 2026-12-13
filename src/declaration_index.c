#include "sol/declaration_index.h"

#include "sol/diagnostic.h"
#include "sol/formatter.h"
#include "sol/lexer.h"
#include "sol/parser.h"
#include "sol/sha256.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool sol_text_reserve(SolText *text, size_t additional) {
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

void sol_text_append(SolText *text, const char *bytes, size_t length) {
    if (!sol_text_reserve(text, length)) return;
    if (length != 0) memcpy(text->text + text->length, bytes, length);
    text->length += length;
    text->text[text->length] = '\0';
}

void sol_text_append_string(SolText *text, const char *string) {
    sol_text_append(text, string, strlen(string));
}

void sol_text_appendf(SolText *text, const char *format, ...) {
    if (text->failed) return;
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0) {
        text->failed = true;
    } else if (sol_text_reserve(text, (size_t)needed)) {
        (void)vsnprintf(text->text + text->length, (size_t)needed + 1, format, arguments);
        text->length += (size_t)needed;
    }
    va_end(arguments);
}

bool sol_text_finish(SolText *text) {
    if (text->failed) return false;
    if (text->text == NULL) {
        text->text = malloc(1);
        if (text->text == NULL) {
            text->failed = true;
            return false;
        }
        text->text[0] = '\0';
        text->capacity = 1;
    }
    return true;
}

void sol_text_free(SolText *text) {
    free(text->text);
    memset(text, 0, sizeof(*text));
}

typedef enum {
    SOL_INDEX_PARSE_OK,
    SOL_INDEX_PARSE_REJECTED,
    SOL_INDEX_PARSE_NO_MEMORY,
} SolIndexParseResult;

static void sol_index_file_reset(SolIndexFile *file) {
    if (file->source_live) sol_source_free(&file->source);
    sol_tokens_free(&file->tokens);
    sol_syntax_tree_free(&file->tree);
    file->source_live = false;
    sol_tokens_init(&file->tokens);
    sol_syntax_tree_init(&file->tree);
}

static SolIndexParseResult sol_index_file_parse(
    SolIndexFile *file,
    const char *text
) {
    sol_index_file_reset(file);
    if (!sol_source_from_text(&file->source, file->path, text)) {
        return SOL_INDEX_PARSE_NO_MEMORY;
    }
    file->source_live = true;
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    SolIndexParseResult result = SOL_INDEX_PARSE_OK;
    bool lexed = sol_lex(&file->source, &file->tokens, &diagnostics);
    if (diagnostics.allocation_failed) {
        result = SOL_INDEX_PARSE_NO_MEMORY;
    } else if (sol_diagnostics_has_errors(&diagnostics)) {
        result = SOL_INDEX_PARSE_REJECTED;
    } else if (!lexed) {
        result = SOL_INDEX_PARSE_NO_MEMORY;
    } else if (!sol_parse(&file->source, &file->tokens, &file->tree, &diagnostics)) {
        result = SOL_INDEX_PARSE_NO_MEMORY;
    } else if (sol_diagnostics_has_errors(&diagnostics)) {
        result = SOL_INDEX_PARSE_REJECTED;
    }
    sol_diagnostics_free(&diagnostics);
    return result;
}

/* Prefers the canonical formatter layout and falls back to the author's text. */
static bool sol_index_file_load(
    SolIndexFile *file,
    const SolSource *original,
    size_t expected_items
) {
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
        SolIndexParseResult result = sol_index_file_parse(file, formatted.text);
        sol_formatted_free(&formatted);
        if (result == SOL_INDEX_PARSE_NO_MEMORY) return false;
        if (result == SOL_INDEX_PARSE_OK && file->tree.item_count == expected_items) {
            file->formatted = true;
            return true;
        }
    }
    sol_formatted_free(&formatted);
    file->formatted = false;
    /* The package compiled, so its own text parses; anything else is exhaustion. */
    return sol_index_file_parse(file, original->text) == SOL_INDEX_PARSE_OK;
}

size_t sol_declaration_token_at(const SolTokens *tokens, size_t offset) {
    size_t low = 0;
    size_t high = tokens->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (tokens->items[middle].span.start < offset) low = middle + 1;
        else high = middle;
    }
    return low;
}

bool sol_declaration_is_doc_comment(const SolSource *source, SolToken token) {
    return token.kind == SOL_TOKEN_LINE_COMMENT
        && token.span.end - token.span.start >= 3
        && memcmp(source->text + token.span.start, "///", 3) == 0;
}

/* Extends a declaration start over the `///` lines directly above it. */
static size_t sol_index_doc_start(const SolIndexFile *file, size_t start) {
    const SolToken *tokens = file->tokens.items;
    size_t index = sol_declaration_token_at(&file->tokens, start);
    size_t result = start;
    while (index > 0) {
        size_t cursor = index;
        while (cursor > 0 && tokens[cursor - 1].kind == SOL_TOKEN_WHITESPACE) --cursor;
        if (cursor == 0 || tokens[cursor - 1].kind != SOL_TOKEN_NEWLINE) break;
        --cursor;
        while (cursor > 0 && tokens[cursor - 1].kind == SOL_TOKEN_WHITESPACE) --cursor;
        if (cursor == 0 || !sol_declaration_is_doc_comment(&file->source, tokens[cursor - 1])) {
            break;
        }
        --cursor;
        size_t before = cursor;
        while (before > 0 && tokens[before - 1].kind == SOL_TOKEN_WHITESPACE) --before;
        if (before > 0 && tokens[before - 1].kind != SOL_TOKEN_NEWLINE) break;
        result = tokens[cursor].span.start;
        index = cursor;
    }
    return result;
}

static bool sol_index_add_hole(SolDeclarationIndex *index, SolSpan hole) {
    if (index->hole_count == index->hole_capacity) {
        size_t capacity = index->hole_capacity == 0 ? 16 : index->hole_capacity;
        if (capacity > SIZE_MAX / 2 / sizeof(*index->holes)) return false;
        capacity *= 2;
        SolSpan *grown = realloc(index->holes, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        index->holes = grown;
        index->hole_capacity = capacity;
    }
    index->holes[index->hole_count++] = hole;
    return true;
}

static bool sol_index_add_body(
    SolDeclarationIndex *index,
    const SolSyntaxTree *tree,
    SolExprId body
) {
    if (body == SOL_AST_NONE || body >= tree->expression_count) return true;
    return sol_index_add_hole(index, tree->expressions[body].span);
}

static bool sol_index_collect_holes(
    SolDeclarationIndex *index,
    const SolSyntaxTree *tree,
    const SolSyntaxItem *item
) {
    if (item->kind == SOL_ITEM_FUNCTION) return sol_index_add_body(index, tree, item->body);
    if (item->kind == SOL_ITEM_CAPABILITY) {
        size_t steps = 0;
        for (SolCapabilityMemberId member = item->first_member;
             member != SOL_AST_NONE && member < tree->capability_member_count
                 && steps++ < tree->capability_member_count;
             member = tree->capability_members[member].next) {
            if (!sol_index_add_body(index, tree, tree->capability_members[member].body)) {
                return false;
            }
        }
    } else if (item->kind == SOL_ITEM_TRAIT || item->kind == SOL_ITEM_IMPLEMENTATION) {
        size_t steps = 0;
        for (SolTraitMethodId method = item->first_trait_method;
             method != SOL_AST_NONE && method < tree->trait_method_count
                 && steps++ < tree->trait_method_count;
             method = tree->trait_methods[method].next) {
            if (!sol_index_add_body(index, tree, tree->trait_methods[method].body)) {
                return false;
            }
        }
    }
    return true;
}

static bool sol_index_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

/* Copies a span with whitespace runs collapsed to one space (or removed). */
static char *sol_index_copy_collapsed(const SolSource *source, SolSpan span, bool keep_spaces) {
    SolText text = {0};
    bool pending = false;
    for (size_t cursor = span.start; cursor < span.end; ++cursor) {
        char byte = source->text[cursor];
        if (sol_index_space(byte)) {
            pending = text.length != 0;
            continue;
        }
        if (pending && keep_spaces) sol_text_append(&text, " ", 1);
        pending = false;
        sol_text_append(&text, &byte, 1);
    }
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return NULL;
    }
    return text.text;
}

static char *sol_index_copy_bytes(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

char *sol_declaration_item_name(const SolSource *source, const SolSyntaxItem *item) {
    if (item->kind == SOL_ITEM_TEST) {
        return sol_index_copy_bytes(source->text + item->name.start,
            item->name.end - item->name.start);
    }
    SolSpan name = item->name;
    /* An implementation is named from its keyword: drop it. */
    static const char keyword[] = "implementation";
    size_t keyword_length = sizeof(keyword) - 1;
    if (item->kind == SOL_ITEM_IMPLEMENTATION && name.end - name.start > keyword_length
        && memcmp(source->text + name.start, keyword, keyword_length) == 0
        && sol_index_space(source->text[name.start + keyword_length])) {
        name.start += keyword_length;
    }
    return sol_index_copy_collapsed(source, name, true);
}

char *sol_declaration_item_stable(const SolSource *source, const SolSyntaxItem *item) {
    if (item->stable_identity.end < item->stable_identity.start + 2) {
        return sol_index_copy_bytes("", 0);
    }
    return sol_index_copy_bytes(source->text + item->stable_identity.start + 1,
        item->stable_identity.end - item->stable_identity.start - 2);
}

static void sol_index_fingerprint(SolIndexDeclaration *declaration) {
    static const char digits[] = "0123456789abcdef";
    unsigned char digest[SOL_SHA256_DIGEST_SIZE];
    sol_sha256(declaration->text, declaration->text_length, digest);
    for (size_t index = 0; index < 8; ++index) {
        declaration->fingerprint[index * 2] = digits[digest[index] >> 4];
        declaration->fingerprint[index * 2 + 1] = digits[digest[index] & 15];
    }
    declaration->fingerprint[16] = '\0';
}

static bool sol_index_collect(
    SolDeclarationIndex *index,
    size_t file_index,
    const SolHirModule *hir,
    size_t package_item_start
) {
    const SolIndexFile *file = &index->files[file_index];
    const SolSyntaxTree *tree = &file->tree;
    for (size_t item_index = 0; item_index < tree->item_count; ++item_index) {
        const SolSyntaxItem *item = &tree->items[item_index];
        SolIndexDeclaration *declaration = &index->declarations[index->declaration_count++];
        *declaration = (SolIndexDeclaration){
            .file = file_index,
            .item = item_index,
            .kind = item->kind,
            .module = file->module,
            .is_public = item->is_public,
            .is_entrypoint = item->is_entrypoint,
            .start = sol_index_doc_start(file, item->span.start),
            .end = item->span.end,
            .code_start = item->span.start,
            .first_hole = index->hole_count,
        };
        if (!sol_index_collect_holes(index, tree, item)) return false;
        declaration->hole_count = index->hole_count - declaration->first_hole;
        declaration->name = sol_declaration_item_name(&file->source, item);
        if (declaration->name == NULL) return false;
        if (item->stable_identity.end > item->stable_identity.start + 1) {
            declaration->stable = sol_declaration_item_stable(&file->source, item);
            if (declaration->stable == NULL) return false;
        }
        size_t package_item = package_item_start + item_index;
        if (hir != NULL && package_item < hir->definition_count
            && hir->definitions[package_item].syntax_item == package_item) {
            declaration->has_id = true;
            declaration->id = hir->definitions[package_item].semantic_id;
        }
        declaration->text_length = declaration->end - declaration->start + 1;
        declaration->text = malloc(declaration->text_length + 1);
        if (declaration->text == NULL) return false;
        memcpy(declaration->text, file->source.text + declaration->start,
            declaration->text_length - 1);
        declaration->text[declaration->text_length - 1] = '\n';
        declaration->text[declaration->text_length] = '\0';
        sol_index_fingerprint(declaration);
    }
    return true;
}

void sol_declaration_index_init(SolDeclarationIndex *index) {
    memset(index, 0, sizeof(*index));
}

void sol_declaration_index_free(SolDeclarationIndex *index) {
    for (size_t position = 0; position < index->file_count; ++position) {
        SolIndexFile *file = &index->files[position];
        if (file->source_live) sol_source_free(&file->source);
        sol_tokens_free(&file->tokens);
        sol_syntax_tree_free(&file->tree);
        free(file->module);
    }
    for (size_t position = 0; position < index->declaration_count; ++position) {
        free(index->declarations[position].name);
        free(index->declarations[position].stable);
        free(index->declarations[position].text);
    }
    free(index->files);
    free(index->declarations);
    free(index->holes);
    sol_declaration_index_init(index);
}

bool sol_declaration_index_build(
    SolDeclarationIndex *index,
    const SolPackage *package,
    const SolHirModule *hir
) {
    if (index == NULL || package == NULL) return false;
    sol_declaration_index_free(index);
    bool complete = true;
    if (package->file_count != 0) {
        index->files = calloc(package->file_count, sizeof(*index->files));
        complete = index->files != NULL;
    }
    for (size_t position = 0; complete && position < package->file_count; ++position) {
        SolIndexFile *file = &index->files[position];
        sol_tokens_init(&file->tokens);
        sol_syntax_tree_init(&file->tree);
        file->path = package->files[position].path;
        index->file_count = position + 1;
        complete = sol_index_file_load(file, &package->files[position].source,
            package->files[position].item_count);
        if (complete) {
            file->module = sol_index_copy_collapsed(&file->source, file->tree.module_name, false);
            complete = file->module != NULL;
        }
    }
    size_t item_total = 0;
    for (size_t position = 0; complete && position < index->file_count; ++position) {
        item_total += index->files[position].tree.item_count;
    }
    if (complete && item_total != 0) {
        index->declarations = calloc(item_total, sizeof(*index->declarations));
        complete = index->declarations != NULL;
    }
    for (size_t position = 0; complete && position < index->file_count; ++position) {
        /* Item counts differ only if the view text fell out of step with the
           checked package; identities are then withheld for that file. */
        const SolHirModule *file_hir
            = index->files[position].tree.item_count == package->files[position].item_count
            ? hir : NULL;
        complete = sol_index_collect(index, position, file_hir,
            package->files[position].item_start);
    }
    if (!complete) sol_declaration_index_free(index);
    return complete;
}

const char *sol_declaration_kind_word(SolItemKind kind) {
    switch (kind) {
        case SOL_ITEM_RECORD: return "record";
        case SOL_ITEM_ENUM: return "enum";
        case SOL_ITEM_TYPE: return "type";
        case SOL_ITEM_CAPABILITY: return "capability";
        case SOL_ITEM_FUNCTION: return "function";
        case SOL_ITEM_TRAIT: return "trait";
        case SOL_ITEM_IMPLEMENTATION: return "implementation";
        case SOL_ITEM_TEST: return "test";
    }
    return "declaration";
}

/* Parses a kind word; false when word (of length length) names no kind. */
static bool sol_declaration_kind_parse(const char *word, size_t length, SolItemKind *kind) {
    static const SolItemKind kinds[] = {
        SOL_ITEM_RECORD, SOL_ITEM_ENUM, SOL_ITEM_TYPE, SOL_ITEM_CAPABILITY,
        SOL_ITEM_FUNCTION, SOL_ITEM_TRAIT, SOL_ITEM_IMPLEMENTATION, SOL_ITEM_TEST,
    };
    for (size_t position = 0; position < sizeof(kinds) / sizeof(kinds[0]); ++position) {
        const char *candidate = sol_declaration_kind_word(kinds[position]);
        if (strlen(candidate) == length && memcmp(candidate, word, length) == 0) {
            *kind = kinds[position];
            return true;
        }
    }
    return false;
}

const SolSyntaxItem *sol_declaration_item(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration
) {
    return &index->files[declaration->file].tree.items[declaration->item];
}

bool sol_declaration_in_body(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration,
    size_t offset
) {
    for (size_t hole = 0; hole < declaration->hole_count; ++hole) {
        SolSpan span = index->holes[declaration->first_hole + hole];
        if (offset >= span.start && offset < span.end) return true;
    }
    return false;
}

void sol_declaration_append_id(SolText *text, SolSemanticId id) {
    sol_text_appendf(text, "sem:1:%016llx%016llx",
        (unsigned long long)id.high, (unsigned long long)id.low);
}

void sol_declaration_append_path(SolText *text, const SolIndexDeclaration *declaration) {
    sol_text_append_string(text, declaration->module);
    sol_text_append_string(text, "::");
    sol_text_append_string(text, declaration->name);
}

void sol_declaration_append_header(SolText *text, const SolIndexDeclaration *declaration) {
    sol_text_appendf(text, "// %s ", sol_declaration_kind_word(declaration->kind));
    sol_declaration_append_path(text, declaration);
    sol_text_append_string(text, "  ");
    if (declaration->has_id) sol_declaration_append_id(text, declaration->id);
    else sol_text_append_string(text, "sem:unavailable");
    sol_text_appendf(text, "  base fp:%s\n", declaration->fingerprint);
}

static bool sol_index_hex_digit(char byte, unsigned int *value) {
    if (byte >= '0' && byte <= '9') *value = (unsigned int)(byte - '0');
    else if (byte >= 'a' && byte <= 'f') *value = (unsigned int)(byte - 'a' + 10);
    else if (byte >= 'A' && byte <= 'F') *value = (unsigned int)(byte - 'A' + 10);
    else return false;
    return true;
}

static bool sol_index_parse_id(const char *text, size_t length, SolSemanticId *id) {
    if (length != 32) return false;
    uint64_t parts[2] = {0, 0};
    for (size_t position = 0; position < 32; ++position) {
        unsigned int digit;
        if (!sol_index_hex_digit(text[position], &digit)) return false;
        parts[position / 16] = parts[position / 16] << 4 | digit;
    }
    id->high = parts[0];
    id->low = parts[1];
    return true;
}

/* Compares a target name with a declaration name; test labels may omit quotes. */
static bool sol_index_name_matches(
    const SolIndexDeclaration *declaration,
    const char *name,
    size_t length
) {
    size_t declared = strlen(declaration->name);
    if (declared == length && memcmp(declaration->name, name, length) == 0) return true;
    return declaration->kind == SOL_ITEM_TEST && declared == length + 2
        && memcmp(declaration->name + 1, name, length) == 0;
}

typedef struct {
    enum { SOL_TARGET_PATH, SOL_TARGET_STABLE, SOL_TARGET_ID, SOL_TARGET_INVALID } form;
    bool has_kind;
    SolItemKind kind;
    const char *module;
    size_t module_length;
    const char *name;
    size_t name_length;
    SolSemanticId id;
} SolIndexTarget;

static SolIndexTarget sol_index_parse_target(const char *target) {
    SolIndexTarget parsed = {.form = SOL_TARGET_INVALID};
    while (*target == ' ' || *target == '\t') ++target;
    size_t length = strlen(target);
    while (length != 0 && (target[length - 1] == ' ' || target[length - 1] == '\t'
        || target[length - 1] == '\n' || target[length - 1] == '\r')) --length;
    if (length > 7 && memcmp(target, "stable:", 7) == 0) {
        parsed.form = SOL_TARGET_STABLE;
        parsed.name = target + 7;
        parsed.name_length = length - 7;
        return parsed;
    }
    if (length > 6 && memcmp(target, "sem:1:", 6) == 0) {
        if (sol_index_parse_id(target + 6, length - 6, &parsed.id)) parsed.form = SOL_TARGET_ID;
        return parsed;
    }
    size_t word = 0;
    while (word < length && target[word] != ' ' && target[word] != '\t') ++word;
    if (word < length && sol_declaration_kind_parse(target, word, &parsed.kind)) {
        parsed.has_kind = true;
        target += word;
        length -= word;
        while (length != 0 && (*target == ' ' || *target == '\t')) {
            ++target;
            --length;
        }
    }
    for (size_t position = 0; position + 1 < length; ++position) {
        if (target[position] == ':' && target[position + 1] == ':') {
            parsed.form = SOL_TARGET_PATH;
            parsed.module = target;
            parsed.module_length = position;
            parsed.name = target + position + 2;
            parsed.name_length = length - position - 2;
            break;
        }
    }
    return parsed;
}

static bool sol_index_target_matches(
    const SolIndexTarget *target,
    const SolIndexDeclaration *declaration
) {
    switch (target->form) {
        case SOL_TARGET_STABLE:
            return declaration->stable != NULL
                && strlen(declaration->stable) == target->name_length
                && memcmp(declaration->stable, target->name, target->name_length) == 0;
        case SOL_TARGET_ID:
            return declaration->has_id && declaration->id.high == target->id.high
                && declaration->id.low == target->id.low;
        case SOL_TARGET_PATH:
            return (!target->has_kind || target->kind == declaration->kind)
                && strlen(declaration->module) == target->module_length
                && memcmp(declaration->module, target->module, target->module_length) == 0
                && sol_index_name_matches(declaration, target->name, target->name_length);
        case SOL_TARGET_INVALID:
            break;
    }
    return false;
}

size_t sol_declaration_resolve(
    const SolDeclarationIndex *index,
    const char *target,
    size_t *matches,
    size_t capacity
) {
    SolIndexTarget parsed = sol_index_parse_target(target);
    size_t count = 0;
    for (size_t position = 0; position < index->declaration_count; ++position) {
        if (!sol_index_target_matches(&parsed, &index->declarations[position])) continue;
        if (count < capacity) matches[count] = position;
        ++count;
    }
    return count;
}

static void sol_index_append_candidate(SolText *text, const SolIndexDeclaration *declaration) {
    sol_text_appendf(text, "  %s ", sol_declaration_kind_word(declaration->kind));
    sol_declaration_append_path(text, declaration);
    if (declaration->has_id) {
        sol_text_append_string(text, "  ");
        sol_declaration_append_id(text, declaration->id);
    }
    if (declaration->stable != NULL) {
        sol_text_appendf(text, "  stable:%s", declaration->stable);
    }
    sol_text_append_string(text, "\n");
}

void sol_declaration_append_candidates(
    SolText *text,
    const SolDeclarationIndex *index,
    const char *target
) {
    SolIndexTarget parsed = sol_index_parse_target(target);
    size_t listed = 0;
    /* Same name anywhere, then everything in the named module. */
    for (int pass = 0; pass < 2 && listed == 0; ++pass) {
        for (size_t position = 0; position < index->declaration_count; ++position) {
            const SolIndexDeclaration *declaration = &index->declarations[position];
            bool plausible = false;
            if (parsed.form == SOL_TARGET_PATH && pass == 0) {
                plausible = sol_index_name_matches(declaration, parsed.name, parsed.name_length);
            } else if (parsed.form == SOL_TARGET_PATH) {
                plausible = strlen(declaration->module) == parsed.module_length
                    && memcmp(declaration->module, parsed.module, parsed.module_length) == 0;
            } else if (parsed.form == SOL_TARGET_STABLE && pass == 0) {
                plausible = declaration->stable != NULL;
            }
            if (!plausible) continue;
            sol_index_append_candidate(text, declaration);
            ++listed;
        }
    }
}
