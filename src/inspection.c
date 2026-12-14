#include "sol/inspection.h"
#include "sol/parser.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} SolInspectionBuffer;

typedef struct {
    SolInspectionBuffer *output;
    const SolPackage *package;
    const SolSource *source;
    const SolSyntaxTree *syntax;
    const SolHirModule *hir;
    const SolTypeTable *types;
    const SolEffectTable *effects;
    const SolContractTable *contracts;
    const SolDiagnostics *diagnostics;
} SolInspector;

static bool sol_inspection_reserve(SolInspectionBuffer *buffer, size_t extra) {
    if (buffer->failed || buffer->length == SIZE_MAX
        || extra > SIZE_MAX - buffer->length - 1) {
        buffer->failed = true;
        return false;
    }
    size_t needed = buffer->length + extra + 1;
    if (needed <= buffer->capacity) return true;
    size_t capacity = buffer->capacity == 0 ? 4096 : buffer->capacity;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    char *grown = realloc(buffer->data, capacity);
    if (grown == NULL) {
        buffer->failed = true;
        return false;
    }
    buffer->data = grown;
    buffer->capacity = capacity;
    return true;
}

static void sol_inspection_bytes(SolInspectionBuffer *buffer, const char *data, size_t length) {
    if (!sol_inspection_reserve(buffer, length)) return;
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
}

static void sol_inspection_text(SolInspectionBuffer *buffer, const char *text) {
    sol_inspection_bytes(buffer, text, strlen(text));
}

static void sol_inspection_format(SolInspectionBuffer *buffer, const char *format, ...) {
    if (buffer->failed) return;
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (count < 0 || !sol_inspection_reserve(buffer, (size_t)count)) {
        buffer->failed = true;
        va_end(arguments);
        return;
    }
    (void)vsnprintf(buffer->data + buffer->length,
        buffer->capacity - buffer->length, format, arguments);
    va_end(arguments);
    buffer->length += (size_t)count;
}

static size_t sol_inspection_utf8(const unsigned char *text, size_t remaining) {
    unsigned char a = text[0];
    if (a < 0x80) return 1;
    if (remaining >= 2 && a >= 0xc2 && a <= 0xdf
        && text[1] >= 0x80 && text[1] <= 0xbf) return 2;
    if (remaining >= 3 && ((a == 0xe0 && text[1] >= 0xa0 && text[1] <= 0xbf)
        || (a >= 0xe1 && a <= 0xec && text[1] >= 0x80 && text[1] <= 0xbf)
        || (a == 0xed && text[1] >= 0x80 && text[1] <= 0x9f)
        || (a >= 0xee && a <= 0xef && text[1] >= 0x80 && text[1] <= 0xbf))
        && text[2] >= 0x80 && text[2] <= 0xbf) return 3;
    if (remaining >= 4 && ((a == 0xf0 && text[1] >= 0x90 && text[1] <= 0xbf)
        || (a >= 0xf1 && a <= 0xf3 && text[1] >= 0x80 && text[1] <= 0xbf)
        || (a == 0xf4 && text[1] >= 0x80 && text[1] <= 0x8f))
        && text[2] >= 0x80 && text[2] <= 0xbf
        && text[3] >= 0x80 && text[3] <= 0xbf) return 4;
    return 0;
}

static void sol_inspection_string_bytes(
    SolInspectionBuffer *buffer, const char *text, size_t length
) {
    sol_inspection_text(buffer, "\"");
    size_t index = 0;
    while (index < length) {
        const unsigned char *bytes = (const unsigned char *)text + index;
        size_t utf8 = sol_inspection_utf8(bytes, length - index);
        if (bytes[0] >= 0x80 && utf8 != 0) {
            sol_inspection_bytes(buffer, (const char *)bytes, utf8);
            index += utf8;
        } else {
            switch (bytes[0]) {
                case '"': sol_inspection_text(buffer, "\\\""); break;
                case '\\': sol_inspection_text(buffer, "\\\\"); break;
                case '\b': sol_inspection_text(buffer, "\\b"); break;
                case '\f': sol_inspection_text(buffer, "\\f"); break;
                case '\n': sol_inspection_text(buffer, "\\n"); break;
                case '\r': sol_inspection_text(buffer, "\\r"); break;
                case '\t': sol_inspection_text(buffer, "\\t"); break;
                default:
                    if (bytes[0] < 0x20 || bytes[0] >= 0x80) {
                        sol_inspection_format(buffer, "\\u%04x", (unsigned int)bytes[0]);
                    } else sol_inspection_bytes(buffer, (const char *)bytes, 1);
            }
            ++index;
        }
    }
    sol_inspection_text(buffer, "\"");
}

static void sol_inspection_string(SolInspectionBuffer *buffer, const char *text) {
    sol_inspection_string_bytes(buffer, text, strlen(text));
}

/* The file an aggregate offset lies in: the standard prelude, one of a
   directory package's files, or NULL for the one file of a file package. */
static const SolPackageFile *sol_inspection_file(const SolInspector *inspector, size_t offset) {
    const SolPackage *package = inspector->package;
    if (package->has_prelude && offset >= package->prelude.aggregate_start) {
        return &package->prelude;
    }
    return package->is_directory ? sol_package_file_at(package, offset) : NULL;
}

/* The length of a file package's one file, which the prelude follows. */
static size_t sol_inspection_single_length(const SolInspector *inspector) {
    const SolPackage *package = inspector->package;
    return package->has_prelude && package->prelude.aggregate_start != 0
        ? package->prelude.aggregate_start - 1 : package->source.length;
}

static bool sol_inspection_path_separator(char character) {
    return character == '/' || character == '\\';
}

static bool sol_inspection_path_prefix(const char *path, const char *root, size_t length) {
    for (size_t index = 0; index < length; ++index) {
        if (path[index] == root[index]) continue;
        if (!sol_inspection_path_separator(path[index])
            || !sol_inspection_path_separator(root[index])) return false;
    }
    return true;
}

static const char *sol_inspection_path(const SolInspector *inspector, const SolPackageFile *file) {
    const char *path = file == NULL ? inspector->package->source.path : file->path;
    if (file != NULL && file == &inspector->package->prelude) return path;
    if (inspector->package->is_directory) {
        size_t root = strlen(inspector->package->path);
        while (root != 0 && sol_inspection_path_separator(
                inspector->package->path[root - 1])) --root;
        if (sol_inspection_path_prefix(path, inspector->package->path, root)
            && sol_inspection_path_separator(path[root])) {
            return path + root + 1;
        }
    }
    const char *base = path;
    for (const char *cursor = path; *cursor != '\0'; ++cursor) {
        if (sol_inspection_path_separator(*cursor)) base = cursor + 1;
    }
    return base;
}

