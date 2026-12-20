#include "bone/contract.h"
#include "bone/diagnostic.h"
#include "bone/effectcheck.h"
#include "bone/hir.h"
#include "bone/lexer.h"
#include "bone/package.h"
#include "bone/parser.h"
#include "bone/source.h"
#include "bone/typecheck.h"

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
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree syntax;
    BoneHirModule hir;
    BoneTypeTable types;
    BoneEffectTable effects;
    BoneContractTable contracts;
} TestCompilation;

static bool compile_source(TestCompilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    bone_tokens_init(&compilation->tokens);
    bone_diagnostics_init(&compilation->diagnostics);
    bone_syntax_tree_init(&compilation->syntax);
    bone_hir_module_init(&compilation->hir);
    bone_type_table_init(&compilation->types);
    bone_effect_table_init(&compilation->effects);
    bone_contract_table_init(&compilation->contracts);
    if (!bone_source_from_text(&compilation->source, "contracts.bone", text)
        || !bone_lex(&compilation->source, &compilation->tokens, &compilation->diagnostics)
        || !bone_parse(
            &compilation->source,
            &compilation->tokens,
            &compilation->syntax,
            &compilation->diagnostics
        )) {
        return false;
    }
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!bone_hir_lower(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->diagnostics
    )) return false;
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!bone_type_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->diagnostics
    )) return false;
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) return true;
    if (!bone_effect_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->effects,
        &compilation->diagnostics
    )) return false;
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) return true;
    return bone_contract_lower(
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
    bone_contract_table_free(&compilation->contracts);
    bone_effect_table_free(&compilation->effects);
    bone_type_table_free(&compilation->types);
    bone_hir_module_free(&compilation->hir);
    bone_syntax_tree_free(&compilation->syntax);
    bone_diagnostics_free(&compilation->diagnostics);
    bone_tokens_free(&compilation->tokens);
    bone_source_free(&compilation->source);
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

static bool span_equals(const BoneSource *source, BoneSpan span, const char *text) {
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
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 7);
    CHECK(compilation.contracts.snapshot_count == 4);
    for (size_t index = 0; index < compilation.contracts.obligation_count; ++index) {
        const BoneObligation *obligation = &compilation.contracts.obligations[index];
        CHECK(obligation->id == (BoneObligationId)index);
        CHECK(obligation->condition == index);
        CHECK(obligation->predicate_type.kind == BONE_TYPE_BOOL);
        /* Only a `fails` line has an error or an error pattern: a guard has
           its error and its condition, a pattern line its pattern alone. */
        if (obligation->kind != BONE_CONTRACT_FAILS) {
            CHECK(obligation->pattern == BONE_AST_NONE);
            CHECK(obligation->error == BONE_AST_NONE);
            CHECK(obligation->predicate != BONE_AST_NONE);
        } else if (obligation->pattern == BONE_AST_NONE) {
            CHECK(obligation->error != BONE_AST_NONE);
            CHECK(obligation->predicate != BONE_AST_NONE);
        } else {
            CHECK(obligation->error == BONE_AST_NONE);
            CHECK(obligation->predicate == BONE_AST_NONE);
        }
        CHECK(obligation->span.start < obligation->span.end);
    }
    CHECK(!compilation.contracts.obligations[0].result.available);
    CHECK(compilation.contracts.obligations[1].result.available);
    CHECK(compilation.contracts.obligations[1].result.type.kind == BONE_TYPE_INT64);
    CHECK(compilation.contracts.obligations[2].result.available);
    CHECK(compilation.contracts.obligations[2].result.type.kind == BONE_TYPE_INT64);
    CHECK(compilation.contracts.obligations[3].result.available);
    CHECK(compilation.contracts.obligations[3].result.type.kind == BONE_TYPE_APPLICATION);
    CHECK(compilation.contracts.obligations[4].kind == BONE_CONTRACT_ENSURES);
    CHECK(compilation.contracts.obligations[4].result.available);
    CHECK(compilation.contracts.obligations[4].result.type.kind == BONE_TYPE_INT64);
    CHECK(compilation.contracts.obligations[4].snapshot_count == 1);
    /* The `fails` lines: a guard with an entry-state condition, then an
       error pattern. */
    for (size_t index = 5; index < 7; ++index) {
        const BoneObligation *line = &compilation.contracts.obligations[index];
        CHECK(line->kind == BONE_CONTRACT_FAILS);
        CHECK(line->owner_kind == BONE_CONTRACT_OWNER_ITEM && line->owner == 4);
        CHECK(!line->result.available);
        CHECK(line->snapshot_count == 0);
    }
    const BoneObligation *guard = &compilation.contracts.obligations[5];
    const BoneObligation *line = &compilation.contracts.obligations[6];
    CHECK(span_equals(&compilation.source, guard->span, "Failure.invalid when value < 0"));
    CHECK(guard->pattern == BONE_AST_NONE);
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
    CHECK(line->error == BONE_AST_NONE);
    CHECK(line->predicate == BONE_AST_NONE);
    CHECK(line->pattern < compilation.syntax.pattern_count);
    if (line->pattern < compilation.syntax.pattern_count) {
        CHECK(span_equals(&compilation.source,
            compilation.syntax.patterns[line->pattern].span, "Failure"));
    }
    CHECK(compilation.contracts.obligations[2].snapshot_count == 2);
    BoneSnapshotId first = compilation.contracts.obligations[2].first_snapshot;
    CHECK(first + 1 < compilation.contracts.snapshot_count);
    if (first + 1 < compilation.contracts.snapshot_count) {
        CHECK(compilation.contracts.snapshots[first].id != compilation.contracts.snapshots[first + 1].id);
        CHECK(compilation.contracts.snapshots[first].type.kind == BONE_TYPE_INT64);
    }

    BoneType wrapped = compilation.types.definitions[3];
    const BoneTypeApplication *application = bone_type_application(&compilation.types, wrapped);
    CHECK(application != NULL);
    if (application != NULL) {
        const BoneType *arguments = NULL;
        size_t argument_count = 0;
        CHECK(application->constructor == BONE_TYPE_CONSTRUCTOR_USER);
        CHECK(application->definition == 5);
        CHECK(bone_type_application_arguments(
            &compilation.types,
            wrapped,
            &arguments,
            &argument_count
        ));
        CHECK(argument_count == 2);
        if (arguments != NULL) {
            CHECK(arguments[0].kind == BONE_TYPE_INT64);
            CHECK(arguments[1].kind == BONE_TYPE_NOMINAL);
        }
    }

    bool found_definition = false;
    bool found_parameter = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind != BONE_EXPR_PATH) continue;
        if (span_equals(&compilation.source, expression->as.name, "positive")
            && compilation.hir.resolutions[index].kind == BONE_RESOLUTION_DEFINITION) {
            found_definition = true;
        }
        if (span_equals(&compilation.source, expression->as.name, "value")
            && compilation.hir.resolutions[index].kind == BONE_RESOLUTION_LOCAL) {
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
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 2);
    for (size_t index = 0; index < 2; ++index) {
        CHECK(compilation.contracts.obligations[index].owner_kind
            == BONE_CONTRACT_OWNER_CAPABILITY_MEMBER);
        CHECK(compilation.contracts.obligations[index].owner == 0);
    }
    CHECK(compilation.contracts.obligations[1].result.available);
    CHECK(compilation.contracts.obligations[1].result.type.kind == BONE_TYPE_INT64);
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
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.obligation_count == 2);
    CHECK(compilation.contracts.snapshot_count == 2);
    CHECK(compilation.contracts.obligations[0].result.type.kind == BONE_TYPE_PARAMETER);
    CHECK(compilation.contracts.obligations[1].result.type.kind == BONE_TYPE_PARAMETER);
    size_t identity_calls = 0;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        const BoneCallInstantiation *instantiation = bone_type_call_instantiation(
            &compilation.types,
            expression
        );
        if (instantiation != NULL && instantiation->function == 2) ++identity_calls;
    }
    CHECK(identity_calls == 2);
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
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-002") == 1);
    CHECK(compilation.contracts.obligation_count == 2);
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
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);

    static const char fresh_conditions[] =
        "module fresh_conditions\n"
        "function sample() -> Int64 effects { pure }\n"
        "requires { { let temporary = true\ntemporary }, temporary }\n"
        "{ return 1 }\n";
    CHECK(compile_source(&compilation, fresh_conditions));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);

    static const char private_source[] =
        "module private_source\n"
        "capability Root {}\n"
        "capability Wrapper from source: capability Root {\n"
        "    function value(argument: Int64) -> Int64 effects { pure }\n"
        "    requires { source == source }\n"
        "    { return argument }\n"
        "}\n";
    CHECK(compile_source(&compilation, private_source));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);
}

