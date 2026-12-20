#include "bone/diagnostic.h"
#include "bone/hir.h"
#include "bone/lexer.h"
#include "bone/package.h"
#include "bone/parser.h"
#include "bone/source.h"
#include "bone/typecheck.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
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
} TestCompilation;

/* The low-level front-end entry points see no standard prelude, so a test
   source that uses Option gets the prelude's declaration of it appended. */
static bool test_source_from_text(BoneSource *source, const char *path, const char *text) {
    static const char option[] = "\nenum Option<T> { none, some(value: T) }\n";
    if (strstr(text, "Option") == NULL || strstr(text, "enum Option") != NULL) {
        return bone_source_from_text(source, path, text);
    }
    size_t length = strlen(text);
    char *combined = malloc(length + sizeof(option));
    if (combined == NULL) return false;
    memcpy(combined, text, length);
    memcpy(combined + length, option, sizeof(option));
    bool loaded = bone_source_from_text(source, path, combined);
    free(combined);
    return loaded;
}

static bool compile_source(TestCompilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    bone_tokens_init(&compilation->tokens);
    bone_diagnostics_init(&compilation->diagnostics);
    bone_syntax_tree_init(&compilation->syntax);
    bone_hir_module_init(&compilation->hir);
    bone_type_table_init(&compilation->types);
    if (!test_source_from_text(&compilation->source, "types.bone", text)
        || !bone_lex(&compilation->source, &compilation->tokens, &compilation->diagnostics)
        || !bone_parse(
            &compilation->source,
            &compilation->tokens,
            &compilation->syntax,
            &compilation->diagnostics
        )) {
        return false;
    }
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) {
        return true;
    }
    if (!bone_hir_lower(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->diagnostics
    )) {
        return false;
    }
    if (bone_diagnostics_has_errors(&compilation->diagnostics)) {
        return true;
    }
    return bone_type_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->diagnostics
    );
}

static void free_compilation(TestCompilation *compilation) {
    bone_type_table_free(&compilation->types);
    bone_hir_module_free(&compilation->hir);
    bone_syntax_tree_free(&compilation->syntax);
    bone_diagnostics_free(&compilation->diagnostics);
    bone_tokens_free(&compilation->tokens);
    bone_source_free(&compilation->source);
}

static bool has_diagnostic(const TestCompilation *compilation, const char *code) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) {
            return true;
        }
    }
    return false;
}

static size_t diagnostic_count(const TestCompilation *compilation, const char *code) {
    size_t count = 0;
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) ++count;
    }
    return count;
}

static bool span_text_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool provenance_equals(
    const BoneTypeTable *types,
    BoneProvenanceId id,
    const BoneParameterId *roots,
    size_t count
) {
    BoneProvenance provenance;
    return bone_type_provenance(types, id, &provenance)
        && provenance.count == count
        && memcmp(provenance.roots, roots, count * sizeof(*roots)) == 0;
}

static void test_valid_types(void) {
    static const char text[] =
        "module valid_types\n"
        "record Pair {}\n"
        "function add(a: Int64, b: Int64) -> Int64 {\n"
        "    let sum = a + b\n"
        "    return sum\n"
        "}\n"
        "function choose(flag: Bool) -> Int64 {\n"
        "    return if flag { 1 } else { 2 }\n"
        "}\n"
        "function call() -> Int64 { return add(1, 2) }\n"
        "function labeled(left: Int64, right: Bool) -> Int64 { return left }\n"
        "function named_call() -> Int64 { return labeled(left = 1, right = true) }\n"
        "function make() -> Pair { return Pair {} }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    bool found_binary = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_BINARY) {
            CHECK(compilation.types.expressions[index].kind == BONE_TYPE_INT64);
            found_binary = true;
        }
    }
    CHECK(found_binary);
    free_compilation(&compilation);
}

static void test_invalid_operator(void) {
    static const char text[] =
        "module invalid_operator\n"
        "function bad() -> Int64 { return true + 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-002"));
    free_compilation(&compilation);
}

static void test_invalid_return_and_condition(void) {
    static const char text[] =
        "module invalid_return\n"
        "function bad() -> Bool { return 1 }\n"
        "function condition() -> Int64 { return if 1 { 1 } else { 2 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-003"));
    free_compilation(&compilation);
}

static void test_invalid_call(void) {
    static const char text[] =
        "module invalid_call\n"
        "function add(a: Int64, b: Int64) -> Int64 { return a + b }\n"
        "function wrong_type() -> Int64 { return add(true, 2) }\n"
        "function wrong_count() -> Int64 { return add(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-005"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-006"));
    free_compilation(&compilation);
}

static void test_mismatched_if_branches(void) {
    static const char text[] =
        "module branch_types\n"
        "function bad(flag: Bool) -> Int64 {\n"
        "    return if flag { 1 } else { \"text\" }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-008"));
    free_compilation(&compilation);
}

static void test_unresolved_declared_type(void) {
    static const char text[] =
        "module missing_type\n"
        "function bad(value: Missing) -> Missing { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    free_compilation(&compilation);
}

static void test_body_fallthrough_type(void) {
    static const char text[] =
        "module fallthrough\n"
        "function wrong() -> Int64 { true }\n"
        "function empty() -> Int64 {}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    free_compilation(&compilation);
}

static void test_function_value_and_noncallable(void) {
    static const char text[] =
        "module callability\n"
        "function value() -> Int64 { return 1 }\n"
        "function function_value() -> Int64 { return value }\n"
        "function bad_call(number: Int64) -> Int64 { return number() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-010"));
    free_compilation(&compilation);
}

static void test_forward_and_recursive_calls(void) {
    static const char text[] =
        "module recursion\n"
        "function first(value: Int64) -> Int64 { return second(value) }\n"
        "function second(value: Int64) -> Int64 {\n"
        "    return if value == 0 { 0 } else { second(value - 1) }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_local_function_call_and_unreachable(void) {
    static const char text[] =
        "module local_function\n"
        "function target() -> Int64 { return 1 }\n"
        "function indirect() -> Int64 { let callable = target\nreturn callable() }\n"
        "function unreachable_code() -> Int64 { return 1\ntrue }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_named_arguments(void) {
    static const char text[] =
        "module named_arguments\n"
        "function target(left: Int64, right: Bool) -> Int64 { return left }\n"
        "function unknown() -> Int64 { return target(missing = 1, right = true) }\n"
        "function duplicate() -> Int64 { return target(left = 1, left = 2) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-012"));
    free_compilation(&compilation);
}

static void test_structural_generic_types(void) {
    static const char text[] =
        "module generic_types\n"
        "enum Failure { invalid }\n"
        "function option(value: Option<Int64>) -> Option<Int64> { return value }\n"
        "function outcome(value: Outcome<Int64, Failure>) -> Outcome<Int64, Failure> {\n"
        "    return value\n"
        "}\n"
        "enum Outcome<T, E> { ok(value: T), err(error: E) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.type_application_count == 2);
    const BoneTypeApplication *option = bone_type_application(
        &compilation.types,
        compilation.types.definitions[1]
    );
    const BoneTypeApplication *result = bone_type_application(
        &compilation.types,
        compilation.types.definitions[2]
    );
    CHECK(option != NULL);
    CHECK(result != NULL);
    if (option != NULL) {
        const BoneType *arguments = NULL;
        size_t count = 0;
        /* Option is the ordinary generic enum declared after the functions. */
        CHECK(option->constructor == BONE_TYPE_CONSTRUCTOR_USER);
        CHECK(option->definition == 4);
        CHECK(bone_type_application_arguments(
            &compilation.types,
            compilation.types.definitions[1],
            &arguments,
            &count
        ));
        CHECK(count == 1);
        if (arguments != NULL) CHECK(arguments[0].kind == BONE_TYPE_INT64);
    }
    if (result != NULL) {
        const BoneType *arguments = NULL;
        size_t count = 0;
        CHECK(result->constructor == BONE_TYPE_CONSTRUCTOR_USER);
        CHECK(result->definition == 3);
        CHECK(bone_type_application_arguments(
            &compilation.types,
            compilation.types.definitions[2],
            &arguments,
            &count
        ));
        CHECK(count == 2);
        if (arguments != NULL) {
            CHECK(arguments[0].kind == BONE_TYPE_INT64);
            CHECK(arguments[1].kind == BONE_TYPE_NOMINAL);
            CHECK(arguments[1].definition == 0);
        }
    }
    free_compilation(&compilation);
}

static void test_invalid_generic_component(void) {
    static const char text[] =
        "module invalid_generic\n"
        "function missing(value: Option<Missing>) -> Option<Missing> { return value }\n"
        "function arity(value: Option<Int64, Bool>) -> Option<Int64, Bool> { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    free_compilation(&compilation);
}

static void test_user_generics_and_instantiations(void) {
    static const char text[] =
        "module user_generics\n"
        "record Box<T> { value: T, }\n"
        "enum Either<L, R> { left(value: L), right(value: R), empty, }\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function unbox<T>(box: Box<T>) -> T { return box.value }\n"
        "function explicit() -> Int64 { return identity<Int64>(1) }\n"
        "function inferred() -> Text { return identity(\"text\") }\n"
        "function named() -> Int64 { return identity(value = 2) }\n"
        "function boxed() -> Box<Int64> { return Box<Int64> { value = 3, } }\n"
        "function nested() -> Int64 { return unbox(Box<Int64> { value = 4, }) }\n"
        "function left() -> Either<Int64, Text> {\n"
        "    return Either<Int64, Text>.left(value = 5)\n"
        "}\n"
        "function right() -> Either<Int64, Text> {\n"
        "    return Either<Int64, Text>.right(value = \"right\")\n"
        "}\n"
        "function read(value: Either<Int64, Text>) -> Int64 {\n"
        "    return match value {\n"
        "        left(number) => number\n"
        "        right(message) => 0\n"
        "        empty => 1\n"
        "    }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t generic_calls = 0;
    bool saw_explicit = false;
    bool saw_nested = false;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        const BoneCallInstantiation *instantiation = bone_type_call_instantiation(
            &compilation.types,
            expression
        );
        if (instantiation == NULL) continue;
        const BoneType *arguments = NULL;
        size_t argument_count = 0;
        CHECK(instantiation->argument_count == 1);
        CHECK(bone_type_call_instantiation_arguments(
            &compilation.types,
            expression,
            &arguments,
            &argument_count
        ));
        CHECK(argument_count == 1);
        if (arguments != NULL) {
            CHECK(arguments[0].kind == BONE_TYPE_INT64
                || arguments[0].kind == BONE_TYPE_TEXT);
        }
        saw_explicit = saw_explicit
            || compilation.syntax.expressions[
                compilation.syntax.expressions[expression].as.call.callee
            ].kind == BONE_EXPR_TYPE_APPLICATION;
        saw_nested = saw_nested || instantiation->function == 3;
        ++generic_calls;
    }
    CHECK(generic_calls == 4);
    CHECK(saw_explicit);
    CHECK(saw_nested);

    BoneType boxed = compilation.types.definitions[7];
    const BoneType *arguments = NULL;
    size_t argument_count = 0;
    CHECK(bone_type_application_arguments(
        &compilation.types,
        boxed,
        &arguments,
        &argument_count
    ));
    CHECK(argument_count == 1);
    if (arguments != NULL) CHECK(arguments[0].kind == BONE_TYPE_INT64);
    const BoneTypeApplication *application = bone_type_application(&compilation.types, boxed);
    CHECK(application != NULL);
    if (application != NULL) {
        CHECK(application->constructor == BONE_TYPE_CONSTRUCTOR_USER);
        CHECK(application->definition == 0);
    }
    free_compilation(&compilation);
}

static void test_nested_generic_substitution_growth(void) {
    static const char text[] =
        "module nested_substitution\n"
        "enum Empty {}\n"
        "function build<T>(empty: Empty, value: T)\n"
        "    -> Option<Option<Option<Option<Option<Option<Option<Option<Option<Option<Option<Option<T>>>>>>>>>>>> {\n"
        "    return match empty {}\n"
        "}\n"
        "function probe(empty: Empty) -> () {\n"
        "    let built = build(empty, 1)\n"
        "    return ()\n"
        "}\n"
        "function marker<T>() -> () { return () }\n"
        "function marker_probe() -> () { return marker<Int64>() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.type_application_count >= 24);
    free_compilation(&compilation);
}

static void test_generic_variant_constructor_identity(void) {
    static const char text[] =
        "module generic_variants\n"
        "enum Choice<T> { some(value: T), }\n"
        "function integer() -> Choice<Int64> {\n"
        "    let first = Choice<Int64>.some(value = 1)\n"
        "    return Choice<Int64>.some(value = 2)\n"
        "}\n"
        "function text() -> Choice<Text> { return Choice<Text>.some(value = \"x\") }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.variant_constructor_count == 2);
    if (compilation.types.variant_constructor_count == 2) {
        const BoneVariantConstructor *left = &compilation.types.variant_constructors[0];
        const BoneVariantConstructor *right = &compilation.types.variant_constructors[1];
        CHECK(left->variant == right->variant);
        CHECK(left->owner.kind == BONE_TYPE_APPLICATION);
        CHECK(right->owner.kind == BONE_TYPE_APPLICATION);
        CHECK(left->owner.definition != right->owner.definition);
        bool saw_int = false;
        bool saw_text = false;
        for (size_t index = 0; index < 2; ++index) {
            const BoneType *arguments = NULL;
            size_t argument_count = 0;
            CHECK(bone_type_application_arguments(
                &compilation.types,
                compilation.types.variant_constructors[index].owner,
                &arguments,
                &argument_count
            ));
            CHECK(argument_count == 1);
            if (arguments != NULL) {
                saw_int = saw_int || arguments[0].kind == BONE_TYPE_INT64;
                saw_text = saw_text || arguments[0].kind == BONE_TYPE_TEXT;
            }
        }
        CHECK(saw_int);
        CHECK(saw_text);
    }
    free_compilation(&compilation);
    /* A variant with a payload is not a value: it can only be called. */
    static const char value[] =
        "module variant_values\n"
        "enum Choice<T> { some(value: T), }\n"
        "function integer() -> Choice<Int64> {\n"
        "    let build = Choice<Int64>.some\n"
        "    return build(value = 1)\n"
        "}\n";
    CHECK(compile_source(&compilation, value));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-020"));
    free_compilation(&compilation);
}

static void test_generic_function_signature_substitution_and_inference(void) {
    static const char text[] =
        "module generic_callbacks\n"
        "enum Empty {}\n"
        "function choose<T>(\n"
        "    callback: function(T) -> T effects { pure },\n"
        "    empty: Empty,\n"
        ") -> T effects { pure } { return match empty {} }\n"
        "function explicit(\n"
        "    callback: function(Int64) -> Int64 effects { pure },\n"
        "    empty: Empty,\n"
        ") -> Int64 effects { pure } { return choose<Int64>(callback, empty) }\n"
        "function inferred(\n"
        "    callback: function(Text) -> Text effects { pure },\n"
        "    empty: Empty,\n"
        ") -> Text effects { pure } { return choose(callback, empty) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t calls = 0;
    bool saw_int = false;
    bool saw_text = false;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        const BoneCallInstantiation *instantiation = bone_type_call_instantiation(
            &compilation.types,
            expression
        );
        if (instantiation == NULL || instantiation->function != 1) continue;
        const BoneType *arguments = NULL;
        size_t argument_count = 0;
        CHECK(bone_type_call_instantiation_arguments(
            &compilation.types,
            expression,
            &arguments,
            &argument_count
        ));
        CHECK(argument_count == 1);
        if (arguments != NULL) {
            saw_int = saw_int || arguments[0].kind == BONE_TYPE_INT64;
            saw_text = saw_text || arguments[0].kind == BONE_TYPE_TEXT;
        }
        ++calls;
    }
    CHECK(calls == 2);
    CHECK(saw_int);
    CHECK(saw_text);
    free_compilation(&compilation);
}

static void test_effect_row_type_boundaries(void) {
    static const char open_to_closed[] =
        "module open_to_closed\n"
        "function closed(callback: function() -> Int64 effects { pure }) -> Int64 { return callback() }\n"
        "function bad<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { E } { return closed(callback) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, open_to_closed));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-005"));
    free_compilation(&compilation);

    static const char recursive[] =
        "module recursive_row\n"
        "function bad<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { E } { return bad(callback) }\n";
    CHECK(compile_source(&compilation, recursive));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-019"));
    free_compilation(&compilation);
}

static void test_bounded_callback_effect_authority(void) {
    static const char invalid[] =
        "module invalid_callback_authority\n"
        "function unparameterized(\n"
        "    callback: function() -> Int64 effects { service.read },\n"
        ") -> Int64 { return 1 }\n"
        "function static_path(\n"
        "    callback: function() -> Int64 effects { database.read<Primary> },\n"
        ") -> Int64 { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, invalid));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-010") == 2);
    free_compilation(&compilation);

    static const char valid[] =
        "module authority_free_callbacks\n"
        "function keep_panic(\n"
        "    callback: function() -> Int64 effects { panic },\n"
        ") -> function() -> Int64 effects { panic } { return callback }\n"
        "function keep_diverge(\n"
        "    callback: function() -> Int64 effects { diverge },\n"
        ") -> function() -> Int64 effects { diverge } { return callback }\n";
    CHECK(compile_source(&compilation, valid));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_capability_qualified_generic_types(void) {
    static const char text[] =
        "module generic_capabilities\n"
        "record Box<T> { value: T, }\n"
        "capability Clock {}\n"
        "function parameter<T>(value: capability T) -> T { return value }\n"
        "function application(value: capability Box<Int64>) -> Int64 { return 1 }\n"
        "function builtin(value: capability Option<Int64>) -> Int64 { return 1 }\n"
        "function valid(clock: capability Clock) -> Int64 { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-009") >= 3);
    free_compilation(&compilation);
}

