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
    BoneEffectTable effects;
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
    bone_effect_table_init(&compilation->effects);
    if (!test_source_from_text(&compilation->source, "effects.bone", text)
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
    ) || bone_diagnostics_has_errors(&compilation->diagnostics)) {
        return false;
    }
    if (!bone_type_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->diagnostics
    ) || bone_diagnostics_has_errors(&compilation->diagnostics)) {
        return false;
    }
    return bone_effect_check(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->types,
        &compilation->effects,
        &compilation->diagnostics
    );
}

static void free_compilation(TestCompilation *compilation) {
    bone_effect_table_free(&compilation->effects);
    bone_type_table_free(&compilation->types);
    bone_hir_module_free(&compilation->hir);
    bone_syntax_tree_free(&compilation->syntax);
    bone_diagnostics_free(&compilation->diagnostics);
    bone_tokens_free(&compilation->tokens);
    bone_source_free(&compilation->source);
}

static bool has_diagnostic(const TestCompilation *compilation, const char *code) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) return true;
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

static bool span_equals(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool diagnostic_message_contains(
    const TestCompilation *compilation,
    const char *code,
    const char *text
) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0
            && strstr(compilation->diagnostics.items[index].message, text) != NULL) {
            return true;
        }
    }
    return false;
}

static bool row_has_effect(
    const TestCompilation *compilation,
    const BoneEffectRow *row,
    const char *name
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (span_equals(&compilation->source, row->atoms[index].name, name)) return true;
    }
    return false;
}

static bool row_has_parameter_effect(
    const TestCompilation *compilation,
    const BoneEffectRow *row,
    const char *name,
    BoneParameterId parameter
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (row->atoms[index].argument_kind == BONE_EFFECT_ATOM_PARAMETER
            && row->atoms[index].parameter == parameter
            && span_equals(&compilation->source, row->atoms[index].name, name)) {
            return true;
        }
    }
    return false;
}

static void test_termination_statement_effects(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module termination_effects\n"
        "function noisy() -> Bool effects { panic } { return true }\n"
        "function inferred() -> Int64 { panic \"inferred\" }\n"
        "function explicit() -> Int64 effects { panic } { panic \"explicit\" }\n"
        "function erased() -> Int64 effects { pure } { unreachable }\n"
        "function guarded(flag: Bool) -> Int64 effects { panic } "
            "{ require flag else { panic \"fallback\" }\nreturn 1 }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[1], "panic"));
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[2], "panic"));
    CHECK(compilation.effects.functions[3].count == 0);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[4], "panic"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module missing_panic_effect\n"
        "function bad() -> Int64 effects { pure } { panic \"missing\" }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);
}

static void test_effect_row_generic_instantiation(void) {
    static const char text[] =
        "module row_instantiation\n"
        "function pure_value(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function read_value(value: Int64) -> Int64 effects { panic } { return value }\n"
        "function write_value(value: Int64) -> Int64 effects { diverge } { return value }\n"
        "function apply<T, effects E>(value: T, callback: function(T) -> T effects E) -> T\n"
        "effects { E } { return callback(value) }\n"
        "function twice<effects E>(value: Int64, first: function(Int64) -> Int64 effects E, second: function(Int64) -> Int64 effects E) -> Int64\n"
        "effects { E } { return first(value) + second(value) }\n"
        "function pure_call() -> Int64 effects { pure } { return apply(1, pure_value) }\n"
        "function read_call() -> Int64 effects { panic } { return apply<Int64>(1, read_value) }\n"
        "function union_call() -> Int64 effects { panic, diverge } { return twice(1, read_value, write_value) }\n"
        "function nested<effects E>(value: Int64, callback: function(Int64) -> Int64 effects E) -> Int64\n"
        "effects { E } { return apply(value, callback) }\n"
        "function nested_call() -> Int64 effects { diverge } { return nested(1, write_value) }\n"
        "function fixed_value(value: Int64) -> Int64 effects { diverge } { return value }\n"
        "function ignore<effects E>(value: Int64, callback: function(Int64) -> Int64 effects { diverge, E }) -> Int64\n"
        "effects { E } { return value }\n"
        "function fixed_call() -> Int64 effects { pure } { return ignore(1, fixed_value) }\n"
        "function alias_call() -> Int64 effects { panic } { let callback = read_value\nreturn apply(1, callback) }\n"
        "function fixed_read_value(value: Int64) -> Int64 effects { diverge, panic } { return value }\n"
        "function forward<effects E>(value: Int64, callback: function(Int64) -> Int64 effects { diverge, E }) -> Int64\n"
        "effects { diverge, E } { return callback(value) }\n"
        "function forward_call() -> Int64 effects { diverge, panic } { return forward(1, fixed_read_value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t pure_rows = 0;
    size_t read_rows = 0;
    size_t union_rows = 0;
    size_t symbolic_rows = 0;
    size_t fixed_rows = 0;
    size_t prefixed_rows = 0;
    for (BoneExprId expression = 0;
        expression < compilation.effects.call_instantiation_count;
        ++expression) {
        const BoneEffectCallInstantiation *entry = bone_effect_call_instantiation(
            &compilation.effects, expression
        );
        if (entry == NULL) continue;
        pure_rows += entry->function == 3 && entry->row_count == 0
            && entry->parameter == BONE_AST_NONE ? 1 : 0;
        read_rows += entry->function == 3 && entry->row_count == 1
            && entry->parameter == BONE_AST_NONE ? 1 : 0;
        union_rows += entry->function == 4 && entry->row_count == 2 ? 1 : 0;
        symbolic_rows += entry->function == 3 && entry->parameter != BONE_AST_NONE ? 1 : 0;
        fixed_rows += entry->function == 11 && entry->row_count == 0
            && entry->parameter == BONE_AST_NONE ? 1 : 0;
        if (entry->function == 15 && entry->parameter == BONE_AST_NONE) {
            const BoneEffectAtom *arguments = NULL;
            const BoneEffectAtom *row = NULL;
            size_t argument_count = 0;
            size_t row_count = 0;
            CHECK(bone_effect_call_arguments(
                &compilation.effects, expression, &arguments, &argument_count
            ));
            CHECK(bone_effect_call_row(
                &compilation.effects, expression, &row, &row_count
            ));
            BoneEffectRow argument_view = {(BoneEffectAtom *)arguments, argument_count, false,
                BONE_AST_NONE};
            BoneEffectRow row_view = {(BoneEffectAtom *)row, row_count, false, BONE_AST_NONE};
            CHECK(argument_count == 1);
            CHECK(row_has_effect(&compilation, &argument_view, "panic"));
            CHECK(row_count == 2);
            CHECK(row_has_effect(&compilation, &row_view, "diverge"));
            CHECK(row_has_effect(&compilation, &row_view, "panic"));
            ++prefixed_rows;
        }
    }
    CHECK(pure_rows == 1);
    CHECK(read_rows == 2);
    CHECK(union_rows == 1);
    CHECK(symbolic_rows == 1);
    CHECK(fixed_rows == 1);
    CHECK(prefixed_rows == 1);
    free_compilation(&compilation);

    static const char uninferred[] =
        "module uninferred_row\n"
        "function bad<effects E>() -> Int64 effects { E } { return 1 }\n";
    CHECK(compile_source(&compilation, uninferred));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-008"));
    free_compilation(&compilation);

    static const char authority[] =
        "module authority_row\n"
        "capability Clock { function read(value: Int64) -> Int64 effects { clock.read<Self> } }\n"
        "function apply<effects E>(value: Int64, callback: function(Int64) -> Int64 effects E) -> Int64 effects { E } { return callback(value) }\n"
        "function bad(clock: capability Clock) -> Int64 effects { clock.read<clock> } { return apply(1, clock.read) }\n";
    CHECK(compile_source(&compilation, authority));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-007"));
    free_compilation(&compilation);

    static const char missing_effect[] =
        "module missing_row_effect\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "function apply<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { E } { return callback() }\n"
        "function bad() -> Int64 effects { pure } { return apply(read) }\n";
    CHECK(compile_source(&compilation, missing_effect));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);

    static const char nested_output[] =
        "module nested_output_row\n"
        "function bad<effects E>(callback: function() -> Int64 effects E) -> (function() -> Int64 effects E, Int64) effects { E } { return (callback, 1) }\n";
    CHECK(compile_source(&compilation, nested_output));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-008"));
    free_compilation(&compilation);

    static const char missing_declared_tail[] =
        "module missing_declared_tail\n"
        "function inner<effects F>(callback: function() -> Int64 effects F) -> Int64 effects { F } { return callback() }\n"
        "function outer<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { pure } { return inner(callback) }\n";
    CHECK(compile_source(&compilation, missing_declared_tail));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-008"));
    free_compilation(&compilation);

    free_compilation(&compilation);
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

