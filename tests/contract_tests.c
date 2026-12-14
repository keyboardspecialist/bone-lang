#include "sol/contract.h"
#include "sol/diagnostic.h"
#include "sol/effectcheck.h"
#include "sol/hir.h"
#include "sol/lexer.h"
#include "sol/package.h"
#include "sol/parser.h"
#include "sol/source.h"
#include "sol/typecheck.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

typedef struct {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree syntax;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
} TestCompilation;

static bool compile_source(TestCompilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    sol_tokens_init(&compilation->tokens);
    sol_diagnostics_init(&compilation->diagnostics);
    sol_syntax_tree_init(&compilation->syntax);
    sol_hir_module_init(&compilation->hir);
    sol_type_table_init(&compilation->types);
    sol_effect_table_init(&compilation->effects);
    sol_contract_table_init(&compilation->contracts);
    if (!sol_source_from_text(&compilation->source, "contracts.sol", text)
        || !sol_lex(&compilation->source, &compilation->tokens, &compilation->diagnostics)
        || !sol_parse(
            &compilation->source,
            &compilation->tokens,
            &compilation->syntax,
            &compilation->diagnostics
        )) {
        return false;
    }
    if (sol_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!sol_hir_lower(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->diagnostics
    )) return false;
    if (sol_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!sol_type_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->diagnostics
    )) return false;
    if (sol_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!sol_effect_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->effects,
        &compilation->diagnostics
    )) return false;
    if (sol_diagnostics_has_errors(&compilation->diagnostics)) return true;
    return sol_contract_lower(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->effects,
        &compilation->contracts,
        &compilation->diagnostics
    );
}

static void free_compilation(TestCompilation *compilation) {
    sol_contract_table_free(&compilation->contracts);
    sol_effect_table_free(&compilation->effects);
    sol_type_table_free(&compilation->types);
    sol_hir_module_free(&compilation->hir);
    sol_syntax_tree_free(&compilation->syntax);
    sol_diagnostics_free(&compilation->diagnostics);
    sol_tokens_free(&compilation->tokens);
    sol_source_free(&compilation->source);
}

static size_t diagnostic_count(const TestCompilation *compilation, const char *code) {
    size_t count = 0;
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) ++count;
    }
    return count;
}

static bool has_diagnostic(const TestCompilation *compilation, const char *code) {
    return diagnostic_count(compilation, code) != 0;
}

static bool span_equals(const SolSource *source, SolSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static void test_obligations_result_and_snapshots(void) {
    static const char text[] =
        "module obligations\n"
        "enum Failure { invalid }\n"
        "function positive(value: Int64) -> Bool { return value >= 0 }\n"
        "function ordinary(value: Int64) -> Int64 effects { pure }\n"
        "requires { positive(value) }\n"
        "ensures {\n"
        "    result == old(value)\n"
        "    old(value) == old(value)\n"
        "}\n"
        "{ return value }\n"
        "function wrapped(value: Int64) -> Outcome<Int64, Failure> effects { pure }\n"
        "ensures { result == result }\n"
        "{ return Outcome.ok(value) }\n"
        "function fallible(value: Int64) -> Int64 effects { fails<Failure> }\n"
        "ensures { result == old(value) }\n"
        "fails {\n"
        "    Failure.invalid when value < 0\n"
        "    Failure\n"
        "}\n"
        "{ return value }\n"
        "enum Outcome<T, E> { ok(value: T), err(error: E) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 7);
    CHECK(compilation.contracts.snapshot_count == 4);
    for (size_t index = 0; index < compilation.contracts.obligation_count; ++index) {
        const SolObligation *obligation = &compilation.contracts.obligations[index];
        CHECK(obligation->id == (SolObligationId)index);
        CHECK(obligation->condition == index);
        CHECK(obligation->predicate_type.kind == SOL_TYPE_BOOL);
        /* Only a `fails` line has an error or an error pattern: a guard has
           its error and its condition, a pattern line its pattern alone. */
        if (obligation->kind != SOL_CONTRACT_FAILS) {
            CHECK(obligation->pattern == SOL_AST_NONE);
            CHECK(obligation->error == SOL_AST_NONE);
            CHECK(obligation->predicate != SOL_AST_NONE);
        } else if (obligation->pattern == SOL_AST_NONE) {
            CHECK(obligation->error != SOL_AST_NONE);
            CHECK(obligation->predicate != SOL_AST_NONE);
        } else {
            CHECK(obligation->error == SOL_AST_NONE);
            CHECK(obligation->predicate == SOL_AST_NONE);
        }
        CHECK(obligation->span.start < obligation->span.end);
    }
    CHECK(!compilation.contracts.obligations[0].result.available);
    CHECK(compilation.contracts.obligations[1].result.available);
    CHECK(compilation.contracts.obligations[1].result.type.kind == SOL_TYPE_INT64);
    CHECK(compilation.contracts.obligations[2].result.available);
    CHECK(compilation.contracts.obligations[2].result.type.kind == SOL_TYPE_INT64);
    CHECK(compilation.contracts.obligations[3].result.available);
    CHECK(compilation.contracts.obligations[3].result.type.kind == SOL_TYPE_APPLICATION);
    CHECK(compilation.contracts.obligations[4].kind == SOL_CONTRACT_ENSURES);
    CHECK(compilation.contracts.obligations[4].result.available);
    CHECK(compilation.contracts.obligations[4].result.type.kind == SOL_TYPE_INT64);
    CHECK(compilation.contracts.obligations[4].snapshot_count == 1);
    /* The `fails` lines: a guard with an entry-state condition, then an
       error pattern. */
    for (size_t index = 5; index < 7; ++index) {
        const SolObligation *line = &compilation.contracts.obligations[index];
        CHECK(line->kind == SOL_CONTRACT_FAILS);
        CHECK(line->owner_kind == SOL_CONTRACT_OWNER_ITEM && line->owner == 4);
        CHECK(!line->result.available);
        CHECK(line->snapshot_count == 0);
    }
    const SolObligation *guard = &compilation.contracts.obligations[5];
    const SolObligation *line = &compilation.contracts.obligations[6];
    CHECK(span_equals(&compilation.source, guard->span, "Failure.invalid when value < 0"));
    CHECK(guard->pattern == SOL_AST_NONE);
    CHECK(guard->error < compilation.syntax.expression_count);
    CHECK(guard->predicate < compilation.syntax.expression_count);
    if (guard->error < compilation.syntax.expression_count
        && guard->predicate < compilation.syntax.expression_count) {
        CHECK(span_equals(&compilation.source,
            compilation.syntax.expressions[guard->error].span, "Failure.invalid"));
        CHECK(span_equals(&compilation.source,
            compilation.syntax.expressions[guard->predicate].span, "value < 0"));
    }
    CHECK(span_equals(&compilation.source, line->span, "Failure"));
    CHECK(line->error == SOL_AST_NONE);
    CHECK(line->predicate == SOL_AST_NONE);
    CHECK(line->pattern < compilation.syntax.pattern_count);
    if (line->pattern < compilation.syntax.pattern_count) {
        CHECK(span_equals(&compilation.source,
            compilation.syntax.patterns[line->pattern].span, "Failure"));
    }
    CHECK(compilation.contracts.obligations[2].snapshot_count == 2);
    SolSnapshotId first = compilation.contracts.obligations[2].first_snapshot;
    CHECK(first + 1 < compilation.contracts.snapshot_count);
    if (first + 1 < compilation.contracts.snapshot_count) {
        CHECK(compilation.contracts.snapshots[first].id != compilation.contracts.snapshots[first + 1].id);
        CHECK(compilation.contracts.snapshots[first].type.kind == SOL_TYPE_INT64);
    }

    SolType wrapped = compilation.types.definitions[3];
    const SolTypeApplication *application = sol_type_application(&compilation.types, wrapped);
    CHECK(application != NULL);
    if (application != NULL) {
        const SolType *arguments = NULL;
        size_t argument_count = 0;
        CHECK(application->constructor == SOL_TYPE_CONSTRUCTOR_USER);
        CHECK(application->definition == 5);
        CHECK(sol_type_application_arguments(
            &compilation.types,
            wrapped,
            &arguments,
            &argument_count
        ));
        CHECK(argument_count == 2);
        if (arguments != NULL) {
            CHECK(arguments[0].kind == SOL_TYPE_INT64);
            CHECK(arguments[1].kind == SOL_TYPE_NOMINAL);
        }
    }

    bool found_definition = false;
    bool found_parameter = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const SolExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind != SOL_EXPR_PATH) continue;
        if (span_equals(&compilation.source, expression->as.name, "positive")
            && compilation.hir.resolutions[index].kind == SOL_RESOLUTION_DEFINITION) {
            found_definition = true;
        }
        if (span_equals(&compilation.source, expression->as.name, "value")
            && compilation.hir.resolutions[index].kind == SOL_RESOLUTION_LOCAL) {
            found_parameter = true;
        }
    }
    CHECK(found_definition);
    CHECK(found_parameter);
    free_compilation(&compilation);
}

