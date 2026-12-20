#include "bone/diagnostic.h"
#include "bone/effectcheck.h"
#include "bone/hir.h"
#include "bone/lexer.h"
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
} TestCompilation;

static void reset_hir_diagnostics(TestCompilation *compilation);

static bool compile_source(TestCompilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    bone_tokens_init(&compilation->tokens);
    bone_diagnostics_init(&compilation->diagnostics);
    bone_syntax_tree_init(&compilation->syntax);
    bone_hir_module_init(&compilation->hir);
    if (!bone_source_from_text(&compilation->source, "sema.bone", text)) {
        return false;
    }
    if (!bone_lex(&compilation->source, &compilation->tokens, &compilation->diagnostics)) {
        return false;
    }
    if (!bone_parse(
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
    return bone_hir_lower(
        &compilation->source,
        &compilation->syntax,
        &compilation->hir,
        &compilation->diagnostics
    );
}

static void free_compilation(TestCompilation *compilation) {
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

static bool span_text_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static BoneSpan text_span(const BoneSource *source, const char *text) {
    const char *start = strstr(source->text, text);
    CHECK(start != NULL);
    if (start == NULL) return (BoneSpan){0};
    return (BoneSpan){
        .start = (size_t)(start - source->text),
        .end = (size_t)(start - source->text) + strlen(text),
    };
}

static bool semantic_id_equal(BoneSemanticId left, BoneSemanticId right) {
    return left.high == right.high && left.low == right.low;
}

static BoneSemanticId definition_id(const TestCompilation *compilation, const char *name) {
    for (size_t index = 0; index < compilation->hir.definition_count; ++index) {
        if (span_text_equal(
            &compilation->source, compilation->hir.definitions[index].name, name
        )) return compilation->hir.definitions[index].semantic_id;
    }
    CHECK(false);
    return (BoneSemanticId){0};
}

static void test_bounded_statement_resolution(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module bounded_resolution\n"
        "function update() -> Int64 { var pending: Int64 = 0\npending = 1\n"
        "let fixed = pending\nreturn fixed + fixed * fixed }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.hir.local_count == 2);
    if (compilation.hir.local_count == 2) {
        CHECK(compilation.hir.locals[0].mutable);
        CHECK(!compilation.hir.locals[1].mutable);
    }
    size_t fixed_uses = 0;
    for (BoneExprId expression = 0; expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.syntax.expressions[expression].kind == BONE_EXPR_PATH
            && span_text_equal(&compilation.source,
                compilation.syntax.expressions[expression].as.name, "fixed")) {
            CHECK(compilation.hir.resolutions[expression].kind == BONE_RESOLUTION_LOCAL);
            ++fixed_uses;
        }
    }
    CHECK(fixed_uses == 3);
    free_compilation(&compilation);
}

static void test_loop_resolution_and_validation(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module loop_resolution\n"
        "function run(flag: Bool) -> () { let outer = 1\nwhile flag "
        "invariant { flag, outer == 1 } decreases { outer } "
        "{ loop { break }\ncontinue } }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    size_t exits = 0;
    BoneStatementId loop = BONE_AST_NONE;
    for (BoneStatementId statement = 0;
        statement < compilation.syntax.statement_count;
        ++statement) {
        BoneStatementKind kind = compilation.syntax.statements[statement].kind;
        if (kind == BONE_STATEMENT_BREAK || kind == BONE_STATEMENT_CONTINUE) ++exits;
        if (kind == BONE_STATEMENT_LOOP) loop = statement;
    }
    CHECK(exits == 2);
    CHECK(compilation.syntax.loop_invariant_count == 2);
    CHECK(loop != BONE_AST_NONE);
    free_compilation(&compilation);
}

static void test_successful_resolution(void) {
    static const char text[] =
        "module resolution\n"
        "record Pair { left: Int64, right: Int64, }\n"
        "function make(a: Int64 /* input */, b: Int64) -> Pair {\n"
        "    let sum = a + b\n"
        "    return Pair { left = sum, right = b, }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.hir.definition_count == 2);
    CHECK(compilation.syntax.parameter_count == 2);
    CHECK(compilation.hir.local_count == 3);
    CHECK(span_text_equal(
        &compilation.source,
        compilation.syntax.parameters[0].type,
        "Int64"
    ));

    size_t resolved_paths = 0;
    bool pair_resolved = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind != BONE_EXPR_PATH) {
            continue;
        }
        ++resolved_paths;
        BoneResolution resolution = compilation.hir.resolutions[index];
        CHECK(resolution.kind == BONE_RESOLUTION_LOCAL
            || resolution.kind == BONE_RESOLUTION_DEFINITION);
        if (span_text_equal(&compilation.source, expression->as.name, "Pair")) {
            CHECK(resolution.kind == BONE_RESOLUTION_DEFINITION);
            CHECK(resolution.target == 0);
            pair_resolved = true;
        }
    }
    CHECK(resolved_paths == 5);
    CHECK(pair_resolved);
    free_compilation(&compilation);
}

