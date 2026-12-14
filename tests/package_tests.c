#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "sol/package.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

#define VALID_DIRECTORY SOL_TEST_SOURCE_DIR "/tests/packages/valid"
#define RELOCATION_DIRECTORY SOL_TEST_SOURCE_DIR "/tests/packages/relocation"
#define RELOCATION_SEED SOL_TEST_SOURCE_DIR "/tests/packages/relocation/a.sol"
#define SINGLE_FILE SOL_TEST_SOURCE_DIR "/tests/valid.sol"
#define DEPENDENCIES_DIRECTORY SOL_TEST_SOURCE_DIR "/tests/programs/package_dependencies"

typedef struct {
    const char *relative_path;
    const char *module_name;
    size_t import_start;
    size_t import_count;
    size_t item_start;
    size_t item_count;
} ExpectedFile;

static const ExpectedFile expected_files[] = {
    {"/interfaces/display.sol", "example.interfaces", 0, 0, 0, 1},
    {"/main.sol", "example.main", 0, 8, 1, 1},
    {"/models/core.sol", "example.models", 8, 1, 2, 4},
    {"/models/create.sol", "example.models", 9, 0, 6, 1},
    {"/models/display.sol", "example.models", 9, 1, 7, 2},
    {"/rules/numbers.sol", "example.rules", 10, 0, 9, 1},
    {"/services/read.sol", "example.services", 10, 2, 10, 4},
};

