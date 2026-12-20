#include "bone/hir.h"
#include "bone/lexer.h"
#include "bone/intrinsic.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    BoneSpan name;
    BoneResolution resolution;
    size_t scope_depth;
} BoneBinding;

/* A lambda whose body is being resolved: the bindings below `boundary` are
   the bodies' around it, and a name found there is captured. */
typedef struct {
    BoneDefId lambda;
    size_t boundary;
} BoneLambdaScope;

typedef struct {
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    BoneHirModule *module;
    BoneDiagnostics *diagnostics;
    BoneLambdaScope lambdas[64];
    size_t lambda_depth;
    BoneBinding *bindings;
    size_t binding_count;
    size_t binding_capacity;
    size_t scope_depth;
    size_t traversal_depth;
    size_t loop_depth;
    BoneDefId current_definition;
    BoneDefId refinement_self_definition;
    /* Resolving the error of a `fails` guard line, for the wording of an
       unresolved name there. */
    bool fails_error;
    /* The match arms whose guard or value is being resolved, innermost
       first: a name a bare variant at the top of one of them has is left
       to the type checker to report. */
    const struct BoneResolverArm *arms;
    /* The caller's file scopes followed by the prelude's scope, if any. */
    const BoneHirFileScope *scopes;
    size_t scope_count;
    size_t file_scope_count;
    /* Index of the prelude's scope in scopes, or BONE_AST_NONE. */
    size_t prelude_scope;
    /* The packages scopes belong to; none for a single package. */
    const BonePackageUnit *packages;
    size_t package_count;
    BoneDefId *import_targets;
    BoneSpan *import_names;
    /* Declarations by name: name_buckets[hash % name_bucket_count] is the
       first declaration whose name hashes there, name_next the next one, in
       declaration order; see bone_resolver_index_names. */
    size_t *name_buckets;
    size_t *name_next;
    size_t name_bucket_count;
    bool package_aware;
    bool allocation_failed;
    bool traversal_limit_reported;
} BoneResolver;

typedef struct BoneResolverArm {
    BonePatternId pattern;
    const struct BoneResolverArm *outer;
} BoneResolverArm;

void bone_hir_module_init(BoneHirModule *module) {
    memset(module, 0, sizeof(*module));
}

static size_t bone_hir_syntax_slot(
    const BoneHirModule *module,
    BoneLocalKind kind,
    size_t syntax_id
) {
    if ((size_t)kind > BONE_LOCAL_PATTERN) return SIZE_MAX;
    size_t start = module->syntax_local_offsets[kind];
    size_t end = kind == BONE_LOCAL_PATTERN
        ? module->local_capacity : module->syntax_local_offsets[kind + 1];
    return syntax_id < end - start ? start + syntax_id : SIZE_MAX;
}

BoneLocalId bone_hir_local_for(
    const BoneHirModule *module,
    BoneDefId owner,
    BoneLocalKind kind,
    size_t syntax_id
) {
    size_t slot = bone_hir_syntax_slot(module, kind, syntax_id);
    if (slot == SIZE_MAX || module->syntax_locals == NULL) return BONE_AST_NONE;
    BoneLocalId local = module->syntax_locals[slot];
    if (local == BONE_AST_NONE || module->locals[local].owner != owner) {
        return BONE_AST_NONE;
    }
    return local;
}

void bone_hir_module_free(BoneHirModule *module) {
    free(module->definitions);
    free(module->locals);
    free(module->captures);
    free(module->syntax_locals);
    free(module->resolutions);
    free(module->expression_owners);
    free(module->type_resolutions);
    free(module->effect_resolutions);
    free(module->type_effect_resolutions);
    free(module->trait_resolutions);
    free(module->bound_resolutions);
    free(module->semantic_references);
    free(module->import_resolutions);
    free(module->file_scopes);
    free(module->item_files);
    memset(module, 0, sizeof(*module));
}

static bool bone_span_equal(const BoneSource *source, BoneSpan left, BoneSpan right) {
    size_t left_length = left.end - left.start;
    size_t right_length = right.end - right.start;
    return left_length == right_length
        && memcmp(source->text + left.start, source->text + right.start, left_length) == 0;
}

static int bone_path_next_byte(const BoneSource *source, BoneSpan span, size_t *cursor) {
    while (*cursor < span.end) {
        unsigned char byte = (unsigned char)source->text[*cursor];
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
            ++*cursor;
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '/') {
            *cursor += 2;
            while (*cursor < span.end
                && source->text[*cursor] != '\r'
                && source->text[*cursor] != '\n') {
                ++*cursor;
            }
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '*') {
            *cursor += 2;
            size_t depth = 1;
            while (*cursor < span.end && depth != 0) {
                if (*cursor + 1 < span.end
                    && source->text[*cursor] == '/'
                    && source->text[*cursor + 1] == '*') {
                    ++depth;
                    *cursor += 2;
                } else if (*cursor + 1 < span.end
                    && source->text[*cursor] == '*'
                    && source->text[*cursor + 1] == '/') {
                    --depth;
                    *cursor += 2;
                } else {
                    ++*cursor;
                }
            }
            continue;
        }
        ++*cursor;
        return (int)byte;
    }
    return -1;
}

static bool bone_path_span_equal(const BoneSource *source, BoneSpan left, BoneSpan right) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = bone_path_next_byte(source, left, &left_cursor);
        int right_byte = bone_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) {
            return false;
        }
        if (left_byte < 0) {
            return true;
        }
    }
}

static void bone_semantic_hash_byte(BoneSemanticId *hash, unsigned char byte) {
    hash->high ^= byte;
    hash->high *= UINT64_C(1099511628211);
    hash->low ^= byte;
    hash->low *= UINT64_C(14029467366897019727);
}

static void bone_semantic_hash_text(
    BoneSemanticId *hash,
    const char *text,
    size_t length
) {
    for (size_t index = 0; index < length; ++index) {
        bone_semantic_hash_byte(hash, (unsigned char)text[index]);
    }
    bone_semantic_hash_byte(hash, 0xff);
}

static void bone_semantic_hash_path(
    BoneSemanticId *hash,
    const BoneSource *source,
    BoneSpan path
) {
    size_t cursor = path.start;
    int byte;
    while ((byte = bone_path_next_byte(source, path, &cursor)) >= 0) {
        bone_semantic_hash_byte(hash, (unsigned char)byte);
    }
    bone_semantic_hash_byte(hash, 0xff);
}

static bool bone_semantic_id_equal(BoneSemanticId left, BoneSemanticId right) {
    return left.high == right.high && left.low == right.low;
}

static bool bone_stable_identity_valid(const BoneSource *source, BoneSpan span) {
    if (span.end < span.start + 3 || source->text[span.start] != '"'
        || source->text[span.end - 1] != '"') return false;
    for (size_t index = span.start + 1; index + 1 < span.end; ++index) {
        unsigned char byte = (unsigned char)source->text[index];
        bool valid = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')
            || (byte >= '0' && byte <= '9') || byte == '.' || byte == '_'
            || byte == '-' || byte == ':' || byte == '/';
        if (!valid) return false;
    }
    return true;
}

static BoneSemanticId bone_resolver_semantic_id(
    BoneResolver *resolver,
    size_t item_index
) {
    static const char version[] = "bone.semantic-id/1";
    const BoneSyntaxItem *item = &resolver->syntax->items[item_index];
    BoneSemanticId hash = {
        UINT64_C(14695981039346656037),
        UINT64_C(7809847782465536322),
    };
    bone_semantic_hash_text(&hash, version, sizeof(version) - 1);
    /* A dependency's identities are derived with its directory relative to
       the root package's, so they never collide with the root's; the root's
       own identities do not depend on where it is. */
    size_t file = resolver->module->item_files[item_index];
    size_t package = resolver->scopes[file].package;
    if (package != 0 && package < resolver->package_count
        && resolver->packages[package].qualifier != NULL) {
        static const char domain[] = "package";
        const char *qualifier = resolver->packages[package].qualifier;
        bone_semantic_hash_text(&hash, domain, sizeof(domain) - 1);
        bone_semantic_hash_text(&hash, qualifier, strlen(qualifier));
    }
    if (item->stable_identity.start != item->stable_identity.end) {
        static const char domain[] = "stable";
        bone_semantic_hash_text(&hash, domain, sizeof(domain) - 1);
        bone_semantic_hash_text(
            &hash,
            resolver->source->text + item->stable_identity.start + 1,
            item->stable_identity.end - item->stable_identity.start - 2
        );
        return hash;
    }
    static const char domain[] = "current";
    bone_semantic_hash_text(&hash, domain, sizeof(domain) - 1);
    bone_semantic_hash_path(&hash, resolver->source, resolver->scopes[file].module_name);
    unsigned char kind = (unsigned char)item->kind;
    bone_semantic_hash_byte(&hash, kind);
    bone_semantic_hash_byte(&hash, 0xff);
    bone_semantic_hash_path(&hash, resolver->source, item->name);
    return hash;
}

static void bone_resolver_add_semantic_reference(
    BoneResolver *resolver,
    BoneSemanticReferenceKind kind,
    BoneSpan span,
    BoneDefId target
) {
    if (target >= resolver->module->definition_count
        || resolver->module->semantic_reference_count
            >= resolver->module->semantic_reference_capacity) {
        resolver->allocation_failed = true;
        return;
    }
    resolver->module->semantic_references[
        resolver->module->semantic_reference_count++
    ] = (BoneSemanticReference){
        .kind = kind,
        .span = span,
        .target = target,
        .target_id = resolver->module->definitions[target].semantic_id,
    };
}