static void test_private_pure_inference(void) {
    static const char text[] =
        "module private_pure\n"
        "function value() -> Int64 { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.function_count == compilation.syntax.item_count);
    CHECK(compilation.effects.functions[0].inferred);
    CHECK(compilation.effects.functions[0].count == 0);
    free_compilation(&compilation);
}

static void test_generic_closed_effect_rows(void) {
    static const char text[] =
        "module generic_effects\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function pass<T>(value: T, clock: capability Clock) -> T\n"
        "effects { clock.read<clock> } { let ignored = clock.now()\nreturn value }\n"
        "function integer(clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock> } { return pass(1, clock) }\n"
        "function text(clock: capability Clock) -> Text\n"
        "effects { clock.read<clock> } { return pass<Text>(\"text\", clock) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[1].count == 1);
    CHECK(!compilation.effects.functions[1].inferred);
    size_t instantiations = 0;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        const BoneCallInstantiation *instantiation = bone_type_call_instantiation(
            &compilation.types,
            expression
        );
        if (instantiation != NULL && instantiation->function == 1) ++instantiations;
    }
    CHECK(instantiations == 2);
    free_compilation(&compilation);
}

static void test_type_parameter_is_not_effect_authority(void) {
    static const char text[] =
        "module generic_authority\n"
        "function invalid<T>(value: T) -> T effects { service.read<T> } { return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-010"));
    free_compilation(&compilation);
}

static void test_refined_type_effect_inputs(void) {
    static const char text[] =
        "module refined_effect_inputs\n"
        "type Positive = refined Int64 where self > 0\n"
        "type Meter = distinct Int64\n"
        "function make(value: Int64) -> Meter effects { pure } { return Meter(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneExprId self = BONE_AST_NONE;
    BoneExprId construction = BONE_AST_NONE;
    for (BoneExprId expression = 0;
        expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.hir.resolutions[expression].kind
            == BONE_RESOLUTION_REFINEMENT_SELF) self = expression;
        if (bone_type_construction(&compilation.types, expression) != NULL) {
            construction = expression;
        }
    }
    CHECK(self != BONE_AST_NONE);
    CHECK(construction != BONE_AST_NONE);
    free_compilation(&compilation);
}

static void test_forward_transitive_inference(void) {
    static const char text[] =
        "module forward_transitive\n"
        "function outer() -> Int64 { return middle() }\n"
        "function middle() -> Int64 { return source() }\n"
        "function source() -> Int64 effects { panic } { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[0].inferred);
    CHECK(compilation.effects.functions[0].count == 1);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[0], "panic"));
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(compilation.effects.functions[1].count == 1);
    CHECK(!compilation.effects.functions[2].inferred);
    CHECK(compilation.effects.functions[2].atoms[0].argument_kind
        == BONE_EFFECT_ATOM_NO_ARGUMENT);
    free_compilation(&compilation);
}

static void test_capability_self_inference_identity(void) {
    static const char text[] =
        "module capability_self_inference\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "}\n"
        "function read(clock: capability Clock) -> Int64 { return clock.now() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.capability_members[0].count == 1);
    CHECK(compilation.effects.capability_members[0].atoms[0].argument_kind
        == BONE_EFFECT_ATOM_SELF);
    const BoneEffectRow *row = &compilation.effects.functions[1];
    CHECK(row->inferred);
    CHECK(row->count == 1);
    CHECK(row->atoms[0].argument_kind == BONE_EFFECT_ATOM_PARAMETER);
    CHECK(row->atoms[0].parameter == compilation.syntax.items[1].first_parameter);
    free_compilation(&compilation);
}

static void test_branch_argument_union_and_deduplication(void) {
    static const char text[] =
        "module branch_argument_union\n"
        "function first() -> Int64 effects { panic } { return 1 }\n"
        "function second() -> Int64 effects { diverge } { return 2 }\n"
        "function add(left: Int64, right: Int64) -> Int64 effects { pure } {\n"
        "    return left + right\n"
        "}\n"
        "function combined(flag: Bool) -> Int64 {\n"
        "    return if flag { add(first(), first()) } else { second() }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    const BoneEffectRow *row = &compilation.effects.functions[3];
    CHECK(row->inferred);
    CHECK(row->count == 2);
    CHECK(row_has_effect(&compilation, row, "panic"));
    CHECK(row_has_effect(&compilation, row, "diverge"));
    free_compilation(&compilation);
}

/* Checks one source file with the standard prelude appended, as every real
   compilation does. Returns how many diagnostics have code. */