static void test_member_contract_ownership(void) {
    static const char text[] =
        "module member_contracts\n"
        "capability Counter {\n"
        "    function next(delta: Int64) -> Int64 effects { pure }\n"
        "    requires { delta >= 0 }\n"
        "    ensures { result >= old(delta) }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 2);
    for (size_t index = 0; index < 2; ++index) {
        CHECK(compilation.contracts.obligations[index].owner_kind
            == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER);
        CHECK(compilation.contracts.obligations[index].owner == 0);
    }
    CHECK(compilation.contracts.obligations[1].result.available);
    CHECK(compilation.contracts.obligations[1].result.type.kind == SOL_TYPE_INT64);
    free_compilation(&compilation);
}

static void test_generic_contract_templates(void) {
    static const char text[] =
        "module generic_contracts\n"
        "enum Failure { invalid }\n"
        "function accepts<T>(value: T) -> Bool effects { pure } { return true }\n"
        "function identity<T>(value: T) -> T effects { pure }\n"
        "ensures { accepts(result) && accepts(old(value)) } { return value }\n"
        "function fallible<T>(value: T) -> T effects { fails<Failure> }\n"
        "ensures { accepts(result) && accepts(old(value)) } { return value }\n"
        "function first() -> Int64 effects { pure } { return identity(1) }\n"
        "function second() -> Text effects { pure } { return identity<Text>(\"x\") }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 2);
    CHECK(compilation.contracts.snapshot_count == 2);
    CHECK(compilation.contracts.obligations[0].result.type.kind == SOL_TYPE_PARAMETER);
    CHECK(compilation.contracts.obligations[1].result.type.kind == SOL_TYPE_PARAMETER);
    size_t identity_calls = 0;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        const SolCallInstantiation *instantiation = sol_type_call_instantiation(
            &compilation.types,
            expression
        );
        if (instantiation != NULL && instantiation->function == 2) ++identity_calls;
    }
    CHECK(identity_calls == 2);
    SolExprId generic_call = SOL_AST_NONE;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        if (sol_type_call_instantiation(&compilation.types, expression) != NULL) {
            generic_call = expression;
            break;
        }
    }
    CHECK(generic_call != SOL_AST_NONE);
    if (generic_call != SOL_AST_NONE) {
        size_t offset = compilation.types.call_instantiations[
            generic_call
        ].argument_offset;
        SolType argument = compilation.types.call_instantiation_arguments[offset];
        compilation.types.call_instantiation_arguments[offset]
            = (SolType){.kind = SOL_TYPE_BOOL};
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source,
            &compilation.syntax,
            &compilation.hir,
            &compilation.types,
            &compilation.effects,
            &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
        compilation.types.call_instantiation_arguments[offset] = argument;

        size_t count = compilation.types.call_instantiations[
            generic_call
        ].argument_count;
        compilation.types.call_instantiations[generic_call].argument_count = 0;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source,
            &compilation.syntax,
            &compilation.hir,
            &compilation.types,
            &compilation.effects,
            &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
        compilation.types.call_instantiations[generic_call].argument_count = count;
    }
    free_compilation(&compilation);
}