static void test_unresolved_name(void) {
    static const char text[] =
        "module unresolved\n"
        "function bad() -> Int64 { return missing }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);
}

static void test_duplicate_declaration(void) {
    static const char text[] =
        "module duplicate\n"
        "record Value {}\n"
        "record Value {}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-001"));
    free_compilation(&compilation);
}

static void test_stable_semantic_identity(void) {
    static const char first[] =
        "module original.location\n"
        "@stable(\"example.User.v1\") public record User {}\n"
        "public record Other {}\n"
        "function consume(value: User) -> User { return User {} }\n";
    static const char second[] =
        "module moved.location\n"
        "public record Other {}\n"
        "@stable(\"example.User.v1\") public record RenamedUser {}\n"
        "function consume(value: RenamedUser) -> RenamedUser { return RenamedUser {} }\n";
    TestCompilation left;
    TestCompilation right;
    CHECK(compile_source(&left, first));
    CHECK(compile_source(&right, second));
    CHECK(!bone_diagnostics_has_errors(&left.diagnostics));
    CHECK(!bone_diagnostics_has_errors(&right.diagnostics));
    BoneSemanticId user = definition_id(&left, "User");
    CHECK(semantic_id_equal(user, definition_id(&right, "RenamedUser")));
    CHECK(!semantic_id_equal(
        definition_id(&left, "Other"), definition_id(&right, "Other")
    ));
    size_t user_references = 0;
    for (size_t index = 0; index < left.hir.semantic_reference_count; ++index) {
        const BoneSemanticReference *reference = &left.hir.semantic_references[index];
        if (semantic_id_equal(reference->target_id, user)) ++user_references;
        CHECK(reference->target < left.hir.definition_count);
        CHECK(semantic_id_equal(
            reference->target_id,
            left.hir.definitions[reference->target].semantic_id
        ));
    }
    CHECK(user_references == 4);
    free_compilation(&right);
    free_compilation(&left);

    static const char ordered[] =
        "module deterministic\n"
        "public record First {}\n"
        "public record Second {}\n";
    static const char reordered[] =
        "module deterministic\n"
        "public record Second {}\n"
        "public record First {}\n";
    CHECK(compile_source(&left, ordered));
    CHECK(compile_source(&right, reordered));
    CHECK(semantic_id_equal(
        definition_id(&left, "First"), definition_id(&right, "First")
    ));
    CHECK(semantic_id_equal(
        definition_id(&left, "Second"), definition_id(&right, "Second")
    ));
    free_compilation(&right);
    free_compilation(&left);

    static const char collisions[] =
        "module identity_errors\n"
        "@stable(\"duplicate\") public record First {}\n"
        "@stable(\"duplicate\") public record Second {}\n"
        "@stable(\"bad key\") public record Invalid {}\n"
        "@stable(\"private\") record Private {}\n";
    TestCompilation invalid;
    CHECK(compile_source(&invalid, collisions));
    CHECK(has_diagnostic(&invalid, "BONE-IDENTITY-001"));
    CHECK(has_diagnostic(&invalid, "BONE-IDENTITY-002"));
    CHECK(has_diagnostic(&invalid, "BONE-IDENTITY-003"));
    free_compilation(&invalid);

}