static bool bone_span_text_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool bone_resolver_allocate(BoneResolver *resolver) {
    const BoneSyntaxTree *syntax = resolver->syntax;
    if (syntax->item_count > SIZE_MAX / sizeof(*resolver->module->definitions)
        || syntax->expression_count > SIZE_MAX / sizeof(*resolver->module->resolutions)
        || syntax->type_count > SIZE_MAX / sizeof(*resolver->module->type_resolutions)) {
        return false;
    }
    size_t reference_capacity = syntax->item_count;
    if (syntax->import_count > SIZE_MAX - reference_capacity) return false;
    reference_capacity += syntax->import_count;
    if (syntax->expression_count > SIZE_MAX - reference_capacity) return false;
    reference_capacity += syntax->expression_count;
    if (syntax->type_count > SIZE_MAX - reference_capacity) return false;
    reference_capacity += syntax->type_count;
    if (syntax->item_count > SIZE_MAX - reference_capacity) return false;
    reference_capacity += syntax->item_count;
    if (syntax->type_parameter_count > SIZE_MAX - reference_capacity) return false;
    reference_capacity += syntax->type_parameter_count;
    if (reference_capacity > SIZE_MAX / sizeof(*resolver->module->semantic_references)) {
        return false;
    }
    size_t import_count = resolver->package_aware ? syntax->import_count : 0;
#define CHARGE(count) do { if (!bone_resource_charge_arena(count)) return false; } while (0)
    CHARGE(syntax->item_count);
    CHARGE(syntax->expression_count);
    CHARGE(syntax->expression_count);
    CHARGE(syntax->expression_count);
    CHARGE(syntax->type_count);
    CHARGE(syntax->effect_count);
    CHARGE(syntax->type_count);
    CHARGE(syntax->item_count);
    CHARGE(syntax->type_parameter_count);
    CHARGE(reference_capacity);
    CHARGE(import_count);
    CHARGE(resolver->scope_count);
    CHARGE(syntax->item_count);
    CHARGE(import_count);
    CHARGE(import_count);
#undef CHARGE

    resolver->module->definition_count = syntax->item_count;
    resolver->module->resolution_count = syntax->expression_count;
    resolver->module->type_resolution_count = syntax->type_count;
    resolver->module->effect_resolution_count = syntax->effect_count;
    resolver->module->type_effect_resolution_count = syntax->type_count;
    resolver->module->trait_resolution_count = syntax->item_count;
    resolver->module->bound_resolution_count = syntax->type_parameter_count;
    resolver->module->semantic_reference_capacity = reference_capacity;
    resolver->module->import_resolution_count
        = resolver->package_aware ? syntax->import_count : 0;
    resolver->module->file_scope_count = resolver->file_scope_count;
    resolver->module->definitions = calloc(
        syntax->item_count,
        sizeof(*resolver->module->definitions)
    );
    resolver->module->resolutions = calloc(
        syntax->expression_count,
        sizeof(*resolver->module->resolutions)
    );
    resolver->module->expression_owners = malloc(
        syntax->expression_count * sizeof(*resolver->module->expression_owners)
    );
    resolver->module->type_resolutions = calloc(
        syntax->type_count,
        sizeof(*resolver->module->type_resolutions)
    );
    resolver->module->effect_resolutions = calloc(
        syntax->effect_count,
        sizeof(*resolver->module->effect_resolutions)
    );
    resolver->module->type_effect_resolutions = malloc(
        syntax->type_count * sizeof(*resolver->module->type_effect_resolutions)
    );
    resolver->module->trait_resolutions = calloc(
        syntax->item_count, sizeof(*resolver->module->trait_resolutions)
    );
    resolver->module->bound_resolutions = calloc(
        syntax->type_parameter_count, sizeof(*resolver->module->bound_resolutions)
    );
    resolver->module->semantic_references = malloc(
        reference_capacity * sizeof(*resolver->module->semantic_references)
    );
    resolver->module->import_resolutions = calloc(
        resolver->module->import_resolution_count,
        sizeof(*resolver->module->import_resolutions)
    );
    resolver->module->file_scopes = malloc(
        resolver->file_scope_count * sizeof(*resolver->module->file_scopes)
    );
    resolver->module->item_files = malloc(
        syntax->item_count * sizeof(*resolver->module->item_files)
    );
    resolver->import_targets = malloc(import_count * sizeof(*resolver->import_targets));
    resolver->import_names = malloc(import_count * sizeof(*resolver->import_names));

    if ((syntax->item_count != 0 && resolver->module->definitions == NULL)
        || (syntax->expression_count != 0 && resolver->module->resolutions == NULL)
        || (syntax->expression_count != 0 && resolver->module->expression_owners == NULL)
        || (syntax->type_count != 0 && resolver->module->type_resolutions == NULL)
        || (syntax->effect_count != 0 && resolver->module->effect_resolutions == NULL)
        || (syntax->type_count != 0
            && resolver->module->type_effect_resolutions == NULL)
        || (syntax->item_count != 0 && resolver->module->trait_resolutions == NULL)
        || (syntax->type_parameter_count != 0
            && resolver->module->bound_resolutions == NULL)
        || (reference_capacity != 0 && resolver->module->semantic_references == NULL)
        || (resolver->module->import_resolution_count != 0
            && resolver->module->import_resolutions == NULL)
        || resolver->module->file_scopes == NULL
        || (syntax->item_count != 0 && resolver->module->item_files == NULL)
        || (import_count != 0
            && (resolver->import_targets == NULL || resolver->import_names == NULL))) {
        return false;
    }
    memcpy(
        resolver->module->file_scopes,
        resolver->scopes,
        resolver->file_scope_count * sizeof(*resolver->scopes)
    );
    for (size_t file = 0; file < resolver->scope_count; ++file) {
        const BoneHirFileScope *scope = &resolver->scopes[file];
        for (size_t item = scope->item_start;
            item < scope->item_start + scope->item_count;
            ++item) {
            resolver->module->item_files[item] = file;
        }
    }
    for (size_t index = 0; index < import_count; ++index) {
        resolver->import_targets[index] = BONE_AST_NONE;
        resolver->import_names[index] = syntax->imports[index].name;
    }
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        resolver->module->expression_owners[index] = BONE_AST_NONE;
    }
    for (size_t index = 0; index < syntax->item_count; ++index) {
        resolver->module->trait_resolutions[index] = (BoneResolution){
            .kind = BONE_RESOLUTION_NOT_APPLICABLE,
            .target = BONE_AST_NONE,
        };
    }
    for (size_t index = 0; index < syntax->type_parameter_count; ++index) {
        resolver->module->bound_resolutions[index] = (BoneResolution){
            .kind = BONE_RESOLUTION_NOT_APPLICABLE,
            .target = BONE_AST_NONE,
        };
    }
    for (size_t index = 0; index < resolver->module->import_resolution_count; ++index) {
        resolver->module->import_resolutions[index] = (BoneResolution){
            .kind = BONE_RESOLUTION_ERROR,
            .target = BONE_AST_NONE,
        };
    }
    for (size_t index = 0; index < syntax->effect_count; ++index) {
        resolver->module->effect_resolutions[index] = (BoneEffectResolution){
            BONE_EFFECT_RESOLUTION_ATOM, BONE_AST_NONE
        };
    }
    for (size_t index = 0; index < syntax->type_count; ++index) {
        resolver->module->type_effect_resolutions[index] = (BoneEffectResolution){
            BONE_EFFECT_RESOLUTION_ERROR, BONE_AST_NONE
        };
    }
    if (syntax->parameter_count > SIZE_MAX - syntax->statement_count) {
        return false;
    }
    size_t local_capacity = syntax->parameter_count + syntax->statement_count;
    if (local_capacity > SIZE_MAX - syntax->pattern_count) {
        return false;
    }
    local_capacity += syntax->pattern_count;
    if (local_capacity > SIZE_MAX / sizeof(*resolver->module->locals)
        || local_capacity > SIZE_MAX / sizeof(*resolver->bindings)) {
        return false;
    }
    if (!bone_resource_charge_arena(local_capacity)
        || !bone_resource_charge_arena(local_capacity)) return false;
    resolver->module->locals = calloc(local_capacity, sizeof(*resolver->module->locals));
    resolver->module->syntax_locals
        = malloc(local_capacity * sizeof(*resolver->module->syntax_locals));
    resolver->bindings = calloc(local_capacity, sizeof(*resolver->bindings));
    if (local_capacity != 0
        && (resolver->module->locals == NULL || resolver->bindings == NULL
            || resolver->module->syntax_locals == NULL)) {
        return false;
    }
    for (size_t index = 0; index < local_capacity; ++index) {
        resolver->module->syntax_locals[index] = BONE_AST_NONE;
    }
    resolver->module->syntax_local_offsets[BONE_LOCAL_PARAMETER] = 0;
    resolver->module->syntax_local_offsets[BONE_LOCAL_BINDING] = syntax->parameter_count;
    resolver->module->syntax_local_offsets[BONE_LOCAL_PATTERN]
        = syntax->parameter_count + syntax->statement_count;
    resolver->module->local_capacity = local_capacity;
    resolver->module->local_room = local_capacity;
    resolver->binding_capacity = local_capacity;
    return true;
}

static size_t bone_resolver_owner_file(const BoneResolver *resolver, BoneDefId owner) {
    return owner < resolver->syntax->item_count
        ? resolver->module->item_files[owner]
        : BONE_AST_NONE;
}

static bool bone_resolver_same_module(
    const BoneResolver *resolver,
    size_t left_file,
    size_t right_file
) {
    return left_file < resolver->scope_count && right_file < resolver->scope_count
        && resolver->scopes[left_file].package == resolver->scopes[right_file].package
        && bone_path_span_equal(
            resolver->source,
            resolver->scopes[left_file].module_name,
            resolver->scopes[right_file].module_name
        );
}

/*
 * The package that the first segment of path names among the dependencies of
 * file's package, or BONE_AST_NONE; rest receives the path after that segment,
 * empty when there is nothing after it.
 */
static size_t bone_resolver_dependency(
    const BoneResolver *resolver,
    size_t file,
    BoneSpan path,
    BoneSpan *rest
) {
    size_t package = resolver->scopes[file].package;
    if (file == resolver->prelude_scope || package >= resolver->package_count) {
        return BONE_AST_NONE;
    }
    const BonePackageUnit *unit = &resolver->packages[package];
    for (size_t index = 0; index < unit->dependency_count; ++index) {
        const char *name = unit->dependencies[index].name;
        size_t cursor = path.start;
        size_t matched = 0;
        int byte;
        bool equal = true;
        while ((byte = bone_path_next_byte(resolver->source, path, &cursor)) >= 0
            && byte != '.') {
            equal = equal && (unsigned char)name[matched] == byte;
            if (equal) ++matched;
        }
        if (!equal || name[matched] != '\0') continue;
        *rest = (BoneSpan){byte < 0 ? path.end : cursor, path.end};
        return unit->dependencies[index].package;
    }
    return BONE_AST_NONE;
}

static size_t bone_resolver_name_hash(
    const BoneResolver *resolver, BoneSpan name, bool test
) {
    uint64_t hash = UINT64_C(14695981039346656037);
    if (test) {
        /* A test label is hashed by its value, so that spellings of one
           label meet in one bucket. */
        char *bytes = NULL;
        size_t length = 0;
        if (bone_text_literal_value(resolver->source, name, &bytes, &length)) {
            for (size_t index = 0; index < length; ++index) {
                hash ^= (unsigned char)bytes[index];
                hash *= UINT64_C(1099511628211);
            }
        }
        free(bytes);
        return (size_t)(hash % resolver->name_bucket_count);
    }
    size_t cursor = name.start;
    int byte;
    while ((byte = bone_path_next_byte(resolver->source, name, &cursor)) >= 0) {
        hash ^= (unsigned char)byte;
        hash *= UINT64_C(1099511628211);
    }
    return (size_t)(hash % resolver->name_bucket_count);
}

/* Indexes every declaration by its name, so that finding a name looks only
   at the declarations of that name (and of names whose hash collides). */
