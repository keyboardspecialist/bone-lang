#define _XOPEN_SOURCE 700

#include "bone/package.h"

#include "bone/lexer.h"
#include "bone/prelude.h"

#include "source_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char *path;
    BoneSourceIdentity identity;
    /* The package the file belongs to, an index into BonePackage.packages. */
    size_t package;
} BoneDiscoveredPath;

typedef struct {
    BoneDiscoveredPath *items;
    size_t count;
    size_t capacity;
} BonePathList;

typedef struct {
    size_t imports;
    size_t items;
    size_t expressions;
    size_t statements;
    size_t loop_invariants;
    size_t arguments;
    size_t parameters;
    size_t types;
    size_t type_arguments;
    size_t type_parameters;
    size_t effect_parameters;
    size_t fields;
    size_t variants;
    size_t patterns;
    size_t pattern_bindings;
    size_t match_arms;
    size_t effects;
    size_t capability_members;
    size_t trait_methods;
    size_t contract_clauses;
    size_t contract_conditions;
} BoneArenaOffsets;

static void bone_package_error(char *error, size_t error_size, const char *format, const char *path) {
    if (error != NULL && error_size != 0) snprintf(error, error_size, format, path);
}

static char *bone_package_copy_string(const char *text) {
    size_t length = strlen(text);
    if (length == SIZE_MAX) return NULL;
    char *copy = malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

static bool bone_package_add_size(size_t left, size_t right, size_t *result) {
    if (right > SIZE_MAX - left) return false;
    *result = left + right;
    return true;
}

static bool bone_package_is_source_path(const char *path) {
    size_t length = strlen(path);
    return length >= 5 && memcmp(path + length - 5, ".bone", 5) == 0;
}

static bool bone_path_list_add(
    BonePathList *paths, char *path, const struct stat *status
) {
    if (!bone_resource_charge_file()) return false;
    if (paths->count == paths->capacity) {
        size_t capacity = paths->capacity == 0 ? 16 : paths->capacity * 2;
        if (capacity < paths->capacity || capacity > SIZE_MAX / sizeof(*paths->items)) return false;
        BoneDiscoveredPath *items = realloc(paths->items, capacity * sizeof(*items));
        if (items == NULL) return false;
        paths->items = items;
        paths->capacity = capacity;
    }
    paths->items[paths->count++] = (BoneDiscoveredPath){
        .path = path,
        .identity = {(uintmax_t)status->st_dev, (uintmax_t)status->st_ino},
    };
    return true;
}

static void bone_path_list_free(BonePathList *paths) {
    for (size_t index = 0; index < paths->count; ++index) free(paths->items[index].path);
    free(paths->items);
    memset(paths, 0, sizeof(*paths));
}

static char *bone_package_join_path(const char *directory, const char *name) {
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    bool separator = directory_length != 0 && directory[directory_length - 1] != '/';
    size_t length;
    if (!bone_package_add_size(directory_length, separator ? 1 : 0, &length)
        || !bone_package_add_size(length, name_length, &length) || length == SIZE_MAX) return NULL;
    char *path = malloc(length + 1);
    if (path == NULL) return NULL;
    memcpy(path, directory, directory_length);
    size_t cursor = directory_length;
    if (separator) path[cursor++] = '/';
    memcpy(path + cursor, name, name_length + 1);
    return path;
}

/* Flags that open a directory, never through a symbolic link. */
static int bone_package_directory_flags(void) {
    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    return flags;
}

/* Whether the directory entry name of the open directory has a manifest:
   then it is a package of its own. */
static bool bone_package_has_manifest(int directory, const char *name) {
    char *manifest = bone_package_join_path(name, BONE_PACKAGE_MANIFEST);
    struct stat status;
    bool found = manifest != NULL
        && fstatat(directory, manifest, &status, AT_SYMLINK_NOFOLLOW) == 0;
    free(manifest);
    return found;
}

static bool bone_package_discover(
    int descriptor,
    const char *directory,
    const struct stat *expected,
    size_t depth,
    BonePathList *paths,
    bool *allocation_failed,
    char *error,
    size_t error_size
) {
    if (!bone_resource_charge_directory(depth)) {
        bone_package_error(error, error_size,
            "package directory resource limit exceeded at '%s'", directory);
        close(descriptor);
        return false;
    }
    DIR *handle = fdopendir(descriptor);
    if (handle == NULL) {
        if (error != NULL && error_size != 0) {
            snprintf(error, error_size, "cannot open directory '%s': %s", directory, strerror(errno));
        }
        close(descriptor);
        return false;
    }
    struct stat opened;
    if (fstat(dirfd(handle), &opened) != 0 || !S_ISDIR(opened.st_mode)
        || opened.st_dev != expected->st_dev || opened.st_ino != expected->st_ino) {
        bone_package_error(error, error_size,
            "directory changed after discovery: '%s'", directory);
        closedir(handle);
        return false;
    }
    bool complete = true;
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (!bone_resource_charge_directory(depth)) {
            bone_package_error(error, error_size,
                "package directory resource limit exceeded at '%s'", directory);
            complete = false;
            break;
        }
        char *path = bone_package_join_path(directory, entry->d_name);
        if (path == NULL) {
            *allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while discovering '%s'", directory);
            complete = false;
            break;
        }
        struct stat status;
        if (fstatat(dirfd(handle), entry->d_name, &status,
            AT_SYMLINK_NOFOLLOW) != 0) {
            if (error != NULL && error_size != 0) {
                snprintf(error, error_size, "cannot inspect '%s': %s", path, strerror(errno));
            }
            free(path);
            complete = false;
            break;
        }
        if (S_ISDIR(status.st_mode) && bone_package_has_manifest(dirfd(handle), entry->d_name)) {
            free(path);
        } else if (S_ISDIR(status.st_mode)) {
            int child = openat(dirfd(handle), entry->d_name, bone_package_directory_flags());
            if (child < 0) {
                if (error != NULL && error_size != 0) {
                    snprintf(error, error_size, "cannot open directory '%s': %s",
                        path, strerror(errno));
                }
                free(path);
                complete = false;
                break;
            }
            complete = bone_package_discover(
                child, path, &status, depth + 1, paths, allocation_failed,
                error, error_size);
            free(path);
            if (!complete) break;
        } else if (S_ISREG(status.st_mode) && bone_package_is_source_path(path)) {
            bool duplicate = false;
            for (size_t index = 0; index < paths->count; ++index) {
                duplicate = paths->items[index].identity.device == (uintmax_t)status.st_dev
                    && paths->items[index].identity.inode == (uintmax_t)status.st_ino;
                if (duplicate) break;
            }
            if (duplicate) {
                bone_package_error(error, error_size,
                    "duplicate source file identity: '%s'", path);
                free(path);
                complete = false;
                break;
            }
            if (!bone_path_list_add(paths, path, &status)) {
                *allocation_failed = true;
                bone_package_error(error, error_size, "out of memory while discovering '%s'", directory);
                free(path);
                complete = false;
                break;
            }
        } else {
            free(path);
        }
        errno = 0;
    }
    if (complete && errno != 0) {
        if (error != NULL && error_size != 0) {
            snprintf(error, error_size, "cannot read directory '%s': %s", directory, strerror(errno));
        }
        complete = false;
    }
    if (closedir(handle) != 0 && complete) {
        if (error != NULL && error_size != 0) {
            snprintf(error, error_size, "cannot close directory '%s': %s", directory, strerror(errno));
        }
        complete = false;
    }
    return complete;
}

static int bone_package_compare_paths(const void *left, const void *right) {
    const BoneDiscoveredPath *left_path = left;
    const BoneDiscoveredPath *right_path = right;
    return strcmp(left_path->path, right_path->path);
}

void bone_package_init(BonePackage *package) {
    memset(package, 0, sizeof(*package));
    bone_syntax_tree_init(&package->syntax);
}

void bone_package_free(BonePackage *package) {
    for (size_t index = 0;
        index < package->file_count + package->dependency_file_count;
        ++index) {
        bone_source_free(&package->files[index].source);
        free(package->files[index].path);
    }
    free(package->files);
    for (size_t index = 0; index < package->package_count; ++index) {
        BonePackageUnit *unit = &package->packages[index];
        for (size_t dependency = 0; dependency < unit->dependency_count; ++dependency) {
            free(unit->dependencies[dependency].name);
        }
        free(unit->dependencies);
        free(unit->directory);
        free(unit->qualifier);
        free(unit->load_directory);
        if (unit->has_manifest) {
            bone_source_free(&unit->manifest.source);
            free(unit->manifest.path);
        }
        free(unit->boundaries);
        free(unit->boundary_items);
    }
    free(package->packages);
    if (package->has_prelude) {
        bone_source_free(&package->prelude.source);
        free(package->prelude.path);
    }
    bone_syntax_tree_free(&package->syntax);
    bone_source_free(&package->source);
    free(package->path);
    memset(package, 0, sizeof(*package));
}

static BoneSpan bone_relocate_span(BoneSpan span, size_t base) {
    span.start += base;
    span.end += base;
    return span;
}

static BoneSpan bone_relocate_optional_span(BoneSpan span, size_t base) {
    return span.start == 0 && span.end == 0 ? span : bone_relocate_span(span, base);
}

static size_t bone_relocate_id(size_t id, size_t base) {
    return id == BONE_AST_NONE ? BONE_AST_NONE : id + base;
}

static bool bone_package_append_storage(
    void **target,
    size_t old_count,
    size_t *capacity,
    const void *source,
    size_t count,
    size_t element_size
) {
    size_t total;
    if (element_size == 0 || old_count > *capacity
        || !bone_package_add_size(old_count, count, &total)
        || total > SIZE_MAX / element_size) return false;
    if (count == 0) return true;
    if (total > *capacity) {
        size_t grown_capacity = *capacity == 0 ? 8 : *capacity;
        while (grown_capacity < total) {
            if (grown_capacity > SIZE_MAX / 2) {
                grown_capacity = total;
                break;
            }
            grown_capacity *= 2;
        }
        if (grown_capacity > SIZE_MAX / element_size) return false;
        if (!bone_resource_charge_arena(grown_capacity - *capacity)) return false;
        void *grown = realloc(*target, grown_capacity * element_size);
        if (grown == NULL) return false;
        *target = grown;
        *capacity = grown_capacity;
    }
    memcpy((unsigned char *)*target + old_count * element_size, source, count * element_size);
    return true;
}