static void test_generic_recursion_through_nongeneric_helper(void) {
    static const char text[] =
        "module indirect_generic_recursion\n"
        "function generic<T>(value: T) -> T { let ignored = helper()\nreturn value }\n"
        "function helper() -> Int64 { return generic(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-019"));
    free_compilation(&compilation);
}

static void test_invalid_user_generics(void) {
    static const char text[] =
        "module invalid_user_generics\n"
        "record Box<T> { value: T, }\n"
        "record Plain { value: Int64, }\n"
        "enum Either<L, R> { left(value: L), right(value: R), }\n"
        "enum Empty {}\n"
        "function same<T>(left: T, right: T) -> T { return left }\n"
        "function first<T, U>(left: T, right: U) -> T { return left }\n"
        "function result_only<T>(empty: Empty) -> T { return match empty {} }\n"
        "function conflict() -> Int64 { return same(1, true) }\n"
        "function uninferred(empty: Empty) -> Int64 { return result_only(empty) }\n"
        "function explicit_arity() -> Int64 { return same<Int64, Bool>(1, 2) }\n"
        "function partial() -> Int64 { return first<Int64>(1, true) }\n"
        "function wildcard() -> Int64 { return same<_>(1, 2) }\n"
        "function recur<T>(value: T) -> T { return recur(value) }\n"
        "function recursive_left<T>(value: T) -> T { return recursive_right(value) }\n"
        "function recursive_right<T>(value: T) -> T { return recursive_left(value) }\n"
        "function consume(callback: function(Int64) -> Int64 effects { pure }) -> Int64 {\n"
        "    return callback(1)\n"
        "}\n"
        "function generic_callback() -> Int64 { return consume(same) }\n"
        "function invalid_effect_authority<T>(\n"
        "    callback: function() -> T effects { service.read<T> },\n"
        ") -> T { return callback() }\n"
        "function wrong_box() -> Box<Int64> { return Box<Int64> { value = true } }\n"
        "function wrong_enum() -> Either<Int64, Text> {\n"
        "    return Either<Int64, Text>.left(value = true)\n"
        "}\n"
        "function bare_type(value: Box) -> Box { return value }\n"
        "function applied_plain(value: Plain<Int64>) -> Plain<Int64> { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-017"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-018"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-019"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-020"));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-010"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-013"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-014"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-016"));
    free_compilation(&compilation);
}

static void test_record_fields(void) {
    static const char text[] =
        "module record_fields\n"
        "record Pair { left: Int64, ready: Bool, }\n"
        "function make() -> Pair { return Pair { ready = true, left = 1, } }\n"
        "function read(pair: Pair) -> Int64 { return pair.left }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_record_fields(void) {
    static const char text[] =
        "module invalid_record_fields\n"
        "record Pair { left: Int64, ready: Bool, }\n"
        "function missing() -> Pair { return Pair { left = 1, } }\n"
        "function unknown() -> Pair { return Pair { left = 1, ready = true, extra = 2, } }\n"
        "function duplicate() -> Pair { return Pair { left = 1, left = 2, ready = true, } }\n"
        "function wrong() -> Pair { return Pair { left = true, ready = true, } }\n"
        "function access(pair: Pair) -> Int64 { return pair.missing }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-013"));
    free_compilation(&compilation);
}

/* The code of the diagnostic that points at exactly `text`, or NULL. */
static const char *diagnostic_code_at(const TestCompilation *compilation, const char *text) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (span_text_equal(&compilation->source,
                compilation->diagnostics.items[index].span, text)) {
            return compilation->diagnostics.items[index].code;
        }
    }
    return NULL;
}

static bool diagnostic_at(const TestCompilation *compilation, const char *code,
    const char *text) {
    const char *found = diagnostic_code_at(compilation, text);
    return found != NULL && strcmp(found, code) == 0;
}

static void test_record_update(void) {
    static const char text[] =
        "module record_update\n"
        "record Pair { left: Int64, ready: Bool, }\n"
        "record Box<T> { item: T, count: Int64, }\n"
        "type Ordered = refined Pair where self.left >= 0\n"
        "function one(pair: Pair) -> Pair { return pair with { left = 2 } }\n"
        "function generic(box: Box<Text>) -> Box<Text> { return box with { item = \"a\" } }\n"
        "function compared(pair: Pair) -> Bool { return pair with { ready = true } == pair }\n"
        "type Tagged = distinct Box<Text>\n"
        "function inner(ordered: Ordered) -> Ordered {\n"
        "    return Ordered(ordered.value with { left = 1 })\n"
        "}\n"
        "function refined_update(ordered: Ordered) -> Ordered {\n"
        "    return ordered with { left = 1 }\n"
        "}\n"
        "function distinct_update(tagged: Tagged) -> Tagged {\n"
        "    return tagged with { item = \"b\" }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_record_update(void) {
    static const char text[] =
        "module invalid_record_update\n"
        "record Pair { left: Int64, ready: Bool, }\n"
        "capability Clock {}\n"
        "record Holder { clock: capability Clock, count: Int64, }\n"
        "type Ordered = refined Pair where self.left >= 0\n"
        "type Count = distinct Int64\n"
        "function unknown(pair: Pair) -> Pair { return pair with { extra = 1 } }\n"
        "function repeated(pair: Pair) -> Pair { return pair with { left = 1, left = 2 } }\n"
        "function wrong(pair: Pair) -> Pair { return pair with { left = true } }\n"
        "function number(value: Int64) -> Int64 { return value with { left = 1 } }\n"
        "function wrapped(count: Count) -> Count { return count with { left = 1 } }\n"
        "function misnamed(ordered: Ordered) -> Ordered { return ordered with { right = 1 } }\n"
        "function holder(held: Holder) -> Holder { return held with { count = 1 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-013", "extra"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-013", "left"));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-013") == 4);
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-013", "true"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-011", "value"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-011", "count"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-013", "right"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-011", "held"));
    free_compilation(&compilation);

    static const char empty[] =
        "module empty_record_update\n"
        "record Pair { left: Int64, ready: Bool, }\n"
        "function empty(pair: Pair) -> Pair { return pair with {} }\n";
    CHECK(compile_source(&compilation, empty));
    CHECK(diagnostic_at(&compilation, "BONE-PARSE-001", "{"));
    free_compilation(&compilation);
}

static void test_invalid_record_declaration(void) {
    static const char text[] =
        "module invalid_record_declaration\n"
        "record Duplicate { value: Int64, value: Bool, }\n"
        "record Missing { value: Unknown, }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-013"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    free_compilation(&compilation);
}

static void test_enum_constructors_and_match(void) {
    static const char text[] =
        "module enum_match\n"
        "enum State { idle, running(speed: Int64), failed(message: Text), pair(left: Int64, ready: Bool), }\n"
        "function running() -> State { return State.running(speed = 10) }\n"
        "function pair() -> State { return State.pair(left = 10, ready = true) }\n"
        "function idle() -> State { return State.idle }\n"
        "function code(state: State) -> Int64 {\n"
        "    return match state {\n"
        "        idle => 0\n"
        "        running(speed) => speed\n"
        "        failed(message) => 1\n"
        "        pair(left, ready) => left\n"
        "    }\n"
        "}\n"
        "function bool_code(value: Bool) -> Int64 {\n"
        "    return match value { true => 1, false => 0 }\n"
        "}\n"
        "enum Empty {}\n"
        "function absurd(value: Empty) -> Int64 { return match value {} }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_match(void) {
    static const char text[] =
        "module invalid_match\n"
        "enum State { idle, running(speed: Int64), }\n"
        "function incomplete(state: State) -> Int64 {\n"
        "    return match state { idle => 0 }\n"
        "}\n"
        "function duplicate(state: State) -> Int64 {\n"
        "    return match state { idle => 0, idle => 1, running(speed) => speed }\n"
        "}\n"
        "function unknown(state: State) -> Int64 {\n"
        "    return match state { missing => 0, _ => 1 }\n"
        "}\n"
        "function payload(state: State) -> Int64 {\n"
        "    return match state { idle => 0, running => 1 }\n"
        "}\n"
        "function branch(state: State) -> Int64 {\n"
        "    return match state { idle => 0, running(speed) => \"bad\" }\n"
        "}\n"
        "function unreachable_arm(state: State) -> Int64 {\n"
        "    return match state { _ => 0, idle => 1 }\n"
        "}\n"
        "function complete_then_wildcard(state: State) -> Int64 {\n"
        "    return match state { idle => 0, running(speed) => speed, _ => 1 }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-MATCH-001"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-008"));
    free_compilation(&compilation);
}

static bool has_message(const TestCompilation *compilation, const char *code,
    const char *message) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0
            && strstr(compilation->diagnostics.items[index].message, message) != NULL) {
            return true;
        }
    }
    return false;
}

static void test_literal_patterns(void) {
    static const char valid[] =
        "module literal_patterns\n"
        "function f(x: Int64, t: Text, o: Option<Int64>) -> Int64 {\n"
        "    let a = match x { 0 => 1, -1 => 2, 1_000 => 3, _ => 4 }\n"
        "    let b = match t { \"a\" => 1, \"\\t\" => 2, _ => 3 }\n"
        "    let c = match o { some(0) => 1, some(_) => 2, none => 3 }\n"
        "    let d = match (x, t) { (0, \"a\") => 1, (0, _) => 2, _ => 3 }\n"
        "    return a + b + c + d\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* Literals cover only the values they name. */
    static const char *const missing[] = {
        "module m\nfunction f(x: Int64) -> Int64 { return match x { 0 => 1, 1 => 2 } }\n",
        "module m\nfunction f(t: Text) -> Int64 { return match t { \"a\" => 1 } }\n",
        ("module m\nfunction f(o: Option<Int64>) -> Int64 {\n"
            "    return match o { some(0) => 1, none => 2 }\n}\n"),
    };
    for (size_t index = 0; index < sizeof(missing) / sizeof(missing[0]); ++index) {
        CHECK(compile_source(&compilation, missing[index]));
        CHECK(has_message(&compilation, "BONE-MATCH-001", "not exhaustive"));
        CHECK(has_message(&compilation, "BONE-MATCH-001", "'_'"));
        free_compilation(&compilation);
    }

    /* A literal repeated in the same position, with no guard before it. */
    static const char *const repeated[] = {
        ("module m\nfunction f(x: Int64) -> Int64 {\n"
            "    return match x { 1 => 1, 1_0 => 2, 01 => 3, _ => 4 }\n}\n"),
        ("module m\nfunction f(t: Text) -> Int64 {\n"
            "    return match t { \"\\t\" => 1, \"\t\" => 2, _ => 3 }\n}\n"),
        ("module m\nfunction f(o: Option<Int64>) -> Int64 {\n"
            "    return match o { some(-2) => 1, some(-2) => 2, _ => 3 }\n}\n"),
        ("module m\nfunction f(x: Int64) -> Int64 {\n"
            "    return match x { 255 => 1, 0xff => 2, _ => 3 }\n}\n"),
        ("module m\nfunction f(x: Int64) -> Int64 {\n"
            "    return match x { -0x10 => 1, -16 => 2, _ => 3 }\n}\n"),
    };
    for (size_t index = 0; index < sizeof(repeated) / sizeof(repeated[0]); ++index) {
        CHECK(compile_source(&compilation, repeated[index]));
        CHECK(has_message(&compilation, "BONE-MATCH-001", "structurally unreachable"));
        CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 1);
        free_compilation(&compilation);
    }
    /* A guard keeps the next arm with the same literal reachable. */
    static const char guarded[] =
        "module m\nfunction f(x: Int64, y: Bool) -> Int64 {\n"
        "    return match x { 1 if y => 1, 1 => 2, _ => 3 }\n}\n";
    CHECK(compile_source(&compilation, guarded));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* A literal matches only exactly Int64 or Text. */
    static const char distinct[] =
        "module m\ntype Id = distinct Int64\ntype Name = distinct Text\n"
        "function f(id: Id, name: Name) -> Int64 {\n"
        "    let a = match id { 7 => 1, _ => 2 }\n"
        "    let b = match name { \"x\" => 1, _ => 2 }\n"
        "    return a + b\n}\n";
    CHECK(compile_source(&compilation, distinct));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "7"));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "\"x\""));
    CHECK(has_message(&compilation, "BONE-MATCH-001", "match on '.value'"));
    free_compilation(&compilation);

    static const char wrong[] =
        "module m\nfunction f(x: Int64, t: Text, b: Bool) -> Int64 {\n"
        "    let a = match x { \"one\" => 1, _ => 2 }\n"
        "    let c = match t { 1 => 1, _ => 2 }\n"
        "    let d = match b { -1 => 1, _ => 2 }\n"
        "    return a + c + d\n}\n";
    CHECK(compile_source(&compilation, wrong));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "\"one\""));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "1"));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "-1"));
    free_compilation(&compilation);

    static const char range[] =
        "module m\nfunction f(x: Int64) -> Int64 {\n"
        "    return match x { -9223372036854775808 => 1, 9223372036854775808 => 2, _ => 3 }\n"
        "}\n";
    CHECK(compile_source(&compilation, range));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-029") == 1);
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-029", "9223372036854775808"));
    free_compilation(&compilation);

    static const char hexadecimal[] =
        "module m\nfunction f(x: Int64) -> Int64 {\n"
        "    let a = -0x8000_0000_0000_0000 + 0x7FFF_FFFF_FFFF_FFFF\n"
        "    let b = 0x8000_0000_0000_0000\n"
        "    return match x { -0x8000_0000_0000_0000 => a, 0x1_0000_0000_0000_0000 => b, _ => 3 }\n"
        "}\n";
    CHECK(compile_source(&compilation, hexadecimal));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-029") == 2);
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-029", "0x8000_0000_0000_0000"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-029", "0x1_0000_0000_0000_0000"));
    free_compilation(&compilation);
}

static void test_recursive_pattern_semantics(void) {
    static const char valid[] =
        "module recursive_patterns\n"
        "record Pair<T> { left: T, right: Bool, }\n"
        "enum Wrap<T> { some(value: T), pair(value: Pair<T>), none, }\n"
        "function select(value: Wrap<(Int64, Bool)>) -> Int64 {\n"
        " return match value {\n"
        "  some((number, flag)) => number\n"
        "  pair(Pair { right = true, left = (number, _) }) => number\n"
        "  pair(Pair { left = (number, _), right = false }) => number\n"
        "  none => 0\n"
        " }\n"
        "}\n"
        "enum Maybe { none, }\n"
        "enum Outer { box(value: Maybe), }\n"
        "function nested(value: Outer) -> Int64 { return match value { box(none()) => 1 } }\n"
        "enum Bits { bits(value: (Bool, Bool)), }\n"
        "function products(value: Bits) -> Int64 { return match value {\n"
        " bits((true, _)) => 1, bits((false, true)) => 2, bits((false, false)) => 3 } }\n"
        "function guarded(value: Bits, gate: Bool) -> Int64 { return match value {\n"
        " bits((true, _)) if gate => 1, bits((false, _)) => 2, bits((true, _)) => 3 } }\n"
        "enum List { nil, cons(tail: List), }\n"
        "function length(value: List) -> Int64 { return match value {\n"
        " nil => 0, cons(_) => 1 } }\n"
        "enum Shade { red, blue, }\n"
        "function shade(value: Shade) -> Bool { return match value {\n"
        " red => true, blue => false } }\n"
        "record Twin { left: Bool, right: Bool, }\n"
        "function twin(value: Twin) -> Bool { return match value {\n"
        " Twin { left = selected } => selected } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    bool saw_field = false;
    bool saw_tuple = false;
    for (size_t pattern = 0; pattern < compilation.types.pattern_resolution_count;
        ++pattern) {
        CHECK(compilation.types.pattern_types[pattern].kind != BONE_TYPE_UNKNOWN);
    }
    for (size_t child = 0;
        child < compilation.types.pattern_child_resolution_count; ++child) {
        saw_field = saw_field
            || compilation.types.pattern_field_resolutions[child] != BONE_AST_NONE;
        saw_tuple = saw_tuple
            || compilation.types.pattern_tuple_ordinals[child] != BONE_AST_NONE;
    }
    CHECK(saw_field);
    CHECK(saw_tuple);
    free_compilation(&compilation);

    static const char invalid[] =
        "module invalid_recursive_patterns\n"
        "record Pair { left: Int64, right: Bool, }\n"
        "record Other { left: Int64, }\n"
        "enum State { idle, item(value: Pair), }\n"
        "function tuple_kind(value: Bool) -> Int64 { return match value { (a, b) => 0, _ => 1 } }\n"
        "function record_head(value: Pair) -> Int64 { return match value { Other { left } => 0, _ => 1 } }\n"
        "function fields(value: Pair) -> Int64 { return match value {\n"
        " Pair { missing, left, left = again } => 0, _ => 1 } }\n"
        "function payload(value: State) -> Int64 { return match value { idle() => 0, item() => 1 } }\n"
        "function bool_leaf(value: State) -> Int64 { return match value {\n"
        " idle => 0, item(true) => 1 } }\n"
        "function guard_type(value: Bool) -> Int64 { return match value {\n"
        " true if 1 => 1, false => 0, true => 2 } }\n"
        "enum Bits { bits(value: (Bool, Bool)), }\n"
        "function nested_incomplete(value: Bits) -> Int64 { return match value {\n"
        " bits((true, _)) => 1, bits((false, true)) => 2 } }\n"
        "function nested_unreachable(value: Bits) -> Int64 { return match value {\n"
        " bits((true, _)) => 1, bits((false, _)) => 2, bits((false, true)) => 3 } }\n"
        "enum List { nil, cons(tail: List), }\n"
        "function recursive_incomplete(value: List) -> Int64 { return match value {\n"
        " nil => 0, cons(nil) => 1 } }\n"
        "function recursive_unreachable(value: List) -> Int64 { return match value {\n"
        " nil => 0, cons(_) => 1, cons(nil) => 2 } }\n";
    CHECK(compile_source(&compilation, invalid));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") >= 9);
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-003"));
    free_compilation(&compilation);
}