static void test_contract_type_errors(void) {
    static const char non_bool[] =
        "module non_bool\n"
        "function sample(value: Int64) -> Int64 effects { pure }\n"
        "requires { value } { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, non_bool));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-001"));
    free_compilation(&compilation);

    /* A `fails` pattern line needs a function that can fail. */
    static const char fails_without_failure[] =
        "module fails_without_failure\n"
        "function sample() -> Int64 effects { pure }\n"
        "fails { Int64, Bool } { return 1 }\n";
    CHECK(compile_source(&compilation, fails_without_failure));
    CHECK(diagnostic_count(&compilation, "BONE-FAIL-007") == 2);
    if (diagnostic_count(&compilation, "BONE-FAIL-007") == 2) {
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
    CHECK(diagnostic_count(&compilation, "BONE-FAIL-007") == 2);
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
    /* One syntax error for the declaration. */
    CHECK(diagnostic_count(&compilation, "BONE-PARSE-017") == 1);
    CHECK(!has_diagnostic(&compilation, "BONE-CONTRACT-003"));
    free_compilation(&compilation);
    static const char fails_entry_error[] =
        "module fails_entry_error\n"
        "function sample(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { result when value > 1, old(value) when value > 2 } { return 1 }\n";
    CHECK(compile_source(&compilation, fails_entry_error));
    /* One syntax error for the declaration. */
    CHECK(diagnostic_count(&compilation, "BONE-PARSE-017") == 1);
    CHECK(!has_diagnostic(&compilation, "BONE-CONTRACT-003"));
    free_compilation(&compilation);

    static const char fails_non_bool[] =
        "module fails_non_bool\n"
        "enum Failure { invalid }\n"
        "function sample(value: Int64) -> Int64 effects { fails<Failure> }\n"
        "fails { Failure.invalid when value } { return value }\n";
    CHECK(compile_source(&compilation, fails_non_bool));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-001"));
    free_compilation(&compilation);

    static const char old_forms[] =
        "module old_forms\n"
        "function sample(value: Int64) -> Int64 effects { pure }\n"
        "ensures { old(old(value)) == value, old(result) == value }\n"
        "{ return value }\n";
    CHECK(compile_source(&compilation, old_forms));
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-003") == 2);
    free_compilation(&compilation);

    /* A name a binding test binds does not exist on entry. */
    static const char old_binding_test[] =
        "module old_binding_test\n"
        "enum Maybe { some(value: Int64), none }\n"
        "function sample(value: Maybe) -> Int64 effects { pure }\n"
        "ensures { value is some(n) && old(n) == result }\n"
        "{ return 1 }\n";
    CHECK(compile_source(&compilation, old_binding_test));
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-003") == 1);
    free_compilation(&compilation);

    static const char result_requires[] =
        "module result_requires\n"
        "function sample() -> Int64 effects { pure }\n"
        "requires { result == 1 } { return 1 }\n";
    CHECK(compile_source(&compilation, result_requires));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-017"));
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
    if (diagnostic_count(&compilation, "BONE-CONTRACT-002") != 2) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-002") == 2);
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
        "requires { if true { true } else { unreachable } }\n"
        "ensures { if result { true } else { require false else { unreachable }\ntrue } }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, forbidden));
    if (diagnostic_count(&compilation, "BONE-CONTRACT-002") != 3) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-002") == 3);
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
    if (diagnostic_count(&compilation, "BONE-FAIL-008") != 3) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "BONE-FAIL-008") == 3);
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
    if (diagnostic_count(&compilation, "BONE-CONTRACT-002") != 3) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-002") == 3);
    CHECK(compilation.diagnostics.count == 3);
    free_compilation(&compilation);

    static const char fail_in_predicate[] =
        "module fail_in_predicate\n"
        "enum Failure { invalid }\n"
        "function sample() -> Bool effects { fails<Failure> }\n"
        "requires { if true { true } else { fail Failure.invalid } }\n"
        "{ return true }\n";
    CHECK(compile_source(&compilation, fail_in_predicate));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-022"));
    free_compilation(&compilation);
}