static void sol_inspection_path_string(
    SolInspectionBuffer *buffer, const SolInspector *inspector, const SolPackageFile *file
) {
    const char *path = sol_inspection_path(inspector, file);
    size_t length = strlen(path);
    char *normalized = malloc(length + 1);
    if (normalized == NULL) {
        buffer->failed = true;
        return;
    }
    for (size_t index = 0; index < length; ++index) {
        normalized[index] = path[index] == '\\' ? '/' : path[index];
    }
    normalized[length] = '\0';
    sol_inspection_string_bytes(buffer, normalized, length);
    free(normalized);
}

static void sol_inspection_span(SolInspector *inspector, SolSpan span) {
    const SolPackageFile *file = sol_inspection_file(inspector, span.start);
    size_t base = file == NULL ? 0 : file->aggregate_start;
    size_t length = file == NULL
        ? sol_inspection_single_length(inspector) : file->source.length;
    size_t start = span.start < base ? 0 : span.start - base;
    size_t end = span.end < base ? 0 : span.end - base;
    if (start > length) start = length;
    if (end > length) end = length;
    sol_inspection_text(inspector->output, "{\"file\":");
    sol_inspection_path_string(inspector->output, inspector, file);
    sol_inspection_format(inspector->output, ",\"start\":%zu,\"end\":%zu}", start, end);
}

static void sol_inspection_source_span(SolInspector *inspector, SolSpan span) {
    size_t start = span.start > inspector->source->length ? inspector->source->length : span.start;
    size_t end = span.end > inspector->source->length ? inspector->source->length : span.end;
    if (end < start) end = start;
    sol_inspection_string_bytes(inspector->output, inspector->source->text + start, end - start);
}

static void sol_inspection_semantic_id(SolInspector *inspector, SolDefId definition) {
    if (definition >= inspector->hir->definition_count) {
        sol_inspection_text(inspector->output, "null");
        return;
    }
    SolSemanticId id = inspector->hir->definitions[definition].semantic_id;
    sol_inspection_format(inspector->output, "\"sem:1:%016llx%016llx\"",
        (unsigned long long)id.high, (unsigned long long)id.low);
}