#define BONE_APPEND_ARENA(target, local, field, count_field, capacity_field) \
    (bone_package_append_storage( \
        (void **)&(target)->field, (target)->count_field, &(target)->capacity_field, (local)->field, \
        (local)->count_field, sizeof(*(target)->field) \
    ) && ((target)->count_field += (local)->count_field, true))

static BoneArenaOffsets bone_package_offsets(const BoneSyntaxTree *tree) {
    return (BoneArenaOffsets){
        .imports = tree->import_count,
        .items = tree->item_count,
        .expressions = tree->expression_count,
        .statements = tree->statement_count,
        .loop_invariants = tree->loop_invariant_count,
        .arguments = tree->argument_count,
        .parameters = tree->parameter_count,
        .types = tree->type_count,
        .type_arguments = tree->type_argument_count,
        .type_parameters = tree->type_parameter_count,
        .effect_parameters = tree->effect_parameter_count,
        .fields = tree->field_count,
        .variants = tree->variant_count,
        .patterns = tree->pattern_count,
        .pattern_bindings = tree->pattern_binding_count,
        .match_arms = tree->match_arm_count,
        .effects = tree->effect_count,
        .capability_members = tree->capability_member_count,
        .trait_methods = tree->trait_method_count,
        .contract_clauses = tree->contract_clause_count,
        .contract_conditions = tree->contract_condition_count,
    };
}

static bool bone_package_append_tree(BoneSyntaxTree *target, const BoneSyntaxTree *local) {
    return BONE_APPEND_ARENA(target, local, imports, import_count, import_capacity)
        && BONE_APPEND_ARENA(target, local, items, item_count, item_capacity)
        && BONE_APPEND_ARENA(target, local, expressions, expression_count, expression_capacity)
        && BONE_APPEND_ARENA(target, local, statements, statement_count, statement_capacity)
        && BONE_APPEND_ARENA(target, local, loop_invariants, loop_invariant_count, loop_invariant_capacity)
        && BONE_APPEND_ARENA(target, local, arguments, argument_count, argument_capacity)
        && BONE_APPEND_ARENA(target, local, parameters, parameter_count, parameter_capacity)
        && BONE_APPEND_ARENA(target, local, types, type_count, type_capacity)
        && BONE_APPEND_ARENA(target, local, type_arguments, type_argument_count, type_argument_capacity)
        && BONE_APPEND_ARENA(target, local, type_parameters, type_parameter_count, type_parameter_capacity)
        && BONE_APPEND_ARENA(target, local, effect_parameters, effect_parameter_count, effect_parameter_capacity)
        && BONE_APPEND_ARENA(target, local, fields, field_count, field_capacity)
        && BONE_APPEND_ARENA(target, local, variants, variant_count, variant_capacity)
        && BONE_APPEND_ARENA(target, local, patterns, pattern_count, pattern_capacity)
        && BONE_APPEND_ARENA(target, local, pattern_bindings, pattern_binding_count, pattern_binding_capacity)
        && BONE_APPEND_ARENA(target, local, match_arms, match_arm_count, match_arm_capacity)
        && BONE_APPEND_ARENA(target, local, effects, effect_count, effect_capacity)
        && BONE_APPEND_ARENA(target, local, capability_members, capability_member_count, capability_member_capacity)
        && BONE_APPEND_ARENA(target, local, trait_methods, trait_method_count, trait_method_capacity)
        && BONE_APPEND_ARENA(target, local, contract_clauses, contract_clause_count, contract_clause_capacity)
        && BONE_APPEND_ARENA(target, local, contract_conditions, contract_condition_count, contract_condition_capacity);
}

static void bone_package_relocate_items(
    BoneSyntaxTree *tree, const BoneSyntaxTree *local, BoneArenaOffsets offsets, size_t base
) {
    for (size_t index = offsets.imports; index < tree->import_count; ++index) {
        BoneImport *import = &tree->imports[index];
        import->module = bone_relocate_span(import->module, base);
        import->name = bone_relocate_span(import->name, base);
        import->group = bone_relocate_span(import->group, base);
    }
    for (size_t index = offsets.items; index < tree->item_count; ++index) {
        BoneSyntaxItem *item = &tree->items[index];
        item->name = bone_relocate_span(item->name, base);
        item->span = bone_relocate_span(item->span, base);
        item->stable_identity = bone_relocate_optional_span(item->stable_identity, base);
        item->intrinsic = bone_relocate_optional_span(item->intrinsic, base);
        item->body = bone_relocate_id(item->body, offsets.expressions);
        item->first_parameter = bone_relocate_id(item->first_parameter, offsets.parameters);
        item->return_type = bone_relocate_optional_span(item->return_type, base);
        item->return_type_id = bone_relocate_id(item->return_type_id, offsets.types);
        item->representation_type = bone_relocate_id(
            item->representation_type, offsets.types
        );
        item->first_field = bone_relocate_id(item->first_field, offsets.fields);
        item->first_variant = bone_relocate_id(item->first_variant, offsets.variants);
        item->first_effect = bone_relocate_id(item->first_effect, offsets.effects);
        item->first_contract = bone_relocate_id(item->first_contract, offsets.contract_clauses);
        item->first_member = bone_relocate_id(item->first_member, offsets.capability_members);
        item->result_authority_parameter = bone_relocate_id(
            item->result_authority_parameter, offsets.parameters
        );
        item->capability_source = bone_relocate_id(item->capability_source, offsets.parameters);
        item->first_type_parameter = bone_relocate_id(
            item->first_type_parameter, offsets.type_parameters
        );
        item->first_effect_parameter = bone_relocate_id(
            item->first_effect_parameter, offsets.effect_parameters
        );
        item->trait_name = bone_relocate_optional_span(item->trait_name, base);
        item->implementation_type = bone_relocate_id(item->implementation_type, offsets.types);
        item->first_trait_method = bone_relocate_id(item->first_trait_method, offsets.trait_methods);
        if (item->is_lambda) {
            item->lambda_owner += offsets.items;
            item->lambda_expression = bone_relocate_id(
                item->lambda_expression, offsets.expressions);
        }
    }
    (void)local;
}

static void bone_package_relocate_expressions(
    BoneSyntaxTree *tree, BoneArenaOffsets offsets, size_t base
) {
    for (size_t index = offsets.expressions; index < tree->expression_count; ++index) {
        BoneExpr *expression = &tree->expressions[index];
        expression->span = bone_relocate_span(expression->span, base);
        switch (expression->kind) {
            case BONE_EXPR_PATH:
                expression->as.name = bone_relocate_span(expression->as.name, base);
                break;
            case BONE_EXPR_INTEGER:
            case BONE_EXPR_STRING:
                expression->as.literal = bone_relocate_span(expression->as.literal, base);
                break;
            case BONE_EXPR_UNARY:
                expression->as.unary.operand = bone_relocate_id(
                    expression->as.unary.operand, offsets.expressions
                );
                break;
            case BONE_EXPR_BINARY:
                expression->as.binary.left = bone_relocate_id(
                    expression->as.binary.left, offsets.expressions
                );
                expression->as.binary.right = bone_relocate_id(
                    expression->as.binary.right, offsets.expressions
                );
                break;
            case BONE_EXPR_CALL:
                expression->as.call.callee = bone_relocate_id(
                    expression->as.call.callee, offsets.expressions
                );
                expression->as.call.first_argument = bone_relocate_id(
                    expression->as.call.first_argument, offsets.arguments
                );
                expression->as.call.receiver_marker = bone_relocate_optional_span(
                    expression->as.call.receiver_marker, base
                );
                break;
            case BONE_EXPR_TUPLE:
                expression->as.tuple.first_element = bone_relocate_id(
                    expression->as.tuple.first_element, offsets.arguments
                );
                break;
            case BONE_EXPR_TYPE_APPLICATION:
                expression->as.type_application.base = bone_relocate_id(
                    expression->as.type_application.base, offsets.expressions
                );
                expression->as.type_application.first_argument = bone_relocate_id(
                    expression->as.type_application.first_argument, offsets.type_arguments
                );
                break;
            case BONE_EXPR_FIELD:
                expression->as.field.base = bone_relocate_id(
                    expression->as.field.base, offsets.expressions
                );
                expression->as.field.name = bone_relocate_span(expression->as.field.name, base);
                break;
            case BONE_EXPR_RECORD:
                expression->as.record.type = bone_relocate_id(
                    expression->as.record.type, offsets.expressions
                );
                expression->as.record.first_field = bone_relocate_id(
                    expression->as.record.first_field, offsets.arguments
                );
                break;
            case BONE_EXPR_RECORD_UPDATE:
                expression->as.record_update.base = bone_relocate_id(
                    expression->as.record_update.base, offsets.expressions
                );
                expression->as.record_update.first_field = bone_relocate_id(
                    expression->as.record_update.first_field, offsets.arguments
                );
                break;
            case BONE_EXPR_IF:
                expression->as.if_expr.condition = bone_relocate_id(
                    expression->as.if_expr.condition, offsets.expressions
                );
                expression->as.if_expr.then_branch = bone_relocate_id(
                    expression->as.if_expr.then_branch, offsets.expressions
                );
                expression->as.if_expr.else_branch = bone_relocate_id(
                    expression->as.if_expr.else_branch, offsets.expressions
                );
                break;
            case BONE_EXPR_MATCH:
                expression->as.match_expr.scrutinee = bone_relocate_id(
                    expression->as.match_expr.scrutinee, offsets.expressions
                );
                expression->as.match_expr.first_arm = bone_relocate_id(
                    expression->as.match_expr.first_arm, offsets.match_arms
                );
                break;
            case BONE_EXPR_BLOCK:
                expression->as.block.first_statement = bone_relocate_id(
                    expression->as.block.first_statement, offsets.statements
                );
                break;
            case BONE_EXPR_TRY:
                expression->as.try_expr.call = bone_relocate_id(
                    expression->as.try_expr.call, offsets.expressions
                );
                expression->as.try_expr.first_arm = bone_relocate_id(
                    expression->as.try_expr.first_arm, offsets.match_arms
                );
                break;
            case BONE_EXPR_OLD:
                expression->as.old_expression = bone_relocate_id(
                    expression->as.old_expression, offsets.expressions
                );
                break;
            case BONE_EXPR_LAMBDA:
                expression->as.lambda_item = bone_relocate_id(
                    expression->as.lambda_item, offsets.items);
                break;
            case BONE_EXPR_COLLECTION:
                expression->as.collection.first_element = bone_relocate_id(
                    expression->as.collection.first_element, offsets.arguments
                );
                break;
            case BONE_EXPR_ITERATION:
                expression->as.iteration.pattern = bone_relocate_id(
                    expression->as.iteration.pattern, offsets.patterns
                );
                expression->as.iteration.source = bone_relocate_id(
                    expression->as.iteration.source, offsets.expressions
                );
                expression->as.iteration.range_end = bone_relocate_id(
                    expression->as.iteration.range_end, offsets.expressions
                );
                expression->as.iteration.body = bone_relocate_id(
                    expression->as.iteration.body, offsets.expressions
                );
                break;
            default:
                break;
        }
    }
}