static bool bone_resolver_index_names(BoneResolver *resolver) {
    size_t count = resolver->syntax->item_count;
    resolver->name_bucket_count = count * 2 + 1;
    resolver->name_buckets = malloc(
        resolver->name_bucket_count * sizeof(*resolver->name_buckets));
    resolver->name_next = malloc((count == 0 ? 1 : count) * sizeof(*resolver->name_next));
    if (resolver->name_buckets == NULL || resolver->name_next == NULL) {
        resolver->allocation_failed = true;
        resolver->name_bucket_count = 0;
        return false;
    }
    for (size_t bucket = 0; bucket < resolver->name_bucket_count; ++bucket) {
        resolver->name_buckets[bucket] = BONE_AST_NONE;
    }
    for (size_t index = count; index > 0; --index) {
        const BoneSyntaxItem *item = &resolver->syntax->items[index - 1];
        resolver->name_next[index - 1] = BONE_AST_NONE;
        if (item->is_lambda) continue;
        size_t bucket = bone_resolver_name_hash(
            resolver, item->name, item->kind == BONE_ITEM_TEST);
        resolver->name_next[index - 1] = resolver->name_buckets[bucket];
        resolver->name_buckets[bucket] = index - 1;
    }
    return true;
}

/* The first declaration in bucket order that may be named name. */
static size_t bone_resolver_named_first(
    const BoneResolver *resolver, BoneSpan name, bool test
) {
    if (resolver->name_bucket_count == 0) return BONE_AST_NONE;
    return resolver->name_buckets[bone_resolver_name_hash(resolver, name, test)];
}

static BoneResolution bone_resolver_visible_definition(
    BoneResolver *resolver,
    BoneDefId owner,
    BoneSpan name
) {
    size_t file = bone_resolver_owner_file(resolver, owner);
    if (file == BONE_AST_NONE) return (BoneResolution){BONE_RESOLUTION_ERROR, BONE_AST_NONE};
    for (size_t definition = bone_resolver_named_first(resolver, name, false);
        definition != BONE_AST_NONE;
        definition = resolver->name_next[definition]) {
        if (resolver->syntax->items[definition].kind == BONE_ITEM_TEST) continue;
        if (bone_resolver_same_module(
                resolver, file, resolver->module->item_files[definition]
            ) && bone_path_span_equal(
                resolver->source,
                resolver->module->definitions[definition].name,
                name
            )) {
            return (BoneResolution){BONE_RESOLUTION_DEFINITION, definition};
        }
    }
    const BoneHirFileScope *scope = &resolver->scopes[file];
    for (size_t offset = 0; offset < scope->import_count; ++offset) {
        size_t import = scope->import_start + offset;
        if (resolver->import_targets[import] != BONE_AST_NONE
            && bone_path_span_equal(
                resolver->source, resolver->import_names[import], name
            )) {
            return (BoneResolution){
                BONE_RESOLUTION_DEFINITION, resolver->import_targets[import]
            };
        }
    }
    /* The prelude's public declarations are visible everywhere, after the
       module's own declarations and its imports. */
    if (resolver->prelude_scope != BONE_AST_NONE && file != resolver->prelude_scope) {
        const BoneHirFileScope *prelude = &resolver->scopes[resolver->prelude_scope];
        for (size_t offset = 0; offset < prelude->item_count; ++offset) {
            size_t definition = prelude->item_start + offset;
            if (resolver->syntax->items[definition].kind != BONE_ITEM_TEST
                && resolver->syntax->items[definition].is_public
                && bone_path_span_equal(
                    resolver->source,
                    resolver->module->definitions[definition].name,
                    name
                )) {
                return (BoneResolution){BONE_RESOLUTION_DEFINITION, definition};
            }
        }
    }
    return (BoneResolution){BONE_RESOLUTION_ERROR, BONE_AST_NONE};
}

/* The capture of `outer` by the lambda of scope `level`, made on first use. */
/* The local of the lambda at `level` that copies `outer`, named where the
   name first occurs in the lambda. */
static BoneLocalId bone_resolver_capture(BoneResolver *resolver, size_t level,
    BoneLocalId outer, BoneSpan use) {
    BoneHirModule *module = resolver->module;
    BoneDefId lambda = resolver->lambdas[level].lambda;
    for (size_t index = module->capture_count; index > 0; --index) {
        const BoneHirCapture *capture = &module->captures[index - 1];
        if (capture->lambda == lambda && capture->outer == outer) return capture->inner;
    }
    if (module->capture_count == module->capture_capacity) {
        size_t capacity = module->capture_capacity == 0 ? 8 : module->capture_capacity * 2;
        BoneHirCapture *captures = realloc(module->captures, capacity * sizeof(*captures));
        if (captures == NULL || !bone_resource_charge_arena(capacity)) {
            if (captures != NULL) module->captures = captures;
            resolver->allocation_failed = true;
            return BONE_AST_NONE;
        }
        module->captures = captures;
        module->capture_capacity = capacity;
    }
    if (module->local_count == module->local_room) {
        size_t capacity = module->local_room * 2 + 8;
        BoneHirLocal *locals = realloc(module->locals, capacity * sizeof(*locals));
        if (locals == NULL || !bone_resource_charge_arena(capacity)) {
            if (locals != NULL) module->locals = locals;
            resolver->allocation_failed = true;
            return BONE_AST_NONE;
        }
        module->locals = locals;
        module->local_room = capacity;
    }
    BoneLocalId inner = module->local_count++;
    module->locals[inner] = (BoneHirLocal){
        .kind = BONE_LOCAL_CAPTURE,
        .name = use,
        .owner = lambda,
        .syntax_id = outer,
        .access = BONE_ACCESS_OWNED,
        .mutable = false,
    };
    module->captures[module->capture_count++] = (BoneHirCapture){lambda, outer, inner};
    return inner;
}

static BoneResolution bone_resolver_lookup(BoneResolver *resolver, BoneSpan name) {
    for (size_t index = resolver->binding_count; index > 0; --index) {
        BoneBinding *binding = &resolver->bindings[index - 1];
        if (bone_span_equal(resolver->source, binding->name, name)) {
            BoneResolution resolution = binding->resolution;
            /* A name bound outside a lambda is captured by it, and by each
               lambda between the two. */
            size_t level = resolver->lambda_depth;
            while (level > 0 && resolver->lambdas[level - 1].boundary >= index) --level;
            for (; level < resolver->lambda_depth
                    && resolution.kind == BONE_RESOLUTION_LOCAL; ++level) {
                BoneLocalId inner = bone_resolver_capture(resolver, level, resolution.target,
                    name);
                if (inner == BONE_AST_NONE) return (BoneResolution){.kind = BONE_RESOLUTION_ERROR};
                resolution.target = inner;
            }
            return resolution;
        }
    }
    BoneResolution definition = bone_resolver_visible_definition(
        resolver, resolver->current_definition, name
    );
    if (definition.kind == BONE_RESOLUTION_DEFINITION) return definition;
    return (BoneResolution){.kind = BONE_RESOLUTION_ERROR};
}

static bool bone_resolver_add_binding(
    BoneResolver *resolver,
    BoneSpan name,
    BoneLocalKind kind,
    size_t syntax_id
) {
    /* `_` binds nothing: `let _ = …` twice, or two `_` parameters, never
       collide, and no expression names one. */
    bool discard = bone_span_text_equal(resolver->source, name, "_");
    for (size_t index = resolver->binding_count; !discard && index > 0; --index) {
        BoneBinding *binding = &resolver->bindings[index - 1];
        if (binding->scope_depth != resolver->scope_depth) {
            break;
        }
        if (bone_span_equal(resolver->source, binding->name, name)) {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-RESOLVE-003",
                BONE_SEVERITY_ERROR,
                name,
                "duplicate name in the same lexical scope"
            );
            break;
        }
    }

    if (resolver->binding_count >= resolver->binding_capacity) {
        resolver->allocation_failed = true;
        return false;
    }
    BoneLocalId local = bone_hir_local_for(
        resolver->module, resolver->current_definition, kind, syntax_id
    );
    if (local == BONE_AST_NONE) {
        if (resolver->module->local_count >= resolver->module->local_room) {
            resolver->allocation_failed = true;
            return false;
        }
        local = resolver->module->local_count++;
        resolver->module->locals[local] = (BoneHirLocal){
            .kind = kind,
            .name = name,
            .owner = resolver->current_definition,
            .syntax_id = syntax_id,
            .access = kind == BONE_LOCAL_PARAMETER
                ? resolver->syntax->parameters[syntax_id].access : BONE_ACCESS_OWNED,
            .mutable = kind == BONE_LOCAL_BINDING
                && syntax_id < resolver->syntax->statement_count
                && resolver->syntax->statements[syntax_id].kind == BONE_STATEMENT_VAR,
        };
        size_t slot = bone_hir_syntax_slot(resolver->module, kind, syntax_id);
        if (slot != SIZE_MAX) resolver->module->syntax_locals[slot] = local;
    }
    if (discard) return true;
    resolver->bindings[resolver->binding_count++] = (BoneBinding){
        .name = name,
        .resolution = {.kind = BONE_RESOLUTION_LOCAL, .target = local},
        .scope_depth = resolver->scope_depth,
    };
    return true;
}

static void bone_resolver_expression(BoneResolver *resolver, BoneExprId expression_id);

/* The names a pattern binds, in order; alternatives bind those of their
   first. `count` counts them all, `names` holds the first `capacity`. */
static void bone_resolver_pattern_names(
    const BoneResolver *resolver, BonePatternId pattern_id,
    BoneSpan *names, size_t capacity, size_t *count
) {
    const BonePattern *pattern = &resolver->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_BINDING) {
        if (*count < capacity) names[*count] = pattern->name;
        ++*count;
        return;
    }
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = resolver->syntax->pattern_bindings[child].next) {
        bone_resolver_pattern_names(resolver,
            resolver->syntax->pattern_bindings[child].pattern, names, capacity, count);
        if (pattern->kind == BONE_PATTERN_OR) break;
    }
}

static bool bone_resolver_name_among(
    const BoneResolver *resolver, BoneSpan name, const BoneSpan *names, size_t count
) {
    for (size_t index = 0; index < count; ++index) {
        if (bone_span_equal(resolver->source, names[index], name)) return true;
    }
    return false;
}

/* Every alternative of a pattern binds the names its first binds. */
static void bone_resolver_check_alternatives(
    BoneResolver *resolver, const BonePattern *pattern
) {
    size_t capacity = resolver->syntax->pattern_count;
    BoneSpan *first = malloc(capacity * sizeof(*first));
    BoneSpan *other = malloc(capacity * sizeof(*other));
    if (first == NULL || other == NULL) {
        free(first);
        free(other);
        resolver->allocation_failed = true;
        return;
    }
    BonePatternBindingId child = pattern->first_binding;
    size_t first_count = 0;
    bone_resolver_pattern_names(resolver,
        resolver->syntax->pattern_bindings[child].pattern, first, capacity, &first_count);
    for (child = resolver->syntax->pattern_bindings[child].next; child != BONE_AST_NONE;
        child = resolver->syntax->pattern_bindings[child].next) {
        BonePatternId alternative = resolver->syntax->pattern_bindings[child].pattern;
        size_t other_count = 0;
        bone_resolver_pattern_names(resolver, alternative, other, capacity, &other_count);
        BoneSpan missing = {0};
        bool extra = false;
        for (size_t index = 0; index < other_count && missing.end == 0; ++index) {
            if (!bone_resolver_name_among(resolver, other[index], first, first_count)) {
                missing = other[index];
                extra = true;
            }
        }
        for (size_t index = 0; index < first_count && missing.end == 0; ++index) {
            if (!bone_resolver_name_among(resolver, first[index], other, other_count)) {
                missing = first[index];
            }
        }
        if (missing.end != 0) {
            bone_diagnostics_add(resolver->diagnostics, "BONE-MATCH-003",
                BONE_SEVERITY_ERROR, resolver->syntax->patterns[alternative].span,
                extra
                    ? "every alternative binds the same names, but this one binds '%.*s' "
                        "and the first does not"
                    : "every alternative binds the same names, but this one does not "
                        "bind '%.*s'",
                (int)(missing.end - missing.start),
                resolver->source->text + missing.start);
        }
    }
    free(first);
    free(other);
}