static bool span_text_equal(const SolSource *source, SolSpan span, const char *text) {
    size_t length = span.end - span.start;
    return span.end <= source->length
        && strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static void check_valid_package(const SolPackage *package) {
    CHECK(package->is_directory);
    CHECK(strcmp(package->path, VALID_DIRECTORY) == 0);
    CHECK(package->file_count == sizeof(expected_files) / sizeof(expected_files[0]));
    CHECK(package->syntax.import_count == 12);
    CHECK(package->has_prelude && package->syntax.prelude_item_count != 0);
    CHECK(package->syntax.item_count == 14 + package->syntax.prelude_item_count);
    CHECK(package->syntax.import_capacity > package->syntax.import_count);
    CHECK(package->syntax.item_capacity > package->syntax.item_count);
#define CHECK_ARENA_CAPACITY(name) \
    CHECK(package->syntax.name##_count <= package->syntax.name##_capacity)
    CHECK_ARENA_CAPACITY(import);
    CHECK_ARENA_CAPACITY(item);
    CHECK_ARENA_CAPACITY(expression);
    CHECK_ARENA_CAPACITY(statement);
    CHECK_ARENA_CAPACITY(loop_invariant);
    CHECK_ARENA_CAPACITY(argument);
    CHECK_ARENA_CAPACITY(parameter);
    CHECK_ARENA_CAPACITY(type);
    CHECK_ARENA_CAPACITY(type_argument);
    CHECK_ARENA_CAPACITY(type_parameter);
    CHECK_ARENA_CAPACITY(effect_parameter);
    CHECK_ARENA_CAPACITY(field);
    CHECK_ARENA_CAPACITY(variant);
    CHECK_ARENA_CAPACITY(pattern);
    CHECK_ARENA_CAPACITY(pattern_binding);
    CHECK_ARENA_CAPACITY(match_arm);
    CHECK_ARENA_CAPACITY(effect);
    CHECK_ARENA_CAPACITY(capability_member);
    CHECK_ARENA_CAPACITY(trait_method);
    CHECK_ARENA_CAPACITY(contract_clause);
    CHECK_ARENA_CAPACITY(contract_condition);
#undef CHECK_ARENA_CAPACITY
    CHECK(sol_syntax_contracts_validate(&package->source, &package->syntax));

    if (package->file_count != sizeof(expected_files) / sizeof(expected_files[0])) return;
    size_t aggregate_offset = 0;
    for (size_t index = 0; index < package->file_count; ++index) {
        const SolPackageFile *file = &package->files[index];
        const ExpectedFile *expected = &expected_files[index];
        char path[sizeof(VALID_DIRECTORY) + 32];
        int written = snprintf(path, sizeof(path), "%s%s", VALID_DIRECTORY, expected->relative_path);
        CHECK(written >= 0 && (size_t)written < sizeof(path));
        CHECK(strcmp(file->path, path) == 0);
        CHECK(file->aggregate_start == aggregate_offset);
        CHECK(file->aggregate_end == aggregate_offset + file->source.length);
        aggregate_offset = file->aggregate_end;
        if (index + 1 < package->file_count) ++aggregate_offset;
        CHECK(span_text_equal(&package->source, file->module_name, expected->module_name));
        CHECK(file->import_start == expected->import_start);
        CHECK(file->import_count == expected->import_count);
        CHECK(file->item_start == expected->item_start);
        CHECK(file->item_count == expected->item_count);
    }
    /* The prelude follows the last file after one separator byte. */
    CHECK(package->prelude.aggregate_start == aggregate_offset + 1);
    CHECK(package->prelude.aggregate_end == package->source.length);
    CHECK(package->prelude.item_start == 14);
    CHECK(package->prelude.item_count == package->syntax.prelude_item_count);
    CHECK(span_text_equal(&package->source, package->prelude.module_name, "sol.prelude"));
    CHECK(sol_package_file_at(package, package->source.length) == &package->prelude);

    CHECK(span_text_equal(&package->source, package->syntax.module_name, "example.interfaces"));
    CHECK(expected_files[2].item_start + expected_files[2].item_count
        == expected_files[3].item_start);
    CHECK(expected_files[3].item_start + expected_files[3].item_count
        == expected_files[4].item_start);
}

static void test_directory_load_and_boundaries(void) {
    SolPackage package;
    SolDiagnostics diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);

    CHECK(sol_package_file_at(&package, 0) == NULL);
    CHECK(sol_package_load(&package, VALID_DIRECTORY, &diagnostics, error, sizeof(error)));
    CHECK(error[0] == '\0');
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_valid_package(&package);

    for (size_t index = 0; index < package.file_count; ++index) {
        const SolPackageFile *file = &package.files[index];
        CHECK(sol_package_file_at(&package, file->aggregate_start) == file);
        CHECK(sol_package_file_at(&package, file->aggregate_end) == file);
        if (index + 1 < package.file_count) {
            CHECK(sol_package_file_at(&package, file->aggregate_end + 1)
                == &package.files[index + 1]);
        }
    }
    CHECK(sol_package_file_at(&package, package.source.length + 1) == NULL);
    CHECK(sol_package_file_at(&package, SIZE_MAX) == NULL);

    size_t item_count = package.syntax.item_count;
    package.syntax.item_count = package.syntax.item_capacity + 1;
    CHECK(!sol_syntax_contracts_validate(&package.source, &package.syntax));
    package.syntax.item_count = item_count;
    CHECK(sol_syntax_contracts_validate(&package.source, &package.syntax));

    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
}

static void test_package_reuse(void) {
    SolPackage package;
    SolDiagnostics diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);

    CHECK(sol_package_load(&package, VALID_DIRECTORY, &diagnostics, error, sizeof(error)));
    CHECK(sol_package_load(&package, SINGLE_FILE, &diagnostics, error, sizeof(error)));
    CHECK(!package.is_directory);
    CHECK(package.file_count == 1);
    CHECK(package.source.length
        == package.files[0].source.length + 1 + package.prelude.source.length);
    CHECK(package.syntax.import_count == 1);
    CHECK(package.syntax.item_count == 25 + package.syntax.prelude_item_count);
    CHECK(strcmp(package.path, SINGLE_FILE) == 0);
    CHECK(strcmp(package.files[0].path, SINGLE_FILE) == 0);
    CHECK(package.files[0].aggregate_start == 0);
    CHECK(package.files[0].aggregate_end == package.files[0].source.length);
    CHECK(sol_package_file_at(&package, package.files[0].aggregate_end)
        == &package.files[0]);
    CHECK(sol_package_file_at(&package, package.source.length) == &package.prelude);
    CHECK(sol_syntax_contracts_validate(&package.source, &package.syntax));

    CHECK(sol_package_load(&package, VALID_DIRECTORY, &diagnostics, error, sizeof(error)));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_valid_package(&package);

    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
}

static bool write_text_file(const char *path, const char *text) {
    FILE *stream = fopen(path, "wb");
    if (stream == NULL) return false;
    size_t length = strlen(text);
    bool written = fwrite(text, 1, length, stream) == length;
    return fclose(stream) == 0 && written;
}