static void test_generic_type_namespace(void) {
    static const char text[] =
        "module generic_namespace\n"
        "record Box<T> { value: T, }\n"
        "enum Pair<T, U> { pair(first: T, second: U), }\n"
        "function project<T>(box: Box<T>) -> T { return box.value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.hir.type_resolution_count == compilation.syntax.type_count);
    size_t parameter_resolutions = 0;
    size_t definition_resolutions = 0;
    for (size_t index = 0; index < compilation.hir.type_resolution_count; ++index) {
        BoneTypeResolution resolution = compilation.hir.type_resolutions[index];
        parameter_resolutions += resolution.kind == BONE_TYPE_RESOLUTION_PARAMETER ? 1 : 0;
        definition_resolutions += resolution.kind == BONE_TYPE_RESOLUTION_DEFINITION ? 1 : 0;
        if (resolution.kind == BONE_TYPE_RESOLUTION_PARAMETER) {
            CHECK(compilation.syntax.type_parameters[resolution.target].owner_item
                == compilation.syntax.types[index].owner_item);
        }
    }
    CHECK(parameter_resolutions == 5);
    CHECK(definition_resolutions == 1);
    free_compilation(&compilation);
}

static void test_type_declaration_hir(void) {
    static const char text[] =
        "module type_hir\n"
        "public type UserId = distinct Int64\n"
        "type Positive = refined Int64 where self > 0\n"
        "type Negative = refined Int64 where self < 0\n"
        "function consume(value: UserId) -> Int64 { return self }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    size_t refinement_self_count = 0;
    bool outside_self_unresolved = false;
    bool declared_type_resolved = false;
    for (BoneExprId expression = 0;
        expression < compilation.syntax.expression_count;
        ++expression) {
        if (compilation.syntax.expressions[expression].kind != BONE_EXPR_PATH
            || !span_text_equal(
                &compilation.source,
                compilation.syntax.expressions[expression].as.name,
                "self"
            )) continue;
        BoneResolution resolution = compilation.hir.resolutions[expression];
        if (resolution.kind == BONE_RESOLUTION_REFINEMENT_SELF) {
            CHECK(resolution.target == 1 || resolution.target == 2);
            CHECK(compilation.hir.expression_owners[expression] == resolution.target);
            ++refinement_self_count;
        } else {
            CHECK(resolution.kind == BONE_RESOLUTION_ERROR);
            outside_self_unresolved = true;
        }
    }
    for (BoneTypeId type = 0; type < compilation.syntax.type_count; ++type) {
        if (span_text_equal(&compilation.source, compilation.syntax.types[type].name,
                "UserId")) {
            CHECK(compilation.hir.type_resolutions[type].kind
                == BONE_TYPE_RESOLUTION_DEFINITION);
            CHECK(compilation.hir.type_resolutions[type].target == 0);
            declared_type_resolved = true;
        }
    }
    CHECK(refinement_self_count == 2);
    CHECK(outside_self_unresolved);
    CHECK(declared_type_resolved);
    free_compilation(&compilation);
}

static void test_imported_public_type_resolution(void) {
    static const char text[] =
        "module consumer\n"
        "use types.Identifier\n"
        "public type Identifier = distinct Int64\n"
        "function consume(value: Identifier) -> Int64 { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneSpan import_path = bone_import_span(compilation.syntax.imports[0]);
    BoneHirFileScope scopes[] = {
        {
            .module_name = (BoneSpan){import_path.start, import_path.start + 5},
            .item_start = 0,
            .item_count = 1,
        },
        {
            .module_name = text_span(&compilation.source, "consumer"),
            .import_start = 0,
            .import_count = 1,
            .item_start = 1,
            .item_count = 1,
        },
    };
    reset_hir_diagnostics(&compilation);
    CHECK(bone_hir_lower_scoped(&compilation.source, &compilation.syntax,
        scopes, 2, &compilation.hir, &compilation.diagnostics));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    bool imported = false;
    for (BoneTypeId type = 0; type < compilation.syntax.type_count; ++type) {
        if (compilation.syntax.types[type].owner_item == 1
            && span_text_equal(&compilation.source,
                compilation.syntax.types[type].name, "Identifier")) {
            CHECK(compilation.hir.type_resolutions[type].kind
                == BONE_TYPE_RESOLUTION_DEFINITION);
            CHECK(compilation.hir.type_resolutions[type].target == 0);
            imported = true;
        }
    }
    CHECK(imported);
    free_compilation(&compilation);
}

