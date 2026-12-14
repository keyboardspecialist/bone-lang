#include "sol/ir.h"
#include "sol/lexer.h"
#include "sol/package.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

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
    SolIr ir;
} TestCompilation;

/* The low-level front-end entry points see no standard prelude, so a test
   source that uses Option gets the prelude's declaration of it appended. */
static bool test_source_from_text(SolSource *source, const char *path, const char *text) {
    static const char option[] = "\nenum Option<T> { none, some(value: T) }\n";
    if (strstr(text, "Option") == NULL || strstr(text, "enum Option") != NULL) {
        return sol_source_from_text(source, path, text);
    }
    size_t length = strlen(text);
    char *combined = malloc(length + sizeof(option));
    if (combined == NULL) return false;
    memcpy(combined, text, length);
    memcpy(combined + length, option, sizeof(option));
    bool loaded = sol_source_from_text(source, path, combined);
    free(combined);
    return loaded;
}

static bool frontend(TestCompilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    sol_tokens_init(&compilation->tokens);
    sol_diagnostics_init(&compilation->diagnostics);
    sol_syntax_tree_init(&compilation->syntax);
    sol_hir_module_init(&compilation->hir);
    sol_type_table_init(&compilation->types);
    sol_effect_table_init(&compilation->effects);
    sol_contract_table_init(&compilation->contracts);
    sol_ir_init(&compilation->ir);
    return test_source_from_text(&compilation->source, "ir.sol", text)
        && sol_lex(&compilation->source, &compilation->tokens, &compilation->diagnostics)
        && sol_parse(&compilation->source, &compilation->tokens,
            &compilation->syntax, &compilation->diagnostics)
        && !sol_diagnostics_has_errors(&compilation->diagnostics)
        && sol_hir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->diagnostics)
        && !sol_diagnostics_has_errors(&compilation->diagnostics)
        && sol_type_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->diagnostics)
        && !sol_diagnostics_has_errors(&compilation->diagnostics)
        && sol_effect_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types,
            &compilation->effects, &compilation->diagnostics)
        && !sol_diagnostics_has_errors(&compilation->diagnostics)
        && sol_contract_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics)
        && !sol_diagnostics_has_errors(&compilation->diagnostics);
}

static bool compile_ir(TestCompilation *compilation, const char *text) {
    return frontend(compilation, text)
        && sol_ir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->ir, &compilation->diagnostics);
}

static void free_frontend(TestCompilation *compilation) {
    sol_contract_table_free(&compilation->contracts);
    sol_effect_table_free(&compilation->effects);
    sol_type_table_free(&compilation->types);
    sol_hir_module_free(&compilation->hir);
    sol_syntax_tree_free(&compilation->syntax);
    sol_tokens_free(&compilation->tokens);
    sol_source_free(&compilation->source);
}

static void free_compilation(TestCompilation *compilation) {
    sol_ir_free(&compilation->ir);
    free_frontend(compilation);
    sol_diagnostics_free(&compilation->diagnostics);
}

static bool memory_equal(const void *left, const void *right, size_t size) {
    return size == 0 || memcmp(left, right, size) == 0;
}

static bool ir_equal(const SolIr *left, const SolIr *right) {
    if (left->source_length != right->source_length
        || !memory_equal(left->source_bytes, right->source_bytes, left->source_length)
        || left->type_count != right->type_count
        || left->type_id_count != right->type_id_count
        || left->access_count != right->access_count
        || left->definition_count != right->definition_count
        || left->callable_count != right->callable_count
        || left->member_count != right->member_count
        || left->evidence_count != right->evidence_count
        || left->local_count != right->local_count
        || left->field_count != right->field_count
        || left->variant_count != right->variant_count
        || left->expression_count != right->expression_count
        || left->place_count != right->place_count
        || left->projection_count != right->projection_count
        || left->statement_count != right->statement_count
        || left->statement_id_count != right->statement_id_count
        || left->arm_count != right->arm_count
        || left->arm_id_count != right->arm_id_count
        || left->pattern_count != right->pattern_count
        || left->pattern_child_count != right->pattern_child_count
        || left->cleanup_local_count != right->cleanup_local_count
        || left->operand_count != right->operand_count
        || left->root_count != right->root_count
        || left->effect_count != right->effect_count
        || left->obligation_count != right->obligation_count
        || left->snapshot_count != right->snapshot_count
        || left->loop_obligation_count != right->loop_obligation_count
        || left->file_count != right->file_count) return false;
    if (!memory_equal(left->types, right->types,
            left->type_count * sizeof(*left->types))
        || !memory_equal(left->type_ids, right->type_ids,
            left->type_id_count * sizeof(*left->type_ids))
        || !memory_equal(left->accesses, right->accesses,
            left->access_count * sizeof(*left->accesses))
        || !memory_equal(left->operands, right->operands,
            left->operand_count * sizeof(*left->operands))
        || !memory_equal(left->members, right->members,
            left->member_count * sizeof(*left->members))
        || !memory_equal(left->evidence, right->evidence,
            left->evidence_count * sizeof(*left->evidence))
        || !memory_equal(left->statement_ids, right->statement_ids,
            left->statement_id_count * sizeof(*left->statement_ids))
        || !memory_equal(left->arm_ids, right->arm_ids,
            left->arm_id_count * sizeof(*left->arm_ids))
        || !memory_equal(left->patterns, right->patterns,
            left->pattern_count * sizeof(*left->patterns))
        || !memory_equal(left->pattern_children, right->pattern_children,
            left->pattern_child_count * sizeof(*left->pattern_children))
        || !memory_equal(left->cleanup_locals, right->cleanup_locals,
            left->cleanup_local_count * sizeof(*left->cleanup_locals))
        || !memory_equal(left->roots, right->roots,
            left->root_count * sizeof(*left->roots))
        || !memory_equal(left->places, right->places,
            left->place_count * sizeof(*left->places))
        || !memory_equal(left->projections, right->projections,
            left->projection_count * sizeof(*left->projections))
        || !memory_equal(left->loop_obligations, right->loop_obligations,
            left->loop_obligation_count * sizeof(*left->loop_obligations))) {
        return false;
    }
    for (size_t index = 0; index < left->definition_count; ++index) {
        if (left->definitions[index].semantic_id.high
                != right->definitions[index].semantic_id.high
            || left->definitions[index].semantic_id.low
                != right->definitions[index].semantic_id.low
            || left->definitions[index].is_entrypoint
                != right->definitions[index].is_entrypoint
            || strcmp(left->definitions[index].name, right->definitions[index].name) != 0) {
            return false;
        }
    }
    for (size_t index = 0; index < left->effect_count; ++index) {
        if (strcmp(left->effects[index].name, right->effects[index].name) != 0
            || left->effects[index].authority_kind != right->effects[index].authority_kind
            || left->effects[index].authority != right->effects[index].authority) return false;
    }
    for (size_t index = 0; index < left->expression_count; ++index) {
        if (left->expressions[index].kind != right->expressions[index].kind
            || left->expressions[index].local_use
                != right->expressions[index].local_use
            || left->expressions[index].type != right->expressions[index].type
            || left->expressions[index].span.start != right->expressions[index].span.start
            || left->expressions[index].span.end != right->expressions[index].span.end
            || (left->expressions[index].kind == SOL_IR_EXPR_BLOCK
                && (left->expressions[index].as.block.statements.offset
                        != right->expressions[index].as.block.statements.offset
                    || left->expressions[index].as.block.statements.count
                        != right->expressions[index].as.block.statements.count
                    || left->expressions[index].as.block.cleanup.offset
                        != right->expressions[index].as.block.cleanup.offset
                    || left->expressions[index].as.block.cleanup.count
                        != right->expressions[index].as.block.cleanup.count))) {
            return false;
        }
    }
    for (size_t index = 0; index < left->statement_count; ++index) {
        const SolIrStatement *a = &left->statements[index];
        const SolIrStatement *b = &right->statements[index];
        if (a->kind != b->kind || a->local != b->local || a->target != b->target
            || a->expression != b->expression || a->condition != b->condition
            || a->span.start != b->span.start
            || a->span.end != b->span.end
            || a->loop_obligations.offset != b->loop_obligations.offset
            || a->loop_obligations.count != b->loop_obligations.count) return false;
    }
    for (size_t index = 0; index < left->local_count; ++index) {
        if (left->locals[index].mutable != right->locals[index].mutable) return false;
    }
    for (size_t index = 0; index < left->arm_count; ++index) {
        if (left->arms[index].cleanup.offset != right->arms[index].cleanup.offset
            || left->arms[index].cleanup.count != right->arms[index].cleanup.count) {
            return false;
        }
    }
    for (size_t index = 0; index < left->file_count; ++index) {
        if (strcmp(left->files[index].path, right->files[index].path) != 0
            || left->files[index].aggregate_start != right->files[index].aggregate_start
            || left->files[index].aggregate_end != right->files[index].aggregate_end) {
            return false;
        }
    }
    return true;
}

static bool has_code(const TestCompilation *compilation, const char *code) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) return true;
    }
    return false;
}

static char *growth_source(void) {
    size_t capacity = 65536;
    char *text = malloc(capacity);
    if (text == NULL) return NULL;
    size_t length = 0;
#define APPEND(...) \
    do { \
        int written = snprintf(text + length, capacity - length, __VA_ARGS__); \
        if (written < 0 || (size_t)written >= capacity - length) { \
            free(text); \
            return NULL; \
        } \
        length += (size_t)written; \
    } while (0)
    APPEND("module growth\n");
    APPEND("enum Choice { yes(value: Int64), no }\n");
    APPEND("capability Measure {\n");
    for (size_t index = 0; index < 20; ++index) {
        APPEND("function m%zu(value: Int64) -> Int64 effects { pure }\n", index);
    }
    APPEND("}\n");
    for (size_t index = 0; index < 20; ++index) {
        APPEND("record R%zu { value: ", index);
        for (size_t depth = 0; depth <= index; ++depth) APPEND("Option<");
        APPEND("Int64");
        for (size_t depth = 0; depth <= index; ++depth) APPEND(">");
        APPEND(" }\n");
    }
    APPEND("function base(value: Int64) -> Int64 effects { panic } { return value }\n");
    for (size_t index = 0; index < 40; ++index) {
        APPEND("function f%zu(value: Int64, choice: Choice) -> Int64 effects { panic } "
            "{ return { let picked = match choice { yes(item) => item, no => value }\n"
            "base(picked) } }\n", index);
    }
#undef APPEND
    return text;
}