static bool tables_equal(
    const BoneContractTable *left,
    const BoneContractTable *right
) {
    if (left->obligation_count != right->obligation_count
        || left->snapshot_count != right->snapshot_count) return false;
    for (size_t index = 0; index < left->obligation_count; ++index) {
        const BoneObligation *a = &left->obligations[index];
        const BoneObligation *b = &right->obligations[index];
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
        const BoneSnapshot *a = &left->snapshots[index];
        const BoneSnapshot *b = &right->snapshots[index];
        if (a->id != b->id || a->obligation != b->obligation
            || a->old_expression != b->old_expression || a->operand != b->operand
            || a->type.kind != b->type.kind || a->type.definition != b->type.definition) {
            return false;
        }
    }
    return true;
}

static void test_table_determinism(void) {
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
    CHECK(!bone_diagnostics_has_errors(&first.diagnostics));
    CHECK(!bone_diagnostics_has_errors(&second.diagnostics));
    CHECK(tables_equal(&first.contracts, &second.contracts));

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
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    static const char effectful[] =
        "module effectful_method\n"
        "trait Load { function load(self: Self) -> Text effects { panic } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { panic } { return \"ok\" } }\n"
        "function checked(value: Int64) -> Text effects { panic } requires { value.load() == value.load() } { return value.load() }\n";
    CHECK(compile_source(&compilation, effectful));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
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
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    /* Generic refinement predicates remain declaration templates, not call-site obligations. */
    CHECK(compilation.contracts.obligation_count == 3);
    CHECK(compilation.contracts.obligations[0].owner_kind == BONE_CONTRACT_OWNER_TYPE);
    CHECK(compilation.contracts.obligations[0].owner == 0);
    CHECK(compilation.contracts.obligations[0].predicate_type.kind == BONE_TYPE_BOOL);
    CHECK(!compilation.contracts.obligations[0].result.available);
    CHECK(compilation.contracts.obligations[0].snapshot_count == 0);
    size_t constructions = 0;
    for (BoneExprId expression = 0;
        expression < compilation.types.construction_count;
        ++expression) {
        if (bone_type_construction(&compilation.types, expression) != NULL) ++constructions;
    }
    CHECK(constructions == 2);

    free_compilation(&compilation);

    static const char non_bool[] =
        "module refined_non_bool\n"
        "type Invalid = refined Int64 where self\n";
    CHECK(compile_source(&compilation, non_bool));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-001"));
    free_compilation(&compilation);

    static const char effectful[] =
        "module refined_effectful\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "type Invalid = refined Int64 where read() > 0\n";
    CHECK(compile_source(&compilation, effectful));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
    free_compilation(&compilation);

    static const char old_unavailable[] =
        "module refined_old\n"
        "type Invalid = refined Int64 where old(self) == self\n";
    CHECK(compile_source(&compilation, old_unavailable));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-017"));
    free_compilation(&compilation);

    static const char result_unavailable[] =
        "module refined_result\n"
        "type Invalid = refined Int64 where self == result\n";
    CHECK(compile_source(&compilation, result_unavailable));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-017"));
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
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_coercion_count == 1);
    CHECK(compilation.contracts.obligation_count == 1);
    free_compilation(&compilation);
}

