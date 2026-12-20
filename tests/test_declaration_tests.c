#include "bone/contract.h"
#include "bone/effectcheck.h"
#include "bone/hir.h"
#include "bone/interpreter.h"
#include "bone/ir.h"
#include "bone/lexer.h"
#include "bone/parser.h"
#include "bone/typecheck.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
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
    BoneIr ir;
} Compilation;

static void compilation_init(Compilation *compilation) {
    memset(compilation, 0, sizeof(*compilation));
    bone_tokens_init(&compilation->tokens);
    bone_diagnostics_init(&compilation->diagnostics);
    bone_syntax_tree_init(&compilation->syntax);
    bone_hir_module_init(&compilation->hir);
    bone_type_table_init(&compilation->types);
    bone_effect_table_init(&compilation->effects);
    bone_contract_table_init(&compilation->contracts);
    bone_ir_init(&compilation->ir);
}

static bool compile(Compilation *compilation, const char *text) {
    compilation_init(compilation);
    return bone_source_from_text(&compilation->source, "test.bone", text)
        && bone_lex(&compilation->source, &compilation->tokens,
            &compilation->diagnostics)
        && bone_parse(&compilation->source, &compilation->tokens,
            &compilation->syntax, &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics)
        && bone_hir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics)
        && bone_type_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics)
        && bone_effect_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->diagnostics)
        && !bone_diagnostics_has_errors(&compilation->diagnostics)
        && bone_contract_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics)
        && bone_ir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->ir, &compilation->diagnostics);
}

static void frontend_free(Compilation *compilation) {
    bone_contract_table_free(&compilation->contracts);
    bone_effect_table_free(&compilation->effects);
    bone_type_table_free(&compilation->types);
    bone_hir_module_free(&compilation->hir);
    bone_syntax_tree_free(&compilation->syntax);
    bone_tokens_free(&compilation->tokens);
    bone_source_free(&compilation->source);
    bone_diagnostics_free(&compilation->diagnostics);
}

static void compilation_free(Compilation *compilation) {
    bone_ir_free(&compilation->ir);
    frontend_free(compilation);
}

static void test_pipeline_and_entry(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module tests\n"
        "private function helper() -> Bool { true }\n"
        "test \"decoded\\nlabel\" { helper() }\n"));
    CHECK(compilation.syntax.item_count == 2);
    CHECK(compilation.syntax.items[1].kind == BONE_ITEM_TEST);
    CHECK(compilation.types.definitions[1].kind == BONE_TYPE_BOOL);
    CHECK(compilation.effects.functions[1].inferred);
    CHECK(compilation.contracts.obligation_count == 0);
    CHECK(compilation.ir.definitions[1].kind == BONE_IR_DEFINITION_TEST);
    CHECK(compilation.ir.callables[
        compilation.ir.definitions[1].callable].kind == BONE_IR_CALLABLE_TEST);
    CHECK(strcmp(compilation.ir.definitions[1].name, "decoded\nlabel") == 0);

    BoneIr ir = compilation.ir;
    bone_ir_init(&compilation.ir);
    frontend_free(&compilation);
    BoneInterpreterRequest request = {
        .ir = &ir,
        .callable = ir.definitions[1].callable,
        .definition = BONE_IR_NONE,
        .test_entry = true,
    };
    BoneInterpreterResult result;
    CHECK(bone_interpret(&request, &result));
    CHECK(result.value.kind == BONE_INTERPRETER_VALUE_BOOL);
    CHECK(result.value.as.boolean);
    bone_interpreter_result_free(&result);
    request.test_entry = false;
    CHECK(!bone_interpret(&request, &result));
    CHECK(result.diagnostic.code == BONE_INTERPRETER_INVALID_REQUEST);
    bone_interpreter_result_free(&result);

    request.callable = BONE_IR_NONE;
    request.definition = 1;
    request.test_entry = true;
    CHECK(bone_interpret(&request, &result));
    bone_interpreter_result_free(&result);
    request.definition = 0;
    CHECK(!bone_interpret(&request, &result));
    CHECK(result.diagnostic.code == BONE_INTERPRETER_INVALID_REQUEST);
    bone_interpreter_result_free(&result);
    request.test_entry = false;
    CHECK(bone_interpret(&request, &result));
    bone_interpreter_result_free(&result);
    request.definition = 1;
    CHECK(!bone_interpret(&request, &result));
    CHECK(result.diagnostic.code == BONE_INTERPRETER_INVALID_REQUEST);
    bone_interpreter_result_free(&result);

    bone_ir_free(&ir);
}