static void test_geometric_growth(void) {
    char *text = growth_source();
    CHECK(text != NULL);
    if (text == NULL) return;
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation, text);
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
        free_compilation(&compilation);
        free(text);
        return;
    }
    CHECK(compilation.ir.type_count > 16);
    CHECK(compilation.ir.type_id_count > 16);
    CHECK(compilation.ir.callable_count > 32);
    CHECK(compilation.ir.member_count > 16);
    CHECK(compilation.ir.statement_id_count > 32);
    CHECK(compilation.ir.arm_id_count > 32);
    CHECK(compilation.ir.operand_count > 32);
    CHECK(compilation.ir.root_count > 32);
    CHECK(compilation.ir.effect_count > 32);
    free_compilation(&compilation);
    free(text);
}

static void test_complete_ir_and_lifetime(void) {
    static const char text[] =
        "module complete\n"
        "record Pair { left: Option<Int64>, right: Int64 }\n"
        "enum Choice { yes(value: Int64), no }\n"
        "function make() -> Option<Option<Int64>> effects { panic, diverge } { return Option.some(Option.none) }\n"
        "function get(pair: Pair) -> Int64 { return pair.right }\n"
        "function choose(choice: Choice) -> Int64 ensures { result == result } "
        "{ return match choice { yes(value) => value, no => 0 } }\n";
    TestCompilation left;
    TestCompilation right;
    CHECK(compile_ir(&left, text));
    CHECK(compile_ir(&right, text));
    if (left.ir.source_bytes == NULL || right.ir.source_bytes == NULL) {
        free_compilation(&left);
        free_compilation(&right);
        return;
    }
    CHECK(ir_equal(&left.ir, &right.ir));
    CHECK(left.ir.definition_count == 6);
    CHECK(left.ir.definitions[0].semantic_id.high
        == right.ir.definitions[0].semantic_id.high);
    bool field = false;
    bool pattern = false;
    bool nested_none = false;
    for (size_t index = 0; index < left.ir.expression_count; ++index) {
        const SolIrExpression *expression = &left.ir.expressions[index];
        field = field || (expression->kind == SOL_IR_EXPR_PLACE
            && left.ir.places[expression->as.place].projections.count != 0);
        nested_none = nested_none || (expression->kind == SOL_IR_EXPR_VARIANT
            && strcmp(left.ir.variants[expression->as.variant.variant].name, "none") == 0);
    }
    for (size_t index = 0; index < left.ir.arm_count; ++index) {
        pattern = pattern || left.ir.patterns[left.ir.arms[index].pattern].kind
            == SOL_IR_PATTERN_VARIANT;
    }
    CHECK(field);
    CHECK(pattern);
    CHECK(nested_none);
    bool nested_type = false;
    for (size_t index = 0; index < left.ir.type_count; ++index) {
        const SolIrType *outer = &left.ir.types[index];
        /* Option is the generic enum declared last. */
        if (outer->kind != SOL_IR_TYPE_NOMINAL || outer->definition != 5
            || outer->argument_count != 1) continue;
        SolIrTypeId child = left.ir.type_ids[outer->argument_offset];
        if (child < left.ir.type_count
            && left.ir.types[child].kind == SOL_IR_TYPE_NOMINAL
            && left.ir.types[child].definition == 5
            && left.ir.types[child].argument_count == 1) {
            SolIrTypeId leaf = left.ir.type_ids[left.ir.types[child].argument_offset];
            nested_type = leaf < left.ir.type_count
                && left.ir.types[leaf].kind == SOL_IR_TYPE_INT64;
        }
    }
    CHECK(nested_type);
    bool normalized = false;
    for (size_t index = 0; index + 1 < left.ir.effect_count; ++index) {
        if (strcmp(left.ir.effects[index].name, "diverge") == 0
            && strcmp(left.ir.effects[index + 1].name, "panic") == 0) normalized = true;
    }
    CHECK(normalized);
    free_frontend(&left);
    CHECK(strstr(left.ir.source_bytes, "module complete") != NULL);
    sol_ir_free(&left.ir);
    sol_diagnostics_free(&left.diagnostics);
    free_compilation(&right);
}

static void test_variants_nested_arenas_and_evidence(void) {
    static const char text[] =
        "module executable\n"
        "enum Choice { yes(value: Int64), no }\n"
        "trait Show { function show(self: Self, prefix: Text) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self, renamed: Text) -> Text effects { pure } { return renamed } }\n"
        "function render<T: Show>(value: T) -> Text effects { pure } { return value.show(prefix = \"x\") }\n"
        "function concrete(value: Int64) -> Text effects { pure } { return render(value) }\n"
        "function empty() -> Choice { return Choice.no }\n"
        "function nested(flag: Bool, choice: Choice) -> Int64 { return { if flag { match choice { yes(value) => value, no => 0 } } else { 1 } } }\n";
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation, text);
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    bool variant = false;
    bool evidence = false;
    bool nested = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        variant = variant || expression->kind == SOL_IR_EXPR_VARIANT;
        evidence = evidence || (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_METHOD
            && expression->as.call.evidence.count != 0);
        nested = nested || (expression->kind == SOL_IR_EXPR_BLOCK
            && expression->as.block.statements.count != 0
            && expression->as.block.statements.offset
                < compilation.ir.statement_id_count);
        if (expression->kind == SOL_IR_EXPR_MATCH) {
            CHECK(expression->as.match_expr.arms.offset
                + expression->as.match_expr.arms.count <= compilation.ir.arm_id_count);
        }
    }
    CHECK(variant);
    CHECK(evidence);
    CHECK(nested);
    for (size_t definition = 0; definition < compilation.ir.definition_count; ++definition) {
        SolIrSlice members = compilation.ir.definitions[definition].members;
        CHECK(members.offset + members.count <= compilation.ir.member_count);
        for (size_t index = 0; index < members.count; ++index) {
            CHECK(compilation.ir.members[members.offset + index].callable
                < compilation.ir.callable_count);
        }
    }
    free_compilation(&compilation);
}

static void test_context_probes_and_escapes(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module probes\n"
        "enum Failure { bad }\n"
        "type Wrapped = distinct Option<Int64>\n"
        "function probe() -> Option<Int64> { { let unrelated = 1\nOption.none } }\n"
        "function wrapped() -> Wrapped { return Wrapped(Option.none) }\n"
        "function matched(flag: Bool) -> Option<Int64> "
        "{ return match flag { true => Option.none, false => Option.some(1) } }\n"
        "function raises() -> Int64 effects { fails<Failure> } { fail Failure.bad }\n"
        "function failed() -> Int64 effects { fails<Failure> } { try raises()\nreturn 1 }\n"
        "function contract() -> Option<Int64> ensures { result == Option.none } { return Option.none }\n"
        "function escaped() -> Text { return \"a\\n\\t\\\\\\\"b\" }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    bool decoded = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind == SOL_IR_EXPR_STRING
            && strcmp(expression->as.string, "a\n\t\\\"b") == 0) decoded = true;
    }
    CHECK(decoded);
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module equality_context\n"
        "function left() -> Bool { return Option.none == Option.some(1) }\n"
        "function right() -> Bool { return Option.some(1) == Option.none }\n"
        "function nested_left() -> Bool "
        "{ return Option.some(Option.none) == Option.some(Option.some(1)) }\n"
        "function nested_right() -> Bool "
        "{ return Option.some(Option.some(1)) == Option.some(Option.none) }\n"));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module equality_ambiguous\n"
        "function bad() -> Bool "
        "{ return Option.some(Option.none) == Option.some(Option.none) }\n"));
    CHECK(has_code(&compilation, "SOL-TYPE-016"));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module bad_escape\nfunction bad() -> Text { return \"bad\\q\" }\n"));
    CHECK(has_code(&compilation, "SOL-LEX-003"));
    free_compilation(&compilation);
}

static void test_generic_metadata_and_cycles(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module generic_metadata\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"ok\" } }\n"
        "function f<A: Show, B>(x: B, y: A) -> A { return y }\n"));
    CHECK(compilation.ir.generic_parameter_count == 2);
    SolIrDefinitionId f = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "f") == 0) f = index;
    }
    CHECK(f != SOL_IR_NONE);
    if (f != SOL_IR_NONE) {
        SolIrSlice parameters = compilation.ir.definitions[f].generic_parameters;
        CHECK(parameters.count == 2);
        CHECK(strcmp(compilation.ir.generic_parameters[parameters.offset].name, "A") == 0);
        CHECK(compilation.ir.generic_parameters[parameters.offset].ordinal == 0);
        CHECK(compilation.ir.generic_parameters[parameters.offset].trait_bound != SOL_IR_NONE);
        CHECK(strcmp(compilation.ir.generic_parameters[parameters.offset + 1].name, "B") == 0);
        CHECK(compilation.ir.generic_parameters[parameters.offset + 1].ordinal == 1);
    }
    free_frontend(&compilation);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);

    CHECK(frontend(&compilation,
        "module cycle\nfunction value() -> Option<Int64> { return Option.none }\n"));
    CHECK(compilation.types.type_application_count != 0);
    if (compilation.types.type_application_count != 0) {
        SolTypeApplication *application = &compilation.types.type_applications[0];
        SolType saved = compilation.types.type_application_arguments[
            application->argument_offset
        ];
        compilation.types.type_application_arguments[application->argument_offset]
            = (SolType){SOL_TYPE_APPLICATION, 0};
        SolIr empty;
        SolDiagnostics diagnostics;
        sol_ir_init(&empty);
        sol_diagnostics_init(&diagnostics);
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &empty, &diagnostics));
        CHECK(empty.source_bytes == NULL);
        sol_ir_free(&empty);
        sol_diagnostics_free(&diagnostics);
        compilation.types.type_application_arguments[application->argument_offset] = saved;
    }
    free_compilation(&compilation);

    CHECK(frontend(&compilation,
        "module mutual_cycle\nfunction value() -> Option<Option<Int64>> { return Option.none }\n"));
    if (compilation.types.type_application_count >= 2) {
        SolTypeApplication *first = &compilation.types.type_applications[0];
        SolTypeApplication *second = &compilation.types.type_applications[1];
        SolType saved_first = compilation.types.type_application_arguments[first->argument_offset];
        SolType saved_second = compilation.types.type_application_arguments[second->argument_offset];
        compilation.types.type_application_arguments[first->argument_offset]
            = (SolType){SOL_TYPE_APPLICATION, 1};
        compilation.types.type_application_arguments[second->argument_offset]
            = (SolType){SOL_TYPE_APPLICATION, 0};
        SolIr empty;
        SolDiagnostics diagnostics;
        sol_ir_init(&empty);
        sol_diagnostics_init(&diagnostics);
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &empty, &diagnostics));
        sol_ir_free(&empty);
        sol_diagnostics_free(&diagnostics);
        compilation.types.type_application_arguments[first->argument_offset] = saved_first;
        compilation.types.type_application_arguments[second->argument_offset] = saved_second;
    }
    free_compilation(&compilation);
}