static size_t prelude_code_count(const char *text, const char *code) {
    BonePackage package;
    BoneDiagnostics diagnostics;
    BoneHirModule hir;
    BoneTypeTable types;
    BoneEffectTable effects;
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    bone_hir_module_init(&hir);
    bone_type_table_init(&types);
    bone_effect_table_init(&effects);
    const char *const paths[] = {"files.bone"};
    const char *const texts[] = {text};
    char error[256] = "";
    bool loaded = bone_package_load_texts(&package, "files.bone", false, 1, paths, texts,
        &diagnostics, error, sizeof(error));
    CHECK(loaded);
    if (loaded && !bone_diagnostics_has_errors(&diagnostics)
        && bone_hir_lower(&package.source, &package.syntax, &hir, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)
        && bone_type_check(&package.source, &package.syntax, &hir, &types, &diagnostics)
        && !bone_diagnostics_has_errors(&diagnostics)) {
        (void)bone_effect_check(&package.source, &package.syntax, &hir, &types, &effects,
            &diagnostics);
    }
    size_t count = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        count += strcmp(diagnostics.items[index].code, code) == 0;
    }
    bone_effect_table_free(&effects);
    bone_type_table_free(&types);
    bone_hir_module_free(&hir);
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
    return count;
}

/* A directory operation's effect is on the capability it is called on, and
   a row that leaves it out is rejected. */
static void test_directory_effects(void) {
    CHECK(prelude_code_count(
        "module files\n"
        "function save(target: borrow capability Directory) -> ()\n"
        "effects { filesystem.read<target>, fails<FileError> } {\n"
        "    try target.write_text(\"a.txt\", \"a\")\n"
        "}\n", "BONE-EFFECT-002") == 1);
    CHECK(prelude_code_count(
        "module files\n"
        "function save(target: borrow capability Directory) -> ()\n"
        "effects { filesystem.write<target>, fails<FileError> } {\n"
        "    try target.write_text(\"a.txt\", \"a\")\n"
        "}\n", "BONE-EFFECT-002") == 0);
    /* A minted subdirectory's effects are charged to the capability it
       derives from. */
    static const char below[] =
        "module files\n"
        "function save(target: borrow capability Directory) -> ()\n"
        "effects { filesystem.read<target>, %s fails<FileError> } {\n"
        "    let inner = try target.subdirectory(\"x\")\n"
        "    try inner.write_text(\"a.txt\", \"a\")\n"
        "}\n";
    char text[512];
    (void)snprintf(text, sizeof(text), below, "");
    CHECK(prelude_code_count(text, "BONE-EFFECT-002") == 1);
    (void)snprintf(text, sizeof(text), below, "filesystem.write<target>,");
    CHECK(prelude_code_count(text, "BONE-EFFECT-002") == 0);
    /* A Bone ReadDirectory may not do more than the interface allows. */
    static const char implementation[] =
        "module files\n"
        "capability Fixed: ReadDirectory {\n"
        "    function read_text(path: Text) -> Text\n"
        "    effects { filesystem.read<Self>, %s fails<FileError> } { return \"\" }\n"
        "    function read_bytes(path: Text) -> Bytes\n"
        "    effects { filesystem.read<Self>, fails<FileError> } { return [] }\n"
        "    function entries(path: Text) -> List<Entry>\n"
        "    effects { filesystem.read<Self>, fails<FileError> } { return [] }\n"
        "    function kind(path: Text) -> Option<EntryKind>\n"
        "    effects { filesystem.read<Self>, fails<FileError> } { return Option.none }\n"
        "    function exists(path: Text) -> Bool\n"
        "    effects { filesystem.read<Self>, fails<FileError> } { return false }\n"
        "    function subdirectory(path: Text) -> capability ReadDirectory\n"
        "    authority { result derives_from Self }\n"
        "    effects { filesystem.read<Self>, fails<FileError> } {\n"
        "        fail FileError.denied(path)\n"
        "    }\n"
        "}\n";
    char source[2048];
    (void)snprintf(source, sizeof(source), implementation, "filesystem.write<Self>,");
    CHECK(prelude_code_count(source, "BONE-EFFECT-011") == 1);
    (void)snprintf(source, sizeof(source), implementation, "");
    CHECK(prelude_code_count(source, "BONE-EFFECT-011") == 0);
}

static void test_explicit_effect_boundaries(void) {
    static const char text[] =
        "module explicit_boundaries\n"
        "capability Clock { function now() -> Int64 }\n"
        "public function exposed(value: Int64) -> Int64 {\n"
        "    return if value == 0 { 0 } else { exposed(value - 1) }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-005") == 2);
    free_compilation(&compilation);
}

static void test_recursive_pure_inference(void) {
    static const char text[] =
        "module recursive_boundaries\n"
        "function direct(value: Int64) -> Int64 {\n"
        "    return if value == 0 { 0 } else { direct(value - 1) }\n"
        "}\n"
        "function left(value: Int64) -> Int64 { return right(value) }\n"
        "function right(value: Int64) -> Int64 { return left(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[0].inferred);
    CHECK(compilation.effects.functions[0].count == 0);
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(compilation.effects.functions[1].count == 0);
    CHECK(compilation.effects.functions[2].inferred);
    CHECK(compilation.effects.functions[2].count == 0);
    free_compilation(&compilation);
}

static void test_recursive_parameter_effect_fixed_point(void) {
    static const char text[] =
        "module recursive_parameter_effects\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function left(\n"
        "    first: capability Clock,\n"
        "    second: capability Clock,\n"
        "    depth: Int64,\n"
        ") -> Int64 { return right(first, second, depth) }\n"
        "function right(\n"
        "    first: capability Clock,\n"
        "    second: capability Clock,\n"
        "    depth: Int64,\n"
        ") -> Int64 {\n"
        "    return if depth == 0 { first.now() } else { left(second, first, depth - 1) }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    for (BoneDefId function = 1; function <= 2; ++function) {
        const BoneSyntaxItem *item = &compilation.syntax.items[function];
        BoneParameterId first = item->first_parameter;
        BoneParameterId second = compilation.syntax.parameters[first].next;
        const BoneEffectRow *row = &compilation.effects.functions[function];
        CHECK(row->inferred);
        CHECK(row->count == 2);
        CHECK(row_has_parameter_effect(&compilation, row, "clock.read", first));
        CHECK(row_has_parameter_effect(&compilation, row, "clock.read", second));
    }
    free_compilation(&compilation);
}

static void test_mixed_recursive_effect_boundary(void) {
    static const char text[] =
        "module mixed_recursive_boundary\n"
        "function inferred(value: Int64) -> Int64 {\n"
        "    return if value == 0 { 0 } else { declared(value - 1) }\n"
        "}\n"
        "function declared(value: Int64) -> Int64 effects { panic } {\n"
        "    return if value == 0 { 0 } else { inferred(value - 1) }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[0].inferred);
    CHECK(compilation.effects.functions[0].count == 1);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[0], "panic"));
    CHECK(!compilation.effects.functions[1].inferred);
    free_compilation(&compilation);
}