static size_t bone_package_effect_owner_offset(BoneEffectOwnerKind kind, BoneArenaOffsets offsets) {
    switch (kind) {
        case BONE_EFFECT_OWNER_ITEM: return offsets.items;
        case BONE_EFFECT_OWNER_CAPABILITY_MEMBER: return offsets.capability_members;
        case BONE_EFFECT_OWNER_TRAIT_METHOD: return offsets.trait_methods;
        case BONE_EFFECT_OWNER_TYPE: return offsets.types;
    }
    return 0;
}

static size_t bone_package_contract_owner_offset(
    BoneContractOwnerKind kind, BoneArenaOffsets offsets
) {
    switch (kind) {
        case BONE_CONTRACT_OWNER_ITEM:
        case BONE_CONTRACT_OWNER_TYPE:
            return offsets.items;
        case BONE_CONTRACT_OWNER_CAPABILITY_MEMBER:
            return offsets.capability_members;
        case BONE_CONTRACT_OWNER_TRAIT_METHOD:
            return offsets.trait_methods;
    }
    return 0;
}

static void bone_package_relocate_arenas(BoneSyntaxTree *tree, BoneArenaOffsets o, size_t base) {
    for (size_t i = o.arguments; i < tree->argument_count; ++i) {
        tree->arguments[i].name = bone_relocate_optional_span(tree->arguments[i].name, base);
        tree->arguments[i].inout_marker = bone_relocate_optional_span(
            tree->arguments[i].inout_marker, base
        );
        tree->arguments[i].value = bone_relocate_id(tree->arguments[i].value, o.expressions);
        tree->arguments[i].next = bone_relocate_id(tree->arguments[i].next, o.arguments);
    }
    for (size_t i = o.statements; i < tree->statement_count; ++i) {
        BoneStatement *entry = &tree->statements[i];
        entry->span = bone_relocate_span(entry->span, base);
        entry->next = bone_relocate_id(entry->next, o.statements);
        if (entry->kind == BONE_STATEMENT_LET || entry->kind == BONE_STATEMENT_VAR) {
            entry->as.let_statement.name = bone_relocate_optional_span(
                entry->as.let_statement.name, base);
            entry->as.let_statement.pattern = bone_relocate_id(
                entry->as.let_statement.pattern, o.patterns);
            entry->as.let_statement.else_block = bone_relocate_id(
                entry->as.let_statement.else_block, o.expressions);
            entry->as.let_statement.value = bone_relocate_id(
                entry->as.let_statement.value, o.expressions
            );
            entry->as.let_statement.type_id = bone_relocate_id(
                entry->as.let_statement.type_id, o.types);
        } else if (entry->kind == BONE_STATEMENT_ASSIGNMENT) {
            entry->as.assignment.target = bone_relocate_id(
                entry->as.assignment.target, o.expressions);
            entry->as.assignment.value = bone_relocate_id(
                entry->as.assignment.value, o.expressions);
        } else if (entry->kind == BONE_STATEMENT_LOOP
            || entry->kind == BONE_STATEMENT_WHILE) {
            entry->as.loop_statement.condition = bone_relocate_id(
                entry->as.loop_statement.condition, o.expressions);
            entry->as.loop_statement.first_invariant = bone_relocate_id(
                entry->as.loop_statement.first_invariant, o.loop_invariants);
            entry->as.loop_statement.invariant_span = bone_relocate_optional_span(
                entry->as.loop_statement.invariant_span, base);
            entry->as.loop_statement.decreases = bone_relocate_id(
                entry->as.loop_statement.decreases, o.expressions);
            entry->as.loop_statement.decreases_span = bone_relocate_optional_span(
                entry->as.loop_statement.decreases_span, base);
            entry->as.loop_statement.body = bone_relocate_id(
                entry->as.loop_statement.body, o.expressions);
        } else if (entry->kind == BONE_STATEMENT_BREAK
            || entry->kind == BONE_STATEMENT_CONTINUE
            || entry->kind == BONE_STATEMENT_UNREACHABLE) {
            /* Payloadless exits have no arena references to relocate. */
        } else if (entry->kind == BONE_STATEMENT_PANIC) {
            entry->as.panic_statement.message = bone_relocate_id(
                entry->as.panic_statement.message, o.expressions);
        } else if (entry->kind == BONE_STATEMENT_FAIL) {
            entry->as.fail_statement.error = bone_relocate_id(
                entry->as.fail_statement.error, o.expressions);
        } else if (entry->kind == BONE_STATEMENT_REQUIRE) {
            entry->as.require_statement.condition = bone_relocate_id(
                entry->as.require_statement.condition, o.expressions);
            entry->as.require_statement.fallback_block = bone_relocate_id(
                entry->as.require_statement.fallback_block, o.expressions);
        } else {
            entry->as.expression = bone_relocate_id(entry->as.expression, o.expressions);
        }
    }
    for (size_t i = o.loop_invariants; i < tree->loop_invariant_count; ++i) {
        tree->loop_invariants[i].expression = bone_relocate_id(
            tree->loop_invariants[i].expression, o.expressions);
        tree->loop_invariants[i].span = bone_relocate_span(
            tree->loop_invariants[i].span, base);
        tree->loop_invariants[i].next = bone_relocate_id(
            tree->loop_invariants[i].next, o.loop_invariants);
    }
    for (size_t i = o.parameters; i < tree->parameter_count; ++i) {
        tree->parameters[i].name = bone_relocate_span(tree->parameters[i].name, base);
        tree->parameters[i].type = bone_relocate_span(tree->parameters[i].type, base);
        tree->parameters[i].type_id = bone_relocate_id(tree->parameters[i].type_id, o.types);
        tree->parameters[i].next = bone_relocate_id(tree->parameters[i].next, o.parameters);
    }
    for (size_t i = o.types; i < tree->type_count; ++i) {
        tree->types[i].span = bone_relocate_span(tree->types[i].span, base);
        tree->types[i].name = bone_relocate_optional_span(tree->types[i].name, base);
        tree->types[i].first_argument = bone_relocate_id(
            tree->types[i].first_argument, o.type_arguments
        );
        tree->types[i].return_type = bone_relocate_id(tree->types[i].return_type, o.types);
        tree->types[i].first_effect = bone_relocate_id(tree->types[i].first_effect, o.effects);
        tree->types[i].effect_tail = bone_relocate_optional_span(
            tree->types[i].effect_tail, base
        );
        tree->types[i].owner_item += o.items;
    }
    for (size_t i = o.type_arguments; i < tree->type_argument_count; ++i) {
        tree->type_arguments[i].type = bone_relocate_id(tree->type_arguments[i].type, o.types);
        tree->type_arguments[i].next = bone_relocate_id(
            tree->type_arguments[i].next, o.type_arguments
        );
    }
    for (size_t i = o.type_parameters; i < tree->type_parameter_count; ++i) {
        tree->type_parameters[i].name = bone_relocate_span(tree->type_parameters[i].name, base);
        tree->type_parameters[i].bound = bone_relocate_optional_span(
            tree->type_parameters[i].bound, base
        );
        tree->type_parameters[i].next = bone_relocate_id(
            tree->type_parameters[i].next, o.type_parameters
        );
        tree->type_parameters[i].owner_item += o.items;
    }
    for (size_t i = o.effect_parameters; i < tree->effect_parameter_count; ++i) {
        tree->effect_parameters[i].name = bone_relocate_span(
            tree->effect_parameters[i].name, base
        );
        tree->effect_parameters[i].next = bone_relocate_id(
            tree->effect_parameters[i].next, o.effect_parameters
        );
        tree->effect_parameters[i].owner_item += o.items;
    }
    for (size_t i = o.fields; i < tree->field_count; ++i) {
        tree->fields[i].name = bone_relocate_span(tree->fields[i].name, base);
        tree->fields[i].span = bone_relocate_span(tree->fields[i].span, base);
        tree->fields[i].type = bone_relocate_id(tree->fields[i].type, o.types);
        tree->fields[i].next = bone_relocate_id(tree->fields[i].next, o.fields);
    }
    for (size_t i = o.variants; i < tree->variant_count; ++i) {
        tree->variants[i].name = bone_relocate_span(tree->variants[i].name, base);
        tree->variants[i].span = bone_relocate_span(tree->variants[i].span, base);
        tree->variants[i].first_field = bone_relocate_id(tree->variants[i].first_field, o.fields);
        tree->variants[i].next = bone_relocate_id(tree->variants[i].next, o.variants);
        tree->variants[i].owner_item += o.items;
    }
    for (size_t i = o.patterns; i < tree->pattern_count; ++i) {
        tree->patterns[i].span = bone_relocate_span(tree->patterns[i].span, base);
        tree->patterns[i].name = bone_relocate_optional_span(tree->patterns[i].name, base);
        tree->patterns[i].first_binding = bone_relocate_id(
            tree->patterns[i].first_binding, o.pattern_bindings
        );
        if (tree->patterns[i].has_type) {
            tree->patterns[i].type_id = bone_relocate_id(tree->patterns[i].type_id, o.types);
        }
    }
    for (size_t i = o.pattern_bindings; i < tree->pattern_binding_count; ++i) {
        tree->pattern_bindings[i].pattern = bone_relocate_id(
            tree->pattern_bindings[i].pattern, o.patterns
        );
        tree->pattern_bindings[i].field = bone_relocate_optional_span(
            tree->pattern_bindings[i].field, base
        );
        tree->pattern_bindings[i].next = bone_relocate_id(
            tree->pattern_bindings[i].next, o.pattern_bindings
        );
    }
    for (size_t i = o.match_arms; i < tree->match_arm_count; ++i) {
        tree->match_arms[i].pattern = bone_relocate_id(tree->match_arms[i].pattern, o.patterns);
        tree->match_arms[i].guard = bone_relocate_id(
            tree->match_arms[i].guard, o.expressions
        );
        tree->match_arms[i].value = bone_relocate_id(tree->match_arms[i].value, o.expressions);
        tree->match_arms[i].span = bone_relocate_span(tree->match_arms[i].span, base);
        tree->match_arms[i].next = bone_relocate_id(tree->match_arms[i].next, o.match_arms);
    }
    for (size_t i = o.effects; i < tree->effect_count; ++i) {
        tree->effects[i].name = bone_relocate_span(tree->effects[i].name, base);
        tree->effects[i].argument = bone_relocate_optional_span(
            tree->effects[i].argument, base
        );
        tree->effects[i].span = bone_relocate_span(tree->effects[i].span, base);
        tree->effects[i].next = bone_relocate_id(tree->effects[i].next, o.effects);
        if (tree->effects[i].is_fails) {
            tree->effects[i].error_type = bone_relocate_id(
                tree->effects[i].error_type, o.types);
        }
        tree->effects[i].owner += bone_package_effect_owner_offset(tree->effects[i].owner_kind, o);
    }
    for (size_t i = o.contract_clauses; i < tree->contract_clause_count; ++i) {
        tree->contract_clauses[i].span = bone_relocate_span(tree->contract_clauses[i].span, base);
        tree->contract_clauses[i].first_condition = bone_relocate_id(
            tree->contract_clauses[i].first_condition, o.contract_conditions
        );
        tree->contract_clauses[i].next = bone_relocate_id(
            tree->contract_clauses[i].next, o.contract_clauses
        );
        tree->contract_clauses[i].owner += bone_package_contract_owner_offset(
            tree->contract_clauses[i].owner_kind, o
        );
    }
    for (size_t i = o.contract_conditions; i < tree->contract_condition_count; ++i) {
        tree->contract_conditions[i].span = bone_relocate_span(
            tree->contract_conditions[i].span, base
        );
        tree->contract_conditions[i].expression = bone_relocate_id(
            tree->contract_conditions[i].expression, o.expressions
        );
        tree->contract_conditions[i].pattern = bone_relocate_id(
            tree->contract_conditions[i].pattern, o.patterns
        );
        tree->contract_conditions[i].error = bone_relocate_id(
            tree->contract_conditions[i].error, o.expressions
        );
        tree->contract_conditions[i].next = bone_relocate_id(
            tree->contract_conditions[i].next, o.contract_conditions
        );
        tree->contract_conditions[i].owner_clause = bone_relocate_id(
            tree->contract_conditions[i].owner_clause, o.contract_clauses
        );
    }
}