static void test_classified_calls_contract(void) {
    static const char text[] =
        "module metadata\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"x\" } }\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "function render(value: Int64) -> Text effects { pure } ensures { result == result } { return value.show() }\n"
        "function retained(value: Int64) -> Int64 "
        "ensures { result == old(value) } { return value }\n"
        "function read(source: capability Read) -> Int64 effects { service.read<source> } "
        "{ return source.read() }\n";
    TestCompilation compilation;
    CHECK(compile_ir(&compilation, text));
    bool method = false;
    bool capability = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        method = method || (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_METHOD
            && expression->as.call.callable != SOL_IR_NONE);
        capability = capability || (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_CAPABILITY);
    }
    CHECK(method);
    CHECK(capability);
    CHECK(compilation.ir.obligation_count == 2);
    CHECK(compilation.ir.snapshot_count == 1);
    free_compilation(&compilation);
}

static void test_builtin_context_and_propagation_rejection(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module context\n"
        "enum Failure { bad }\n"
        "enum Outcome<T, E> { ok(value: T), err(error: E) }\n"
        "record Values { value: Option<Int64> }\n"
        "function wrap(value: Option<Int64>) -> Option<Int64> { return value }\n"
        "function nested() -> Outcome<Option<Int64>, Failure> "
        "{ return Outcome.ok(Option.none) }\n"
        "function raised() -> Option<Int64> effects { fails<Failure> } "
        "{ fail Failure.bad }\n"
        "function recovered() -> Option<Int64> "
        "{ return try raised() recover { bad => Option.none } }\n"
        "function branch(flag: Bool) -> Option<Int64> "
        "{ return if flag { Option.none } else { Option.some(1) } }\n"
        "function later(flag: Bool) -> Option<Int64> "
        "{ let value = if flag { Option.some(1) } else { Option.none }\nreturn value }\n"
        "function field() -> Values { return Values { value = Option.none } }\n"
        "function argument() -> Option<Int64> { return wrap(Option.none) }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
    }
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module generic_builtin\n"
        "function choose<T>(first: T, second: Option<T>) -> Option<T> { return second }\n"
        "function good() -> Option<Int64> { return choose(1, Option.none) }\n"));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module generic_builtin_ambiguous\n"
        "function choose<T>(first: Option<T>, second: T) -> T { return second }\n"
        "function bad() -> Int64 { return choose(Option.none, 1) }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module ambiguous\nfunction bad() -> Int64 { let value = Option.none\nreturn 1 }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_code(&compilation, "SOL-TYPE-016"));
    free_compilation(&compilation);

    /* A call that cannot fail must not be marked. */
    CHECK(!frontend(&compilation,
        "module generic_propagation\nrecord Box<T> { value: T }\n"
        "function same(value: Box<Int64>) -> Box<Int64> { return value }\n"
        "function bad(value: Box<Int64>) -> Box<Int64> { return try same(value) }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    CHECK(has_code(&compilation, "SOL-FAIL-002"));
    free_compilation(&compilation);

    /* One that can fail must be, and its error has to be declared. */
    CHECK(!frontend(&compilation,
        "module unmarked\nenum Failure { bad }\n"
        "function raised() -> Int64 effects { fails<Failure> } { fail Failure.bad }\n"
        "function bad() -> Int64 effects { fails<Failure> } { return raised() }\n"));
    CHECK(has_code(&compilation, "SOL-FAIL-001"));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module undeclared\nenum Failure { bad }\n"
        "function raised() -> Int64 effects { fails<Failure> } { fail Failure.bad }\n"
        "function bad() -> Int64 effects { pure } { return try raised() }\n"));
    CHECK(has_code(&compilation, "SOL-FAIL-003"));
    free_compilation(&compilation);

    CHECK(!frontend(&compilation,
        "module wrong_error\nenum Failure { bad }\n"
        "function bad() -> Int64 effects { fails<Failure> } { fail 1 }\n"));
    CHECK(has_code(&compilation, "SOL-FAIL-004"));
    free_compilation(&compilation);

    /* The removed built-ins are ordinary unknown names now. */
    CHECK(!frontend(&compilation,
        "module builtin_head\nfunction bad() -> Int64 { let value = ok\nreturn 1 }\n"));
    CHECK(sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);
}

static void test_record_resolution_and_malformed_rejection(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module record_fields\nrecord Pair { left: Int64, right: Int64 }\n"
        "record Other { value: Int64 }\n"
        "function make() -> Pair { return Pair { right = 2, left = 1 } }\n"));
    bool record = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_RECORD) continue;
        record = true;
        CHECK(expression->as.record.fields.count == 2);
        CHECK(compilation.ir.operands[expression->as.record.fields.offset].formal == 0);
        CHECK(compilation.ir.operands[expression->as.record.fields.offset + 1].formal == 1);
    }
    CHECK(record);

    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
        &compilation.hir, &compilation.types, &compilation.effects,
        &compilation.contracts, &compilation.ir, &diagnostics));
    CHECK(compilation.ir.source_bytes != NULL);
    sol_diagnostics_free(&diagnostics);

    SolType *saved_expressions = compilation.types.expressions;
    compilation.types.expressions = NULL;
    SolIr empty;
    sol_ir_init(&empty);
    sol_diagnostics_init(&diagnostics);
    CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
        &compilation.hir, &compilation.types, &compilation.effects,
        &compilation.contracts, &empty, &diagnostics));
    CHECK(empty.source_bytes == NULL);
    compilation.types.expressions = saved_expressions;
    sol_ir_free(&empty);
    sol_diagnostics_free(&diagnostics);

    SolArgumentId first = SOL_AST_NONE;
    for (size_t expression = 0; expression < compilation.syntax.expression_count; ++expression) {
        if (compilation.syntax.expressions[expression].kind == SOL_EXPR_RECORD) {
            first = compilation.syntax.expressions[expression].as.record.first_field;
            break;
        }
    }
    CHECK(first != SOL_AST_NONE);
    if (first != SOL_AST_NONE) {
        SolFieldId saved = compilation.types.argument_field_resolutions[first];
        compilation.types.argument_field_resolutions[first] = 2;
        sol_ir_init(&empty);
        sol_diagnostics_init(&diagnostics);
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &empty, &diagnostics));
        CHECK(empty.source_bytes == NULL);
        compilation.types.argument_field_resolutions[first] = saved;
        sol_ir_free(&empty);
        sol_diagnostics_free(&diagnostics);
    }
    free_compilation(&compilation);
}

static void test_package_file_lifetime(void) {
    SolPackage package;
    SolDiagnostics diagnostics;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    SolIr ir;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    sol_hir_module_init(&hir);
    sol_type_table_init(&types);
    sol_effect_table_init(&effects);
    sol_contract_table_init(&contracts);
    sol_ir_init(&ir);
    CHECK(sol_package_load_directory(&package,
        SOL_TEST_SOURCE_DIR "/tests/packages/valid", &diagnostics, error, sizeof(error)));
    SolHirFileScope *scopes = package.file_count == 0 ? NULL
        : malloc(package.file_count * sizeof(*scopes));
    CHECK(package.file_count == 0 || scopes != NULL);
    for (size_t index = 0; index < package.file_count; ++index) {
        scopes[index] = (SolHirFileScope){
            .module_name = package.files[index].module_name,
            .import_start = package.files[index].import_start,
            .import_count = package.files[index].import_count,
            .item_start = package.files[index].item_start,
            .item_count = package.files[index].item_count,
        };
    }
    CHECK(sol_hir_lower_scoped(&package.source, &package.syntax, scopes,
        package.file_count, &hir, &diagnostics));
    CHECK(sol_type_check(&package.source, &package.syntax, &hir, &types, &diagnostics));
    CHECK(sol_effect_check(&package.source, &package.syntax, &hir,
        &types, &effects, &diagnostics));
    CHECK(sol_contract_lower(&package.source, &package.syntax, &hir,
        &types, &effects, &contracts, &diagnostics));
    CHECK(sol_ir_lower_scoped(&package.source, &package.syntax, &hir,
        &types, &effects, &contracts, package.files, package.file_count,
        &ir, &diagnostics));
    CHECK(ir.file_count == package.file_count);
    free(scopes);
    sol_contract_table_free(&contracts);
    sol_effect_table_free(&effects);
    sol_type_table_free(&types);
    sol_hir_module_free(&hir);
    sol_package_free(&package);
    CHECK(ir.file_count == 7);
    for (size_t index = 0; index < ir.file_count; ++index) {
        CHECK(ir.files[index].path != NULL);
        CHECK(ir.files[index].aggregate_start <= ir.files[index].aggregate_end);
    }
    sol_ir_free(&ir);
    sol_diagnostics_free(&diagnostics);
}

static bool lower_rejected(TestCompilation *compilation) {
    SolIr ir;
    SolDiagnostics diagnostics;
    sol_ir_init(&ir);
    sol_diagnostics_init(&diagnostics);
    bool rejected = !sol_ir_lower(&compilation->source, &compilation->syntax,
        &compilation->hir, &compilation->types, &compilation->effects,
        &compilation->contracts, &ir, &diagnostics);
    sol_ir_free(&ir);
    sol_diagnostics_free(&diagnostics);
    return rejected;
}