/*
 * Declares the names a pattern binds. The names of an alternative after the
 * first are the locals of the first alternative's names: with `declared` set
 * (not SIZE_MAX), a name is looked up among the bindings from there on
 * instead of being declared.
 */
static bool bone_resolver_pattern_bindings_from(
    BoneResolver *resolver,
    BonePatternId pattern_id,
    size_t declared
) {
    const BonePattern *pattern = &resolver->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_BINDING && declared == SIZE_MAX) {
        return bone_resolver_add_binding(
            resolver, pattern->name, BONE_LOCAL_PATTERN, pattern_id
        );
    }
    if (pattern->kind == BONE_PATTERN_BINDING) {
        for (size_t index = declared; index < resolver->binding_count; ++index) {
            const BoneBinding *binding = &resolver->bindings[index];
            if (!bone_span_equal(resolver->source, binding->name, pattern->name)) continue;
            size_t slot = bone_hir_syntax_slot(
                resolver->module, BONE_LOCAL_PATTERN, pattern_id);
            if (slot != SIZE_MAX) {
                resolver->module->syntax_locals[slot] = binding->resolution.target;
            }
            break;
        }
        return true;
    }
    if (pattern->kind == BONE_PATTERN_OR) bone_resolver_check_alternatives(resolver, pattern);
    size_t mark = resolver->binding_count;
    BonePatternBindingId child_id = pattern->first_binding;
    while (child_id != BONE_AST_NONE) {
        const BonePatternBinding *child
            = &resolver->syntax->pattern_bindings[child_id];
        if (!bone_resolver_pattern_bindings_from(resolver, child->pattern, declared)) {
            return false;
        }
        if (pattern->kind == BONE_PATTERN_OR && declared == SIZE_MAX) declared = mark;
        child_id = child->next;
    }
    return true;
}

static bool bone_resolver_pattern_bindings(
    BoneResolver *resolver,
    BonePatternId pattern_id
) {
    return bone_resolver_pattern_bindings_from(resolver, pattern_id, SIZE_MAX);
}

/*
 * Resolves a condition: the conjuncts of an `&&` chain in order, and for a
 * binding test its value, then the names its pattern binds, declared in the
 * scope the caller opened, and then the conjuncts it absorbed (see
 * bone_parser_conjoin). The names stay declared for the caller: in the
 * block of an `if`, the body of a `while` or the value of a guarded arm.
 * Two tests of one condition binding one name share that scope, which
 * reports it (BONE-RESOLVE-003).
 */
static void bone_resolver_condition(BoneResolver *resolver, BoneExprId expression_id) {
    const BoneExpr *expression = &resolver->syntax->expressions[expression_id];
    bool chain = expression->kind == BONE_EXPR_BINARY
        && expression->as.binary.operator_kind == BONE_TOKEN_AMP_AMP;
    bool test = expression->kind == BONE_EXPR_MATCH && expression->as.match_expr.binds;
    if ((!chain && !test) || resolver->traversal_depth >= 256) {
        bone_resolver_expression(resolver, expression_id);
        return;
    }
    resolver->module->expression_owners[expression_id] = resolver->current_definition;
    ++resolver->traversal_depth;
    if (chain) {
        bone_resolver_condition(resolver, expression->as.binary.left);
        bone_resolver_condition(resolver, expression->as.binary.right);
    } else {
        const BoneMatchArm *matched
            = &resolver->syntax->match_arms[expression->as.match_expr.first_arm];
        bone_resolver_expression(resolver, expression->as.match_expr.scrutinee);
        bone_resolver_pattern_bindings(resolver, matched->pattern);
        bone_resolver_condition(resolver, matched->value);
        if (matched->next != BONE_AST_NONE) {
            bone_resolver_expression(resolver,
                resolver->syntax->match_arms[matched->next].value);
        }
    }
    --resolver->traversal_depth;
}

/* A condition anywhere else: its names are visible in its own conjuncts. */
static void bone_resolver_condition_scope(BoneResolver *resolver, BoneExprId expression_id) {
    size_t binding_mark = resolver->binding_count;
    ++resolver->scope_depth;
    bone_resolver_condition(resolver, expression_id);
    resolver->binding_count = binding_mark;
    --resolver->scope_depth;
}

/* Whether a pattern at the top of a match arm is the bare name `name`, or
   has it as an alternative: a variant, which binds nothing. */
static bool bone_resolver_bare_variant(
    const BoneResolver *resolver, BonePatternId pattern_id, BoneSpan name
) {
    const BonePattern *pattern = &resolver->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_VARIANT) {
        return pattern->first_binding == BONE_AST_NONE
            && pattern->span.end == pattern->name.end
            && bone_span_equal(resolver->source, pattern->name, name);
    }
    if (pattern->kind != BONE_PATTERN_OR) return false;
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = resolver->syntax->pattern_bindings[child].next) {
        if (bone_resolver_bare_variant(
                resolver, resolver->syntax->pattern_bindings[child].pattern, name)) {
            return true;
        }
    }
    return false;
}

/* Resolves the arms of a `match` (`match_arms`) or of a `recover` block. */
static void bone_resolver_arms(
    BoneResolver *resolver, BoneMatchArmId arm_id, bool match_arms
) {
    while (arm_id != BONE_AST_NONE) {
        const BoneMatchArm *arm = &resolver->syntax->match_arms[arm_id];
        size_t binding_mark = resolver->binding_count;
        ++resolver->scope_depth;
        bone_resolver_pattern_bindings(resolver, arm->pattern);
        BoneResolverArm frame = {arm->pattern, resolver->arms};
        if (match_arms) resolver->arms = &frame;
        if (arm->guard != BONE_AST_NONE) bone_resolver_condition(resolver, arm->guard);
        bone_resolver_expression(resolver, arm->value);
        resolver->arms = frame.outer;
        resolver->binding_count = binding_mark;
        --resolver->scope_depth;
        arm_id = arm->next;
    }
}

static void bone_resolver_match(BoneResolver *resolver, const BoneExpr *expression) {
    bone_resolver_expression(resolver, expression->as.match_expr.scrutinee);
    bone_resolver_arms(resolver, expression->as.match_expr.first_arm, true);
}

static void bone_resolver_arguments(BoneResolver *resolver, BoneArgumentId argument_id) {
    while (argument_id != BONE_AST_NONE) {
        const BoneArgument *argument = &resolver->syntax->arguments[argument_id];
        bone_resolver_expression(resolver, argument->value);
        argument_id = argument->next;
    }
}

static void bone_resolver_block(BoneResolver *resolver, const BoneExpr *block) {
    size_t binding_mark = resolver->binding_count;
    ++resolver->scope_depth;
    BoneStatementId statement_id = block->as.block.first_statement;
    while (statement_id != BONE_AST_NONE) {
        const BoneStatement *statement = &resolver->syntax->statements[statement_id];
        if (statement->kind == BONE_STATEMENT_LOOP
            || statement->kind == BONE_STATEMENT_WHILE) {
            ++resolver->loop_depth;
            BoneLoopInvariantId invariant
                = statement->as.loop_statement.first_invariant;
            while (invariant != BONE_AST_NONE) {
                const BoneLoopInvariant *entry
                    = &resolver->syntax->loop_invariants[invariant];
                bone_resolver_expression(resolver, entry->expression);
                invariant = entry->next;
            }
            if (statement->as.loop_statement.decreases != BONE_AST_NONE) {
                bone_resolver_expression(
                    resolver, statement->as.loop_statement.decreases);
            }
            /* The names the condition binds are visible in the body, not
               in the clauses. */
            size_t condition_mark = resolver->binding_count;
            ++resolver->scope_depth;
            if (statement->kind == BONE_STATEMENT_WHILE) {
                bone_resolver_condition(resolver, statement->as.loop_statement.condition);
            }
            bone_resolver_expression(resolver, statement->as.loop_statement.body);
            resolver->binding_count = condition_mark;
            --resolver->scope_depth;
            --resolver->loop_depth;
        } else if (statement->kind == BONE_STATEMENT_BREAK
            || statement->kind == BONE_STATEMENT_CONTINUE) {
            if (resolver->loop_depth == 0) {
                bone_diagnostics_add(
                    resolver->diagnostics,
                    "BONE-RESOLVE-012",
                    BONE_SEVERITY_ERROR,
                    statement->span,
                    statement->kind == BONE_STATEMENT_BREAK
                        ? "break is only valid inside a loop"
                        : "continue is only valid inside a loop"
                );
            }
        } else if (statement->kind == BONE_STATEMENT_LET
            || statement->kind == BONE_STATEMENT_VAR) {
            bone_resolver_expression(resolver, statement->as.let_statement.value);
            /* The names a `let` binds are not visible in its `else`. */
            if (statement->as.let_statement.else_block != BONE_AST_NONE) {
                bone_resolver_expression(resolver, statement->as.let_statement.else_block);
            }
            if (statement->as.let_statement.pattern != BONE_AST_NONE) {
                bone_resolver_pattern_bindings(
                    resolver, statement->as.let_statement.pattern);
            } else {
                bone_resolver_add_binding(
                    resolver,
                    statement->as.let_statement.name,
                    BONE_LOCAL_BINDING,
                    statement_id
                );
            }
        } else if (statement->kind == BONE_STATEMENT_ASSIGNMENT) {
            bone_resolver_expression(resolver, statement->as.assignment.target);
            bone_resolver_expression(resolver, statement->as.assignment.value);
        } else if (statement->kind == BONE_STATEMENT_PANIC) {
            bone_resolver_expression(resolver, statement->as.panic_statement.message);
        } else if (statement->kind == BONE_STATEMENT_FAIL) {
            bone_resolver_expression(resolver, statement->as.fail_statement.error);
        } else if (statement->kind == BONE_STATEMENT_UNREACHABLE) {
            /* Plain 'unreachable' has no operands to resolve. */
        } else if (statement->kind == BONE_STATEMENT_REQUIRE) {
            bone_resolver_expression(resolver, statement->as.require_statement.condition);
            bone_resolver_expression(resolver,
                statement->as.require_statement.fallback_block);
        } else {
            bone_resolver_expression(resolver, statement->as.expression);
        }
        statement_id = statement->next;
    }
    resolver->binding_count = binding_mark;
    --resolver->scope_depth;
}