static void test_effect_row_call_contract_purity(void) {
    static const char text[] =
        "module row_contract\n"
        "function identity(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function read(value: Int64) -> Int64 effects { panic } { return value }\n"
        "function apply<effects E>(value: Int64, callback: function(Int64) -> Int64 effects E) -> Int64 effects { E } { return callback(value) }\n"
        "function sample(value: Int64) -> Int64 effects { pure }\n"
        "requires { apply(value, identity) == value, apply(value, read) == value }\n"
        "{ return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-002") == 1);
    CHECK(compilation.contracts.obligation_count == 2);
    SolExprId impure_call = SOL_AST_NONE;
    for (SolExprId expression = 0;
        expression < compilation.effects.call_instantiation_count;
        ++expression) {
        const SolEffectCallInstantiation *entry = sol_effect_call_instantiation(
            &compilation.effects, expression
        );
        if (entry != NULL && entry->row_count != 0) {
            impure_call = expression;
            break;
        }
    }
    CHECK(impure_call != SOL_AST_NONE);
    if (impure_call != SOL_AST_NONE) {
        size_t row_count = compilation.effects.call_instantiations[
            impure_call
        ].row_count;
        size_t row_total = compilation.effects.call_row_count;
        compilation.effects.call_instantiations[impure_call].row_count = 0;
        compilation.effects.call_row_count = 0;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source,
            &compilation.syntax,
            &compilation.hir,
            &compilation.types,
            &compilation.effects,
            &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
        compilation.effects.call_instantiations[impure_call].row_count = row_count;
        compilation.effects.call_row_count = row_total;

        compilation.effects.functions[2].effect_parameter = SOL_AST_NONE;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source,
            &compilation.syntax,
            &compilation.hir,
            &compilation.types,
            &compilation.effects,
            &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
        compilation.effects.functions[2].effect_parameter = 0;
    }
    free_compilation(&compilation);
}

static void test_signature_scope_boundaries(void) {
    static const char body_local[] =
        "module body_local\n"
        "function sample(value: Int64) -> Int64\n"
        "requires { hidden == value }\n"
        "{ let hidden = value\nreturn hidden }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, body_local));
    CHECK(has_diagnostic(&compilation, "SOL-RESOLVE-002"));
    free_compilation(&compilation);

    static const char fresh_conditions[] =
        "module fresh_conditions\n"
        "function sample() -> Int64 effects { pure }\n"
        "requires { { let temporary = true\ntemporary }, temporary }\n"
        "{ return 1 }\n";
    CHECK(compile_source(&compilation, fresh_conditions));
    CHECK(has_diagnostic(&compilation, "SOL-RESOLVE-002"));
    free_compilation(&compilation);

    static const char private_source[] =
        "module private_source\n"
        "capability Root {}\n"
        "capability Wrapper derives_from source: capability Root {\n"
        "    function value(argument: Int64) -> Int64 effects { pure }\n"
        "    requires { source == source }\n"
        "    { return argument }\n"
        "}\n";
    CHECK(compile_source(&compilation, private_source));
    CHECK(has_diagnostic(&compilation, "SOL-RESOLVE-002"));
    free_compilation(&compilation);
}

static void test_contract_type_errors(void) {
    static const char non_bool[] =
        "module non_bool\n"
        "function sample(value: Int64) -> Int64 effects { pure }\n"
        "requires { value } { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, non_bool));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-001"));
    free_compilation(&compilation);

    /* A `fails` pattern line needs a function that can fail. */
    static const char fails_without_failure[] =
        "module fails_without_failure\n"
        "function sample() -> Int64 effects { pure }\n"
        "fails { Int64, Bool } { return 1 }\n";
    CHECK(compile_source(&compilation, fails_without_failure));
    CHECK(diagnostic_count(&compilation, "SOL-FAIL-007") == 2);
    if (diagnostic_count(&compilation, "SOL-FAIL-007") == 2) {
        CHECK(span_equals(
            &compilation.source,
            compilation.diagnostics.items[0].span,
            "Int64"
        ));
        CHECK(span_equals(
            &compilation.source,
            compilation.diagnostics.items[1].span,
            "Bool"
        ));
    }
    free_compilation(&compilation);

    /* A line's pattern must be about one of the declared error types. */
    static const char fails_foreign_error[] =
        "module fails_foreign_error\n"
        "enum Failure { invalid }\n"
        "enum Other { missing }\n"
        "function sample() -> Int64 effects { fails<Failure> }\n"
        "fails { invalid, missing, Other } { return 1 }\n";
    CHECK(compile_source(&compilation, fails_foreign_error));
    CHECK(diagnostic_count(&compilation, "SOL-FAIL-007") == 2);
    free_compilation(&compilation);

    /* The condition and the error of a guard see the entry state only. */
    static const char fails_entry_state[] =
        "module fails_entry_state\n"
        "enum Failure { invalid }\n"
        "function sample(value: Int64) -> Int64 effects { fails<Failure> }\n"
        "fails {\n"
        "    Failure.invalid when result == 1, Failure.invalid when old(value) == 1\n"
        "} { return 1 }\n";
    CHECK(compile_source(&compilation, fails_entry_state));
    CHECK(diagnostic_count(&compilation, "SOL-PARSE-017") == 2);
    CHECK(!has_diagnostic(&compilation, "SOL-CONTRACT-003"));
    free_compilation(&compilation);
    static const char fails_entry_error[] =
        "module fails_entry_error\n"
        "function sample(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { result when value > 1, old(value) when value > 2 } { return 1 }\n";
    CHECK(compile_source(&compilation, fails_entry_error));
    CHECK(diagnostic_count(&compilation, "SOL-PARSE-017") == 2);
    CHECK(!has_diagnostic(&compilation, "SOL-CONTRACT-003"));
    free_compilation(&compilation);

    static const char fails_non_bool[] =
        "module fails_non_bool\n"
        "enum Failure { invalid }\n"
        "function sample(value: Int64) -> Int64 effects { fails<Failure> }\n"
        "fails { Failure.invalid when value } { return value }\n";
    CHECK(compile_source(&compilation, fails_non_bool));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-001"));
    free_compilation(&compilation);

    static const char old_forms[] =
        "module old_forms\n"
        "function sample(value: Int64) -> Int64 effects { pure }\n"
        "ensures { old(old(value)) == value, old(result) == value }\n"
        "{ return value }\n";
    CHECK(compile_source(&compilation, old_forms));
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-003") == 2);
    free_compilation(&compilation);

    static const char result_requires[] =
        "module result_requires\n"
        "function sample() -> Int64 effects { pure }\n"
        "requires { result == 1 } { return 1 }\n";
    CHECK(compile_source(&compilation, result_requires));
    CHECK(has_diagnostic(&compilation, "SOL-PARSE-017"));
    free_compilation(&compilation);
}