static void bone_package_relocate_members(BoneSyntaxTree *tree, BoneArenaOffsets o, size_t base) {
    for (size_t i = o.capability_members; i < tree->capability_member_count; ++i) {
        BoneCapabilityMember *entry = &tree->capability_members[i];
        entry->name = bone_relocate_span(entry->name, base);
        entry->span = bone_relocate_span(entry->span, base);
        entry->first_parameter = bone_relocate_id(entry->first_parameter, o.parameters);
        entry->return_type = bone_relocate_optional_span(entry->return_type, base);
        entry->return_type_id = bone_relocate_id(entry->return_type_id, o.types);
        entry->first_effect = bone_relocate_id(entry->first_effect, o.effects);
        entry->first_contract = bone_relocate_id(entry->first_contract, o.contract_clauses);
        entry->body = bone_relocate_id(entry->body, o.expressions);
        entry->next = bone_relocate_id(entry->next, o.capability_members);
        entry->owner_item += o.items;
    }
    for (size_t i = o.trait_methods; i < tree->trait_method_count; ++i) {
        BoneTraitMethod *entry = &tree->trait_methods[i];
        entry->name = bone_relocate_span(entry->name, base);
        entry->span = bone_relocate_span(entry->span, base);
        entry->first_parameter = bone_relocate_id(entry->first_parameter, o.parameters);
        entry->return_type = bone_relocate_optional_span(entry->return_type, base);
        entry->return_type_id = bone_relocate_id(entry->return_type_id, o.types);
        entry->first_effect = bone_relocate_id(entry->first_effect, o.effects);
        entry->first_contract = bone_relocate_id(entry->first_contract, o.contract_clauses);
        entry->body = bone_relocate_id(entry->body, o.expressions);
        entry->next = bone_relocate_id(entry->next, o.trait_methods);
        entry->owner_item += o.items;
    }
}

static bool bone_package_parse_file(
    BonePackage *package,
    BonePackageFile *file,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    BoneTokens tokens;
    BoneSyntaxTree local;
    bone_tokens_init(&tokens);
    bone_syntax_tree_init(&local);
    /* The file's diagnostics go straight into the package's list, so those
       reported before a limit stopped parsing are kept; their spans are made
       package-relative. */
    size_t first_diagnostic = diagnostics->count;
    bool complete = bone_lex(&file->source, &tokens, diagnostics);
    if (complete) complete = bone_parse(&file->source, &tokens, &local, diagnostics);
    if (complete) bone_parse_first_error_per_region(&file->source, &tokens, diagnostics, first_diagnostic);
    for (size_t index = first_diagnostic; index < diagnostics->count; ++index) {
        diagnostics->items[index].span = bone_relocate_span(
            diagnostics->items[index].span, file->aggregate_start);
    }
    BoneArenaOffsets offsets = bone_package_offsets(&package->syntax);
    file->module_name = bone_relocate_span(local.module_name, file->aggregate_start);
    file->import_start = offsets.imports;
    file->import_count = local.import_count;
    file->item_start = offsets.items;
    file->item_count = local.item_count;
    if (complete) complete = bone_package_append_tree(&package->syntax, &local);
    if (complete) {
        bone_package_relocate_items(&package->syntax, &local, offsets, file->aggregate_start);
        bone_package_relocate_expressions(&package->syntax, offsets, file->aggregate_start);
        bone_package_relocate_arenas(&package->syntax, offsets, file->aggregate_start);
        bone_package_relocate_members(&package->syntax, offsets, file->aggregate_start);
    }
    if (!complete) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size,
            "out of memory while parsing '%s'", file->path);
    }
    bone_syntax_tree_free(&local);
    bone_tokens_free(&tokens);
    return complete;
}

/* Aggregates the package's loaded file sources, then parses every file. */
static bool bone_package_aggregate(
    BonePackage *package,
    const char *root,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    size_t aggregate_length = 0;
    size_t total = package->file_count + package->dependency_file_count;
    for (size_t index = 0; index < total; ++index) {
        BonePackageFile *file = &package->files[index];
        if (memchr(file->source.text, '\0', file->source.length) != NULL) {
            bone_package_error(error, error_size, "source contains an embedded NUL byte: '%s'", file->path);
            return false;
        }
        file->aggregate_start = aggregate_length;
        if (!bone_package_add_size(aggregate_length, file->source.length, &aggregate_length)) {
            bone_package_error(error, error_size, "package source is too large at '%s'", file->path);
            return false;
        }
        file->aggregate_end = aggregate_length;
        if (index + 1 < total
            && !bone_package_add_size(aggregate_length, 1, &aggregate_length)) {
            bone_package_error(error, error_size, "package source is too large at '%s'", file->path);
            return false;
        }
    }
    /* The prelude follows the last file, after the same one-byte separator. */
    bool with_prelude = package->file_count != 0;
    if (with_prelude) {
        package->prelude.path = bone_package_copy_string(BONE_PRELUDE_PATH);
        if (package->prelude.path == NULL || !bone_source_from_text(
                &package->prelude.source, package->prelude.path, bone_prelude_source)) {
            free(package->prelude.path);
            memset(&package->prelude, 0, sizeof(package->prelude));
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while aggregating '%s'", root);
            return false;
        }
        package->has_prelude = true;
        if (!bone_package_add_size(aggregate_length, 1, &aggregate_length)) {
            bone_package_error(error, error_size, "package source is too large at '%s'", root);
            return false;
        }
        package->prelude.aggregate_start = aggregate_length;
        if (!bone_package_add_size(aggregate_length, package->prelude.source.length,
                &aggregate_length)) {
            bone_package_error(error, error_size, "package source is too large at '%s'", root);
            return false;
        }
        package->prelude.aggregate_end = aggregate_length;
    }
    if (aggregate_length == SIZE_MAX) {
        bone_package_error(error, error_size, "package source is too large at '%s'", root);
        return false;
    }
    /* Manifests are not source: their offsets follow the aggregate's, so a
       diagnostic can be located in one, but their text is not part of it. */
    size_t manifest_offset = aggregate_length;
    for (size_t index = 0; index < package->package_count; ++index) {
        BonePackageFile *manifest = &package->packages[index].manifest;
        if (!package->packages[index].has_manifest) continue;
        if (!bone_package_add_size(manifest_offset, 1, &manifest_offset)
            || !bone_package_add_size(manifest_offset, manifest->source.length,
                &manifest->aggregate_end)
            || manifest->aggregate_end >= SIZE_MAX - 1) {
            bone_package_error(error, error_size, "package source is too large at '%s'", root);
            return false;
        }
        manifest->aggregate_start = manifest_offset;
        manifest_offset = manifest->aggregate_end;
    }
    char *text = malloc(aggregate_length + 1);
    if (text == NULL) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size, "out of memory while aggregating '%s'", root);
        return false;
    }
    size_t cursor = 0;
    for (size_t index = 0; index < total; ++index) {
        const BoneSource *source = &package->files[index].source;
        memcpy(text + cursor, source->text, source->length);
        cursor += source->length;
        if (index + 1 < total) text[cursor++] = '\n';
    }
    if (with_prelude) {
        text[cursor++] = '\n';
        memcpy(text + cursor, package->prelude.source.text, package->prelude.source.length);
        cursor += package->prelude.source.length;
    }
    text[cursor] = '\0';
    bool complete = bone_source_from_text(&package->source, package->path, text);
    free(text);
    if (!complete) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size, "out of memory while indexing '%s'", root);
        return false;
    }
    if (package->file_count == 0) {
        bool diagnosed = bone_diagnostics_add(
            diagnostics,
            "BONE-PACKAGE-001",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "package contains no .bone source files"
        );
        if (!diagnosed) {
            bone_package_error(error, error_size, "out of memory while diagnosing '%s'", root);
        }
        return diagnosed;
    }
    for (size_t index = 0; index < total; ++index) {
        if (!bone_package_parse_file(
            package, &package->files[index], diagnostics, error, error_size
        )) return false;
    }
    if (!bone_package_parse_file(
        package, &package->prelude, diagnostics, error, error_size
    )) return false;
    package->syntax.prelude_item_count = package->prelude.item_count;
    package->syntax.prelude_module_name = package->prelude.module_name;
    package->syntax.module_name = package->files[0].module_name;
    return true;
}