static void test_recursive_uninhabited_match_domains(void) {
    static const char valid[] =
        "module recursive_uninhabited\n"
        "enum Never {}\n"
        "enum Loop { stop(never: Never), next(value: Loop) }\n"
        "enum First { stop(never: Never), second(value: Second) }\n"
        "enum Second { first(value: First) }\n"
        "record Holder { value: Nested }\n"
        "enum Nested { stop(never: Never), tuple(value: (Nested, Bool)), "
            "boxed(value: Holder) }\n"
        "enum Generic<T> { stop(never: Never), next(value: Generic<T>) }\n"
        "enum List { nil, cons(value: List) }\n"
        "function direct(value: Loop) -> Int64 { return match value {} }\n"
        "function mutual(value: First) -> Int64 { return match value {} }\n"
        "function nested(value: Nested) -> Int64 { return match value {} }\n"
        "function generic(value: Generic<Int64>) -> Int64 { return match value {} }\n"
        "function list(value: List) -> Int64 { return match value { "
            "nil => 0, cons(_) => 1 } }\n";
    TestCompilation compilation;
    bool compiled = compile_source(&compilation, valid);
    CHECK(compiled);
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t empty_matches = 0;
    if (compiled) {
        for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
            ++expression) {
            const BoneExpr *node = &compilation.syntax.expressions[expression];
            if (node->kind == BONE_EXPR_MATCH
                && node->as.match_expr.first_arm == BONE_AST_NONE) {
                CHECK(compilation.types.expressions[expression].kind == BONE_TYPE_NEVER);
                ++empty_matches;
            }
        }
    }
    CHECK(empty_matches == 4);
    free_compilation(&compilation);

    static const char impossible_arm[] =
        "module impossible_recursive_arm\n"
        "enum Never {}\n"
        "enum Loop { stop(never: Never), next(value: Loop) }\n"
        "function bad(value: Loop) -> Int64 { return match value { next(_) => 0 } }\n";
    CHECK(compile_source(&compilation, impossible_arm));
    CHECK(has_diagnostic(&compilation, "BONE-MATCH-001"));
    bool unreachable = false;
    for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
        unreachable = unreachable || strstr(compilation.diagnostics.items[index].message,
            "structurally unreachable") != NULL;
    }
    CHECK(unreachable);
    free_compilation(&compilation);
}

static void test_types_that_contain_themselves(void) {
    TestCompilation compilation;
    /* No value of these could exist: each needs one of itself first. */
    static const char *const rejected[] = {
        "module direct\nrecord Node { value: Int64, next: Node }\n",
        "module through_record\nrecord A { b: B }\nrecord B { a: A }\n",
        "module through_tuple\nrecord Node { pair: (Int64, Node) }\n",
        "module through_generic\nrecord Box<T> { value: T }\n"
            "record Node { inner: Box<Node> }\n",
        "module no_base_case\nenum Chain { link(rest: Chain), "
            "pair(left: Chain, right: Int64) }\n",
    };
    for (size_t index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index) {
        CHECK(compile_source(&compilation, rejected[index]));
        CHECK(has_diagnostic(&compilation, "BONE-TYPE-031"));
        free_compilation(&compilation);
    }
    /* A type that merely holds such a type is not reported a second time. */
    CHECK(compile_source(&compilation,
        "module holder\nrecord Node { next: Node }\nrecord Holder { node: Node }\n"));
    CHECK(compilation.diagnostics.count == 1
        && strcmp(compilation.diagnostics.items[0].code, "BONE-TYPE-031") == 0);
    free_compilation(&compilation);
    /* Recursion through a variant with an alternative has values. */
    CHECK(compile_source(&compilation,
        "module legal\n"
        "enum List { nil, cons(head: Int64, tail: List) }\n"
        "record Box<T> { value: T }\n"
        "record Tree { left: Option<Tree>, right: Option<Box<Tree>>, list: List }\n"
        "enum Rose<T> { leaf(value: T), node(children: Box<Rose<T>>) }\n"
        "enum Never {}\nrecord Empty { never: Never }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_nested_bare_enum_variant_ambiguity(void) {
    static const char invalid[] =
        "module nested_variant_ambiguity\n"
        "enum Maybe { none, some, }\n"
        "enum Wrap { wrap(value: Maybe), }\n"
        "function ambiguous(value: Wrap) -> Int64 { return match value { "
        "wrap(none) => 1, wrap(some()) => 2 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, invalid));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 2);
    bool explained = false;
    for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
        explained = explained || strstr(compilation.diagnostics.items[index].message,
            "write 'none()'") != NULL;
    }
    CHECK(explained);
    free_compilation(&compilation);

    static const char valid[] =
        "module explicit_nested_variant\n"
        "enum Maybe { none, some, }\n"
        "enum Wrap { wrap(value: Maybe), }\n"
        "function explicit(value: Wrap) -> Int64 { return match value { "
        "wrap(none()) => 1, wrap(some()) => 2 } }\n";
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_invalid_enum_constructor(void) {
    static const char text[] =
        "module invalid_constructor\n"
        "enum State { idle, running(speed: Int64), pair(left: Int64, ready: Bool), }\n"
        "function wrong_type() -> State { return State.running(speed = true) }\n"
        "function wrong_count() -> State { return State.running() }\n"
        "function wrong_name() -> State { return State.running(value = 1) }\n"
        "function mixed() -> State { return State.pair(left = 1, true) }\n"
        "function runtime(state: State) -> State { return state.running(1) }\n"
        "function unknown() -> State { return State.missing }\n"
        "function constructor_choice(flag: Bool) -> State {\n"
        "    let constructor = if flag { State.running } else { State.pair }\n"
        "    return constructor(1)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-014"));
    free_compilation(&compilation);
}

static void test_capability_operation_calls(void) {
    static const char text[] =
        "module capability_calls\n"
        "capability Clock {\n"
        "    function offset(delta: Int64) -> Int64\n"
        "    effects { clock.read<Self> }\n"
        "}\n"
        "function read(clock: capability Clock) -> Int64 {\n"
        "    let first = clock\n"
        "    let second = first\n"
        "    let operation = second.offset\n"
        "    let alias = operation\n"
        "    return alias(delta = 1)\n"
        "}\n"
        "function unused(clock: capability Clock) -> Int64 {\n"
        "    let operation = clock.offset\n"
        "    return 1\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    bool found_operation = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.types.expressions[index].kind == BONE_TYPE_CAPABILITY_OPERATION) {
            found_operation = true;
        }
    }
    CHECK(found_operation);
    BoneParameterId origin = compilation.syntax.items[1].first_parameter;
    size_t capability_locals = 0;
    size_t operation_locals = 0;
    for (size_t index = 0; index < compilation.hir.local_count; ++index) {
        if (compilation.hir.locals[index].owner == 1) {
            if (compilation.types.local_capability_origins[index] != BONE_AST_NONE) {
                CHECK(provenance_equals(
                    &compilation.types,
                    compilation.types.local_capability_origins[index],
                    &origin,
                    1
                ));
                ++capability_locals;
            }
            if (compilation.types.local_operation_origins[index] != BONE_AST_NONE) {
                CHECK(provenance_equals(
                    &compilation.types,
                    compilation.types.local_operation_origins[index],
                    &origin,
                    1
                ));
                ++operation_locals;
            }
        }
    }
    CHECK(capability_locals == 3);
    CHECK(operation_locals == 2);
    free_compilation(&compilation);
}

static void test_invalid_capability_operations(void) {
    static const char text[] =
        "module invalid_capability_calls\n"
        "capability Clock { function offset(delta: Int64) -> Int64 effects { pure } }\n"
        "function wrong_type(clock: capability Clock) -> Int64 { return clock.offset(true) }\n"
        "function missing(clock: capability Clock) -> Int64 { return clock.missing() }\n"
        "function no_authority(clock: Clock) -> Int64 { return clock.offset(1) }\n"
        "function indirect(clock: capability Clock) -> Int64 {\n"
        "    let operation = clock.offset\n"
        "    return operation(1)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-005"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-015"));
    free_compilation(&compilation);
}

static void test_computed_capability_provenance(void) {
    static const char text[] =
        "module computed_capability\n"
        "enum Empty {}\n"
        "capability Clock { function offset(delta: Int64) -> Int64 effects { pure } }\n"
        "function direct_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    return (if flag { clock } else { clock }).offset(1)\n"
        "}\n"
        "function aliased_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    let selected = if flag { clock } else { clock }\n"
        "    return selected.offset(1)\n"
        "}\n"
        "function direct_match(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    return (match flag { true => clock, false => clock }).offset(1)\n"
        "}\n"
        "function aliased_match(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    let selected = match flag { true => clock, false => clock }\n"
        "    return selected.offset(1)\n"
        "}\n"
        "function direct_operation_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    return (if flag { clock.offset } else { clock.offset })(1)\n"
        "}\n"
        "function aliased_operation_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    let selected = if flag { clock.offset } else { clock.offset }\n"
        "    return selected(1)\n"
        "}\n"
        "function operation_match(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    let selected = match flag { true => clock.offset, false => clock.offset }\n"
        "    return selected(1)\n"
        "}\n"
        "function ignore_never(\n"
        "    flag: Bool, impossible: Empty, clock: capability Clock,\n"
        ") -> Int64 {\n"
        "    let selected = if flag { match impossible {} } else { clock }\n"
        "    return selected.offset(1)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_mixed_computed_capability_provenance(void) {
    static const char capability_text[] =
        "module mixed_capability\n"
        "capability Clock { function offset(delta: Int64) -> Int64 effects { pure } }\n"
        "function mixed(flag: Bool, first: capability Clock, second: capability Clock)\n"
        "-> Int64 { return (if flag { first } else { second }).offset(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, capability_text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneParameterId first = compilation.syntax.parameters[
        compilation.syntax.items[1].first_parameter
    ].next;
    BoneParameterId roots[] = {
        first,
        compilation.syntax.parameters[first].next,
    };
    bool found_mixed = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_IF
            && compilation.types.expressions[index].kind == BONE_TYPE_NOMINAL) {
            CHECK(provenance_equals(
                &compilation.types,
                compilation.types.expression_capability_origins[index],
                roots,
                2
            ));
            found_mixed = true;
        }
    }
    CHECK(found_mixed);
    free_compilation(&compilation);

    static const char operation_text[] =
        "module mixed_operation\n"
        "capability Clock { function offset(delta: Int64) -> Int64 effects { pure } }\n"
        "function mixed(flag: Bool, first: capability Clock, second: capability Clock)\n"
        "-> Int64 { return (if flag { first.offset } else { second.offset })(1) }\n";
    CHECK(compile_source(&compilation, operation_text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    first = compilation.syntax.parameters[compilation.syntax.items[1].first_parameter].next;
    roots[0] = first;
    roots[1] = compilation.syntax.parameters[first].next;
    found_mixed = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_IF
            && compilation.types.expressions[index].kind
                == BONE_TYPE_CAPABILITY_OPERATION) {
            CHECK(provenance_equals(
                &compilation.types,
                compilation.types.expression_operation_origins[index],
                roots,
                2
            ));
            found_mixed = true;
        }
    }
    CHECK(found_mixed);
    free_compilation(&compilation);
}

static void test_mixed_match_alias_and_never_provenance(void) {
    static const char text[] =
        "module mixed_match_provenance\n"
        "enum Empty {}\n"
        "capability Clock { function now() -> Int64 effects { pure } }\n"
        "function sample(\n"
        "    flag: Bool, impossible: Empty,\n"
        "    first: capability Clock, second: capability Clock,\n"
        ") -> Int64 {\n"
        "    let selected = match flag { true => first, false => second }\n"
        "    let operation = match flag { true => selected.now, false => first.now }\n"
        "    let reachable = if flag { match impossible {} } else { selected }\n"
        "    return operation() + reachable.now()\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneParameterId parameter = compilation.syntax.items[2].first_parameter;
    parameter = compilation.syntax.parameters[parameter].next;
    BoneParameterId roots[] = {
        compilation.syntax.parameters[parameter].next,
        compilation.syntax.parameters[
            compilation.syntax.parameters[parameter].next
        ].next,
    };
    size_t mixed = 0;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        BoneProvenanceId id = compilation.types.expressions[index].kind
                == BONE_TYPE_CAPABILITY_OPERATION
            ? compilation.types.expression_operation_origins[index]
            : compilation.types.expression_capability_origins[index];
        if (provenance_equals(&compilation.types, id, roots, 2)) ++mixed;
    }
    CHECK(mixed >= 5);
    free_compilation(&compilation);
}

static void test_invalid_capability_declarations(void) {
    static const char text[] =
        "module invalid_capability_declarations\n"
        "capability Broken {\n"
        "    function duplicate(value: Int64) -> Int64 effects { pure }\n"
        "    function duplicate(value: Int64) -> Int64 effects { pure }\n"
        "    function unresolved(value: Missing) -> Missing effects { pure }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-009"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-015"));
    free_compilation(&compilation);
}

static void test_general_function_types(void) {
    static const char text[] =
        "module general_function_types\n"
        "capability Registry {\n"
        "    function keep(\n"
        "        callback: function(Int64) -> Bool effects { panic },\n"
        "    ) -> function(Int64) -> Bool effects { panic } effects { pure }\n"
        "}\n"
        "function keep(\n"
        "    callback: function(Int64) -> Bool effects {\n"
        "        panic\n"
        "        diverge\n"
        "    },\n"
        ") -> function(Int64) -> Bool effects {\n"
        "    diverge\n"
        "    panic\n"
        "} { return callback }\n"
        "function keep_pure(\n"
        "    callback: function() -> Int64 effects { pure },\n"
        ") -> function() -> Int64 effects {} { return callback }\n"
        "function invoke(\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        "    value: Int64,\n"
        ") -> Bool { return callback(value) }\n"
        "function widen(\n"
        "    callback: function() -> Int64 effects { pure },\n"
        ") -> function() -> Int64 effects { panic } { return callback }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_type_count >= 4);
    for (size_t index = 0; index < compilation.types.function_type_count; ++index) {
        const BoneFunctionType *function = &compilation.types.function_types[index];
        CHECK(function->result.kind != BONE_TYPE_ERROR);
        CHECK(function->effects.count <= 2);
    }
    free_compilation(&compilation);
}

static void test_invalid_general_function_types(void) {
    static const char text[] =
        "module invalid_general_function_types\n"
        "function wrong_effect(\n"
        "    callback: function(Int64) -> Bool effects { panic },\n"
        ") -> function(Int64) -> Bool effects { diverge } { return callback }\n"
        "function invalid_rows(\n"
        "    duplicate: function() -> Int64 effects { panic, panic },\n"
        "    mixed: function() -> Int64 effects { pure, panic },\n"
        ") -> Int64 { return 1 }\n"
        "function invoke(\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Bool { return callback(true) }\n"
        "function wrong_count(\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Bool { return callback() }\n"
        "function named(\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Bool { return callback(value = 1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-001") == 2);
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-005"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-006"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-012"));
    free_compilation(&compilation);
}

static void test_invalid_return_authority_contract(void) {
    static const char text[] =
        "module invalid_return_authority\n"
        "capability Restricted {}\n"
        "capability Root {\n"
        "    function restrict() -> capability Restricted\n"
        "    authority { result derives_from Self }\n"
        "    effects { pure }\n"
        "}\n"
        "function lie(\n"
        "    claimed: capability Root,\n"
        "    actual: capability Root,\n"
        ") -> capability Restricted\n"
        "authority { result derives_from claimed }\n"
        "effects { pure } { return actual.restrict() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module nested_function_authority\n"
        "record Holder { callback: function() -> Int64 effects { pure } }\n"
        "function replace(target: inout Holder, source: Holder) -> () { "
        "target = source }\n"));
    /* A function value bound to no capability is plain data: assigning a
       record that holds one carries no authority. */
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module whole_function_authority\n"
        "function callback() -> Int64 effects { pure } { return 1 }\n"
        "function run() -> Int64 effects { pure } { var value = callback\n"
        "value = callback\nreturn value() }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module whole_generic_assignment\n"
        "function replace<T>(target: inout T, source: T) -> () { target = source }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module var_inout_authority\ncapability Token {}\n"
        "record Holder { token: capability Token }\n"
        "function replace(target: inout Holder, source: Holder) -> () { target = source }\n"
        "function swap(left: Holder, right: Holder) -> Holder "
        "{ var slot = left\nreplace(inout slot, right)\nreturn slot }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module var_authority\ncapability Token {}\nrecord Holder { token: capability Token }\n"
        "function swap(left: Holder, right: Holder) -> Holder "
        "{ var slot = left\nslot = right\nreturn slot }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);

    static const char mixed_text[] =
        "module mixed_return_authority\n"
        "capability Root {}\n"
        "function choose(\n"
        "    flag: Bool, claimed: capability Root, other: capability Root,\n"
        ") -> capability Root\n"
        "authority { result derives_from claimed }\n"
        "effects { pure } { return if flag { claimed } else { other } }\n";
    CHECK(compile_source(&compilation, mixed_text));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module projected_function_authority\n"
        "function callback() -> Int64 effects { pure } { return 1 }\n"
        "record Holder { value: function() -> Int64 effects { pure } }\n"
        "function replace(target: inout Holder, source: Holder) -> () { "
        "target.value = source.value }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module projected_provenance\ncapability Token {}\n"
        "record Holder { token: capability Token }\n"
        "function bad(left: capability Token, right: capability Token) -> Int64 { "
        "var value = Holder { token = left }\nvalue.token = right\nreturn 0 }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);
}