static void bone_resolver_bind_parameters(BoneResolver *resolver,
    BoneParameterId parameter_id);

/*
 * A lambda's body is resolved where it is written: its parameters are bound
 * in a scope of their own, and a name it finds in the bodies around it is
 * captured. It is not inside the loops around it, and `self` of a refined
 * type's predicate is not its.
 */
static void bone_resolver_lambda(BoneResolver *resolver, size_t item) {
    if (item >= resolver->syntax->item_count || !resolver->syntax->items[item].is_lambda) return;
    if (resolver->lambda_depth == sizeof(resolver->lambdas) / sizeof(resolver->lambdas[0])) {
        bone_diagnostics_add(resolver->diagnostics, "BONE-RESOLVE-004", BONE_SEVERITY_ERROR,
            resolver->syntax->items[item].span,
            "lambdas are nested more deeply than the limit of 64");
        return;
    }
    const BoneSyntaxItem *lambda = &resolver->syntax->items[item];
    BoneDefId outer_definition = resolver->current_definition;
    BoneDefId outer_self = resolver->refinement_self_definition;
    size_t outer_loops = resolver->loop_depth;
    size_t binding_mark = resolver->binding_count;
    resolver->lambdas[resolver->lambda_depth++] = (BoneLambdaScope){item, binding_mark};
    resolver->current_definition = item;
    resolver->refinement_self_definition = BONE_AST_NONE;
    resolver->loop_depth = 0;
    ++resolver->scope_depth;
    bone_resolver_bind_parameters(resolver, lambda->first_parameter);
    bone_resolver_expression(resolver, lambda->body);
    --resolver->scope_depth;
    resolver->binding_count = binding_mark;
    resolver->loop_depth = outer_loops;
    resolver->refinement_self_definition = outer_self;
    resolver->current_definition = outer_definition;
    --resolver->lambda_depth;
}

static void bone_resolver_expression(BoneResolver *resolver, BoneExprId expression_id) {
    resolver->module->expression_owners[expression_id] = resolver->current_definition;
    if (resolver->traversal_depth >= 256) {
        if (!resolver->traversal_limit_reported) {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-RESOLVE-004",
                BONE_SEVERITY_ERROR,
                resolver->syntax->expressions[expression_id].span,
                "expression structure exceeds the semantic traversal limit of 256"
            );
            resolver->traversal_limit_reported = true;
        }
        return;
    }
    ++resolver->traversal_depth;
    const BoneExpr *expression = &resolver->syntax->expressions[expression_id];
    switch (expression->kind) {
        case BONE_EXPR_PATH: {
            BoneResolution resolution;
            if (resolver->refinement_self_definition != BONE_AST_NONE
                && bone_span_text_equal(resolver->source, expression->as.name, "self")) {
                resolution = (BoneResolution){
                    BONE_RESOLUTION_REFINEMENT_SELF,
                    resolver->refinement_self_definition,
                };
            } else {
                resolution = bone_resolver_lookup(resolver, expression->as.name);
            }
            resolver->module->resolutions[expression_id] = resolution;
            const BoneResolverArm *arm = resolver->arms;
            while (arm != NULL && resolution.kind == BONE_RESOLUTION_ERROR
                && !bone_resolver_bare_variant(resolver, arm->pattern, expression->as.name)) {
                arm = arm->outer;
            }
            /* `other => other`, where the pattern was meant to bind: the type
               checker reports the name, after the pattern, which may not be a
               variant of the enum matched. */
            if (resolution.kind == BONE_RESOLUTION_ERROR && arm == NULL) {
                bone_diagnostics_add(
                    resolver->diagnostics,
                    "BONE-RESOLVE-002",
                    BONE_SEVERITY_ERROR,
                    expression->span,
                    resolver->fails_error
                        ? "unresolved name: the error of a fails line is a value, "
                            "written as after 'fail' (an enum variant as Type.variant)"
                        : "unresolved name"
                );
                /* Said once for each line. */
                resolver->fails_error = false;
            }
            break;
        }
        case BONE_EXPR_UNARY:
            bone_resolver_expression(resolver, expression->as.unary.operand);
            break;
        case BONE_EXPR_BINARY:
            if (expression->as.binary.operator_kind == BONE_TOKEN_AMP_AMP) {
                --resolver->traversal_depth;
                bone_resolver_condition_scope(resolver, expression_id);
                return;
            }
            bone_resolver_expression(resolver, expression->as.binary.left);
            bone_resolver_expression(resolver, expression->as.binary.right);
            break;
        case BONE_EXPR_CALL:
            bone_resolver_expression(resolver, expression->as.call.callee);
            bone_resolver_arguments(resolver, expression->as.call.first_argument);
            break;
        case BONE_EXPR_TUPLE:
            bone_resolver_arguments(resolver, expression->as.tuple.first_element);
            break;
        case BONE_EXPR_TYPE_APPLICATION:
            bone_resolver_expression(resolver, expression->as.type_application.base);
            break;
        case BONE_EXPR_FIELD:
            bone_resolver_expression(resolver, expression->as.field.base);
            break;
        case BONE_EXPR_RECORD:
            bone_resolver_expression(resolver, expression->as.record.type);
            bone_resolver_arguments(resolver, expression->as.record.first_field);
            break;
        case BONE_EXPR_RECORD_UPDATE:
            bone_resolver_expression(resolver, expression->as.record_update.base);
            bone_resolver_arguments(resolver, expression->as.record_update.first_field);
            break;
        case BONE_EXPR_IF: {
            /* The names the condition binds are visible in the then-block. */
            size_t binding_mark = resolver->binding_count;
            ++resolver->scope_depth;
            bone_resolver_condition(resolver, expression->as.if_expr.condition);
            bone_resolver_expression(resolver, expression->as.if_expr.then_branch);
            resolver->binding_count = binding_mark;
            --resolver->scope_depth;
            bone_resolver_expression(resolver, expression->as.if_expr.else_branch);
            break;
        }
        case BONE_EXPR_MATCH:
            if (expression->as.match_expr.binds) {
                --resolver->traversal_depth;
                bone_resolver_condition_scope(resolver, expression_id);
                return;
            }
            bone_resolver_match(resolver, expression);
            break;
        case BONE_EXPR_BLOCK:
            bone_resolver_block(resolver, expression);
            break;
        case BONE_EXPR_TRY:
            bone_resolver_expression(resolver, expression->as.try_expr.call);
            bone_resolver_arms(resolver, expression->as.try_expr.first_arm, false);
            break;
        case BONE_EXPR_RESULT:
            break;
        case BONE_EXPR_COLLECTION:
            bone_resolver_arguments(resolver, expression->as.collection.first_element);
            break;
        case BONE_EXPR_ITERATION: {
            /* What is gone through is evaluated outside the scope of the
               names the pattern binds, which only the body sees. */
            bone_resolver_expression(resolver, expression->as.iteration.source);
            if (expression->as.iteration.range_end != BONE_AST_NONE) {
                bone_resolver_expression(resolver, expression->as.iteration.range_end);
            }
            size_t binding_mark = resolver->binding_count;
            ++resolver->scope_depth;
            bone_resolver_pattern_bindings(resolver, expression->as.iteration.pattern);
            /* `break` and `continue` belong to a `for` loop; a quantifier
               has none, whatever loop it is written in. */
            size_t outer_loops = resolver->loop_depth;
            resolver->loop_depth = expression->as.iteration.kind == BONE_ITERATION_FOR
                ? outer_loops + 1 : 0;
            bone_resolver_expression(resolver, expression->as.iteration.body);
            resolver->loop_depth = outer_loops;
            resolver->binding_count = binding_mark;
            --resolver->scope_depth;
            break;
        }
        case BONE_EXPR_OLD:
            bone_resolver_expression(resolver, expression->as.old_expression);
            break;
        case BONE_EXPR_LAMBDA:
            bone_resolver_lambda(resolver, expression->as.lambda_item);
            break;
        default:
            break;
    }
    --resolver->traversal_depth;
}

/* A lambda's identity: its declaration's, and its place among the lambdas
   that follow the declaration. */
static BoneSemanticId bone_resolver_lambda_id(BoneResolver *resolver, size_t item_index) {
    size_t owner = resolver->syntax->items[item_index].lambda_owner;
    BoneSemanticId hash = resolver->module->definitions[owner].semantic_id;
    static const char domain[] = "lambda";
    bone_semantic_hash_text(&hash, domain, sizeof(domain) - 1);
    size_t ordinal = item_index - owner;
    for (size_t byte = 0; byte < sizeof(ordinal); ++byte) {
        bone_semantic_hash_byte(&hash, (unsigned char)(ordinal >> (8 * byte)));
    }
    return hash;
}