static void test_source_identity_boundaries(void) {
    char directory[] = "/tmp/sol-package-identity-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    char source_path[sizeof(directory) + 8];
    char alias_path[sizeof(directory) + 12];
    snprintf(source_path, sizeof(source_path), "%s/a.sol", directory);
    snprintf(alias_path, sizeof(alias_path), "%s/alias.sol", directory);
    CHECK(write_text_file(source_path, "module identity\n"));
    CHECK(symlink(source_path, alias_path) == 0);

    SolPackage package;
    SolDiagnostics diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    CHECK(!sol_package_load(&package, alias_path, &diagnostics, error, sizeof(error)));
    CHECK(strstr(error, "not a directory or regular .sol file") != NULL);
    sol_package_free(&package);
    sol_diagnostics_free(&diagnostics);

    CHECK(unlink(alias_path) == 0);
    CHECK(link(source_path, alias_path) == 0);
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    CHECK(!sol_package_load(&package, directory, &diagnostics, error, sizeof(error)));
    CHECK(strstr(error, "duplicate source file identity") != NULL);
    sol_package_free(&package);
    sol_diagnostics_free(&diagnostics);

    CHECK(unlink(alias_path) == 0);
    CHECK(unlink(source_path) == 0);
    CHECK(rmdir(directory) == 0);
}

static bool load_prelude_only(SolPackage *package);