/*
 * Loads the sources of paths, in order, after the files already loaded. The
 * root package's files come first, so they stay contiguous.
 */
/*
 * Where the file named file->path is opened, in *opened, or NULL to open it
 * by that name: a package's files are named under the directory as its path
 * was written (load_directory), and read under the directory that path
 * resolves to, after symbolic links, where a `..` after a symbolic link
 * leads where the operating system takes it, not where its name says. A
 * lone file is read where its path resolves to, so that a symbolic link
 * names it as it names a directory. False when memory runs out.
 */
static bool bone_package_opened_path(const BonePackage *package, const BonePackageFile *file,
    char **opened) {
    *opened = NULL;
    if (package->package_count == 0) {
        if (package->is_directory) return true;
        *opened = realpath(file->path, NULL);
        return *opened != NULL || errno != ENOMEM;
    }
    if (file->package >= package->package_count) return true;
    const BonePackageUnit *unit = &package->packages[file->package];
    size_t length = unit->load_directory == NULL ? 0 : strlen(unit->load_directory);
    if (unit->load_directory == NULL || strncmp(file->path, unit->load_directory, length) != 0
        || (file->path[length] != '/' && (length == 0 || file->path[length - 1] != '/'))) {
        return true;
    }
    const char *rest = file->path + length;
    while (*rest == '/') ++rest;
    *opened = bone_package_join_path(unit->directory, rest);
    return *opened != NULL;
}

static bool bone_package_append_sources(
    BonePackage *package,
    BonePathList *paths,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    size_t loaded = package->file_count + package->dependency_file_count;
    if (paths->count > SIZE_MAX / sizeof(*package->files) - loaded) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size, "out of memory while loading '%s'", package->path);
        return false;
    }
    size_t needed = loaded + paths->count;
    if (needed > package->file_capacity) {
        BonePackageFile *files = realloc(package->files, needed * sizeof(*files));
        if (files == NULL) {
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while loading '%s'",
                package->path);
            return false;
        }
        memset(files + loaded, 0, (needed - loaded) * sizeof(*files));
        package->files = files;
        package->file_capacity = needed;
    }
    for (size_t index = 0; index < paths->count; ++index) {
        BonePackageFile *file = &package->files[loaded + index];
        file->path = paths->items[index].path;
        file->package = paths->items[index].package;
        paths->items[index].path = NULL;
        if (file->package == 0) ++package->file_count;
        else ++package->dependency_file_count;
        char *opened = NULL;
        if (!bone_package_opened_path(package, file, &opened)) {
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while loading '%s'", file->path);
            return false;
        }
        BoneSourceLoadOutcome source_outcome = bone_source_load_expected(
            &file->source, file->path, opened, &paths->items[index].identity,
            error, error_size);
        free(opened);
        if (source_outcome != BONE_SOURCE_LOAD_SUCCEEDED) {
            if (source_outcome == BONE_SOURCE_LOAD_RESOURCE_FAILED) {
                diagnostics->allocation_failed = true;
            }
            return false;
        }
    }
    return true;
}

/* The path of to relative to from, both absolute and without symbolic links. */
static char *bone_package_relative_path(const char *from, const char *to) {
    size_t common = 0;
    for (size_t index = 0;; ++index) {
        char left = from[index];
        char right = to[index];
        bool left_end = left == '\0' || left == '/';
        bool right_end = right == '\0' || right == '/';
        if (left_end && right_end) {
            common = index;
            if (left == '\0' || right == '\0') break;
            continue;
        }
        if (left != right) break;
    }
    size_t ups = 0;
    for (const char *cursor = from + common; *cursor != '\0'; ++cursor) {
        if (*cursor != '/' && (cursor[-1] == '/')) ++ups;
    }
    const char *rest = to + common;
    while (*rest == '/') ++rest;
    size_t rest_length = strlen(rest);
    if (ups > (SIZE_MAX - rest_length - 2) / 3) return NULL;
    char *relative = malloc(ups * 3 + rest_length + 2);
    if (relative == NULL) return NULL;
    size_t cursor = 0;
    for (size_t up = 0; up < ups; ++up) {
        if (cursor != 0) relative[cursor++] = '/';
        relative[cursor++] = '.';
        relative[cursor++] = '.';
    }
    if (rest_length != 0 && cursor != 0) relative[cursor++] = '/';
    memcpy(relative + cursor, rest, rest_length);
    cursor += rest_length;
    if (cursor == 0) relative[cursor++] = '.';
    relative[cursor] = '\0';
    return relative;
}

/*
 * Joins a manifest's relative path to the directory of the manifest and
 * removes "." segments and the segments ".." cancels, so the files of a
 * dependency are named as a reader would name them. An absolute path is kept.
 */
static char *bone_package_dependency_path(const char *directory, const char *relative) {
    char *joined = relative[0] == '/' ? bone_package_copy_string(relative)
        : bone_package_join_path(directory, relative);
    if (joined == NULL) return NULL;
    bool absolute = joined[0] == '/';
    size_t length = absolute ? 1 : 0;
    /* Segments are copied left to right into the same buffer; kept counts the
       segments written that a later ".." may cancel. */
    size_t kept = 0;
    const char *cursor = joined;
    while (*cursor != '\0') {
        while (*cursor == '/') ++cursor;
        const char *end = cursor;
        while (*end != '\0' && *end != '/') ++end;
        size_t size = (size_t)(end - cursor);
        if (size == 0 || (size == 1 && cursor[0] == '.')) {
            cursor = end;
            continue;
        }
        if (size == 2 && cursor[0] == '.' && cursor[1] == '.' && kept != 0) {
            while (length > (absolute ? 1u : 0u) && joined[length - 1] != '/') --length;
            if (length > (absolute ? 1u : 0u)) --length;
            --kept;
            cursor = end;
            continue;
        }
        bool parent = size == 2 && cursor[0] == '.' && cursor[1] == '.';
        if (parent && absolute) {
            cursor = end;
            continue;
        }
        if (length > (absolute ? 1u : 0u)) joined[length++] = '/';
        memmove(joined + length, cursor, size);
        length += size;
        if (!parent) ++kept;
        cursor = end;
    }
    if (length == 0) joined[length++] = '.';
    joined[length] = '\0';
    return joined;
}

typedef struct {
    BonePackage *package;
    BonePathList *paths;
    bool allocation_failed;
    char *error;
    size_t error_size;
} BoneDependencyLoader;

/* A manifest's lines: `dependency name = "path"`, or blank. */
typedef struct {
    const char *name;
    size_t name_length;
    const char *path;
    size_t path_length;
} BoneManifestLine;

static const char *bone_manifest_skip_blanks(const char *cursor, const char *end) {
    while (cursor < end && (*cursor == ' ' || *cursor == '\t')) ++cursor;
    return cursor;
}

/* Parses one line; false when it is malformed. A blank line has no name. */
static bool bone_manifest_parse_line(const char *line, const char *end, BoneManifestLine *parsed) {
    *parsed = (BoneManifestLine){0};
    if (end > line && end[-1] == '\r') --end;
    const char *cursor = bone_manifest_skip_blanks(line, end);
    if (cursor == end) return true;
    static const char keyword[] = "dependency";
    size_t keyword_length = sizeof(keyword) - 1;
    if ((size_t)(end - cursor) <= keyword_length
        || memcmp(cursor, keyword, keyword_length) != 0
        || (cursor[keyword_length] != ' ' && cursor[keyword_length] != '\t')) return false;
    cursor = bone_manifest_skip_blanks(cursor + keyword_length, end);
    parsed->name = cursor;
    while (cursor < end && (*cursor == '_' || (*cursor >= 'a' && *cursor <= 'z')
            || (*cursor >= 'A' && *cursor <= 'Z')
            || (cursor != parsed->name && *cursor >= '0' && *cursor <= '9'))) ++cursor;
    parsed->name_length = (size_t)(cursor - parsed->name);
    cursor = bone_manifest_skip_blanks(cursor, end);
    if (parsed->name_length == 0 || cursor == end || *cursor != '=') return false;
    cursor = bone_manifest_skip_blanks(cursor + 1, end);
    if (cursor == end || *cursor != '"') return false;
    parsed->path = ++cursor;
    while (cursor < end && *cursor != '"') ++cursor;
    parsed->path_length = (size_t)(cursor - parsed->path);
    if (cursor == end || parsed->path_length == 0
        || memchr(parsed->path, '\0', parsed->path_length) != NULL) return false;
    return bone_manifest_skip_blanks(cursor + 1, end) == end;
}

static bool bone_manifest_identifier_start(char byte) {
    return byte == '_' || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
}

static bool bone_manifest_identifier_part(char byte) {
    return bone_manifest_identifier_start(byte) || (byte >= '0' && byte <= '9');
}