static void test_invalid_derived_capabilities(void) {
    static const char text[] =
        "module invalid_derived_capabilities\n"
        "capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> }\n"
        "}\n"
        "capability Other {}\n"
        "capability ReadFileSystem from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> } {\n"
        "        return source.read(path)\n"
        "    }\n"
        "}\n"
        "capability NarrowFileSystem from source: capability ReadFileSystem {}\n"
        "capability ExactFileSystem from source: capability FileSystem {}\n"
        "function wrong_source(fs: capability Other) -> capability ReadFileSystem {\n"
        "    return ReadFileSystem { source = fs }\n"
        "}\n"
        "function extra(fs: capability FileSystem) -> capability ReadFileSystem {\n"
        "    return ReadFileSystem { source = fs, extra = fs }\n"
        "}\n"
        "function missing() -> capability ReadFileSystem { return ReadFileSystem {} }\n"
        "function expose(fs: capability FileSystem) -> capability FileSystem {\n"
        "    let restricted = ReadFileSystem { source = fs }\n"
        "    return restricted.source\n"
        "}\n"
        "function nominal(fs: capability FileSystem) -> capability ReadFileSystem {\n"
        "    return fs\n"
        "}\n"
        "function derived_substitution(fs: capability FileSystem) -> capability ExactFileSystem {\n"
        "    let narrow = NarrowFileSystem { source = ReadFileSystem { source = fs } }\n"
        "    return ExactFileSystem { source = narrow }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-015") >= 6);
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    free_compilation(&compilation);
}

static void test_derived_capability_cycles(void) {
    static const char text[] =
        "module derived_capability_cycles\n"
        "capability First from second: capability Second {}\n"
        "capability Second from first: capability First {}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-015"));
    free_compilation(&compilation);
}

static void test_contract_expression_types(void) {
    static const char text[] =
        "module contract_expression_types\n"
        "function sample(value: Int64) -> Int64\n"
        "requires { value > 0 }\n"
        "ensures { result == old(value) }\n"
        "{ return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.syntax.contract_condition_count == 2);
    for (size_t index = 0; index < compilation.syntax.contract_condition_count; ++index) {
        BoneExprId expression = compilation.syntax.contract_conditions[index].expression;
        CHECK(compilation.types.expressions[expression].kind == BONE_TYPE_BOOL);
        CHECK(compilation.types.expression_capability_origins[expression] == BONE_AST_NONE);
        CHECK(compilation.types.expression_operation_origins[expression] == BONE_AST_NONE);
    }

    free_compilation(&compilation);
}

/* Compiles `text` and checks that it has `count` diagnostics with `code`,
   the first of them over `span` when that is not NULL. */
static void check_diagnostic(
    const char *text,
    const char *code,
    size_t count,
    const char *span
) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    size_t found = diagnostic_count(&compilation, code);
    CHECK(found == count);
    if (found != count) {
        fprintf(stderr, "expected %zu %s:\n", count, code);
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    if (span != NULL) {
        for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
            if (strcmp(compilation.diagnostics.items[index].code, code) != 0) continue;
            CHECK(span_text_equal(&compilation.source,
                compilation.diagnostics.items[index].span, span));
            break;
        }
    }
    free_compilation(&compilation);
}

static BoneDefId find_definition(const TestCompilation *compilation, const char *name) {
    for (size_t index = 0; index < compilation->hir.definition_count; ++index) {
        if (span_text_equal(&compilation->source,
                compilation->hir.definitions[index].name, name)) return index;
    }
    return BONE_AST_NONE;
}

static void test_fails_guard_diagnostics(void) {
    /* The error of a guard has one of the declared error types. */
    check_diagnostic(
        "module undeclared_guard\n"
        "enum E { a }\n"
        "enum F { b }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { F.b when x < 0 } { return x }\n",
        "BONE-FAIL-004", 1, "F.b");
    /* A function that declares no fails<…> at all gets the same error. */
    check_diagnostic(
        "module guard_without_fails\n"
        "enum E { a }\n"
        "function f(x: Int64) -> Int64 effects { pure }\n"
        "fails { E.a when x < 0 } { return x }\n",
        "BONE-FAIL-004", 1, "E.a");
    /* Neither the condition nor the error of a guard may fail. */
    check_diagnostic(
        "module failing_guard\n"
        "enum E { a }\n"
        "function h() -> Bool effects { fails<E> } { return true }\n"
        "function k() -> E effects { fails<E> } { return E.a }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { E.a when try h(), try k() when x > 0 } { return x }\n",
        "BONE-FAIL-008", 2, "h()");
    check_diagnostic(
        "module failing_guard_error\n"
        "enum E { a }\n"
        "function k() -> E effects { fails<E> } { return E.a }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { try k() when x > 0 } { return x }\n",
        "BONE-FAIL-008", 1, "k()");
    /* The old form, a variant name with a condition, is a guard whose error
       is an unresolved name; a type name with a condition is a type name
       used as a value. */
    check_diagnostic(
        "module old_form\n"
        "enum E { a }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { a when x < 0 } { return x }\n",
        "BONE-RESOLVE-002", 1, "a");
    check_diagnostic(
        "module type_guard\n"
        "enum E { a }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { E when x < 0 } { return x }\n",
        "BONE-TYPE-033", 1, "E");
    check_diagnostic(
        "module type_value\n"
        "enum E { a }\n"
        "function g() -> Int64 { let y = E\nreturn 1 }\n",
        "BONE-TYPE-033", 1, "E");
    check_diagnostic(
        "module guard_condition\n"
        "enum E { a }\n"
        "function f(x: Int64) -> Int64 effects { fails<E> }\n"
        "fails { E.a when x } { return x }\n",
        "BONE-CONTRACT-001", 1, NULL);

    /* A private function without an effects clause gains the error type of
       its guard, so a caller needs `try`. */
    static const char inferred[] =
        "module inferred_guard\n"
        "enum E { a }\n"
        "function f(x: Int64) -> Int64\n"
        "fails { E.a when x < 0 } { return x }\n"
        "function caller(x: Int64) -> Int64 { return f(x) }\n"
        "function handled(x: Int64) -> Int64 { return try f(x) recover { a => 0 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, inferred));
    CHECK(diagnostic_count(&compilation, "BONE-FAIL-001") == 1);
    CHECK(compilation.diagnostics.count == 1);
    if (compilation.diagnostics.count == 1) {
        CHECK(span_text_equal(&compilation.source,
            compilation.diagnostics.items[0].span, "f(x)"));
    }
    BoneDefId function = find_definition(&compilation, "f");
    BoneDefId error = find_definition(&compilation, "E");
    CHECK(function != BONE_AST_NONE && error != BONE_AST_NONE);
    if (function != BONE_AST_NONE && function < compilation.types.function_error_count) {
        const BoneType *types = NULL;
        size_t count = 0;
        CHECK(bone_type_error_set(&compilation.types,
            compilation.types.function_errors[function], &types, &count));
        CHECK(count == 1);
        if (count == 1 && types != NULL) {
            CHECK(types[0].kind == BONE_TYPE_NOMINAL && types[0].definition == error);
        }
    }
    free_compilation(&compilation);
}

static void test_recover_arm_diagnostics(void) {
    /* An arm naming a type that is both the result and an error type. */
    check_diagnostic(
        "module ambiguous\n"
        "function h(x: Int64) -> Int64 effects { fails<Int64> } { return x }\n"
        "function f(x: Int64) -> Int64 { return try h(x) recover { Int64 => 0 } }\n"
        "function g(x: Int64) -> Int64 { return try h(x) recover { v: Int64 => v } }\n",
        "BONE-FAIL-011", 2, "Int64");
    /* The success arm takes every result: no guard. */
    check_diagnostic(
        "module guarded_success\n"
        "enum E { a }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Bool {\n"
        "    return try h(x) recover { v: Int64 if v > 0 => true, _ => false }\n"
        "}\n",
        "BONE-FAIL-012", 1, NULL);
    /* A second success arm is unreachable. */
    check_diagnostic(
        "module second_success\n"
        "enum E { a }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Bool {\n"
        "    return try h(x) recover { v: Int64 => true, Int64 => false, a => false }\n"
        "}\n",
        "BONE-MATCH-001", 1, NULL);
    /* A typed binding completes its type: a later arm for it is unreachable. */
    check_diagnostic(
        "module after_binding\n"
        "enum E { a, b }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Int64 { return try h(x) recover { e: E => 0, a => 1 } }\n",
        "BONE-MATCH-001", 1, NULL);
    /* A guarded typed binding does not. */
    check_diagnostic(
        "module guarded_binding\n"
        "enum E { a, b }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Int64 {\n"
        "    return try h(x) recover { e: E if x > 0 => 0, a => 1, b => 2 }\n"
        "}\n",
        "BONE-MATCH-001", 0, NULL);
    /* A typed arm naming neither the result nor an error type. */
    check_diagnostic(
        "module foreign_type\n"
        "enum E { a }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Int64 { return try h(x) recover { t: Text => 0, a => 1 } }\n",
        "BONE-FAIL-007", 1, "t: Text");
    /* With a success arm every arm produces one common type. */
    check_diagnostic(
        "module mixed_arms\n"
        "enum E { a }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Bool { return try h(x) recover { v: Int64 => true, a => 1 } }\n",
        "BONE-FAIL-006", 1, NULL);
    /* Arms that leave do not constrain the common type. */
    check_diagnostic(
        "module leaving_arm\n"
        "enum E { a }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function f(x: Int64) -> Bool {\n"
        "    return try h(x) recover { v: Int64 => v > 0, a => { return false } }\n"
        "}\n",
        "BONE-FAIL-006", 0, NULL);
}

static void test_recover_success_arm_types(void) {
    static const char text[] =
        "module success_arms\n"
        "enum E { a, b }\n"
        "enum Level { low, high }\n"
        "function h(x: Int64) -> Int64 effects { fails<E> } { return x }\n"
        "function u(x: Int64) -> () effects { fails<E> } { return () }\n"
        "function to_bool(x: Int64) -> Bool {\n"
        "    return try h(x) recover { v: Int64 => v > 0, a => false, b => true }\n"
        "}\n"
        "function to_level(x: Int64) -> Level {\n"
        "    return try h(x) recover { whole: E => Level.low, Int64 => Level.high }\n"
        "}\n"
        "function to_unit(x: Int64) -> () {\n"
        "    return try u(x) recover { () => (), a => (), b => () }\n"
        "}\n"
        "function plain(x: Int64) -> Int64 { return try h(x) recover { other: E => 0 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneDefId level = find_definition(&compilation, "Level");
    BoneDefId error = find_definition(&compilation, "E");
    CHECK(level != BONE_AST_NONE && error != BONE_AST_NONE);
    /* The type of each `try … recover` in the order written. */
    size_t tries = 0;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind != BONE_EXPR_TRY) continue;
        BoneType type = compilation.types.expressions[index];
        if (tries == 0) CHECK(type.kind == BONE_TYPE_BOOL);
        if (tries == 1) CHECK(type.kind == BONE_TYPE_NOMINAL && type.definition == level);
        if (tries == 2) CHECK(type.kind == BONE_TYPE_UNIT);
        /* Without a success arm the value is the call's. */
        if (tries == 3) CHECK(type.kind == BONE_TYPE_INT64);
        ++tries;
    }
    CHECK(tries == 4);
    /* pattern_results marks exactly the three success arms. */
    CHECK(compilation.types.pattern_results != NULL);
    CHECK(compilation.types.pattern_result_count == compilation.syntax.pattern_count);
    size_t results = 0;
    for (size_t index = 0; index < compilation.syntax.pattern_count
            && index < compilation.types.pattern_result_count; ++index) {
        BoneSpan span = compilation.syntax.patterns[index].span;
        bool success = span_text_equal(&compilation.source, span, "v: Int64")
            || span_text_equal(&compilation.source, span, "Int64")
            || span_text_equal(&compilation.source, span, "()");
        CHECK(compilation.types.pattern_results[index] == success);
        results += compilation.types.pattern_results[index] ? 1 : 0;
    }
    CHECK(results == 3);
    /* A success binding has the result type, a typed error binding the
       error type. */
    size_t bindings = 0;
    for (size_t index = 0; index < compilation.hir.local_count; ++index) {
        BoneSpan name = compilation.hir.locals[index].name;
        BoneType type = compilation.types.locals[index];
        if (span_text_equal(&compilation.source, name, "v")) {
            CHECK(type.kind == BONE_TYPE_INT64);
            ++bindings;
        } else if (span_text_equal(&compilation.source, name, "whole")
            || span_text_equal(&compilation.source, name, "other")) {
            CHECK(type.kind == BONE_TYPE_NOMINAL && type.definition == error);
            ++bindings;
        }
    }
    CHECK(bindings == 3);
    free_compilation(&compilation);
}

static void test_traits_bounds_and_method_metadata(void) {
    static const char valid[] =
        "module traits\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"ok\" } }\n"
        "function render<T: Show>(value: T) -> Text effects { pure } { return value.show() }\n"
        "function concrete(value: Int64) -> Text effects { pure } { return value.show() }\n"
        "function instantiate(value: Int64) -> Text effects { pure } { return render(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    if (bone_diagnostics_has_errors(&compilation.diagnostics))
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t requirements = 0;
    size_t implementations = 0;
    for (BoneExprId call = 0; call < compilation.types.method_resolution_count; ++call) {
        const BoneMethodResolution *method = bone_type_method_resolution(&compilation.types, call);
        if (method == NULL) continue;
        requirements += method->kind == BONE_METHOD_RESOLUTION_REQUIREMENT;
        implementations += method->kind == BONE_METHOD_RESOLUTION_IMPLEMENTATION;
    }
    CHECK(requirements == 1);
    CHECK(implementations == 1);
    free_compilation(&compilation);

    static const char bad_bound[] =
        "module bad_bound\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "function render<T: Show>(value: T) -> Text effects { pure } { return value.show() }\n"
        "function bad(value: Bool) -> Text effects { pure } { return render(value) }\n";
    CHECK(compile_source(&compilation, bad_bound));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-022"));
    free_compilation(&compilation);

    static const char mismatch[] =
        "module mismatch\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Int64 effects { pure } { return 1 } }\n";
    CHECK(compile_source(&compilation, mismatch));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-023"));
    free_compilation(&compilation);

    static const char method_value[] =
        "module method_value\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"ok\" } }\n"
        "function bad(value: Int64) -> Int64 effects { pure } { let method = value.show\nreturn 1 }\n";
    CHECK(compile_source(&compilation, method_value));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-021"));
    free_compilation(&compilation);
}

static void test_nested_self_substitution_growth(void) {
    static const char text[] =
        "module nested_self\n"
        "record Pair<A, B> { left: A, right: B }\n"
        "trait Nested {\n"
        " function nested(self: Self, value: Pair<Pair<Pair<Pair<Pair<Pair<Pair<Pair<Pair<Self, Self>, Self>, Self>, Self>, Self>, Self>, Self>, Self>, Self>) -> Self effects { pure }\n"
        "}\n"
        "implementation Nested for Int64 {\n"
        " function nested(self: Self, value: Pair<Pair<Pair<Pair<Pair<Pair<Pair<Pair<Pair<Self, Self>, Self>, Self>, Self>, Self>, Self>, Self>, Self>, Self>) -> Self effects { pure } { return self }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.type_application_count > 16);
    CHECK(compilation.types.type_application_argument_count > 32);
    free_compilation(&compilation);
}

static void test_mutable_local_types_and_targets(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module mutable_types\n"
        "function good(flag: Bool) -> Int64 { var value = 1\n{ var value = 2\n"
        "value = 3 }\nvalue = if flag { 2 } else { 3 }\nreturn value }\n"
        "function contextual() -> Option<Int64> { var value = Option.some(1)\n"
        "value = Option.none\nreturn value }\n"
        "record Box<T> { value: T }\nrecord Outer<T> { box: Box<T> }\n"
        "function nested(value: Int64, other: Int64) -> Int64 { "
        "var outer = Outer<Int64> { box = Box<Int64> { value = value } }\n"
        "outer.box.value = other\nreturn outer.box.value }\n"
        "function inout_direct(value: inout Int64) -> () { value = 2 }\n"
        "function inout_field(value: inout Outer<Int64>) -> () { "
        "value.box.value = 3 }\n"));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t mutable_count = 0;
    for (size_t index = 0; index < compilation.hir.local_count; ++index) {
        mutable_count += compilation.hir.locals[index].mutable;
    }
    CHECK(mutable_count == 4);
    free_compilation(&compilation);

    static const char *invalid[] = {
        "module immutable\nfunction f() -> Int64 { let value = 1\nvalue = 2\nreturn value }\n",
        "module parameter\nfunction f(value: Int64) -> Int64 { value = 2\nreturn value }\n",
        ("module owned_parameter\nrecord Pair { left: Int64 }\n"
            "function f(value: Pair) -> Int64 { value.left = 2\nreturn value.left }\n"),
        "module mismatch\nfunction f() -> Int64 { var value = 1\nvalue = true\nreturn value }\n",
        ("module shared_parameter\nrecord Pair { left: Int64 }\n"
            "function f(value: borrow Pair) -> Int64 { value.left = 2\nreturn value.left }\n"),
        ("module projected_authority\ncapability Token {}\n"
            "record Box { token: capability Token }\n"
            "function replace(target: inout Box, source: Box) -> () { "
            "target.token = source.token }\n"),
        ("module computed_target\nrecord Pair { left: Int64 }\n"
            "function make() -> Pair { return Pair { left = 1 } }\n"
            "function f() -> () { make().left = 2 }\n"),
        ("module leaf_mismatch\nrecord Pair { left: Int64 }\nfunction f() -> () { "
            "var value = Pair { left = 1 }\nvalue.left = true }\n"),
        ("module pattern_target\nenum Choice { item(value: Int64) }\n"
            "function f(choice: Choice) -> () { match choice { "
            "item(value) => { value = 2 } } }\n"),
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        CHECK(compile_source(&compilation, invalid[index]));
        CHECK(has_diagnostic(&compilation,
            index == 5 ? "BONE-AUTHORITY-001"
                : index == 3 || index == 7 ? "BONE-TYPE-002" : "BONE-TYPE-025"));
        free_compilation(&compilation);
    }

    CHECK(compile_source(&compilation,
        "module generic_projected_assignment\nrecord Box<T> { value: T }\n"
        "function replace<T>(target: inout Box<T>, source: T) -> () { "
        "target.value = source }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module provenance\ncapability Token {}\n"
        "function bad(left: capability Token, right: capability Token) -> Int64 "
        "{ var value = left\nvalue = right\nreturn 0 }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-AUTHORITY-001"));
    free_compilation(&compilation);
}