static void test_frontend_shape_rejections(void) {
    TestCompilation compilation;
    CHECK(frontend(&compilation,
        "module frontend_domains\n"
        "type Meter = distinct Int64\n"
        "function make() -> Meter { return Meter(1) }\n"));
    size_t saved_count = compilation.types.declared_type_count;
    compilation.types.declared_type_count = saved_count + 1;
    CHECK(lower_rejected(&compilation));
    compilation.types.declared_type_count = saved_count;
    SolType *saved_declared = compilation.types.declared_types;
    compilation.types.declared_types = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.types.declared_types = saved_declared;
    saved_count = compilation.types.representation_count;
    compilation.types.representation_count = saved_count - 1;
    CHECK(lower_rejected(&compilation));
    compilation.types.representation_count = saved_count;
    SolTypeRepresentation *saved_representations = compilation.types.representations;
    compilation.types.representations = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.types.representations = saved_representations;
    saved_count = compilation.types.implementation_target_count;
    compilation.types.implementation_target_count = saved_count - 1;
    CHECK(lower_rejected(&compilation));
    compilation.types.implementation_target_count = saved_count;
    SolType *saved_targets = compilation.types.implementation_targets;
    compilation.types.implementation_targets = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.types.implementation_targets = saved_targets;
    free_compilation(&compilation);

    CHECK(frontend(&compilation,
        "module field_cycles\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "enum Choice { yes(value: Int64), no }\n"
        "function make() -> Pair { return Pair { left = 1, right = 2 } }\n"));
    SolFieldId saved_next = compilation.syntax.fields[0].next;
    compilation.syntax.fields[0].next = 0;
    CHECK(lower_rejected(&compilation));
    compilation.syntax.fields[0].next = saved_next;
    SolFieldId variant_field = compilation.syntax.variants[0].first_field;
    CHECK(variant_field != SOL_AST_NONE);
    if (variant_field != SOL_AST_NONE) {
        saved_next = compilation.syntax.fields[variant_field].next;
        compilation.syntax.fields[variant_field].next = variant_field;
        CHECK(lower_rejected(&compilation));
        compilation.syntax.fields[variant_field].next = saved_next;
    }
    free_compilation(&compilation);

    CHECK(frontend(&compilation,
        "module named_span\n"
        "enum Choice { yes(value: Int64), no }\n"
        "trait Show { function show(self: Self, prefix: Text) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self, renamed: Text) -> Text "
        "effects { pure } { return renamed } }\n"
        "function render<T: Show>(value: T) -> Text effects { pure } "
        "{ return value.show(prefix = \"x\") }\n"
        "function concrete(value: Int64) -> Text effects { pure } { return render(value) }\n"
        "function empty() -> Choice { return Choice.no }\n"));
    SolArgumentId named = SOL_AST_NONE;
    for (size_t index = 0; index < compilation.syntax.argument_count; ++index) {
        if (compilation.syntax.arguments[index].is_named) {
            named = index;
            break;
        }
    }
    CHECK(named != SOL_AST_NONE);
    if (named != SOL_AST_NONE) {
        SolSpan saved = compilation.syntax.arguments[named].name;
        compilation.syntax.arguments[named].name = (SolSpan){2, 1};
        CHECK(lower_rejected(&compilation));
        compilation.syntax.arguments[named].name = saved;
        compilation.syntax.arguments[named].is_named = false;
        CHECK(lower_rejected(&compilation));
        compilation.syntax.arguments[named].is_named = true;
    }
    SolArgumentId positional = SOL_AST_NONE;
    for (size_t index = 0; index < compilation.syntax.argument_count; ++index) {
        if (!compilation.syntax.arguments[index].is_named) {
            positional = index;
            break;
        }
    }
    CHECK(positional != SOL_AST_NONE);
    if (positional != SOL_AST_NONE) {
        compilation.syntax.arguments[positional].name = (SolSpan){1, 2};
        CHECK(lower_rejected(&compilation));
        compilation.syntax.arguments[positional].name = (SolSpan){0};
    }
    free_compilation(&compilation);
}

static void test_release_gate_domains(void) {
    TestCompilation compilation;
    CHECK(frontend(&compilation,
        "module hir_domains\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } "
        "{ return \"ok\" } }\n"
        "function value<T: Show>(item: T) -> T { return item }\n"));
    size_t saved_count = compilation.hir.bound_resolution_count;
    compilation.hir.bound_resolution_count = saved_count - 1;
    CHECK(lower_rejected(&compilation));
    compilation.hir.bound_resolution_count = saved_count;
    SolResolution *saved_resolutions = compilation.hir.bound_resolutions;
    compilation.hir.bound_resolutions = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.hir.bound_resolutions = saved_resolutions;
    saved_count = compilation.hir.trait_resolution_count;
    compilation.hir.trait_resolution_count = saved_count - 1;
    CHECK(lower_rejected(&compilation));
    compilation.hir.trait_resolution_count = saved_count;
    saved_resolutions = compilation.hir.trait_resolutions;
    compilation.hir.trait_resolutions = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.hir.trait_resolutions = saved_resolutions;
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module call_domains\n"
        "enum Choice { yes(value: Int64), no }\n"
        "type Meter = distinct Int64\n"
        "capability Root { function read(value: Int64) -> Int64 effects { pure } }\n"
        "capability Wrapper from source: capability Root {}\n"
        "trait Show { function show(self: Self, prefix: Text) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self, renamed: Text) -> Text "
        "effects { pure } { return renamed } }\n"
        "function direct(value: Int64) -> Int64 { return value }\n"
        "function direct_call() -> Int64 { return direct(1) }\n"
        "function callback_call(callback: function(Int64) -> Int64 effects { pure }) -> Int64 "
        "{ return callback(1) }\n"
        "function capability_call(root: capability Root) -> Int64 effects { pure } "
        "{ return root.read(1) }\n"
        "function method_call<T: Show>(value: T) -> Text effects { pure } "
        "{ return value.show(prefix = \"x\") }\n"
        "function make_failing(value: Int64) -> Int64 effects { fails<Text> } "
        "{ fail \"x\" }\n"
        "function make_tried() -> Int64 "
        "{ return try make_failing(1) recover { Text => 1 } }\n"
        "function make_propagating() -> Int64 effects { fails<Text> } "
        "{ return try make_failing(value = 2) }\n"
        "function make_some() -> Option<Int64> { return Option.some(1) }\n"
        "function make_none() -> Option<Int64> { return Option.none }\n"
        "function make_meter() -> Meter { return Meter(1) }\n"
        "function make_choice() -> Choice { return Choice.yes(value = 1) }\n"
        "function make_wrapper(root: capability Root) -> capability Wrapper "
        "{ return Wrapper { source = root } }\n"));
    bool seen[SOL_IR_CALL_DISTINCT_CONSTRUCTOR + 1] = {false};
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind == SOL_IR_EXPR_CALL) seen[expression->as.call.kind] = true;
    }
    for (size_t kind = 0; kind <= SOL_IR_CALL_DISTINCT_CONSTRUCTOR; ++kind) {
        CHECK(seen[kind]);
    }
    free_compilation(&compilation);
}

static void test_affine_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module ownership_copy\n"
        "record Pair { left: Int64, right: Text }\n"
        "enum Payload { pair(left: Int64, right: Int64) }\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function copies(value: Pair) -> Text { let first = value\nreturn value.right }\n"
        "function two(first: Int64, second: Int64) -> Int64 { return first + second }\n"
        "function unpack(value: Payload) -> Int64 "
        "{ return match value { pair(left, right) => left + right } }\n"
        "function repeated(clock: capability Clock) -> Int64 effects { pure } "
        "{ let first = clock.read()\nreturn clock.read() + first }\n"
        "function scope(clock: capability Clock) -> capability Clock "
        "{ let outer = { let inner = clock\ninner }\nreturn outer }\n"));
    bool saw_copy = false;
    bool saw_receiver = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        saw_copy = saw_copy || expression->local_use == SOL_IR_LOCAL_USE_COPY;
        saw_receiver = saw_receiver
            || expression->local_use == SOL_IR_LOCAL_USE_SHARED
            || expression->local_use == SOL_IR_LOCAL_USE_EXCLUSIVE;
    }
    CHECK(saw_copy);
    CHECK(saw_receiver);
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module borrow_valid\n"
        "capability Token { function read() -> Int64 effects { pure } }\n"
        "function inspect(value: borrow capability Token) -> Int64 effects { pure } "
        "{ return value.read() }\n"
        "function apply(callback: function(borrow capability Token) -> Int64 "
        "effects { pure }, value: borrow capability Token) -> Int64 effects { pure } "
        "{ return callback(value) }\n"
        "function entry(value: capability Token) -> Int64 effects { pure } "
        "{ return apply(inspect, value) }\n"));
    bool saw_shared_parameter = false;
    bool saw_shared_operand = false;
    for (size_t index = 0; index < compilation.ir.local_count; ++index) {
        saw_shared_parameter = saw_shared_parameter
            || compilation.ir.locals[index].access == SOL_ACCESS_SHARED;
    }
    for (size_t index = 0; index < compilation.ir.operand_count; ++index) {
        saw_shared_operand = saw_shared_operand
            || compilation.ir.operands[index].access == SOL_ACCESS_SHARED;
    }
    CHECK(saw_shared_parameter && saw_shared_operand);
    free_compilation(&compilation);

    const struct { const char *source; const char *code; } borrow_invalid[] = {
        {
            "module borrow_conflict\n"
            "capability Token { function read() -> Int64 effects { pure } }\n"
            "function clash(left: inout capability Token, "
            "right: borrow capability Token) -> Int64 { return 0 }\n"
            "function bad(value: capability Token) -> Int64 "
            "{ var local = value\nreturn clash(inout local, local) }\n",
            "SOL-OWNERSHIP-002"
        },
        {
            "module borrow_move\n"
            "capability Token { function read() -> Int64 effects { pure } }\n"
            "function clash(left: borrow capability Token, "
            "right: capability Token) -> Int64 { return 0 }\n"
            "function bad(value: capability Token) -> Int64 "
            "{ return clash(value, value) }\n",
            "SOL-OWNERSHIP-003"
        },
        {
            "module exclusive_copy\n"
            "function clash(left: inout Text, right: Text) -> Int64 { return 0 }\n"
            "function bad(value: Text) -> Int64 { var local = value\n"
            "return clash(inout local, local) }\n",
            "SOL-OWNERSHIP-003"
        },
        {
            "module borrow_temporary\n"
            "function inspect(value: borrow Text) -> Int64 { return 0 }\n"
            "function bad(flag: Bool, left: Text, right: Text) -> Int64 "
            "{ return inspect(if flag { left } else { right }) }\n",
            "SOL-OWNERSHIP-004"
        },
        {
            "module unreachable_borrow_temporary\n"
            "function inspect(value: borrow Text) -> Int64 { return 0 }\n"
            "function bad(flag: Bool, left: Text, right: Text) -> Int64 "
            "{ return 0\ninspect(if flag { left } else { right }) }\n",
            "SOL-OWNERSHIP-004"
        },
        {
            "module borrow_escape\n"
            "capability Token { function read() -> Int64 effects { pure } }\n"
            "function bad(value: borrow capability Token) -> capability Token "
            "{ return value }\n",
            "SOL-OWNERSHIP-004"
        },
        {
            "module invalid_reborrow\n"
            "capability Token { function read() -> Int64 effects { pure } }\n"
            "function exclusive(value: inout capability Token) -> Int64 { return 0 }\n"
            "function bad(value: borrow capability Token) -> Int64 "
            "{ return exclusive(inout value) }\n",
            "SOL-OWNERSHIP-004"
        },
    };
    for (size_t index = 0; index < sizeof(borrow_invalid) / sizeof(borrow_invalid[0]);
        ++index) {
        CHECK(frontend(&compilation, borrow_invalid[index].source));
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.ir, &compilation.diagnostics));
        CHECK(has_code(&compilation, borrow_invalid[index].code));
        free_compilation(&compilation);
    }

    const char *invalid[] = {
        "module moved_alias\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function bad(clock: capability Clock) -> Int64 effects { pure } "
        "{ let alias = clock\nreturn clock.read() }\n",
        "module moved_operation\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function bad(clock: capability Clock) -> Int64 effects { pure } "
        "{ let operation = clock.read\nlet first = operation()\nreturn operation() + first }\n",
        "module branch_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Int64 { return 0 }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let choice = if flag { consume(clock) } else { 0 }\nreturn clock.read() }\n",
        "module match_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Int64 { return 0 }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let choice = match flag { true => consume(clock), false => 0 }\n"
        "return clock.read() }\n",
        "module short_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Bool { return false }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let result = flag && consume(clock)\nreturn clock.read() }\n",
        "module aggregate_move\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "record Holder { clock: capability Clock }\n"
        "function bad(value: Holder) -> Holder "
        "{ let alias = value\nreturn value }\n",
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        CHECK(frontend(&compilation, invalid[index]));
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.ir, &compilation.diagnostics));
        CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
        CHECK(compilation.ir.expression_count == 0);
        free_compilation(&compilation);
    }

    CHECK(compile_ir(&compilation,
        "module terminating_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function keep(flag: Bool, clock: capability Clock) -> capability Clock "
        "{ if flag { return clock } else { () }\nreturn clock }\n"));
    free_compilation(&compilation);
}