static void test_purity_and_effect_firewall(void) {
    static const char text[] =
        "module purity\n"
        "capability Clock {\n"
        "    function read() -> Int64 effects { clock.read<Self> }\n"
        "    function constant() -> Int64 effects { pure }\n"
        "}\n"
        "function inferred(value: Int64) -> Bool { return value >= 0 }\n"
        "function effectful(clock: capability Clock) -> Bool\n"
        "effects { clock.read<clock> } { return clock.read() >= 0 }\n"
        "function sample(\n"
        "    value: Int64, clock: capability Clock,\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Int64 effects { pure }\n"
        "requires {\n"
        "    inferred(value) && callback(value) && clock.constant() >= 0\n"
        "    effectful(clock)\n"
        "    clock.read() >= 0\n"
        "}\n"
        "{ return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (diagnostic_count(&compilation, "SOL-CONTRACT-002") != 2) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-002") == 2);
    CHECK(compilation.effects.functions != NULL);
    if (compilation.effects.functions != NULL) {
        CHECK(compilation.effects.functions[3].count == 0);
    }
    CHECK(compilation.contracts.obligation_count == 3);
    free_compilation(&compilation);

    static const char forbidden[] =
        "module forbidden\n"
        "enum Failure { invalid }\n"
        "function sample() -> Bool effects { pure }\n"
        "requires { if true { true } else { return true } }\n"
        "ensures { if result { true } else { return true } }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, forbidden));
    if (diagnostic_count(&compilation, "SOL-CONTRACT-002") != 2) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-002") == 2);
    free_compilation(&compilation);

    /* A predicate cannot fail: neither by calling something that can, in
       any of the three clauses, nor by a `fail` of its own. */
    static const char failing_predicates[] =
        "module failing_predicates\n"
        "enum Failure { invalid }\n"
        "function fallible() -> Bool effects { fails<Failure> } { return true }\n"
        "function sample() -> Bool effects { fails<Failure> }\n"
        "requires { try fallible() == true }\n"
        "ensures { try fallible() recover { invalid => false } }\n"
        "fails { Failure.invalid when try fallible() }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, failing_predicates));
    if (diagnostic_count(&compilation, "SOL-FAIL-008") != 3) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "SOL-FAIL-008") == 3);
    free_compilation(&compilation);

    /* Nor can a contract expression call something that takes an inout
       argument: not in requires, nor in the condition or the error of a
       guard. */
    static const char inout_predicates[] =
        "module inout_predicates\n"
        "function bump(v: inout Int64) -> Bool { v = v + 1\nreturn true }\n"
        "function next(v: inout Int64) -> Int64 { v = v + 1\nreturn v }\n"
        "function sample(x: inout Int64) -> Int64 effects { fails<Int64> }\n"
        "requires { bump(inout x) }\n"
        "fails { 1 when bump(inout x), next(inout x) when x > 0 }\n"
        "{ return x }\n";
    CHECK(compile_source(&compilation, inout_predicates));
    if (diagnostic_count(&compilation, "SOL-CONTRACT-002") != 3) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-002") == 3);
    CHECK(compilation.diagnostics.count == 3);
    free_compilation(&compilation);

    static const char fail_in_predicate[] =
        "module fail_in_predicate\n"
        "enum Failure { invalid }\n"
        "function sample() -> Bool effects { fails<Failure> }\n"
        "requires { if true { true } else { fail Failure.invalid } }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, fail_in_predicate));
    CHECK(has_diagnostic(&compilation, "SOL-PARSE-022"));
    free_compilation(&compilation);

    static const char handler[] =
        "module contract_handler\n"
        "capability Source { function read() -> Bool effects { service.read<Self> } }\n"
        "capability Provider { function read() -> Bool effects { pure } }\n"
        "function sample(\n"
        "    source: capability Source, provider: capability Provider,\n"
        ") -> Bool effects { pure }\n"
        "requires { handle service.read<source> with provider { true } }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, handler));
    CHECK(diagnostic_count(&compilation, "SOL-CONTRACT-002") == 1);
    free_compilation(&compilation);
}

static bool tables_equal(
    const SolContractTable *left,
    const SolContractTable *right
) {
    if (left->obligation_count != right->obligation_count
        || left->snapshot_count != right->snapshot_count) return false;
    for (size_t index = 0; index < left->obligation_count; ++index) {
        const SolObligation *a = &left->obligations[index];
        const SolObligation *b = &right->obligations[index];
        if (a->id != b->id || a->condition != b->condition
            || a->owner_kind != b->owner_kind || a->owner != b->owner
            || a->kind != b->kind || a->pattern != b->pattern
            || a->predicate != b->predicate || a->error != b->error
            || a->span.start != b->span.start || a->span.end != b->span.end
            || a->predicate_type.kind != b->predicate_type.kind
            || a->predicate_type.definition != b->predicate_type.definition
            || a->result.available != b->result.available
            || a->result.type.kind != b->result.type.kind
            || a->result.type.definition != b->result.type.definition
            || a->first_snapshot != b->first_snapshot
            || a->snapshot_count != b->snapshot_count) return false;
    }
    for (size_t index = 0; index < left->snapshot_count; ++index) {
        const SolSnapshot *a = &left->snapshots[index];
        const SolSnapshot *b = &right->snapshots[index];
        if (a->id != b->id || a->obligation != b->obligation
            || a->old_expression != b->old_expression || a->operand != b->operand
            || a->type.kind != b->type.kind || a->type.definition != b->type.definition) {
            return false;
        }
    }
    return true;
}