static void test_explicit_caller_checks_recursive_fixed_point(void) {
    static const char text[] =
        "module recursive_caller_validation\n"
        "function source() -> Int64 effects { panic } { return 1 }\n"
        "function left(value: Int64) -> Int64 { return right(value) }\n"
        "function right(value: Int64) -> Int64 {\n"
        "    return if value == 0 { source() } else { left(value - 1) }\n"
        "}\n"
        "function caller(value: Int64) -> Int64 effects { pure } { return left(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    for (BoneDefId function = 1; function <= 2; ++function) {
        CHECK(compilation.effects.functions[function].inferred);
        CHECK(compilation.effects.functions[function].count == 1);
        CHECK(row_has_effect(
            &compilation,
            &compilation.effects.functions[function],
            "panic"
        ));
    }
    free_compilation(&compilation);
}

static void test_recursive_substitution_diagnostic_deduplication(void) {
    static const char text[] =
        "module recursive_substitution_diagnostic\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function helper(clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock> } { return clock.now() }\n"
        "function source() -> Int64 effects { panic } { return 1 }\n"
        "function recursive(\n"
        "    flag: Bool,\n"
        "    first: capability Clock,\n"
        "    second: capability Clock,\n"
        "    depth: Int64,\n"
        ") -> Int64 {\n"
        "    let value = helper(if flag { first } else { second })\n"
        "    return if depth == 0 { value + source() } else {\n"
        "        value + recursive(flag, first, second, depth - 1)\n"
        "    }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[3].inferred);
    CHECK(compilation.effects.functions[3].count == 3);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[3], "panic"));
    BoneParameterId parameter = compilation.syntax.items[3].first_parameter;
    BoneParameterId first = compilation.syntax.parameters[parameter].next;
    BoneParameterId second = compilation.syntax.parameters[first].next;
    CHECK(row_has_parameter_effect(
        &compilation,
        &compilation.effects.functions[3],
        "clock.read",
        first
    ));
    CHECK(row_has_parameter_effect(
        &compilation,
        &compilation.effects.functions[3],
        "clock.read",
        second
    ));
    free_compilation(&compilation);
}

static void test_explicit_recursive_effect_rows(void) {
    static const char text[] =
        "module explicit_recursive\n"
        "function direct(value: Int64) -> Int64 effects { pure } {\n"
        "    return if value == 0 { 0 } else { direct(value - 1) }\n"
        "}\n"
        "function left(value: Int64) -> Int64 effects { pure } { return right(value) }\n"
        "function right(value: Int64) -> Int64 effects { pure } { return left(value) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_explicit_caller_checks_inferred_helper(void) {
    static const char text[] =
        "module explicit_calls_inferred\n"
        "function source() -> Int64 effects { panic } { return 1 }\n"
        "function helper() -> Int64 { return source() }\n"
        "function caller() -> Int64 effects { pure } { return helper() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(compilation.effects.functions[1].count == 1);
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    free_compilation(&compilation);
}

static void test_valid_effect_propagation(void) {
    static const char text[] =
        "module valid_effects\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "function caller() -> Int64 effects { panic } { return read() }\n"
        "function pure_value() -> Int64 effects { pure } { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_undeclared_effect(void) {
    static const char text[] =
        "module undeclared_effect\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "function missing() -> Int64 { return read() }\n"
        "function pure_caller() -> Int64 effects { pure } { return read() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(compilation.effects.functions[1].count == 1);
    free_compilation(&compilation);
}

static void test_invalid_effect_rows(void) {
    static const char text[] =
        "module invalid_rows\n"
        "function duplicate() -> Int64 effects { panic, panic } { return 1 }\n"
        "function mixed() -> Int64 effects { pure, panic } { return 1 }\n"
        "function parameterized_pure() -> Int64 effects { pure<Value> } { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-001"));
    CHECK(compilation.effects.functions[0].count == 1);
    CHECK(compilation.effects.functions[1].count == 1);
    CHECK(compilation.effects.functions[2].count == 0);
    free_compilation(&compilation);
}

static void test_bounded_effect_authority(void) {
    static const char valid[] =
        "module bounded_authority\n"
        "capability Clock { function read() -> Int64 effects { clock.read<Self> } }\n"
        "function read(clock: capability Clock) -> Int64\n"
        "effects { panic, diverge, clock.read<clock> } { return clock.read() }\n"
        "function apply<effects E>(callback: function() -> Int64 effects E) -> Int64\n"
        "effects { E } { return callback() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    static const char missing[] =
        "module missing_authority\n"
        "function bad() -> Int64 effects { filesystem.read } { return 1 }\n";
    CHECK(compile_source(&compilation, missing));
    CHECK(diagnostic_message_contains(
        &compilation,
        "BONE-EFFECT-010",
        "requires an explicit lexical capability authority"
    ));
    free_compilation(&compilation);

    static const char static_authority[] =
        "module static_authority\n"
        "function bad() -> Int64 effects { filesystem.read<Primary> } { return 1 }\n";
    CHECK(compile_source(&compilation, static_authority));
    CHECK(diagnostic_message_contains(
        &compilation,
        "BONE-EFFECT-010",
        "static authority is unavailable"
    ));
    free_compilation(&compilation);

    static const char callback_rows[] =
        "module callback_authority\n"
        "function missing(callback: function() -> Int64 effects { filesystem.read })\n"
        "-> Int64 effects { pure } { return 1 }\n"
        "function static(callback: function() -> Int64 effects { filesystem.read<Primary> })\n"
        "-> Int64 effects { pure } { return 1 }\n";
    CHECK(!compile_source(&compilation, callback_rows));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-010") == 2);
    CHECK(diagnostic_message_contains(
        &compilation,
        "BONE-EFFECT-010",
        "callback effects require an explicit lexical capability authority"
    ));
    CHECK(diagnostic_message_contains(
        &compilation,
        "BONE-EFFECT-010",
        "static authority is unavailable in callback function types"
    ));
    free_compilation(&compilation);
}

static void test_parameterized_effects(void) {
    static const char text[] =
        "module parameterized_effects\n"
        "function read() -> Int64 effects { database.read<Primary> } { return 1 }\n"
        "function valid() -> Int64 effects { database.read<Primary> } { return read() }\n"
        "function wrong() -> Int64 effects { database.read<Secondary> } { return read() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-010") == 3);
    free_compilation(&compilation);
}

static void test_static_effect_argument_name_collision(void) {
    static const char text[] =
        "module static_effect_argument\n"
        "function source(tag: Int64) -> Int64 effects { database.read<tag> } { return tag }\n"
        "function caller(actual: Int64) -> Int64 effects { database.read<tag> } {\n"
        "    return source(actual)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-010") == 2);
    free_compilation(&compilation);
}