static void bone_resolver_collect_definitions(BoneResolver *resolver) {
    bone_resolver_index_names(resolver);
    /* The declarations seen so far by semantic identity, open addressing. */
    size_t identity_slot_count = resolver->syntax->item_count * 2 + 1;
    size_t *identity_slots = malloc(identity_slot_count * sizeof(*identity_slots));
    if (identity_slots == NULL) {
        resolver->allocation_failed = true;
        return;
    }
    for (size_t slot = 0; slot < identity_slot_count; ++slot) {
        identity_slots[slot] = BONE_AST_NONE;
    }
    /* Whether the root package has a valid entry point yet. */
    bool entry_found = false;
    for (size_t index = 0; index < resolver->syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &resolver->syntax->items[index];
        bool duplicate = false;
        if (item->is_lambda) {
            resolver->module->definitions[index] = (BoneHirDefinition){
                .kind = item->kind,
                .name = item->name,
                .semantic_id = bone_resolver_lambda_id(resolver, index),
                .syntax_item = index,
            };
            continue;
        }
        bool declares_type = item->kind == BONE_ITEM_RECORD || item->kind == BONE_ITEM_ENUM
            || item->kind == BONE_ITEM_TYPE || item->kind == BONE_ITEM_CAPABILITY
            || item->kind == BONE_ITEM_TRAIT;
        if (declares_type && (bone_span_text_equal(resolver->source, item->name, "Int64")
                || bone_span_text_equal(resolver->source, item->name, "Bool")
                || bone_span_text_equal(resolver->source, item->name, "Text"))) {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-RESOLVE-001",
                BONE_SEVERITY_ERROR,
                item->name,
                "Int64, Bool and Text name the primitive types; no type may be declared with one of these names"
            );
            duplicate = true;
        }
        for (size_t previous = duplicate ? BONE_AST_NONE : bone_resolver_named_first(
                resolver, item->name, item->kind == BONE_ITEM_TEST);
            previous != BONE_AST_NONE && previous < index;
            previous = resolver->name_next[previous]) {
            bool tests = item->kind == BONE_ITEM_TEST
                && resolver->syntax->items[previous].kind == BONE_ITEM_TEST;
            bool declarations = item->kind != BONE_ITEM_TEST
                && resolver->syntax->items[previous].kind != BONE_ITEM_TEST;
            /* The standard prelude may declare several functions of one
               name; a call chooses among them by its first argument. */
            if (declarations && item->kind == BONE_ITEM_FUNCTION
                && resolver->syntax->items[previous].kind == BONE_ITEM_FUNCTION
                && resolver->module->item_files[index] == resolver->prelude_scope) {
                continue;
            }
            if (bone_resolver_same_module(
                    resolver,
                    resolver->module->item_files[previous],
                    resolver->module->item_files[index]
                ) && ((tests && bone_text_literals_equal(
                        resolver->source,
                        resolver->module->definitions[previous].name,
                        item->name
                    )) || (declarations && bone_path_span_equal(
                        resolver->source,
                        resolver->module->definitions[previous].name,
                        item->name
                    )))) {
                bone_diagnostics_add(
                    resolver->diagnostics,
                    "BONE-RESOLVE-001",
                    BONE_SEVERITY_ERROR,
                    item->name,
                    tests ? "duplicate test label in module"
                        : "duplicate declaration in module"
                );
                duplicate = true;
                break;
            }
        }
        resolver->module->definitions[index] = (BoneHirDefinition){
            .kind = item->kind,
            .name = item->name,
            .stable_identity = item->stable_identity,
            .semantic_id = bone_resolver_semantic_id(resolver, index),
            .syntax_item = index,
            .is_entrypoint = item->is_entrypoint && !duplicate,
        };
        /* A repeated name is otherwise not checked: it has no identity and
           is not an entry point. */
        if (duplicate) continue;
        if (item->intrinsic.start != item->intrinsic.end) {
            BoneIntrinsic intrinsic = item->intrinsic.end - item->intrinsic.start < 2
                ? BONE_INTRINSIC_NONE
                : bone_intrinsic_named(
                    resolver->source->text + item->intrinsic.start + 1,
                    item->intrinsic.end - item->intrinsic.start - 2);
            bool prelude = resolver->module->item_files[index] == resolver->prelude_scope;
            /* The name must select an implementation of the declared kind,
               and a function with no body to infer from declares its effects. */
            bool selects = intrinsic != BONE_INTRINSIC_NONE
                && (bone_intrinsic_is_type(intrinsic)
                    ? item->kind == BONE_ITEM_RECORD
                    : item->kind == BONE_ITEM_FUNCTION && item->body == BONE_AST_NONE
                        && item->has_effect_clause);
            if (!prelude || !selects) {
                bone_diagnostics_add(
                    resolver->diagnostics,
                    "BONE-RESOLVE-014",
                    BONE_SEVERITY_ERROR,
                    item->intrinsic,
                    !prelude ? "@intrinsic is reserved for the standard prelude"
                        : "@intrinsic names no implementation the compiler "
                            "supplies for this declaration"
                );
            }
        }
        if (item->is_entrypoint) {
            if (item->kind != BONE_ITEM_FUNCTION || !item->is_public
                || item->body == BONE_AST_NONE
                || item->first_type_parameter != BONE_AST_NONE
                || item->first_effect_parameter != BONE_AST_NONE
                || !item->has_effect_clause) {
                /* An invalid entry point is not counted. */
                bone_diagnostics_add(
                    resolver->diagnostics,
                    "BONE-ENTRY-001",
                    BONE_SEVERITY_ERROR,
                    item->span,
                    "@entry requires a public nongeneric function with a body and an explicit closed effects clause"
                );
            } else if (resolver->scopes[resolver->module->item_files[index]].package == 0) {
                /* Only the root package's entry point is the program's. */
                if (entry_found) {
                    bone_diagnostics_add(
                        resolver->diagnostics,
                        "BONE-ENTRY-002",
                        BONE_SEVERITY_ERROR,
                        item->span,
                        "a package may declare at most one @entry function"
                    );
                }
                entry_found = true;
            }
        }
        if (item->stable_identity.start != item->stable_identity.end
            && (!item->is_public || item->kind == BONE_ITEM_IMPLEMENTATION)) {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-IDENTITY-001",
                BONE_SEVERITY_ERROR,
                item->stable_identity,
                "@stable is only valid on named public declarations"
            );
        } else if (item->stable_identity.start != item->stable_identity.end
            && !bone_stable_identity_valid(resolver->source, item->stable_identity)) {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-IDENTITY-002",
                BONE_SEVERITY_ERROR,
                item->stable_identity,
                "stable identity must be a non-empty ASCII token using letters, digits, '.', '_', '-', ':', or '/'"
            );
        }
        BoneSemanticId identity = resolver->module->definitions[index].semantic_id;
        size_t slot = (size_t)((identity.low ^ identity.high) % identity_slot_count);
        while (identity_slots[slot] != BONE_AST_NONE && !bone_semantic_id_equal(
                resolver->module->definitions[identity_slots[slot]].semantic_id, identity)) {
            slot = (slot + 1) % identity_slot_count;
        }
        if (identity_slots[slot] == BONE_AST_NONE) {
            identity_slots[slot] = index;
        } else {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-IDENTITY-003",
                BONE_SEVERITY_ERROR,
                item->stable_identity.start != item->stable_identity.end
                    ? item->stable_identity : item->name,
                "semantic declaration identity collides within the package"
            );
        }
    }
    free(identity_slots);
}

static void bone_resolver_resolve_imports(BoneResolver *resolver) {
    for (size_t file = 0; file < resolver->scope_count; ++file) {
        const BoneHirFileScope *scope = &resolver->scopes[file];
        for (size_t offset = 0; offset < scope->import_count; ++offset) {
            size_t import = scope->import_start + offset;
            BoneImport written = resolver->syntax->imports[import];
            size_t target = BONE_AST_NONE;
            size_t public_count = 0;
            bool module_found = false;
            bool private_found = false;
            /* `use dependency.module.Name` reaches a module of a dependency;
               any other path, a module of the importing file's package. */
            BoneSpan module = written.module;
            size_t package = bone_resolver_dependency(resolver, file, written.module, &module);
            bool dependency = package != BONE_AST_NONE;
            if (!dependency) package = scope->package;
            for (size_t target_file = 0;
                target_file < resolver->scope_count;
                ++target_file) {
                bool reachable = target_file == resolver->prelude_scope ? !dependency
                    : resolver->scopes[target_file].package == package;
                if (reachable && bone_path_span_equal(
                    resolver->source, resolver->scopes[target_file].module_name, module
                )) module_found = true;
            }
            for (size_t definition = bone_resolver_named_first(
                    resolver, written.name, false);
                definition != BONE_AST_NONE;
                definition = resolver->name_next[definition]) {
                if (resolver->syntax->items[definition].kind == BONE_ITEM_TEST) continue;
                size_t target_file = resolver->module->item_files[definition];
                bool reachable = target_file == resolver->prelude_scope ? !dependency
                    : resolver->scopes[target_file].package == package;
                if (!reachable || !bone_path_span_equal(resolver->source,
                        resolver->scopes[target_file].module_name, module)
                    || !bone_path_span_equal(resolver->source,
                        resolver->module->definitions[definition].name, written.name)) continue;
                if (!resolver->syntax->items[definition].is_public) {
                    private_found = true;
                    continue;
                }
                ++public_count;
                target = definition;
            }
            const char *code = NULL;
            const char *message = NULL;
            BoneSpan at = bone_import_span(written);
            if (!module_found) {
                code = "BONE-RESOLVE-008";
                message = "import refers to an unknown module";
                /* Once for a group, at its module path. */
                bool grouped = written.group.end != written.group.start;
                if (grouped) at = written.module;
                if (grouped && offset != 0 && resolver->syntax->imports[import - 1].group.start
                        == written.group.start) {
                    continue;
                }
            } else if (public_count == 0 && private_found) {
                code = "BONE-RESOLVE-010";
                message = "imported declaration is private";
            } else if (public_count != 1) {
                code = "BONE-RESOLVE-009";
                message = "import refers to an unknown or ambiguous symbol";
            }
            if (code != NULL) {
                bone_diagnostics_add(
                    resolver->diagnostics, code, BONE_SEVERITY_ERROR, at, "%s", message
                );
                continue;
            }
            resolver->import_targets[import] = target;
            resolver->module->import_resolutions[import] = (BoneResolution){
                BONE_RESOLUTION_DEFINITION, target
            };
            BoneSpan spelling = resolver->import_names[import];
            for (size_t previous = 0; previous < offset; ++previous) {
                size_t other = scope->import_start + previous;
                if (resolver->import_targets[other] != BONE_AST_NONE
                    && bone_path_span_equal(
                        resolver->source, resolver->import_names[other], spelling
                    )) {
                    bone_diagnostics_add(
                        resolver->diagnostics, "BONE-RESOLVE-011", BONE_SEVERITY_ERROR,
                        spelling, "duplicate or ambiguous imported spelling"
                    );
                    resolver->import_targets[import] = BONE_AST_NONE;
                    resolver->import_targets[other] = BONE_AST_NONE;
                    resolver->module->import_resolutions[import] = (BoneResolution){
                        BONE_RESOLUTION_ERROR, BONE_AST_NONE
                    };
                    resolver->module->import_resolutions[other] = (BoneResolution){
                        BONE_RESOLUTION_ERROR, BONE_AST_NONE
                    };
                }
            }
            for (size_t definition = bone_resolver_named_first(
                    resolver, spelling, false);
                definition != BONE_AST_NONE;
                definition = resolver->name_next[definition]) {
                if (bone_resolver_same_module(
                        resolver, file, resolver->module->item_files[definition]
                    ) && bone_path_span_equal(
                        resolver->source,
                        resolver->module->definitions[definition].name,
                        spelling
                    )) {
                    bone_diagnostics_add(
                        resolver->diagnostics, "BONE-RESOLVE-012", BONE_SEVERITY_ERROR,
                        spelling, "imported spelling collides with a module declaration"
                    );
                    resolver->import_targets[import] = BONE_AST_NONE;
                    resolver->module->import_resolutions[import] = (BoneResolution){
                        BONE_RESOLUTION_ERROR, BONE_AST_NONE
                    };
                    break;
                }
            }
        }
    }
}

