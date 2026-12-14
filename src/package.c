#define _POSIX_C_SOURCE 200809L

#include "sol/package.h"

#include "sol/lexer.h"
#include "sol/prelude.h"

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
    SolSourceIdentity identity;
    /* The package the file belongs to, an index into SolPackage.packages. */
    size_t package;
} SolDiscoveredPath;

typedef struct {
    SolDiscoveredPath *items;
    size_t count;
    size_t capacity;
} SolPathList;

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
} SolArenaOffsets;

static void sol_package_error(char *error, size_t error_size, const char *format, const char *path) {
    if (error != NULL && error_size != 0) snprintf(error, error_size, format, path);
}

static char *sol_package_copy_string(const char *text) {
    size_t length = strlen(text);
    if (length == SIZE_MAX) return NULL;
    char *copy = malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

static bool sol_package_add_size(size_t left, size_t right, size_t *result) {
    if (right > SIZE_MAX - left) return false;
    *result = left + right;
    return true;
}

static bool sol_package_is_source_path(const char *path) {
    size_t length = strlen(path);
    return length >= 4 && memcmp(path + length - 4, ".sol", 4) == 0;
}

static bool sol_path_list_add(
    SolPathList *paths, char *path, const struct stat *status
) {
    if (!sol_resource_charge_file()) return false;
    if (paths->count == paths->capacity) {
        size_t capacity = paths->capacity == 0 ? 16 : paths->capacity * 2;
        if (capacity < paths->capacity || capacity > SIZE_MAX / sizeof(*paths->items)) return false;
        SolDiscoveredPath *items = realloc(paths->items, capacity * sizeof(*items));
        if (items == NULL) return false;
        paths->items = items;
        paths->capacity = capacity;
    }
    paths->items[paths->count++] = (SolDiscoveredPath){
        .path = path,
        .identity = {(uintmax_t)status->st_dev, (uintmax_t)status->st_ino},
    };
    return true;
}

static void sol_path_list_free(SolPathList *paths) {
    for (size_t index = 0; index < paths->count; ++index) free(paths->items[index].path);
    free(paths->items);
    memset(paths, 0, sizeof(*paths));
}

static char *sol_package_join_path(const char *directory, const char *name) {
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    bool separator = directory_length != 0 && directory[directory_length - 1] != '/';
    size_t length;
    if (!sol_package_add_size(directory_length, separator ? 1 : 0, &length)
        || !sol_package_add_size(length, name_length, &length) || length == SIZE_MAX) return NULL;
    char *path = malloc(length + 1);
    if (path == NULL) return NULL;
    memcpy(path, directory, directory_length);
    size_t cursor = directory_length;
    if (separator) path[cursor++] = '/';
    memcpy(path + cursor, name, name_length + 1);
    return path;
}

/* Flags that open a directory, never through a symbolic link. */
static int sol_package_directory_flags(void) {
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
static bool sol_package_has_manifest(int directory, const char *name) {
    char *manifest = sol_package_join_path(name, SOL_PACKAGE_MANIFEST);
    struct stat status;
    bool found = manifest != NULL
        && fstatat(directory, manifest, &status, AT_SYMLINK_NOFOLLOW) == 0;
    free(manifest);
    return found;
}

static bool sol_package_discover(
    int descriptor,
    const char *directory,
    const struct stat *expected,
    size_t depth,
    SolPathList *paths,
    bool *allocation_failed,
    char *error,
    size_t error_size
) {
    if (!sol_resource_charge_directory(depth)) {
        sol_package_error(error, error_size,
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
        sol_package_error(error, error_size,
            "directory changed after discovery: '%s'", directory);
        closedir(handle);
        return false;
    }
    bool complete = true;
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (!sol_resource_charge_directory(depth)) {
            sol_package_error(error, error_size,
                "package directory resource limit exceeded at '%s'", directory);
            complete = false;
            break;
        }
        char *path = sol_package_join_path(directory, entry->d_name);
        if (path == NULL) {
            *allocation_failed = true;
            sol_package_error(error, error_size, "out of memory while discovering '%s'", directory);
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
        if (S_ISDIR(status.st_mode) && sol_package_has_manifest(dirfd(handle), entry->d_name)) {
            free(path);
        } else if (S_ISDIR(status.st_mode)) {
            int child = openat(dirfd(handle), entry->d_name, sol_package_directory_flags());
            if (child < 0) {
                if (error != NULL && error_size != 0) {
                    snprintf(error, error_size, "cannot open directory '%s': %s",
                        path, strerror(errno));
                }
                free(path);
                complete = false;
                break;
            }
            complete = sol_package_discover(
                child, path, &status, depth + 1, paths, allocation_failed,
                error, error_size);
            free(path);
            if (!complete) break;
        } else if (S_ISREG(status.st_mode) && sol_package_is_source_path(path)) {
            bool duplicate = false;
            for (size_t index = 0; index < paths->count; ++index) {
                duplicate = paths->items[index].identity.device == (uintmax_t)status.st_dev
                    && paths->items[index].identity.inode == (uintmax_t)status.st_ino;
                if (duplicate) break;
            }
            if (duplicate) {
                sol_package_error(error, error_size,
                    "duplicate source file identity: '%s'", path);
                free(path);
                complete = false;
                break;
            }
            if (!sol_path_list_add(paths, path, &status)) {
                *allocation_failed = true;
                sol_package_error(error, error_size, "out of memory while discovering '%s'", directory);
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

static int sol_package_compare_paths(const void *left, const void *right) {
    const SolDiscoveredPath *left_path = left;
    const SolDiscoveredPath *right_path = right;
    return strcmp(left_path->path, right_path->path);
}

void sol_package_init(SolPackage *package) {
    memset(package, 0, sizeof(*package));
    sol_syntax_tree_init(&package->syntax);
}

void sol_package_free(SolPackage *package) {
    for (size_t index = 0;
        index < package->file_count + package->dependency_file_count;
        ++index) {
        sol_source_free(&package->files[index].source);
        free(package->files[index].path);
    }
    free(package->files);
    for (size_t index = 0; index < package->package_count; ++index) {
        SolPackageUnit *unit = &package->packages[index];
        for (size_t dependency = 0; dependency < unit->dependency_count; ++dependency) {
            free(unit->dependencies[dependency].name);
        }
        free(unit->dependencies);
        free(unit->directory);
        free(unit->qualifier);
    }
    free(package->packages);
    if (package->has_prelude) {
        sol_source_free(&package->prelude.source);
        free(package->prelude.path);
    }
    sol_syntax_tree_free(&package->syntax);
    sol_source_free(&package->source);
    free(package->path);
    memset(package, 0, sizeof(*package));
}

static SolSpan sol_relocate_span(SolSpan span, size_t base) {
    span.start += base;
    span.end += base;
    return span;
}

static SolSpan sol_relocate_optional_span(SolSpan span, size_t base) {
    return span.start == 0 && span.end == 0 ? span : sol_relocate_span(span, base);
}

static size_t sol_relocate_id(size_t id, size_t base) {
    return id == SOL_AST_NONE ? SOL_AST_NONE : id + base;
}

static bool sol_package_append_storage(
    void **target,
    size_t old_count,
    size_t *capacity,
    const void *source,
    size_t count,
    size_t element_size
) {
    size_t total;
    if (element_size == 0 || old_count > *capacity
        || !sol_package_add_size(old_count, count, &total)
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
        if (!sol_resource_charge_arena(grown_capacity - *capacity)) return false;
        void *grown = realloc(*target, grown_capacity * element_size);
        if (grown == NULL) return false;
        *target = grown;
        *capacity = grown_capacity;
    }
    memcpy((unsigned char *)*target + old_count * element_size, source, count * element_size);
    return true;
}

#define SOL_APPEND_ARENA(target, local, field, count_field, capacity_field) \
    (sol_package_append_storage( \
        (void **)&(target)->field, (target)->count_field, &(target)->capacity_field, (local)->field, \
        (local)->count_field, sizeof(*(target)->field) \
    ) && ((target)->count_field += (local)->count_field, true))

static SolArenaOffsets sol_package_offsets(const SolSyntaxTree *tree) {
    return (SolArenaOffsets){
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

static bool sol_package_append_tree(SolSyntaxTree *target, const SolSyntaxTree *local) {
    return SOL_APPEND_ARENA(target, local, imports, import_count, import_capacity)
        && SOL_APPEND_ARENA(target, local, items, item_count, item_capacity)
        && SOL_APPEND_ARENA(target, local, expressions, expression_count, expression_capacity)
        && SOL_APPEND_ARENA(target, local, statements, statement_count, statement_capacity)
        && SOL_APPEND_ARENA(target, local, loop_invariants, loop_invariant_count, loop_invariant_capacity)
        && SOL_APPEND_ARENA(target, local, arguments, argument_count, argument_capacity)
        && SOL_APPEND_ARENA(target, local, parameters, parameter_count, parameter_capacity)
        && SOL_APPEND_ARENA(target, local, types, type_count, type_capacity)
        && SOL_APPEND_ARENA(target, local, type_arguments, type_argument_count, type_argument_capacity)
        && SOL_APPEND_ARENA(target, local, type_parameters, type_parameter_count, type_parameter_capacity)
        && SOL_APPEND_ARENA(target, local, effect_parameters, effect_parameter_count, effect_parameter_capacity)
        && SOL_APPEND_ARENA(target, local, fields, field_count, field_capacity)
        && SOL_APPEND_ARENA(target, local, variants, variant_count, variant_capacity)
        && SOL_APPEND_ARENA(target, local, patterns, pattern_count, pattern_capacity)
        && SOL_APPEND_ARENA(target, local, pattern_bindings, pattern_binding_count, pattern_binding_capacity)
        && SOL_APPEND_ARENA(target, local, match_arms, match_arm_count, match_arm_capacity)
        && SOL_APPEND_ARENA(target, local, effects, effect_count, effect_capacity)
        && SOL_APPEND_ARENA(target, local, capability_members, capability_member_count, capability_member_capacity)
        && SOL_APPEND_ARENA(target, local, trait_methods, trait_method_count, trait_method_capacity)
        && SOL_APPEND_ARENA(target, local, contract_clauses, contract_clause_count, contract_clause_capacity)
        && SOL_APPEND_ARENA(target, local, contract_conditions, contract_condition_count, contract_condition_capacity);
}

static void sol_package_relocate_items(
    SolSyntaxTree *tree, const SolSyntaxTree *local, SolArenaOffsets offsets, size_t base
) {
    for (size_t index = offsets.imports; index < tree->import_count; ++index) {
        SolImport *import = &tree->imports[index];
        import->module = sol_relocate_span(import->module, base);
        import->name = sol_relocate_span(import->name, base);
        import->group = sol_relocate_span(import->group, base);
    }
    for (size_t index = offsets.items; index < tree->item_count; ++index) {
        SolSyntaxItem *item = &tree->items[index];
        item->name = sol_relocate_span(item->name, base);
        item->span = sol_relocate_span(item->span, base);
        item->stable_identity = sol_relocate_optional_span(item->stable_identity, base);
        item->intrinsic = sol_relocate_optional_span(item->intrinsic, base);
        item->body = sol_relocate_id(item->body, offsets.expressions);
        item->first_parameter = sol_relocate_id(item->first_parameter, offsets.parameters);
        item->return_type = sol_relocate_optional_span(item->return_type, base);
        item->return_type_id = sol_relocate_id(item->return_type_id, offsets.types);
        item->representation_type = sol_relocate_id(
            item->representation_type, offsets.types
        );
        item->first_field = sol_relocate_id(item->first_field, offsets.fields);
        item->first_variant = sol_relocate_id(item->first_variant, offsets.variants);
        item->first_effect = sol_relocate_id(item->first_effect, offsets.effects);
        item->first_contract = sol_relocate_id(item->first_contract, offsets.contract_clauses);
        item->first_member = sol_relocate_id(item->first_member, offsets.capability_members);
        item->result_authority_parameter = sol_relocate_id(
            item->result_authority_parameter, offsets.parameters
        );
        item->capability_source = sol_relocate_id(item->capability_source, offsets.parameters);
        item->first_type_parameter = sol_relocate_id(
            item->first_type_parameter, offsets.type_parameters
        );
        item->first_effect_parameter = sol_relocate_id(
            item->first_effect_parameter, offsets.effect_parameters
        );
        item->trait_name = sol_relocate_optional_span(item->trait_name, base);
        item->implementation_type = sol_relocate_id(item->implementation_type, offsets.types);
        item->first_trait_method = sol_relocate_id(item->first_trait_method, offsets.trait_methods);
    }
    (void)local;
}

static void sol_package_relocate_expressions(
    SolSyntaxTree *tree, SolArenaOffsets offsets, size_t base
) {
    for (size_t index = offsets.expressions; index < tree->expression_count; ++index) {
        SolExpr *expression = &tree->expressions[index];
        expression->span = sol_relocate_span(expression->span, base);
        switch (expression->kind) {
            case SOL_EXPR_PATH:
                expression->as.name = sol_relocate_span(expression->as.name, base);
                break;
            case SOL_EXPR_UNARY:
                expression->as.unary.operand = sol_relocate_id(
                    expression->as.unary.operand, offsets.expressions
                );
                break;
            case SOL_EXPR_BINARY:
                expression->as.binary.left = sol_relocate_id(
                    expression->as.binary.left, offsets.expressions
                );
                expression->as.binary.right = sol_relocate_id(
                    expression->as.binary.right, offsets.expressions
                );
                break;
            case SOL_EXPR_CALL:
                expression->as.call.callee = sol_relocate_id(
                    expression->as.call.callee, offsets.expressions
                );
                expression->as.call.first_argument = sol_relocate_id(
                    expression->as.call.first_argument, offsets.arguments
                );
                break;
            case SOL_EXPR_TUPLE:
                expression->as.tuple.first_element = sol_relocate_id(
                    expression->as.tuple.first_element, offsets.arguments
                );
                break;
            case SOL_EXPR_TYPE_APPLICATION:
                expression->as.type_application.base = sol_relocate_id(
                    expression->as.type_application.base, offsets.expressions
                );
                expression->as.type_application.first_argument = sol_relocate_id(
                    expression->as.type_application.first_argument, offsets.type_arguments
                );
                break;
            case SOL_EXPR_FIELD:
                expression->as.field.base = sol_relocate_id(
                    expression->as.field.base, offsets.expressions
                );
                expression->as.field.name = sol_relocate_span(expression->as.field.name, base);
                break;
            case SOL_EXPR_RECORD:
                expression->as.record.type = sol_relocate_id(
                    expression->as.record.type, offsets.expressions
                );
                expression->as.record.first_field = sol_relocate_id(
                    expression->as.record.first_field, offsets.arguments
                );
                break;
            case SOL_EXPR_RECORD_UPDATE:
                expression->as.record_update.base = sol_relocate_id(
                    expression->as.record_update.base, offsets.expressions
                );
                expression->as.record_update.first_field = sol_relocate_id(
                    expression->as.record_update.first_field, offsets.arguments
                );
                break;
            case SOL_EXPR_IF:
                expression->as.if_expr.condition = sol_relocate_id(
                    expression->as.if_expr.condition, offsets.expressions
                );
                expression->as.if_expr.then_branch = sol_relocate_id(
                    expression->as.if_expr.then_branch, offsets.expressions
                );
                expression->as.if_expr.else_branch = sol_relocate_id(
                    expression->as.if_expr.else_branch, offsets.expressions
                );
                break;
            case SOL_EXPR_MATCH:
                expression->as.match_expr.scrutinee = sol_relocate_id(
                    expression->as.match_expr.scrutinee, offsets.expressions
                );
                expression->as.match_expr.first_arm = sol_relocate_id(
                    expression->as.match_expr.first_arm, offsets.match_arms
                );
                break;
            case SOL_EXPR_BLOCK:
                expression->as.block.first_statement = sol_relocate_id(
                    expression->as.block.first_statement, offsets.statements
                );
                break;
            case SOL_EXPR_TRY:
                expression->as.try_expr.call = sol_relocate_id(
                    expression->as.try_expr.call, offsets.expressions
                );
                expression->as.try_expr.first_arm = sol_relocate_id(
                    expression->as.try_expr.first_arm, offsets.match_arms
                );
                break;
            case SOL_EXPR_OLD:
                expression->as.old_expression = sol_relocate_id(
                    expression->as.old_expression, offsets.expressions
                );
                break;
            case SOL_EXPR_COLLECTION:
                expression->as.collection.first_element = sol_relocate_id(
                    expression->as.collection.first_element, offsets.arguments
                );
                break;
            case SOL_EXPR_ITERATION:
                expression->as.iteration.pattern = sol_relocate_id(
                    expression->as.iteration.pattern, offsets.patterns
                );
                expression->as.iteration.source = sol_relocate_id(
                    expression->as.iteration.source, offsets.expressions
                );
                expression->as.iteration.range_end = sol_relocate_id(
                    expression->as.iteration.range_end, offsets.expressions
                );
                expression->as.iteration.body = sol_relocate_id(
                    expression->as.iteration.body, offsets.expressions
                );
                break;
            default:
                break;
        }
    }
}

static size_t sol_package_effect_owner_offset(SolEffectOwnerKind kind, SolArenaOffsets offsets) {
    switch (kind) {
        case SOL_EFFECT_OWNER_ITEM: return offsets.items;
        case SOL_EFFECT_OWNER_CAPABILITY_MEMBER: return offsets.capability_members;
        case SOL_EFFECT_OWNER_TRAIT_METHOD: return offsets.trait_methods;
        case SOL_EFFECT_OWNER_TYPE: return offsets.types;
    }
    return 0;
}

static size_t sol_package_contract_owner_offset(
    SolContractOwnerKind kind, SolArenaOffsets offsets
) {
    switch (kind) {
        case SOL_CONTRACT_OWNER_ITEM:
        case SOL_CONTRACT_OWNER_TYPE:
            return offsets.items;
        case SOL_CONTRACT_OWNER_CAPABILITY_MEMBER:
            return offsets.capability_members;
        case SOL_CONTRACT_OWNER_TRAIT_METHOD:
            return offsets.trait_methods;
    }
    return 0;
}

static void sol_package_relocate_arenas(SolSyntaxTree *tree, SolArenaOffsets o, size_t base) {
    for (size_t i = o.arguments; i < tree->argument_count; ++i) {
        tree->arguments[i].name = sol_relocate_optional_span(tree->arguments[i].name, base);
        tree->arguments[i].value = sol_relocate_id(tree->arguments[i].value, o.expressions);
        tree->arguments[i].next = sol_relocate_id(tree->arguments[i].next, o.arguments);
    }
    for (size_t i = o.statements; i < tree->statement_count; ++i) {
        SolStatement *entry = &tree->statements[i];
        entry->span = sol_relocate_span(entry->span, base);
        entry->next = sol_relocate_id(entry->next, o.statements);
        if (entry->kind == SOL_STATEMENT_LET || entry->kind == SOL_STATEMENT_VAR) {
            entry->as.let_statement.name = sol_relocate_span(
                entry->as.let_statement.name, base);
            entry->as.let_statement.value = sol_relocate_id(
                entry->as.let_statement.value, o.expressions
            );
            entry->as.let_statement.type_id = sol_relocate_id(
                entry->as.let_statement.type_id, o.types);
        } else if (entry->kind == SOL_STATEMENT_ASSIGNMENT) {
            entry->as.assignment.target = sol_relocate_id(
                entry->as.assignment.target, o.expressions);
            entry->as.assignment.value = sol_relocate_id(
                entry->as.assignment.value, o.expressions);
        } else if (entry->kind == SOL_STATEMENT_LOOP
            || entry->kind == SOL_STATEMENT_WHILE) {
            entry->as.loop_statement.condition = sol_relocate_id(
                entry->as.loop_statement.condition, o.expressions);
            entry->as.loop_statement.first_invariant = sol_relocate_id(
                entry->as.loop_statement.first_invariant, o.loop_invariants);
            entry->as.loop_statement.invariant_span = sol_relocate_optional_span(
                entry->as.loop_statement.invariant_span, base);
            entry->as.loop_statement.decreases = sol_relocate_id(
                entry->as.loop_statement.decreases, o.expressions);
            entry->as.loop_statement.decreases_span = sol_relocate_optional_span(
                entry->as.loop_statement.decreases_span, base);
            entry->as.loop_statement.body = sol_relocate_id(
                entry->as.loop_statement.body, o.expressions);
        } else if (entry->kind == SOL_STATEMENT_BREAK
            || entry->kind == SOL_STATEMENT_CONTINUE
            || entry->kind == SOL_STATEMENT_UNREACHABLE) {
            /* Payloadless exits have no arena references to relocate. */
        } else if (entry->kind == SOL_STATEMENT_PANIC) {
            entry->as.panic_statement.message = sol_relocate_id(
                entry->as.panic_statement.message, o.expressions);
        } else if (entry->kind == SOL_STATEMENT_FAIL) {
            entry->as.fail_statement.error = sol_relocate_id(
                entry->as.fail_statement.error, o.expressions);
        } else if (entry->kind == SOL_STATEMENT_REQUIRE) {
            entry->as.require_statement.condition = sol_relocate_id(
                entry->as.require_statement.condition, o.expressions);
            entry->as.require_statement.fallback_block = sol_relocate_id(
                entry->as.require_statement.fallback_block, o.expressions);
        } else {
            entry->as.expression = sol_relocate_id(entry->as.expression, o.expressions);
        }
    }
    for (size_t i = o.loop_invariants; i < tree->loop_invariant_count; ++i) {
        tree->loop_invariants[i].expression = sol_relocate_id(
            tree->loop_invariants[i].expression, o.expressions);
        tree->loop_invariants[i].span = sol_relocate_span(
            tree->loop_invariants[i].span, base);
        tree->loop_invariants[i].next = sol_relocate_id(
            tree->loop_invariants[i].next, o.loop_invariants);
    }
    for (size_t i = o.parameters; i < tree->parameter_count; ++i) {
        tree->parameters[i].name = sol_relocate_span(tree->parameters[i].name, base);
        tree->parameters[i].type = sol_relocate_span(tree->parameters[i].type, base);
        tree->parameters[i].type_id = sol_relocate_id(tree->parameters[i].type_id, o.types);
        tree->parameters[i].next = sol_relocate_id(tree->parameters[i].next, o.parameters);
    }
    for (size_t i = o.types; i < tree->type_count; ++i) {
        tree->types[i].span = sol_relocate_span(tree->types[i].span, base);
        tree->types[i].name = sol_relocate_optional_span(tree->types[i].name, base);
        tree->types[i].first_argument = sol_relocate_id(
            tree->types[i].first_argument, o.type_arguments
        );
        tree->types[i].return_type = sol_relocate_id(tree->types[i].return_type, o.types);
        tree->types[i].first_effect = sol_relocate_id(tree->types[i].first_effect, o.effects);
        tree->types[i].effect_tail = sol_relocate_optional_span(
            tree->types[i].effect_tail, base
        );
        tree->types[i].owner_item += o.items;
    }
    for (size_t i = o.type_arguments; i < tree->type_argument_count; ++i) {
        tree->type_arguments[i].type = sol_relocate_id(tree->type_arguments[i].type, o.types);
        tree->type_arguments[i].next = sol_relocate_id(
            tree->type_arguments[i].next, o.type_arguments
        );
    }
    for (size_t i = o.type_parameters; i < tree->type_parameter_count; ++i) {
        tree->type_parameters[i].name = sol_relocate_span(tree->type_parameters[i].name, base);
        tree->type_parameters[i].bound = sol_relocate_optional_span(
            tree->type_parameters[i].bound, base
        );
        tree->type_parameters[i].next = sol_relocate_id(
            tree->type_parameters[i].next, o.type_parameters
        );
        tree->type_parameters[i].owner_item += o.items;
    }
    for (size_t i = o.effect_parameters; i < tree->effect_parameter_count; ++i) {
        tree->effect_parameters[i].name = sol_relocate_span(
            tree->effect_parameters[i].name, base
        );
        tree->effect_parameters[i].next = sol_relocate_id(
            tree->effect_parameters[i].next, o.effect_parameters
        );
        tree->effect_parameters[i].owner_item += o.items;
    }
    for (size_t i = o.fields; i < tree->field_count; ++i) {
        tree->fields[i].name = sol_relocate_span(tree->fields[i].name, base);
        tree->fields[i].span = sol_relocate_span(tree->fields[i].span, base);
        tree->fields[i].type = sol_relocate_id(tree->fields[i].type, o.types);
        tree->fields[i].next = sol_relocate_id(tree->fields[i].next, o.fields);
    }
    for (size_t i = o.variants; i < tree->variant_count; ++i) {
        tree->variants[i].name = sol_relocate_span(tree->variants[i].name, base);
        tree->variants[i].span = sol_relocate_span(tree->variants[i].span, base);
        tree->variants[i].first_field = sol_relocate_id(tree->variants[i].first_field, o.fields);
        tree->variants[i].next = sol_relocate_id(tree->variants[i].next, o.variants);
        tree->variants[i].owner_item += o.items;
    }
    for (size_t i = o.patterns; i < tree->pattern_count; ++i) {
        tree->patterns[i].span = sol_relocate_span(tree->patterns[i].span, base);
        tree->patterns[i].name = sol_relocate_optional_span(tree->patterns[i].name, base);
        tree->patterns[i].first_binding = sol_relocate_id(
            tree->patterns[i].first_binding, o.pattern_bindings
        );
        if (tree->patterns[i].has_type) {
            tree->patterns[i].type_id = sol_relocate_id(tree->patterns[i].type_id, o.types);
        }
    }
    for (size_t i = o.pattern_bindings; i < tree->pattern_binding_count; ++i) {
        tree->pattern_bindings[i].pattern = sol_relocate_id(
            tree->pattern_bindings[i].pattern, o.patterns
        );
        tree->pattern_bindings[i].field = sol_relocate_optional_span(
            tree->pattern_bindings[i].field, base
        );
        tree->pattern_bindings[i].next = sol_relocate_id(
            tree->pattern_bindings[i].next, o.pattern_bindings
        );
    }
    for (size_t i = o.match_arms; i < tree->match_arm_count; ++i) {
        tree->match_arms[i].pattern = sol_relocate_id(tree->match_arms[i].pattern, o.patterns);
        tree->match_arms[i].guard = sol_relocate_id(
            tree->match_arms[i].guard, o.expressions
        );
        tree->match_arms[i].value = sol_relocate_id(tree->match_arms[i].value, o.expressions);
        tree->match_arms[i].span = sol_relocate_span(tree->match_arms[i].span, base);
        tree->match_arms[i].next = sol_relocate_id(tree->match_arms[i].next, o.match_arms);
    }
    for (size_t i = o.effects; i < tree->effect_count; ++i) {
        tree->effects[i].name = sol_relocate_span(tree->effects[i].name, base);
        tree->effects[i].argument = sol_relocate_optional_span(
            tree->effects[i].argument, base
        );
        tree->effects[i].span = sol_relocate_span(tree->effects[i].span, base);
        tree->effects[i].next = sol_relocate_id(tree->effects[i].next, o.effects);
        if (tree->effects[i].is_fails) {
            tree->effects[i].error_type = sol_relocate_id(
                tree->effects[i].error_type, o.types);
        }
        tree->effects[i].owner += sol_package_effect_owner_offset(tree->effects[i].owner_kind, o);
    }
    for (size_t i = o.contract_clauses; i < tree->contract_clause_count; ++i) {
        tree->contract_clauses[i].span = sol_relocate_span(tree->contract_clauses[i].span, base);
        tree->contract_clauses[i].first_condition = sol_relocate_id(
            tree->contract_clauses[i].first_condition, o.contract_conditions
        );
        tree->contract_clauses[i].next = sol_relocate_id(
            tree->contract_clauses[i].next, o.contract_clauses
        );
        tree->contract_clauses[i].owner += sol_package_contract_owner_offset(
            tree->contract_clauses[i].owner_kind, o
        );
    }
    for (size_t i = o.contract_conditions; i < tree->contract_condition_count; ++i) {
        tree->contract_conditions[i].span = sol_relocate_span(
            tree->contract_conditions[i].span, base
        );
        tree->contract_conditions[i].expression = sol_relocate_id(
            tree->contract_conditions[i].expression, o.expressions
        );
        tree->contract_conditions[i].pattern = sol_relocate_id(
            tree->contract_conditions[i].pattern, o.patterns
        );
        tree->contract_conditions[i].error = sol_relocate_id(
            tree->contract_conditions[i].error, o.expressions
        );
        tree->contract_conditions[i].next = sol_relocate_id(
            tree->contract_conditions[i].next, o.contract_conditions
        );
        tree->contract_conditions[i].owner_clause = sol_relocate_id(
            tree->contract_conditions[i].owner_clause, o.contract_clauses
        );
    }
}

static void sol_package_relocate_members(SolSyntaxTree *tree, SolArenaOffsets o, size_t base) {
    for (size_t i = o.capability_members; i < tree->capability_member_count; ++i) {
        SolCapabilityMember *entry = &tree->capability_members[i];
        entry->name = sol_relocate_span(entry->name, base);
        entry->span = sol_relocate_span(entry->span, base);
        entry->first_parameter = sol_relocate_id(entry->first_parameter, o.parameters);
        entry->return_type = sol_relocate_optional_span(entry->return_type, base);
        entry->return_type_id = sol_relocate_id(entry->return_type_id, o.types);
        entry->first_effect = sol_relocate_id(entry->first_effect, o.effects);
        entry->first_contract = sol_relocate_id(entry->first_contract, o.contract_clauses);
        entry->body = sol_relocate_id(entry->body, o.expressions);
        entry->next = sol_relocate_id(entry->next, o.capability_members);
        entry->owner_item += o.items;
    }
    for (size_t i = o.trait_methods; i < tree->trait_method_count; ++i) {
        SolTraitMethod *entry = &tree->trait_methods[i];
        entry->name = sol_relocate_span(entry->name, base);
        entry->span = sol_relocate_span(entry->span, base);
        entry->first_parameter = sol_relocate_id(entry->first_parameter, o.parameters);
        entry->return_type = sol_relocate_optional_span(entry->return_type, base);
        entry->return_type_id = sol_relocate_id(entry->return_type_id, o.types);
        entry->first_effect = sol_relocate_id(entry->first_effect, o.effects);
        entry->first_contract = sol_relocate_id(entry->first_contract, o.contract_clauses);
        entry->body = sol_relocate_id(entry->body, o.expressions);
        entry->next = sol_relocate_id(entry->next, o.trait_methods);
        entry->owner_item += o.items;
    }
}

static bool sol_package_parse_file(
    SolPackage *package,
    SolPackageFile *file,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    SolTokens tokens;
    SolSyntaxTree local;
    sol_tokens_init(&tokens);
    sol_syntax_tree_init(&local);
    /* The file's diagnostics go straight into the package's list, so each is
       charged against the diagnostic limit once and those reported before a
       limit stopped parsing are kept; their spans are made package-relative. */
    size_t first_diagnostic = diagnostics->count;
    bool complete = sol_lex(&file->source, &tokens, diagnostics);
    if (complete) complete = sol_parse(&file->source, &tokens, &local, diagnostics);
    for (size_t index = first_diagnostic; index < diagnostics->count; ++index) {
        diagnostics->items[index].span = sol_relocate_span(
            diagnostics->items[index].span, file->aggregate_start);
    }
    SolArenaOffsets offsets = sol_package_offsets(&package->syntax);
    file->module_name = sol_relocate_span(local.module_name, file->aggregate_start);
    file->import_start = offsets.imports;
    file->import_count = local.import_count;
    file->item_start = offsets.items;
    file->item_count = local.item_count;
    if (complete) complete = sol_package_append_tree(&package->syntax, &local);
    if (complete) {
        sol_package_relocate_items(&package->syntax, &local, offsets, file->aggregate_start);
        sol_package_relocate_expressions(&package->syntax, offsets, file->aggregate_start);
        sol_package_relocate_arenas(&package->syntax, offsets, file->aggregate_start);
        sol_package_relocate_members(&package->syntax, offsets, file->aggregate_start);
    }
    if (!complete) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size,
            "out of memory while parsing '%s'", file->path);
    }
    sol_syntax_tree_free(&local);
    sol_tokens_free(&tokens);
    return complete;
}

/* Aggregates the package's loaded file sources, then parses every file. */
static bool sol_package_aggregate(
    SolPackage *package,
    const char *root,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    size_t aggregate_length = 0;
    size_t total = package->file_count + package->dependency_file_count;
    for (size_t index = 0; index < total; ++index) {
        SolPackageFile *file = &package->files[index];
        if (memchr(file->source.text, '\0', file->source.length) != NULL) {
            sol_package_error(error, error_size, "source contains an embedded NUL byte: '%s'", file->path);
            return false;
        }
        file->aggregate_start = aggregate_length;
        if (!sol_package_add_size(aggregate_length, file->source.length, &aggregate_length)) {
            sol_package_error(error, error_size, "package source is too large at '%s'", file->path);
            return false;
        }
        file->aggregate_end = aggregate_length;
        if (index + 1 < total
            && !sol_package_add_size(aggregate_length, 1, &aggregate_length)) {
            sol_package_error(error, error_size, "package source is too large at '%s'", file->path);
            return false;
        }
    }
    /* The prelude follows the last file, after the same one-byte separator. */
    bool with_prelude = package->file_count != 0;
    if (with_prelude) {
        package->prelude.path = sol_package_copy_string(SOL_PRELUDE_PATH);
        if (package->prelude.path == NULL || !sol_source_from_text(
                &package->prelude.source, package->prelude.path, sol_prelude_source)) {
            free(package->prelude.path);
            memset(&package->prelude, 0, sizeof(package->prelude));
            diagnostics->allocation_failed = true;
            sol_package_error(error, error_size, "out of memory while aggregating '%s'", root);
            return false;
        }
        package->has_prelude = true;
        if (!sol_package_add_size(aggregate_length, 1, &aggregate_length)) {
            sol_package_error(error, error_size, "package source is too large at '%s'", root);
            return false;
        }
        package->prelude.aggregate_start = aggregate_length;
        if (!sol_package_add_size(aggregate_length, package->prelude.source.length,
                &aggregate_length)) {
            sol_package_error(error, error_size, "package source is too large at '%s'", root);
            return false;
        }
        package->prelude.aggregate_end = aggregate_length;
    }
    if (aggregate_length == SIZE_MAX) {
        sol_package_error(error, error_size, "package source is too large at '%s'", root);
        return false;
    }
    char *text = malloc(aggregate_length + 1);
    if (text == NULL) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size, "out of memory while aggregating '%s'", root);
        return false;
    }
    size_t cursor = 0;
    for (size_t index = 0; index < total; ++index) {
        const SolSource *source = &package->files[index].source;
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
    bool complete = sol_source_from_text(&package->source, package->path, text);
    free(text);
    if (!complete) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size, "out of memory while indexing '%s'", root);
        return false;
    }
    if (package->file_count == 0) {
        bool diagnosed = sol_diagnostics_add(
            diagnostics,
            "SOL-PACKAGE-001",
            SOL_SEVERITY_ERROR,
            (SolSpan){0},
            "package contains no .sol source files"
        );
        if (!diagnosed) {
            sol_package_error(error, error_size, "out of memory while diagnosing '%s'", root);
        }
        return diagnosed;
    }
    for (size_t index = 0; index < total; ++index) {
        if (!sol_package_parse_file(
            package, &package->files[index], diagnostics, error, error_size
        )) return false;
    }
    if (!sol_package_parse_file(
        package, &package->prelude, diagnostics, error, error_size
    )) return false;
    package->syntax.prelude_item_count = package->prelude.item_count;
    package->syntax.prelude_module_name = package->prelude.module_name;
    package->syntax.module_name = package->files[0].module_name;
    if (!sol_diagnostics_has_errors(diagnostics)
        && !sol_syntax_contracts_validate(&package->source, &package->syntax)) {
        if (!sol_diagnostics_add(
            diagnostics,
            "SOL-INTERNAL-002",
            SOL_SEVERITY_ERROR,
            (SolSpan){0},
            "aggregated syntax tree failed structural validation"
        )) {
            sol_package_error(error, error_size, "out of memory while validating '%s'", root);
            return false;
        }
    }
    return true;
}

/*
 * Loads the sources of paths, in order, after the files already loaded. The
 * root package's files come first, so they stay contiguous.
 */
static bool sol_package_append_sources(
    SolPackage *package,
    SolPathList *paths,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    size_t loaded = package->file_count + package->dependency_file_count;
    if (paths->count > SIZE_MAX / sizeof(*package->files) - loaded) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size, "out of memory while loading '%s'", package->path);
        return false;
    }
    size_t needed = loaded + paths->count;
    if (needed > package->file_capacity) {
        SolPackageFile *files = realloc(package->files, needed * sizeof(*files));
        if (files == NULL) {
            diagnostics->allocation_failed = true;
            sol_package_error(error, error_size, "out of memory while loading '%s'",
                package->path);
            return false;
        }
        memset(files + loaded, 0, (needed - loaded) * sizeof(*files));
        package->files = files;
        package->file_capacity = needed;
    }
    for (size_t index = 0; index < paths->count; ++index) {
        SolPackageFile *file = &package->files[loaded + index];
        file->path = paths->items[index].path;
        file->package = paths->items[index].package;
        paths->items[index].path = NULL;
        if (file->package == 0) ++package->file_count;
        else ++package->dependency_file_count;
        SolSourceLoadOutcome source_outcome = sol_source_load_expected(
            &file->source, file->path, &paths->items[index].identity,
            error, error_size);
        if (source_outcome != SOL_SOURCE_LOAD_SUCCEEDED) {
            if (source_outcome == SOL_SOURCE_LOAD_RESOURCE_FAILED) {
                diagnostics->allocation_failed = true;
            }
            return false;
        }
    }
    return true;
}

/* The path of to relative to from, both absolute and without symbolic links. */
static char *sol_package_relative_path(const char *from, const char *to) {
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
static char *sol_package_dependency_path(const char *directory, const char *relative) {
    char *joined = relative[0] == '/' ? sol_package_copy_string(relative)
        : sol_package_join_path(directory, relative);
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
    SolPackage *package;
    SolPathList *paths;
    bool allocation_failed;
    char *error;
    size_t error_size;
} SolDependencyLoader;

/* A manifest's lines: `dependency name = "path"`, or blank. */
typedef struct {
    const char *name;
    size_t name_length;
    const char *path;
    size_t path_length;
} SolManifestLine;

static const char *sol_manifest_skip_blanks(const char *cursor, const char *end) {
    while (cursor < end && (*cursor == ' ' || *cursor == '\t')) ++cursor;
    return cursor;
}

/* Parses one line; false when it is malformed. A blank line has no name. */
static bool sol_manifest_parse_line(const char *line, const char *end, SolManifestLine *parsed) {
    *parsed = (SolManifestLine){0};
    if (end > line && end[-1] == '\r') --end;
    const char *cursor = sol_manifest_skip_blanks(line, end);
    if (cursor == end) return true;
    static const char keyword[] = "dependency";
    size_t keyword_length = sizeof(keyword) - 1;
    if ((size_t)(end - cursor) <= keyword_length
        || memcmp(cursor, keyword, keyword_length) != 0
        || (cursor[keyword_length] != ' ' && cursor[keyword_length] != '\t')) return false;
    cursor = sol_manifest_skip_blanks(cursor + keyword_length, end);
    parsed->name = cursor;
    while (cursor < end && (*cursor == '_' || (*cursor >= 'a' && *cursor <= 'z')
            || (*cursor >= 'A' && *cursor <= 'Z')
            || (cursor != parsed->name && *cursor >= '0' && *cursor <= '9'))) ++cursor;
    parsed->name_length = (size_t)(cursor - parsed->name);
    cursor = sol_manifest_skip_blanks(cursor, end);
    if (parsed->name_length == 0 || cursor == end || *cursor != '=') return false;
    cursor = sol_manifest_skip_blanks(cursor + 1, end);
    if (cursor == end || *cursor != '"') return false;
    parsed->path = ++cursor;
    while (cursor < end && *cursor != '"') ++cursor;
    parsed->path_length = (size_t)(cursor - parsed->path);
    if (cursor == end || parsed->path_length == 0
        || memchr(parsed->path, '\0', parsed->path_length) != NULL) return false;
    return sol_manifest_skip_blanks(cursor + 1, end) == end;
}

/* Reads a whole manifest; NULL with *missing set when there is none. */
static char *sol_manifest_read(const char *path, size_t *length, bool *missing) {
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

static size_t sol_package_add_unit(
    SolDependencyLoader *loader,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
);

/* Loads the packages the manifest of unit, in directory, depends on. */
static bool sol_package_load_manifest(
    SolDependencyLoader *loader,
    size_t unit,
    const char *directory
) {
    char *manifest = sol_package_join_path(directory, SOL_PACKAGE_MANIFEST);
    if (manifest == NULL) {
        loader->allocation_failed = true;
        sol_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", directory);
        return false;
    }
    size_t length = 0;
    bool missing = false;
    char *text = sol_manifest_read(manifest, &length, &missing);
    if (text == NULL) {
        if (!missing && loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size, "cannot read '%s'", manifest);
        }
        free(manifest);
        return missing;
    }
    bool complete = true;
    size_t number = 0;
    for (const char *line = text; complete && line < text + length; ) {
        const char *end = memchr(line, '\n', (size_t)(text + length - line));
        if (end == NULL) end = text + length;
        ++number;
        SolManifestLine parsed;
        if (!sol_manifest_parse_line(line, end, &parsed)) {
            if (loader->error != NULL && loader->error_size != 0) {
                snprintf(loader->error, loader->error_size,
                    "%s:%zu: expected 'dependency NAME = \"PATH\"'", manifest, number);
            }
            complete = false;
            break;
        }
        line = end + 1;
        if (parsed.name == NULL) continue;
        char *name = malloc(parsed.name_length + 1);
        char *relative = malloc(parsed.path_length + 1);
        char *target = NULL;
        if (name != NULL && relative != NULL) {
            memcpy(name, parsed.name, parsed.name_length);
            name[parsed.name_length] = '\0';
            memcpy(relative, parsed.path, parsed.path_length);
            relative[parsed.path_length] = '\0';
            target = sol_package_dependency_path(directory, relative);
        }
        SolPackageUnit *owner = &loader->package->packages[unit];
        bool duplicate = false;
        for (size_t index = 0; name != NULL && index < owner->dependency_count; ++index) {
            duplicate = duplicate || strcmp(owner->dependencies[index].name, name) == 0;
        }
        SolPackageDependency *grown = NULL;
        if (target == NULL) {
            loader->allocation_failed = true;
            sol_package_error(loader->error, loader->error_size,
                "out of memory while loading '%s'", manifest);
            complete = false;
        } else if (duplicate) {
            if (loader->error != NULL && loader->error_size != 0) {
                snprintf(loader->error, loader->error_size,
                    "%s:%zu: dependency '%s' is declared twice", manifest, number, name);
            }
            complete = false;
        } else {
            size_t target_unit = sol_package_add_unit(loader, target, manifest, number, name);
            owner = &loader->package->packages[unit];
            if (target_unit == SIZE_MAX) {
                complete = false;
            } else if (owner->dependency_count < SIZE_MAX / sizeof(*grown) - 1) {
                grown = realloc(owner->dependencies,
                    (owner->dependency_count + 1) * sizeof(*grown));
            }
            if (complete && grown == NULL) {
                loader->allocation_failed = true;
                sol_package_error(loader->error, loader->error_size,
                    "out of memory while loading '%s'", manifest);
                complete = false;
            } else if (complete) {
                owner->dependencies = grown;
                owner->dependencies[owner->dependency_count++] = (SolPackageDependency){
                    .name = name, .package = target_unit,
                };
                name = NULL;
            }
        }
        free(name);
        free(relative);
        free(target);
    }
    free(text);
    free(manifest);
    return complete;
}

/* Finds the source files of a dependency in directory, in path order. */
static bool sol_package_discover_unit(
    SolDependencyLoader *loader,
    size_t unit,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
) {
    struct stat status;
    int descriptor = -1;
    if (lstat(directory, &status) == 0 && S_ISDIR(status.st_mode)) {
        descriptor = open(directory, sol_package_directory_flags());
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
    if (!sol_package_discover(descriptor, directory, &status, 1, loader->paths,
            &loader->allocation_failed, loader->error, loader->error_size)) {
        return false;
    }
    if (loader->paths->count == first) {
        if (loader->error != NULL && loader->error_size != 0) {
            snprintf(loader->error, loader->error_size,
                "%s:%zu: dependency '%s' at '%s' contains no .sol source files",
                manifest, line, name, directory);
        }
        return false;
    }
    qsort(loader->paths->items + first, loader->paths->count - first,
        sizeof(*loader->paths->items), sol_package_compare_paths);
    for (size_t index = first; index < loader->paths->count; ++index) {
        loader->paths->items[index].package = unit;
    }
    return true;
}

/*
 * Adds the package in directory, unless it is already part of the build, and
 * everything it depends on; its index, or SIZE_MAX after an error. manifest,
 * line and name say where it was named, and are NULL for the root package.
 */
static size_t sol_package_add_unit(
    SolDependencyLoader *loader,
    const char *directory,
    const char *manifest,
    size_t line,
    const char *name
) {
    SolPackage *package = loader->package;
    char *canonical = realpath(directory, NULL);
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
    SolPackageUnit *grown = package->package_count < SIZE_MAX / sizeof(*grown) - 1
        ? realloc(package->packages, (package->package_count + 1) * sizeof(*grown))
        : NULL;
    if (grown == NULL) {
        free(canonical);
        loader->allocation_failed = true;
        sol_package_error(loader->error, loader->error_size,
            "out of memory while loading '%s'", directory);
        return SIZE_MAX;
    }
    package->packages = grown;
    size_t unit = package->package_count++;
    package->packages[unit] = (SolPackageUnit){.directory = canonical, .loading = true};
    if (unit != 0) {
        package->packages[unit].qualifier
            = sol_package_relative_path(package->packages[0].directory, canonical);
        if (package->packages[unit].qualifier == NULL) {
            loader->allocation_failed = true;
            sol_package_error(loader->error, loader->error_size,
                "out of memory while loading '%s'", directory);
            return SIZE_MAX;
        }
        if (!sol_package_discover_unit(loader, unit, directory, manifest, line, name)) {
            return SIZE_MAX;
        }
    }
    if (!sol_package_load_manifest(loader, unit, directory)) return SIZE_MAX;
    package->packages[unit].loading = false;
    return unit;
}

/*
 * Reads the manifest of the directory package at root and adds the files of
 * every package it depends on to paths. A root that is not a directory on
 * disk, as for in-memory sources, has no manifest.
 */
static bool sol_package_load_dependencies(
    SolPackage *package,
    const char *root,
    SolPathList *paths,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    if (!package->is_directory) return true;
    struct stat status;
    if (stat(root, &status) != 0 || !S_ISDIR(status.st_mode)) return true;
    SolDependencyLoader loader = {
        .package = package,
        .paths = paths,
        .error = error,
        .error_size = error_size,
    };
    bool complete = sol_package_add_unit(&loader, root, NULL, 0, NULL) != SIZE_MAX;
    if (loader.allocation_failed) diagnostics->allocation_failed = true;
    return complete;
}

static bool sol_package_load_paths(
    SolPackage *package,
    const char *root,
    SolPathList *paths,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    package->path = sol_package_copy_string(root);
    if (package->path == NULL) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size, "out of memory while loading '%s'", root);
        return false;
    }
    return sol_package_append_sources(package, paths, diagnostics, error, error_size)
        && sol_package_aggregate(package, root, diagnostics, error, error_size);
}

bool sol_package_load_texts(
    SolPackage *package,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    sol_package_free(package);
    sol_package_init(package);
    if (error != NULL && error_size != 0) error[0] = '\0';
    package->is_directory = is_directory;
    package->path = sol_package_copy_string(root);
    if (count != 0) package->files = calloc(count, sizeof(*package->files));
    if (package->path == NULL || (count != 0 && package->files == NULL)) {
        diagnostics->allocation_failed = true;
        sol_package_error(error, error_size, "out of memory while loading '%s'", root);
        return false;
    }
    package->file_capacity = count;
    for (size_t index = 0; index < count; ++index) {
        SolPackageFile *file = &package->files[index];
        size_t length = strlen(texts[index]);
        if (!sol_resource_charge_file() || !sol_resource_charge_source(length)) {
            diagnostics->allocation_failed = true;
            sol_package_error(error, error_size,
                "package source resource limit exceeded at '%s'", paths[index]);
            return false;
        }
        file->path = sol_package_copy_string(paths[index]);
        if (file->path == NULL) {
            diagnostics->allocation_failed = true;
            sol_package_error(error, error_size, "out of memory while loading '%s'", root);
            return false;
        }
        package->file_count = index + 1;
        if (!sol_source_from_text(&file->source, file->path, texts[index])) {
            /* The file is counted, so its source must be releasable. */
            memset(&file->source, 0, sizeof(file->source));
            diagnostics->allocation_failed = true;
            sol_package_error(error, error_size, "out of memory while loading '%s'", file->path);
            return false;
        }
    }
    SolPathList dependencies = {0};
    bool complete = sol_package_load_dependencies(
            package, root, &dependencies, diagnostics, error, error_size)
        && sol_package_append_sources(package, &dependencies, diagnostics, error, error_size);
    sol_path_list_free(&dependencies);
    return complete && sol_package_aggregate(package, root, diagnostics, error, error_size);
}

static bool sol_package_load_kind(
    SolPackage *package,
    const char *path,
    bool directory_only,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    sol_package_free(package);
    sol_package_init(package);
    if (error != NULL && error_size != 0) error[0] = '\0';
    struct stat status;
    if (lstat(path, &status) != 0) {
        if (error != NULL && error_size != 0) {
            snprintf(error, error_size, "cannot inspect '%s': %s", path, strerror(errno));
        }
        return false;
    }
    SolPathList paths = {0};
    bool allocation_failed = false;
    bool complete;
    if (S_ISDIR(status.st_mode)) {
        package->is_directory = true;
        int descriptor = open(path, sol_package_directory_flags());
        if (descriptor < 0) {
            if (error != NULL && error_size != 0) {
                snprintf(error, error_size, "cannot open directory '%s': %s",
                    path, strerror(errno));
            }
            complete = false;
        } else {
            complete = sol_package_discover(
                descriptor, path, &status, 1, &paths, &allocation_failed,
                error, error_size);
        }
    } else if (!directory_only && S_ISREG(status.st_mode) && sol_package_is_source_path(path)) {
        char *copy = sol_package_copy_string(path);
        complete = copy != NULL && sol_path_list_add(&paths, copy, &status);
        if (!complete) {
            allocation_failed = true;
            free(copy);
            sol_package_error(error, error_size, "out of memory while loading '%s'", path);
        }
    } else {
        sol_package_error(
            error,
            error_size,
            directory_only ? "not a directory: '%s'" : "not a directory or regular .sol file: '%s'",
            path
        );
        complete = false;
    }
    if (allocation_failed) diagnostics->allocation_failed = true;
    if (complete) {
        qsort(paths.items, paths.count, sizeof(*paths.items), sol_package_compare_paths);
        complete = sol_package_load_dependencies(
            package, path, &paths, diagnostics, error, error_size);
    }
    if (complete) {
        complete = sol_package_load_paths(package, path, &paths, diagnostics, error, error_size);
    }
    sol_path_list_free(&paths);
    return complete;
}

bool sol_package_load(
    SolPackage *package,
    const char *path,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    return sol_package_load_kind(package, path, false, diagnostics, error, error_size);
}

bool sol_package_load_directory(
    SolPackage *package,
    const char *directory,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
) {
    return sol_package_load_kind(package, directory, true, diagnostics, error, error_size);
}

const SolPackageFile *sol_package_file_at(const SolPackage *package, size_t aggregate_offset) {
    size_t low = 0;
    size_t high = package->file_count + package->dependency_file_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        const SolPackageFile *file = &package->files[middle];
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
    return NULL;
}

static const char *sol_package_severity_name(SolSeverity severity) {
    return severity == SOL_SEVERITY_ERROR ? "error" : "warning";
}

static SolSpan sol_package_local_span(const SolPackageFile *file, SolSpan span) {
    size_t start = span.start < file->aggregate_start ? 0 : span.start - file->aggregate_start;
    size_t end = span.end < file->aggregate_start ? 0 : span.end - file->aggregate_start;
    if (start > file->source.length) start = file->source.length;
    if (end > file->source.length) end = file->source.length;
    return (SolSpan){.start = start, .end = end};
}

void sol_package_diagnostics_render_human(
    FILE *stream,
    const SolPackage *package,
    const SolDiagnostics *diagnostics
) {
    for (size_t index = 0; index < diagnostics->count; ++index) {
        const SolDiagnostic *diagnostic = &diagnostics->items[index];
        const SolPackageFile *file = sol_package_file_at(package, diagnostic->span.start);
        const SolSource *source = file == NULL ? &package->source : &file->source;
        SolSpan span = file == NULL
            ? diagnostic->span
            : sol_package_local_span(file, diagnostic->span);
        SolPosition position = sol_source_position(source, span.start);
        fprintf(
            stream,
            "%s:%zu:%zu: %s[%s]: %s\n",
            source->path,
            position.line,
            position.column,
            sol_package_severity_name(diagnostic->severity),
            diagnostic->code,
            diagnostic->message
        );
    }
}

static bool sol_package_json_continuation(unsigned char byte) {
    return byte >= 0x80 && byte <= 0xbf;
}

static size_t sol_package_json_utf8_length(const unsigned char *text) {
    unsigned char first = text[0];
    if (first < 0x80) return 1;
    unsigned char second = text[1];
    if (second == 0) return 0;
    if (first >= 0xc2 && first <= 0xdf) {
        return sol_package_json_continuation(second) ? 2 : 0;
    }
    unsigned char third = text[2];
    if (third == 0 || !sol_package_json_continuation(third)) return 0;
    if ((first == 0xe0 && second >= 0xa0 && second <= 0xbf)
        || ((first >= 0xe1 && first <= 0xec)
            && sol_package_json_continuation(second))
        || (first == 0xed && second >= 0x80 && second <= 0x9f)
        || ((first == 0xee || first == 0xef)
            && sol_package_json_continuation(second))) return 3;
    if (first < 0xf0 || first > 0xf4) return 0;
    unsigned char fourth = text[3];
    if (fourth == 0 || !sol_package_json_continuation(fourth)) return 0;
    if ((first == 0xf0 && second >= 0x90 && second <= 0xbf)
        || ((first >= 0xf1 && first <= 0xf3)
            && sol_package_json_continuation(second))
        || (first == 0xf4 && second >= 0x80 && second <= 0x8f)) return 4;
    return 0;
}

static void sol_package_json_string(FILE *stream, const char *text) {
    fputc('"', stream);
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor != '\0') {
        size_t utf8_length = sol_package_json_utf8_length(cursor);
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

void sol_package_diagnostics_render_json(
    FILE *stream,
    const SolPackage *package,
    const SolDiagnostics *diagnostics
) {
    fputs("[", stream);
    for (size_t index = 0; index < diagnostics->count; ++index) {
        const SolDiagnostic *diagnostic = &diagnostics->items[index];
        const SolPackageFile *file = sol_package_file_at(package, diagnostic->span.start);
        const SolSource *source = file == NULL ? &package->source : &file->source;
        SolSpan span = file == NULL
            ? diagnostic->span
            : sol_package_local_span(file, diagnostic->span);
        SolPosition start = sol_source_position(source, span.start);
        SolPosition end = sol_source_position(source, span.end);
        if (index != 0) fputs(",", stream);
        fputs("{\"schema\":\"sol.diagnostic/1\",\"code\":", stream);
        sol_package_json_string(stream, diagnostic->code);
        fputs(",\"severity\":", stream);
        sol_package_json_string(stream, sol_package_severity_name(diagnostic->severity));
        fputs(",\"message\":", stream);
        sol_package_json_string(stream, diagnostic->message);
        fputs(",\"locations\":[{\"file\":", stream);
        sol_package_json_string(stream, source->path);
        fprintf(
            stream,
            ",\"start\":{\"line\":%zu,\"column\":%zu},"
            "\"end\":{\"line\":%zu,\"column\":%zu},\"role\":\"primary\"}]}",
            start.line,
            start.column,
            end.line,
            end.column
        );
    }
    fputs("]\n", stream);
}

#undef SOL_APPEND_ARENA