static void test_capability_operation_effects(void) {
    static const char text[] =
        "module capability_effects\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "}\n"
        "function valid(clock: capability Clock) -> Int64 effects { clock.read<clock> } {\n"
        "    return clock.now()\n"
        "}\n"
        "function helper(clock: capability Clock, count: Int64) -> Int64\n"
        "effects { clock.read<clock> } { return clock.now() + count }\n"
        "function transitive(actual: capability Clock) -> Int64\n"
        "effects { clock.read<actual> } { return helper(clock = actual, count = 1) }\n"
        "function aliased(actual: capability Clock) -> Int64 effects { clock.read<actual> } {\n"
        "    let callable = helper\n"
        "    return callable(actual, 1)\n"
        "}\n"
        "function inferred(actual: capability Clock) -> Int64 {\n"
        "    return helper(clock = actual, count = 1)\n"
        "}\n"
        "function inferred_alias(actual: capability Clock) -> Int64 {\n"
        "    let first = actual\n"
        "    let second = first\n"
        "    let operation = second.now\n"
        "    let operation_alias = operation\n"
        "    return operation_alias() + helper(clock = second, count = 1)\n"
        "}\n"
        "function unused_operation(actual: capability Clock) -> Int64 {\n"
        "    let operation = actual.now\n"
        "    return 1\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[5].inferred);
    CHECK(compilation.effects.functions[5].count == 1);
    CHECK(compilation.effects.functions[5].atoms[0].argument_kind
        == BONE_EFFECT_ATOM_PARAMETER);
    CHECK(compilation.effects.functions[5].atoms[0].parameter
        == compilation.syntax.items[5].first_parameter);
    CHECK(compilation.effects.functions[6].inferred);
    CHECK(compilation.effects.functions[6].count == 1);
    if (compilation.effects.functions[6].count == 1) {
        CHECK(compilation.effects.functions[6].atoms[0].parameter
            == compilation.syntax.items[6].first_parameter);
    }
    CHECK(compilation.effects.functions[7].inferred);
    CHECK(compilation.effects.functions[7].count == 0);
    free_compilation(&compilation);
}

static void test_function_effect_parameter_substitution(void) {
    static const char text[] =
        "module function_effect_substitution\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function helper(clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock> } { return clock.now() }\n"
        "function wrong(actual: capability Clock, other: capability Clock) -> Int64\n"
        "effects { clock.read<other> } { let alias = actual\nreturn helper(alias) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    free_compilation(&compilation);
}

static void test_exact_function_alias_effects(void) {
    static const char text[] =
        "module function_alias_effects\n"
        "function read() -> Int64 effects { panic } { return 1 }\n"
        "function pure_value() -> Int64 effects { pure } { return 1 }\n"
        "function bad() -> Int64 effects { pure } {\n"
        "    let callable = read\n"
        "    return callable()\n"
        "}\n"
        "function valid() -> Int64 effects { pure } {\n"
        "    let callable = pure_value\n"
        "    return callable()\n"
        "}\n"
        "function inferred() -> Int64 {\n"
        "    let callable = read\n"
        "    return callable()\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    CHECK(compilation.effects.functions[4].inferred);
    CHECK(compilation.effects.functions[4].count == 1);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[4], "panic"));
    free_compilation(&compilation);
}

static void test_computed_effect_argument(void) {
    static const char text[] =
        "module computed_effect_argument\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function helper(clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock>, clock.observe<clock> } { return clock.now() }\n"
        "function direct_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    return helper(if flag { clock } else { clock })\n"
        "}\n"
        "function alias_match(flag: Bool, clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock>, clock.observe<clock> } {\n"
        "    let authority = match flag { true => clock, false => clock }\n"
        "    return helper(authority)\n"
        "}\n"
        "function operation_if(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    let operation = if flag { clock.now } else { clock.now }\n"
        "    return operation()\n"
        "}\n"
        "function operation_match(flag: Bool, clock: capability Clock) -> Int64 {\n"
        "    return (match flag { true => clock.now, false => clock.now })()\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    for (size_t function = 2; function <= 5; ++function) {
        const BoneEffectRow *row = &compilation.effects.functions[function];
        if (function != 3) CHECK(row->inferred);
        CHECK(row->count == (function <= 3 ? 2 : 1));
        BoneParameterId expected_parameter
            = compilation.syntax.parameters[
                compilation.syntax.items[function].first_parameter
            ].next;
        for (size_t atom = 0; atom < row->count; ++atom) {
            CHECK(row->atoms[atom].argument_kind == BONE_EFFECT_ATOM_PARAMETER);
            CHECK(row->atoms[atom].parameter == expected_parameter);
        }
    }
    free_compilation(&compilation);
}

static void test_mixed_authority_effect_expansion(void) {
    static const char text[] =
        "module mixed_authority_effects\n"
        "capability Restricted {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "}\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "    function restrict() -> capability Restricted\n"
        "    authority { result derives_from Self } effects { pure }\n"
        "}\n"
        "function helper(clock: capability Clock) -> Int64\n"
        "effects { clock.read<clock>, clock.observe<clock> } { return clock.now() }\n"
        "function pass(clock: capability Clock) -> capability Clock\n"
        "authority { result derives_from clock } effects { pure } { return clock }\n"
        "function inferred(\n"
        "    flag: Bool, first: capability Clock, second: capability Clock,\n"
        ") -> Int64 {\n"
        "    let selected = if flag { first } else { second }\n"
        "    let operation = match flag { true => first.now, false => second.now }\n"
        "    return helper(selected) + operation() + pass(selected).now()\n"
        "}\n"
        "function explicit(\n"
        "    flag: Bool, first: capability Clock, second: capability Clock,\n"
        ") -> Int64 effects {\n"
        "    clock.read<first>, clock.read<second>\n"
        "    clock.observe<first>, clock.observe<second>\n"
        "} { return helper(if flag { first } else { second }) }\n"
        "function omitted(\n"
        "    flag: Bool, first: capability Clock, second: capability Clock,\n"
        ") -> Int64 effects { clock.read<first>, clock.observe<first> } {\n"
        "    return helper(match flag { true => first, false => second })\n"
        "}\n"
        "function wrapped(\n"
        "    flag: Bool, first: capability Clock, second: capability Clock,\n"
        ") -> Int64 {\n"
        "    let restricted = (if flag { first } else { second }).restrict()\n"
        "    return restricted.now()\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    /* One error for each call, naming every effect its caller lacks. */
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    const BoneEffectRow *inferred = &compilation.effects.functions[4];
    BoneParameterId parameter = compilation.syntax.items[4].first_parameter;
    BoneParameterId first = compilation.syntax.parameters[parameter].next;
    BoneParameterId second = compilation.syntax.parameters[first].next;
    CHECK(inferred->inferred);
    CHECK(inferred->count == 4);
    CHECK(row_has_parameter_effect(&compilation, inferred, "clock.read", first));
    CHECK(row_has_parameter_effect(&compilation, inferred, "clock.read", second));
    CHECK(row_has_parameter_effect(&compilation, inferred, "clock.observe", first));
    CHECK(row_has_parameter_effect(&compilation, inferred, "clock.observe", second));
    const BoneEffectRow *wrapped = &compilation.effects.functions[7];
    parameter = compilation.syntax.items[7].first_parameter;
    first = compilation.syntax.parameters[parameter].next;
    second = compilation.syntax.parameters[first].next;
    CHECK(wrapped->inferred);
    CHECK(wrapped->count == 2);
    CHECK(row_has_parameter_effect(&compilation, wrapped, "clock.read", first));
    CHECK(row_has_parameter_effect(&compilation, wrapped, "clock.read", second));
    free_compilation(&compilation);
}