static void test_block_result_propagation(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module block_result_propagation\n"
        "capability Token {}\n"
        "function checked(value: capability Token) -> capability Token "
        "effects { fails<Text> } { return value }\n"
        "function pass(value: capability Token) "
        "-> Int64 effects { fails<Text> } { { "
        "let token = try checked(value) }\nreturn 1 }\n"));
    free_compilation(&compilation);
}

static void test_mutable_assignment_ir_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module mutable_ir\n"
        "capability Token {}\n"
        "function update(flag: Bool) -> Int64 { var value = 1\n"
        "if flag { let moved = value } else { () }\nvalue = 2\nreturn value }\n"
        "function declaration_order() -> Int64 { var first = 1\nfirst = 2\n"
        "var later = 3\nreturn later }\n"));
    SolIrStatement *assignment = NULL;
    SolIrExpression *block = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && strcmp(compilation.ir.locals[compilation.ir.places[
                compilation.ir.expressions[statement->target].as.place].local].name,
                "first") == 0) {
            assignment = statement;
        }
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        if (compilation.ir.expressions[index].kind == SOL_IR_EXPR_BLOCK
            && compilation.ir.expressions[index].as.block.cleanup.count == 1) {
            block = &compilation.ir.expressions[index];
        }
    }
    CHECK(assignment != NULL && block != NULL);
    if (assignment != NULL) {
        SolIrLocalId target_local = compilation.ir.places[
            compilation.ir.expressions[assignment->target].as.place].local;
        CHECK(assignment->local == SOL_IR_NONE);
        CHECK(compilation.ir.locals[target_local].mutable);
        CHECK(compilation.ir.expressions[assignment->target].local_use
            == SOL_IR_LOCAL_USE_UPDATE);
    }
    free_compilation(&compilation);
}

static void test_typed_var_and_compound_ir(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module compound_ir\n"
        "function typed(flag: Bool) -> Int64 { var value: Int64 = if flag { 1 } "
        "else { 2 }\nvalue += 1\nreturn value }\n"
        "function local() -> Int64 { var value = 10\nvalue += 2\n"
        "value -= 1\nvalue *= 3\nvalue /= 2\nvalue %= 8\nreturn value }\n"
        "function set(value: inout Int64) -> () { value = 9 }\n"
        "function exclusive() -> Int64 { var value = 1\nset(inout value)\n"
        "return value }\n"));
    size_t compounds = 0;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        const SolIrStatement *statement = &compilation.ir.statements[index];
        compounds += statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && statement->operator_kind != SOL_TOKEN_EQUAL;
    }
    CHECK(compounds == 6);
    free_compilation(&compilation);
}

static void test_place_representation(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module places\n"
        "record Box<T> { value: T }\n"
        "record Outer<T> { box: Box<T> }\n"
        "enum Choice { yes(value: Int64) }\n"
        "record One { value: Int64 }\n"
        "function make() -> Outer<Int64> { return Outer<Int64> { "
        "box = Box<Int64> { value = 7 } } }\n"
        "function local(value: Outer<Int64>) -> Int64 { return value.box.value }\n"
        "function generic<T>(value: Outer<T>) -> T { return value.box.value }\n"
        "function computed() -> Int64 { return make().box.value }\n"
        "function computed_if(flag: Bool) -> Int64 { return "
        "(if flag { make() } else { make() }).box.value }\n"
        "function one(value: One) -> Int64 { return value.value }\n"
        "function update() -> Int64 { var value = 1\nvalue = 2\nreturn value }\n"));
    SolIrExpressionId local = SOL_IR_NONE;
    SolIrExpressionId local_field = SOL_IR_NONE;
    SolIrExpressionId nested_local = SOL_IR_NONE;
    SolIrExpressionId temporary = SOL_IR_NONE;
    SolIrExpressionId temporary_if = SOL_IR_NONE;
    bool generic_path = false;
    bool root_kinds[SOL_IR_PLACE_ROOT_TEMPORARY + 1] = {false};
    bool projection_kinds[SOL_IR_PROJECTION_VALUE + 1] = {false};
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_PLACE) continue;
        SolIrPlace *place = &compilation.ir.places[expression->as.place];
        CHECK((int)place->root_kind >= 0
            && place->root_kind <= SOL_IR_PLACE_ROOT_TEMPORARY);
        if ((int)place->root_kind >= 0
            && place->root_kind <= SOL_IR_PLACE_ROOT_TEMPORARY) {
            root_kinds[place->root_kind] = true;
        }
        for (size_t projection = 0; projection < place->projections.count; ++projection) {
            SolIrProjectionKind kind = compilation.ir.projections[
                place->projections.offset + projection].kind;
            CHECK((int)kind >= 0 && kind <= SOL_IR_PROJECTION_VALUE);
            if ((int)kind >= 0 && kind <= SOL_IR_PROJECTION_VALUE) {
                projection_kinds[kind] = true;
            }
        }
        if (place->root_kind == SOL_IR_PLACE_ROOT_LOCAL
            && place->projections.count == 0 && local == SOL_IR_NONE) local = index;
        if (place->root_kind == SOL_IR_PLACE_ROOT_LOCAL
            && place->projections.count == 1) local_field = index;
        if (place->root_kind == SOL_IR_PLACE_ROOT_LOCAL
            && place->projections.count == 2) nested_local = index;
        if (place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY
            && place->projections.count == 2) {
            temporary = index;
            if (place->temporary < compilation.ir.expression_count
                && compilation.ir.expressions[place->temporary].kind == SOL_IR_EXPR_IF) {
                temporary_if = index;
            }
        }
        if (place->projections.count == 2) {
            const SolIrProjection *first
                = &compilation.ir.projections[place->projections.offset];
            const SolIrProjection *second
                = &compilation.ir.projections[place->projections.offset + 1];
            generic_path = generic_path
                || (first->type < compilation.ir.type_count
                    && compilation.ir.types[first->type].kind == SOL_IR_TYPE_NOMINAL
                    && compilation.ir.types[first->type].argument_count == 1
                    && second->type < compilation.ir.type_count
                    && compilation.ir.types[second->type].kind
                        == SOL_IR_TYPE_PARAMETER);
        }
    }
    CHECK(local != SOL_IR_NONE && local_field != SOL_IR_NONE
        && nested_local != SOL_IR_NONE && temporary != SOL_IR_NONE
        && temporary_if != SOL_IR_NONE);
    CHECK(generic_path);
    CHECK(root_kinds[SOL_IR_PLACE_ROOT_LOCAL]);
    CHECK(root_kinds[SOL_IR_PLACE_ROOT_TEMPORARY]);
    CHECK(projection_kinds[SOL_IR_PROJECTION_FIELD]);
    CHECK(!projection_kinds[SOL_IR_PROJECTION_INDEX]);
    CHECK(!projection_kinds[SOL_IR_PROJECTION_VALUE]);
    if (nested_local != SOL_IR_NONE) {
        const SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[nested_local].as.place];
        CHECK(place->temporary == SOL_IR_NONE);
        CHECK(place->type == compilation.ir.expressions[nested_local].type);
        const SolIrProjection *first
            = &compilation.ir.projections[place->projections.offset];
        const SolIrProjection *second
            = &compilation.ir.projections[place->projections.offset + 1];
        CHECK(first->kind == SOL_IR_PROJECTION_FIELD && first->index == SOL_IR_NONE);
        CHECK(second->kind == SOL_IR_PROJECTION_FIELD && second->index == SOL_IR_NONE);
        CHECK(first->field < compilation.ir.field_count
            && strcmp(compilation.ir.fields[first->field].name, "box") == 0);
        CHECK(second->field < compilation.ir.field_count
            && strcmp(compilation.ir.fields[second->field].name, "value") == 0);
        CHECK(first->type < compilation.ir.type_count
            && compilation.ir.types[first->type].kind == SOL_IR_TYPE_NOMINAL);
        CHECK(second->type == place->type);
        /* A value of a type-parameter type is data: it is copied. */
        CHECK(compilation.ir.expressions[nested_local].local_use
            == SOL_IR_LOCAL_USE_COPY);
    }
    if (temporary != SOL_IR_NONE) {
        const SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[temporary].as.place];
        CHECK(place->local == SOL_IR_NONE);
        CHECK(place->temporary < compilation.ir.expression_count);
        CHECK(compilation.ir.expressions[place->temporary].kind != SOL_IR_EXPR_PLACE);
    }
    SolIrStatement *assignment = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_ASSIGNMENT) {
            assignment = &compilation.ir.statements[index];
            break;
        }
    }
    CHECK(assignment != NULL);
    if (assignment != NULL) {
        CHECK(assignment->local == SOL_IR_NONE);
        CHECK(compilation.ir.expressions[assignment->target].kind == SOL_IR_EXPR_PLACE);
        CHECK(compilation.ir.expressions[assignment->target].local_use
            == SOL_IR_LOCAL_USE_UPDATE);
    }
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module projected_assignment\nrecord Pair { value: Int64 }\n"
        "function good() -> Int64 { var pair = Pair { value = 1 }\n"
        "pair.value = 2\nreturn pair.value }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module projected_borrow\nrecord Pair { value: Text }\n"
        "function inspect(value: borrow Text) -> Int64 { return 0 }\n"
        "function good(pair: Pair) -> Int64 { return inspect(pair.value) }\n"));
    free_compilation(&compilation);
}