static void test_effect_row_resolution_identity(void) {
    static const char text[] =
        "module row_resolution\n"
        "function apply<effects E>(callback: function() -> Int64 effects E) -> Int64\n"
        "effects { E } { return callback() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.syntax.effect_parameter_count == 1);
    size_t row_references = 0;
    for (BoneEffectId effect = 0; effect < compilation.hir.effect_resolution_count; ++effect) {
        BoneEffectResolution resolution = compilation.hir.effect_resolutions[effect];
        if (resolution.kind == BONE_EFFECT_RESOLUTION_PARAMETER) {
            CHECK(resolution.target == 0);
            ++row_references;
        }
    }
    for (BoneTypeId type = 0; type < compilation.hir.type_effect_resolution_count; ++type) {
        BoneEffectResolution resolution = compilation.hir.type_effect_resolutions[type];
        if (resolution.kind == BONE_EFFECT_RESOLUTION_PARAMETER) {
            CHECK(resolution.target == 0);
            ++row_references;
        }
    }
    CHECK(row_references == 2);
    free_compilation(&compilation);

    static const char duplicate[] =
        "module duplicate_row\n"
        "function bad<E, effects E>(callback: function() -> Int64 effects E) -> Int64\n"
        "effects { E } { return callback() }\n";
    CHECK(compile_source(&compilation, duplicate));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-005"));
    free_compilation(&compilation);

    static const char isolated[] =
        "module isolated_rows\n"
        "function first<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { E } { return callback() }\n"
        "function second<effects E>(callback: function() -> Int64 effects E) -> Int64 effects { E } { return callback() }\n";
    CHECK(compile_source(&compilation, isolated));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.syntax.effect_parameter_count == 2);
    for (BoneTypeId type = 0; type < compilation.syntax.type_count; ++type) {
        if (!compilation.syntax.types[type].has_effect_tail) continue;
        BoneEffectResolution resolution
            = compilation.hir.type_effect_resolutions[type];
        CHECK(resolution.kind == BONE_EFFECT_RESOLUTION_PARAMETER);
        CHECK(compilation.syntax.effect_parameters[resolution.target].owner_item
            == compilation.syntax.types[type].owner_item);
    }
    free_compilation(&compilation);

    static const char out_of_scope[] =
        "module out_of_scope_row\n"
        "function bad(callback: function() -> Int64 effects E) -> Int64 effects { pure } { return 1 }\n";
    CHECK(compile_source(&compilation, out_of_scope));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-006"));
    free_compilation(&compilation);
}

static void test_duplicate_generic_parameters(void) {
    static const char duplicate[] =
        "module duplicate_generic\nrecord Box<T, T> { value: T, }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, duplicate));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-005"));
    free_compilation(&compilation);
}

static void test_scope_rules(void) {
    static const char text[] =
        "module scopes\n"
        "function bad(value: Int64) -> Int64 {\n"
        "    let repeated = value\n"
        "    let repeated = value\n"
        "    if true { let hidden = value\nhidden } else { 0 }\n"
        "    return hidden\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-003"));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);
}

static void test_semantic_depth_limit(void) {
    char text[32768];
    size_t used = (size_t)snprintf(
        text,
        sizeof(text),
        "module deep\nfunction sum(value: Int64) -> Int64 { return value"
    );
    for (size_t index = 0; index < 600; ++index) {
        used += (size_t)snprintf(text + used, sizeof(text) - used, "+value");
    }
    snprintf(text + used, sizeof(text) - used, " }\n");

    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-004"));
    free_compilation(&compilation);
}