static void test_missing_capability_operation_effects(void) {
    static const char text[] =
        "module missing_capability_effects\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "}\n"
        "function missing(clock: capability Clock) -> Int64 effects { pure } {\n"
        "    return clock.now()\n"
        "}\n"
        "function wrong(clock: capability Clock, other: capability Clock) -> Int64\n"
        "effects { clock.read<other> } { return clock.now() }\n"
        "function bound_wrong(clock: capability Clock, other: capability Clock) -> Int64\n"
        "effects { clock.read<other> } { let operation = clock.now\nreturn operation() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 3);
    free_compilation(&compilation);
}

static void test_invalid_capability_effect_row(void) {
    static const char text[] =
        "module invalid_capability_effects\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self>, clock.read<Self> }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-001"));
    free_compilation(&compilation);
}

static void test_contract_effect_firewall(void) {
    static const char text[] =
        "module contract_effect_firewall\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { clock.read<Self> }\n"
        "}\n"
        "function sample(clock: capability Clock) -> Int64\n"
        "effects { pure }\n"
        "requires { clock.now() == 1 }\n"
        "ensures { result == old(clock.now()) }\n"
        "{ return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    if (compilation.effects.functions == NULL) {
        free_compilation(&compilation);
        return;
    }
    CHECK(compilation.effects.functions[1].count == 0);
    for (size_t index = 0; index < compilation.syntax.contract_condition_count; ++index) {
        BoneExprId expression = compilation.syntax.contract_conditions[index].expression;
        CHECK(compilation.types.expressions[expression].kind == BONE_TYPE_BOOL);
    }
    free_compilation(&compilation);
}

static void test_contract_result_provenance(void) {
    static const char text[] =
        "module contract_result_provenance\n"
        "capability Clock {}\n"
        "function accepts(value: capability Clock) -> Bool effects { pure } { return true }\n"
        "function keep(clock: capability Clock) -> capability Clock\n"
        "authority { result derives_from clock }\n"
        "effects { pure }\n"
        "ensures { accepts(result) }\n"
        "{ return clock }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneParameterId root = compilation.syntax.items[2].first_parameter;
    bool found = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_RESULT) {
            CHECK(provenance_equals(
                &compilation.types,
                compilation.types.expression_capability_origins[index],
                &root,
                1
            ));
            found = true;
        }
    }
    CHECK(found);
    free_compilation(&compilation);
}

static void test_self_local_provenance(void) {
    static const char text[] =
        "module forged_self_local\n"
        "capability Clock {}\n"
        "function sample(clock: capability Clock) -> Int64 effects { pure } {\n"
        "    let alias = clock\n"
        "    return 1\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneLocalId binding = BONE_AST_NONE;
    for (size_t index = 0; index < compilation.hir.local_count; ++index) {
        if (compilation.hir.locals[index].kind == BONE_LOCAL_BINDING) {
            binding = index;
            break;
        }
    }
    CHECK(binding != BONE_AST_NONE);
    if (binding != BONE_AST_NONE) {
        BoneStatementId statement = compilation.hir.locals[binding].syntax_id;
        BoneExprId initializer
            = compilation.syntax.statements[statement].as.let_statement.value;
        BoneParameterId parameter = compilation.syntax.items[1].first_parameter;
        CHECK(provenance_equals(
            &compilation.types,
            compilation.types.local_capability_origins[binding],
            &parameter,
            1
        ));
        CHECK(provenance_equals(
            &compilation.types,
            compilation.types.expression_capability_origins[initializer],
            &parameter,
            1
        ));
    }
    free_compilation(&compilation);
}

static void test_function_type_effects_are_not_performed(void) {
    static const char text[] =
        "module function_type_effects\n"
        "function keep(\n"
        "    callback: function() -> Int64 effects { panic },\n"
        ") -> function() -> Int64 effects { panic } { return callback }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_type_count == 1);
    CHECK(compilation.types.function_types[0].effects.count == 1);
    CHECK(compilation.effects.functions[0].inferred);
    CHECK(compilation.effects.functions[0].count == 0);
    free_compilation(&compilation);
}

static void test_higher_order_effects(void) {
    static const char text[] =
        "module higher_order_effects\n"
        "function source(value: Int64) -> Int64 effects { panic } { return value }\n"
        "function inferred_source(value: Int64) -> Int64 { return source(value) }\n"
        "function pure_source(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function apply(\n"
        "    value: Int64,\n"
        "    callback: function(Int64) -> Int64 effects { panic },\n"
        ") -> Int64 { return callback(value) }\n"
        "function valid() -> Int64 effects { panic } { return apply(1, source) }\n"
        "function alias_valid() -> Int64 effects { panic } {\n"
        "    let callback = source\n"
        "    return apply(1, callback)\n"
        "}\n"
        "function inferred_valid() -> Int64 effects { panic } {\n"
        "    return apply(1, inferred_source)\n"
        "}\n"
        "function pure_valid() -> Int64 effects { panic } {\n"
        "    return apply(1, pure_source)\n"
        "}\n"
        "function return_source() -> function(Int64) -> Int64 effects { panic } {\n"
        "    return source\n"
        "}\n"
        "function missing(\n"
        "    callback: function(Int64) -> Int64 effects { panic },\n"
        ") -> Int64 effects { pure } { return callback(1) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    CHECK(!has_diagnostic(&compilation, "BONE-EFFECT-006"));
    CHECK(compilation.effects.functions[3].inferred);
    CHECK(compilation.effects.functions[3].count == 1);
    CHECK(row_has_effect(&compilation, &compilation.effects.functions[3], "panic"));
    CHECK(compilation.types.function_coercion_count == 5);
    free_compilation(&compilation);
}

static void test_incompatible_callback_effects(void) {
    static const char text[] =
        "module incompatible_callback_effects\n"
        "function network(value: Int64) -> Int64 effects { diverge } { return value }\n"
        "function apply(\n"
        "    value: Int64,\n"
        "    callback: function(Int64) -> Int64 effects { panic },\n"
        ") -> Int64 effects { panic } { return callback(value) }\n"
        "function bad_effect() -> Int64 effects { panic } { return apply(1, network) }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-006") == 1);
    free_compilation(&compilation);
}