static void test_loops_forbidden_in_predicates(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_contract\n"
        "function bad() -> Bool requires { loop { break } true } { return true }\n"));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module loop_refinement\n"
        "type Bad = refined Int64 where loop { break }\n"));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_mutation_forbidden_in_predicates(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module mutable_contract\n"
        "function bad() -> Bool requires { var value = true value = false value } "
        "{ return true }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-011"));
    free_compilation(&compilation);
    CHECK(compile_source(&compilation,
        "module nested_mutable_contract\n"
        "function bad() -> Bool requires { if true { let value = true\nvalue } "
        "else { true } } { return true }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneStatement *nested = NULL;
    for (size_t index = 0; index < compilation.syntax.statement_count; ++index) {
        BoneStatement *statement = &compilation.syntax.statements[index];
        if (statement->kind == BONE_STATEMENT_LET && statement->next != BONE_AST_NONE) {
            nested = statement;
            break;
        }
    }
    CHECK(nested != NULL);
    if (nested != NULL) {
        nested->kind = BONE_STATEMENT_VAR;
        bone_contract_table_free(&compilation.contracts);
        bone_contract_table_init(&compilation.contracts);
        bone_diagnostics_free(&compilation.diagnostics);
        bone_diagnostics_init(&compilation.diagnostics);
        CHECK(bone_contract_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.diagnostics));
        CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
        nested->kind = BONE_STATEMENT_LET;
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bounded_contract\n"
        "function bad() -> Bool requires { var value: Bool value = true "
        "value += true value } { return true }\n"));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_loop_proof_templates_and_termination(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_templates\n"
        "function run(flag: Bool) -> () effects { pure } { while flag "
        "invariant { flag, true } decreases { 1 } { break } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.loop_obligation_count == 6);
    BoneLoopObligationKind expected[] = {
        BONE_LOOP_OBLIGATION_INVARIANT_ENTRY,
        BONE_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        BONE_LOOP_OBLIGATION_INVARIANT_ENTRY,
        BONE_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        BONE_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
        BONE_LOOP_OBLIGATION_DECREASES_STRICT,
    };
    for (size_t index = 0;
        index < compilation.contracts.loop_obligation_count;
        ++index) {
        const BoneLoopObligation *obligation
            = &compilation.contracts.loop_obligations[index];
        CHECK(obligation->id == index);
        CHECK(obligation->kind == expected[index]);
        CHECK(obligation->expression < compilation.syntax.expression_count);
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module missing_decreases\n"
        "function run(flag: Bool) -> () effects { pure } "
        "{ while flag { continue } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module divergence_policy\n"
        "function diverging(flag: Bool) -> () effects { diverge } "
        "{ while flag { continue } }\n"
        "function finite() -> () effects { pure } { loop { break } }\n"
        "function unreachable_loop() -> () effects { pure } "
        "{ return ()\nloop { continue } }\n"));
    CHECK(!has_diagnostic(&compilation, "BONE-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module symbolic_policy\n"
        "function run<effects E>(callback: function() -> () effects E, flag: Bool) "
        "-> () effects { E } { callback()\nwhile flag { continue } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-006"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module loop_firewall\n"
        "function noisy() -> Bool effects { panic } { return true }\n"
        "function run() -> () effects { pure } "
        "{ loop invariant { noisy() } { break } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
    free_compilation(&compilation);
}

static void test_tuple_contract_purity_and_metadata(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module tuple_contracts\n"
        "function valid(value: (Int64, Bool)) -> Bool "
            "requires { (value.0, value.1) == (1, true) } { return true }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_contract_effect\n"
        "function noisy() -> Int64 effects { panic } { return 1 }\n"
        "function bad() -> Bool requires { (noisy(), true).0 == 1 } { return true }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
    free_compilation(&compilation);
}

static void test_match_guard_contract_traversal(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module guard_contracts\n"
        "function check(value: Bool) -> Bool effects { pure }\n"
        "ensures { match value { true if old(value) => true, true => true, false => true } }\n"
        "{ return value }\n"));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.contracts.snapshot_count == 1);
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module guard_pattern_metadata\n"
        "enum Box { box(value: (Bool, Int64)), }\n"
        "function check(value: Box) -> Bool effects { pure }\n"
        "requires { match value { box((true, _)) => true, box((false, _)) => true } }\n"
        "{ return true }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