static void test_projected_ownership(void) {
    TestCompilation compilation;
    const char *valid[] = {
        "module copy_leaf\nrecord Pair { left: Int64, right: Int64 }\n"
        "function repeated(value: Pair) -> Int64 { return value.left + value.left }\n",
        "module projected_reinit\nrecord Pair<T> { left: T, right: T }\n"
        "record Box<T> { value: T }\nrecord Outer<T> { box: Box<T>, other: T }\n"
        "function exact(input: Pair<Box<Int64>>) -> Pair<Box<Int64>> { var value = input\n"
        "let moved = value.left\nvalue.left = moved\nreturn value }\n"
        "function ancestor(input: Outer<Box<Int64>>, replacement: Box<Box<Int64>>) "
        "-> Outer<Box<Int64>> { "
        "var value = input\nlet moved = value.box.value\nvalue.box = replacement\n"
        "return value }\n",
        "module projected_loans\nrecord Pair { left: Text, right: Text }\n"
        "function both(left: inout Text, right: inout Text) -> () {}\n"
        "function read2(left: borrow Pair, right: borrow Text) -> () {}\n"
        "function apply(callback: function(inout Text) -> () effects { pure }, "
        "value: inout Text) -> () effects { pure } { callback(inout value) }\n"
        "function set(value: inout Text) -> () effects { pure } { value = \"set\" }\n"
        "function good(callback: function(inout Text) -> () effects { pure }) -> () "
        "effects { pure } { var pair = Pair { left = \"a\", right = \"b\" }\n"
        "both(inout pair.left, inout pair.right)\nread2(pair, pair.left)\ncallback(inout pair.left)\n"
        "apply(set, inout pair.right) }\n",
        "module terminated_move\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function keep(flag: Bool, value: Pair) -> capability Token { if flag { "
        "return value.left } else { () }\nreturn value.right }\n",
        /* A generic record is data: its fields are copied, never moved. */
        "module generic_copy\nrecord Box<T> { value: T, other: T }\n"
        "record Outer<T> { box: Box<T> }\n"
        "function good<T>(input: Outer<T>, replacement: T) -> Outer<T> { "
        "var value = input\nlet copied = value.box\nvalue.box.value = replacement\n"
        "let again = value.box.other\nreturn value }\n",
        "module recursive_projected\nenum Chain { end, next(value: Chain) }\n"
        "record Holder { value: Chain }\n"
        "function replace(target: inout Holder, source: Chain) -> () { "
        "target.value = source }\n",
    };
    for (size_t index = 0; index < sizeof(valid) / sizeof(valid[0]); ++index) {
        CHECK(compile_ir(&compilation, valid[index]));
        free_compilation(&compilation);
    }

    const char *invalid[] = {
        /* Moving a field out of a local moves the whole local. */
        "module field_moves_parent\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function bad(value: Pair) -> Pair { let moved = value.left\nreturn value }\n",
        "module field_moves_sibling\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function bad(value: Pair) -> capability Token { let moved = value.left\n"
        "return value.right }\n",
        "module moved_not_reassigned\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "record Outer { pair: Pair, count: Int64 }\n"
        "function bad(input: Outer, replacement: Int64) -> () { var value = input\n"
        "let moved = value.pair\nvalue.count = replacement }\n",
        "module branch_move\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function bad(flag: Bool, value: Pair, other: capability Token) "
        "-> capability Token { "
        "let choice = if flag { value.left } else { other }\nreturn value.right }\n",
        "module match_move\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function bad(flag: Bool, value: Pair, other: capability Token) "
        "-> capability Token { "
        "let choice = match flag { true => value.left, false => other }\n"
        "return value.right }\n",
        "module short_move\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function consume(value: capability Token) -> Bool { return true }\n"
        "function bad(flag: Bool, value: Pair) -> capability Token { "
        "let choice = flag && consume(value.left)\nreturn value.right }\n",
        "module prefix_loan\nrecord Box { value: Text }\n"
        "function clash(left: borrow Box, right: inout Text) -> () {}\n"
        "function bad(value: Box) -> () { var local = value\nclash(local, inout local.value) }\n",
        "module computed_loan\nrecord Pair { value: Text }\n"
        "function make() -> Pair { return Pair { value = \"x\" } }\n"
        "function inspect(value: borrow Text) -> () {}\n"
        "function bad() -> () { inspect(make().value) }\n",
        "module immutable_inout\nfunction set(value: inout Text) -> () {}\n"
        "function bad() -> () { let value = \"x\"\nset(inout value) }\n",
        "module owned_inout\nfunction set(value: inout Text) -> () {}\n"
        "function bad(value: Text) -> () { set(inout value) }\n",
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        CHECK(frontend(&compilation, invalid[index]));
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.ir, &compilation.diagnostics));
        const char *code = index < 6 ? "SOL-OWNERSHIP-001"
            : index == 6 ? "SOL-OWNERSHIP-002"
            : "SOL-OWNERSHIP-004";
        CHECK(has_code(&compilation, code));
        free_compilation(&compilation);
    }
}

static void test_value_semantics_ownership(void) {
    static const char prefix[] =
        "capability Token { function read() -> Int64 effects { pure } }\n"
        "record Slot { count: Int64, callback: function() -> Int64 effects { pure } }\n"
        "function consume(token: capability Token) -> Int64 { return 0 }\n"
        "function swap(left: inout Int64, right: inout Int64) -> () { "
        "let saved = left\nleft = right\nright = saved }\n";
    static const char *const accepted[] = {
        "function same<T>(value: T) -> Bool { let copy = value\n"
        "return copy == value && value == copy }\n"
        "function call() -> Bool { return same(3) }\n",
        "record Point { x: Int64 }\n"
        "function take(point: Point) -> Int64 { return point.x }\n"
        "function reuse() -> Int64 { let point = Point { x = 1 }\n"
        "let first = take(point)\nreturn first + take(point) + point.x }\n",
        "function read(slot: Slot) -> Int64 effects { pure } { "
        "let count = slot.count\nreturn count + slot.count + slot.callback() }\n",
        "function inspect(token: borrow capability Token) -> Int64 effects { pure } "
        "{ return token.read() }\n"
        "function run(token: capability Token) -> Int64 effects { pure } { "
        "let first = inspect(token)\nlet second = inspect(token)\nlet third = token.read()\n"
        "return first + second + third + consume(token) }\n",
        "function good() -> Int64 { var pair = (1, 2)\nswap(inout pair.0, inout pair.1)\n"
        "return pair.0 }\n",
        /* A function value bound to no capability is copyable data: it can
           be called twice, used after a call through a field, read out of a
           record that is used again, and passed on in every iteration. */
        "function twice(f: function(Int64) -> Int64 effects { pure }, x: Int64) -> Int64 "
        "effects { pure } { return f(f(x)) }\n",
        "function read_after_call(slot: Slot) -> Int64 effects { pure } { "
        "let first = slot.callback()\nreturn first + slot.count }\n",
        "function copy_out(slot: Slot) -> Int64 { let copied = slot.callback\n"
        "return slot.count + copied() + slot.callback() }\n",
        "function keep(f: function() -> Int64 effects { pure }) -> Int64 { return 0 }\n"
        "function each(f: function() -> Int64 effects { pure }) -> Int64 { var n = 0\n"
        "while n < 2 decreases { 2 - n } { n += keep(f) + 1 }\nreturn n }\n",
    };
    static const struct {
        const char *body;
        const char *code;
    } rejected[] = {
        {"function bad(token: capability Token) -> Int64 effects { pure } { "
            "let moved = token\nreturn token.read() }\n", "SOL-OWNERSHIP-001"},
        {"function bad(flag: Bool, token: capability Token) -> Int64 { "
            "return match flag { true if consume(token) == 0 => 1, _ => 0 } }\n",
            "SOL-OWNERSHIP-005"},
        {"function bad(token: borrow capability Token) -> Int64 { "
            "return consume(token) }\n", "SOL-OWNERSHIP-004"},
        {"function bad() -> Int64 { var pair = (1, 2)\nswap(inout pair.0, inout pair.0)\n"
            "return pair.0 }\n", "SOL-OWNERSHIP-002"},
    };
    TestCompilation compilation;
    char source[2048];
    for (size_t index = 0; index < sizeof(accepted) / sizeof(accepted[0]); ++index) {
        int written = snprintf(source, sizeof(source), "module value_ok%zu\n%s%s",
            index, prefix, accepted[index]);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        CHECK(compile_ir(&compilation, source));
        free_compilation(&compilation);
    }
    for (size_t index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index) {
        int written = snprintf(source, sizeof(source), "module value_bad%zu\n%s%s",
            index, prefix, rejected[index].body);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        CHECK(!compile_ir(&compilation, source));
        CHECK(has_code(&compilation, rejected[index].code));
        free_compilation(&compilation);
    }
}