static void test_tuple_resolution_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_source(&compilation,
        "module tuple_resolution\n"
        "function pair(left: Int64, right: Bool) -> (Int64, Bool) { "
        "let nested = ((left, right,), ((), left))\nreturn nested.0 }\n"));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneExprId tuple = BONE_AST_NONE;
    size_t local_paths = 0;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind == BONE_EXPR_TUPLE && tuple == BONE_AST_NONE) tuple = index;
        if (expression->kind == BONE_EXPR_PATH
            && (span_text_equal(&compilation.source, expression->as.name, "left")
                || span_text_equal(&compilation.source, expression->as.name, "right"))) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_LOCAL);
            CHECK(compilation.hir.expression_owners[index] != BONE_AST_NONE);
            ++local_paths;
        }
    }
    CHECK(local_paths == 3);
    CHECK(tuple < compilation.syntax.expression_count);
    free_compilation(&compilation);
}

static void test_recursive_pattern_resolution(void) {
    static const char text[] =
        "module pattern_resolution\n"
        "function choose(value: Int64, ready: Bool) -> Int64 { return match value { "
        "some((left, Pair { first, second = some(inner) }, _)) "
        "if ready && left == inner => first, _ => 0 } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    const char *expected[] = {"value", "ready", "left", "first", "inner"};
    CHECK(compilation.hir.local_count == 5);
    for (size_t index = 0; index < compilation.hir.local_count && index < 5; ++index) {
        CHECK(span_text_equal(&compilation.source,
            compilation.hir.locals[index].name, expected[index]));
        if (index >= 2) {
            CHECK(compilation.hir.locals[index].kind == BONE_LOCAL_PATTERN);
            CHECK(compilation.hir.locals[index].syntax_id
                < compilation.syntax.pattern_count);
            CHECK(compilation.syntax.patterns[
                compilation.hir.locals[index].syntax_id].kind == BONE_PATTERN_BINDING);
        }
    }
    size_t resolved_pattern_uses = 0;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind == BONE_EXPR_PATH
            && (span_text_equal(&compilation.source, expression->as.name, "left")
                || span_text_equal(&compilation.source, expression->as.name, "inner")
                || span_text_equal(&compilation.source, expression->as.name, "first"))) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_LOCAL);
            ++resolved_pattern_uses;
        }
    }
    CHECK(resolved_pattern_uses == 3);
    free_compilation(&compilation);

    static const char duplicate[] =
        "module duplicate_pattern\n"
        "function choose(value: Int64) -> Int64 { return match value { "
        "some((item, Pair { first = item })) => item } }\n";
    CHECK(compile_source(&compilation, duplicate));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-003"));
    free_compilation(&compilation);
}

static void test_failure_statement_resolution(void) {
    static const char text[] =
        "module failure_resolution\n"
        "function guard(flag: Bool, message: Text) -> () { "
        "panic message\nunreachable\n"
        "require flag else { panic message } }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneStatementId unreachable = BONE_AST_NONE;
    BoneStatementId require = BONE_AST_NONE;
    size_t resolved_payload_paths = 0;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind == BONE_EXPR_PATH
            && (span_text_equal(&compilation.source, expression->as.name, "flag")
                || span_text_equal(&compilation.source,
                    expression->as.name, "message"))) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_LOCAL);
            CHECK(compilation.hir.expression_owners[index] != BONE_AST_NONE);
            ++resolved_payload_paths;
        }
    }
    for (size_t index = 0; index < compilation.syntax.statement_count; ++index) {
        if (compilation.syntax.statements[index].kind == BONE_STATEMENT_UNREACHABLE) {
            unreachable = index;
        } else if (compilation.syntax.statements[index].kind == BONE_STATEMENT_REQUIRE) {
            require = index;
        }
    }
    CHECK(resolved_payload_paths == 3);
    CHECK(unreachable < compilation.syntax.statement_count);
    CHECK(require < compilation.syntax.statement_count);
    free_compilation(&compilation);
}