static void test_computed_enum_receiver_methods(void) {
    static const char text[] =
        "module enum_methods\n"
        "enum Choice { left, right }\n"
        "trait Tag { function tag(self: Self) -> Int64 effects { pure } }\n"
        "implementation Tag for Choice { function tag(self: Self) -> Int64 effects { pure } { return 1 } }\n"
        "function make() -> Choice effects { pure } { return Choice.left }\n"
        "function from_call() -> Int64 effects { pure } { return make().tag() }\n"
        "function from_if(flag: Bool) -> Int64 effects { pure } { return (if flag { Choice.left } else { Choice.right }).tag() }\n"
        "function from_block() -> Int64 effects { pure } { return ({ Choice.left }).tag() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t methods = 0;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        methods += bone_type_method_resolution(&compilation.types, expression) != NULL;
    }
    CHECK(methods == 3);
    free_compilation(&compilation);
}

static void test_bound_evidence_forwarding(void) {
    static const char valid[] =
        "module bound_forwarding\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "function inner<U: Show>(value: U) -> Text effects { pure } { return value.show() }\n"
        "function inferred<T: Show>(value: T) -> Text effects { pure } { return inner(value) }\n"
        "function explicit<T: Show>(value: T) -> Text effects { pure } { return inner<T>(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    static const char different[] =
        "module different_bound\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "trait Other { function other(self: Self) -> Text effects { pure } }\n"
        "function inner<U: Show>(value: U) -> Text effects { pure } { return value.show() }\n"
        "function outer<T: Other>(value: T) -> Text effects { pure } { return inner(value) }\n";
    CHECK(compile_source(&compilation, different));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-022"));
    free_compilation(&compilation);

    static const char unbounded[] =
        "module no_bound\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "function inner<U: Show>(value: U) -> Text effects { pure } { return value.show() }\n"
        "function outer<T>(value: T) -> Text effects { pure } { return inner<T>(value) }\n";
    CHECK(compile_source(&compilation, unbounded));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-022"));
    free_compilation(&compilation);
}

static void test_method_named_arguments(void) {
    static const char valid[] =
        "module method_names\n"
        "trait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\n"
        "implementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\n"
        "function call(value: Int64) -> Int64 effects { pure } { return value.mix(left = 2, right = true) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    static const char *invalid[] = {
        "module unknown\ntrait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\nimplementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\nfunction bad(value: Int64) -> Int64 effects { pure } { return value.mix(missing = 1, right = true) }\n",
        "module duplicate\ntrait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\nimplementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\nfunction bad(value: Int64) -> Int64 effects { pure } { return value.mix(left = 1, left = 2) }\n",
        "module missing\ntrait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\nimplementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\nfunction bad(value: Int64) -> Int64 effects { pure } { return value.mix(left = 1) }\n",
        "module positional_after\ntrait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\nimplementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\nfunction bad(value: Int64) -> Int64 effects { pure } { return value.mix(left = 1, true) }\n",
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        CHECK(compile_source(&compilation, invalid[index]));
        CHECK(has_diagnostic(&compilation,
            index == 2 ? "BONE-TYPE-006" : "BONE-TYPE-012"));
        free_compilation(&compilation);
    }
}

static void test_distinct_type_identity_and_construction(void) {
    static const char text[] =
        "module distinct_types\n"
        "type UserId = distinct Int64\n"
        "type Count = distinct Int64\n"
        "type Wrapped<T> = distinct Option<T>\n"
        "trait Tag { function tag(self: Self) -> Int64 effects { pure } }\n"
        "implementation Tag for UserId {\n"
        "    function tag(self: Self) -> Int64 effects { pure } { return 1 }\n"
        "}\n"
        "implementation Tag for Wrapped<Int64> {\n"
        "    function tag(self: Self) -> Int64 effects { pure } { return 2 }\n"
        "}\n"
        "function user() -> UserId { return UserId(1) }\n"
        "function count() -> Count { return Count(1) }\n"
        "function wrapped(value: Option<Int64>) -> Wrapped<Int64> {\n"
        "    return Wrapped<Int64>(value)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.definitions[0].kind == BONE_TYPE_NOMINAL);
    CHECK(compilation.types.definitions[1].kind == BONE_TYPE_NOMINAL);
    CHECK(compilation.types.definitions[0].definition != compilation.types.definitions[1].definition);
    const BoneTypeRepresentation *user = bone_type_representation(&compilation.types, 0);
    const BoneTypeRepresentation *wrapped = bone_type_representation(&compilation.types, 2);
    CHECK(user != NULL);
    CHECK(wrapped != NULL);
    if (user != NULL) CHECK(user->representation.kind == BONE_TYPE_INT64);
    if (wrapped != NULL) CHECK(wrapped->representation.kind == BONE_TYPE_APPLICATION);
    size_t constructions = 0;
    bool generic = false;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        const BoneTypeConstruction *construction = bone_type_construction(
            &compilation.types, expression
        );
        if (construction == NULL) continue;
        generic = generic || construction->result.kind == BONE_TYPE_APPLICATION;
        ++constructions;
    }
    CHECK(constructions == 3);
    CHECK(generic);
    CHECK(compilation.types.implementation_targets[4].kind == BONE_TYPE_NOMINAL);
    CHECK(compilation.types.implementation_targets[5].kind == BONE_TYPE_APPLICATION);
    free_compilation(&compilation);
}

static void test_refined_type_predicates_and_construction(void) {
    static const char valid[] =
        "module refined_self\n"
        "type Positive = refined Int64 where self > 0\n"
        "type Identity<T> = refined T where true\n"
        "function retain(value: Identity<Int64>) -> Identity<Int64> { return value }\n"
        "function positive() -> Positive { return Positive(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneExprId predicate = compilation.syntax.contract_conditions[0].expression;
    CHECK(compilation.types.expressions[predicate].kind == BONE_TYPE_BOOL);
    free_compilation(&compilation);

    static const char invalid[] =
        "module invalid_refined\n"
        "type NotBool = refined Int64 where self\n"
        "type Positive = refined Int64 where self > 0\n";
    CHECK(compile_source(&compilation, invalid));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-001"));
    free_compilation(&compilation);

    /* Refined types are nominal: two refinements of Int64 do not compare. */
    static const char across_types[] =
        "module refined_across_types\n"
        "type Left = refined Int64 where self > 0\n"
        "type Right = refined Int64 where self > 0\n"
        "function same(a: Left, b: Left) -> Bool effects { pure } { return a == b }\n"
        "function mixed(a: Left, b: Right) -> Bool effects { pure } { return a == b }\n";
    CHECK(compile_source(&compilation, across_types));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-002") == 1);
    free_compilation(&compilation);
}

/* Compiles text and reports whether it has no errors; renders any it has. */
static bool compiles_cleanly(const char *text) {
    TestCompilation compilation;
    bool compiled = compile_source(&compilation, text);
    bool clean = compiled && !bone_diagnostics_has_errors(&compilation.diagnostics);
    if (compiled && !clean) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    free_compilation(&compilation);
    return clean;
}

/* Compiles text and counts the diagnostics it reports with code. */
static size_t compiled_code_count(const char *text, const char *code) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    size_t count = diagnostic_count(&compilation, code);
    free_compilation(&compilation);
    return count;
}

static void test_text_operators(void) {
    CHECK(compiles_cleanly(
        "module text_operators\n"
        "function join(a: Text, b: Text) -> Text effects { pure } { return a + b + \"!\" }\n"
        "function ordered(a: Text, b: Text) -> Bool effects { pure } "
        "{ return a < b || a <= b || a > b || a >= b }\n"
        "function grow(a: Text) -> Text effects { pure } "
        "{ var text = a\ntext += \"?\"\nreturn text }\n"));
    CHECK(compiled_code_count(
        "module mixed_join\n"
        "function f(a: Text) -> Text effects { pure } { return a + 1 }\n",
        "BONE-TYPE-002") == 1);
    CHECK(compiled_code_count(
        "module mixed_join\n"
        "function f(a: Text) -> Int64 effects { pure } { return 1 + a }\n",
        "BONE-TYPE-002") == 1);
    CHECK(compiled_code_count(
        "module mixed_order\n"
        "function f(a: Text) -> Bool effects { pure } { return a < 1 }\n",
        "BONE-TYPE-002") == 1);
    CHECK(compiled_code_count(
        "module mixed_compound\n"
        "function f(a: Text) -> Text effects { pure } { var text = a\ntext += 1\nreturn text }\n",
        "BONE-TYPE-002") == 1);
    /* Text has no arithmetic beyond joining. */
    CHECK(compiled_code_count(
        "module text_minus\n"
        "function f(a: Text, b: Text) -> Text effects { pure } { return a - b }\n",
        "BONE-TYPE-002") == 1);
}

static void test_underlying_value_projection(void) {
    CHECK(compiles_cleanly(
        "module underlying\n"
        "type UserId = distinct Int64\n"
        "type Cents = refined Int64 where self >= 0\n"
        "type Wrapped<T> = distinct Option<T>\n"
        "function raw(id: UserId) -> Int64 effects { pure } { return id.value }\n"
        "function amount(cents: Cents) -> Int64 effects { pure } { return cents.value + 1 }\n"
        "function unwrap(wrapped: Wrapped<Int64>) -> Option<Int64> effects { pure } "
        "{ return wrapped.value }\n"
        "function generic<T>(wrapped: Wrapped<T>) -> Option<T> effects { pure } "
        "{ return wrapped.value }\n"));
    /* `.value` is the underlying value, not the value itself. */
    CHECK(compiled_code_count(
        "module underlying_type\n"
        "type UserId = distinct Int64\n"
        "function same(id: UserId) -> UserId effects { pure } { return id.value }\n",
        "BONE-TYPE-004") == 1);
    /* Other types have no `.value`, apart from a field of that name. */
    CHECK(compiled_code_count(
        "module no_value\n"
        "function f(x: Int64) -> Int64 effects { pure } { return x.value }\n",
        "BONE-TYPE-021") == 1);
    CHECK(compiled_code_count(
        "module no_value\n"
        "record Pair { left: Int64 }\n"
        "function f(pair: Pair) -> Int64 effects { pure } { return pair.value }\n",
        "BONE-TYPE-021") == 1);
    CHECK(compiles_cleanly(
        "module field_value\n"
        "record Box { value: Int64 }\n"
        "function f(box: Box) -> Int64 effects { pure } { return box.value }\n"));
}

static void test_refined_construction_failure(void) {
    static const char prefix[] =
        "enum MoneyError { negative(amount: Int64) }\n"
        "type Cents = refined Int64 where self >= 0 fails MoneyError.negative(self)\n"
        "type Plain = refined Int64 where self >= 0\n";
    char text[1024];
    /* Declared, recovered, and inferred; without `try` the predicate is a
       runtime check as before. */
    (void)snprintf(text, sizeof(text), "module refined_try\n%s%s", prefix,
        "function declared(x: Int64) -> Cents effects { fails<MoneyError> } "
        "{ return try Cents(x) }\n"
        "function recovered(x: Int64) -> Int64 effects { pure } "
        "{ return try amount(x) recover { _ => 0 } }\n"
        "function amount(x: Int64) -> Int64 effects { fails<MoneyError> } "
        "{ let cents = try Cents(x)\nreturn cents.value }\n"
        "function inferred(x: Int64) -> Cents { return try Cents(x) }\n"
        "function caller(x: Int64) -> Cents effects { fails<MoneyError> } "
        "{ return try inferred(x) }\n"
        "function unchecked(x: Int64) -> Cents effects { pure } { return Cents(x) }\n"
        "function plain(x: Int64) -> Plain effects { pure } { return Plain(x) }\n");
    CHECK(compiles_cleanly(text));

    /* The inferred error reaches callers like any other failing call. */
    (void)snprintf(text, sizeof(text), "module refined_inferred\n%s%s", prefix,
        "function inferred(x: Int64) -> Cents { return try Cents(x) }\n"
        "function caller(x: Int64) -> Cents effects { fails<MoneyError> } "
        "{ return inferred(x) }\n");
    CHECK(compiled_code_count(text, "BONE-FAIL-001") == 1);

    (void)snprintf(text, sizeof(text), "module refined_no_error\n%s%s", prefix,
        "function f(x: Int64) -> Plain { return try Plain(x) }\n");
    CHECK(compiled_code_count(text, "BONE-FAIL-002") == 1);

    (void)snprintf(text, sizeof(text), "module refined_pure\n%s%s", prefix,
        "function f(x: Int64) -> Cents effects { pure } { return try Cents(x) }\n");
    CHECK(compiled_code_count(text, "BONE-FAIL-003") == 1);
}

/* Compiles text and expects exactly one diagnostic, with `code`, whose span
   is `span` and whose message contains `message`. */
static void check_single_error(
    const char *text, const char *code, const char *span, const char *message
) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(compilation.diagnostics.count == 1);
    if (compilation.diagnostics.count == 1) {
        const BoneDiagnostic *diagnostic = &compilation.diagnostics.items[0];
        CHECK(strcmp(diagnostic->code, code) == 0);
        CHECK(span_text_equal(&compilation.source, diagnostic->span, span));
        CHECK(strstr(diagnostic->message, message) != NULL);
    } else {
        for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
            fprintf(stderr, "%s: %s\n", compilation.diagnostics.items[index].code,
                compilation.diagnostics.items[index].message);
        }
    }
    free_compilation(&compilation);
}

static void test_record_update_try(void) {
    static const char prefix[] =
        "enum BankError { overdrawn }\n"
        "enum LoadError { missing }\n"
        "record Ledger { balance: Int64, }\n"
        "type Account = refined Ledger where self.balance >= 0 fails BankError.overdrawn\n"
        "type Plain = refined Ledger where self.balance >= 0\n"
        "type Tagged = distinct Ledger\n"
        "function load() -> Account effects { fails<LoadError> } "
        "{ return Account(Ledger { balance = 1 }) }\n";
    char text[2048];
    /* Declared, inferred, recovered, and with its own `try` on the base. */
    (void)snprintf(text, sizeof(text), "module update_try\n%s%s", prefix,
        "function declared(a: Account) -> Account effects { fails<BankError> } "
        "{ return try a with { balance = -1 } }\n"
        "function inferred(a: Account) -> Account { return try a with { balance = -1 } }\n"
        "function caller(a: Account) -> Account effects { fails<BankError> } "
        "{ return try inferred(a) }\n"
        "function recovered(a: Account) -> Account effects { pure } "
        "{ return try a with { balance = -1 } recover { overdrawn => a } }\n"
        "function loaded() -> Account effects { fails<LoadError>, fails<BankError> } "
        "{ return try (try load()) with { balance = 2 } }\n"
        "function unchecked(a: Account) -> Account effects { pure } "
        "{ return a with { balance = 2 } }\n");
    CHECK(compiles_cleanly(text));

    /* `try` on an update that cannot fail. */
    static const char *const cannot_fail[] = {
        "function f(p: Plain) -> Plain { return try p with { balance = 1 } }\n",
        "function f(t: Tagged) -> Tagged { return try t with { balance = 1 } }\n",
        "function f(l: Ledger) -> Ledger { return try l with { balance = 1 } }\n",
    };
    for (size_t index = 0; index < sizeof(cannot_fail) / sizeof(*cannot_fail); ++index) {
        (void)snprintf(text, sizeof(text), "module update_cannot_fail\n%s%s", prefix,
            cannot_fail[index]);
        check_single_error(text, "BONE-FAIL-002", "try",
            "this record update cannot fail");
    }

    /* The `try` covers the update, not the failing call that is its base. */
    (void)snprintf(text, sizeof(text), "module update_inner_call\n%s%s", prefix,
        "function f() -> Account effects { fails<LoadError>, fails<BankError> } "
        "{ return try load() with { balance = 2 } }\n");
    check_single_error(text, "BONE-FAIL-001", "load()",
        "mark it with its own 'try'; the 'try' before the update covers only the update");

    /* The update's error must be declared or recovered from. */
    (void)snprintf(text, sizeof(text), "module update_undeclared\n%s%s", prefix,
        "function f(a: Account) -> Account effects { pure } "
        "{ return try a with { balance = 2 } }\n");
    CHECK(compiled_code_count(text, "BONE-FAIL-003") == 1);
}

static void test_declared_constructor_requires_definition_head(void) {
    static const char text[] =
        "module constructor_head\n"
        "type Id = distinct Int64\n"
        "function existing() -> Id { return Id(1) }\n"
        "function bad() -> Id { return existing()(2) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-010"));
    size_t constructions = 0;
    for (BoneExprId expression = 0; expression < compilation.types.construction_count;
        ++expression) {
        constructions += bone_type_construction(&compilation.types, expression) != NULL;
    }
    CHECK(constructions == 1);
    free_compilation(&compilation);
}

static void test_invalid_type_representations_and_constructors(void) {
    static const char text[] =
        "module invalid_type_items\n"
        "capability Clock {}\n"
        "type A = distinct B\n"
        "type B = distinct A\n"
        "type Authority = distinct capability Clock\n"
        "type Box<T> = distinct T\n"
        "function implicit(value: Int64) -> A { return value }\n"
        "function bare(value: Int64) -> Box<Int64> { return Box(value) }\n"
        "function named() -> Box<Int64> { return Box<Int64>(value = 1) }\n"
        "function wrong() -> Box<Int64> { return Box<Int64>(true) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-024") >= 5);
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    free_compilation(&compilation);
}