static void test_static_bound_operation_callback(void) {
    static const char text[] =
        "module static_bound_operation_callback\n"
        "capability Gateway {\n"
        "    function send(value: Int64) -> Int64 effects { network.call<Primary> }\n"
        "}\n"
        "function apply(\n"
        "    value: Int64,\n"
        "    callback: function(Int64) -> Int64 effects { network.call<Primary> },\n"
        ") -> Int64 effects { network.call<Primary> } { return callback(value) }\n"
        "function valid(gateway: capability Gateway) -> Int64\n"
        "effects { network.call<Primary> } { return apply(1, gateway.send) }\n";
    TestCompilation compilation;
    CHECK(!compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-010"));
    free_compilation(&compilation);
}

static void test_restricted_capability_return_authority(void) {
    static const char text[] =
        "module restricted_capability_return\n"
        "capability ReadFileSystem {\n"
        "    function read() -> Int64 effects { filesystem.read<Self> }\n"
        "}\n"
        "capability FileSystem {\n"
        "    function read_only() -> capability ReadFileSystem\n"
        "    authority { result derives_from Self }\n"
        "    effects { pure }\n"
        "}\n"
        "function restrict(filesystem: capability FileSystem) -> capability ReadFileSystem\n"
        "authority { result derives_from filesystem }\n"
        "effects { pure } { return filesystem.read_only() }\n"
        "function valid(filesystem: capability FileSystem) -> Int64\n"
        "effects { filesystem.read<filesystem> } {\n"
        "    let wrapper = restrict\n"
        "    let restricted = wrapper(filesystem = filesystem)\n"
        "    return restricted.read()\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneParameterId root = compilation.syntax.items[3].first_parameter;
    bool found_restricted_call = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_CALL
            && compilation.types.expressions[index].kind == BONE_TYPE_NOMINAL
            && compilation.types.expressions[index].definition == 0) {
            if (provenance_equals(
                &compilation.types,
                compilation.types.expression_capability_origins[index],
                &root,
                1
            )) {
                found_restricted_call = true;
            }
        }
    }
    CHECK(found_restricted_call);
    free_compilation(&compilation);
}

static void test_derived_capability_wrapper(void) {
    static const char text[] =
        "module derived_capability_wrapper\n"
        "capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> }\n"
        "}\n"
        "capability ReadFileSystem from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> } {\n"
        "        return source.read(path)\n"
        "    }\n"
        "}\n"
        "function read(filesystem: capability FileSystem, path: Text) -> Text\n"
        "effects { filesystem.read<filesystem> } {\n"
        "    let restricted = ReadFileSystem { source = filesystem }\n"
        "    return restricted.read(path)\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneParameterId root = compilation.syntax.items[2].first_parameter;
    bool found_wrapper = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_RECORD
            && compilation.types.expressions[index].kind == BONE_TYPE_NOMINAL
            && compilation.types.expressions[index].definition == 1) {
            CHECK(provenance_equals(
                &compilation.types,
                compilation.types.expression_capability_origins[index],
                &root,
                1
            ));
            found_wrapper = true;
        }
    }
    CHECK(found_wrapper);
    CHECK(compilation.effects.capability_member_count == 2);
    if (compilation.effects.capability_member_count == 2) {
        CHECK(compilation.effects.capability_members[1].count == 1);
        if (compilation.effects.capability_members[1].count == 1) {
            CHECK(compilation.effects.capability_members[1].atoms[0].argument_kind
                == BONE_EFFECT_ATOM_SELF);
        }
    }
    free_compilation(&compilation);
}

static void test_derived_capability_body_effect_checked(void) {
    static const char text[] =
        "module invalid_derived_capability_effect\n"
        "capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> }\n"
        "}\n"
        "capability ReadFileSystem from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { pure } {\n"
        "        return source.read(path)\n"
        "    }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    free_compilation(&compilation);
}

static void test_joined_capability_provenance(void) {
    static const char text[] =
        "module malformed_provenance_sets\n"
        "capability Restricted { function now() -> Int64 effects { pure } }\n"
        "capability Clock {\n"
        "    function now() -> Int64 effects { pure }\n"
        "    function restrict() -> capability Restricted\n"
        "    authority { result derives_from Self } effects { pure }\n"
        "}\n"
        "capability Wrapped from source: capability Clock {}\n"
        "function mixed(flag: Bool, first: capability Clock, second: capability Clock)\n"
        "-> Int64 effects { pure } {\n"
        "    let selected = if flag { first } else { second }\n"
        "    let restricted = selected.restrict()\n"
        "    let wrapped = Wrapped { source = selected }\n"
        "    return restricted.now()\n"
        "}\n"
        "function foreign(clock: capability Clock) -> Int64 effects { pure } { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneProvenanceId mixed = BONE_PROVENANCE_NONE;
    for (BoneProvenanceId id = 0; id < compilation.types.provenance_count; ++id) {
        BoneProvenance provenance;
        if (bone_type_provenance(&compilation.types, id, &provenance)
            && provenance.count == 2) mixed = id;
    }
    CHECK(mixed != BONE_PROVENANCE_NONE);
    free_compilation(&compilation);
}

static void test_trait_method_effects_and_metadata(void) {
    static const char valid[] =
        "module trait_effects\n"
        "trait Load { function load(self: Self) -> Text effects { panic } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { panic } { return \"ok\" } }\n"
        "function load(value: Int64) -> Text effects { panic } { return value.load() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, valid));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.trait_method_count == 2);
    bool method_call = false;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        method_call = method_call
            || bone_type_method_resolution(&compilation.types, expression) != NULL;
    }
    CHECK(method_call);
    free_compilation(&compilation);

    static const char mismatch[] =
        "module mismatch\n"
        "trait Load { function load(self: Self) -> Text effects { pure } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { panic } { return \"ok\" } }\n";
    CHECK(compile_source(&compilation, mismatch));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-009"));
    free_compilation(&compilation);

    static const char missing[] =
        "module missing\n"
        "trait Load { function load(self: Self) -> Text effects { panic } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { panic } { return \"ok\" } }\n"
        "function bad(value: Int64) -> Text effects { pure } { return value.load() }\n";
    CHECK(compile_source(&compilation, missing));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);

    static const char dependent[] =
        "module dependent\n"
        "trait Load { function load(self: Self) -> Text effects { io.read<Self> } }\n"
        "implementation Load for Int64 { function load(self: Self) -> Text effects { io.read<Self> } { return \"ok\" } }\n";
    CHECK(compile_source(&compilation, dependent));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-009"));
    free_compilation(&compilation);
}

static void test_distinct_implementation_and_function_representation(void) {
    static const char text[] =
        "module distinct_pipeline\n"
        "type Identifier = distinct Int64\n"
        "type Callback = distinct function(Int64) -> Int64 effects { pure }\n"
        "trait Value { function value(self: Self) -> Int64 effects { pure } }\n"
        "implementation Value for Identifier {\n"
        " function value(self: Self) -> Int64 effects { pure } { return 1 }\n"
        "}\n"
        "function source(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function make() -> Callback effects { pure } { return Callback(source) }\n"
        "function read_value(value: Identifier) -> Int64 effects { pure } { return value.value() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_coercion_count == 1);
    free_compilation(&compilation);
}