static void test_type_declaration_relocation(void) {
    char directory[] = "/tmp/sol-package-types-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    char first_path[sizeof(directory) + 8];
    char second_path[sizeof(directory) + 8];
    snprintf(first_path, sizeof(first_path), "%s/a.sol", directory);
    snprintf(second_path, sizeof(second_path), "%s/z.sol", directory);
    CHECK(write_text_file(first_path,
        "module first\ntype Positive = refined Int64 where self > 0\n"
        "function prior() -> () { loop invariant { true } decreases { 1 } { break } }\n"));
    CHECK(write_text_file(second_path,
        "module second\nfunction seed(value: Int64) -> Int64 "
        "{ var pending: Int64 = 0\nvar copy = value\ncopy += 1\n"
        "while copy < 3 invariant { copy >= 0, copy <= 3 } decreases { 3 - copy } "
        "{ copy += 1\ncontinue }\nloop invariant { copy >= 0 } { break }\n"
        "{ let observed = copy }\nreturn copy }\n"));

    SolPackage package;
    SolDiagnostics diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    CHECK(sol_package_load(&package, directory, &diagnostics, error, sizeof(error)));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(package.file_count == 2);
    CHECK(package.syntax.item_count == 3 + package.syntax.prelude_item_count);
    if (package.syntax.item_count == 3) {
        const SolSyntaxItem *type = &package.syntax.items[0];
        CHECK(type->kind == SOL_ITEM_TYPE);
        CHECK(type->representation_type != SOL_AST_NONE);
        CHECK(type->representation_type < package.syntax.type_count);
        CHECK(package.syntax.types[type->representation_type].owner_item == 0);
        CHECK(span_text_equal(&package.source,
            package.syntax.types[type->representation_type].name, "Int64"));
        CHECK(type->first_contract != SOL_AST_NONE);
        if (type->first_contract != SOL_AST_NONE) {
            const SolContractClause *clause
                = &package.syntax.contract_clauses[type->first_contract];
            CHECK(clause->owner_kind == SOL_CONTRACT_OWNER_TYPE);
            CHECK(clause->owner == 0);
        }
    }
    CHECK(sol_syntax_contracts_validate(&package.source, &package.syntax));
    size_t typed_vars = 0;
    size_t compound_assignments = 0;
    size_t loops = 0;
    size_t whiles = 0;
    size_t exits = 0;
    /* The files' statements precede the appended prelude's; count only theirs. */
    SolPackage prelude;
    sol_package_init(&prelude);
    CHECK(load_prelude_only(&prelude));
    CHECK(prelude.syntax.statement_count < package.syntax.statement_count);
    size_t own_statements = package.syntax.statement_count - prelude.syntax.statement_count;
    sol_package_free(&prelude);
    for (size_t index = 0; index < own_statements; ++index) {
        const SolStatement *statement = &package.syntax.statements[index];
        CHECK(statement->span.end <= package.files[1].aggregate_end);
        if (statement->kind == SOL_STATEMENT_VAR
            && statement->as.let_statement.type_id != SOL_AST_NONE) {
            ++typed_vars;
            CHECK(statement->as.let_statement.value < package.syntax.expression_count);
            CHECK(statement->as.let_statement.type_id < package.syntax.type_count);
            CHECK(span_text_equal(&package.source,
                statement->as.let_statement.name, "pending"));
        } else if (statement->kind == SOL_STATEMENT_ASSIGNMENT
            && statement->as.assignment.operator_kind == SOL_TOKEN_PLUS_EQUAL) {
            ++compound_assignments;
        } else if (statement->kind == SOL_STATEMENT_LOOP
            || statement->kind == SOL_STATEMENT_WHILE) {
            loops += statement->kind == SOL_STATEMENT_LOOP;
            whiles += statement->kind == SOL_STATEMENT_WHILE;
            CHECK(statement->as.loop_statement.body < package.syntax.expression_count);
            CHECK(statement->as.loop_statement.body != SOL_AST_NONE);
            CHECK(statement->as.loop_statement.first_invariant != SOL_AST_NONE);
            if (statement->span.start >= package.files[1].aggregate_start) {
                CHECK(statement->as.loop_statement.first_invariant >= 1);
                CHECK(statement->as.loop_statement.invariant_span.start
                    >= package.files[1].aggregate_start);
                if (statement->as.loop_statement.decreases != SOL_AST_NONE) {
                    CHECK(statement->as.loop_statement.decreases_span.start
                        >= package.files[1].aggregate_start);
                }
            }
            if (statement->kind == SOL_STATEMENT_LOOP) {
                CHECK(statement->as.loop_statement.condition == SOL_AST_NONE);
            } else {
                CHECK(statement->as.loop_statement.condition
                    < package.syntax.expression_count);
            }
        } else if (statement->kind == SOL_STATEMENT_BREAK
            || statement->kind == SOL_STATEMENT_CONTINUE) {
            ++exits;
            CHECK(statement->as.expression == SOL_AST_NONE);
        }
    }
    CHECK(typed_vars == 1);
    CHECK(compound_assignments == 2);
    CHECK(loops == 2);
    CHECK(whiles == 1);
    CHECK(exits == 3);
    CHECK(package.syntax.loop_invariant_count == 4);
    for (size_t index = 0; index < package.syntax.loop_invariant_count; ++index) {
        const SolLoopInvariant *invariant = &package.syntax.loop_invariants[index];
        CHECK(invariant->expression < package.syntax.expression_count);
        if (index == 0) {
            CHECK(invariant->span.end <= package.files[0].aggregate_end);
        } else {
            CHECK(invariant->expression > package.syntax.loop_invariants[0].expression);
            CHECK(invariant->span.start >= package.files[1].aggregate_start);
        }
        CHECK(invariant->next == SOL_AST_NONE
            || invariant->next < package.syntax.loop_invariant_count);
    }

    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
    CHECK(unlink(first_path) == 0);
    CHECK(unlink(second_path) == 0);
    CHECK(rmdir(directory) == 0);
}

typedef struct {
    size_t expressions;
    size_t arguments;
    size_t statements;
    size_t types;
    size_t type_arguments;
    size_t match_arms;
    size_t patterns;
    size_t pattern_bindings;
    size_t effects;
    size_t contract_clauses;
    size_t contract_conditions;
} ArenaCounts;

static ArenaCounts arena_counts(const SolSyntaxTree *tree) {
    return (ArenaCounts){
        .expressions = tree->expression_count,
        .arguments = tree->argument_count,
        .statements = tree->statement_count,
        .types = tree->type_count,
        .type_arguments = tree->type_argument_count,
        .match_arms = tree->match_arm_count,
        .patterns = tree->pattern_count,
        .pattern_bindings = tree->pattern_binding_count,
        .effects = tree->effect_count,
        .contract_clauses = tree->contract_clause_count,
        .contract_conditions = tree->contract_condition_count,
    };
}