/* Skips an identifier at cursor; cursor itself when there is none. */
static const char *bone_manifest_identifier(const char *cursor, const char *end) {
    if (cursor == end || !bone_manifest_identifier_start(*cursor)) return cursor;
    while (cursor < end && bone_manifest_identifier_part(*cursor)) ++cursor;
    return cursor;
}

/* Whether the line at cursor begins with the keyword followed by a blank. */
static bool bone_manifest_keyword(const char *cursor, const char *end, const char *keyword) {
    size_t length = strlen(keyword);
    return (size_t)(end - cursor) > length && memcmp(cursor, keyword, length) == 0
        && (cursor[length] == ' ' || cursor[length] == '\t');
}

/* Whether a directory of a boundary is names separated by '/', none of them
   empty, "." or "..". */
static bool bone_manifest_directory_valid(const char *text, size_t length) {
    if (length == 0) return false;
    size_t start = 0;
    for (size_t index = 0; index <= length; ++index) {
        if (index < length && text[index] != '/') {
            if (text[index] == '\0' || text[index] == '\\') return false;
            continue;
        }
        size_t size = index - start;
        if (size == 0 || (size == 1 && text[start] == '.')
            || (size == 2 && text[start] == '.' && text[start + 1] == '.')) return false;
        start = index + 1;
    }
    return true;
}

typedef struct {
    BoneBoundaryLine line;
    BoneBoundaryItem items[256];
    size_t item_count;
} BoneManifestBoundary;

/*
 * Parses one item of a boundary line at *cursor: a capability (`Name` or
 * `a.b::Name`) when capability, else a place (`a.b`, `a.b.*` or `"dir"`).
 * Offsets are relative to base. False when it is malformed.
 */
static bool bone_manifest_boundary_item(
    const char *base,
    const char **cursor,
    const char *end,
    bool capability,
    BoneBoundaryItem *item
) {
    const char *at = *cursor;
    *item = (BoneBoundaryItem){0};
    if (!capability && at < end && *at == '"') {
        const char *close = memchr(at + 1, '"', (size_t)(end - at - 1));
        if (close == NULL || !bone_manifest_directory_valid(at + 1, (size_t)(close - at - 1))) {
            return false;
        }
        item->directory = true;
        item->path = (BoneSpan){(size_t)(at + 1 - base), (size_t)(close - base)};
        item->span = (BoneSpan){(size_t)(at - base), (size_t)(close + 1 - base)};
        *cursor = close + 1;
        return true;
    }
    const char *segment_end = bone_manifest_identifier(at, end);
    if (segment_end == at) return false;
    const char *path_end = segment_end;
    const char *cursor_at = segment_end;
    size_t segments = 1;
    while (cursor_at < end && *cursor_at == '.') {
        if (!capability && cursor_at + 1 < end && cursor_at[1] == '*') {
            item->star = true;
            cursor_at += 2;
            break;
        }
        const char *next = bone_manifest_identifier(cursor_at + 1, end);
        if (next == cursor_at + 1) return false;
        path_end = next;
        cursor_at = next;
        ++segments;
    }
    if (capability) {
        if (cursor_at + 1 < end && cursor_at[0] == ':' && cursor_at[1] == ':') {
            const char *name_end = bone_manifest_identifier(cursor_at + 2, end);
            if (name_end == cursor_at + 2) return false;
            item->path = (BoneSpan){(size_t)(at - base), (size_t)(path_end - base)};
            item->name = (BoneSpan){(size_t)(cursor_at + 2 - base), (size_t)(name_end - base)};
            cursor_at = name_end;
        } else {
            if (segments != 1) return false;
            item->path = (BoneSpan){(size_t)(at - base), (size_t)(at - base)};
            item->name = (BoneSpan){(size_t)(at - base), (size_t)(path_end - base)};
        }
    } else {
        item->path = (BoneSpan){(size_t)(at - base), (size_t)(path_end - base)};
    }
    item->span = (BoneSpan){(size_t)(at - base), (size_t)(cursor_at - base)};
    *cursor = cursor_at;
    return true;
}

/*
 * Parses a `confine` or `deny` line from line to end, offsets relative to
 * base; false when it is malformed. *boundary is set when it is one.
 */
static bool bone_manifest_parse_boundary(
    const char *base,
    const char *line,
    const char *end,
    bool *is_boundary,
    BoneManifestBoundary *boundary
) {
    *is_boundary = false;
    if (end > line && end[-1] == '\r') --end;
    const char *cursor = bone_manifest_skip_blanks(line, end);
    BoneBoundaryKind kind;
    const char *separator;
    if (bone_manifest_keyword(cursor, end, "confine")) {
        kind = BONE_BOUNDARY_CONFINE;
        separator = "to";
        cursor += 7;
    } else if (bone_manifest_keyword(cursor, end, "deny")) {
        kind = BONE_BOUNDARY_DENY;
        separator = "in";
        cursor += 4;
    } else {
        return true;
    }
    *is_boundary = true;
    const char *first = bone_manifest_skip_blanks(line, end);
    const char *last = end;
    while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
    boundary->line = (BoneBoundaryLine){
        .kind = kind,
        .span = {(size_t)(first - base), (size_t)(last - base)},
    };
    boundary->item_count = 0;
    for (int part = 0; part < 2; ++part) {
        bool capability = part == 0;
        size_t count = 0;
        for (;;) {
            cursor = bone_manifest_skip_blanks(cursor, end);
            if (boundary->item_count == sizeof(boundary->items) / sizeof(boundary->items[0])) {
                return false;
            }
            if (!bone_manifest_boundary_item(base, &cursor, end, capability,
                    &boundary->items[boundary->item_count])) return false;
            ++boundary->item_count;
            ++count;
            cursor = bone_manifest_skip_blanks(cursor, end);
            if (cursor < end && *cursor == ',') {
                ++cursor;
                continue;
            }
            break;
        }
        if (capability) {
            boundary->line.capability_count = count;
            if (!bone_manifest_keyword(cursor, end, separator)) return false;
            cursor += 2;
        } else {
            boundary->line.place_count = count;
        }
    }
    boundary->line.first_place = boundary->line.capability_count;
    return cursor == end;
}

/* Reads a whole manifest; NULL with *missing set when there is none. */
static char *bone_manifest_read(const char *path, size_t *length, bool *missing) {
    *missing = false;
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) {
        *missing = errno == ENOENT;
        return NULL;
    }
    size_t capacity = 256;
    size_t used = 0;
    char *text = malloc(capacity);
    while (text != NULL) {
        used += fread(text + used, 1, capacity - used, stream);
        /* Room is left for a terminator. */
        if (used < capacity) break;
        char *grown = capacity > SIZE_MAX / 2 ? NULL : realloc(text, capacity * 2);
        if (grown == NULL) {
            free(text);
            text = NULL;
            break;
        }
        text = grown;
        capacity *= 2;
    }
    if (text != NULL && ferror(stream)) {
        free(text);
        text = NULL;
    }
    fclose(stream);
    *length = used;
    return text;
}

static size_t bone_package_add_unit(
    BoneDependencyLoader *loader,
    const char *reached,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
);

/*
 * Loads the packages the manifest of unit depends on. The manifest is read
 * in the directory the package's path resolves to and named under the
 * directory as written (load_directory); a dependency's path is resolved
 * from the former, as the operating system resolves it, and named from the
 * latter (bone_package_dependency_path).
 */