static void test_table_determinism_and_malformed_input(void) {
    static const char text[] =
        "module deterministic\n"
        "enum Failure { invalid }\n"
        "function sample(value: Int64, hint: Outcome<Int64, Failure>) -> Int64\n"
        "effects { fails<Failure> }\n"
        "requires { value >= 0 }\n"
        "ensures { result == old(value) }\n"
        "fails { Failure.invalid when value > 100, Failure }\n"
        "{ return value }\n"
        "enum Outcome<T, E> { ok(value: T), err(error: E) }\n";
    TestCompilation first;
    TestCompilation second;
    CHECK(compile_source(&first, text));
    CHECK(compile_source(&second, text));
    CHECK(!sol_diagnostics_has_errors(&first.diagnostics));
    CHECK(!sol_diagnostics_has_errors(&second.diagnostics));
    CHECK(tables_equal(&first.contracts, &second.contracts));

    TestCompilation malformed;
    CHECK(compile_source(&malformed, text));
    CHECK(!sol_diagnostics_has_errors(&malformed.diagnostics));
    /* Only a `fails` line carries an error pattern. */
    CHECK(malformed.syntax.contract_condition_count == 4);
    CHECK(malformed.syntax.contract_conditions[0].pattern == SOL_AST_NONE);
    CHECK(malformed.syntax.contract_conditions[2].pattern == SOL_AST_NONE);
    CHECK(malformed.syntax.contract_conditions[2].error != SOL_AST_NONE);
    CHECK(malformed.syntax.contract_conditions[3].pattern != SOL_AST_NONE);
    malformed.syntax.contract_conditions[0].pattern
        = malformed.syntax.contract_conditions[3].pattern;
    sol_contract_table_free(&malformed.contracts);
    sol_effect_table_free(&malformed.effects);
    sol_type_table_free(&malformed.types);
    sol_contract_table_init(&malformed.contracts);
    sol_effect_table_init(&malformed.effects);
    sol_type_table_init(&malformed.types);
    sol_diagnostics_free(&malformed.diagnostics);
    sol_diagnostics_init(&malformed.diagnostics);
    CHECK(!sol_type_check(
        &malformed.source,
        &malformed.syntax,
        &malformed.hir,
        &malformed.types,
        &malformed.diagnostics
    ));
    CHECK(has_diagnostic(&malformed, "SOL-INTERNAL-003"));
    malformed.syntax.contract_conditions[0].pattern = SOL_AST_NONE;
    free_compilation(&malformed);

    sol_contract_table_free(&first.contracts);
    sol_contract_table_init(&first.contracts);
    SolContractClauseId owner = first.syntax.contract_conditions[0].owner_clause;
    first.syntax.contract_conditions[0].owner_clause = first.syntax.contract_clause_count;
    sol_diagnostics_free(&first.diagnostics);
    sol_diagnostics_init(&first.diagnostics);
    CHECK(!sol_contract_lower(
        &first.source,
        &first.syntax,
        &first.hir,
        &first.types,
        &first.effects,
        &first.contracts,
        &first.diagnostics
    ));
    CHECK(has_diagnostic(&first, "SOL-INTERNAL-005"));
    first.syntax.contract_conditions[0].owner_clause = owner;

    sol_contract_table_free(&first.contracts);
    sol_contract_table_init(&first.contracts);
    /*
     * Malformed `fails` structure: a pattern or an error on a requires
     * condition, a pattern line without its pattern, with one out of range,
     * with a condition or with an error, a guard with a pattern, without its
     * condition or with its error out of range, a condition dropped from a
     * clause that needs one, and a `fails` clause relabelled as ensures.
     */
    SolContractCondition *requires_line = &first.syntax.contract_conditions[0];
    SolContractCondition *guard_line = &first.syntax.contract_conditions[2];
    SolContractCondition *pattern_line = &first.syntax.contract_conditions[3];
    SolPatternId line_pattern = pattern_line->pattern;
    SolExprId guard_error = guard_line->error;
    SolExprId guard_condition = guard_line->expression;
    SolExprId requires_predicate = requires_line->expression;
    SolContractClauseId fails_clause = guard_line->owner_clause;
    for (size_t corruption = 0; corruption < 11; ++corruption) {
        if (corruption == 0) requires_line->pattern = line_pattern;
        if (corruption == 1) pattern_line->pattern = SOL_AST_NONE;
        if (corruption == 2) pattern_line->pattern = first.syntax.pattern_count;
        if (corruption == 3) requires_line->expression = SOL_AST_NONE;
        if (corruption == 4) {
            first.syntax.contract_clauses[fails_clause].kind = SOL_CONTRACT_ENSURES;
        }
        if (corruption == 5) requires_line->error = guard_error;
        if (corruption == 6) pattern_line->expression = guard_condition;
        if (corruption == 7) pattern_line->error = guard_error;
        if (corruption == 8) guard_line->pattern = line_pattern;
        if (corruption == 9) guard_line->expression = SOL_AST_NONE;
        if (corruption == 10) guard_line->error = first.syntax.expression_count;
        sol_contract_table_free(&first.contracts);
        sol_contract_table_init(&first.contracts);
        sol_diagnostics_free(&first.diagnostics);
        sol_diagnostics_init(&first.diagnostics);
        CHECK(!sol_contract_lower(
            &first.source,
            &first.syntax,
            &first.hir,
            &first.types,
            &first.effects,
            &first.contracts,
            &first.diagnostics
        ));
        CHECK(has_diagnostic(&first, "SOL-INTERNAL-005"));
        if (!has_diagnostic(&first, "SOL-INTERNAL-005")) {
            fprintf(stderr, "contract corruption %zu was accepted\n", corruption);
        }
        requires_line->pattern = SOL_AST_NONE;
        requires_line->error = SOL_AST_NONE;
        requires_line->expression = requires_predicate;
        pattern_line->pattern = line_pattern;
        pattern_line->expression = SOL_AST_NONE;
        pattern_line->error = SOL_AST_NONE;
        guard_line->pattern = SOL_AST_NONE;
        guard_line->expression = guard_condition;
        guard_line->error = guard_error;
        first.syntax.contract_clauses[fails_clause].kind = SOL_CONTRACT_FAILS;
    }

    sol_contract_table_free(&first.contracts);
    sol_contract_table_init(&first.contracts);
    sol_diagnostics_free(&first.diagnostics);
    sol_diagnostics_init(&first.diagnostics);
    CHECK(first.types.type_application_count != 0);
    SolType argument = first.types.type_application_arguments[0];
    first.types.type_application_arguments[0] = (SolType){
        .kind = SOL_TYPE_APPLICATION,
        .definition = 0,
    };
    CHECK(!sol_contract_lower(
        &first.source,
        &first.syntax,
        &first.hir,
        &first.types,
        &first.effects,
        &first.contracts,
        &first.diagnostics
    ));
    CHECK(has_diagnostic(&first, "SOL-INTERNAL-005"));
    first.types.type_application_arguments[0] = argument;
    free_compilation(&first);
    free_compilation(&second);
}