static void bone_resolver_collect_semantic_references(BoneResolver *resolver) {
    for (BoneDefId definition = 0;
        definition < resolver->module->definition_count;
        ++definition) {
        if (resolver->syntax->items[definition].is_lambda) continue;
        bone_resolver_add_semantic_reference(
            resolver,
            BONE_SEMANTIC_REFERENCE_DECLARATION,
            resolver->module->definitions[definition].name,
            definition
        );
    }
    for (size_t import = 0;
        import < resolver->module->import_resolution_count;
        ++import) {
        BoneResolution resolution = resolver->module->import_resolutions[import];
        if (resolution.kind == BONE_RESOLUTION_DEFINITION) {
            bone_resolver_add_semantic_reference(
                resolver,
                BONE_SEMANTIC_REFERENCE_IMPORT,
                resolver->import_names[import],
                resolution.target
            );
        }
    }
    for (BoneExprId expression = 0;
        expression < resolver->module->resolution_count;
        ++expression) {
        BoneResolution resolution = resolver->module->resolutions[expression];
        if (resolution.kind == BONE_RESOLUTION_DEFINITION) {
            bone_resolver_add_semantic_reference(
                resolver,
                BONE_SEMANTIC_REFERENCE_EXPRESSION,
                resolver->syntax->expressions[expression].span,
                resolution.target
            );
        }
    }
    for (BoneTypeId type = 0; type < resolver->module->type_resolution_count; ++type) {
        BoneTypeResolution resolution = resolver->module->type_resolutions[type];
        if (resolution.kind == BONE_TYPE_RESOLUTION_DEFINITION) {
            bone_resolver_add_semantic_reference(
                resolver,
                BONE_SEMANTIC_REFERENCE_TYPE,
                resolver->syntax->types[type].name,
                resolution.target
            );
        }
    }
    for (size_t item = 0; item < resolver->module->trait_resolution_count; ++item) {
        BoneResolution resolution = resolver->module->trait_resolutions[item];
        if (resolution.kind == BONE_RESOLUTION_DEFINITION) {
            bone_resolver_add_semantic_reference(
                resolver,
                BONE_SEMANTIC_REFERENCE_TRAIT,
                resolver->syntax->items[item].trait_name,
                resolution.target
            );
        }
    }
    for (size_t parameter = 0;
        parameter < resolver->module->bound_resolution_count;
        ++parameter) {
        BoneResolution resolution = resolver->module->bound_resolutions[parameter];
        if (resolution.kind == BONE_RESOLUTION_DEFINITION) {
            bone_resolver_add_semantic_reference(
                resolver,
                BONE_SEMANTIC_REFERENCE_BOUND,
                resolver->syntax->type_parameters[parameter].bound,
                resolution.target
            );
        }
    }
}

static BoneTypeResolution bone_resolver_builtin_type(
    const BoneSource *source,
    BoneSpan name
) {
    if (bone_span_text_equal(source, name, "Int64")) {
        return (BoneTypeResolution){BONE_TYPE_RESOLUTION_BUILTIN, BONE_TYPE_BUILTIN_INT64};
    }
    if (bone_span_text_equal(source, name, "Bool")) {
        return (BoneTypeResolution){BONE_TYPE_RESOLUTION_BUILTIN, BONE_TYPE_BUILTIN_BOOL};
    }
    if (bone_span_text_equal(source, name, "Text")) {
        return (BoneTypeResolution){BONE_TYPE_RESOLUTION_BUILTIN, BONE_TYPE_BUILTIN_TEXT};
    }
    return (BoneTypeResolution){BONE_TYPE_RESOLUTION_ERROR, BONE_AST_NONE};
}

static void bone_resolver_resolve_types(BoneResolver *resolver) {
    for (size_t owner = 0; owner < resolver->syntax->item_count; ++owner) {
        BoneTypeParameterId parameter = resolver->syntax->items[owner].first_type_parameter;
        while (parameter != BONE_AST_NONE) {
            BoneTypeParameterId previous = resolver->syntax->items[owner].first_type_parameter;
            while (previous != parameter) {
                if (bone_span_equal(
                    resolver->source,
                    resolver->syntax->type_parameters[previous].name,
                    resolver->syntax->type_parameters[parameter].name
                )) {
                    bone_diagnostics_add(
                        resolver->diagnostics,
                        "BONE-RESOLVE-005",
                        BONE_SEVERITY_ERROR,
                        resolver->syntax->type_parameters[parameter].name,
                        "duplicate generic parameter name"
                    );
                    break;
                }
                previous = resolver->syntax->type_parameters[previous].next;
            }
            parameter = resolver->syntax->type_parameters[parameter].next;
        }
        BoneEffectParameterId effect_parameter
            = resolver->syntax->items[owner].first_effect_parameter;
        if (effect_parameter != BONE_AST_NONE) {
            const BoneEffectParameter *effect
                = &resolver->syntax->effect_parameters[effect_parameter];
            parameter = resolver->syntax->items[owner].first_type_parameter;
            while (parameter != BONE_AST_NONE) {
                if (bone_span_equal(
                    resolver->source,
                    resolver->syntax->type_parameters[parameter].name,
                    effect->name
                )) {
                    bone_diagnostics_add(
                        resolver->diagnostics,
                        "BONE-RESOLVE-005",
                        BONE_SEVERITY_ERROR,
                        effect->name,
                        "duplicate type/effect generic parameter name"
                    );
                    break;
                }
                parameter = resolver->syntax->type_parameters[parameter].next;
            }
        }
    }
    for (size_t item = 0; item < resolver->syntax->item_count; ++item) {
        const BoneSyntaxItem *entry = &resolver->syntax->items[item];
        /* The trait an implementation implements, or the interface a
           capability implements. */
        bool capability = entry->kind == BONE_ITEM_CAPABILITY
            && entry->trait_name.start != entry->trait_name.end;
        if (entry->kind == BONE_ITEM_IMPLEMENTATION || capability) {
            BoneResolution resolution = bone_resolver_visible_definition(
                resolver, item, entry->trait_name
            );
            if (resolution.kind == BONE_RESOLUTION_DEFINITION
                && resolver->module->definitions[resolution.target].kind
                    != (capability ? BONE_ITEM_CAPABILITY : BONE_ITEM_TRAIT)) {
                resolution = (BoneResolution){BONE_RESOLUTION_ERROR, BONE_AST_NONE};
            }
            resolver->module->trait_resolutions[item] = resolution;
            if (resolution.kind == BONE_RESOLUTION_ERROR) {
                bone_diagnostics_add(
                    resolver->diagnostics, "BONE-RESOLVE-007", BONE_SEVERITY_ERROR,
                    entry->trait_name, capability
                        ? "unresolved capability interface"
                        : "unresolved trait in implementation"
                );
            }
        }
    }
    for (size_t parameter = 0;
        parameter < resolver->syntax->type_parameter_count;
        ++parameter) {
        BoneSpan bound = resolver->syntax->type_parameters[parameter].bound;
        if (bound.start == bound.end) continue;
        BoneDefId owner = resolver->syntax->type_parameters[parameter].owner_item;
        BoneResolution resolution = bone_resolver_visible_definition(
            resolver, owner, bound
        );
        if (resolution.kind == BONE_RESOLUTION_DEFINITION
            && resolver->module->definitions[resolution.target].kind != BONE_ITEM_TRAIT) {
            resolution = (BoneResolution){BONE_RESOLUTION_ERROR, BONE_AST_NONE};
        }
        resolver->module->bound_resolutions[parameter] = resolution;
        if (resolution.kind == BONE_RESOLUTION_ERROR) {
            bone_diagnostics_add(
                resolver->diagnostics, "BONE-RESOLVE-007", BONE_SEVERITY_ERROR,
                bound, "unresolved trait bound"
            );
        }
    }
    for (size_t type_id = 0; type_id < resolver->syntax->type_count; ++type_id) {
        const BoneSyntaxType *type = &resolver->syntax->types[type_id];
        if (type->kind != BONE_SYNTAX_TYPE_PATH) continue;
        if ((resolver->syntax->items[type->owner_item].kind == BONE_ITEM_TRAIT
                || resolver->syntax->items[type->owner_item].kind
                    == BONE_ITEM_IMPLEMENTATION)
            && bone_span_text_equal(resolver->source, type->name, "Self")) {
            resolver->module->type_resolutions[type_id] = (BoneTypeResolution){
                BONE_TYPE_RESOLUTION_SELF, type->owner_item
            };
            continue;
        }
        BoneTypeParameterId parameter
            = resolver->syntax->items[type->owner_item].first_type_parameter;
        while (parameter != BONE_AST_NONE) {
            if (bone_span_equal(
                resolver->source,
                resolver->syntax->type_parameters[parameter].name,
                type->name
            )) {
                resolver->module->type_resolutions[type_id] = (BoneTypeResolution){
                    BONE_TYPE_RESOLUTION_PARAMETER,
                    parameter,
                };
                break;
            }
            parameter = resolver->syntax->type_parameters[parameter].next;
        }
        if (parameter != BONE_AST_NONE) continue;
        BoneTypeResolution resolution = bone_resolver_builtin_type(
            resolver->source, type->name
        );
        if (resolution.kind == BONE_TYPE_RESOLUTION_ERROR) {
            BoneResolution definition = bone_resolver_visible_definition(
                resolver, type->owner_item, type->name
            );
            if (definition.kind == BONE_RESOLUTION_DEFINITION) {
                BoneItemKind kind = resolver->module->definitions[definition.target].kind;
                if (kind == BONE_ITEM_RECORD || kind == BONE_ITEM_ENUM
                    || kind == BONE_ITEM_TYPE
                    || kind == BONE_ITEM_CAPABILITY) {
                    resolution = (BoneTypeResolution){
                        BONE_TYPE_RESOLUTION_DEFINITION, definition.target
                    };
                }
            }
        }
        resolver->module->type_resolutions[type_id] = resolution;
    }

    for (BoneEffectId effect_id = 0;
        effect_id < resolver->syntax->effect_count;
        ++effect_id) {
        const BoneEffect *effect = &resolver->syntax->effects[effect_id];
        if (effect->is_pure) continue;
        BoneDefId owner = BONE_AST_NONE;
        if (effect->owner_kind == BONE_EFFECT_OWNER_ITEM) owner = effect->owner;
        else if (effect->owner_kind == BONE_EFFECT_OWNER_TYPE
            && effect->owner < resolver->syntax->type_count) {
            owner = resolver->syntax->types[effect->owner].owner_item;
        }
        if (owner >= resolver->syntax->item_count) continue;
        BoneEffectParameterId parameter
            = resolver->syntax->items[owner].first_effect_parameter;
        if (parameter != BONE_AST_NONE && bone_span_equal(
            resolver->source,
            resolver->syntax->effect_parameters[parameter].name,
            effect->name
        )) {
            resolver->module->effect_resolutions[effect_id]
                = (BoneEffectResolution){BONE_EFFECT_RESOLUTION_PARAMETER, parameter};
        }
    }
    for (BoneTypeId type_id = 0; type_id < resolver->syntax->type_count; ++type_id) {
        const BoneSyntaxType *type = &resolver->syntax->types[type_id];
        if (!type->has_effect_tail) continue;
        BoneEffectParameterId parameter = resolver->syntax->items[
            type->owner_item
        ].first_effect_parameter;
        if (parameter != BONE_AST_NONE && bone_span_equal(
            resolver->source,
            resolver->syntax->effect_parameters[parameter].name,
            type->effect_tail
        )) {
            resolver->module->type_effect_resolutions[type_id]
                = (BoneEffectResolution){BONE_EFFECT_RESOLUTION_PARAMETER, parameter};
        } else {
            bone_diagnostics_add(
                resolver->diagnostics,
                "BONE-RESOLVE-006",
                BONE_SEVERITY_ERROR,
                type->effect_tail,
                "callback effect row tail is not declared by the owning function"
            );
        }
    }
}