static const char *sol_inspection_item_kind(SolItemKind kind) {
    static const char *const names[] = {
        "record", "enum", "type", "capability", "function", "trait",
        "implementation", "test"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *sol_inspection_expr_kind(SolExprKind kind) {
    static const char *const names[] = {
        "error", "integer", "string", "bool", "unit", "path", "unary",
        "binary", "call", "field", "tuple", "record", "if", "match", "block",
        "try", "result", "old", "type_application", "collection",
        "iteration", "record_update"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *sol_inspection_pattern_kind(SolPatternKind kind) {
    static const char *const names[] = {
        "wildcard", "variant", "bool", "binding", "record", "tuple", "integer", "text"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *sol_inspection_type_kind(SolTypeKind kind) {
    static const char *const names[] = {
        "unknown", "error", "int64", "bool", "text", "unit", "nominal",
        "application", "function", "function_signature", "capability_operation",
        "variant", "never", "parameter", "self", "trait_method"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

/* A capability built from nothing holds the empty provenance: no authority. */
static void sol_inspection_provenance(SolInspectionBuffer *out, SolProvenanceId id) {
    if (id == SOL_PROVENANCE_NONE) sol_inspection_text(out, "null");
    else if (id == SOL_PROVENANCE_EMPTY) sol_inspection_text(out, "\"provenance:empty\"");
    else sol_inspection_format(out, "\"provenance:%zu\"", id);
}

static bool sol_inspection_type_has_semantic_definition(SolType type) {
    return type.kind == SOL_TYPE_NOMINAL || type.kind == SOL_TYPE_FUNCTION
        || type.kind == SOL_TYPE_SELF;
}

static void sol_inspection_type(SolInspector *inspector, SolType type) {
    sol_inspection_text(inspector->output, "{\"kind\":");
    sol_inspection_string(inspector->output, sol_inspection_type_kind(type.kind));
    sol_inspection_text(inspector->output, ",\"definition\":");
    if (sol_inspection_type_has_semantic_definition(type)) {
        sol_inspection_semantic_id(inspector, type.definition);
    } else sol_inspection_text(inspector->output, "null");
    sol_inspection_text(inspector->output, ",\"snapshotRef\":");
    if (type.kind == SOL_TYPE_APPLICATION) {
        sol_inspection_format(inspector->output, "\"type-app:%zu\"", type.definition);
    } else if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        sol_inspection_format(inspector->output, "\"signature:%zu\"", type.definition);
    } else if (type.kind == SOL_TYPE_CAPABILITY_OPERATION) {
        sol_inspection_format(inspector->output, "\"capability-member:%zu\"", type.definition);
    } else if (type.kind == SOL_TYPE_VARIANT) {
        sol_inspection_format(inspector->output, "\"variant:%zu\"", type.definition);
    } else if (type.kind == SOL_TYPE_TRAIT_METHOD) {
        sol_inspection_format(inspector->output, "\"trait-method:%zu\"", type.definition);
    } else if (type.kind == SOL_TYPE_PARAMETER) {
        sol_inspection_format(inspector->output, "\"type-parameter:%zu\"", type.definition);
    } else sol_inspection_text(inspector->output, "null");
    sol_inspection_text(inspector->output, "}");
}

static const char *sol_inspection_authority_kind(SolEffectAtomArgumentKind kind) {
    static const char *const names[] = {"none", "static", "parameter", "self", "error"};
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static void sol_inspection_atom(SolInspector *inspector, const SolEffectAtom *atom) {
    /* `fails<E>`: an inferred one has no spelling of its own in the source. */
    if (atom->argument_kind == SOL_EFFECT_ATOM_ERROR) {
        sol_inspection_text(inspector->output,
            "{\"name\":\"fails\",\"authority\":{\"kind\":\"error\",\"parameter\":null},"
            "\"error\":");
        sol_inspection_type(inspector, atom->error);
        sol_inspection_text(inspector->output, "}");
        return;
    }
    sol_inspection_text(inspector->output, "{\"name\":");
    sol_inspection_source_span(inspector, atom->name);
    sol_inspection_text(inspector->output, ",\"authority\":{\"kind\":");
    sol_inspection_string(inspector->output, sol_inspection_authority_kind(atom->argument_kind));
    sol_inspection_text(inspector->output, ",\"parameter\":");
    if (atom->argument_kind == SOL_EFFECT_ATOM_PARAMETER
        && atom->parameter < inspector->syntax->parameter_count) {
        sol_inspection_source_span(inspector, inspector->syntax->parameters[atom->parameter].name);
    } else sol_inspection_text(inspector->output, "null");
    sol_inspection_text(inspector->output, "}}");
}

static void sol_inspection_atoms(
    SolInspector *inspector, const SolEffectAtom *atoms, size_t count
) {
    sol_inspection_text(inspector->output, "[");
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) sol_inspection_text(inspector->output, ",");
        sol_inspection_atom(inspector, &atoms[index]);
    }
    sol_inspection_text(inspector->output, "]");
}

static void sol_inspection_base64(
    SolInspectionBuffer *output, const unsigned char *bytes, size_t length
) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    sol_inspection_text(output, "\"");
    for (size_t index = 0; index < length; index += 3) {
        uint32_t value = (uint32_t)bytes[index] << 16;
        size_t remaining = length - index;
        if (remaining > 1) value |= (uint32_t)bytes[index + 1] << 8;
        if (remaining > 2) value |= bytes[index + 2];
        char encoded[4] = {
            alphabet[(value >> 18) & 63], alphabet[(value >> 12) & 63],
            remaining > 1 ? alphabet[(value >> 6) & 63] : '=',
            remaining > 2 ? alphabet[value & 63] : '='
        };
        sol_inspection_bytes(output, encoded, sizeof(encoded));
    }
    sol_inspection_text(output, "\"");
}

static void sol_inspection_syntax(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"syntax\":{\"files\":[");
    /* The package's own files, its dependencies', then the standard prelude
       compiled with them. */
    size_t file_count = inspector->package->is_directory
        ? inspector->package->file_count + inspector->package->dependency_file_count : 1;
    size_t listed = file_count + (inspector->package->has_prelude ? 1u : 0u);
    for (size_t index = 0; index < listed; ++index) {
        bool prelude = index == file_count;
        const SolPackageFile *file = prelude ? &inspector->package->prelude
            : inspector->package->is_directory ? &inspector->package->files[index] : NULL;
        const char *text = file == NULL ? inspector->package->source.text : file->source.text;
        size_t length = file == NULL
            ? sol_inspection_single_length(inspector) : file->source.length;
        SolSpan module = file == NULL ? inspector->syntax->module_name : file->module_name;
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"path\":");
        sol_inspection_path_string(out, inspector, file);
        sol_inspection_format(out, ",\"byteLength\":%zu,\"sourceBase64\":", length);
        sol_inspection_base64(out, (const unsigned char *)text, length);
        sol_inspection_text(out, ",\"module\":");
        sol_inspection_source_span(inspector, module);
        sol_inspection_text(out, prelude ? ",\"prelude\":true}" : ",\"prelude\":false}");
    }
    sol_inspection_text(out, "],\"declarations\":[");
    for (size_t index = 0; index < inspector->syntax->item_count; ++index) {
        const SolSyntaxItem *item = &inspector->syntax->items[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"declaration:%zu\",\"semanticId\":", index);
        sol_inspection_semantic_id(inspector, index);
        sol_inspection_text(out, ",\"kind\":");
        sol_inspection_string(out, sol_inspection_item_kind(item->kind));
        sol_inspection_text(out, ",\"name\":"); sol_inspection_source_span(inspector, item->name);
        sol_inspection_text(out, ",\"span\":"); sol_inspection_span(inspector, item->span);
        sol_inspection_text(out, ",\"visibility\":");
        sol_inspection_string(out, item->is_public ? "public" : "private");
        sol_inspection_text(out, ",\"stableToken\":");
        if (item->stable_identity.start != item->stable_identity.end) {
            sol_inspection_source_span(inspector, item->stable_identity);
        } else sol_inspection_text(out, "null");
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"expressions\":[");
    for (size_t index = 0; index < inspector->syntax->expression_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"expr:%zu\",\"kind\":", index);
        sol_inspection_string(out, sol_inspection_expr_kind(inspector->syntax->expressions[index].kind));
        sol_inspection_text(out, ",\"span\":");
        sol_inspection_span(inspector, inspector->syntax->expressions[index].span);
        if (inspector->syntax->expressions[index].kind == SOL_EXPR_FIELD) {
            sol_inspection_format(out, ",\"base\":\"expr:%zu\"",
                inspector->syntax->expressions[index].as.field.base);
        } else if (inspector->syntax->expressions[index].kind == SOL_EXPR_MATCH) {
            const SolExpr *expression = &inspector->syntax->expressions[index];
            sol_inspection_format(out, ",\"scrutinee\":\"expr:%zu\",\"arms\":[",
                expression->as.match_expr.scrutinee);
            SolMatchArmId arm = expression->as.match_expr.first_arm;
            size_t emitted = 0;
            while (arm != SOL_AST_NONE) {
                if (emitted++ != 0) sol_inspection_text(out, ",");
                sol_inspection_format(out, "\"match-arm:%zu\"", arm);
                arm = inspector->syntax->match_arms[arm].next;
            }
            sol_inspection_text(out, "]");
        }
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"patterns\":[");
    for (size_t index = 0; index < inspector->syntax->pattern_count; ++index) {
        const SolPattern *pattern = &inspector->syntax->patterns[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"pattern:%zu\",\"kind\":", index);
        sol_inspection_string(out, sol_inspection_pattern_kind(pattern->kind));
        sol_inspection_text(out, ",\"span\":"); sol_inspection_span(inspector, pattern->span);
        sol_inspection_text(out, ",\"name\":");
        if (pattern->kind == SOL_PATTERN_VARIANT || pattern->kind == SOL_PATTERN_BINDING
            || pattern->kind == SOL_PATTERN_RECORD) {
            sol_inspection_source_span(inspector, pattern->name);
        } else sol_inspection_text(out, "null");
        sol_inspection_text(out, ",\"boolValue\":");
        if (pattern->kind == SOL_PATTERN_BOOL) {
            sol_inspection_text(out, pattern->bool_value ? "true" : "false");
        } else sol_inspection_text(out, "null");
        /* The type a recover arm names in full: `name: Type` or `()`. */
        sol_inspection_text(out, ",\"type\":");
        if (pattern->has_type) {
            sol_inspection_format(out, "\"syntax-type:%zu\"", pattern->type_id);
        } else sol_inspection_text(out, "null");
        sol_inspection_text(out, ",\"children\":[");
        SolPatternBindingId child = pattern->first_binding;
        size_t emitted = 0;
        while (child != SOL_AST_NONE) {
            const SolPatternBinding *edge = &inspector->syntax->pattern_bindings[child];
            if (emitted++ != 0) sol_inspection_text(out, ",");
            sol_inspection_format(out, "{\"pattern\":\"pattern:%zu\",\"field\":",
                edge->pattern);
            if (pattern->kind == SOL_PATTERN_RECORD) {
                sol_inspection_source_span(inspector, edge->field);
            } else sol_inspection_text(out, "null");
            sol_inspection_text(out, "}");
            child = edge->next;
        }
        sol_inspection_text(out, "]}");
    }
    sol_inspection_text(out, "],\"matchArms\":[");
    for (size_t index = 0; index < inspector->syntax->match_arm_count; ++index) {
        const SolMatchArm *arm = &inspector->syntax->match_arms[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"match-arm:%zu\",\"pattern\":\"pattern:%zu\","
            "\"guard\":", index, arm->pattern);
        if (arm->guard == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "\"expr:%zu\"", arm->guard);
        sol_inspection_format(out, ",\"value\":\"expr:%zu\",\"span\":", arm->value);
        sol_inspection_span(inspector, arm->span);
        sol_inspection_text(out, "}");
    }
    sol_inspection_format(out,
        "],\"arenaCounts\":{\"imports\":%zu,\"statements\":%zu,\"arguments\":%zu,"
        "\"parameters\":%zu,\"types\":%zu,\"typeArguments\":%zu,\"typeParameters\":%zu,"
        "\"effectParameters\":%zu,\"fields\":%zu,\"variants\":%zu,\"patterns\":%zu,"
        "\"patternBindings\":%zu,\"matchArms\":%zu,\"effects\":%zu,"
        "\"capabilityMembers\":%zu,\"traitMethods\":%zu,\"contractClauses\":%zu,"
        "\"contractConditions\":%zu}}",
        inspector->syntax->import_count, inspector->syntax->statement_count,
        inspector->syntax->argument_count, inspector->syntax->parameter_count,
        inspector->syntax->type_count, inspector->syntax->type_argument_count,
        inspector->syntax->type_parameter_count, inspector->syntax->effect_parameter_count,
        inspector->syntax->field_count, inspector->syntax->variant_count,
        inspector->syntax->pattern_count, inspector->syntax->pattern_binding_count,
        inspector->syntax->match_arm_count, inspector->syntax->effect_count,
        inspector->syntax->capability_member_count, inspector->syntax->trait_method_count,
        inspector->syntax->contract_clause_count, inspector->syntax->contract_condition_count);
}

static const char *sol_inspection_resolution_kind(SolResolutionKind kind) {
    static const char *const names[] = {
        "not_applicable", "error", "definition", "local", "refinement_self"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *sol_inspection_type_builtin(SolTypeBuiltin builtin) {
    static const char *const names[] = {"int64", "bool", "text"};
    return (size_t)builtin < sizeof(names) / sizeof(names[0]) ? names[builtin] : "unknown";
}

static const char *sol_inspection_reference_kind(SolSemanticReferenceKind kind) {
    static const char *const names[] = {
        "declaration", "import", "expression", "type", "trait", "bound"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *sol_inspection_access(SolAccessMode access) {
    static const char *const names[] = {"owned", "shared", "exclusive"};
    return (size_t)access < sizeof(names) / sizeof(names[0])
        ? names[access] : "unknown";
}

static void sol_inspection_hir(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"hir\":{\"definitions\":[");
    for (size_t index = 0; index < inspector->hir->definition_count; ++index) {
        const SolHirDefinition *definition = &inspector->hir->definitions[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"semanticId\":"); sol_inspection_semantic_id(inspector, index);
        sol_inspection_text(out, ",\"kind\":"); sol_inspection_string(out, sol_inspection_item_kind(definition->kind));
        sol_inspection_text(out, ",\"name\":"); sol_inspection_source_span(inspector, definition->name);
        sol_inspection_format(out, ",\"syntaxDeclaration\":\"declaration:%zu\"}", definition->syntax_item);
    }
    sol_inspection_text(out, "],\"locals\":[");
    static const char *const local_kinds[] = {"parameter", "binding", "pattern"};
    for (size_t index = 0; index < inspector->hir->local_count; ++index) {
        const SolHirLocal *local = &inspector->hir->locals[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"local:%zu\",\"kind\":", index);
        sol_inspection_string(out, (size_t)local->kind < 3 ? local_kinds[local->kind] : "unknown");
        sol_inspection_text(out, ",\"name\":"); sol_inspection_source_span(inspector, local->name);
        sol_inspection_text(out, ",\"owner\":"); sol_inspection_semantic_id(inspector, local->owner);
        sol_inspection_text(out, ",\"access\":");
        sol_inspection_string(out, sol_inspection_access(local->access));
        if (local->mutable) sol_inspection_text(out, ",\"mutable\":true");
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"expressionResolutions\":[");
    for (size_t index = 0; index < inspector->hir->resolution_count; ++index) {
        SolResolution resolution = sol_type_path_resolution(
            inspector->hir, inspector->types, index);
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"kind\":", index);
        sol_inspection_string(out, sol_inspection_resolution_kind(resolution.kind));
        sol_inspection_text(out, ",\"target\":");
        if (resolution.kind == SOL_RESOLUTION_DEFINITION) sol_inspection_semantic_id(inspector, resolution.target);
        else if (resolution.kind == SOL_RESOLUTION_LOCAL) sol_inspection_format(out, "\"local:%zu\"", resolution.target);
        else sol_inspection_text(out, "null");
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"typeResolutions\":[");
    static const char *const type_resolution_kinds[] = {"error", "builtin", "definition", "parameter", "self"};
    for (size_t index = 0; index < inspector->hir->type_resolution_count; ++index) {
        SolTypeResolution resolution = inspector->hir->type_resolutions[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"syntaxType\":\"syntax-type:%zu\",\"kind\":", index);
        sol_inspection_string(out, (size_t)resolution.kind < 5
            ? type_resolution_kinds[resolution.kind] : "unknown");
        sol_inspection_text(out, ",\"target\":");
        if (resolution.kind == SOL_TYPE_RESOLUTION_DEFINITION) sol_inspection_semantic_id(inspector, resolution.target);
        else if (resolution.kind == SOL_TYPE_RESOLUTION_PARAMETER) sol_inspection_format(out, "\"type-parameter:%zu\"", resolution.target);
        else if (resolution.kind == SOL_TYPE_RESOLUTION_BUILTIN) {
            sol_inspection_text(out, "\"builtin-type:");
            sol_inspection_text(out, sol_inspection_type_builtin((SolTypeBuiltin)resolution.target));
            sol_inspection_text(out, "\"");
        }
        else sol_inspection_text(out, "null");
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"effectResolutions\":[");
    size_t emitted = 0;
    for (size_t group = 0; group < 2; ++group) {
        const SolEffectResolution *rows = group == 0 ? inspector->hir->effect_resolutions
            : inspector->hir->type_effect_resolutions;
        size_t count = group == 0 ? inspector->hir->effect_resolution_count
            : inspector->hir->type_effect_resolution_count;
        for (size_t index = 0; index < count; ++index) {
            if (emitted++ != 0) sol_inspection_text(out, ",");
            const char *kind = rows[index].kind == SOL_EFFECT_RESOLUTION_ATOM ? "atom"
                : rows[index].kind == SOL_EFFECT_RESOLUTION_PARAMETER ? "parameter" : "error";
            sol_inspection_text(out, "{\"ownerKind\":");
            sol_inspection_string(out, group == 0 ? "effect" : "syntax_type");
            sol_inspection_format(out, ",\"ownerIndex\":%zu,\"kind\":", index);
            sol_inspection_string(out, kind);
            sol_inspection_text(out, ",\"snapshotTarget\":");
            if (rows[index].kind == SOL_EFFECT_RESOLUTION_PARAMETER) {
                sol_inspection_format(out, "\"effect-parameter:%zu\"}", rows[index].target);
            } else sol_inspection_text(out, "null}");
        }
    }
    sol_inspection_text(out, "],\"occurrences\":[");
    for (size_t index = 0; index < inspector->hir->semantic_reference_count; ++index) {
        const SolSemanticReference *reference = &inspector->hir->semantic_references[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"kind\":"); sol_inspection_string(out, sol_inspection_reference_kind(reference->kind));
        sol_inspection_text(out, ",\"span\":"); sol_inspection_span(inspector, reference->span);
        sol_inspection_text(out, ",\"target\":");
        sol_inspection_format(out, "\"sem:1:%016llx%016llx\"}",
            (unsigned long long)reference->target_id.high,
            (unsigned long long)reference->target_id.low);
    }
    sol_inspection_text(out, "]}");
}

static void sol_inspection_type_facts(
    SolInspector *inspector, const char *name, const char *prefix,
    const SolType *facts, size_t count, bool semantic_ids
) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_string(out, name); sol_inspection_text(out, ":[");
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"subject\":");
        if (semantic_ids) sol_inspection_semantic_id(inspector, index);
        else sol_inspection_format(out, "\"%s:%zu\"", prefix, index);
        sol_inspection_text(out, ",\"type\":"); sol_inspection_type(inspector, facts[index]);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "]");
}

static bool sol_inspection_field_parent(
    const SolSyntaxTree *syntax,
    SolFieldId target,
    bool *is_variant,
    SolDefId *owner,
    SolVariantId *variant,
    size_t *ordinal
) {
    for (SolDefId item = 0; item < syntax->item_count; ++item) {
        if (syntax->items[item].kind == SOL_ITEM_RECORD) {
            size_t index = 0;
            for (SolFieldId field = syntax->items[item].first_field;
                field != SOL_AST_NONE; field = syntax->fields[field].next, ++index) {
                if (field == target) {
                    *is_variant = false; *owner = item; *variant = SOL_AST_NONE;
                    *ordinal = index;
                    return true;
                }
            }
        } else if (syntax->items[item].kind == SOL_ITEM_ENUM) {
            for (SolVariantId entry = syntax->items[item].first_variant;
                entry != SOL_AST_NONE; entry = syntax->variants[entry].next) {
                size_t index = 0;
                for (SolFieldId field = syntax->variants[entry].first_field;
                    field != SOL_AST_NONE; field = syntax->fields[field].next, ++index) {
                    if (field == target) {
                        *is_variant = true; *owner = item; *variant = entry;
                        *ordinal = index;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

static void sol_inspection_types(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"types\":{");
    sol_inspection_type_facts(inspector, "expressions", "expr", inspector->types->expressions,
        inspector->types->expression_count, false); sol_inspection_text(out, ",");
    sol_inspection_type_facts(inspector, "locals", "local", inspector->types->locals,
        inspector->types->local_count, false); sol_inspection_text(out, ",");
    sol_inspection_type_facts(inspector, "definitions", "definition", inspector->types->definitions,
        inspector->types->definition_count, true); sol_inspection_text(out, ",");
    sol_inspection_type_facts(inspector, "declaredSyntaxTypes", "syntax-type",
        inspector->types->declared_types, inspector->types->declared_type_count, false);
    sol_inspection_text(out, ",\"applications\":[");
    for (size_t index = 0; index < inspector->types->type_application_count; ++index) {
        const SolTypeApplication *application = &inspector->types->type_applications[index];
        if (index != 0) sol_inspection_text(out, ",");
        const char *constructor
            = application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE ? "tuple" : "user";
        sol_inspection_format(out, "{\"id\":\"type-app:%zu\",\"constructor\":", index);
        sol_inspection_string(out, constructor); sol_inspection_text(out, ",\"definition\":");
        if (application->constructor == SOL_TYPE_CONSTRUCTOR_USER) {
            sol_inspection_semantic_id(inspector, application->definition);
        } else sol_inspection_text(out, "null");
        sol_inspection_text(out, ",\"arguments\":[");
        for (size_t argument = 0; argument < application->argument_count; ++argument) {
            if (argument != 0) sol_inspection_text(out, ",");
            sol_inspection_type(inspector, inspector->types->type_application_arguments[
                application->argument_offset + argument]);
        }
        sol_inspection_text(out, "]}");
    }
    sol_inspection_text(out, "],\"functionSignatures\":[");
    for (size_t index = 0; index < inspector->types->function_type_count; ++index) {
        const SolFunctionType *function = &inspector->types->function_types[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"signature:%zu\",\"parameters\":[", index);
        for (size_t parameter = 0; parameter < function->parameter_count; ++parameter) {
            if (parameter != 0) sol_inspection_text(out, ",");
            sol_inspection_type(inspector, function->parameters[parameter]);
        }
        sol_inspection_text(out, "],\"accesses\":[");
        for (size_t parameter = 0; parameter < function->parameter_count; ++parameter) {
            if (parameter != 0) sol_inspection_text(out, ",");
            sol_inspection_string(out, sol_inspection_access(function->accesses[parameter]));
        }
        sol_inspection_text(out, "],\"result\":"); sol_inspection_type(inspector, function->result);
        sol_inspection_text(out, ",\"effects\":");
        sol_inspection_atoms(inspector, function->effects.atoms, function->effects.count);
        sol_inspection_text(out, ",\"rowTail\":");
        if (function->effect_parameter == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "%zu", function->effect_parameter);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"provenanceRoots\":[");
    for (size_t index = 0; index < inspector->types->provenance_count; ++index) {
        const SolProvenanceSet *set = &inspector->types->provenances[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"provenance:%zu\",\"parameterIndexes\":[", index);
        for (size_t root = 0; root < set->root_count; ++root) {
            if (root != 0) sol_inspection_text(out, ",");
            sol_inspection_format(out, "%zu", inspector->types->provenance_roots[set->root_offset + root]);
        }
        sol_inspection_text(out, "]}");
    }
    sol_inspection_text(out, "],\"callInstantiations\":[");
    size_t call_count = 0;
    for (size_t index = 0; index < inspector->types->call_instantiation_count; ++index) {
        const SolCallInstantiation *call = &inspector->types->call_instantiations[index];
        if (call->function == SOL_AST_NONE) continue;
        if (call_count++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"call\":\"expr:%zu\",\"function\":", index);
        sol_inspection_semantic_id(inspector, call->function); sol_inspection_text(out, ",\"arguments\":[");
        for (size_t argument = 0; argument < call->argument_count; ++argument) {
            if (argument != 0) sol_inspection_text(out, ",");
            sol_inspection_type(inspector, inspector->types->call_instantiation_arguments[
                call->argument_offset + argument]);
        }
        sol_inspection_text(out, "]}");
    }
    sol_inspection_text(out, "],\"coercions\":[");
    for (size_t index = 0; index < inspector->types->function_coercion_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        const SolFunctionCoercion *coercion = &inspector->types->function_coercions[index];
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"expected\":", coercion->expression);
        sol_inspection_type(inspector, coercion->expected); sol_inspection_text(out, "}");
    }
    size_t emitted = 0;
    sol_inspection_text(out, "],\"methodResolutions\":[");
    for (size_t index = 0; index < inspector->types->method_resolution_count; ++index) {
        const SolMethodResolution *method = &inspector->types->method_resolutions[index];
        if (method->kind == SOL_METHOD_RESOLUTION_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"call\":\"expr:%zu\",\"kind\":", index);
        sol_inspection_string(out, method->kind == SOL_METHOD_RESOLUTION_REQUIREMENT
            ? "requirement" : "implementation");
        sol_inspection_text(out, ",\"trait\":"); sol_inspection_semantic_id(inspector, method->trait);
        sol_inspection_text(out, ",\"implementation\":");
        if (method->kind == SOL_METHOD_RESOLUTION_IMPLEMENTATION) {
            sol_inspection_semantic_id(inspector, method->implementation);
        } else sol_inspection_text(out, "null");
        sol_inspection_format(out, ",\"requirementIndex\":%zu,\"methodIndex\":%zu}",
            method->requirement, method->method);
    }
    sol_inspection_text(out, "],\"memberResolutions\":{\"fields\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->member_resolution_count; ++index) {
        if (inspector->types->field_resolutions[index] == SOL_AST_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"fieldIndex\":%zu}",
            index, inspector->types->field_resolutions[index]);
    }
    sol_inspection_text(out, "],\"variants\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->member_resolution_count; ++index) {
        if (inspector->types->variant_resolutions[index] == SOL_AST_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"variantIndex\":%zu}",
            index, inspector->types->variant_resolutions[index]);
    }
    sol_inspection_text(out, "]},\"tupleProjections\":[");
    for (size_t index = 0; index < inspector->types->tuple_projection_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        size_t ordinal = inspector->types->tuple_projections[index];
        if (ordinal == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "%zu", ordinal);
    }
    sol_inspection_text(out, "],\"representations\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->representation_count; ++index) {
        const SolTypeRepresentation *representation = &inspector->types->representations[index];
        if (representation->flavor == SOL_TYPE_DECLARATION_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"definition\":"); sol_inspection_semantic_id(inspector, index);
        const char *flavor = representation->flavor == SOL_TYPE_DECLARATION_DISTINCT
            ? "distinct" : "refined";
        sol_inspection_text(out, ",\"flavor\":"); sol_inspection_string(out, flavor);
        sol_inspection_text(out, ",\"type\":"); sol_inspection_type(inspector, representation->representation);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"constructions\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->construction_count; ++index) {
        const SolTypeConstruction *construction = &inspector->types->constructions[index];
        if (construction->definition == SOL_AST_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"definition\":", index);
        sol_inspection_semantic_id(inspector, construction->definition);
        sol_inspection_text(out, ",\"representation\":"); sol_inspection_type(inspector, construction->representation);
        sol_inspection_text(out, ",\"result\":"); sol_inspection_type(inspector, construction->result);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"provenanceMappings\":{\"expressionCapability\":[");
    for (size_t index = 0; index < inspector->types->expression_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        SolProvenanceId id = inspector->types->expression_capability_origins[index];
        sol_inspection_provenance(out, id);
    }
    sol_inspection_text(out, "],\"expressionOperation\":[");
    for (size_t index = 0; index < inspector->types->expression_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        SolProvenanceId id = inspector->types->expression_operation_origins[index];
        sol_inspection_provenance(out, id);
    }
    sol_inspection_text(out, "],\"localCapability\":[");
    for (size_t index = 0; index < inspector->types->local_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        SolProvenanceId id = inspector->types->local_capability_origins[index];
        sol_inspection_provenance(out, id);
    }
    sol_inspection_text(out, "],\"localOperation\":[");
    for (size_t index = 0; index < inspector->types->local_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        SolProvenanceId id = inspector->types->local_operation_origins[index];
        sol_inspection_provenance(out, id);
    }
    sol_inspection_text(out, "]},\"variantConstructors\":[");
    for (size_t index = 0; index < inspector->types->variant_constructor_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        const SolVariantConstructor *variant = &inspector->types->variant_constructors[index];
        sol_inspection_format(out, "{\"variantIndex\":%zu,\"owner\":", variant->variant);
        sol_inspection_type(inspector, variant->owner); sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"variants\":[");
    for (size_t index = 0; index < inspector->syntax->variant_count; ++index) {
        const SolVariant *variant = &inspector->syntax->variants[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"variant:%zu\",\"owner\":", index);
        sol_inspection_semantic_id(inspector, variant->owner_item);
        sol_inspection_text(out, ",\"name\":");
        sol_inspection_source_span(inspector, variant->name);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"fields\":[");
    for (size_t index = 0; index < inspector->syntax->field_count; ++index) {
        bool is_variant = false;
        SolDefId owner = SOL_AST_NONE;
        SolVariantId variant = SOL_AST_NONE;
        size_t ordinal = 0;
        (void)sol_inspection_field_parent(inspector->syntax, index,
            &is_variant, &owner, &variant, &ordinal);
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"field:%zu\",\"parentKind\":", index);
        sol_inspection_string(out, is_variant ? "variant" : "record");
        sol_inspection_text(out, ",\"parent\":");
        if (is_variant) sol_inspection_format(out, "\"variant:%zu\"", variant);
        else sol_inspection_semantic_id(inspector, owner);
        sol_inspection_text(out, ",\"owner\":");
        sol_inspection_semantic_id(inspector, owner);
        sol_inspection_text(out, ",\"name\":");
        sol_inspection_source_span(inspector, inspector->syntax->fields[index].name);
        sol_inspection_format(out, ",\"ordinal\":%zu,\"ownerTypeParameters\":[", ordinal);
        SolTypeParameterId parameter = inspector->syntax->items[owner].first_type_parameter;
        size_t parameter_count = 0;
        while (parameter != SOL_AST_NONE) {
            if (parameter_count++ != 0) sol_inspection_text(out, ",");
            sol_inspection_format(out, "\"type-parameter:%zu\"", parameter);
            parameter = inspector->syntax->type_parameters[parameter].next;
        }
        sol_inspection_text(out, "],\"type\":");
        sol_inspection_type(inspector, inspector->types->declared_types[
            inspector->syntax->fields[index].type]);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"patterns\":[");
    for (size_t index = 0; index < inspector->types->pattern_resolution_count; ++index) {
        const SolPattern *pattern = &inspector->syntax->patterns[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"subject\":\"pattern:%zu\",\"type\":", index);
        sol_inspection_type(inspector, inspector->types->pattern_types[index]);
        sol_inspection_text(out, ",\"variant\":");
        size_t variant = inspector->types->pattern_variant_resolutions[index];
        if (variant == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "\"variant:%zu\"", variant);
        sol_inspection_text(out, ",\"children\":[");
        SolPatternBindingId child = pattern->first_binding;
        SolFieldId variant_field = variant == SOL_AST_NONE ? SOL_AST_NONE
            : inspector->syntax->variants[variant].first_field;
        size_t emitted_child = 0;
        while (child != SOL_AST_NONE) {
            const SolPatternBinding *edge = &inspector->syntax->pattern_bindings[child];
            if (emitted_child++ != 0) sol_inspection_text(out, ",");
            sol_inspection_format(out, "{\"pattern\":\"pattern:%zu\",\"type\":",
                edge->pattern);
            sol_inspection_type(inspector, inspector->types->pattern_types[edge->pattern]);
            sol_inspection_text(out, ",\"field\":");
            SolFieldId field = pattern->kind == SOL_PATTERN_RECORD
                ? inspector->types->pattern_field_resolutions[child] : variant_field;
            if (field == SOL_AST_NONE) sol_inspection_text(out, "null");
            else sol_inspection_format(out, "\"field:%zu\"", field);
            sol_inspection_text(out, ",\"tupleOrdinal\":");
            size_t ordinal = inspector->types->pattern_tuple_ordinals[child];
            if (ordinal == SOL_AST_NONE) sol_inspection_text(out, "null");
            else sol_inspection_format(out, "%zu", ordinal);
            sol_inspection_text(out, "}");
            if (variant_field != SOL_AST_NONE) {
                variant_field = inspector->syntax->fields[variant_field].next;
            }
            child = edge->next;
        }
        sol_inspection_text(out, "]}");
    }
    sol_inspection_text(out, "],\"argumentFieldResolutions\":[");
    for (size_t index = 0; index < inspector->types->argument_resolution_count; ++index) {
        if (index != 0) sol_inspection_text(out, ",");
        size_t value = inspector->types->argument_field_resolutions[index];
        if (value == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "%zu", value);
    }
    sol_inspection_text(out, "],\"implementationTargets\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->implementation_target_count; ++index) {
        if (inspector->syntax->items[index].kind != SOL_ITEM_IMPLEMENTATION) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"definition\":");
        sol_inspection_semantic_id(inspector, index);
        sol_inspection_text(out, ",\"target\":");
        sol_inspection_type(inspector, inspector->types->implementation_targets[index]);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "]}");
}

static void sol_inspection_effect_row(
    SolInspector *inspector, const char *owner_kind, size_t owner, const SolEffectRow *row
) {
    sol_inspection_text(inspector->output, "{\"ownerKind\":");
    sol_inspection_string(inspector->output, owner_kind);
    sol_inspection_text(inspector->output, ",\"owner\":");
    if (strcmp(owner_kind, "function") == 0) sol_inspection_semantic_id(inspector, owner);
    else sol_inspection_format(inspector->output, "\"%s:%zu\"", owner_kind, owner);
    sol_inspection_text(inspector->output, ",\"inferred\":");
    sol_inspection_text(inspector->output, row->inferred ? "true" : "false");
    sol_inspection_text(inspector->output, ",\"rowTail\":");
    if (row->effect_parameter == SOL_AST_NONE) sol_inspection_text(inspector->output, "null");
    else sol_inspection_format(inspector->output, "%zu", row->effect_parameter);
    sol_inspection_text(inspector->output, ",\"atoms\":");
    sol_inspection_atoms(inspector, row->atoms, row->count);
    sol_inspection_text(inspector->output, "}");
}

static void sol_inspection_effects(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"effects\":{\"rows\":[");
    size_t emitted = 0;
    for (size_t group = 0; group < 3; ++group) {
        const SolEffectRow *rows = group == 0 ? inspector->effects->functions
            : group == 1 ? inspector->effects->capability_members : inspector->effects->trait_methods;
        size_t count = group == 0 ? inspector->effects->function_count
            : group == 1 ? inspector->effects->capability_member_count
            : inspector->effects->trait_method_count;
        const char *kind = group == 0 ? "function" : group == 1 ? "capability-member" : "trait-method";
        for (size_t index = 0; index < count; ++index) {
            if (group == 0 && inspector->syntax->items[index].kind != SOL_ITEM_FUNCTION
                && inspector->syntax->items[index].kind != SOL_ITEM_TEST) continue;
            if (emitted++ != 0) sol_inspection_text(out, ",");
            sol_inspection_effect_row(inspector, kind, index, &rows[index]);
        }
    }
    sol_inspection_text(out, "],\"callInstantiations\":["); emitted = 0;
    for (size_t index = 0; index < inspector->effects->call_instantiation_count; ++index) {
        const SolEffectCallInstantiation *call = &inspector->effects->call_instantiations[index];
        if (call->call == SOL_AST_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"call\":\"expr:%zu\",\"function\":", call->call);
        sol_inspection_semantic_id(inspector, call->function);
        sol_inspection_text(out, ",\"rowTail\":");
        if (call->parameter == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "%zu", call->parameter);
        sol_inspection_text(out, ",\"arguments\":");
        const SolEffectAtom *arguments = call->argument_count == 0 ? NULL
            : &inspector->effects->call_arguments[call->argument_offset];
        sol_inspection_atoms(inspector, arguments, call->argument_count);
        sol_inspection_text(out, ",\"instantiatedRow\":");
        const SolEffectAtom *row = call->row_count == 0 ? NULL
            : &inspector->effects->call_rows[call->row_offset];
        sol_inspection_atoms(inspector, row, call->row_count);
        sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "]}");
}

static const char *sol_inspection_contract_kind(SolContractClauseKind kind) {
    return kind == SOL_CONTRACT_REQUIRES ? "requires"
        : kind == SOL_CONTRACT_FAILS ? "fails"
        : kind == SOL_CONTRACT_DECREASES ? "decreases" : "ensures";
}

static void sol_inspection_contracts(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"contracts\":{\"obligations\":[");
    for (size_t index = 0; index < inspector->contracts->obligation_count; ++index) {
        const SolObligation *obligation = &inspector->contracts->obligations[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"obligation:%llu\",\"kind\":",
            (unsigned long long)obligation->id);
        sol_inspection_string(out, sol_inspection_contract_kind(obligation->kind));
        /* Outcome qualifiers are gone; the field stays for existing readers. */
        sol_inspection_text(out, ",\"outcome\":\"always\",\"predicate\":");
        if (obligation->predicate == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "\"expr:%zu\"", obligation->predicate);
        sol_inspection_text(out, ",\"predicateType\":");
        sol_inspection_type(inspector, obligation->predicate_type);
        /* The error of a `fails` guard line. */
        sol_inspection_text(out, ",\"error\":");
        if (obligation->error == SOL_AST_NONE) sol_inspection_text(out, "null");
        else sol_inspection_format(out, "\"expr:%zu\"", obligation->error);
        sol_inspection_text(out, ",\"resultType\":");
        if (obligation->result.available) sol_inspection_type(inspector, obligation->result.type);
        else sol_inspection_text(out, "null");
        sol_inspection_format(out, ",\"snapshotStart\":%zu,\"snapshotCount\":%zu}",
            obligation->first_snapshot, obligation->snapshot_count);
    }
    sol_inspection_text(out, "],\"snapshots\":[");
    for (size_t index = 0; index < inspector->contracts->snapshot_count; ++index) {
        const SolSnapshot *snapshot = &inspector->contracts->snapshots[index];
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"id\":\"snapshot:%zu\",\"obligation\":\"obligation:%llu\","
            "\"oldExpression\":\"expr:%zu\",\"operand\":\"expr:%zu\",\"type\":",
            snapshot->id, (unsigned long long)snapshot->obligation,
            snapshot->old_expression, snapshot->operand);
        sol_inspection_type(inspector, snapshot->type); sol_inspection_text(out, "}");
    }
    sol_inspection_text(out, "],\"expressionSnapshots\":[");
    size_t emitted = 0;
    for (size_t index = 0; index < inspector->contracts->expression_count; ++index) {
        if (inspector->contracts->expression_snapshots[index] == SOL_AST_NONE) continue;
        if (emitted++ != 0) sol_inspection_text(out, ",");
        sol_inspection_format(out, "{\"expression\":\"expr:%zu\",\"snapshot\":\"snapshot:%zu\"}",
            index, inspector->contracts->expression_snapshots[index]);
    }
    sol_inspection_text(out, "]}");
}