static void test_trait_method_contract_purity(void) {
    static const char pure[] =
        "module pure_method\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"ok\" } }\n"
        "function checked(value: Int64) -> Text effects { pure } requires { value.show() == value.show() } { return value.show() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, pure));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolExprId method_call = SOL_AST_NONE;
    for (SolExprId expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        if (sol_type_method_resolution(&compilation.types, expression) != NULL) {
            method_call = expression;
            break;
        }
    }
    CHECK(method_call != SOL_AST_NONE);
    if (method_call != SOL_AST_NONE) {
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        compilation.types.method_resolutions[method_call].requirement
            = compilation.syntax.trait_method_count;
        CHECK(!sol_contract_lower(
            &compilation.source, &compilation.syntax, &compilation.hir,
            &compilation.types, &compilation.effects, &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
    }
    free_compilation(&compilation);

    static const char forged_selection[] =
        "module forged_contract_method\n"
        "trait Load {\n"
        " function load(self: Self) -> Text effects { panic }\n"
        " function cached(self: Self) -> Text effects { pure }\n"
        "}\n"
        "implementation Load for Int64 {\n"
        " function load(self: Self) -> Text effects { panic } { return \"loaded\" }\n"
        " function cached(self: Self) -> Text effects { pure } { return \"cached\" }\n"
        "}\n"
        "function checked(value: Int64) -> Text effects { panic } requires { true } { return value.load() }\n";
    CHECK(compile_source(&compilation, forged_selection));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    method_call = SOL_AST_NONE;
    for (SolExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (sol_type_method_resolution(&compilation.types, expression) != NULL) {
            method_call = expression;
            break;
        }
    }
    CHECK(method_call != SOL_AST_NONE);
    if (method_call != SOL_AST_NONE) {
        SolTraitMethodId pure = compilation.syntax.items[1].first_trait_method;
        pure = compilation.syntax.trait_methods[pure].next;
        CHECK(pure != SOL_AST_NONE);
        compilation.types.method_resolutions[method_call].method = pure;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source, &compilation.syntax, &compilation.hir,
            &compilation.types, &compilation.effects, &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
    }
    free_compilation(&compilation);

    static const char effectful[] =
        "module effectful_method\n"
        "trait Load { function load(self: Self) -> Text effects { panic } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { panic } { return \"ok\" } }\n"
        "function checked(value: Int64) -> Text effects { panic } requires { value.load() == value.load() } { return value.load() }\n";
    CHECK(compile_source(&compilation, effectful));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-002"));
    free_compilation(&compilation);
}

static void test_refinement_contracts_and_distinct_construction(void) {
    static const char valid[] =
        "module refined_contract\n"
        "type Positive = refined Int64 where self > 0\n"
        "type Identity<T> = refined T where true\n"
        "type Meter = distinct Int64\n"
        "function retain(value: Identity<Int64>) -> Identity<Int64> { return value }\n"
        "function same(value: Int64) -> Bool effects { pure }\n"
        "requires { Meter(value) == Meter(value) } { return true }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    /* Generic refinement predicates remain declaration templates, not call-site obligations. */
    CHECK(compilation.contracts.obligation_count == 3);
    CHECK(compilation.contracts.obligations[0].owner_kind == SOL_CONTRACT_OWNER_TYPE);
    CHECK(compilation.contracts.obligations[0].owner == 0);
    CHECK(compilation.contracts.obligations[0].predicate_type.kind == SOL_TYPE_BOOL);
    CHECK(!compilation.contracts.obligations[0].result.available);
    CHECK(compilation.contracts.obligations[0].snapshot_count == 0);
    size_t constructions = 0;
    for (SolExprId expression = 0;
        expression < compilation.types.construction_count;
        ++expression) {
        if (sol_type_construction(&compilation.types, expression) != NULL) ++constructions;
    }
    CHECK(constructions == 2);

    SolContractOwnerKind owner_kind = compilation.syntax.contract_clauses[0].owner_kind;
    compilation.syntax.contract_clauses[0].owner_kind = SOL_CONTRACT_OWNER_ITEM;
    sol_contract_table_free(&compilation.contracts);
    sol_contract_table_init(&compilation.contracts);
    sol_diagnostics_free(&compilation.diagnostics);
    sol_diagnostics_init(&compilation.diagnostics);
    CHECK(!sol_contract_lower(
        &compilation.source, &compilation.syntax, &compilation.hir,
        &compilation.types, &compilation.effects, &compilation.contracts,
        &compilation.diagnostics
    ));
    CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
    compilation.syntax.contract_clauses[0].owner_kind = owner_kind;

    SolExprId construction = SOL_AST_NONE;
    for (SolExprId expression = 0;
        expression < compilation.types.construction_count;
        ++expression) {
        if (sol_type_construction(&compilation.types, expression) != NULL) {
            construction = expression;
            break;
        }
    }
    CHECK(construction != SOL_AST_NONE);
    if (construction != SOL_AST_NONE) {
        SolDefId definition = compilation.types.constructions[construction].definition;
        compilation.types.constructions[construction].definition = 0;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(!sol_contract_lower(
            &compilation.source, &compilation.syntax, &compilation.hir,
            &compilation.types, &compilation.effects, &compilation.contracts,
            &compilation.diagnostics
        ));
        CHECK(has_diagnostic(&compilation, "SOL-INTERNAL-005"));
        compilation.types.constructions[construction].definition = definition;
    }
    free_compilation(&compilation);

    static const char non_bool[] =
        "module refined_non_bool\n"
        "type Invalid = refined Int64 where self\n";
    CHECK(compile_source(&compilation, non_bool));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-001"));
    free_compilation(&compilation);

    static const char effectful[] =
        "module refined_effectful\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "type Invalid = refined Int64 where read() > 0\n";
    CHECK(compile_source(&compilation, effectful));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-002"));
    free_compilation(&compilation);

    static const char old_unavailable[] =
        "module refined_old\n"
        "type Invalid = refined Int64 where old(self) == self\n";
    CHECK(compile_source(&compilation, old_unavailable));
    CHECK(has_diagnostic(&compilation, "SOL-PARSE-017"));
    free_compilation(&compilation);

    static const char result_unavailable[] =
        "module refined_result\n"
        "type Invalid = refined Int64 where self == result\n";
    CHECK(compile_source(&compilation, result_unavailable));
    CHECK(has_diagnostic(&compilation, "SOL-PARSE-017"));
    free_compilation(&compilation);
}

static void test_function_valued_distinct_construction(void) {
    static const char text[] =
        "module function_distinct_contract\n"
        "type Callback = distinct function(Int64) -> Int64 effects { pure }\n"
        "function source(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function make() -> Callback effects { pure }\n"
        "requires { source(1) == 1 } { return Callback(source) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_coercion_count == 1);
    CHECK(compilation.contracts.obligation_count == 1);
    free_compilation(&compilation);
}

static void test_loops_forbidden_in_predicates(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_contract\n"
        "function bad() -> Bool requires { loop { break } true } { return true }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module loop_refinement\n"
        "type Bad = refined Int64 where loop { break }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_mutation_forbidden_in_predicates(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module mutable_contract\n"
        "function bad() -> Bool requires { var value = true value = false value } "
        "{ return true }\n"));
    CHECK(has_diagnostic(&compilation, "SOL-PARSE-011"));
    free_compilation(&compilation);
    CHECK(compile_source(&compilation,
        "module nested_mutable_contract\n"
        "function bad() -> Bool requires { if true { let value = true\nvalue } "
        "else { true } } { return true }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolStatement *nested = NULL;
    for (size_t index = 0; index < compilation.syntax.statement_count; ++index) {
        SolStatement *statement = &compilation.syntax.statements[index];
        if (statement->kind == SOL_STATEMENT_LET && statement->next != SOL_AST_NONE) {
            nested = statement;
            break;
        }
    }
    CHECK(nested != NULL);
    if (nested != NULL) {
        nested->kind = SOL_STATEMENT_VAR;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        sol_diagnostics_free(&compilation.diagnostics);
        sol_diagnostics_init(&compilation.diagnostics);
        CHECK(sol_contract_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.diagnostics));
        CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-002"));
        nested->kind = SOL_STATEMENT_LET;
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bounded_contract\n"
        "function bad() -> Bool requires { var value: Bool value = true "
        "value += true value } { return true }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_loop_proof_templates_and_termination(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_templates\n"
        "function run(flag: Bool) -> () effects { pure } { while flag "
        "invariant { flag, true } decreases { 1 } { break } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.loop_obligation_count == 6);
    SolLoopObligationKind expected[] = {
        SOL_LOOP_OBLIGATION_INVARIANT_ENTRY,
        SOL_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        SOL_LOOP_OBLIGATION_INVARIANT_ENTRY,
        SOL_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
        SOL_LOOP_OBLIGATION_DECREASES_STRICT,
    };
    for (size_t index = 0;
        index < compilation.contracts.loop_obligation_count;
        ++index) {
        const SolLoopObligation *obligation
            = &compilation.contracts.loop_obligations[index];
        CHECK(obligation->id == index);
        CHECK(obligation->kind == expected[index]);
        CHECK(obligation->expression < compilation.syntax.expression_count);
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module forged_loop_owner\n"
        "function first(flag: Bool) -> () effects { pure } "
            "{ while flag decreases { 1 } { break } }\n"
        "function second(flag: Bool) -> () effects { pure } "
            "{ while flag decreases { 1 } { break } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolStatementId first_loop = SOL_AST_NONE;
    for (SolStatementId statement = 0;
        statement < compilation.types.loop_fact_count; ++statement) {
        if (compilation.types.loop_facts[statement].is_loop) {
            first_loop = statement;
            break;
        }
    }
    CHECK(first_loop != SOL_AST_NONE);
    if (first_loop != SOL_AST_NONE) {
        SolDefId owner = compilation.types.loop_facts[first_loop].owner;
        compilation.types.loop_facts[first_loop].owner = owner == 0 ? 1 : 0;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        CHECK(!sol_contract_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.diagnostics));
        compilation.types.loop_facts[first_loop].owner = owner;
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module missing_decreases\n"
        "function run(flag: Bool) -> () effects { pure } "
        "{ while flag { continue } }\n"));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module divergence_policy\n"
        "function diverging(flag: Bool) -> () effects { diverge } "
        "{ while flag { continue } }\n"
        "function finite() -> () effects { pure } { loop { break } }\n"
        "function unreachable_loop() -> () effects { pure } "
        "{ return ()\nloop { continue } }\n"));
    CHECK(!has_diagnostic(&compilation, "SOL-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module symbolic_policy\n"
        "function run<effects E>(callback: function() -> () effects E, flag: Bool) "
        "-> () effects { E } { callback()\nwhile flag { continue } }\n"));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module loop_firewall\n"
        "function noisy() -> Bool effects { panic } { return true }\n"
        "function run() -> () effects { pure } "
        "{ loop invariant { noisy() } { break } }\n"));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-002"));
    free_compilation(&compilation);
}

