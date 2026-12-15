#include "bone/inspection.h"
#include "bone/parser.h"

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
} BoneInspectionBuffer;

typedef struct {
    BoneInspectionBuffer *output;
    const BonePackage *package;
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    const BoneTypeTable *types;
    const BoneEffectTable *effects;
    const BoneContractTable *contracts;
    const BoneDiagnostics *diagnostics;
} BoneInspector;

static bool bone_inspection_reserve(BoneInspectionBuffer *buffer, size_t extra) {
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

static void bone_inspection_bytes(BoneInspectionBuffer *buffer, const char *data, size_t length) {
    if (!bone_inspection_reserve(buffer, length)) return;
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
}

static void bone_inspection_text(BoneInspectionBuffer *buffer, const char *text) {
    bone_inspection_bytes(buffer, text, strlen(text));
}

static void bone_inspection_format(BoneInspectionBuffer *buffer, const char *format, ...) {
    if (buffer->failed) return;
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (count < 0 || !bone_inspection_reserve(buffer, (size_t)count)) {
        buffer->failed = true;
        va_end(arguments);
        return;
    }
    (void)vsnprintf(buffer->data + buffer->length,
        buffer->capacity - buffer->length, format, arguments);
    va_end(arguments);
    buffer->length += (size_t)count;
}

static size_t bone_inspection_utf8(const unsigned char *text, size_t remaining) {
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

static void bone_inspection_string_bytes(
    BoneInspectionBuffer *buffer, const char *text, size_t length
) {
    bone_inspection_text(buffer, "\"");
    size_t index = 0;
    while (index < length) {
        const unsigned char *bytes = (const unsigned char *)text + index;
        size_t utf8 = bone_inspection_utf8(bytes, length - index);
        if (bytes[0] >= 0x80 && utf8 != 0) {
            bone_inspection_bytes(buffer, (const char *)bytes, utf8);
            index += utf8;
        } else {
            switch (bytes[0]) {
                case '"': bone_inspection_text(buffer, "\\\""); break;
                case '\\': bone_inspection_text(buffer, "\\\\"); break;
                case '\b': bone_inspection_text(buffer, "\\b"); break;
                case '\f': bone_inspection_text(buffer, "\\f"); break;
                case '\n': bone_inspection_text(buffer, "\\n"); break;
                case '\r': bone_inspection_text(buffer, "\\r"); break;
                case '\t': bone_inspection_text(buffer, "\\t"); break;
                default:
                    if (bytes[0] < 0x20 || bytes[0] >= 0x80) {
                        bone_inspection_format(buffer, "\\u%04x", (unsigned int)bytes[0]);
                    } else bone_inspection_bytes(buffer, (const char *)bytes, 1);
            }
            ++index;
        }
    }
    bone_inspection_text(buffer, "\"");
}

static void bone_inspection_string(BoneInspectionBuffer *buffer, const char *text) {
    bone_inspection_string_bytes(buffer, text, strlen(text));
}

/* The file an aggregate offset lies in: the standard prelude, one of a
   directory package's files, or NULL for the one file of a file package. */
static const BonePackageFile *bone_inspection_file(const BoneInspector *inspector, size_t offset) {
    const BonePackage *package = inspector->package;
    if (package->has_prelude && offset >= package->prelude.aggregate_start) {
        return &package->prelude;
    }
    return package->is_directory ? bone_package_file_at(package, offset) : NULL;
}

/* The length of a file package's one file, which the prelude follows. */
static size_t bone_inspection_single_length(const BoneInspector *inspector) {
    const BonePackage *package = inspector->package;
    return package->has_prelude && package->prelude.aggregate_start != 0
        ? package->prelude.aggregate_start - 1 : package->source.length;
}

static bool bone_inspection_path_separator(char character) {
    return character == '/' || character == '\\';
}

static bool bone_inspection_path_prefix(const char *path, const char *root, size_t length) {
    for (size_t index = 0; index < length; ++index) {
        if (path[index] == root[index]) continue;
        if (!bone_inspection_path_separator(path[index])
            || !bone_inspection_path_separator(root[index])) return false;
    }
    return true;
}

static const char *bone_inspection_path(const BoneInspector *inspector, const BonePackageFile *file) {
    const char *path = file == NULL ? inspector->package->source.path : file->path;
    if (file != NULL && file == &inspector->package->prelude) return path;
    if (inspector->package->is_directory) {
        size_t root = strlen(inspector->package->path);
        while (root != 0 && bone_inspection_path_separator(
                inspector->package->path[root - 1])) --root;
        if (bone_inspection_path_prefix(path, inspector->package->path, root)
            && bone_inspection_path_separator(path[root])) {
            return path + root + 1;
        }
    }
    const char *base = path;
    for (const char *cursor = path; *cursor != '\0'; ++cursor) {
        if (bone_inspection_path_separator(*cursor)) base = cursor + 1;
    }
    return base;
}

static void bone_inspection_path_string(
    BoneInspectionBuffer *buffer, const BoneInspector *inspector, const BonePackageFile *file
) {
    const char *path = bone_inspection_path(inspector, file);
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
    bone_inspection_string_bytes(buffer, normalized, length);
    free(normalized);
}

static void bone_inspection_span(BoneInspector *inspector, BoneSpan span) {
    const BonePackageFile *file = bone_inspection_file(inspector, span.start);
    size_t base = file == NULL ? 0 : file->aggregate_start;
    size_t length = file == NULL
        ? bone_inspection_single_length(inspector) : file->source.length;
    size_t start = span.start < base ? 0 : span.start - base;
    size_t end = span.end < base ? 0 : span.end - base;
    if (start > length) start = length;
    if (end > length) end = length;
    bone_inspection_text(inspector->output, "{\"file\":");
    bone_inspection_path_string(inspector->output, inspector, file);
    bone_inspection_format(inspector->output, ",\"start\":%zu,\"end\":%zu}", start, end);
}

static void bone_inspection_source_span(BoneInspector *inspector, BoneSpan span) {
    size_t start = span.start > inspector->source->length ? inspector->source->length : span.start;
    size_t end = span.end > inspector->source->length ? inspector->source->length : span.end;
    if (end < start) end = start;
    bone_inspection_string_bytes(inspector->output, inspector->source->text + start, end - start);
}

static void bone_inspection_semantic_id(BoneInspector *inspector, BoneDefId definition) {
    if (definition >= inspector->hir->definition_count) {
        bone_inspection_text(inspector->output, "null");
        return;
    }
    BoneSemanticId id = inspector->hir->definitions[definition].semantic_id;
    bone_inspection_format(inspector->output, "\"sem:1:%016llx%016llx\"",
        (unsigned long long)id.high, (unsigned long long)id.low);
}

static const char *bone_inspection_item_kind(BoneItemKind kind) {
    static const char *const names[] = {
        "record", "enum", "type", "capability", "function", "trait",
        "implementation", "test"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *bone_inspection_expr_kind(BoneExprKind kind) {
    static const char *const names[] = {
        "error", "integer", "string", "bool", "unit", "path", "unary",
        "binary", "call", "field", "tuple", "record", "if", "match", "block",
        "try", "result", "old", "type_application", "collection",
        "iteration", "record_update", "lambda"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *bone_inspection_pattern_kind(BonePatternKind kind) {
    static const char *const names[] = {
        "wildcard", "variant", "bool", "binding", "record", "tuple", "integer", "text",
        "alternatives", "range"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *bone_inspection_type_kind(BoneTypeKind kind) {
    static const char *const names[] = {
        "unknown", "error", "int64", "bool", "text", "unit", "nominal",
        "application", "function", "function_signature", "capability_operation",
        "variant", "never", "parameter", "self", "trait_method"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

/* A capability built from nothing holds the empty provenance: no authority. */
static void bone_inspection_provenance(BoneInspectionBuffer *out, BoneProvenanceId id) {
    if (id == BONE_PROVENANCE_NONE) bone_inspection_text(out, "null");
    else if (id == BONE_PROVENANCE_EMPTY) bone_inspection_text(out, "\"provenance:empty\"");
    else bone_inspection_format(out, "\"provenance:%zu\"", id);
}

static bool bone_inspection_type_has_semantic_definition(BoneType type) {
    return type.kind == BONE_TYPE_NOMINAL || type.kind == BONE_TYPE_FUNCTION
        || type.kind == BONE_TYPE_SELF;
}

static void bone_inspection_type(BoneInspector *inspector, BoneType type) {
    bone_inspection_text(inspector->output, "{\"kind\":");
    bone_inspection_string(inspector->output, bone_inspection_type_kind(type.kind));
    bone_inspection_text(inspector->output, ",\"definition\":");
    if (bone_inspection_type_has_semantic_definition(type)) {
        bone_inspection_semantic_id(inspector, type.definition);
    } else bone_inspection_text(inspector->output, "null");
    bone_inspection_text(inspector->output, ",\"snapshotRef\":");
    if (type.kind == BONE_TYPE_APPLICATION) {
        bone_inspection_format(inspector->output, "\"type-app:%zu\"", type.definition);
    } else if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        bone_inspection_format(inspector->output, "\"signature:%zu\"", type.definition);
    } else if (type.kind == BONE_TYPE_CAPABILITY_OPERATION) {
        bone_inspection_format(inspector->output, "\"capability-member:%zu\"", type.definition);
    } else if (type.kind == BONE_TYPE_VARIANT) {
        bone_inspection_format(inspector->output, "\"variant:%zu\"", type.definition);
    } else if (type.kind == BONE_TYPE_TRAIT_METHOD) {
        bone_inspection_format(inspector->output, "\"trait-method:%zu\"", type.definition);
    } else if (type.kind == BONE_TYPE_PARAMETER) {
        bone_inspection_format(inspector->output, "\"type-parameter:%zu\"", type.definition);
    } else bone_inspection_text(inspector->output, "null");
    bone_inspection_text(inspector->output, "}");
}

static const char *bone_inspection_authority_kind(BoneEffectAtomArgumentKind kind) {
    static const char *const names[] = {"none", "static", "parameter", "self", "error"};
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static void bone_inspection_atom(BoneInspector *inspector, const BoneEffectAtom *atom) {
    /* `fails<E>`: an inferred one has no spelling of its own in the source. */
    if (atom->argument_kind == BONE_EFFECT_ATOM_ERROR) {
        bone_inspection_text(inspector->output,
            "{\"name\":\"fails\",\"authority\":{\"kind\":\"error\",\"parameter\":null},"
            "\"error\":");
        bone_inspection_type(inspector, atom->error);
        bone_inspection_text(inspector->output, "}");
        return;
    }
    bone_inspection_text(inspector->output, "{\"name\":");
    bone_inspection_source_span(inspector, atom->name);
    bone_inspection_text(inspector->output, ",\"authority\":{\"kind\":");
    bone_inspection_string(inspector->output, bone_inspection_authority_kind(atom->argument_kind));
    bone_inspection_text(inspector->output, ",\"parameter\":");
    if (atom->argument_kind == BONE_EFFECT_ATOM_PARAMETER
        && atom->parameter < inspector->syntax->parameter_count) {
        bone_inspection_source_span(inspector, inspector->syntax->parameters[atom->parameter].name);
    } else bone_inspection_text(inspector->output, "null");
    bone_inspection_text(inspector->output, "}}");
}

static void bone_inspection_atoms(
    BoneInspector *inspector, const BoneEffectAtom *atoms, size_t count
) {
    bone_inspection_text(inspector->output, "[");
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) bone_inspection_text(inspector->output, ",");
        bone_inspection_atom(inspector, &atoms[index]);
    }
    bone_inspection_text(inspector->output, "]");
}

static void bone_inspection_base64(
    BoneInspectionBuffer *output, const unsigned char *bytes, size_t length
) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    bone_inspection_text(output, "\"");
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
        bone_inspection_bytes(output, encoded, sizeof(encoded));
    }
    bone_inspection_text(output, "\"");
}

static void bone_inspection_syntax(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"syntax\":{\"files\":[");
    /* The package's own files, its dependencies', then the standard prelude
       compiled with them. */
    size_t file_count = inspector->package->is_directory
        ? inspector->package->file_count + inspector->package->dependency_file_count : 1;
    size_t listed = file_count + (inspector->package->has_prelude ? 1u : 0u);
    for (size_t index = 0; index < listed; ++index) {
        bool prelude = index == file_count;
        const BonePackageFile *file = prelude ? &inspector->package->prelude
            : inspector->package->is_directory ? &inspector->package->files[index] : NULL;
        const char *text = file == NULL ? inspector->package->source.text : file->source.text;
        size_t length = file == NULL
            ? bone_inspection_single_length(inspector) : file->source.length;
        BoneSpan module = file == NULL ? inspector->syntax->module_name : file->module_name;
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"path\":");
        bone_inspection_path_string(out, inspector, file);
        bone_inspection_format(out, ",\"byteLength\":%zu,\"sourceBase64\":", length);
        bone_inspection_base64(out, (const unsigned char *)text, length);
        bone_inspection_text(out, ",\"module\":");
        bone_inspection_source_span(inspector, module);
        bone_inspection_text(out, prelude ? ",\"prelude\":true}" : ",\"prelude\":false}");
    }
    bone_inspection_text(out, "],\"declarations\":[");
    for (size_t index = 0; index < inspector->syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &inspector->syntax->items[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"declaration:%zu\",\"semanticId\":", index);
        bone_inspection_semantic_id(inspector, index);
        bone_inspection_text(out, ",\"kind\":");
        bone_inspection_string(out, bone_inspection_item_kind(item->kind));
        bone_inspection_text(out, ",\"name\":"); bone_inspection_source_span(inspector, item->name);
        bone_inspection_text(out, ",\"span\":"); bone_inspection_span(inspector, item->span);
        bone_inspection_text(out, ",\"visibility\":");
        bone_inspection_string(out, item->is_public ? "public" : "private");
        bone_inspection_text(out, ",\"stableToken\":");
        if (item->stable_identity.start != item->stable_identity.end) {
            bone_inspection_source_span(inspector, item->stable_identity);
        } else bone_inspection_text(out, "null");
        /* A lambda is a function of its own, written in another declaration. */
        if (item->is_lambda) {
            bone_inspection_format(out, ",\"lambdaIn\":\"declaration:%zu\"", item->lambda_owner);
        }
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"expressions\":[");
    for (size_t index = 0; index < inspector->syntax->expression_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"expr:%zu\",\"kind\":", index);
        bone_inspection_string(out, bone_inspection_expr_kind(inspector->syntax->expressions[index].kind));
        bone_inspection_text(out, ",\"span\":");
        bone_inspection_span(inspector, inspector->syntax->expressions[index].span);
        if (inspector->syntax->expressions[index].kind == BONE_EXPR_FIELD) {
            bone_inspection_format(out, ",\"base\":\"expr:%zu\"",
                inspector->syntax->expressions[index].as.field.base);
        } else if (inspector->syntax->expressions[index].kind == BONE_EXPR_MATCH) {
            const BoneExpr *expression = &inspector->syntax->expressions[index];
            bone_inspection_format(out, ",\"scrutinee\":\"expr:%zu\",\"arms\":[",
                expression->as.match_expr.scrutinee);
            BoneMatchArmId arm = expression->as.match_expr.first_arm;
            size_t emitted = 0;
            while (arm != BONE_AST_NONE) {
                if (emitted++ != 0) bone_inspection_text(out, ",");
                bone_inspection_format(out, "\"match-arm:%zu\"", arm);
                arm = inspector->syntax->match_arms[arm].next;
            }
            bone_inspection_text(out, "]");
        }
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"patterns\":[");
    for (size_t index = 0; index < inspector->syntax->pattern_count; ++index) {
        const BonePattern *pattern = &inspector->syntax->patterns[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"pattern:%zu\",\"kind\":", index);
        bone_inspection_string(out, bone_inspection_pattern_kind(pattern->kind));
        bone_inspection_text(out, ",\"span\":"); bone_inspection_span(inspector, pattern->span);
        bone_inspection_text(out, ",\"name\":");
        if (pattern->kind == BONE_PATTERN_VARIANT || pattern->kind == BONE_PATTERN_BINDING
            || pattern->kind == BONE_PATTERN_RECORD) {
            bone_inspection_source_span(inspector, pattern->name);
        } else bone_inspection_text(out, "null");
        bone_inspection_text(out, ",\"boolValue\":");
        if (pattern->kind == BONE_PATTERN_BOOL) {
            bone_inspection_text(out, pattern->bool_value ? "true" : "false");
        } else bone_inspection_text(out, "null");
        /* The type a recover arm names in full: `name: Type` or `()`. */
        bone_inspection_text(out, ",\"type\":");
        if (pattern->has_type) {
            bone_inspection_format(out, "\"syntax-type:%zu\"", pattern->type_id);
        } else bone_inspection_text(out, "null");
        bone_inspection_text(out, ",\"children\":[");
        BonePatternBindingId child = pattern->first_binding;
        size_t emitted = 0;
        while (child != BONE_AST_NONE) {
            const BonePatternBinding *edge = &inspector->syntax->pattern_bindings[child];
            if (emitted++ != 0) bone_inspection_text(out, ",");
            bone_inspection_format(out, "{\"pattern\":\"pattern:%zu\",\"field\":",
                edge->pattern);
            if (pattern->kind == BONE_PATTERN_RECORD) {
                bone_inspection_source_span(inspector, edge->field);
            } else bone_inspection_text(out, "null");
            bone_inspection_text(out, "}");
            child = edge->next;
        }
        bone_inspection_text(out, "]}");
    }
    bone_inspection_text(out, "],\"matchArms\":[");
    for (size_t index = 0; index < inspector->syntax->match_arm_count; ++index) {
        const BoneMatchArm *arm = &inspector->syntax->match_arms[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"match-arm:%zu\",\"pattern\":\"pattern:%zu\","
            "\"guard\":", index, arm->pattern);
        if (arm->guard == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "\"expr:%zu\"", arm->guard);
        bone_inspection_format(out, ",\"value\":\"expr:%zu\",\"span\":", arm->value);
        bone_inspection_span(inspector, arm->span);
        bone_inspection_text(out, "}");
    }
    bone_inspection_format(out,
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

static const char *bone_inspection_resolution_kind(BoneResolutionKind kind) {
    static const char *const names[] = {
        "not_applicable", "error", "definition", "local", "refinement_self"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *bone_inspection_type_builtin(BoneTypeBuiltin builtin) {
    static const char *const names[] = {"int64", "bool", "text"};
    return (size_t)builtin < sizeof(names) / sizeof(names[0]) ? names[builtin] : "unknown";
}

static const char *bone_inspection_reference_kind(BoneSemanticReferenceKind kind) {
    static const char *const names[] = {
        "declaration", "import", "expression", "type", "trait", "bound"
    };
    return (size_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "unknown";
}

static const char *bone_inspection_access(BoneAccessMode access) {
    static const char *const names[] = {"owned", "shared", "exclusive"};
    return (size_t)access < sizeof(names) / sizeof(names[0])
        ? names[access] : "unknown";
}

static void bone_inspection_hir(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"hir\":{\"definitions\":[");
    for (size_t index = 0; index < inspector->hir->definition_count; ++index) {
        const BoneHirDefinition *definition = &inspector->hir->definitions[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"semanticId\":"); bone_inspection_semantic_id(inspector, index);
        bone_inspection_text(out, ",\"kind\":"); bone_inspection_string(out, bone_inspection_item_kind(definition->kind));
        bone_inspection_text(out, ",\"name\":"); bone_inspection_source_span(inspector, definition->name);
        bone_inspection_format(out, ",\"syntaxDeclaration\":\"declaration:%zu\"}", definition->syntax_item);
    }
    bone_inspection_text(out, "],\"locals\":[");
    static const char *const local_kinds[] = {"parameter", "binding", "pattern", "capture"};
    for (size_t index = 0; index < inspector->hir->local_count; ++index) {
        const BoneHirLocal *local = &inspector->hir->locals[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"local:%zu\",\"kind\":", index);
        bone_inspection_string(out, (size_t)local->kind < 4 ? local_kinds[local->kind] : "unknown");
        bone_inspection_text(out, ",\"name\":"); bone_inspection_source_span(inspector, local->name);
        bone_inspection_text(out, ",\"owner\":"); bone_inspection_semantic_id(inspector, local->owner);
        bone_inspection_text(out, ",\"access\":");
        bone_inspection_string(out, bone_inspection_access(local->access));
        if (local->mutable) bone_inspection_text(out, ",\"mutable\":true");
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"expressionResolutions\":[");
    for (size_t index = 0; index < inspector->hir->resolution_count; ++index) {
        BoneResolution resolution = bone_type_path_resolution(
            inspector->hir, inspector->types, index);
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"kind\":", index);
        bone_inspection_string(out, bone_inspection_resolution_kind(resolution.kind));
        bone_inspection_text(out, ",\"target\":");
        if (resolution.kind == BONE_RESOLUTION_DEFINITION) bone_inspection_semantic_id(inspector, resolution.target);
        else if (resolution.kind == BONE_RESOLUTION_LOCAL) bone_inspection_format(out, "\"local:%zu\"", resolution.target);
        else bone_inspection_text(out, "null");
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"typeResolutions\":[");
    static const char *const type_resolution_kinds[] = {"error", "builtin", "definition", "parameter", "self"};
    for (size_t index = 0; index < inspector->hir->type_resolution_count; ++index) {
        BoneTypeResolution resolution = inspector->hir->type_resolutions[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"syntaxType\":\"syntax-type:%zu\",\"kind\":", index);
        bone_inspection_string(out, (size_t)resolution.kind < 5
            ? type_resolution_kinds[resolution.kind] : "unknown");
        bone_inspection_text(out, ",\"target\":");
        if (resolution.kind == BONE_TYPE_RESOLUTION_DEFINITION) bone_inspection_semantic_id(inspector, resolution.target);
        else if (resolution.kind == BONE_TYPE_RESOLUTION_PARAMETER) bone_inspection_format(out, "\"type-parameter:%zu\"", resolution.target);
        else if (resolution.kind == BONE_TYPE_RESOLUTION_BUILTIN) {
            bone_inspection_text(out, "\"builtin-type:");
            bone_inspection_text(out, bone_inspection_type_builtin((BoneTypeBuiltin)resolution.target));
            bone_inspection_text(out, "\"");
        }
        else bone_inspection_text(out, "null");
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"effectResolutions\":[");
    size_t emitted = 0;
    for (size_t group = 0; group < 2; ++group) {
        const BoneEffectResolution *rows = group == 0 ? inspector->hir->effect_resolutions
            : inspector->hir->type_effect_resolutions;
        size_t count = group == 0 ? inspector->hir->effect_resolution_count
            : inspector->hir->type_effect_resolution_count;
        for (size_t index = 0; index < count; ++index) {
            if (emitted++ != 0) bone_inspection_text(out, ",");
            const char *kind = rows[index].kind == BONE_EFFECT_RESOLUTION_ATOM ? "atom"
                : rows[index].kind == BONE_EFFECT_RESOLUTION_PARAMETER ? "parameter" : "error";
            bone_inspection_text(out, "{\"ownerKind\":");
            bone_inspection_string(out, group == 0 ? "effect" : "syntax_type");
            bone_inspection_format(out, ",\"ownerIndex\":%zu,\"kind\":", index);
            bone_inspection_string(out, kind);
            bone_inspection_text(out, ",\"snapshotTarget\":");
            if (rows[index].kind == BONE_EFFECT_RESOLUTION_PARAMETER) {
                bone_inspection_format(out, "\"effect-parameter:%zu\"}", rows[index].target);
            } else bone_inspection_text(out, "null}");
        }
    }
    bone_inspection_text(out, "],\"occurrences\":[");
    for (size_t index = 0; index < inspector->hir->semantic_reference_count; ++index) {
        const BoneSemanticReference *reference = &inspector->hir->semantic_references[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"kind\":"); bone_inspection_string(out, bone_inspection_reference_kind(reference->kind));
        bone_inspection_text(out, ",\"span\":"); bone_inspection_span(inspector, reference->span);
        bone_inspection_text(out, ",\"target\":");
        bone_inspection_format(out, "\"sem:1:%016llx%016llx\"}",
            (unsigned long long)reference->target_id.high,
            (unsigned long long)reference->target_id.low);
    }
    bone_inspection_text(out, "]}");
}

static void bone_inspection_type_facts(
    BoneInspector *inspector, const char *name, const char *prefix,
    const BoneType *facts, size_t count, bool semantic_ids
) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_string(out, name); bone_inspection_text(out, ":[");
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"subject\":");
        if (semantic_ids) bone_inspection_semantic_id(inspector, index);
        else bone_inspection_format(out, "\"%s:%zu\"", prefix, index);
        bone_inspection_text(out, ",\"type\":"); bone_inspection_type(inspector, facts[index]);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "]");
}

static bool bone_inspection_field_parent(
    const BoneSyntaxTree *syntax,
    BoneFieldId target,
    bool *is_variant,
    BoneDefId *owner,
    BoneVariantId *variant,
    size_t *ordinal
) {
    for (BoneDefId item = 0; item < syntax->item_count; ++item) {
        if (syntax->items[item].kind == BONE_ITEM_RECORD) {
            size_t index = 0;
            for (BoneFieldId field = syntax->items[item].first_field;
                field != BONE_AST_NONE; field = syntax->fields[field].next, ++index) {
                if (field == target) {
                    *is_variant = false; *owner = item; *variant = BONE_AST_NONE;
                    *ordinal = index;
                    return true;
                }
            }
        } else if (syntax->items[item].kind == BONE_ITEM_ENUM) {
            for (BoneVariantId entry = syntax->items[item].first_variant;
                entry != BONE_AST_NONE; entry = syntax->variants[entry].next) {
                size_t index = 0;
                for (BoneFieldId field = syntax->variants[entry].first_field;
                    field != BONE_AST_NONE; field = syntax->fields[field].next, ++index) {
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

static void bone_inspection_types(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"types\":{");
    bone_inspection_type_facts(inspector, "expressions", "expr", inspector->types->expressions,
        inspector->types->expression_count, false); bone_inspection_text(out, ",");
    bone_inspection_type_facts(inspector, "locals", "local", inspector->types->locals,
        inspector->types->local_count, false); bone_inspection_text(out, ",");
    bone_inspection_type_facts(inspector, "definitions", "definition", inspector->types->definitions,
        inspector->types->definition_count, true); bone_inspection_text(out, ",");
    bone_inspection_type_facts(inspector, "declaredSyntaxTypes", "syntax-type",
        inspector->types->declared_types, inspector->types->declared_type_count, false);
    bone_inspection_text(out, ",\"applications\":[");
    for (size_t index = 0; index < inspector->types->type_application_count; ++index) {
        const BoneTypeApplication *application = &inspector->types->type_applications[index];
        if (index != 0) bone_inspection_text(out, ",");
        const char *constructor
            = application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE ? "tuple" : "user";
        bone_inspection_format(out, "{\"id\":\"type-app:%zu\",\"constructor\":", index);
        bone_inspection_string(out, constructor); bone_inspection_text(out, ",\"definition\":");
        if (application->constructor == BONE_TYPE_CONSTRUCTOR_USER) {
            bone_inspection_semantic_id(inspector, application->definition);
        } else bone_inspection_text(out, "null");
        bone_inspection_text(out, ",\"arguments\":[");
        for (size_t argument = 0; argument < application->argument_count; ++argument) {
            if (argument != 0) bone_inspection_text(out, ",");
            bone_inspection_type(inspector, inspector->types->type_application_arguments[
                application->argument_offset + argument]);
        }
        bone_inspection_text(out, "]}");
    }
    bone_inspection_text(out, "],\"functionSignatures\":[");
    for (size_t index = 0; index < inspector->types->function_type_count; ++index) {
        const BoneFunctionType *function = &inspector->types->function_types[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"signature:%zu\",\"parameters\":[", index);
        for (size_t parameter = 0; parameter < function->parameter_count; ++parameter) {
            if (parameter != 0) bone_inspection_text(out, ",");
            bone_inspection_type(inspector, function->parameters[parameter]);
        }
        bone_inspection_text(out, "],\"accesses\":[");
        for (size_t parameter = 0; parameter < function->parameter_count; ++parameter) {
            if (parameter != 0) bone_inspection_text(out, ",");
            bone_inspection_string(out, bone_inspection_access(function->accesses[parameter]));
        }
        bone_inspection_text(out, "],\"result\":"); bone_inspection_type(inspector, function->result);
        bone_inspection_text(out, ",\"effects\":");
        bone_inspection_atoms(inspector, function->effects.atoms, function->effects.count);
        bone_inspection_text(out, ",\"rowTail\":");
        if (function->effect_parameter == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "%zu", function->effect_parameter);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"provenanceRoots\":[");
    for (size_t index = 0; index < inspector->types->provenance_count; ++index) {
        const BoneProvenanceSet *set = &inspector->types->provenances[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"provenance:%zu\",\"parameterIndexes\":[", index);
        for (size_t root = 0; root < set->root_count; ++root) {
            if (root != 0) bone_inspection_text(out, ",");
            bone_inspection_format(out, "%zu", inspector->types->provenance_roots[set->root_offset + root]);
        }
        bone_inspection_text(out, "]}");
    }
    bone_inspection_text(out, "],\"callInstantiations\":[");
    size_t call_count = 0;
    for (size_t index = 0; index < inspector->types->call_instantiation_count; ++index) {
        const BoneCallInstantiation *call = &inspector->types->call_instantiations[index];
        if (call->function == BONE_AST_NONE) continue;
        if (call_count++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"call\":\"expr:%zu\",\"function\":", index);
        bone_inspection_semantic_id(inspector, call->function); bone_inspection_text(out, ",\"arguments\":[");
        for (size_t argument = 0; argument < call->argument_count; ++argument) {
            if (argument != 0) bone_inspection_text(out, ",");
            bone_inspection_type(inspector, inspector->types->call_instantiation_arguments[
                call->argument_offset + argument]);
        }
        bone_inspection_text(out, "]}");
    }
    bone_inspection_text(out, "],\"coercions\":[");
    for (size_t index = 0; index < inspector->types->function_coercion_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        const BoneFunctionCoercion *coercion = &inspector->types->function_coercions[index];
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"expected\":", coercion->expression);
        bone_inspection_type(inspector, coercion->expected); bone_inspection_text(out, "}");
    }
    size_t emitted = 0;
    bone_inspection_text(out, "],\"methodResolutions\":[");
    for (size_t index = 0; index < inspector->types->method_resolution_count; ++index) {
        const BoneMethodResolution *method = &inspector->types->method_resolutions[index];
        if (method->kind == BONE_METHOD_RESOLUTION_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"call\":\"expr:%zu\",\"kind\":", index);
        bone_inspection_string(out, method->kind == BONE_METHOD_RESOLUTION_REQUIREMENT
            ? "requirement" : "implementation");
        bone_inspection_text(out, ",\"trait\":"); bone_inspection_semantic_id(inspector, method->trait);
        bone_inspection_text(out, ",\"implementation\":");
        if (method->kind == BONE_METHOD_RESOLUTION_IMPLEMENTATION) {
            bone_inspection_semantic_id(inspector, method->implementation);
        } else bone_inspection_text(out, "null");
        bone_inspection_format(out, ",\"requirementIndex\":%zu,\"methodIndex\":%zu}",
            method->requirement, method->method);
    }
    bone_inspection_text(out, "],\"memberResolutions\":{\"fields\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->member_resolution_count; ++index) {
        if (inspector->types->field_resolutions[index] == BONE_AST_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"fieldIndex\":%zu}",
            index, inspector->types->field_resolutions[index]);
    }
    bone_inspection_text(out, "],\"variants\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->member_resolution_count; ++index) {
        if (inspector->types->variant_resolutions[index] == BONE_AST_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"variantIndex\":%zu}",
            index, inspector->types->variant_resolutions[index]);
    }
    bone_inspection_text(out, "]},\"tupleProjections\":[");
    for (size_t index = 0; index < inspector->types->tuple_projection_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        size_t ordinal = inspector->types->tuple_projections[index];
        if (ordinal == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "%zu", ordinal);
    }
    bone_inspection_text(out, "],\"representations\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->representation_count; ++index) {
        const BoneTypeRepresentation *representation = &inspector->types->representations[index];
        if (representation->flavor == BONE_TYPE_DECLARATION_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"definition\":"); bone_inspection_semantic_id(inspector, index);
        const char *flavor = representation->flavor == BONE_TYPE_DECLARATION_DISTINCT
            ? "distinct" : "refined";
        bone_inspection_text(out, ",\"flavor\":"); bone_inspection_string(out, flavor);
        bone_inspection_text(out, ",\"type\":"); bone_inspection_type(inspector, representation->representation);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"constructions\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->construction_count; ++index) {
        const BoneTypeConstruction *construction = &inspector->types->constructions[index];
        if (construction->definition == BONE_AST_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"definition\":", index);
        bone_inspection_semantic_id(inspector, construction->definition);
        bone_inspection_text(out, ",\"representation\":"); bone_inspection_type(inspector, construction->representation);
        bone_inspection_text(out, ",\"result\":"); bone_inspection_type(inspector, construction->result);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"provenanceMappings\":{\"expressionCapability\":[");
    for (size_t index = 0; index < inspector->types->expression_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        BoneProvenanceId id = inspector->types->expression_capability_origins[index];
        bone_inspection_provenance(out, id);
    }
    bone_inspection_text(out, "],\"expressionOperation\":[");
    for (size_t index = 0; index < inspector->types->expression_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        BoneProvenanceId id = inspector->types->expression_operation_origins[index];
        bone_inspection_provenance(out, id);
    }
    bone_inspection_text(out, "],\"localCapability\":[");
    for (size_t index = 0; index < inspector->types->local_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        BoneProvenanceId id = inspector->types->local_capability_origins[index];
        bone_inspection_provenance(out, id);
    }
    bone_inspection_text(out, "],\"localOperation\":[");
    for (size_t index = 0; index < inspector->types->local_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        BoneProvenanceId id = inspector->types->local_operation_origins[index];
        bone_inspection_provenance(out, id);
    }
    bone_inspection_text(out, "]},\"variantConstructors\":[");
    for (size_t index = 0; index < inspector->types->variant_constructor_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        const BoneVariantConstructor *variant = &inspector->types->variant_constructors[index];
        bone_inspection_format(out, "{\"variantIndex\":%zu,\"owner\":", variant->variant);
        bone_inspection_type(inspector, variant->owner); bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"variants\":[");
    for (size_t index = 0; index < inspector->syntax->variant_count; ++index) {
        const BoneVariant *variant = &inspector->syntax->variants[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"variant:%zu\",\"owner\":", index);
        bone_inspection_semantic_id(inspector, variant->owner_item);
        bone_inspection_text(out, ",\"name\":");
        bone_inspection_source_span(inspector, variant->name);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"fields\":[");
    for (size_t index = 0; index < inspector->syntax->field_count; ++index) {
        bool is_variant = false;
        BoneDefId owner = BONE_AST_NONE;
        BoneVariantId variant = BONE_AST_NONE;
        size_t ordinal = 0;
        (void)bone_inspection_field_parent(inspector->syntax, index,
            &is_variant, &owner, &variant, &ordinal);
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"field:%zu\",\"parentKind\":", index);
        bone_inspection_string(out, is_variant ? "variant" : "record");
        bone_inspection_text(out, ",\"parent\":");
        if (is_variant) bone_inspection_format(out, "\"variant:%zu\"", variant);
        else bone_inspection_semantic_id(inspector, owner);
        bone_inspection_text(out, ",\"owner\":");
        bone_inspection_semantic_id(inspector, owner);
        bone_inspection_text(out, ",\"name\":");
        bone_inspection_source_span(inspector, inspector->syntax->fields[index].name);
        bone_inspection_format(out, ",\"ordinal\":%zu,\"ownerTypeParameters\":[", ordinal);
        BoneTypeParameterId parameter = inspector->syntax->items[owner].first_type_parameter;
        size_t parameter_count = 0;
        while (parameter != BONE_AST_NONE) {
            if (parameter_count++ != 0) bone_inspection_text(out, ",");
            bone_inspection_format(out, "\"type-parameter:%zu\"", parameter);
            parameter = inspector->syntax->type_parameters[parameter].next;
        }
        bone_inspection_text(out, "],\"type\":");
        bone_inspection_type(inspector, inspector->types->declared_types[
            inspector->syntax->fields[index].type]);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"patterns\":[");
    for (size_t index = 0; index < inspector->types->pattern_resolution_count; ++index) {
        const BonePattern *pattern = &inspector->syntax->patterns[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"subject\":\"pattern:%zu\",\"type\":", index);
        bone_inspection_type(inspector, inspector->types->pattern_types[index]);
        bone_inspection_text(out, ",\"variant\":");
        size_t variant = inspector->types->pattern_variant_resolutions[index];
        if (variant == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "\"variant:%zu\"", variant);
        bone_inspection_text(out, ",\"children\":[");
        BonePatternBindingId child = pattern->first_binding;
        BoneFieldId variant_field = variant == BONE_AST_NONE ? BONE_AST_NONE
            : inspector->syntax->variants[variant].first_field;
        size_t emitted_child = 0;
        while (child != BONE_AST_NONE) {
            const BonePatternBinding *edge = &inspector->syntax->pattern_bindings[child];
            if (emitted_child++ != 0) bone_inspection_text(out, ",");
            bone_inspection_format(out, "{\"pattern\":\"pattern:%zu\",\"type\":",
                edge->pattern);
            bone_inspection_type(inspector, inspector->types->pattern_types[edge->pattern]);
            bone_inspection_text(out, ",\"field\":");
            BoneFieldId field = pattern->kind == BONE_PATTERN_RECORD
                ? inspector->types->pattern_field_resolutions[child] : variant_field;
            if (field == BONE_AST_NONE) bone_inspection_text(out, "null");
            else bone_inspection_format(out, "\"field:%zu\"", field);
            bone_inspection_text(out, ",\"tupleOrdinal\":");
            size_t ordinal = inspector->types->pattern_tuple_ordinals[child];
            if (ordinal == BONE_AST_NONE) bone_inspection_text(out, "null");
            else bone_inspection_format(out, "%zu", ordinal);
            bone_inspection_text(out, "}");
            if (variant_field != BONE_AST_NONE) {
                variant_field = inspector->syntax->fields[variant_field].next;
            }
            child = edge->next;
        }
        bone_inspection_text(out, "]}");
    }
    bone_inspection_text(out, "],\"argumentFieldResolutions\":[");
    for (size_t index = 0; index < inspector->types->argument_resolution_count; ++index) {
        if (index != 0) bone_inspection_text(out, ",");
        size_t value = inspector->types->argument_field_resolutions[index];
        if (value == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "%zu", value);
    }
    bone_inspection_text(out, "],\"implementationTargets\":["); emitted = 0;
    for (size_t index = 0; index < inspector->types->implementation_target_count; ++index) {
        if (inspector->syntax->items[index].kind != BONE_ITEM_IMPLEMENTATION) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"definition\":");
        bone_inspection_semantic_id(inspector, index);
        bone_inspection_text(out, ",\"target\":");
        bone_inspection_type(inspector, inspector->types->implementation_targets[index]);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "]}");
}

static void bone_inspection_effect_row(
    BoneInspector *inspector, const char *owner_kind, size_t owner, const BoneEffectRow *row
) {
    bone_inspection_text(inspector->output, "{\"ownerKind\":");
    bone_inspection_string(inspector->output, owner_kind);
    bone_inspection_text(inspector->output, ",\"owner\":");
    if (strcmp(owner_kind, "function") == 0) bone_inspection_semantic_id(inspector, owner);
    else bone_inspection_format(inspector->output, "\"%s:%zu\"", owner_kind, owner);
    bone_inspection_text(inspector->output, ",\"inferred\":");
    bone_inspection_text(inspector->output, row->inferred ? "true" : "false");
    bone_inspection_text(inspector->output, ",\"rowTail\":");
    if (row->effect_parameter == BONE_AST_NONE) bone_inspection_text(inspector->output, "null");
    else bone_inspection_format(inspector->output, "%zu", row->effect_parameter);
    bone_inspection_text(inspector->output, ",\"atoms\":");
    bone_inspection_atoms(inspector, row->atoms, row->count);
    bone_inspection_text(inspector->output, "}");
}

static void bone_inspection_effects(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"effects\":{\"rows\":[");
    size_t emitted = 0;
    for (size_t group = 0; group < 3; ++group) {
        const BoneEffectRow *rows = group == 0 ? inspector->effects->functions
            : group == 1 ? inspector->effects->capability_members : inspector->effects->trait_methods;
        size_t count = group == 0 ? inspector->effects->function_count
            : group == 1 ? inspector->effects->capability_member_count
            : inspector->effects->trait_method_count;
        const char *kind = group == 0 ? "function" : group == 1 ? "capability-member" : "trait-method";
        for (size_t index = 0; index < count; ++index) {
            if (group == 0 && inspector->syntax->items[index].kind != BONE_ITEM_FUNCTION
                && inspector->syntax->items[index].kind != BONE_ITEM_TEST) continue;
            if (emitted++ != 0) bone_inspection_text(out, ",");
            bone_inspection_effect_row(inspector, kind, index, &rows[index]);
        }
    }
    bone_inspection_text(out, "],\"callInstantiations\":["); emitted = 0;
    for (size_t index = 0; index < inspector->effects->call_instantiation_count; ++index) {
        const BoneEffectCallInstantiation *call = &inspector->effects->call_instantiations[index];
        if (call->call == BONE_AST_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"call\":\"expr:%zu\",\"function\":", call->call);
        bone_inspection_semantic_id(inspector, call->function);
        bone_inspection_text(out, ",\"rowTail\":");
        if (call->parameter == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "%zu", call->parameter);
        bone_inspection_text(out, ",\"arguments\":");
        const BoneEffectAtom *arguments = call->argument_count == 0 ? NULL
            : &inspector->effects->call_arguments[call->argument_offset];
        bone_inspection_atoms(inspector, arguments, call->argument_count);
        bone_inspection_text(out, ",\"instantiatedRow\":");
        const BoneEffectAtom *row = call->row_count == 0 ? NULL
            : &inspector->effects->call_rows[call->row_offset];
        bone_inspection_atoms(inspector, row, call->row_count);
        bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "]}");
}

static const char *bone_inspection_contract_kind(BoneContractClauseKind kind) {
    return kind == BONE_CONTRACT_REQUIRES ? "requires"
        : kind == BONE_CONTRACT_FAILS ? "fails"
        : kind == BONE_CONTRACT_DECREASES ? "decreases" : "ensures";
}

static void bone_inspection_contracts(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"contracts\":{\"obligations\":[");
    for (size_t index = 0; index < inspector->contracts->obligation_count; ++index) {
        const BoneObligation *obligation = &inspector->contracts->obligations[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"obligation:%llu\",\"kind\":",
            (unsigned long long)obligation->id);
        bone_inspection_string(out, bone_inspection_contract_kind(obligation->kind));
        /* Outcome qualifiers are gone; the field stays for existing readers. */
        bone_inspection_text(out, ",\"outcome\":\"always\",\"predicate\":");
        if (obligation->predicate == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "\"expr:%zu\"", obligation->predicate);
        bone_inspection_text(out, ",\"predicateType\":");
        bone_inspection_type(inspector, obligation->predicate_type);
        /* The error of a `fails` guard line. */
        bone_inspection_text(out, ",\"error\":");
        if (obligation->error == BONE_AST_NONE) bone_inspection_text(out, "null");
        else bone_inspection_format(out, "\"expr:%zu\"", obligation->error);
        bone_inspection_text(out, ",\"resultType\":");
        if (obligation->result.available) bone_inspection_type(inspector, obligation->result.type);
        else bone_inspection_text(out, "null");
        bone_inspection_format(out, ",\"snapshotStart\":%zu,\"snapshotCount\":%zu}",
            obligation->first_snapshot, obligation->snapshot_count);
    }
    bone_inspection_text(out, "],\"snapshots\":[");
    for (size_t index = 0; index < inspector->contracts->snapshot_count; ++index) {
        const BoneSnapshot *snapshot = &inspector->contracts->snapshots[index];
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"id\":\"snapshot:%zu\",\"obligation\":\"obligation:%llu\","
            "\"oldExpression\":\"expr:%zu\",\"operand\":\"expr:%zu\",\"type\":",
            snapshot->id, (unsigned long long)snapshot->obligation,
            snapshot->old_expression, snapshot->operand);
        bone_inspection_type(inspector, snapshot->type); bone_inspection_text(out, "}");
    }
    bone_inspection_text(out, "],\"expressionSnapshots\":[");
    size_t emitted = 0;
    for (size_t index = 0; index < inspector->contracts->expression_count; ++index) {
        if (inspector->contracts->expression_snapshots[index] == BONE_AST_NONE) continue;
        if (emitted++ != 0) bone_inspection_text(out, ",");
        bone_inspection_format(out, "{\"expression\":\"expr:%zu\",\"snapshot\":\"snapshot:%zu\"}",
            index, inspector->contracts->expression_snapshots[index]);
    }
    bone_inspection_text(out, "]}");
}

static void bone_inspection_diagnostics(BoneInspector *inspector) {
    BoneInspectionBuffer *out = inspector->output;
    bone_inspection_text(out, "\"diagnostics\":{\"items\":[");
    for (size_t index = 0; index < inspector->diagnostics->count; ++index) {
        const BoneDiagnostic *diagnostic = &inspector->diagnostics->items[index];
        const BonePackageFile *file = bone_inspection_file(inspector, diagnostic->span.start);
        const BoneSource *source = file == NULL ? inspector->source : &file->source;
        size_t base = file == NULL ? 0 : file->aggregate_start;
        size_t start = diagnostic->span.start < base ? 0 : diagnostic->span.start - base;
        size_t end = diagnostic->span.end < base ? 0 : diagnostic->span.end - base;
        if (start > source->length) start = source->length;
        if (end > source->length) end = source->length;
        BonePosition start_position = bone_source_position(source, start);
        BonePosition end_position = bone_source_position(source, end);
        if (index != 0) bone_inspection_text(out, ",");
        bone_inspection_text(out, "{\"schema\":\"bone.diagnostic/1\",\"code\":");
        bone_inspection_string(out, diagnostic->code);
        bone_inspection_text(out, ",\"severity\":");
        bone_inspection_string(out, diagnostic->severity == BONE_SEVERITY_ERROR ? "error" : "warning");
        bone_inspection_text(out, ",\"message\":"); bone_inspection_string(out, diagnostic->message);
        bone_inspection_text(out, ",\"locations\":[{\"file\":");
        bone_inspection_path_string(out, inspector, file);
        bone_inspection_format(out, ",\"start\":{\"line\":%zu,\"column\":%zu},"
            "\"end\":{\"line\":%zu,\"column\":%zu},\"role\":\"primary\","
            "\"byteSpan\":{\"start\":%zu,\"end\":%zu}}]}",
            start_position.line, start_position.column, end_position.line,
            end_position.column, start, end);
    }
    bone_inspection_text(out, "]}");
}

bool bone_inspection_render(
    FILE *stream, const BonePackage *package, const BoneHirModule *hir,
    const BoneTypeTable *types, const BoneEffectTable *effects,
    const BoneContractTable *contracts, const BoneDiagnostics *diagnostics
) {
    if (stream == NULL || package == NULL || hir == NULL || types == NULL
        || effects == NULL || contracts == NULL || diagnostics == NULL) return false;
    BoneInspectionBuffer output = {0};
    BoneInspector inspector = {
        .output = &output, .package = package, .source = &package->source,
        .syntax = &package->syntax, .hir = hir, .types = types, .effects = effects,
        .contracts = contracts, .diagnostics = diagnostics,
    };
    bone_inspection_text(&output, "{"
        "\"producer\":{\"name\":\"bone\",\"version\":\"0.1.0-dev\"},\"package\":{\"kind\":");
    bone_inspection_string(&output, package->is_directory ? "directory" : "file");
    bone_inspection_format(&output, ",\"fileCount\":%zu},\"artifacts\":{",
        package->is_directory ? package->file_count : (size_t)1);
    bone_inspection_syntax(&inspector); bone_inspection_text(&output, ",");
    bone_inspection_hir(&inspector); bone_inspection_text(&output, ",");
    bone_inspection_types(&inspector); bone_inspection_text(&output, ",");
    bone_inspection_effects(&inspector); bone_inspection_text(&output, ",");
    bone_inspection_contracts(&inspector); bone_inspection_text(&output, ",");
    bone_inspection_diagnostics(&inspector);
    bone_inspection_text(&output, "}}\n");
    bool complete = !output.failed
        && fwrite(output.data, 1, output.length, stream) == output.length
        && ferror(stream) == 0;
    free(output.data);
    return complete;
}