static bool bone_package_load_manifest(
    BoneDependencyLoader *loader,
    size_t unit
) {
    const char *directory = loader->package->packages[unit].load_directory;
    char *resolved_manifest = bone_package_join_path(
        loader->package->packages[unit].directory, BONE_PACKAGE_MANIFEST);
    char *manifest = bone_package_join_path(directory, BONE_PACKAGE_MANIFEST);
    if (manifest == NULL || resolved_manifest == NULL) {
        free(manifest);
        free(resolved_manifest);
        loader->allocation_failed = true;
        bone_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", directory);
        return false;
    }
    size_t length = 0;
    bool missing = false;
    char *text = bone_manifest_read(resolved_manifest, &length, &missing);
    free(resolved_manifest);
    if (text == NULL) {
        if (!missing && loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size, "cannot read '%s'", manifest);
        }
        free(manifest);
        return missing;
    }
    bool complete = true;
    size_t number = 0;
    BoneManifestBoundary *boundary = malloc(sizeof(*boundary));
    if (boundary == NULL) {
        loader->allocation_failed = true;
        bone_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", manifest);
        complete = false;
    }
    for (const char *line = text; complete && line < text + length; ) {
        const char *end = memchr(line, '\n', (size_t)(text + length - line));
        if (end == NULL) end = text + length;
        ++number;
        bool is_boundary = false;
        BoneManifestLine parsed = {0};
        bool well_formed = memchr(line, '\0', (size_t)(end - line)) == NULL
            && bone_manifest_parse_boundary(text, line, end, &is_boundary, boundary)
            && (is_boundary || bone_manifest_parse_line(line, end, &parsed));
        if (!well_formed) {
            if (loader->error != NULL && loader->error_size != 0) {
                snprintf(loader->error, loader->error_size,
                    "%s:%zu: expected 'dependency NAME = \"PATH\"', "
                    "'confine CAPABILITIES to PLACES' or 'deny CAPABILITIES in PLACES'",
                    manifest, number);
            }
            complete = false;
            break;
        }
        line = end + 1;
        if (is_boundary) {
            BonePackageUnit *owner = &loader->package->packages[unit];
            BoneBoundaryLine *lines = realloc(owner->boundaries,
                (owner->boundary_count + 1) * sizeof(*lines));
            if (lines != NULL) owner->boundaries = lines;
            BoneBoundaryItem *items = lines == NULL ? NULL : realloc(owner->boundary_items,
                (owner->boundary_item_count + boundary->item_count) * sizeof(*items));
            if (items == NULL) {
                loader->allocation_failed = true;
                bone_package_error(loader->error, loader->error_size,
                    "out of memory while loading '%s'", manifest);
                complete = false;
                break;
            }
            owner->boundary_items = items;
            BoneBoundaryLine added = boundary->line;
            added.line = number;
            added.first_capability = owner->boundary_item_count;
            added.first_place = owner->boundary_item_count + added.capability_count;
            memcpy(items + owner->boundary_item_count, boundary->items,
                boundary->item_count * sizeof(*items));
            owner->boundary_item_count += boundary->item_count;
            owner->boundaries[owner->boundary_count++] = added;
            continue;
        }
        if (parsed.name == NULL) continue;
        char *name = malloc(parsed.name_length + 1);
        char *relative = malloc(parsed.path_length + 1);
        char *target = NULL;
        char *reached = NULL;
        if (name != NULL && relative != NULL) {
            memcpy(name, parsed.name, parsed.name_length);
            name[parsed.name_length] = '\0';
            memcpy(relative, parsed.path, parsed.path_length);
            relative[parsed.path_length] = '\0';
            target = bone_package_dependency_path(directory, relative);
            reached = relative[0] == '/' ? bone_package_copy_string(relative)
                : bone_package_join_path(loader->package->packages[unit].directory, relative);
        }
        BonePackageUnit *owner = &loader->package->packages[unit];
        bool duplicate = false;
        for (size_t index = 0; name != NULL && index < owner->dependency_count; ++index) {
            duplicate = duplicate || strcmp(owner->dependencies[index].name, name) == 0;
        }
        BonePackageDependency *grown = NULL;
        if (target == NULL || reached == NULL) {
            loader->allocation_failed = true;
            bone_package_error(loader->error, loader->error_size,
                "out of memory while loading '%s'", manifest);
            complete = false;
        } else if (duplicate) {
            if (loader->error != NULL && loader->error_size != 0) {
                snprintf(loader->error, loader->error_size,
                    "%s:%zu: dependency '%s' is declared twice", manifest, number, name);
            }
            complete = false;
        } else {
            size_t target_unit = bone_package_add_unit(loader, reached, target, manifest, number,
                name);
            owner = &loader->package->packages[unit];
            if (target_unit == SIZE_MAX) {
                complete = false;
            } else if (owner->dependency_count < SIZE_MAX / sizeof(*grown) - 1) {
                grown = realloc(owner->dependencies,
                    (owner->dependency_count + 1) * sizeof(*grown));
            }
            if (complete && grown == NULL) {
                loader->allocation_failed = true;
                bone_package_error(loader->error, loader->error_size,
                    "out of memory while loading '%s'", manifest);
                complete = false;
            } else if (complete) {
                owner->dependencies = grown;
                owner->dependencies[owner->dependency_count++] = (BonePackageDependency){
                    .name = name, .package = target_unit,
                };
                name = NULL;
            }
        }
        free(name);
        free(relative);
        free(target);
        free(reached);
    }
    free(boundary);
    BonePackageUnit *owner = &loader->package->packages[unit];
    if (complete) {
        text[length] = '\0';
        owner->manifest.path = manifest;
        owner->manifest.package = unit;
        if (!bone_source_from_text(&owner->manifest.source, manifest, text)) {
            owner->manifest.path = NULL;
            loader->allocation_failed = true;
            bone_package_error(loader->error, loader->error_size,
                "out of memory while loading '%s'", manifest);
            complete = false;
        } else {
            owner->has_manifest = true;
            manifest = NULL;
        }
    }
    free(text);
    free(manifest);
    return complete;
}

/* Finds the source files of a dependency in path order: those in the
   directory its path resolves to, named under directory, as it is written. */
static bool bone_package_discover_unit(
    BoneDependencyLoader *loader,
    size_t unit,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
) {
    struct stat status;
    int descriptor = -1;
    const char *resolved = loader->package->packages[unit].directory;
    if (lstat(resolved, &status) == 0 && S_ISDIR(status.st_mode)) {
        descriptor = open(resolved, bone_package_directory_flags());
    }
    if (descriptor < 0) {
        if (loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size,
                "%s:%zu: dependency '%s' at '%s' is not a directory",
                manifest, line, name, directory);
        }
        return false;
    }
    size_t first = loader->paths->count;
    if (!bone_package_discover(descriptor, directory, &status, 1, loader->paths,
            &loader->allocation_failed, loader->error, loader->error_size)) {
        return false;
    }
    if (loader->paths->count == first) {
        if (loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size,
                "%s:%zu: dependency '%s' at '%s' contains no .bone source files",
                manifest, line, name, directory);
        }
        return false;
    }
    qsort(loader->paths->items + first, loader->paths->count - first,
        sizeof(*loader->paths->items), bone_package_compare_paths);
    for (size_t index = first; index < loader->paths->count; ++index) {
        loader->paths->items[index].package = unit;
    }
    return true;
}

/*
 * Adds the package at the path reached, named directory, unless it is
 * already part of the build, and everything it depends on; its index, or
 * SIZE_MAX after an error. A package is the directory reached resolves to,
 * after symbolic links (the Packages section of the specification).
 * manifest, line and name say where it was named, and are NULL for the
 * root package.
 */
static size_t bone_package_add_unit(
    BoneDependencyLoader *loader,
    const char *reached,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
) {
    BonePackage *package = loader->package;
    char *canonical = realpath(reached, NULL);
    if (canonical == NULL) {
        if (errno == ENOMEM) loader->allocation_failed = true;
        if (loader->error != NULL && loader->error_size != 0 && manifest == NULL) {
            snprintf(loader->error, loader->error_size, "cannot resolve '%s': %s",
                directory, strerror(errno));
        } else if (loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size,
                "%s:%zu: cannot find dependency '%s' at '%s': %s",
                manifest, line, name, directory, strerror(errno));
        }
        return SIZE_MAX;
    }
    for (size_t index = 0; index < package->package_count; ++index) {
        if (strcmp(package->packages[index].directory, canonical) != 0) continue;
        free(canonical);
        if (!package->packages[index].loading) return index;
        if (loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size,
                "%s:%zu: dependency '%s' at '%s' forms a cycle: "
                "that package depends on this one",
                manifest, line, name, directory);
        }
        return SIZE_MAX;
    }
    BonePackageUnit *grown = package->package_count < SIZE_MAX / sizeof(*grown) - 1
        ? realloc(package->packages, (package->package_count + 1) * sizeof(*grown))
        : NULL;
    if (grown == NULL) {
        free(canonical);
        loader->allocation_failed = true;
        bone_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", directory);
        return SIZE_MAX;
    }
    package->packages = grown;
    size_t unit = package->package_count++;
    package->packages[unit] = (BonePackageUnit){
        .directory = canonical,
        .loading = true,
        .load_directory = bone_package_copy_string(directory),
    };
    if (package->packages[unit].load_directory == NULL) {
        loader->allocation_failed = true;
        bone_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", directory);
        return SIZE_MAX;
    }
    if (unit != 0) {
        package->packages[unit].qualifier
            = bone_package_relative_path(package->packages[0].directory, canonical);
        if (package->packages[unit].qualifier == NULL) {
            loader->allocation_failed = true;
            bone_package_error(loader->error, loader->error_size,
                "out of memory while loading '%s'", directory);
            return SIZE_MAX;
        }
        if (!bone_package_discover_unit(loader, unit, directory, manifest, line, name)) {
            return SIZE_MAX;
        }
    }
    if (!bone_package_load_manifest(loader, unit)) return SIZE_MAX;
    package->packages[unit].loading = false;
    return unit;
}

/*
 * Reads the manifest of the directory package at root and adds the files of
 * every package it depends on to paths. A root that is not a directory on
 * disk, as for in-memory sources, has no manifest.
 */
static bool bone_package_load_dependencies(
    BonePackage *package,
    const char *root,
    BonePathList *paths,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    if (!package->is_directory) return true;
    struct stat status;
    if (stat(root, &status) != 0 || !S_ISDIR(status.st_mode)) return true;
    BoneDependencyLoader loader = {
        .package = package,
        .paths = paths,
        .error = error,
        .error_size = error_size,
    };
    bool complete = bone_package_add_unit(&loader, root, root, NULL, 0, NULL) != SIZE_MAX;
    if (loader.allocation_failed) diagnostics->allocation_failed = true;
    return complete;
}

static bool bone_package_load_paths(
    BonePackage *package,
    const char *root,
    BonePathList *paths,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    package->path = bone_package_copy_string(root);
    if (package->path == NULL) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size, "out of memory while loading '%s'", root);
        return false;
    }
    return bone_package_append_sources(package, paths, diagnostics, error, error_size)
        && bone_package_aggregate(package, root, diagnostics, error, error_size);
}

bool bone_package_load_texts(
    BonePackage *package,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    bone_package_free(package);
    bone_package_init(package);
    if (error != NULL && error_size != 0) error[0] = '\0';
    package->is_directory = is_directory;
    package->path = bone_package_copy_string(root);
    if (count != 0) package->files = calloc(count, sizeof(*package->files));
    if (package->path == NULL || (count != 0 && package->files == NULL)) {
        diagnostics->allocation_failed = true;
        bone_package_error(error, error_size, "out of memory while loading '%s'", root);
        return false;
    }
    package->file_capacity = count;
    for (size_t index = 0; index < count; ++index) {
        BonePackageFile *file = &package->files[index];
        size_t length = strlen(texts[index]);
        if (!bone_resource_charge_file() || !bone_resource_charge_source(length)) {
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size,
                "package source resource limit exceeded at '%s'", paths[index]);
            return false;
        }
        file->path = bone_package_copy_string(paths[index]);
        if (file->path == NULL) {
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while loading '%s'", root);
            return false;
        }
        package->file_count = index + 1;
        if (!bone_source_from_text(&file->source, file->path, texts[index])) {
            /* The file is counted, so its source must be releasable. */
            memset(&file->source, 0, sizeof(file->source));
            diagnostics->allocation_failed = true;
            bone_package_error(error, error_size, "out of memory while loading '%s'", file->path);
            return false;
        }
    }
    BonePathList dependencies = {0};
    bool complete = bone_package_load_dependencies(
            package, root, &dependencies, diagnostics, error, error_size)
        && bone_package_append_sources(package, &dependencies, diagnostics, error, error_size);
    bone_path_list_free(&dependencies);
    return complete && bone_package_aggregate(package, root, diagnostics, error, error_size);
}