static void test_loop_ir_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module loop_ir\n"
        "function count() -> Int64 { var n = 0\nwhile n < 3 decreases { 3 - n } "
            "{ n += 1 }\nreturn n }\n"
        "function initialized() -> Int64 { var value = 0\nloop { value = 7\nbreak }\n"
            "return value }\n"
        "function nested() -> Int64 { var value = 0\nloop { loop { break }\n"
            "value = 9\nbreak }\nreturn value }\n"
        "function forever() -> Int64 effects { diverge } { loop {} }\n"
        "function never_condition() -> Int64 effects { diverge } { var value = 0\n"
            "while { loop {} } {}\nreturn value }\n"));
    SolIrStatement *loop = NULL;
    SolIrStatement *while_statement = NULL;
    SolIrStatement *exit = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind == SOL_IR_STATEMENT_LOOP && loop == NULL) loop = statement;
        if (statement->kind == SOL_IR_STATEMENT_WHILE) while_statement = statement;
        if (statement->kind == SOL_IR_STATEMENT_BREAK) exit = statement;
    }
    CHECK(loop != NULL && while_statement != NULL && exit != NULL);
    if (loop != NULL) {
        CHECK(loop->condition == SOL_IR_NONE && loop->local == SOL_IR_NONE
            && loop->target == SOL_IR_NONE);
    }
    if (exit != NULL) {
        CHECK(exit->expression == SOL_IR_NONE && exit->condition == SOL_IR_NONE
            && exit->target == SOL_IR_NONE && exit->local == SOL_IR_NONE);
    }
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module loop_move\ncapability Token {}\n"
        "function bad(value: capability Token) -> Int64 effects { diverge } "
            "{ loop { let moved = value\ncontinue } }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
    free_compilation(&compilation);

    /* A moved local never gets a value again, not even its own. */
    CHECK(!compile_ir(&compilation,
        "module loop_restore\ncapability Token {}\n"
        "function keep(value: capability Token) -> capability Token "
            "authority { result derives_from value } { var slot = value\n"
            "loop decreases { 1 } { slot = slot\nif true { break } else { continue } }\n"
            "return slot }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
    free_compilation(&compilation);
}

static void test_loop_obligation_ir(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module loop_obligation_ir\n"
        "function valid(value: Int64) -> Bool effects { pure } { return value >= 0 }\n"
        "function noisy(value: Int64) -> Bool effects { panic } { return value >= 0 }\n"
        "function count() -> Int64 requires { true } { var n = 0\nwhile n < 2 "
            "invariant { valid(n), n <= 2 } decreases { 2 - n } "
            "{ n += 1 }\nreturn n }\n"
        "function other() -> () { () }\n"));
    CHECK(compilation.ir.loop_obligation_count == 6);
    SolIrStatementId loop_id = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_WHILE) {
            loop_id = index;
            break;
        }
    }
    CHECK(loop_id != SOL_IR_NONE);
    if (loop_id == SOL_IR_NONE || compilation.ir.loop_obligation_count != 6) {
        free_compilation(&compilation);
        return;
    }
    SolIrStatement *loop = &compilation.ir.statements[loop_id];
    CHECK(loop->loop_obligations.count == 6);
    const SolLoopObligationKind expected[] = {
        SOL_LOOP_OBLIGATION_INVARIANT_ENTRY,
        SOL_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        SOL_LOOP_OBLIGATION_INVARIANT_ENTRY,
        SOL_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
        SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
        SOL_LOOP_OBLIGATION_DECREASES_STRICT,
    };
    for (size_t index = 0; index < 6; ++index) {
        const SolIrLoopObligation *obligation
            = &compilation.ir.loop_obligations[loop->loop_obligations.offset + index];
        CHECK(obligation->kind == expected[index]);
        CHECK(obligation->loop_statement == loop_id);
        CHECK(obligation->callable < compilation.ir.callable_count);
        CHECK(obligation->expression_type
            == compilation.ir.expressions[obligation->expression].type);
        CHECK(compilation.ir.types[obligation->expression_type].kind
            == (index < 4 ? SOL_IR_TYPE_BOOL : SOL_IR_TYPE_INT64));
    }
    SolIrExpressionId copied_expression = compilation.ir.loop_obligations[0].expression;
    compilation.contracts.loop_obligations[0].expression
        = compilation.syntax.expression_count;
    CHECK(compilation.ir.loop_obligations[0].expression == copied_expression);
    free_frontend(&compilation);
    CHECK(memcmp(compilation.ir.source_bytes
            + compilation.ir.loop_obligations[0].span.start,
        "valid(n)", strlen("valid(n)")) == 0);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_terminating_statement_ir(void) {
    const char *source =
        "module terminating_ir\n"
        "function panic_value(message: Text) -> () effects { panic } "
            "{ panic message }\n"
        "function impossible(flag: Bool) -> () "
            "{ while flag invariant { flag } { break }\n"
            "unreachable }\n"
        "function guarded(flag: Bool) -> Int64 effects { panic } "
            "{ require flag else { panic \"required\" }\nreturn 1 }\n"
        "function contracted(flag: Bool) -> () requires { flag } "
            "{ unreachable }\n";
    TestCompilation compilation;
    TestCompilation repeated;
    bool compiled = compile_ir(&compilation, source);
    bool repeated_compiled = compile_ir(&repeated, source);
    CHECK(compiled && repeated_compiled);
    if (!compiled || !repeated_compiled) {
        if (!compiled) sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        if (!repeated_compiled) sol_diagnostics_render_human(stderr,
            &repeated.source, &repeated.diagnostics);
        free_compilation(&compilation);
        free_compilation(&repeated);
        return;
    }
    CHECK(ir_equal(&compilation.ir, &repeated.ir));
    size_t panic_count = 0;
    size_t unreachable_count = 0;
    size_t require_count = 0;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        const SolIrStatement *statement = &compilation.ir.statements[index];
        panic_count += statement->kind == SOL_IR_STATEMENT_PANIC;
        require_count += statement->kind == SOL_IR_STATEMENT_REQUIRE;
        if (statement->kind == SOL_IR_STATEMENT_UNREACHABLE) {
            ++unreachable_count;
            CHECK(statement->expression == SOL_IR_NONE);
        }
    }
    CHECK(panic_count == 2 && unreachable_count == 2 && require_count == 1);
    free_frontend(&compilation);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
    free_compilation(&repeated);
}

/* How many `fails<E>` effects a row has, and whether one of them is for `type`. */
static size_t row_error_count(const SolIr *ir, SolIrSlice row, SolIrTypeId type, bool *found) {
    size_t count = 0;
    for (size_t index = 0; index < row.count; ++index) {
        const SolIrEffect *effect = &ir->effects[row.offset + index];
        if (effect->error_type == SOL_IR_NONE) continue;
        CHECK(strcmp(effect->name, "fails") == 0);
        CHECK(effect->authority_kind == SOL_IR_AUTHORITY_NONE);
        if (effect->error_type == type) *found = true;
        ++count;
    }
    return count;
}

static void test_failure_ir(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module failure_ir\n"
        "enum Problem { low(by: Int64), odd }\n"
        "function check(value: Int64) -> Int64 effects { fails<Problem>, fails<Text> }\n"
        "requires { value < 100 }\n"
        "ensures { result == value }\n"
        "fails {\n"
        "    Problem.low(0 - value) when value < 0\n"
        "    odd\n"
        "    \"seven\" when value == 7\n"
        "    Text\n"
        "}\n"
        "{\n"
        "    if value == 5 { fail \"five\" }\n"
        "    if value == 3 { fail Problem.odd }\n"
        "    return value\n"
        "}\n"
        "function forwards(value: Int64) -> Int64 { return try check(value) }\n"
        "function partial(value: Int64) -> Int64 effects { fails<Text> } "
        "{ return try check(value) recover { Problem => 0 } }\n"
        "function total(value: Int64) -> Int64 effects { pure } "
        "{ return try check(value) recover { low(by) if by > 9 => 9, low(by) => by,"
        "odd => 1, Text => 2 } }\n"
        "function settle(value: Int64) -> Bool effects { fails<Text> } "
        "{ return try check(value) recover { odd => false, v: Int64 => v > 0, "
        "Problem => true } }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    SolIr *ir = &compilation.ir;
    SolIrTypeId text_type = SOL_IR_NONE;
    SolIrTypeId problem_type = SOL_IR_NONE;
    for (size_t index = 0; index < ir->type_count; ++index) {
        if (ir->types[index].kind == SOL_IR_TYPE_TEXT) text_type = index;
        if (ir->types[index].kind == SOL_IR_TYPE_NOMINAL
            && strcmp(ir->definitions[ir->types[index].definition].name, "Problem") == 0) {
            problem_type = index;
        }
    }
    CHECK(text_type != SOL_IR_NONE && problem_type != SOL_IR_NONE);

    /* Declared and inferred error types are effects of the callable. */
    for (size_t index = 0; index < ir->callable_count; ++index) {
        const SolIrCallable *callable = &ir->callables[index];
        bool text = false;
        bool problem = false;
        size_t count = row_error_count(ir, callable->effects, text_type, &text);
        (void)row_error_count(ir, callable->effects, problem_type, &problem);
        if (strcmp(callable->name, "check") == 0
            || strcmp(callable->name, "forwards") == 0) {
            CHECK(count == 2 && text && problem);
        } else if (strcmp(callable->name, "partial") == 0
            || strcmp(callable->name, "settle") == 0) {
            CHECK(count == 1 && text && !problem);
        } else {
            CHECK(strcmp(callable->name, "total") == 0 && count == 0);
        }
    }

    /* Each `try` covers a call that carries both; its arms are for one
       error type each, and a type test matches every error of its type.
       Only the try in settle has an arm that takes the call's result. */
    size_t tries = 0;
    SolIrExpression *settled = NULL;
    for (size_t index = 0; index < ir->expression_count; ++index) {
        SolIrExpression *expression = &ir->expressions[index];
        if (expression->kind != SOL_IR_EXPR_TRY) continue;
        ++tries;
        const SolIrExpression *call = &ir->expressions[expression->as.try_expr.call];
        bool text = false;
        CHECK(call->kind == SOL_IR_EXPR_CALL
            && row_error_count(ir, call->as.call.effects, text_type, &text) == 2 && text);
        SolIrSlice arms = expression->as.try_expr.arms;
        if (arms.count == 3) {
            settled = expression;
            continue;
        }
        CHECK(expression->as.try_expr.success == SOL_IR_NONE);
        CHECK(arms.count == 0 || arms.count == 1 || arms.count == 4);
        for (size_t arm = 0; arm < arms.count; ++arm) {
            const SolIrArm *entry = &ir->arms[ir->arm_ids[arms.offset + arm]];
            const SolIrPattern *pattern = &ir->patterns[entry->pattern];
            if (arms.count == 1) {
                CHECK(pattern->kind == SOL_IR_PATTERN_WILDCARD
                    && pattern->type == problem_type);
            } else if (arm == 3) {
                CHECK(pattern->kind == SOL_IR_PATTERN_WILDCARD
                    && pattern->type == text_type);
            } else {
                CHECK(pattern->kind == SOL_IR_PATTERN_VARIANT
                    && pattern->type == problem_type);
                CHECK((entry->guard != SOL_IR_NONE) == (arm == 0));
            }
        }
    }
    CHECK(tries == 4);

    /* settle: the second arm takes the result; the expression is Bool. */
    CHECK(settled != NULL);
    if (settled != NULL) {
        SolIrSlice arms = settled->as.try_expr.arms;
        SolIrArmId success = ir->arm_ids[arms.offset + 1];
        SolIrExpressionId call = settled->as.try_expr.call;
        CHECK(settled->as.try_expr.success == success);
        CHECK(ir->types[settled->type].kind == SOL_IR_TYPE_BOOL);
        CHECK(ir->types[ir->expressions[call].type].kind == SOL_IR_TYPE_INT64);
        const SolIrPattern *taken = &ir->patterns[ir->arms[success].pattern];
        CHECK(taken->kind == SOL_IR_PATTERN_BINDING);
        CHECK(taken->type == ir->expressions[call].type);
        CHECK(ir->arms[success].guard == SOL_IR_NONE);
        CHECK(ir->patterns[ir->arms[ir->arm_ids[arms.offset]].pattern].type
            == problem_type);
        CHECK(ir->patterns[ir->arms[ir->arm_ids[arms.offset + 2]].pattern].type
            == problem_type);
    }

    size_t fail_statements = 0;
    for (size_t index = 0; index < ir->statement_count; ++index) {
        const SolIrStatement *statement = &ir->statements[index];
        if (statement->kind != SOL_IR_STATEMENT_FAIL) continue;
        ++fail_statements;
        CHECK(statement->expression < ir->expression_count);
        SolIrTypeId type = ir->expressions[statement->expression].type;
        CHECK(type == text_type || type == problem_type);
    }
    CHECK(fail_statements == 2);

    /* requires, ensures, then one obligation per `fails` line: a guard has
       its condition and its error, a pattern line its pattern alone. */
    CHECK(ir->obligation_count == 6);
    SolIrObligation *lines[4] = {NULL, NULL, NULL, NULL};
    SolIrObligation *requirement = NULL;
    size_t line_count = 0;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == SOL_CONTRACT_REQUIRES) requirement = obligation;
        if (obligation->kind != SOL_CONTRACT_FAILS) {
            CHECK(obligation->pattern == SOL_IR_NONE);
            CHECK(obligation->error == SOL_IR_NONE);
            continue;
        }
        if (line_count < 4) lines[line_count] = obligation;
        ++line_count;
        CHECK(!obligation->result_available && obligation->result_type == SOL_IR_NONE);
        CHECK(obligation->snapshots.count == 0);
    }
    CHECK(line_count == 4 && requirement != NULL);
    if (line_count == 4 && requirement != NULL) {
        static const char *const texts[4] = {
            "Problem.low(0 - value) when value < 0", "odd",
            "\"seven\" when value == 7", "Text",
        };
        for (size_t line = 0; line < 4; ++line) {
            SolSpan span = lines[line]->span;
            CHECK(span.end - span.start == strlen(texts[line])
                && memcmp(ir->source_bytes + span.start, texts[line],
                    strlen(texts[line])) == 0);
        }
        for (size_t line = 0; line < 4; line += 2) {
            CHECK(lines[line]->pattern == SOL_IR_NONE);
            CHECK(lines[line]->predicate < ir->expression_count);
            CHECK(lines[line]->error < ir->expression_count);
            CHECK(lines[line + 1]->predicate == SOL_IR_NONE);
            CHECK(lines[line + 1]->error == SOL_IR_NONE);
            CHECK(lines[line + 1]->pattern < ir->pattern_count);
        }
        CHECK(ir->expressions[lines[0]->error].type == problem_type);
        CHECK(ir->expressions[lines[2]->error].type == text_type);
        CHECK(ir->types[ir->expressions[lines[0]->predicate].type].kind
            == SOL_IR_TYPE_BOOL);
        CHECK(ir->patterns[lines[1]->pattern].kind == SOL_IR_PATTERN_VARIANT
            && ir->patterns[lines[1]->pattern].type == problem_type);
        CHECK(ir->patterns[lines[3]->pattern].kind == SOL_IR_PATTERN_WILDCARD
            && ir->patterns[lines[3]->pattern].type == text_type);
    }
    free_compilation(&compilation);
}