static void test_distinct_borrowed_function_signatures(void) {
    static const char text[] =
        "module borrowed_signatures\n"
        "function shared(callback: function(borrow Text) -> Int64 effects { pure }) "
        "-> Int64 effects { pure } { return 1 }\n"
        "function exclusive(callback: function(inout Text) -> Int64 effects { pure }) "
        "-> Int64 effects { pure } { return 2 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.types.function_type_count >= 2);
    free_compilation(&compilation);
}

static void test_loop_effect_union(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_effects\n"
        "function condition() -> Bool effects { panic } { return true }\n"
        "function step() -> () effects { diverge } { () }\n"
        "function valid() -> () effects { panic, diverge } "
        "{ while condition() { step()\nbreak } }\n"));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bad_loop_effects\n"
        "function condition() -> Bool effects { panic } { return true }\n"
        "function step() -> () effects { diverge } { () }\n"
        "function bad() -> () effects { pure } "
        "{ while condition() { step()\nbreak } }\n"));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 2);
    free_compilation(&compilation);
}

static void test_assignment_rhs_effects(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module assignment_effects\n"
        "function source() -> Int64 effects { panic } { return 2 }\n"
        "function good() -> Int64 effects { panic } { var value = 1\n"
        "value = source()\nreturn value }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module assignment_effect_error\n"
        "function source() -> Int64 effects { panic } { return 2 }\n"
        "function bad() -> Int64 effects { pure } { var value = 1\n"
        "value = source()\nreturn value }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);
}

static void test_bounded_mutation_effects(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module bounded_effects\n"
        "function source() -> Int64 effects { panic } { return 2 }\n"
        "function good() -> Int64 effects { panic } { var value = 1\n"
        "value += source()\nreturn value }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module bounded_effect_error\n"
        "function source() -> Int64 effects { panic } { return 2 }\n"
        "function bad() -> Int64 effects { pure } { var value = 1\n"
        "value += source()\nreturn value }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);
}

static void test_loop_specifications_are_effect_erased(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module erased_loop_specs\n"
        "function noisy() -> Int64 effects { panic } { return 1 }\n"
        "function run(flag: Bool) -> () effects { pure } { while flag "
        "invariant { noisy() == 1 } decreases { noisy() } { break } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[1].count == 0);
    free_compilation(&compilation);
}

static void test_tuple_effects_and_metadata(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module tuple_effects\n"
        "function noisy() -> Int64 effects { panic } { return 1 }\n"
        "function good() -> (Int64, Bool) effects { panic } { return (noisy(), true) }\n"
        "function bad() -> (Int64, Bool) effects { pure } { return (noisy(), true) }\n"));
    CHECK(diagnostic_count(&compilation, "BONE-EFFECT-002") == 1);
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_capability_roots\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "function read(clock: capability Clock) -> Int64 effects { clock.read<clock> } "
            "{ let pair = (clock, true)\nreturn pair.0.now() }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module tuple_effect_metadata\n"
        "function value(input: (Int64, Bool)) -> Int64 { return input.0 }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneExprId projection = BONE_AST_NONE;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.types.tuple_projections[expression] != BONE_AST_NONE) {
            projection = expression;
        }
    }
    CHECK(projection != BONE_AST_NONE);
    free_compilation(&compilation);
}

static void test_match_guard_purity_and_pattern_metadata(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module pure_guards\n"
        "function clean(value: Bool) -> Bool effects { pure } { return value }\n"
        "function choose(value: Bool) -> Int64 effects { pure } { return match value {\n"
        " true if clean(value) => 1, true => 2, false => 0 } }\n"));
    if (bone_diagnostics_has_errors(&compilation.diagnostics)) {
        bone_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.effects.functions[1].count == 0);
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module impure_guards\n"
        "function noisy() -> Bool effects { panic } { return true }\n"
        "function choose(value: Bool) -> Int64 effects { pure } { return match value {\n"
        " true if noisy() => 1, true => 2, false => 0 } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
    CHECK(!has_diagnostic(&compilation, "BONE-EFFECT-002"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module mutating_guards\n"
        "function choose(value: Bool) -> Int64 effects { pure } { return match value {\n"
        " true if { var flag = true\nflag = false\nflag } => 1, true => 2, false => 0 } }\n"));
    CHECK(has_diagnostic(&compilation, "BONE-CONTRACT-002"));
    free_compilation(&compilation);

    CHECK(compile_source(&compilation,
        "module pattern_metadata\n"
        "enum Box { box(value: (Bool, Int64)), }\n"
        "function read(value: Box) -> Int64 effects { pure } { return match value {\n"
        " box((true, number)) => number, box((false, number)) => number } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

int main(void) {
    test_directory_effects();
    test_match_guard_purity_and_pattern_metadata();
    test_tuple_effects_and_metadata();
    test_private_pure_inference();
    test_generic_closed_effect_rows();
    test_effect_row_generic_instantiation();
    test_type_parameter_is_not_effect_authority();
    test_refined_type_effect_inputs();
    test_forward_transitive_inference();
    test_capability_self_inference_identity();
    test_branch_argument_union_and_deduplication();
    test_explicit_effect_boundaries();
    test_recursive_pure_inference();
    test_recursive_parameter_effect_fixed_point();
    test_mixed_recursive_effect_boundary();
    test_explicit_caller_checks_recursive_fixed_point();
    test_recursive_substitution_diagnostic_deduplication();
    test_explicit_recursive_effect_rows();
    test_explicit_caller_checks_inferred_helper();
    test_valid_effect_propagation();
    test_undeclared_effect();
    test_invalid_effect_rows();
    test_bounded_effect_authority();
    test_parameterized_effects();
    test_static_effect_argument_name_collision();
    test_capability_operation_effects();
    test_function_effect_parameter_substitution();
    test_exact_function_alias_effects();
    test_computed_effect_argument();
    test_mixed_authority_effect_expansion();
    test_missing_capability_operation_effects();
    test_invalid_capability_effect_row();
    test_contract_effect_firewall();
    test_contract_result_provenance();
    test_self_local_provenance();
    test_function_type_effects_are_not_performed();
    test_higher_order_effects();
    test_incompatible_callback_effects();
    test_static_bound_operation_callback();
    test_restricted_capability_return_authority();
    test_derived_capability_wrapper();
    test_derived_capability_body_effect_checked();
    test_joined_capability_provenance();
    test_trait_method_effects_and_metadata();
    test_distinct_implementation_and_function_representation();
    test_distinct_borrowed_function_signatures();
    test_loop_effect_union();
    test_assignment_rhs_effects();
    test_bounded_mutation_effects();
    test_loop_specifications_are_effect_erased();
    test_termination_statement_effects();
    if (failures != 0) {
        fprintf(stderr, "%d effect-checking test failure(s)\n", failures);
        return 1;
    }
    puts("effect-checking tests passed");
    return 0;
}
