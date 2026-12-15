#include "bone/inspection.h"

#include "bone/effectcheck.h"
#include "bone/hir.h"
#include "bone/lexer.h"
#include "bone/parser.h"
#include "bone/typecheck.h"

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
    BonePackage package;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneHirModule hir;
    BoneTypeTable types;
    BoneEffectTable effects;
    BoneContractTable contracts;
} TestCompilation;

static bool compile_fixture(TestCompilation *compilation) {
    static const char source[] =
        "module fixture\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "enum Choice { yes(value: Pair), no }\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function propagated(value: Int64) -> Int64 effects { fails<Bool> } "
        "{ if value < 0 { fail false }\n"
        "let item = try propagated(value - 1) recover { false => 0, true => 1 }\nreturn item }\n"
        "function expressions(source: capability Read, mock: capability Mock) -> Int64 "
        "effects { pure } { let text = \"fixture\"\nlet unit = ()\n"
        "let tuple = (text, 7,)\nlet projected = tuple.1\n"
        "let pair = Pair { left = 1, right = 2 }\n"
        "let selected = if true { match false { true => 1, false => -pair.left } } "
        "else { 0 }\nreturn identity<Int64>({ selected }) + selected }\n"
        "function patterns(value: (Choice, Bool)) -> Int64 { return match value { "
        "(yes(Pair { left = item }), true) if item > 0 => item, "
        "(yes(Pair { left = _ }), true) => 0, (_, false) => 0, (no(), true) => 0 } }\n"
        "function checked(value: Int64) -> Int64 "
        "ensures { result == old(value) } { var local = value\nlocal = value\n"
        "return local }\n"
        "function looped() -> Int64 { var n = 0\nwhile n < 1 "
        "invariant { false } decreases { 1 / 0 } { n += 1 }\nreturn n }\n"
        "function impossible() -> () { unreachable }\n";
    memset(compilation, 0, sizeof(*compilation));
    compilation->package.path = "fixture.bone";
    bone_tokens_init(&compilation->tokens);
    bone_diagnostics_init(&compilation->diagnostics);
    bone_syntax_tree_init(&compilation->package.syntax);
    bone_hir_module_init(&compilation->hir);
    bone_type_table_init(&compilation->types);
    bone_effect_table_init(&compilation->effects);
    bone_contract_table_init(&compilation->contracts);
    return bone_source_from_text(&compilation->package.source, "fixture.bone", source)
        && bone_lex(&compilation->package.source, &compilation->tokens,
            &compilation->diagnostics)
        && bone_parse(&compilation->package.source, &compilation->tokens,
            &compilation->package.syntax, &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics)
        && bone_hir_lower(&compilation->package.source, &compilation->package.syntax,
            &compilation->hir, &compilation->diagnostics)
        && bone_type_check(&compilation->package.source, &compilation->package.syntax,
            &compilation->hir, &compilation->types, &compilation->diagnostics)
        && bone_effect_check(&compilation->package.source, &compilation->package.syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->diagnostics)
        && bone_contract_lower(&compilation->package.source, &compilation->package.syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics);
}

static void test_expression_kind_spellings(TestCompilation *compilation) {
    static const char *const spellings[] = {
        "error", "integer", "string", "bool", "unit", "path", "unary",
        "binary", "call", "field", "tuple", "record", "if", "match", "block",
        "try", "result", "old", "type_application",
    };
    size_t census[sizeof(spellings) / sizeof(spellings[0])] = {0};
    for (size_t index = 0; index < compilation->package.syntax.expression_count; ++index) {
        BoneExprKind kind = compilation->package.syntax.expressions[index].kind;
        CHECK((size_t)kind < sizeof(census) / sizeof(census[0]));
        if ((size_t)kind < sizeof(census) / sizeof(census[0])) ++census[kind];
    }
    CHECK(census[BONE_EXPR_ERROR] == 0);
    for (size_t kind = BONE_EXPR_INTEGER; kind <= BONE_EXPR_TYPE_APPLICATION; ++kind) {
        CHECK(census[kind] != 0);
    }

    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    if (stream == NULL) return;
    CHECK(bone_inspection_render(stream, &compilation->package,
        &compilation->hir, &compilation->types, &compilation->effects,
        &compilation->contracts, &compilation->diagnostics));
    long length = ftell(stream);
    CHECK(length > 0);
    rewind(stream);
    char output[65536];
    size_t read = fread(output, 1, sizeof(output) - 1, stream);
    output[read] = '\0';
    CHECK(length >= 0 && (size_t)length == read);
    for (size_t kind = BONE_EXPR_INTEGER; kind <= BONE_EXPR_TYPE_APPLICATION; ++kind) {
        char expected[64];
        int written = snprintf(expected, sizeof(expected),
            "\"kind\":\"%s\"", spellings[kind]);
        CHECK(written > 0 && (size_t)written < sizeof(expected));
        CHECK(strstr(output, expected) != NULL);
    }
    CHECK(compilation->contracts.loop_obligation_count == 4);
    CHECK(strstr(output, "\"loopObligations\"") == NULL);
    CHECK(strstr(output, "\"constructor\":\"tuple\"") != NULL);
    CHECK(strstr(output, "\"tupleProjections\":[") != NULL);
    CHECK(strstr(output, "\"patterns\":[{\"id\":\"pattern:") != NULL);
    CHECK(strstr(output, "\"matchArms\":[{\"id\":\"match-arm:") != NULL);
    CHECK(strstr(output, "\"tupleOrdinal\":0") != NULL);
    CHECK(strstr(output, "\"field\":\"field:") != NULL);
    CHECK(strstr(output, "\"variants\":[{\"id\":\"variant:") != NULL);
    CHECK(strstr(output, "\"fields\":[{\"id\":\"field:") != NULL);
    fclose(stream);
}