static void sol_inspection_diagnostics(SolInspector *inspector) {
    SolInspectionBuffer *out = inspector->output;
    sol_inspection_text(out, "\"diagnostics\":{\"items\":[");
    for (size_t index = 0; index < inspector->diagnostics->count; ++index) {
        const SolDiagnostic *diagnostic = &inspector->diagnostics->items[index];
        const SolPackageFile *file = sol_inspection_file(inspector, diagnostic->span.start);
        const SolSource *source = file == NULL ? inspector->source : &file->source;
        size_t base = file == NULL ? 0 : file->aggregate_start;
        size_t start = diagnostic->span.start < base ? 0 : diagnostic->span.start - base;
        size_t end = diagnostic->span.end < base ? 0 : diagnostic->span.end - base;
        if (start > source->length) start = source->length;
        if (end > source->length) end = source->length;
        SolPosition start_position = sol_source_position(source, start);
        SolPosition end_position = sol_source_position(source, end);
        if (index != 0) sol_inspection_text(out, ",");
        sol_inspection_text(out, "{\"schema\":\"sol.diagnostic/1\",\"code\":");
        sol_inspection_string(out, diagnostic->code);
        sol_inspection_text(out, ",\"severity\":");
        sol_inspection_string(out, diagnostic->severity == SOL_SEVERITY_ERROR ? "error" : "warning");
        sol_inspection_text(out, ",\"message\":"); sol_inspection_string(out, diagnostic->message);
        sol_inspection_text(out, ",\"locations\":[{\"file\":");
        sol_inspection_path_string(out, inspector, file);
        sol_inspection_format(out, ",\"start\":{\"line\":%zu,\"column\":%zu},"
            "\"end\":{\"line\":%zu,\"column\":%zu},\"role\":\"primary\","
            "\"byteSpan\":{\"start\":%zu,\"end\":%zu}}]}",
            start_position.line, start_position.column, end_position.line,
            end_position.column, start, end);
    }
    sol_inspection_text(out, "]}");
}