static void test_scoped_package_resolution(void) {
    static const char text[] =
        "module alpha\n"
        "use beta.External\n"
        "public function External() -> Int64 { return 1 }\n"
        "function call() -> Int64 { return External() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.syntax.item_count == 2);
    CHECK(compilation.syntax.import_count == 1);

    BoneSpan import_path = bone_import_span(compilation.syntax.imports[0]);
    BoneHirFileScope scopes[] = {
        {
            .module_name = (BoneSpan){import_path.start, import_path.start + 4},
            .import_start = 0,
            .import_count = 0,
            .item_start = 0,
            .item_count = 1,
        },
        {
            .module_name = text_span(&compilation.source, "alpha"),
            .import_start = 0,
            .import_count = 1,
            .item_start = 1,
            .item_count = 1,
        },
    };
    reset_hir_diagnostics(&compilation);
    CHECK(bone_hir_lower_scoped(
        &compilation.source, &compilation.syntax, scopes, 2,
        &compilation.hir, &compilation.diagnostics
    ));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.hir.file_scope_count == 2);
    CHECK(compilation.hir.item_files[0] == 0);
    CHECK(compilation.hir.item_files[1] == 1);
    bool imported = false;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        if (compilation.syntax.expressions[index].kind == BONE_EXPR_PATH
            && span_text_equal(
                &compilation.source,
                compilation.syntax.expressions[index].as.name,
                "External"
            ) && compilation.hir.resolutions[index].kind
                == BONE_RESOLUTION_DEFINITION) {
            CHECK(compilation.hir.resolutions[index].target == 0);
            imported = true;
        }
    }
    CHECK(imported);

    free_compilation(&compilation);
}

static void test_scoped_import_requires_exact_module(void) {
    static const char text[] =
        "module consumer\n"
        "use alpha.beta.Missing\n"
        "public function Present() -> Int64 { return 1 }\n"
        "function call() -> Int64 { return 1 }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    BoneSpan path = bone_import_span(compilation.syntax.imports[0]);
    BoneHirFileScope scopes[] = {
        {
            .module_name = (BoneSpan){path.start, path.start + 5},
            .item_start = 0,
            .item_count = 1,
        },
        {
            .module_name = text_span(&compilation.source, "consumer"),
            .import_start = 0,
            .import_count = 1,
            .item_start = 1,
            .item_count = 1,
        },
    };
    reset_hir_diagnostics(&compilation);
    CHECK(bone_hir_lower_scoped(
        &compilation.source, &compilation.syntax, scopes, 2,
        &compilation.hir, &compilation.diagnostics
    ));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-008"));
    CHECK(!has_diagnostic(&compilation, "BONE-RESOLVE-009"));
    free_compilation(&compilation);
}

static void test_scoped_builtin_type_precedence(void) {
    static const char text[] =
        "module consumer\n"
        "use types.Text\n"
        "public record Text {}\n"
        "record Int64 {}\n"
        "function builtin(value: Text) -> Int64 { return 1 }\n";
    TestCompilation compilation;
    /* Int64, Bool and Text name the primitive types; declaring a type of
       one of these names is BONE-RESOLVE-001, and a type position still
       means the primitive type. */
    compile_source(&compilation, text);
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-001"));
    BoneSpan path = bone_import_span(compilation.syntax.imports[0]);
    BoneHirFileScope scopes[] = {
        {
            .module_name = (BoneSpan){path.start, path.start + 5},
            .item_start = 0,
            .item_count = 1,
        },
        {
            .module_name = text_span(&compilation.source, "consumer"),
            .import_start = 0,
            .import_count = 1,
            .item_start = 1,
            .item_count = 2,
        },
    };
    reset_hir_diagnostics(&compilation);
    bone_hir_lower_scoped(
        &compilation.source, &compilation.syntax, scopes, 2,
        &compilation.hir, &compilation.diagnostics
    );
    size_t declared = 0;
    for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
        declared += strcmp(compilation.diagnostics.items[index].code, "BONE-RESOLVE-001") == 0;
    }
    CHECK(declared == 2);
    for (size_t type = 0; type < compilation.syntax.type_count; ++type) {
        BoneSpan name = compilation.syntax.types[type].name;
        if (span_text_equal(&compilation.source, name, "Text")) {
            CHECK(compilation.hir.type_resolutions[type].kind
                == BONE_TYPE_RESOLUTION_BUILTIN);
            CHECK(compilation.hir.type_resolutions[type].target
                == BONE_TYPE_BUILTIN_TEXT);
        } else if (span_text_equal(&compilation.source, name, "Int64")) {
            CHECK(compilation.hir.type_resolutions[type].kind
                == BONE_TYPE_RESOLUTION_BUILTIN);
            CHECK(compilation.hir.type_resolutions[type].target
                == BONE_TYPE_BUILTIN_INT64);
        }
    }
    free_compilation(&compilation);
}