static void test_ordinary_function_value(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module function_value\n"
        "private function identity(value: Int64) -> Int64 { return value }\n"
        "private function apply(callback: function(Int64) -> Int64 effects { pure }) "
        "-> Int64 { return callback(1) }\n"
        "test \"ordinary function value\" apply(identity) == 1\n"));
    bool found = false;
    for (size_t expression = 0; expression < compilation.ir.expression_count;
        ++expression) {
        const BoneIrExpression *entry = &compilation.ir.expressions[expression];
        if (entry->kind != BONE_IR_EXPR_DEFINITION) continue;
        BoneIrDefinitionId definition = entry->as.definition;
        if (definition < compilation.ir.definition_count
            && strcmp(compilation.ir.definitions[definition].name, "identity") == 0) {
            found = true;
            CHECK(compilation.ir.definitions[definition].kind
                == BONE_IR_DEFINITION_FUNCTION);
            CHECK(entry->type < compilation.ir.type_count);
            CHECK(compilation.ir.types[entry->type].kind == BONE_IR_TYPE_FUNCTION);
        }
    }
    CHECK(found);
    compilation_free(&compilation);
}

static void test_non_addressable_and_duplicates(void) {
    Compilation compilation;
    compilation_init(&compilation);
    const char *text =
        "module tests\n"
        "test \"same\" true\n"
        "test \"same\" true\n"
        "private function bad() -> Bool { same() }\n";
    CHECK(bone_source_from_text(&compilation.source, "duplicate.bone", text));
    CHECK(bone_lex(&compilation.source, &compilation.tokens, &compilation.diagnostics));
    CHECK(bone_parse(&compilation.source, &compilation.tokens,
        &compilation.syntax, &compilation.diagnostics));
    CHECK(bone_hir_lower(&compilation.source, &compilation.syntax,
        &compilation.hir, &compilation.diagnostics));
    bool duplicate = false;
    bool unresolved = false;
    for (size_t index = 0; index < compilation.diagnostics.count; ++index) {
        duplicate = duplicate
            || strcmp(compilation.diagnostics.items[index].code, "BONE-RESOLVE-001") == 0;
        unresolved = unresolved
            || strcmp(compilation.diagnostics.items[index].code, "BONE-RESOLVE-002") == 0;
    }
    CHECK(duplicate);
    CHECK(unresolved);
    compilation_free(&compilation);
}

static void test_parser_recovery_and_restrictions(void) {
    Compilation compilation;
    compilation_init(&compilation);
    const char *text =
        "module tests\n"
        "public test \"modified\" true\n"
        "test 12\n"
        "test \"recovered\" true\n";
    CHECK(bone_source_from_text(&compilation.source, "recovery.bone", text));
    CHECK(bone_lex(&compilation.source, &compilation.tokens, &compilation.diagnostics));
    CHECK(bone_parse(&compilation.source, &compilation.tokens,
        &compilation.syntax, &compilation.diagnostics));
    /* A declaration with a syntax error is dropped; the parse resumes at the
       next line where a declaration may begin. */
    CHECK(compilation.syntax.item_count == 1);
    CHECK(compilation.syntax.items[0].kind == BONE_ITEM_TEST);
    CHECK(bone_diagnostics_has_errors(&compilation.diagnostics));
    compilation_free(&compilation);
}

int main(void) {
    test_pipeline_and_entry();
    test_ordinary_function_value();
    test_non_addressable_and_duplicates();
    test_parser_recovery_and_restrictions();
    return failures == 0 ? 0 : 1;
}