static void test_generic_representation_safety(void) {
    static const char text[] =
        "module generic_representation_safety\n"
        "capability Clock {}\n"
        "record Box<T> { value: T, }\n"
        "enum Envelope<T> { value(item: T), fixed(clock: capability Clock), }\n"
        "record Phantom<T> {}\n"
        "type Laundered<T> = distinct Box<T>\n"
        "type Fixed<T> = distinct Envelope<T>\n"
        "type SafePhantom<T> = distinct Phantom<T>\n"
        "function safe(clock: capability Clock) -> SafePhantom<capability Clock> {\n"
        "    return SafePhantom<capability Clock>(Phantom<capability Clock> {})\n"
        "}\n"
        "function bad(clock: capability Clock) -> Laundered<capability Clock> {\n"
        "    return Laundered<capability Clock>(Box<capability Clock> { value = clock, })\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-024") == 1);
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-032") >= 6);
    free_compilation(&compilation);
}

static void test_representation_storage_cycles(void) {
    static const char text[] =
        "module representation_storage_cycles\n"
        "record RecordStorage { value: RecordCycle, }\n"
        "type RecordCycle = distinct RecordStorage\n"
        "enum EnumStorage { value(item: EnumCycle), }\n"
        "type EnumCycle = distinct EnumStorage\n"
        "record OrdinaryRecord { next: OrdinaryRecord, }\n"
        "enum OrdinaryEnum { next(value: OrdinaryEnum), }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-024") == 2);
    free_compilation(&compilation);
}

static void test_type_metadata_defensive_validation(void) {
    static const char text[] =
        "module type_metadata\n"
        "type Id = distinct Int64\n"
        "function make() -> Id { return Id(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(bone_type_representation(&compilation.types, 0) != NULL);
    BoneExprId construction = BONE_AST_NONE;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (bone_type_construction(&compilation.types, expression) != NULL) {
            construction = expression;
            break;
        }
    }
    CHECK(construction != BONE_AST_NONE);
    if (construction != BONE_AST_NONE) {
        compilation.types.representations[0].flavor = BONE_TYPE_DECLARATION_NONE;
        CHECK(bone_type_construction(&compilation.types, construction) == NULL);
        compilation.types.representations[0].flavor = BONE_TYPE_DECLARATION_DISTINCT;
    }
    compilation.types.representations[0].representation.kind = BONE_TYPE_ERROR;
    CHECK(bone_type_representation(&compilation.types, 0) == NULL);
    if (construction != BONE_AST_NONE) {
        CHECK(bone_type_construction(&compilation.types, construction) == NULL);
    }
    compilation.types.representation_count = compilation.types.definition_count + 1;
    CHECK(bone_type_representation(&compilation.types, 0) == NULL);
    free_compilation(&compilation);
}

static void test_runtime_identity_equality_rejected(void) {
    static const char text[] =
        "module equality_domains\n"
        "capability Token { function read() -> Int64 effects { pure } }\n"
        "record Holder { token: capability Token }\n"
        "record Outer { holder: Holder }\n"
        "function function_value(value: function() -> Int64 effects { pure }) -> Bool "
        "effects { pure } { return value == value }\n"
        "function capability_value(value: capability Token) -> Bool effects { pure } "
        "{ return value == value }\n"
        "function operation_value(value: capability Token) -> Bool effects { pure } "
        "{ return value.read == value.read }\n"
        "function aggregate_value(value: Outer) -> Bool effects { pure } "
        "{ return value == value }\n"
        "function generic_value<T>(left: T, right: T) -> Bool effects { pure } "
        "{ return left == right }\n"
        "function generic_call() -> Bool effects { pure } "
        "{ return generic_value(1, 1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-027") == 4);
    CHECK(!has_diagnostic(&compilation, "BONE-TYPE-002"));
    free_compilation(&compilation);
}

static void test_access_modes_are_exact(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module access_exact\n"
        "trait Show { function show(self: borrow Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { "
        "function show(self: borrow Self) -> Text effects { pure } { return \"ok\" } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module generic_access\n"
        "function apply<T>(callback: function(borrow T) -> Int64 effects { pure }, "
        "value: borrow T) -> Int64 effects { pure } { return callback(value) }\n"
        "function inspect(value: borrow Text) -> Int64 effects { pure } { return 1 }\n"
        "function shared_callback(callback: function(borrow Text) -> Int64 "
        "effects { pure }) -> Int64 effects { pure } { return 1 }\n"
        "function exclusive_callback(callback: function(inout Text) -> Int64 "
        "effects { pure }) -> Int64 effects { pure } { return 2 }\n"
        "function good(value: borrow Text) -> Int64 effects { pure } "
        "{ return apply<Text>(inspect, value) }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module generic_access_mismatch\n"
        "function apply<T>(callback: function(borrow T) -> Int64 effects { pure }, "
        "value: borrow T) -> Int64 effects { pure } { return callback(value) }\n"
        "function inspect(value: Text) -> Int64 effects { pure } { return 1 }\n"
        "function bad(value: borrow Text) -> Int64 effects { pure } "
        "{ return apply<Text>(inspect, value) }\n"));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module access_mismatch\n"
        "trait Show { function show(self: borrow Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { "
        "function show(self: inout Self) -> Text effects { pure } { return \"bad\" } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-023"));
    free_compilation(&compilation);
}

static void test_loop_types_and_reachability(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_types\n"
        "function after_loop() -> Int64 { loop { break }\nreturn 1 }\n"
        "function after_while(flag: Bool) -> Int64 { while flag { continue }\nreturn 2 }\n"
        "function nested() -> Int64 { loop { loop { break }\ncontinue } }\n"
        "function break_condition() -> Int64 { while { break } {}\nreturn 4 }\n"
        "function continue_condition() -> Int64 { while { continue } {}\nreturn 5 }\n"
        "function unreachable_path(flag: Bool) -> Int64 { loop { loop {}\n"
        "if flag { break } else { () } }\nreturn 3 }\n"));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_loop_types\n"
        "function condition() -> () { while 1 {} }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-003"));
    free_compilation(&compilation);
}

static void test_loop_specification_types_scope_and_facts(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_specs\n"
        "function run(flag: Bool) -> () { let outer = 1\nwhile flag "
        "invariant { flag, outer == 1 } decreases { outer } "
        "{ if flag { break } else { continue } } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneStatementId loop = BONE_AST_NONE;
    for (BoneStatementId index = 0; index < compilation.syntax.statement_count; ++index) {
        if (compilation.syntax.statements[index].kind == BONE_STATEMENT_WHILE) loop = index;
    }
    CHECK(loop != BONE_AST_NONE);
    if (loop != BONE_AST_NONE) {
        CHECK(compilation.types.loop_fact_count == compilation.syntax.statement_count);
        CHECK(compilation.types.loop_facts[loop].is_loop);
        CHECK(compilation.types.loop_facts[loop].reachable_backedge);
        CHECK(compilation.types.loop_facts[loop].reachable_break);
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module loop_member_owner\n"
        "trait Marker { function mark(self: Self) -> () effects { pure } }\n"
        "implementation Marker for Int64 { function mark(self: Self) -> () "
            "effects { pure } { () } }\n"
        "capability Root { function read(path: Text) -> Text effects { pure } }\n"
        "capability Wrapped from source: capability Root { "
            "function read(path: Text) -> Text effects { pure } { "
            "while false decreases { 1 } {}\nreturn source.read(path) } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    for (BoneStatementId index = 0; index < compilation.syntax.statement_count; ++index) {
        if (!compilation.types.loop_facts[index].is_loop) continue;
        CHECK(compilation.types.loop_facts[index].owner_member != BONE_AST_NONE);
        CHECK(compilation.types.loop_facts[index].owner_trait_method == BONE_AST_NONE);
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_loop_specs\n"
        "function scope(flag: Bool) -> () { while flag invariant { hidden } "
        "{ let hidden = true\nbreak } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_loop_types\n"
        "function run() -> () { loop invariant { 1 } decreases { true } { break } }\n"));
    CHECK(diagnostic_count(&compilation, "BONE-CONTRACT-001") == 2);
    free_compilation(&compilation);
}

static void test_bounded_mutation_types(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module bounded_mutation\n"
        "function local() -> Int64 { var pending: Int64 = 0\npending = 1\npending += 2\n"
        "var value = pending\nvalue *= 3\nreturn value }\n"
        "function parameter(value: inout Int64) -> () { value -= 1 }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_compound\n"
        "function bad() -> Bool { var value: Bool = true\nvalue += false\n"
        "return value }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-002"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_typed_var\n"
        "function bad() -> Int64 { var value: Int64 = true\nreturn value }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-002"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module owned_parameter_assignment\n"
        "function bad(value: Int64) -> () { value = 2 }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-025"));
    free_compilation(&compilation);
}

static void test_termination_statement_types(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module termination_types\n"
        "function abort() -> Int64 { panic \"failed\" }\n"
        "function impossible() -> Int64 { unreachable }\n"
        "function guard(flag: Bool) -> Int64 { require flag else { unreachable }\n"
            "return 1 }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t unreachable_count = 0;
    for (BoneStatementId statement = 0;
        statement < compilation.syntax.statement_count; ++statement) {
        const BoneStatement *entry = &compilation.syntax.statements[statement];
        if (entry->kind == BONE_STATEMENT_UNREACHABLE) {
            ++unreachable_count;
            CHECK(span_text_equal(&compilation.source, entry->span, "unreachable"));
        }
        if (entry->kind == BONE_STATEMENT_REQUIRE) {
            CHECK(compilation.types.expressions[
                entry->as.require_statement.fallback_block].kind == BONE_TYPE_NEVER);
        }
    }
    CHECK(unreachable_count == 2);
    for (BoneDefId item = 0; item < compilation.syntax.item_count; ++item) {
        const BoneSyntaxItem *entry = &compilation.syntax.items[item];
        if (entry->kind == BONE_ITEM_FUNCTION
            && span_text_equal(&compilation.source, entry->name, "impossible")) {
            CHECK(compilation.types.expressions[entry->body].kind == BONE_TYPE_NEVER);
        }
    }
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_termination_types\n"
        "function panic_type() -> () { panic 1 }\n"
        "function condition_type() -> () { require 1 else { panic \"x\" } }\n"
        "function fallback_type() -> () { require true else { () } }\n"));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-002") == 2);
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-003"));
    free_compilation(&compilation);

    /* The former proof clause is not part of the language. */
    CHECK(compile_source(&compilation,
        "module old_proof\n"
        "function bad() -> Int64 { unreachable\nbecause { true } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-001"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module because_name\n"
        "function because(because: Int64) -> Int64 { let reason = because\n"
            "return reason }\n"
        "function caller() -> Int64 { return because(1) }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_tuple_types_expressions_and_projections(void) {
    static const char text[] =
        "module semantic_tuples\n"
        "function id<T>(value: (T, Bool)) -> (T, Bool) { return value }\n"
        "function contextual() -> (Option<Int64>, Bool) { return (Option.none, true) }\n"
        "function nested(value: ((Int64, Bool), Text)) -> Bool { return value.0.1 }\n"
        "function inferred() -> Int64 { return id((7, true)).0 }\n"
        "function equal() -> Bool { return (1, true) == (1, true) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t tuple_expressions = 0;
    size_t projections = 0;
    BoneType first_tuple = {.kind = BONE_TYPE_UNKNOWN};
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.syntax.expressions[expression].kind == BONE_EXPR_TUPLE) {
            BoneType type = compilation.types.expressions[expression];
            const BoneTypeApplication *application = bone_type_application(
                &compilation.types, type);
            CHECK(application != NULL);
            if (application != NULL) {
                CHECK(application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE);
                CHECK(application->definition == BONE_AST_NONE);
                CHECK(application->argument_count == 2);
            }
            if (first_tuple.kind == BONE_TYPE_UNKNOWN) first_tuple = type;
            ++tuple_expressions;
        }
        if (compilation.types.tuple_projections[expression] != BONE_AST_NONE) {
            CHECK(compilation.syntax.expressions[expression].kind == BONE_EXPR_FIELD);
            ++projections;
        }
    }
    CHECK(tuple_expressions == 4);
    CHECK(projections == 3);
    CHECK(compilation.types.tuple_projection_count
        == compilation.syntax.expression_count);
    CHECK(first_tuple.kind == BONE_TYPE_APPLICATION);
    if (first_tuple.kind == BONE_TYPE_APPLICATION) {
        BoneTypeApplication *application
            = &compilation.types.type_applications[first_tuple.definition];
        BoneDefId definition = application->definition;
        application->definition = 0;
        CHECK(bone_type_application(&compilation.types, first_tuple) == NULL);
        application->definition = definition;
    }
    ++compilation.types.tuple_projection_count;
    free_compilation(&compilation);

    static const char invalid[] =
        "module invalid_tuple_fields\n"
        "record Pair { value: Int64 }\n"
        "function named(value: (Int64, Bool)) -> Int64 { return value.left }\n"
        "function ranged(value: (Int64, Bool)) -> Int64 { return value.2 }\n"
        "function numeric(value: Pair) -> Int64 { return value.0 }\n";
    CHECK(compile_source(&compilation, invalid));
    CHECK(diagnostic_count(&compilation, "BONE-TYPE-021") == 3);
    free_compilation(&compilation);

    static const char no_tuple_equality[] =
        "module tuple_equality\n"
        "function callback() -> Int64 { return 1 }\n"
        "function bad() -> Bool { return (callback, true) == (callback, true) }\n";
    CHECK(compile_source(&compilation, no_tuple_equality));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-027"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_contextual_equality\n"
        "function equal() -> Bool { return (Option.none, true) == (Option.some(1), true) }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_generic_context\n"
        "function consume<T>(value: (Option<T>, Bool)) -> () { () }\n"
        "function bad() -> () { consume((Option.none, true)) }\n"));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* A tuple belongs to no package: its implementation goes with the trait. */
    static const char tuple_impl[] =
        "module tuple_impl\n"
        "trait Show { function show(self: Self) -> Bool effects { pure } }\n"
        "implementation Show for (Int64, Bool) { function show(self: Self) -> Bool effects { pure } { return self.1 } }\n"
        "function shown() -> Bool { return (1, true).show() }\n";
    CHECK(compile_source(&compilation, tuple_impl));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_type_arguments_must_be_data(void) {
    static const char prefix[] =
        "capability Token {}\n"
        "record Box<T> { value: T }\n"
        "record Phantom<T> {}\n"
        "record Holder { token: capability Token }\n"
        "function identity<T>(value: T) -> T { return value }\n";
    static const char *const rejected[] = {
        /* written capability argument */
        "function bad(box: Box<capability Token>) -> Int64 { return 0 }\n",
        /* written capability argument of a phantom parameter */
        "function bad(value: Phantom<capability Token>) -> Int64 { return 0 }\n",
        /* written function argument */
        "function bad(f: function(Int64) -> Int64 effects { pure }) -> Int64 { "
        "let g = identity<function(Int64) -> Int64 effects { pure }>(f)\nreturn 0 }\n",
        /* inferred constructor argument */
        "function bad(token: capability Token) -> Int64 { "
        "let box = Box { value = token }\nreturn 0 }\n",
        /* inferred generic-call argument */
        "function bad(token: capability Token) -> Int64 { "
        "let same = identity(token)\nreturn 0 }\n",
        /* a record that holds a capability */
        "function bad(holder: Box<Holder>) -> Int64 { return 0 }\n",
    };
    TestCompilation compilation;
    for (size_t index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index) {
        char source[1024];
        int written = snprintf(source, sizeof(source), "module type_argument_data%zu\n%s%s",
            index, prefix, rejected[index]);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        CHECK(compile_source(&compilation, source));
        CHECK(diagnostic_count(&compilation, "BONE-TYPE-032") == 1);
        CHECK(compilation.diagnostics.count == 1);
        free_compilation(&compilation);
    }

    char source[1024];
    int written = snprintf(source, sizeof(source), "module type_argument_data_ok\n%s%s",
        prefix,
        "function good(box: Box<(Int64, Text)>) -> Int64 { return identity(box.value.0) }\n");
    CHECK(written > 0 && (size_t)written < sizeof(source));
    CHECK(compile_source(&compilation, source));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

/* Plain function values are copyable data: a field that holds one can be
   read and assigned back, also through a nested record. */
static void test_callable_field_restore_accepted(void) {
    static const char text[] =
        "module callable_restore\n"
        "record Pair { left: function() -> Int64 effects { pure } }\n"
        "record Outer { inner: Pair }\n"
        "function exact(left: function() -> Int64 effects { pure }) -> () effects { pure } "
        "{ var pair = Pair { left = left }\nlet saved = pair.left\npair.left = saved }\n"
        "function nested(left: function() -> Int64 effects { pure }) -> () effects { pure } "
        "{ var outer = Outer { inner = Pair { left = left } }\n"
        "let saved = outer.inner.left\nouter.inner.left = saved }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_open_enum_removed(void) {
    static const char open_enum[] =
        "module open_enum\n"
        "open enum Wire { known, }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, open_enum));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-003"));
    free_compilation(&compilation);

    static const char identifier[] =
        "module open_identifier\n"
        "enum Wire { known, other, }\n"
        "function open(open: Wire) -> Int64 { return match open { known => 1, other => 0 } }\n"
        "function incomplete(value: Wire) -> Int64 { return match value { known => 1 } }\n";
    CHECK(compile_source(&compilation, identifier));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 1);
    CHECK(compilation.diagnostics.count == 1);
    free_compilation(&compilation);
}