static ArenaCounts arena_counts_combine(ArenaCounts left, ArenaCounts right, bool add) {
#define SOL_COMBINE(field) \
    left.field = add ? left.field + right.field : left.field - right.field
    SOL_COMBINE(expressions);
    SOL_COMBINE(arguments);
    SOL_COMBINE(statements);
    SOL_COMBINE(types);
    SOL_COMBINE(type_arguments);
    SOL_COMBINE(match_arms);
    SOL_COMBINE(patterns);
    SOL_COMBINE(pattern_bindings);
    SOL_COMBINE(effects);
    SOL_COMBINE(contract_clauses);
    SOL_COMBINE(contract_conditions);
#undef SOL_COMBINE
    return left;
}

static ArenaCounts arena_counts_plus(ArenaCounts left, ArenaCounts right) {
    return arena_counts_combine(left, right, true);
}

static ArenaCounts arena_counts_minus(ArenaCounts left, ArenaCounts right) {
    return arena_counts_combine(left, right, false);
}

/* Loads a package of one empty module: its syntax is the prelude's alone. */
static bool load_prelude_only(SolPackage *package) {
    char directory[] = "/tmp/sol-package-prelude-XXXXXX";
    if (mkdtemp(directory) == NULL) return false;
    char path[sizeof(directory) + 8];
    snprintf(path, sizeof(path), "%s/m.sol", directory);
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    char error[256];
    bool loaded = write_text_file(path, "module m\n")
        && sol_package_load(package, directory, &diagnostics, error, sizeof(error))
        && !sol_diagnostics_has_errors(&diagnostics);
    sol_diagnostics_free(&diagnostics);
    (void)unlink(path);
    (void)rmdir(directory);
    return loaded;
}