static void test_derived_capability_resolution(void) {
    static const char text[] =
        "module derived_resolution\n"
        "capability Root {}\n"
        "capability Wrapper from source: capability Root {\n"
        "    function invalid() -> capability Root effects { pure } { return Self }\n"
        "}\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    free_compilation(&compilation);

}

static void reset_hir_diagnostics(TestCompilation *compilation) {
    bone_hir_module_free(&compilation->hir);
    bone_hir_module_init(&compilation->hir);
    bone_diagnostics_free(&compilation->diagnostics);
    bone_diagnostics_init(&compilation->diagnostics);
}

static void test_contract_resolution_and_cycles(void) {
    static const char text[] =
        "module contract_resolution\n"
        "function same(value: Int64) -> Bool effects { pure } { return value == value }\n"
        "function sample(value: Int64) -> Int64\n"
        "requires { same(value) }\n"
        "ensures { result == old(value) }\n"
        "{ return value }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.syntax.contract_clause_count == 2);
    CHECK(compilation.syntax.contract_condition_count == 2);
    BoneExprId old_expression = BONE_AST_NONE;
    for (size_t index = 0; index < compilation.syntax.expression_count; ++index) {
        const BoneExpr *expression = &compilation.syntax.expressions[index];
        if (expression->kind == BONE_EXPR_OLD) {
            old_expression = index;
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_NOT_APPLICABLE);
        } else if (expression->kind == BONE_EXPR_RESULT) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_NOT_APPLICABLE);
        } else if (expression->kind == BONE_EXPR_PATH
            && span_text_equal(&compilation.source, expression->as.name, "same")) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_DEFINITION);
            CHECK(compilation.hir.resolutions[index].target == 0);
        } else if (expression->kind == BONE_EXPR_PATH
            && span_text_equal(&compilation.source, expression->as.name, "value")) {
            CHECK(compilation.hir.resolutions[index].kind == BONE_RESOLUTION_LOCAL);
        }
    }
    CHECK(!has_diagnostic(&compilation, "BONE-RESOLVE-002"));
    CHECK(old_expression != BONE_AST_NONE);

    free_compilation(&compilation);
}

static void test_trait_resolution(void) {
    static const char text[] =
        "module traits\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"ok\" } }\n"
        "function render<T: Show>(value: T) -> Text effects { pure } { return value.show() }\n";
    TestCompilation compilation;
    CHECK(compile_source(&compilation, text));
    CHECK(!bone_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(compilation.hir.trait_resolutions[1].kind == BONE_RESOLUTION_DEFINITION);
    CHECK(compilation.hir.trait_resolutions[1].target == 0);
    CHECK(compilation.hir.bound_resolutions[0].target == 0);
    free_compilation(&compilation);
}

int main(void) {
    test_bounded_statement_resolution();
    test_loop_resolution_and_validation();
    test_successful_resolution();
    test_unresolved_name();
    test_duplicate_declaration();
    test_stable_semantic_identity();
    test_generic_type_namespace();
    test_type_declaration_hir();
    test_imported_public_type_resolution();
    test_effect_row_resolution_identity();
    test_duplicate_generic_parameters();
    test_scope_rules();
    test_semantic_depth_limit();
    test_tuple_resolution_and_ownership();
    test_recursive_pattern_resolution();
    test_failure_statement_resolution();
    test_scoped_package_resolution();
    test_scoped_import_requires_exact_module();
    test_scoped_builtin_type_precedence();
    test_derived_capability_resolution();
    test_contract_resolution_and_cycles();
    test_trait_resolution();
    if (failures != 0) {
        fprintf(stderr, "%d semantic test failure(s)\n", failures);
        return 1;
    }
    puts("semantic tests passed");
    return 0;
}