static bool bone_package_load_kind(
    BonePackage *package,
    const char *path,
    bool directory_only,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    bone_package_free(package);
    bone_package_init(package);
    if (error != NULL && error_size != 0) error[0] = '\0';
    /* A package's path is followed through symbolic links (Packages). */
    struct stat status;
    char *resolved = stat(path, &status) == 0 ? realpath(path, NULL) : NULL;
    if (resolved == NULL) {
        if (errno == ENOMEM) diagnostics->allocation_failed = true;
        if (error != NULL && error_size != 0) {
            snprintf(error, error_size, "cannot inspect '%s': %s", path, strerror(errno));
        }
        return false;
    }
    BonePathList paths = {0};
    bool allocation_failed = false;
    bool complete;
    if (S_ISDIR(status.st_mode)) {
        package->is_directory = true;
        int descriptor = open(resolved, bone_package_directory_flags());
        if (descriptor < 0) {
            if (error != NULL && error_size != 0) {
                snprintf(error, error_size, "cannot open directory '%s': %s",
                    path, strerror(errno));
            }
            complete = false;
        } else {
            complete = bone_package_discover(
                descriptor, path, &status, 1, &paths, &allocation_failed,
                error, error_size);
        }
    } else if (!directory_only && S_ISREG(status.st_mode) && bone_package_is_source_path(path)) {
        char *copy = bone_package_copy_string(path);
        complete = copy != NULL && bone_path_list_add(&paths, copy, &status);
        if (!complete) {
            allocation_failed = true;
            free(copy);
            bone_package_error(error, error_size, "out of memory while loading '%s'", path);
        }
    } else {
        bone_package_error(
            error,
            error_size,
            directory_only ? "not a directory: '%s'" : "not a directory or regular .bone file: '%s'",
            path
        );
        complete = false;
    }
    if (allocation_failed) diagnostics->allocation_failed = true;
    if (complete) {
        qsort(paths.items, paths.count, sizeof(*paths.items), bone_package_compare_paths);
        complete = bone_package_load_dependencies(
            package, path, &paths, diagnostics, error, error_size);
    }
    if (complete) {
        complete = bone_package_load_paths(package, path, &paths, diagnostics, error, error_size);
    }
    bone_path_list_free(&paths);
    free(resolved);
    return complete;
}

bool bone_package_load(
    BonePackage *package,
    const char *path,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    return bone_package_load_kind(package, path, false, diagnostics, error, error_size);
}

bool bone_package_load_directory(
    BonePackage *package,
    const char *directory,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    return bone_package_load_kind(package, directory, true, diagnostics, error, error_size);
}

const BonePackageFile *bone_package_file_at(const BonePackage *package, size_t aggregate_offset) {
    size_t low = 0;
    size_t high = package->file_count + package->dependency_file_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        const BonePackageFile *file = &package->files[middle];
        if (aggregate_offset < file->aggregate_start) {
            high = middle;
        } else if (aggregate_offset > file->aggregate_end) {
            low = middle + 1;
        } else {
            return file;
        }
    }
    if (package->has_prelude && aggregate_offset >= package->prelude.aggregate_start
        && aggregate_offset <= package->prelude.aggregate_end) {
        return &package->prelude;
    }
    for (size_t index = 0; index < package->package_count; ++index) {
        const BonePackageUnit *unit = &package->packages[index];
        if (unit->has_manifest && aggregate_offset >= unit->manifest.aggregate_start
            && aggregate_offset <= unit->manifest.aggregate_end
            && unit->manifest.aggregate_start != 0) return &unit->manifest;
    }
    return NULL;
}

static const char *bone_package_severity_name(BoneSeverity severity) {
    return severity == BONE_SEVERITY_ERROR ? "error" : "warning";
}

static BoneSpan bone_package_local_span(const BonePackageFile *file, BoneSpan span) {
    size_t start = span.start < file->aggregate_start ? 0 : span.start - file->aggregate_start;
    size_t end = span.end < file->aggregate_start ? 0 : span.end - file->aggregate_start;
    if (start > file->source.length) start = file->source.length;
    if (end > file->source.length) end = file->source.length;
    return (BoneSpan){.start = start, .end = end};
}

void bone_package_diagnostics_render_human(
    FILE *stream,
    const BonePackage *package,
    const BoneDiagnostics *diagnostics
) {
    for (size_t index = 0; index < diagnostics->count; ++index) {
        const BoneDiagnostic *diagnostic = &diagnostics->items[index];
        const BonePackageFile *file = bone_package_file_at(package, diagnostic->span.start);
        const BoneSource *source = file == NULL ? &package->source : &file->source;
        BoneSpan span = file == NULL
            ? diagnostic->span
            : bone_package_local_span(file, diagnostic->span);
        BonePosition position = bone_source_position(source, span.start);
        fprintf(
            stream,
            "%s:%zu:%zu: %s[%s]: %s\n",
            source->path,
            position.line,
            position.column,
            bone_package_severity_name(diagnostic->severity),
            diagnostic->code,
            diagnostic->message
        );
        const BonePackageFile *second = diagnostic->has_secondary
            ? bone_package_file_at(package, diagnostic->secondary.start) : NULL;
        if (second != NULL) {
            BonePosition at = bone_source_position(&second->source,
                bone_package_local_span(second, diagnostic->secondary).start);
            fprintf(stream, "%s:%zu:%zu: note: the line this breaks\n",
                second->source.path, at.line, at.column);
        }
    }
}

static bool bone_package_json_continuation(unsigned char byte) {
    return byte >= 0x80 && byte <= 0xbf;
}

static size_t bone_package_json_utf8_length(const unsigned char *text) {
    unsigned char first = text[0];
    if (first < 0x80) return 1;
    unsigned char second = text[1];
    if (second == 0) return 0;
    if (first >= 0xc2 && first <= 0xdf) {
        return bone_package_json_continuation(second) ? 2 : 0;
    }
    unsigned char third = text[2];
    if (third == 0 || !bone_package_json_continuation(third)) return 0;
    if ((first == 0xe0 && second >= 0xa0 && second <= 0xbf)
        || ((first >= 0xe1 && first <= 0xec)
            && bone_package_json_continuation(second))
        || (first == 0xed && second >= 0x80 && second <= 0x9f)
        || ((first == 0xee || first == 0xef)
            && bone_package_json_continuation(second))) return 3;
    if (first < 0xf0 || first > 0xf4) return 0;
    unsigned char fourth = text[3];
    if (fourth == 0 || !bone_package_json_continuation(fourth)) return 0;
    if ((first == 0xf0 && second >= 0x90 && second <= 0xbf)
        || ((first >= 0xf1 && first <= 0xf3)
            && bone_package_json_continuation(second))
        || (first == 0xf4 && second >= 0x80 && second <= 0x8f)) return 4;
    return 0;
}

static void bone_package_json_string(FILE *stream, const char *text) {
    fputc('"', stream);
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor != '\0') {
        size_t utf8_length = bone_package_json_utf8_length(cursor);
        if (*cursor >= 0x80 && utf8_length != 0) {
            (void)fwrite(cursor, 1, utf8_length, stream);
            cursor += utf8_length;
            continue;
        }
        switch (*cursor) {
            case '"': fputs("\\\"", stream); break;
            case '\\': fputs("\\\\", stream); break;
            case '\b': fputs("\\b", stream); break;
            case '\f': fputs("\\f", stream); break;
            case '\n': fputs("\\n", stream); break;
            case '\r': fputs("\\r", stream); break;
            case '\t': fputs("\\t", stream); break;
            default:
                if (*cursor < 0x20 || *cursor >= 0x80) {
                    fprintf(stream, "\\u%04x", (unsigned int)*cursor);
                }
                else fputc((int)*cursor, stream);
        }
        ++cursor;
    }
    fputc('"', stream);
}

void bone_package_diagnostics_render_json(
    FILE *stream,
    const BonePackage *package,
    const BoneDiagnostics *diagnostics
) {
    fputs("[", stream);
    for (size_t index = 0; index < diagnostics->count; ++index) {
        const BoneDiagnostic *diagnostic = &diagnostics->items[index];
        const BonePackageFile *file = bone_package_file_at(package, diagnostic->span.start);
        const BoneSource *source = file == NULL ? &package->source : &file->source;
        BoneSpan span = file == NULL
            ? diagnostic->span
            : bone_package_local_span(file, diagnostic->span);
        BonePosition start = bone_source_position(source, span.start);
        BonePosition end = bone_source_position(source, span.end);
        if (index != 0) fputs(",", stream);
        fputs("{\"schema\":\"bone.diagnostic/1\",\"code\":", stream);
        bone_package_json_string(stream, diagnostic->code);
        fputs(",\"severity\":", stream);
        bone_package_json_string(stream, bone_package_severity_name(diagnostic->severity));
        fputs(",\"message\":", stream);
        bone_package_json_string(stream, diagnostic->message);
        fputs(",\"locations\":[{\"file\":", stream);
        bone_package_json_string(stream, source->path);
        fprintf(
            stream,
            ",\"start\":{\"line\":%zu,\"column\":%zu},"
            "\"end\":{\"line\":%zu,\"column\":%zu},\"role\":\"primary\"}",
            start.line,
            start.column,
            end.line,
            end.column
        );
        const BonePackageFile *second = diagnostic->has_secondary
            ? bone_package_file_at(package, diagnostic->secondary.start) : NULL;
        if (second != NULL) {
            BoneSpan local = bone_package_local_span(second, diagnostic->secondary);
            BonePosition second_start = bone_source_position(&second->source, local.start);
            BonePosition second_end = bone_source_position(&second->source, local.end);
            fputs(",{\"file\":", stream);
            bone_package_json_string(stream, second->source.path);
            fprintf(stream,
                ",\"start\":{\"line\":%zu,\"column\":%zu},"
                "\"end\":{\"line\":%zu,\"column\":%zu},\"role\":\"secondary\"}",
                second_start.line, second_start.column, second_end.line, second_end.column);
        }
        fputs("]}", stream);
    }
    fputs("]\n", stream);
}

#undef BONE_APPEND_ARENA