static void test_composite_relocation(void) {
    SolPackage package;
    SolPackage seed;
    SolDiagnostics diagnostics;
    SolDiagnostics seed_diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_package_init(&seed);
    sol_diagnostics_init(&diagnostics);
    sol_diagnostics_init(&seed_diagnostics);

    bool seed_loaded = sol_package_load(&seed, RELOCATION_SEED,
        &seed_diagnostics, error, sizeof(error));
    CHECK(seed_loaded);
    CHECK(!sol_diagnostics_has_errors(&seed_diagnostics));
    if (!seed_loaded) {
        sol_diagnostics_free(&seed_diagnostics);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&seed);
        sol_package_free(&package);
        return;
    }

    bool loaded = sol_package_load(&package, RELOCATION_DIRECTORY,
        &diagnostics, error, sizeof(error));
    CHECK(loaded);
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(package.file_count == 2);
    if (!loaded || package.file_count != 2) {
        sol_diagnostics_free(&seed_diagnostics);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&seed);
        sol_package_free(&package);
        return;
    }
    CHECK(package.files[1].aggregate_start != 0);
    CHECK(sol_syntax_contracts_validate(&package.source, &package.syntax));

    /* The loader appends the standard prelude after a package's own files,
       so the seed is the first file followed by the prelude, and a package
       of one empty module is the prelude alone. The second file's entries
       follow the first file's and precede the prelude's. */
    SolPackage prelude;
    sol_package_init(&prelude);
    CHECK(load_prelude_only(&prelude));
    CHECK(prelude.syntax.item_count == prelude.syntax.prelude_item_count);
    ArenaCounts first = arena_counts_minus(
        arena_counts(&seed.syntax), arena_counts(&prelude.syntax));
    ArenaCounts through = arena_counts_plus(first, arena_counts_minus(
        arena_counts(&package.syntax), arena_counts(&seed.syntax)));
    sol_package_free(&prelude);

    bool kinds[SOL_EXPR_TYPE_APPLICATION + 1] = {false};
    size_t second_file_expressions = 0;
    CHECK(through.expressions > first.expressions);
    for (size_t index = first.expressions;
        index < through.expressions; ++index) {
        const SolExpr *expression = &package.syntax.expressions[index];
        CHECK(expression->span.start >= package.files[1].aggregate_start);
        CHECK(expression->span.end <= package.files[1].aggregate_end);
        CHECK((size_t)expression->kind <= SOL_EXPR_TYPE_APPLICATION);
        if ((size_t)expression->kind <= SOL_EXPR_TYPE_APPLICATION) {
            kinds[expression->kind] = true;
        }
        SolExprId children[3] = {SOL_AST_NONE, SOL_AST_NONE, SOL_AST_NONE};
        if (expression->kind == SOL_EXPR_UNARY) {
            children[0] = expression->as.unary.operand;
        } else if (expression->kind == SOL_EXPR_BINARY) {
            children[0] = expression->as.binary.left;
            children[1] = expression->as.binary.right;
        } else if (expression->kind == SOL_EXPR_CALL) {
            children[0] = expression->as.call.callee;
            if (expression->as.call.first_argument != SOL_AST_NONE) {
                CHECK(expression->as.call.first_argument != 0);
            }
        } else if (expression->kind == SOL_EXPR_TYPE_APPLICATION) {
            children[0] = expression->as.type_application.base;
            CHECK(expression->as.type_application.first_argument != SOL_AST_NONE
                && expression->as.type_application.first_argument != 0);
        } else if (expression->kind == SOL_EXPR_FIELD) {
            children[0] = expression->as.field.base;
        } else if (expression->kind == SOL_EXPR_TUPLE) {
            CHECK(expression->as.tuple.first_element != SOL_AST_NONE
                && expression->as.tuple.first_element >= first.arguments);
        } else if (expression->kind == SOL_EXPR_RECORD) {
            children[0] = expression->as.record.type;
            CHECK(expression->as.record.first_field != SOL_AST_NONE
                && expression->as.record.first_field != 0);
        } else if (expression->kind == SOL_EXPR_IF) {
            children[0] = expression->as.if_expr.condition;
            children[1] = expression->as.if_expr.then_branch;
            children[2] = expression->as.if_expr.else_branch;
        } else if (expression->kind == SOL_EXPR_MATCH) {
            children[0] = expression->as.match_expr.scrutinee;
            CHECK(expression->as.match_expr.first_arm != SOL_AST_NONE
                && expression->as.match_expr.first_arm != 0);
        } else if (expression->kind == SOL_EXPR_BLOCK) {
            if (expression->as.block.first_statement != SOL_AST_NONE) {
                CHECK(expression->as.block.first_statement != 0);
            }
        } else if (expression->kind == SOL_EXPR_TRY) {
            children[0] = expression->as.try_expr.call;
            CHECK(expression->as.try_expr.first_arm != SOL_AST_NONE
                && expression->as.try_expr.first_arm != 0);
        } else if (expression->kind == SOL_EXPR_OLD) {
            children[0] = expression->as.old_expression;
        }
        for (size_t child = 0; child < 3; ++child) {
            if (children[child] == SOL_AST_NONE) continue;
            CHECK(children[child] < package.syntax.expression_count);
            if (children[child] < package.syntax.expression_count) {
                CHECK(children[child] >= first.expressions);
            }
        }
        ++second_file_expressions;
    }
    CHECK(second_file_expressions != 0);
    CHECK(kinds[SOL_EXPR_UNARY]);
    CHECK(kinds[SOL_EXPR_BINARY]);
    CHECK(kinds[SOL_EXPR_CALL]);
    CHECK(kinds[SOL_EXPR_TYPE_APPLICATION]);
    CHECK(kinds[SOL_EXPR_FIELD]);
    CHECK(kinds[SOL_EXPR_TUPLE]);
    CHECK(kinds[SOL_EXPR_RECORD]);
    CHECK(kinds[SOL_EXPR_IF]);
    CHECK(kinds[SOL_EXPR_MATCH]);
    CHECK(kinds[SOL_EXPR_BLOCK]);
    CHECK(kinds[SOL_EXPR_TRY]);
    CHECK(kinds[SOL_EXPR_RESULT]);
    CHECK(kinds[SOL_EXPR_OLD]);

    CHECK(through.arguments > first.arguments);
    for (size_t index = first.arguments;
        index < through.arguments; ++index) {
        const SolArgument *argument = &package.syntax.arguments[index];
        CHECK(argument->value >= first.expressions);
        CHECK(argument->next == SOL_AST_NONE || argument->next >= first.arguments);
    }
    CHECK(through.statements > first.statements);
    size_t relocated_panics = 0;
    size_t relocated_unreachable = 0;
    size_t relocated_requires = 0;
    for (size_t index = first.statements;
        index < through.statements; ++index) {
        const SolStatement *statement = &package.syntax.statements[index];
        CHECK(statement->span.start >= package.files[1].aggregate_start);
        CHECK(statement->span.end <= package.files[1].aggregate_end);
        CHECK(statement->next == SOL_AST_NONE || statement->next >= first.statements);
        if (statement->kind == SOL_STATEMENT_PANIC) {
            ++relocated_panics;
            CHECK(statement->as.panic_statement.message >= first.expressions);
            CHECK(statement->as.panic_statement.message < package.syntax.expression_count);
        } else if (statement->kind == SOL_STATEMENT_UNREACHABLE) {
            ++relocated_unreachable;
            CHECK(span_text_equal(&package.source, statement->span, "unreachable"));
        } else if (statement->kind == SOL_STATEMENT_REQUIRE) {
            ++relocated_requires;
            CHECK(statement->as.require_statement.condition
                >= first.expressions);
            CHECK(statement->as.require_statement.fallback_block
                >= first.expressions);
            CHECK(statement->as.require_statement.fallback_block
                < package.syntax.expression_count);
            if (statement->as.require_statement.fallback_block
                < package.syntax.expression_count) {
                CHECK(package.syntax.expressions[
                    statement->as.require_statement.fallback_block].kind
                    == SOL_EXPR_BLOCK);
            }
        }
    }
    CHECK(relocated_panics == 2);
    CHECK(relocated_unreachable == 1);
    CHECK(relocated_requires == 1);
    CHECK(through.type_arguments > first.type_arguments);
    for (size_t index = first.type_arguments;
        index < through.type_arguments; ++index) {
        const SolTypeArgument *argument = &package.syntax.type_arguments[index];
        CHECK(argument->type >= first.types);
        CHECK(argument->next == SOL_AST_NONE
            || argument->next >= first.type_arguments);
    }
    bool relocated_tuple_type = false;
    for (size_t index = first.types; index < through.types; ++index) {
        const SolSyntaxType *type = &package.syntax.types[index];
        if (type->kind != SOL_SYNTAX_TYPE_TUPLE) continue;
        relocated_tuple_type = true;
        CHECK(type->first_argument >= first.type_arguments);
        CHECK(type->span.start >= package.files[1].aggregate_start);
    }
    CHECK(relocated_tuple_type);
    CHECK(through.match_arms > first.match_arms);
    for (size_t index = first.match_arms;
        index < through.match_arms; ++index) {
        const SolMatchArm *arm = &package.syntax.match_arms[index];
        CHECK(arm->span.start >= package.files[1].aggregate_start);
        CHECK(arm->pattern >= first.patterns);
        CHECK(arm->guard == SOL_AST_NONE || arm->guard >= first.expressions);
        CHECK(arm->value >= first.expressions);
        CHECK(arm->next == SOL_AST_NONE || arm->next >= first.match_arms);
    }
    CHECK(through.patterns > first.patterns);
    size_t relocated_typed_patterns = 0;
    for (size_t index = first.patterns;
        index < through.patterns; ++index) {
        const SolPattern *pattern = &package.syntax.patterns[index];
        CHECK(pattern->span.start >= package.files[1].aggregate_start);
        CHECK(pattern->first_binding == SOL_AST_NONE
            || pattern->first_binding >= first.pattern_bindings);
        if (pattern->has_type) {
            ++relocated_typed_patterns;
            CHECK(pattern->type_id >= first.types);
            CHECK(pattern->type_id < package.syntax.type_count);
            CHECK(span_text_equal(&package.source, pattern->span, "other: Choice"));
        }
    }
    CHECK(relocated_typed_patterns == 1);
    /* The second file's fails clause: a guard, then an error pattern. */
    size_t relocated_guards = 0;
    size_t relocated_pattern_lines = 0;
    for (size_t index = first.contract_conditions;
        index < through.contract_conditions; ++index) {
        const SolContractCondition *condition = &package.syntax.contract_conditions[index];
        CHECK(condition->span.start >= package.files[1].aggregate_start);
        CHECK(condition->owner_clause >= first.contract_clauses);
        if (condition->error != SOL_AST_NONE) {
            ++relocated_guards;
            CHECK(condition->error >= first.expressions);
            CHECK(condition->expression >= first.expressions);
            CHECK(condition->pattern == SOL_AST_NONE);
        } else if (condition->pattern != SOL_AST_NONE) {
            ++relocated_pattern_lines;
            CHECK(condition->pattern >= first.patterns);
            CHECK(condition->expression == SOL_AST_NONE);
        }
    }
    CHECK(relocated_guards == 1);
    CHECK(relocated_pattern_lines == 1);
    CHECK(through.pattern_bindings > first.pattern_bindings);
    bool relocated_record_pattern_field = false;
    for (size_t index = first.pattern_bindings;
        index < through.pattern_bindings; ++index) {
        const SolPatternBinding *child = &package.syntax.pattern_bindings[index];
        CHECK(child->pattern >= first.patterns);
        CHECK(child->next == SOL_AST_NONE
            || child->next >= first.pattern_bindings);
        if (child->field.start != child->field.end) {
            relocated_record_pattern_field = true;
            CHECK(child->field.start >= package.files[1].aggregate_start);
        }
    }
    CHECK(relocated_record_pattern_field);
    CHECK(through.effects > first.effects);
    for (size_t index = first.effects;
        index < through.effects; ++index) {
        const SolEffect *effect = &package.syntax.effects[index];
        CHECK(effect->span.start >= package.files[1].aggregate_start);
        CHECK(effect->next == SOL_AST_NONE || effect->next >= first.effects);
    }
    CHECK(through.contract_conditions > first.contract_conditions);
    for (size_t index = first.contract_conditions;
        index < through.contract_conditions; ++index) {
        const SolContractCondition *condition = &package.syntax.contract_conditions[index];
        CHECK(condition->span.start >= package.files[1].aggregate_start);
        CHECK(condition->expression >= first.expressions);
        CHECK(condition->owner_clause >= first.contract_clauses);
    }

    CHECK(package.files[0].item_count != 0);
    CHECK(package.files[1].item_start >= package.files[0].item_count);
    for (size_t index = package.files[1].item_start;
        index < package.files[1].item_start + package.files[1].item_count; ++index) {
        CHECK(package.syntax.items[index].span.start
            >= package.files[1].aggregate_start);
    }

    sol_diagnostics_free(&seed_diagnostics);
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&seed);
    sol_package_free(&package);
}