bool sol_inspection_render(
    FILE *stream, const SolPackage *package, const SolHirModule *hir,
    const SolTypeTable *types, const SolEffectTable *effects,
    const SolContractTable *contracts, const SolDiagnostics *diagnostics
) {
    if (stream == NULL || package == NULL || hir == NULL || types == NULL
        || effects == NULL || contracts == NULL || diagnostics == NULL) return false;
    SolInspectionBuffer output = {0};
    SolInspector inspector = {
        .output = &output, .package = package, .source = &package->source,
        .syntax = &package->syntax, .hir = hir, .types = types, .effects = effects,
        .contracts = contracts, .diagnostics = diagnostics,
    };
    sol_inspection_text(&output, "{"
        "\"producer\":{\"name\":\"sol\",\"version\":\"0.1.0-dev\"},\"package\":{\"kind\":");
    sol_inspection_string(&output, package->is_directory ? "directory" : "file");
    sol_inspection_format(&output, ",\"fileCount\":%zu},\"artifacts\":{",
        package->is_directory ? package->file_count : (size_t)1);
    sol_inspection_syntax(&inspector); sol_inspection_text(&output, ",");
    sol_inspection_hir(&inspector); sol_inspection_text(&output, ",");
    sol_inspection_types(&inspector); sol_inspection_text(&output, ",");
    sol_inspection_effects(&inspector); sol_inspection_text(&output, ",");
    sol_inspection_contracts(&inspector); sol_inspection_text(&output, ",");
    sol_inspection_diagnostics(&inspector);
    sol_inspection_text(&output, "}}\n");
    bool complete = !output.failed
        && fwrite(output.data, 1, output.length, stream) == output.length
        && ferror(stream) == 0;
    free(output.data);
    return complete;
}