static void test_edition_removed(void) {
    static const char edition_line[] =
        "module edition_line\n"
        "edition 2027\n"
        "function zero() -> Int64 { return 0 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, edition_line));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-003"));
    free_compilation(&compilation);

    static const char identifier[] =
        "module edition_identifier\n"
        "function edition(edition: Int64) -> Int64 { let next = edition + 1\nreturn next }\n"
        "function use_it() -> Int64 { return edition(2027) }\n";
    CHECK(compile_source(&compilation, identifier));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_type_qualified_function_removed(void) {
    static const char declaration[] =
        "module qualified_declaration\n"
        "record Point { x: Int64, y: Int64, }\n"
        "function Point.length(self: Point) -> Int64 { return self.x + self.y }\n"
        "function use_it(p: Point) -> Int64 { return Point.length(p) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, declaration));
    CHECK(has_diagnostic(&compilation, "BONE-PARSE-001"));
    free_compilation(&compilation);

    static const char call[] =
        "module qualified_call\n"
        "record Point { x: Int64, y: Int64, }\n"
        "function length(self: Point) -> Int64 { return self.x + self.y }\n"
        "function use_it(p: Point) -> Int64 { return Point.length(p) }\n";
    CHECK(compile_source(&compilation, call));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-021"));
    free_compilation(&compilation);
}

static void test_named_argument_order(void) {
    static const char in_order[] =
        "module named_in_order\n"
        "record Point { x: Int64, y: Int64, }\n"
        "enum Shape { rectangle(width: Int64, height: Int64), }\n"
        "capability Store { function put(key: Int64, value: Int64) -> Int64 effects { pure } }\n"
        "trait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\n"
        "implementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\n"
        "function target(left: Int64, middle: Int64, right: Bool) -> Int64 { return left }\n"
        "function calls(store: capability Store, value: Int64) -> Int64 {\n"
        "    let a = target(left = 1, middle = 2, right = true)\n"
        "    let b = target(1, middle = 2, right = true)\n"
        "    let c = value.mix(left = 1, right = true)\n"
        "    let d = store.put(key = 1, value = 2)\n"
        "    let shape = Shape.rectangle(width = 1, height = 2)\n"
        "    let point = Point { y = 2, x = 1 }\n"
        "    return a + b + c + d + point.x\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, in_order));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    static const char *out_of_order[] = {
        "module function_call\n"
        "function target(left: Int64, middle: Int64, right: Bool) -> Int64 { return left }\n"
        "function call() -> Int64 { return target(1, right = true, middle = 2) }\n",
        "module method_call\n"
        "trait Mix { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } }\n"
        "implementation Mix for Int64 { function mix(self: Self, left: Int64, right: Bool) -> Int64 effects { pure } { return left } }\n"
        "function call(value: Int64) -> Int64 { return value.mix(right = true, left = 2) }\n",
        "module operation_call\n"
        "capability Store { function put(key: Int64, value: Int64) -> Int64 effects { pure } }\n"
        "function call(store: capability Store) -> Int64 { return store.put(value = 2, key = 1) }\n",
        "module payload\n"
        "enum Shape { rectangle(width: Int64, height: Int64), }\n"
        "function make() -> Shape { return Shape.rectangle(height = 2, width = 1) }\n",
    };
    static const char *reported_at[] = {"middle", "left", "key", "width"};
    for (size_t index = 0; index < sizeof(out_of_order) / sizeof(out_of_order[0]); ++index) {
        CHECK(compile_source(&compilation, out_of_order[index]));
        CHECK(diagnostic_count(&compilation, "BONE-TYPE-030") == 1);
        CHECK(compilation.diagnostics.count == 1);
        if (compilation.diagnostics.count == 1) {
            CHECK(span_text_equal(&compilation.source,
                compilation.diagnostics.items[0].span, reported_at[index]));
        }
        free_compilation(&compilation);
    }

    static const char gap[] =
        "module named_gap\n"
        "function target(left: Int64, middle: Int64, right: Bool) -> Int64 { return left }\n"
        "function call() -> Int64 { return target(left = 1, right = true) }\n";
    CHECK(compile_source(&compilation, gap));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-006"));
    CHECK(!has_diagnostic(&compilation, "BONE-TYPE-030"));
    free_compilation(&compilation);
}

/* Type-checks one source file the way every real compilation does, with the
   standard prelude appended by the package loader (lists and maps are
   prelude types). Returns how many diagnostics have code, or for a NULL code
   whether there is any error; renders the diagnostics in that case. */
static size_t prelude_code_count(const char *text, const char *code) {
    BonePackage package;
    BoneDiagnostics diagnostics;
    BoneHirModule hir;
    BoneTypeTable types;
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    bone_hir_module_init(&hir);
    bone_type_table_init(&types);
    const char *const paths[] = {"data.bone"};
    const char *const texts[] = {text};
    char error[256] = "";
    bool loaded = bone_package_load_texts(&package, "data.bone", false, 1, paths, texts,
        &diagnostics, error, sizeof(error));
    CHECK(loaded);
    if (loaded && !bone_diagnostics_has_errors(&diagnostics)
        && bone_hir_lower(&package.source, &package.syntax, &hir, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)) {
        (void)bone_type_check(&package.source, &package.syntax, &hir, &types, &diagnostics);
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
    bone_type_table_free(&types);
    bone_hir_module_free(&hir);
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
    return count;
}

static bool prelude_compiles_cleanly(const char *text) {
    return prelude_code_count(text, NULL) == 0;
}

/* The prelude's directory capabilities: an operation that can fail needs
   `try`, a host capability cannot be built, and a ReadDirectory has no
   write operations. */
static void test_directory_capabilities(void) {
    CHECK(prelude_code_count(
        "module files\n"
        "function load(source: borrow capability ReadDirectory) -> Text\n"
        "effects { filesystem.read<source>, fails<FileError> } {\n"
        "    return source.read_text(\"a.txt\")\n"
        "}\n", "BONE-FAIL-001") == 1);
    CHECK(prelude_code_count(
        "module files\n"
        "function make() -> capability Directory {\n"
        "    return Directory {}\n"
        "}\n", "BONE-TYPE-015") == 1);
    CHECK(prelude_code_count(
        "module files\n"
        "function save(source: borrow capability ReadDirectory) -> ()\n"
        "effects { filesystem.write<source>, fails<FileError> } {\n"
        "    try source.write_text(\"a.txt\", \"a\")\n"
        "}\n", "BONE-TYPE-015") == 1);
    CHECK(prelude_compiles_cleanly(
        "module files\n"
        "function load(source: borrow capability ReadDirectory) -> Text\n"
        "effects { filesystem.read<source>, fails<FileError> } {\n"
        "    return try source.read_text(\"a.txt\")\n"
        "}\n"));
}

static void test_collection_and_iteration_types(void) {
    CHECK(prelude_compiles_cleanly(
        "module lists\n"
        "record Item { name: Text, count: Int64 }\n"
        "function lists(a: Int64, xs: List<Int64>) -> Int64 effects { pure } {\n"
        "    let empty: List<Int64> = []\n"
        "    var grid = [[a, 2], [3, 4]]\n"
        "    grid[0][1] = 5\n"
        "    grid[1] += [6]\n"
        "    var items = [Item { name = \"x\", count = 1 }]\n"
        "    items[0].count += 1\n"
        "    let joined = xs + [a] + empty\n"
        "    var total = 0\n"
        "    for x in joined { total += x }\n"
        "    for i in 0 .. length(xs) { total += xs[i] }\n"
        "    for _ in 0 .. 3 { total += 1 }\n"
        "    let same: Bool = joined == xs && xs != []\n"
        "    return total + grid[0][1] + length(items)\n"
        "}\n"
        "function grow(xs: inout List<Int64>) -> () effects { pure } "
        "{ xs[0] = 1\nxs += [2] }\n"
        "function empty_list() -> List<Int64> effects { pure } { return [] }\n"
        "function takes(xs: List<Text>) -> Int64 effects { pure } { return length(xs) }\n"
        "function call_empty() -> Int64 effects { pure } { return takes([]) }\n"));
    CHECK(prelude_compiles_cleanly(
        "module maps\n"
        "function maps(m: Map<Text, Int64>) -> Int64 effects { pure } {\n"
        "    let none: Map<Text, Int64> = [:]\n"
        "    var stock = [\"a\": 1, \"b\": 2]\n"
        "    stock[\"c\"] = 3\n"
        "    stock[\"a\"] += 1\n"
        "    let names: List<Text> = keys(stock)\n"
        "    let smaller: Map<Text, Int64> = remove(stock, \"b\")\n"
        "    var total = 0\n"
        "    for (k, v) in stock { total += v }\n"
        "    for (_, v) in m { total += v }\n"
        "    let found = match get(stock, \"a\") { some(v) => v, none => 0 }\n"
        "    return total + found + length(names) + length(smaller) + length(none)"
        " + stock[\"a\"]\n"
        "}\n"
        "record Point { x: Int64, y: Int64 }\n"
        "function keyed(m: Map<Point, List<Text>>) -> Int64 effects { pure } "
        "{ return length(m[Point { x = 1, y = 2 }]) }\n"));
    CHECK(prelude_compiles_cleanly(
        "module quantifiers\n"
        "function quantified(xs: List<Int64>, m: Map<Text, Int64>) -> Bool effects { pure } {\n"
        "    let n: Int64 = count x in xs { x > 0 }\n"
        "    let s: Int64 = sum x in xs { x * 2 }\n"
        "    let r: Int64 = sum i in 0 .. length(xs) { xs[i] }\n"
        "    let b: Bool = all (k, v) in m { v >= 0 } && any (k, _) in m { k == \"a\" }\n"
        "    return all x in xs { x > 0 } || any x in xs { x == n + s + r } || b\n"
        "}\n"));
}

static void test_bytes_types(void) {
    CHECK(prelude_compiles_cleanly(
        "module bytes\n"
        "function f(b: Bytes) -> Bool effects { pure } {\n"
        "    var out: Bytes = [0x00, 255]\n"
        "    out += [b[0]]\n"
        "    let empty: Bytes = []\n"
        "    var seen: Map<Bytes, Int64> = [b: 1]\n"
        "    seen[[1, 2]] = 2\n"
        "    return out + [1] == b && out < b && length(b + empty) == 2 && get(b, 9) == Option.none\n"
        "}\n"));
#define BYTES_REJECT(code, count, body) \
    CHECK(prelude_code_count("module rejected\n" \
        "function f(b: Bytes, n: Int64) -> () effects { pure } {\n" body "\n}\n", \
        code) == (count))
    BYTES_REJECT("BONE-TYPE-041", 2, "let x: Bytes = [256, n, 0xff, -1]");
    BYTES_REJECT("BONE-TYPE-041", 1, "let x: Bytes = [\"a\"]");
    BYTES_REJECT("BONE-TYPE-041", 2, "let x: Bytes = ['a', '\\u{7F}', '\\u{80}', '\xc3\xa9']");
    BYTES_REJECT("BONE-TYPE-041", 2, "var out: Bytes = []\nout += [true]\nout += [0x100]");
    BYTES_REJECT("BONE-TYPE-025", 1, "var out: Bytes = [1]\nout[0] = 2");
    BYTES_REJECT("BONE-TYPE-036", 1, "let x = b[\"x\"]");
    BYTES_REJECT("BONE-TYPE-002", 2, "let x = b + \"x\"\nlet y = b == \"x\"");
    BYTES_REJECT("BONE-TYPE-035", 1, "let x = []");
#undef BYTES_REJECT
}

static void test_collection_and_iteration_diagnostics(void) {
#define DATA_REJECTS(code, body) \
    CHECK(prelude_code_count("module rejected\n" body "\n", code) != 0)
    /* BONE-TYPE-034: a prelude function as a value, or no overload. */
    DATA_REJECTS("BONE-TYPE-034",
        "function f() -> Int64 effects { pure } { return length(5) }");
    DATA_REJECTS("BONE-TYPE-034",
        "function f() -> Int64 effects { pure } { let g = get\nreturn 0 }");
    /* BONE-TYPE-035: collection literal typing. */
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let xs = []\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let m = [:]\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Bool effects { pure } { return [] == [] }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let xs = [1, \"a\"]\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let m = [\"a\": 1, \"b\": true]\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let xs: List<Int64> = [:]\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-035",
        "function f() -> Int64 effects { pure } { let m: Map<Text, Int64> = []\nreturn 0 }");
    /* BONE-TYPE-036: indexing. */
    DATA_REJECTS("BONE-TYPE-036",
        "function f(n: Int64) -> Int64 effects { pure } { return n[0] }");
    DATA_REJECTS("BONE-TYPE-036",
        "function f(xs: List<Int64>) -> Int64 effects { pure } { return xs[\"a\"] }");
    DATA_REJECTS("BONE-TYPE-036",
        "function f(m: Map<Text, Int64>) -> Int64 effects { pure } { return m[0] }");
    /* BONE-TYPE-037: `for` and quantifier typing. */
    DATA_REJECTS("BONE-TYPE-037",
        "function f(t: Text) -> () effects { pure } { for c in t { } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(o: Option<Int64>) -> () effects { pure } { for x in o { } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(p: (Int64, Int64)) -> () effects { pure } { for x in p { } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function g() -> Int64 effects { pure } { return 1 }\n"
        "function f() -> () effects { pure } { for x in g { } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(m: Map<Text, Int64>) -> () effects { pure } { for x in m { } }");
    DATA_REJECTS("BONE-MATCH-001",
        "function f(xs: List<Int64>) -> () effects { pure } { for (a, b) in xs { } }");
    DATA_REJECTS("BONE-MATCH-004",
        "function f(xs: List<(Int64, Bool)>) -> () effects { pure } { for (n, true) in xs { } }");
    DATA_REJECTS("BONE-MATCH-004",
        "function f(xs: List<Option<Int64>>) -> Int64 effects { pure } "
        "{ return sum some(x) in xs { x } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(t: Text) -> () effects { pure } { for i in 0 .. t { } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(xs: List<Int64>) -> Bool effects { pure } { return all x in xs { x } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(xs: List<Int64>) -> Int64 effects { pure } { return count x in xs { 1 } }");
    DATA_REJECTS("BONE-TYPE-037",
        "function f(xs: List<Text>) -> Int64 effects { pure } { return sum x in xs { x } }");
    /* BONE-TYPE-038: a list or map used as a record. */
    DATA_REJECTS("BONE-TYPE-038",
        "function f() -> Int64 effects { pure } { let xs = List<Int64> {}\nreturn 0 }");
    DATA_REJECTS("BONE-TYPE-038",
        "function f(xs: List<Int64>) -> Int64 effects { pure } "
        "{ return match xs { List { } => 0 } }");
    /* BONE-TYPE-025: loop variables and elements of immutable collections. */
    DATA_REJECTS("BONE-TYPE-025",
        "function f(xs: List<Int64>) -> () effects { pure } { for x in xs { x = 1 } }");
    DATA_REJECTS("BONE-TYPE-025",
        "function f(m: Map<Text, Int64>) -> () effects { pure } "
        "{ for (k, v) in m { v = 1 } }");
    DATA_REJECTS("BONE-TYPE-025",
        "function f() -> () effects { pure } { let xs = [1, 2]\nxs[0] = 3 }");
    DATA_REJECTS("BONE-TYPE-025",
        "function f() -> () effects { pure } { let xs = [1, 2]\nxs += [3] }");
    DATA_REJECTS("BONE-TYPE-025",
        "function f(xs: List<Int64>) -> () effects { pure } { xs[0] = 3 }");
    DATA_REJECTS("BONE-TYPE-025",
        "function f() -> () effects { pure } { let m = [\"a\": 1]\nm[\"a\"] = 2 }");
    /* BONE-TYPE-032: elements, keys and values are data. */
    DATA_REJECTS("BONE-TYPE-032",
        "capability Console {}\n"
        "function f(c: List<capability Console>) -> () effects { pure } { }");
    DATA_REJECTS("BONE-TYPE-032",
        "function f(c: List<function(Int64) -> Int64 effects { pure }>) -> () "
        "effects { pure } { }");
    DATA_REJECTS("BONE-TYPE-032",
        "function f(c: Map<Text, function() -> Int64 effects { pure }>) -> () "
        "effects { pure } { }");
#undef DATA_REJECTS
}

/* `value is pattern` takes the patterns of `match`; one that binds names
   is a conjunct, not the operand of another operator. */
static void test_variant_test_diagnostics(void) {
    const char *prefix =
        "module variant_test\n"
        "enum Shape { circle(radius: Int64), empty }\n";
    char text[512];
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return shape is circle(radius) && radius > 0 }\n");
    check_diagnostic(text, "BONE-PARSE-034", 0, NULL);
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return !(shape is circle(radius)) }\n");
    check_diagnostic(text, "BONE-PARSE-034", 1, "circle(radius)");
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return shape is circle(r) || r > 0 }\n");
    check_diagnostic(text, "BONE-PARSE-034", 1, "circle(r)");
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return (shape is circle(r) && r > 0) == true }\n");
    check_diagnostic(text, "BONE-PARSE-034", 1, "circle(r)");
    /* A test in an argument binds for that argument alone. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function g(flag: Bool) -> Bool { return flag }\n"
        "function f(shape: Shape) -> Bool { return g(shape is circle(r)) && r > 0 }\n");
    check_diagnostic(text, "BONE-PARSE-034", 0, NULL);
    check_diagnostic(text, "BONE-RESOLVE-002", 1, "r");
    /* The names are not visible in `else`, after the `if`, or in a loop's
       clauses. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Int64 {\n"
        "    if shape is circle(r) { return r } else { return r }\n}\n");
    check_diagnostic(text, "BONE-RESOLVE-002", 1, "r");
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Int64 {\n"
        "    if shape is circle(r) { return r }\n    return r\n}\n");
    check_diagnostic(text, "BONE-RESOLVE-002", 1, "r");
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> () {\n"
        "    while shape is circle(r) decreases { r } { }\n}\n");
    check_diagnostic(text, "BONE-RESOLVE-002", 1, "r");
    /* Two tests of one condition bind one name. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(a: Shape, b: Shape) -> Bool { return a is circle(r) && b is circle(r) }\n");
    check_diagnostic(text, "BONE-RESOLVE-003", 1, "r");
    /* A binding pattern that matches every value. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(pair: (Int64, Int64)) -> Bool { return pair is (a, b) && a < b }\n");
    check_diagnostic(text, "BONE-MATCH-001", 1, NULL);
    /* A payloadless variant written bare inside another pattern would bind. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Option<Shape>) -> Bool { return shape is some(empty) }\n");
    check_diagnostic(text, "BONE-MATCH-001", 1, "empty");
    /* The pattern must fit the value's type. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return shape is some(_) }\n");
    check_diagnostic(text, "BONE-MATCH-001", 1, "some");
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(count: Int64) -> Bool { return count is true }\n");
    check_diagnostic(text, "BONE-MATCH-001", 1, NULL);
    /* A pattern that matches everything makes a test that always holds. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return shape is _ }\n");
    check_diagnostic(text, "BONE-MATCH-001", 1, "shape is _");
    /* `is` does not chain with another comparison. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Bool { return shape is empty is true }\n");
    check_diagnostic(text, "BONE-PARSE-001", 1, "is");
    /* The test is a Bool. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Shape) -> Int64 { return shape is empty }\n");
    check_diagnostic(text, "BONE-TYPE-004", 1, NULL);
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(shape: Option<Shape>) -> Bool {\n"
        "    return !(shape is some(circle(_))) && shape is none\n"
        "}\n");
    check_diagnostic(text, "BONE-MATCH-001", 0, NULL);
}

/* The declarations every `inout` marker case below calls. */
#define MARKER_DECLARATIONS \
    "record Account { balance: Int64 }\n" \
    "trait Counter {\n" \
    "    function bump(self: inout Self) -> () effects { pure }\n" \
    "    function read(self: borrow Self) -> Int64 effects { pure }\n" \
    "}\n" \
    "implementation Counter for Int64 {\n" \
    "    function bump(self: inout Self) -> () effects { pure } { self += 1 }\n" \
    "    function read(self: borrow Self) -> Int64 effects { pure } { return self }\n" \
    "}\n" \
    "function withdraw(account: inout Account, amount: Int64) -> () effects { pure } " \
    "{ account.balance -= amount }\n" \
    "function peek(account: borrow Account) -> Int64 effects { pure } " \
    "{ return account.balance }\n" \
    "function apply(change: function(inout Account, Int64) -> () effects { pure }, " \
    "account: inout Account) -> () effects { pure } { change(inout account, 1) }\n"