static void free_fixture(TestCompilation *compilation) {
    bone_contract_table_free(&compilation->contracts);
    bone_effect_table_free(&compilation->effects);
    bone_type_table_free(&compilation->types);
    bone_hir_module_free(&compilation->hir);
    bone_syntax_tree_free(&compilation->package.syntax);
    bone_diagnostics_free(&compilation->diagnostics);
    bone_tokens_free(&compilation->tokens);
    bone_source_free(&compilation->package.source);
}

static bool render(TestCompilation *compilation, long *length) {
    FILE *stream = tmpfile();
    if (stream == NULL) return false;
    bool rendered = bone_inspection_render(stream, &compilation->package,
        &compilation->hir, &compilation->types, &compilation->effects,
        &compilation->contracts, &compilation->diagnostics);
    *length = ftell(stream);
    fclose(stream);
    return rendered;
}

static void test_windows_basename(TestCompilation *compilation) {
    compilation->package.path = "C:\\root\\fixture.bone";
    compilation->package.source.path = "C:\\root\\fixture.bone";
    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    if (stream != NULL) {
        CHECK(bone_inspection_render(stream, &compilation->package,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics));
        rewind(stream);
        char output[4096];
        size_t length = fread(output, 1, sizeof(output) - 1, stream);
        output[length] = '\0';
        CHECK(strstr(output, "\"path\":\"fixture.bone\"") != NULL);
        CHECK(strstr(output, "C:\\\\root") == NULL);
        fclose(stream);
    }
}

static void test_mutable_projection(TestCompilation *compilation) {
    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    if (stream != NULL) {
        CHECK(bone_inspection_render(stream, &compilation->package,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics));
        rewind(stream);
        char output[65536];
        size_t length = fread(output, 1, sizeof(output) - 1, stream);
        output[length] = '\0';
        CHECK(strstr(output, "\"mutable\":true") != NULL);
        fclose(stream);
    }
}

static void test_windows_package_path(TestCompilation *compilation) {
    BonePackageFile file = {
        .path = "C:\\root\\services\\fixture.bone",
        .source = compilation->package.source,
        .aggregate_end = compilation->package.source.length,
        .module_name = compilation->package.syntax.module_name,
    };
    compilation->package.path = "C:\\root\\";
    compilation->package.is_directory = true;
    compilation->package.files = &file;
    compilation->package.file_count = 1;
    compilation->package.file_capacity = 1;
    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    if (stream != NULL) {
        CHECK(bone_inspection_render(stream, &compilation->package,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics));
        rewind(stream);
        char output[4096];
        size_t length = fread(output, 1, sizeof(output) - 1, stream);
        output[length] = '\0';
        CHECK(strstr(output, "\"path\":\"services/fixture.bone\"") != NULL);
        CHECK(strchr(output, '\\') == NULL);
        fclose(stream);
    }
    compilation->package.is_directory = false;
    compilation->package.files = NULL;
    compilation->package.file_count = 0;
    compilation->package.file_capacity = 0;
}

int main(void) {
    TestCompilation compilation;
    CHECK(compile_fixture(&compilation));
    if (failures == 0) {
        long length = 0;
        CHECK(render(&compilation, &length));
        CHECK(length > 0);
        test_expression_kind_spellings(&compilation);
        test_mutable_projection(&compilation);
        test_windows_basename(&compilation);
        test_windows_package_path(&compilation);
    }
    free_fixture(&compilation);
    return failures == 0 ? 0 : 1;
}