static void test_tuple_contract_purity_and_metadata(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module tuple_contracts\n"
        "function valid(value: (Int64, Bool)) -> Bool "
            "requires { (value.0, value.1) == (1, true) } { return true }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolExprId projection = SOL_AST_NONE;
    for (SolExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.types.tuple_projections[expression] != SOL_AST_NONE) {
            projection = expression;
            break;
        }
    }
    CHECK(projection != SOL_AST_NONE);
    if (projection != SOL_AST_NONE) {
        compilation.types.tuple_projections[projection] = 1;
        sol_contract_table_free(&compilation.contracts);
        sol_contract_table_init(&compilation.contracts);
        CHECK(!sol_contract_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.diagnostics));
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_contract_effect\n"
        "function noisy() -> Int64 effects { panic } { return 1 }\n"
        "function bad() -> Bool requires { (noisy(), true).0 == 1 } { return true }\n"));
    CHECK(has_diagnostic(&compilation, "SOL-CONTRACT-002"));
    free_compilation(&compilation);
}

static void test_match_guard_contract_traversal(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module guard_contracts\n"
        "function check(value: Bool) -> Bool effects { pure }\n"
        "ensures { match value { true if old(value) => true, true => true, false => true } }\n"
        "{ return value }\n"));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.snapshot_count == 1);
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module guard_pattern_metadata\n"
        "enum Box { box(value: (Bool, Int64)), }\n"
        "function check(value: Box) -> Bool effects { pure }\n"
        "requires { match value { box((true, _)) => true, box((false, _)) => true } }\n"
        "{ return true }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    size_t *ordinals = compilation.types.pattern_tuple_ordinals;
    compilation.types.pattern_tuple_ordinals = NULL;
    sol_contract_table_free(&compilation.contracts);
    sol_contract_table_init(&compilation.contracts);
    CHECK(!sol_contract_lower(&compilation.source, &compilation.syntax,
        &compilation.hir, &compilation.types, &compilation.effects,
        &compilation.contracts, &compilation.diagnostics));
    compilation.types.pattern_tuple_ordinals = ordinals;
    free_compilation(&compilation);
}

/* Checks one source file through contract lowering the way every real
   compilation does, with the standard prelude appended by the package loader
   (lists and maps are prelude types). Returns how many diagnostics have
   code, or for a NULL code whether there is any error; renders them then. */