/* Compiles `body` as the statements of a function with a `var account` and
   a `var count`, and expects exactly one diagnostic, with `code`, whose
   message contains `message` and whose span is `span`. */
static void check_marker_error(
    const char *body, const char *code, const char *message, const char *span
) {
    char text[2048];
    snprintf(text, sizeof(text), "module markers\n" MARKER_DECLARATIONS
        "function run() -> Int64 effects { pure } {\n"
        "    var account = Account { balance = 10 }\n"
        "    var count = 0\n"
        "    %s\n"
        "    return account.balance + count\n"
        "}\n", body);
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(compilation.diagnostics.count == 1);
    if (compilation.diagnostics.count == 1) {
        const BoneDiagnostic *diagnostic = &compilation.diagnostics.items[0];
        CHECK(strcmp(diagnostic->code, code) == 0);
        CHECK(strstr(diagnostic->message, message) != NULL);
        CHECK(span_text_equal(&compilation.source, diagnostic->span, span));
    } else {
        for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
            fprintf(stderr, "%s: %s\n", compilation.diagnostics.items[index].code,
                compilation.diagnostics.items[index].message);
        }
    }
    free_compilation(&compilation);
}

static void test_inout_call_marker(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation, "module markers\n" MARKER_DECLARATIONS
        "function run() -> Int64 effects { pure } {\n"
        "    var account = Account { balance = 10 }\n"
        "    withdraw(inout account, 2)\n"
        "    withdraw(account = inout account, amount = 3)\n"
        "    apply(withdraw, inout account)\n"
        "    var count = peek(account)\n"
        "    inout count.bump()\n"
        "    return count.read() + account.balance\n"
        "}\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* Missing: the message names the parameter. */
    check_marker_error("withdraw(account, 2)", "BONE-TYPE-039",
        "inout parameter 'account' must be written 'inout'", "account");
    check_marker_error("withdraw(account = account, amount = 2)", "BONE-TYPE-039",
        "inout parameter 'account' must be written 'inout'", "account");
    check_marker_error("apply(withdraw, account)", "BONE-TYPE-039",
        "inout parameter 'account' must be written 'inout'", "account");
    check_marker_error("count.bump()", "BONE-TYPE-039",
        "the receiver of 'bump' is inout", "count.bump()");
    /* A function value's parameters are numbered. */
    check_marker_error("let change = withdraw\n    change(account, 1)", "BONE-TYPE-039",
        "inout parameter 1 must be written 'inout'", "account");

    /* Written on a by-value or a borrow parameter, or a receiver that is
       neither inout nor a trait method's. */
    check_marker_error("withdraw(inout account, inout count)", "BONE-TYPE-039",
        "parameter 'amount' is not inout", "inout");
    check_marker_error("count = peek(inout account)", "BONE-TYPE-039",
        "parameter 'account' is not inout", "inout");
    check_marker_error("count = inout count.read()", "BONE-TYPE-039",
        "the receiver of 'read' is not inout", "inout");
    check_marker_error("let wrapped = Option.some(inout count)", "BONE-TYPE-039",
        "a constructor has no inout parameters", "inout");

    /* `inout` anywhere but before a whole argument or a method call. */
    check_marker_error("count = inout count", "BONE-PARSE-031",
        "before a call argument or a method call", "inout");
    check_marker_error("withdraw(inout account, inout count + 1)", "BONE-PARSE-031",
        "before a whole argument", "inout");
}

static void test_destructuring_let(void) {
    static const char valid[] =
        "module m\n"
        "record Point { x: Int64, y: Int64, }\n"
        "enum Single { only(value: Int64), }\n"
        "function f(p: (Int64, (Bool, Text)), q: Point, s: Single) -> Int64 {\n"
        "    let (a, (_, _)) = p\n"
        "    let Point { x, y = b } = q\n"
        "    let only(v) = s\n"
        "    let (c, d): (Int64, Int64) = (x, b)\n"
        "    return a + x + b + v + c + d\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* A pattern that can fail to match names where it stands. */
    static const char refutable[] =
        "module m\n"
        "function f(o: Option<Int64>, p: (Int64, Bool)) -> Int64 {\n"
        "    let some(x) = o\n"
        "    let (y, true) = p\n"
        "    return x + y\n"
        "}\n";
    CHECK(compile_source(&compilation, refutable));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-004", "some(x)"));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-004", "(y, true)"));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-004") == 2);
    free_compilation(&compilation);

    /* With an else block that leaves, the pattern may be refutable; the
       block must leave, and is unreachable after a pattern that always
       matches. */
    static const char otherwise[] =
        "module m\n"
        "function f(o: Option<Int64>, p: (Int64, Bool)) -> Int64 {\n"
        "    let some(x) = o else { return 0 }\n"
        "    let (y, true) = p else { return 1 }\n"
        "    let (z, _) = p else { return 2 }\n"
        "    let some(w) = o else { 3 }\n"
        "    return x + y + z + w\n"
        "}\n";
    CHECK(compile_source(&compilation, otherwise));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "{ return 2 }"));
    CHECK(diagnostic_at(&compilation, "BONE-TYPE-002", "{ 3 }"));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-004") == 0);
    free_compilation(&compilation);

    /* The names are typed from the value; a wrong use is reported once. */
    static const char mistyped[] =
        "module m\n"
        "function f(p: (Int64, Text)) -> Int64 {\n"
        "    let (n, t) = p\n"
        "    return t\n"
        "}\n";
    CHECK(compile_source(&compilation, mistyped));
    CHECK(has_diagnostic(&compilation, "BONE-TYPE-004"));
    free_compilation(&compilation);
}

/* A binding inside a pattern collides with a variant of the enum its own
   position holds, never with a variant of another enum. */
static void test_nested_binding_named_as_a_variant(void) {
    static const char prefix[] =
        "module m\n"
        "enum Token { word, error }\n"
        "enum Expr { number(value: Int64), error(at: Int64) }\n"
        "enum Line { guard(error: Expr, note: Text), plain(error: Text) }\n";
    char text[1024];
    /* `error` holds a Text: Token's variant has nothing to do with it. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(line: Line) -> Int64 {\n"
        "    return match line {\n"
        "        plain(error) => length(error)\n"
        "        guard(_, error) => length(error)\n"
        "    }\n}\n");
    check_diagnostic(text, "BONE-MATCH-001", 0, NULL);
    /* `error` would match an Expr, and Expr has a variant `error`. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(line: Line) -> Int64 {\n"
        "    return match line {\n"
        "        guard(error, _) => 1\n"
        "        plain(_) => 0\n"
        "    }\n}\n");
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "error"));
    CHECK(has_message(&compilation, "BONE-MATCH-001", "value of Expr, which has a variant 'error'"));
    free_compilation(&compilation);
}

/* A bare name at the top of an arm is a variant: one the enum lacks is
   reported as such whether or not the arm's value uses the name. */
static void test_bare_name_at_the_top_of_an_arm(void) {
    static const char prefix[] =
        "module m\n"
        "enum Color { red, green }\n";
    static const char *const values[] = {"2", "if other == Color.red { 3 } else { 2 }"};
    char text[1024];
    for (size_t index = 0; index < 2; ++index) {
        snprintf(text, sizeof(text), "%s"
            "function f(c: Color) -> Int64 {\n"
            "    return match c {\n"
            "        red => 1\n"
            "        other => %s\n"
            "    }\n}\n", prefix, values[index]);
        TestCompilation compilation;
        CHECK(compile_source(&compilation, text));
        CHECK(has_message(&compilation, "BONE-MATCH-001", "enum Color has no variant 'other'"));
        CHECK(diagnostic_count(&compilation, "BONE-RESOLVE-002") == index);
        free_compilation(&compilation);
    }
    /* The variant exists, and its name is still not a value. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(c: Color) -> Int64 {\n"
        "    return match c {\n"
        "        red | green if red == Color.red => 1\n"
        "        _ => 0\n"
        "    }\n}\n");
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-RESOLVE-002") == 1);
    CHECK(has_message(&compilation, "BONE-RESOLVE-002", "is a variant and binds nothing"));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 0);
    free_compilation(&compilation);
    /* Elsewhere an unresolved name is reported as before. */
    snprintf(text, sizeof(text), "%s%s", prefix,
        "function f(c: Color) -> Int64 {\n"
        "    return match c {\n"
        "        red => other\n"
        "        _ => 0\n"
        "    }\n}\n");
    check_diagnostic(text, "BONE-RESOLVE-002", 1, "other");
}

static void test_alternatives_and_ranges(void) {
    static const char valid[] =
        "module m\n"
        "enum Shape { circle(radius: Int64), ring(radius: Int64, width: Int64), empty, }\n"
        "function f(s: Shape) -> Int64 {\n"
        "    return match s {\n"
        "        circle(r) | ring(r, _) => r\n"
        "        empty => 0\n"
        "    }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* Names and their types must agree across the alternatives. */
    static const char names[] =
        "module m\n"
        "enum Shape { circle(radius: Int64), label(text: Text), empty, }\n"
        "function f(s: Shape) -> Int64 {\n"
        "    return match s {\n"
        "        circle(r) | label(_) => 1\n"
        "        _ => 0\n"
        "    }\n"
        "}\n";
    CHECK(compile_source(&compilation, names));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-003", "label(_)"));
    free_compilation(&compilation);
    static const char types[] =
        "module m\n"
        "enum Shape { circle(radius: Int64), label(text: Text), empty, }\n"
        "function f(s: Shape) -> Int64 {\n"
        "    return match s {\n"
        "        circle(x) | label(x) => 2\n"
        "        empty => 0\n"
        "    }\n"
        "}\n";
    CHECK(compile_source(&compilation, types));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-003", "x"));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-003") == 1);
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 0);
    free_compilation(&compilation);

    /* Exhaustiveness counts each nested alternative as a row. */
    static const char nested[] =
        "module m\n"
        "enum Color { red, green, blue, }\n"
        "function f(p: (Color, Color)) -> Int64 {\n"
        "    return match p {\n"
        "        (red() | green(), _) => 1,\n"
        "        (blue(), red() | green() | blue()) => 2\n"
        "    }\n"
        "}\n";
    CHECK(compile_source(&compilation, nested));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    /* Alternatives multiply the rows, within the analysis limit. */
    static const char exponential[] =
        "module m\n"
        "function f(p: (Bool, Bool, Bool, Bool, Bool, Bool, Bool, Bool, Bool, Bool, Bool, Bool,"
        " Bool, Bool)) -> Int64 {\n"
        "    return match p {\n"
        "        (true | false, true | false, true | false, true | false, true | false,"
        " true | false, true | false, true | false, true | false, true | false,"
        " true | false, true | false, true | false, true) => 1\n"
        "        _ => 0\n"
        "    }\n"
        "}\n";
    CHECK(compile_source(&compilation, exponential));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-002") == 1);
    free_compilation(&compilation);
    /* Ranges split at each other's bounds: an arm is unreachable only when
       earlier ranges and literals cover all of it. */
    static const char ranges[] =
        "module m\n"
        "function f(p: (Int64, Bool)) -> Int64 {\n"
        "    return match p {\n"
        "        (0 .. 5, true) => 1,\n"
        "        (5 .. 10, _) => 2,\n"
        "        (3 .. 7, true) => 3,\n"
        "        (2 .. 8, false) => 4,\n"
        "        (6, false) => 5,\n"
        "        _ => 0\n"
        "    }\n"
        "}\n";
    CHECK(compile_source(&compilation, ranges));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "(3 .. 7, true)"));
    CHECK(diagnostic_at(&compilation, "BONE-MATCH-001", "(6, false)"));
    CHECK(diagnostic_count(&compilation, "BONE-MATCH-001") == 2);
    free_compilation(&compilation);
}

int main(void) {
    test_directory_capabilities();
    test_variant_test_diagnostics();
    test_tuple_types_expressions_and_projections();
    test_callable_field_restore_accepted();
    test_type_arguments_must_be_data();
    test_valid_types();
    test_invalid_operator();
    test_invalid_return_and_condition();
    test_invalid_call();
    test_mismatched_if_branches();
    test_unresolved_declared_type();
    test_body_fallthrough_type();
    test_function_value_and_noncallable();
    test_forward_and_recursive_calls();
    test_local_function_call_and_unreachable();
    test_invalid_named_arguments();
    test_structural_generic_types();
    test_invalid_generic_component();
    test_user_generics_and_instantiations();
    test_nested_generic_substitution_growth();
    test_generic_variant_constructor_identity();
    test_generic_function_signature_substitution_and_inference();
    test_effect_row_type_boundaries();
    test_bounded_callback_effect_authority();
    test_invalid_capability_qualified_generic_types();
    test_generic_recursion_through_nongeneric_helper();
    test_invalid_user_generics();
    test_record_fields();
    test_invalid_record_fields();
    test_record_update();
    test_invalid_record_update();
    test_invalid_record_declaration();
    test_enum_constructors_and_match();
    test_invalid_match();
    test_literal_patterns();
    test_bytes_types();
    test_recursive_pattern_semantics();
    test_recursive_uninhabited_match_domains();
    test_types_that_contain_themselves();
    test_nested_bare_enum_variant_ambiguity();
    test_invalid_enum_constructor();
    test_capability_operation_calls();
    test_invalid_capability_operations();
    test_computed_capability_provenance();
    test_mixed_computed_capability_provenance();
    test_mixed_match_alias_and_never_provenance();
    test_invalid_capability_declarations();
    test_general_function_types();
    test_invalid_general_function_types();
    test_invalid_return_authority_contract();
    test_invalid_derived_capabilities();
    test_derived_capability_cycles();
    test_contract_expression_types();
    test_traits_bounds_and_method_metadata();
    test_nested_self_substitution_growth();
    test_computed_enum_receiver_methods();
    test_bound_evidence_forwarding();
    test_method_named_arguments();
    test_distinct_type_identity_and_construction();
    test_refined_type_predicates_and_construction();
    test_text_operators();
    test_underlying_value_projection();
    test_refined_construction_failure();
    test_record_update_try();
    test_declared_constructor_requires_definition_head();
    test_invalid_type_representations_and_constructors();
    test_generic_representation_safety();
    test_representation_storage_cycles();
    test_type_metadata_defensive_validation();
    test_runtime_identity_equality_rejected();
    test_access_modes_are_exact();
    test_loop_types_and_reachability();
    test_loop_specification_types_scope_and_facts();
    test_termination_statement_types();
    test_bounded_mutation_types();
    test_mutable_local_types_and_targets();
    test_open_enum_removed();
    test_edition_removed();
    test_type_qualified_function_removed();
    test_named_argument_order();
    test_inout_call_marker();
    test_fails_guard_diagnostics();
    test_recover_arm_diagnostics();
    test_recover_success_arm_types();
    test_collection_and_iteration_types();
    test_collection_and_iteration_diagnostics();
    test_destructuring_let();
    test_alternatives_and_ranges();
    test_nested_binding_named_as_a_variant();
    test_bare_name_at_the_top_of_an_arm();
    if (failures != 0) {
        fprintf(stderr, "%d type-checking test failure(s)\n", failures);
        return 1;
    }
    puts("type-checking tests passed");
    return 0;
}