static void test_tuple_ir_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module tuple_ir\n"
        "capability Token { function read() -> Int64 effects { token.read<Self> } }\n"
        "function construct() -> (Int64, Bool) { return (1, true,) }\n"
        "function nested(value: ((Int64, Bool), Text)) -> Bool "
        "{ return value.0.1 }\n"
        "function partial(value: (capability Token, Int64)) -> Int64 { "
        "let data = value.1\nreturn value.1 + data }\n"
        "function authority(token: capability Token) -> Int64 "
            "effects { token.read<token> } { let pair = (token, 1)\n"
            "return pair.0.read() }\n"));
    SolIrExpression *tuple = NULL;
    SolIrProjection *projection = NULL;
    SolIrType *tuple_type = NULL;
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        if (compilation.ir.types[index].kind == SOL_IR_TYPE_TUPLE) {
            tuple_type = &compilation.ir.types[index];
            break;
        }
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        if (compilation.ir.expressions[index].kind == SOL_IR_EXPR_TUPLE) {
            tuple = &compilation.ir.expressions[index];
        }
    }
    for (size_t index = 0; index < compilation.ir.projection_count; ++index) {
        if (compilation.ir.projections[index].kind
            == SOL_IR_PROJECTION_TUPLE_FIELD) {
            projection = &compilation.ir.projections[index];
            break;
        }
    }
    CHECK(tuple != NULL && projection != NULL && tuple_type != NULL);
    if (tuple != NULL) {
        CHECK(tuple->type < compilation.ir.type_count
            && compilation.ir.types[tuple->type].kind == SOL_IR_TYPE_TUPLE);
        CHECK(tuple->as.tuple.operands.count == 2);
    }
    if (projection != NULL) {
        CHECK(projection->field == SOL_IR_NONE && projection->index == SOL_IR_NONE);
    }
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module tuple_partial_bad\ncapability Token {}\n"
        "function bad(value: (capability Token, Int64)) -> Int64 { "
        "let moved = value.0\nreturn value.1 }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module tuple_generic_copy\n"
        "function good<T>(value: (T, Int64)) -> Int64 { "
        "let copied = value.0\nlet whole = value\nreturn whole.1 }\n"));
    free_compilation(&compilation);
}

static void test_recursive_pattern_ir_and_guards(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module recursive_patterns\n"
        "record Packet<T> { ignored: Bool, data: (T, Bool) }\n"
        "record Flags { pair: (Bool, Bool) }\n"
        "enum Envelope<T> { wrapped(packet: Packet<T>), empty }\n"
        "function select(value: Envelope<Int64>, gate: Bool) -> Int64 { "
        "return match value { "
        "wrapped(Packet { data = (number, true) }) if gate => number,"
        "wrapped(Packet { data = (number, true), ignored = _ }) => number + 1,"
        "_ => 0 } }\n"
        "function flags(value: Flags) -> Bool { return match value { "
        "Flags { pair = (left, right) } => left && right } }\n"
        "enum List { nil, cons(tail: List) }\n"
        "function list(value: List, gate: Bool) -> Int64 { return match value { "
        "nil => 0, cons(_) if gate => 1, cons(_) => 2 } }\n"
        "function effectful() -> Bool effects { panic } { panic \"effect\" }\n"
        "function call_effect() -> Bool effects { panic } { return effectful() }\n"
        "function raise(value: Bool) -> Bool effects { fails<Bool> } { "
        "if value { fail value }\nreturn value }\n"
        "function propagate(value: Bool) -> Bool effects { fails<Bool> } { "
        "return try raise(value) }\n"
        "function imperative(flag: Bool) -> Bool { return if flag { "
        "var changed = false\nchanged = true\nchanged } else { false } }\n");
    if (!compiled) sol_diagnostics_render_human(stderr, &compilation.source,
        &compilation.diagnostics);
    CHECK(compiled);
    if (!compiled) {
        free_compilation(&compilation);
        return;
    }
    bool kinds[SOL_IR_PATTERN_TUPLE + 1] = {false};
    SolIrPattern *record = NULL;
    SolIrPattern *tuple = NULL;
    SolIrPattern *variant = NULL;
    SolIrArm *guarded = NULL;
    for (size_t index = 0; index < compilation.ir.pattern_count; ++index) {
        SolIrPattern *pattern = &compilation.ir.patterns[index];
        kinds[pattern->kind] = true;
        if (pattern->kind == SOL_IR_PATTERN_RECORD && record == NULL) record = pattern;
        if (pattern->kind == SOL_IR_PATTERN_TUPLE && tuple == NULL) tuple = pattern;
        if (pattern->kind == SOL_IR_PATTERN_VARIANT && variant == NULL) variant = pattern;
    }
    for (size_t index = 0; index < compilation.ir.arm_count; ++index) {
        if (compilation.ir.arms[index].guard != SOL_IR_NONE
            && compilation.ir.arms[index].bindings.count == 1) {
            guarded = &compilation.ir.arms[index];
        }
    }
    CHECK(record != NULL && tuple != NULL && variant != NULL && guarded != NULL);
    CHECK(kinds[SOL_IR_PATTERN_WILDCARD] && kinds[SOL_IR_PATTERN_BOOL]
        && kinds[SOL_IR_PATTERN_BINDING] && kinds[SOL_IR_PATTERN_VARIANT]
        && kinds[SOL_IR_PATTERN_RECORD] && kinds[SOL_IR_PATTERN_TUPLE]);
    CHECK(record == NULL || record->children.count == 1);
    CHECK(tuple == NULL || tuple->children.count == 2);
    CHECK(guarded == NULL || guarded->bindings.count == 1);
    free_frontend(&compilation);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);

    static const char *const guard_moves[] = {
        "function outer_true(value: Hold, box: Box) -> Bool { "
        "return match value { one(_) if consume(box, true) => consume(box, true),"
        "one(_) => false } }\n",
        "function outer_false(value: Hold, box: Box) -> Bool { "
        "return match value { one(_) if consume(box, false) => true,"
        "one(_) => consume(box, true) } }\n",
    };
    for (size_t index = 0; index < sizeof(guard_moves) / sizeof(guard_moves[0]); ++index) {
        char source[1024];
        int written = snprintf(source, sizeof(source),
            "module guard_move\ncapability Token {}\n"
            "record Box { value: capability Token }\n"
            "enum Hold { one(item: Box) }\n"
            "function consume(value: Box, result: Bool) -> Bool { return result }\n%s",
            guard_moves[index]);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        CHECK(!compile_ir(&compilation, source));
        CHECK(has_code(&compilation, "SOL-OWNERSHIP-005"));
        free_compilation(&compilation);
    }
}

static void test_recursive_uninhabited_ir_coverage(void) {
    static const char source[] =
        "module recursive_uninhabited_ir\n"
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
    CHECK(compile_ir(&compilation, source));
    size_t empty_matches = 0;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind == SOL_IR_EXPR_MATCH
            && expression->as.match_expr.arms.count == 0) {
            CHECK(compilation.ir.types[expression->type].kind == SOL_IR_TYPE_NEVER);
            ++empty_matches;
        }
    }
    CHECK(empty_matches == 4);
    free_compilation(&compilation);
}

int main(void) {
    test_geometric_growth();
    test_complete_ir_and_lifetime();
    test_classified_calls_contract();
    test_variants_nested_arenas_and_evidence();
    test_context_probes_and_escapes();
    test_generic_metadata_and_cycles();
    test_builtin_context_and_propagation_rejection();
    test_record_resolution_and_malformed_rejection();
    test_package_file_lifetime();
    test_frontend_shape_rejections();
    test_release_gate_domains();
    test_affine_ownership();
    test_block_result_propagation();
    test_mutable_assignment_ir_and_ownership();
    test_typed_var_and_compound_ir();
    test_place_representation();
    test_projected_ownership();
    test_value_semantics_ownership();
    test_loop_ir_and_ownership();
    test_loop_obligation_ir();
    test_terminating_statement_ir();
    test_failure_ir();
    test_tuple_ir_and_ownership();
    test_recursive_pattern_ir_and_guards();
    test_recursive_uninhabited_ir_coverage();
    if (failures != 0) fprintf(stderr, "%d IR test failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