static void bone_resolver_bind_parameters(
    BoneResolver *resolver,
    BoneParameterId parameter_id
) {
    while (parameter_id != BONE_AST_NONE) {
        const BoneParameter *parameter = &resolver->syntax->parameters[parameter_id];
        bone_resolver_add_binding(
            resolver,
            parameter->name,
            BONE_LOCAL_PARAMETER,
            parameter_id
        );
        parameter_id = parameter->next;
    }
}

static void bone_resolver_contracts(
    BoneResolver *resolver,
    BoneContractClauseId clause_id,
    BoneParameterId first_parameter
) {
    while (clause_id != BONE_AST_NONE) {
        const BoneContractClause *clause
            = &resolver->syntax->contract_clauses[clause_id];
        BoneContractConditionId condition_id = clause->first_condition;
        while (condition_id != BONE_AST_NONE) {
            resolver->binding_count = 0;
            resolver->scope_depth = 0;
            bone_resolver_bind_parameters(resolver, first_parameter);
            const BoneContractCondition *condition
                = &resolver->syntax->contract_conditions[condition_id];
            if (clause->kind == BONE_CONTRACT_FAILS && condition->pattern != BONE_AST_NONE) {
                /* The names an error pattern binds are never read: the line
                   only says what the body may fail with. */
                size_t binding_mark = resolver->binding_count;
                ++resolver->scope_depth;
                bone_resolver_pattern_bindings(resolver, condition->pattern);
                resolver->binding_count = binding_mark;
                --resolver->scope_depth;
            }
            /* A guard's error and condition both read the entry state. */
            if (condition->error != BONE_AST_NONE) {
                resolver->fails_error = true;
                bone_resolver_expression(resolver, condition->error);
                resolver->fails_error = false;
            }
            if (condition->expression != BONE_AST_NONE) {
                bone_resolver_expression(resolver, condition->expression);
            }
            condition_id = condition->next;
        }
        clause_id = clause->next;
    }
    resolver->binding_count = 0;
}

static void bone_resolver_function(BoneResolver *resolver, BoneDefId definition) {
    const BoneSyntaxItem *item = &resolver->syntax->items[definition];
    resolver->current_definition = definition;
    bone_resolver_contracts(resolver, item->first_contract, item->first_parameter);
    resolver->binding_count = 0;
    resolver->scope_depth = 0;
    bone_resolver_bind_parameters(resolver, item->first_parameter);
    if (item->body != BONE_AST_NONE) {
        bone_resolver_expression(resolver, item->body);
    }
    resolver->binding_count = 0;
}

static void bone_resolver_type_declaration(
    BoneResolver *resolver,
    BoneDefId definition
) {
    const BoneSyntaxItem *item = &resolver->syntax->items[definition];
    if (item->flavor != BONE_TYPE_DECLARATION_REFINED) return;
    resolver->current_definition = definition;
    BoneContractClauseId clause_id = item->first_contract;
    while (clause_id != BONE_AST_NONE) {
        const BoneContractClause *clause = &resolver->syntax->contract_clauses[clause_id];
        BoneContractConditionId condition_id = clause->first_condition;
        while (condition_id != BONE_AST_NONE) {
            resolver->binding_count = 0;
            resolver->scope_depth = 0;
            resolver->refinement_self_definition = definition;
            bone_resolver_expression(
                resolver,
                resolver->syntax->contract_conditions[condition_id].expression
            );
            /* The error a failed refinement fails with may read `self`. */
            if (resolver->syntax->contract_conditions[condition_id].error != BONE_AST_NONE) {
                bone_resolver_expression(
                    resolver,
                    resolver->syntax->contract_conditions[condition_id].error
                );
            }
            resolver->refinement_self_definition = BONE_AST_NONE;
            condition_id = resolver->syntax->contract_conditions[condition_id].next;
        }
        clause_id = clause->next;
    }
    resolver->binding_count = 0;
}

static void bone_resolver_capability_members(BoneResolver *resolver, BoneDefId definition) {
    const BoneSyntaxItem *item = &resolver->syntax->items[definition];
    resolver->current_definition = definition;
    resolver->binding_count = 0;
    resolver->scope_depth = 0;
    if (item->capability_source != BONE_AST_NONE) {
        bone_resolver_add_binding(resolver,
            resolver->syntax->parameters[item->capability_source].name,
            BONE_LOCAL_PARAMETER, item->capability_source);
        resolver->binding_count = 0;
    }
    BoneCapabilityMemberId member_id = item->first_member;
    while (member_id != BONE_AST_NONE) {
        const BoneCapabilityMember *member = &resolver->syntax->capability_members[member_id];
        resolver->current_definition = definition;
        bone_resolver_contracts(
            resolver,
            member->first_contract,
            member->first_parameter
        );
        resolver->binding_count = 0;
        resolver->scope_depth = 0;
        if (item->capability_source != BONE_AST_NONE) {
            bone_resolver_add_binding(
                resolver,
                resolver->syntax->parameters[item->capability_source].name,
                BONE_LOCAL_PARAMETER,
                item->capability_source
            );
        }
        bone_resolver_bind_parameters(resolver, member->first_parameter);
        if (member->body != BONE_AST_NONE) {
            bone_resolver_expression(resolver, member->body);
        }
        resolver->binding_count = 0;
        member_id = member->next;
    }
}

static void bone_resolver_trait_methods(BoneResolver *resolver, BoneDefId definition) {
    BoneTraitMethodId method_id = resolver->syntax->items[definition].first_trait_method;
    while (method_id != BONE_AST_NONE) {
        const BoneTraitMethod *method = &resolver->syntax->trait_methods[method_id];
        resolver->current_definition = definition;
        bone_resolver_contracts(resolver, method->first_contract, method->first_parameter);
        resolver->binding_count = 0;
        resolver->scope_depth = 0;
        bone_resolver_bind_parameters(resolver, method->first_parameter);
        if (method->body != BONE_AST_NONE) bone_resolver_expression(resolver, method->body);
        resolver->binding_count = 0;
        method_id = method->next;
    }
}

static bool bone_hir_lower_impl(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirFileScope *scopes,
    size_t scope_count,
    const BonePackageUnit *packages,
    size_t package_count,
    bool package_aware,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
) {
    BoneResolver resolver = {
        .packages = packages,
        .package_count = packages == NULL ? 0 : package_count,
        .source = source,
        .syntax = syntax,
        .module = module,
        .diagnostics = diagnostics,
        .scopes = scopes,
        .scope_count = scope_count,
        .file_scope_count = scope_count,
        .prelude_scope = BONE_AST_NONE,
        .package_aware = package_aware,
        .refinement_self_definition = BONE_AST_NONE,
    };
    BoneHirFileScope *extended = NULL;
    if (syntax->prelude_item_count != 0) {
        extended = malloc((scope_count + 1) * sizeof(*extended));
        if (extended == NULL) {
            bone_diagnostics_add(
                diagnostics, "BONE-INTERNAL-001", BONE_SEVERITY_ERROR, (BoneSpan){0},
                "out of memory while lowering semantic HIR"
            );
            return false;
        }
        memcpy(extended, scopes, scope_count * sizeof(*extended));
        extended[scope_count] = (BoneHirFileScope){
            .module_name = syntax->prelude_module_name,
            .import_start = package_aware ? syntax->import_count : 0,
            .import_count = 0,
            .item_start = syntax->item_count - syntax->prelude_item_count,
            .item_count = syntax->prelude_item_count,
            .package = BONE_AST_NONE,
        };
        resolver.scopes = extended;
        resolver.scope_count = scope_count + 1;
        resolver.prelude_scope = scope_count;
    }
    if (!bone_resolver_allocate(&resolver)) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-INTERNAL-001",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "out of memory while lowering semantic HIR"
        );
        free(resolver.bindings);
        free(resolver.import_targets);
        free(resolver.import_names);
        free(extended);
        return false;
    }

    for (size_t file = 0; file < resolver.file_scope_count; ++file) {
        if (resolver.prelude_scope != BONE_AST_NONE && bone_path_span_equal(
                source, resolver.scopes[file].module_name,
                resolver.scopes[resolver.prelude_scope].module_name)) {
            bone_diagnostics_add(
                diagnostics, "BONE-RESOLVE-013", BONE_SEVERITY_ERROR,
                resolver.scopes[file].module_name,
                "module name is reserved for the standard prelude"
            );
        }
        BoneSpan rest;
        if (bone_resolver_dependency(
                &resolver, file, resolver.scopes[file].module_name, &rest) != BONE_AST_NONE) {
            bone_diagnostics_add(
                diagnostics, "BONE-RESOLVE-015", BONE_SEVERITY_ERROR,
                resolver.scopes[file].module_name,
                "module path begins with the name of a dependency of its package"
            );
        }
    }
    bone_resolver_collect_definitions(&resolver);
    if (package_aware) bone_resolver_resolve_imports(&resolver);
    bone_resolver_resolve_types(&resolver);
    for (size_t index = 0; index < syntax->item_count; ++index) {
        if (syntax->items[index].is_lambda) continue;
        if (syntax->items[index].kind == BONE_ITEM_FUNCTION
            || syntax->items[index].kind == BONE_ITEM_TEST) {
            bone_resolver_function(&resolver, index);
        } else if (syntax->items[index].kind == BONE_ITEM_TYPE) {
            bone_resolver_type_declaration(&resolver, index);
        } else if (syntax->items[index].kind == BONE_ITEM_CAPABILITY) {
            bone_resolver_capability_members(&resolver, index);
        } else if (syntax->items[index].kind == BONE_ITEM_TRAIT
            || syntax->items[index].kind == BONE_ITEM_IMPLEMENTATION) {
            bone_resolver_trait_methods(&resolver, index);
        }
    }
    bone_resolver_collect_semantic_references(&resolver);

    free(resolver.bindings);
    free(resolver.import_targets);
    free(resolver.import_names);
    free(resolver.name_buckets);
    free(resolver.name_next);
    free(extended);
    if (!package_aware) {
        free(module->file_scopes);
        free(module->item_files);
        module->file_scopes = NULL;
        module->file_scope_count = 0;
        module->item_files = NULL;
    }
    return !resolver.allocation_failed
        && !diagnostics->allocation_failed;
}

bool bone_hir_lower_scoped(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirFileScope *scopes,
    size_t scope_count,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
) {
    return bone_hir_lower_impl(
        source, syntax, scopes, scope_count, NULL, 0, true, module, diagnostics
    );
}

bool bone_hir_lower_packages(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirFileScope *scopes,
    size_t scope_count,
    const BonePackageUnit *packages,
    size_t package_count,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
) {
    return bone_hir_lower_impl(
        source, syntax, scopes, scope_count, packages, package_count, true, module,
        diagnostics
    );
}

bool bone_hir_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
) {
    BoneHirFileScope scope = {
        .module_name = syntax->module_name,
        .import_start = 0,
        .import_count = 0,
        .item_start = 0,
        .item_count = syntax->item_count >= syntax->prelude_item_count
            ? syntax->item_count - syntax->prelude_item_count : 0,
    };
    return bone_hir_lower_impl(
        source, syntax, &scope, 1, NULL, 0, false, module, diagnostics
    );
}