static size_t prelude_code_count(const char *text, const char *code) {
    SolPackage package;
    SolDiagnostics diagnostics;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    sol_hir_module_init(&hir);
    sol_type_table_init(&types);
    sol_effect_table_init(&effects);
    sol_contract_table_init(&contracts);
    const char *const paths[] = {"data.sol"};
    const char *const texts[] = {text};
    char error[256] = "";
    bool loaded = sol_package_load_texts(&package, "data.sol", false, 1, paths, texts,
        &diagnostics, error, sizeof(error));
    CHECK(loaded);
    if (loaded && !sol_diagnostics_has_errors(&diagnostics)
        && sol_hir_lower(&package.source, &package.syntax, &hir, &diagnostics)
        && !sol_diagnostics_has_errors(&diagnostics)
        && sol_type_check(&package.source, &package.syntax, &hir, &types, &diagnostics)
        && !sol_diagnostics_has_errors(&diagnostics)
        && sol_effect_check(&package.source, &package.syntax, &hir, &types, &effects,
            &diagnostics)
        && !sol_diagnostics_has_errors(&diagnostics)) {
        (void)sol_contract_lower(&package.source, &package.syntax, &hir, &types, &effects,
            &contracts, &diagnostics);
    }
    size_t count = 0;
    if (code == NULL) {
        count = sol_diagnostics_has_errors(&diagnostics) ? 1 : 0;
        if (count != 0) sol_package_diagnostics_render_human(stderr, &package, &diagnostics);
    } else {
        for (size_t index = 0; index < diagnostics.count; ++index) {
            count += strcmp(diagnostics.items[index].code, code) == 0;
        }
    }
    sol_contract_table_free(&contracts);
    sol_effect_table_free(&effects);
    sol_type_table_free(&types);
    sol_hir_module_free(&hir);
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
    return count;
}

/* Quantifiers are pure predicates usable in contracts; `for` loops end by
   construction. */
static void test_quantifiers_and_for_loops(void) {
    CHECK(prelude_code_count(
        "module sorted\n"
        "function insert(xs: List<Int64>, x: Int64) -> List<Int64>\n"
        "effects { pure }\n"
        "requires { all i in 1 .. length(xs) { xs[i - 1] <= xs[i] } }\n"
        "ensures {\n"
        "    length(result) == length(xs) + 1\n"
        "    any y in result { y == x }\n"
        "    count y in result { y == x } >= 1\n"
        "    sum y in result { y } == sum y in xs { y } + x\n"
        "}\n"
        "{ return xs + [x] }\n"
        "function bump(values: inout List<Int64>, by: Int64) -> () effects { pure }\n"
        "ensures { all i in 0 .. length(values) { values[i] == old(values)[i] + by } }\n"
        "{ for i in 0 .. length(values) { values[i] += by } }\n"
        "function positive(m: Map<Text, Int64>) -> Bool effects { pure }\n"
        "requires { all (k, v) in m { v > 0 } }\n"
        "{ return true }\n", NULL) == 0);

    /* The body of a quantifier is pure, also in ordinary code. */
    CHECK(prelude_code_count(
        "module impure\n"
        "capability Console {\n"
        "    function write(value: Text) -> Bool effects { console.write<Self> }\n"
        "}\n"
        "function f(c: capability Console, xs: List<Text>) -> Bool "
        "effects { console.write<c> } { return all x in xs { c.write(x) } }\n",
        "SOL-EFFECT-010") != 0);
    CHECK(prelude_code_count(
        "module inout_call\n"
        "function g(xs: inout List<Int64>) -> Bool effects { pure } { return true }\n"
        "function f(xs: List<Int64>) -> Bool effects { pure } "
        "{ var ys = xs\nreturn any x in xs { g(inout ys) } }\n",
        "SOL-EFFECT-010") != 0);
    /* `old(...)` cannot read a name the quantifier binds. */
    CHECK(prelude_code_count(
        "module old_bound\n"
        "function bump(values: inout List<Int64>) -> () effects { pure }\n"
        "ensures { all i in 0 .. length(values) { values[i] == old(values[i]) + 1 } }\n"
        "{ for i in 0 .. length(values) { values[i] += 1 } }\n",
        "SOL-CONTRACT-003") != 0);

    /* `for` loops need neither `decreases` nor `diverge`. */
    CHECK(prelude_code_count(
        "module bounded\n"
        "function total(xs: List<Int64>, m: Map<Text, Int64>) -> Int64 effects { pure } {\n"
        "    var n = 0\n"
        "    for x in xs { for (k, v) in m { n += x + v } }\n"
        "    for i in 0 .. 10 { if i == 5 { break }\nn += i }\n"
        "    return n\n"
        "}\n", NULL) == 0);
    /* A `while` inside a `for` still needs a measure, or `diverge`. */
    CHECK(prelude_code_count(
        "module unmeasured\n"
        "function total(xs: List<Int64>) -> Int64 effects { pure } {\n"
        "    var n = 0\n"
        "    for x in xs { var i = 0\nwhile i < x { i += 1 }\nn += i }\n"
        "    return n\n"
        "}\n", "SOL-CONTRACT-006") != 0);
    CHECK(prelude_code_count(
        "module measured\n"
        "function total(xs: List<Int64>) -> Int64 effects { pure } {\n"
        "    var n = 0\n"
        "    for x in xs { var i = 0\nwhile i < x decreases { x - i } { i += 1 }\nn += i }\n"
        "    return n\n"
        "}\n", NULL) == 0);
    CHECK(prelude_code_count(
        "module divergent\n"
        "function total(xs: List<Int64>) -> Int64 effects { diverge } {\n"
        "    var n = 0\n"
        "    for x in xs { var i = 0\nwhile i < x { i += 1 }\nn += i }\n"
        "    return n\n"
        "}\n", NULL) == 0);
}

int main(void) {
    test_match_guard_contract_traversal();
    test_tuple_contract_purity_and_metadata();
    test_obligations_result_and_snapshots();
    test_member_contract_ownership();
    test_generic_contract_templates();
    test_effect_row_call_contract_purity();
    test_signature_scope_boundaries();
    test_contract_type_errors();
    test_purity_and_effect_firewall();
    test_table_determinism_and_malformed_input();
    test_trait_method_contract_purity();
    test_refinement_contracts_and_distinct_construction();
    test_function_valued_distinct_construction();
    test_loops_forbidden_in_predicates();
    test_mutation_forbidden_in_predicates();
    test_loop_proof_templates_and_termination();
    test_quantifiers_and_for_loops();
    if (failures != 0) {
        fprintf(stderr, "%d contract test failure(s)\n", failures);
        return 1;
    }
    puts("contract tests passed");
    return 0;
}