/* Checks one source file through contract lowering the way every real
   compilation does, with the standard prelude appended by the package loader
   (lists and maps are prelude types). Returns how many diagnostics have
   code, or for a NULL code whether there is any error; renders them then. */
static size_t prelude_code_count(const char *text, const char *code) {
    BonePackage package;
    BoneDiagnostics diagnostics;
    BoneHirModule hir;
    BoneTypeTable types;
    BoneEffectTable effects;
    BoneContractTable contracts;
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    bone_hir_module_init(&hir);
    bone_type_table_init(&types);
    bone_effect_table_init(&effects);
    bone_contract_table_init(&contracts);
    const char *const paths[] = {"data.bone"};
    const char *const texts[] = {text};
    char error[256] = "";
    bool loaded = bone_package_load_texts(&package, "data.bone", false, 1, paths, texts,
        &diagnostics, error, sizeof(error));
    CHECK(loaded);
    if (loaded && !bone_diagnostics_has_errors(&diagnostics)
        && bone_hir_lower(&package.source, &package.syntax, &hir, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)
        && bone_type_check(&package.source, &package.syntax, &hir, &types, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)
        && bone_effect_check(&package.source, &package.syntax, &hir, &types, &effects,
            &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)) {
        (void)bone_contract_lower(&package.source, &package.syntax, &hir, &types, &effects,
            &contracts, &diagnostics);
    }
    size_t count = 0;
    if (code == NULL) {
        count = bone_diagnostics_has_errors(&diagnostics) ? 1 : 0;
        if (count != 0) bone_package_diagnostics_render_human(stderr, &package, &diagnostics);
    } else {
        for (size_t index = 0; index < diagnostics.count; ++index) {
            count += strcmp(diagnostics.items[index].code, code) == 0;
        }
    }
    bone_contract_table_free(&contracts);
    bone_effect_table_free(&effects);
    bone_type_table_free(&types);
    bone_hir_module_free(&hir);
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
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
        "BONE-CONTRACT-002") != 0);
    CHECK(prelude_code_count(
        "module inout_call\n"
        "function g(xs: inout List<Int64>) -> Bool effects { pure } { return true }\n"
        "function f(xs: List<Int64>) -> Bool effects { pure } "
        "{ var ys = xs\nreturn any x in xs { g(inout ys) } }\n",
        "BONE-CONTRACT-002") != 0);
    /* `old(...)` cannot read a name the quantifier binds. */
    CHECK(prelude_code_count(
        "module old_bound\n"
        "function bump(values: inout List<Int64>) -> () effects { pure }\n"
        "ensures { all i in 0 .. length(values) { values[i] == old(values[i]) + 1 } }\n"
        "{ for i in 0 .. length(values) { values[i] += 1 } }\n",
        "BONE-CONTRACT-003") != 0);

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
        "}\n", "BONE-CONTRACT-006") != 0);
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
    test_table_determinism();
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