/* A package with path dependencies: the root's files come first and are the
   only ones counted as its own; a package reached by two paths, under two
   names, is loaded once; a subdirectory with a manifest is not root source. */
static void test_path_dependencies(void) {
    SolPackage package;
    SolDiagnostics diagnostics;
    char error[512] = {0};
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    CHECK(sol_package_load(&package, DEPENDENCIES_DIRECTORY, &diagnostics,
        error, sizeof(error)));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(package.file_count == 2);
    CHECK(package.dependency_file_count == 2);
    CHECK(package.package_count == 3);
    for (size_t index = 0; index < package.file_count; ++index) {
        CHECK(package.files[index].package == 0);
    }
    CHECK(package.package_count == 3 && package.packages[0].qualifier == NULL
        && package.packages[0].dependency_count == 2);
    if (package.package_count == 3 && package.packages[0].dependency_count == 2) {
        const SolPackageUnit *root = &package.packages[0];
        size_t ledger = root->dependencies[0].package;
        size_t money = root->dependencies[1].package;
        CHECK(strcmp(root->dependencies[0].name, "ledger") == 0);
        CHECK(strcmp(root->dependencies[1].name, "money") == 0);
        CHECK(strcmp(package.packages[ledger].qualifier, "ledger") == 0);
        CHECK(strcmp(package.packages[money].qualifier, "money") == 0);
        CHECK(package.packages[ledger].dependency_count == 1
            && strcmp(package.packages[ledger].dependencies[0].name, "cash") == 0
            && package.packages[ledger].dependencies[0].package == money);
        CHECK(sol_package_file_at(&package,
            package.files[package.file_count].aggregate_start)
            == &package.files[package.file_count]);
    }
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
}

int main(void) {
    test_directory_load_and_boundaries();
    test_package_reuse();
    test_source_identity_boundaries();
    test_type_declaration_relocation();
    test_composite_relocation();
    test_path_dependencies();
    if (failures != 0) {
        fprintf(stderr, "%d package test failure(s)\n", failures);
        return 1;
    }
    puts("package tests passed");
    return 0;
}
