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
        || left->unreachable_obligation_count
            != right->unreachable_obligation_count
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
            left->loop_obligation_count * sizeof(*left->loop_obligations))
        || !memory_equal(left->unreachable_obligations,
            right->unreachable_obligations,
            left->unreachable_obligation_count
                * sizeof(*left->unreachable_obligations))) {
        return false;
    }
    for (size_t index = 0; index < left->definition_count; ++index) {
        if (left->definitions[index].semantic_id.high
                != right->definitions[index].semantic_id.high
            || left->definitions[index].semantic_id.low
                != right->definitions[index].semantic_id.low
            || left->definitions[index].open != right->definitions[index].open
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
            || a->region_label_span.start != b->region_label_span.start
            || a->region_label_span.end != b->region_label_span.end
            || a->loop_obligations.offset != b->loop_obligations.offset
            || a->loop_obligations.count != b->loop_obligations.count
            || a->unreachable_obligations.offset
                != b->unreachable_obligations.offset
            || a->unreachable_obligations.count
                != b->unreachable_obligations.count
            || ((a->region_label == NULL) != (b->region_label == NULL))
            || (a->region_label != NULL
                && strcmp(a->region_label, b->region_label) != 0)) return false;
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
            "{ return { let picked = match choice { yes(item) => item, no => value } "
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
    CHECK(sol_ir_validate(&compilation.ir, &compilation.diagnostics));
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
    CHECK(sol_ir_validate(&left.ir, &left.diagnostics));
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
        "function probe() -> Option<Int64> { { let unrelated = 1 Option.none } }\n"
        "function wrapped() -> Wrapped { return Wrapped(Option.none) }\n"
        "function matched(flag: Bool) -> Option<Int64> "
        "{ return match flag { true => Option.none false => Option.some(1) } }\n"
        "function raises() -> Int64 effects { fails<Failure> } { fail Failure.bad }\n"
        "function failed() -> Int64 effects { fails<Failure> } { try raises() return 1 }\n"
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
    CHECK(sol_ir_validate(&compilation.ir, &compilation.diagnostics));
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

static void test_classified_calls_handler_contract(void) {
    static const char text[] =
        "module metadata\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } { return \"x\" } }\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "function render(value: Int64) -> Text effects { pure } ensures { result == result } { return value.show() }\n"
        "function retained(value: Int64) -> Int64 "
        "ensures { result == old(value) } { return value }\n"
        "function handled(source: capability Read, mock: capability Mock) -> Int64 effects { pure } "
        "{ return handle service.read<source> with mock { source.read() } }\n";
    TestCompilation compilation;
    CHECK(compile_ir(&compilation, text));
    bool method = false;
    bool capability = false;
    bool handler = false;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        method = method || (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_METHOD
            && expression->as.call.callable != SOL_IR_NONE);
        capability = capability || (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_CAPABILITY);
        handler = handler || (expression->kind == SOL_IR_EXPR_HANDLE
            && expression->as.handler.source != SOL_IR_NONE
            && expression->as.handler.provider_callable != SOL_IR_NONE);
    }
    CHECK(method);
    CHECK(capability);
    CHECK(handler);
    CHECK(compilation.ir.obligation_count == 2);
    CHECK(compilation.ir.snapshot_count == 1);
    if (compilation.ir.obligation_count == 2) {
        SolIrObligation saved = compilation.ir.obligations[0];
        compilation.ir.obligations[0].result_available = false;
        compilation.ir.obligations[0].result_type = SOL_IR_NONE;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.obligations[0] = saved;
        /* Only a `fails` line has an error pattern. */
        compilation.ir.obligations[0].pattern = 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.obligations[0] = saved;
        compilation.ir.obligations[0].kind = SOL_CONTRACT_FAILS;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.obligations[0] = saved;
    }
    if (compilation.ir.snapshot_count == 1) {
        SolObligationId owner = compilation.ir.snapshots[0].obligation;
        compilation.ir.snapshots[0].obligation = owner == 0 ? 1 : 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.snapshots[0].obligation = owner;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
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
        "{ let value = if flag { Option.some(1) } else { Option.none } return value }\n"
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
        "module ambiguous\nfunction bad() -> Int64 { let value = Option.none return 1 }\n"));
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
        "module builtin_head\nfunction bad() -> Int64 { let value = ok return 1 }\n"));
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
    SolIr forged = compilation.ir;
    forged.fields = NULL;
    CHECK(!sol_ir_validate(&forged, &diagnostics));
    sol_diagnostics_free(&diagnostics);
    sol_diagnostics_init(&diagnostics);
    SolIrField *saved_fields = compilation.ir.fields;
    compilation.ir.fields[0].owner = 1;
    CHECK(!sol_ir_validate(&compilation.ir, &diagnostics));
    compilation.ir.fields[0].owner = 0;
    CHECK(saved_fields == compilation.ir.fields);
    sol_diagnostics_free(&diagnostics);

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
    CHECK(sol_ir_validate(&ir, &diagnostics));
    CHECK(ir.file_count == 7);
    for (size_t index = 0; index < ir.file_count; ++index) {
        CHECK(ir.files[index].path != NULL);
        CHECK(ir.files[index].aggregate_start <= ir.files[index].aggregate_end);
    }
    sol_ir_free(&ir);
    sol_diagnostics_free(&diagnostics);
}

static void test_forged_ir_domains(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module forged_domains\nenum Choice { yes(value: Int64), no }\n"
        "function value(choice: Choice) -> Int64 { return match choice { yes(value) => { value }, no => 0 } }\n"));
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    if (compilation.ir.statement_id_count != 0) {
        SolIrStatementId saved = compilation.ir.statement_ids[0];
        compilation.ir.statement_ids[0] = compilation.ir.statement_count;
        CHECK(!sol_ir_validate(&compilation.ir, &diagnostics));
        compilation.ir.statement_ids[0] = saved;
    }
    sol_diagnostics_free(&diagnostics);
    sol_diagnostics_init(&diagnostics);
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_CALL) continue;
        SolIrSlice saved = expression->as.call.type_arguments;
        expression->as.call.type_arguments = (SolIrSlice){
            .offset = compilation.ir.type_id_count,
            .count = 1,
        };
        CHECK(!sol_ir_validate(&compilation.ir, &diagnostics));
        expression->as.call.type_arguments = saved;
        break;
    }
    sol_diagnostics_free(&diagnostics);
    sol_diagnostics_init(&diagnostics);
    if (compilation.ir.arm_id_count != 0) {
        SolIrArmId saved = compilation.ir.arm_ids[0];
        compilation.ir.arm_ids[0] = compilation.ir.arm_count;
        CHECK(!sol_ir_validate(&compilation.ir, &diagnostics));
        compilation.ir.arm_ids[0] = saved;
    }
    sol_diagnostics_free(&diagnostics);
    sol_diagnostics_init(&diagnostics);
    if (compilation.ir.root_count != 0) {
        SolIrLocalId saved = compilation.ir.roots[0];
        compilation.ir.roots[0] = compilation.ir.local_count;
        CHECK(!sol_ir_validate(&compilation.ir, &diagnostics));
        compilation.ir.roots[0] = saved;
    }
    sol_diagnostics_free(&diagnostics);
    free_compilation(&compilation);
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

static bool validate_rejected(SolIr *ir) {
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    bool rejected = !sol_ir_validate(ir, &diagnostics);
    sol_diagnostics_free(&diagnostics);
    return rejected;
}

static void check_call_operand_rejections(SolIr *ir, SolIrExpression *call) {
    SolIrSlice saved = call->as.call.operands;
    if (saved.count != 0) {
        call->as.call.operands.count = saved.count - 1;
        CHECK(validate_rejected(ir));
        call->as.call.operands = saved;
        SolIrExpressionId value = ir->operands[saved.offset].value;
        ir->operands[saved.offset].value = ir->expression_count;
        CHECK(validate_rejected(ir));
        ir->operands[saved.offset].value = value;
        size_t formal = ir->operands[saved.offset].formal;
        ir->operands[saved.offset].formal = formal == 0 ? 1 : 0;
        CHECK(validate_rejected(ir));
        ir->operands[saved.offset].formal = formal;
    }
    size_t forged_count = ir->operand_count + saved.count + 1;
    SolIrOperand *extra = malloc(forged_count * sizeof(*extra));
    CHECK(extra != NULL);
    if (extra == NULL) return;
    memcpy(extra, ir->operands, ir->operand_count * sizeof(*extra));
    SolIr forged = *ir;
    forged.operands = extra;
    forged.operand_count = forged_count;
    forged.expressions = malloc(ir->expression_count * sizeof(*forged.expressions));
    CHECK(forged.expressions != NULL);
    if (forged.expressions != NULL) {
        memcpy(forged.expressions, ir->expressions,
            ir->expression_count * sizeof(*forged.expressions));
        size_t call_id = (size_t)(call - ir->expressions);
        forged.expressions[call_id].as.call.operands
            = (SolIrSlice){.offset = ir->operand_count, .count = saved.count + 1};
        for (size_t index = 0; index < saved.count; ++index) {
            extra[ir->operand_count + index] = ir->operands[saved.offset + index];
        }
        extra[ir->operand_count + saved.count]
            = (SolIrOperand){.formal = saved.count, .value = 0};
        CHECK(validate_rejected(&forged));
        free(forged.expressions);
    }
    free(extra);
}

static void test_exact_validation_findings(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module callback_domain\n"
        "function apply(callback: function(Int64) -> Int64 effects { pure }) -> Int64 "
        "{ return callback(1) }\n"));
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *call = &compilation.ir.expressions[index];
        if (call->kind != SOL_IR_EXPR_CALL
            || call->as.call.kind != SOL_IR_CALL_CALLBACK) continue;
        SolIrExpressionId saved_callee = call->as.call.callee;
        call->as.call.callee = compilation.ir.expression_count;
        CHECK(validate_rejected(&compilation.ir));
        call->as.call.callee = saved_callee;
        SolIrTypeId saved_type = compilation.ir.expressions[saved_callee].type;
        compilation.ir.expressions[saved_callee].type = compilation.ir.type_count;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.expressions[saved_callee].type = saved_type;
        SolIrTypeId non_function = SOL_IR_NONE;
        for (size_t type = 0; type < compilation.ir.type_count; ++type) {
            if (compilation.ir.types[type].kind == SOL_IR_TYPE_INT64) {
                non_function = type;
                break;
            }
        }
        CHECK(non_function != SOL_IR_NONE);
        if (non_function != SOL_IR_NONE) {
            compilation.ir.expressions[saved_callee].type = non_function;
            CHECK(validate_rejected(&compilation.ir));
            compilation.ir.expressions[saved_callee].type = saved_type;
        }
        break;
    }
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module record_domain\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "record Other { value: Int64 }\n"
        "function make() -> Pair { return Pair { left = 1, right = 2 } }\n"));
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *record = &compilation.ir.expressions[index];
        if (record->kind != SOL_IR_EXPR_RECORD
            || compilation.ir.definitions[record->as.record.definition].kind
                != SOL_IR_DEFINITION_RECORD) continue;
        SolIrSlice fields = record->as.record.fields;
        CHECK(fields.count == 2);
        SolIrOperand *first = &compilation.ir.operands[fields.offset];
        SolIrOperand *second = &compilation.ir.operands[fields.offset + 1];
        SolIrExpressionId saved_value = first->value;
        first->value = compilation.ir.expression_count;
        CHECK(validate_rejected(&compilation.ir));
        first->value = saved_value;
        size_t saved_formal = first->formal;
        first->formal = compilation.ir.field_count;
        CHECK(validate_rejected(&compilation.ir));
        first->formal = 2;
        CHECK(validate_rejected(&compilation.ir));
        first->formal = second->formal;
        CHECK(validate_rejected(&compilation.ir));
        first->formal = saved_formal;
        size_t saved_second = second->formal;
        second->formal = first->formal;
        first->formal = saved_second;
        CHECK(validate_rejected(&compilation.ir));
        first->formal = saved_formal;
        second->formal = saved_second;
        record->as.record.fields.count = 1;
        CHECK(validate_rejected(&compilation.ir));
        record->as.record.fields = fields;
        break;
    }
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module parameter_domains\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 { function show(self: Self) -> Text effects { pure } "
        "{ return \"ok\" } }\n"
        "function generic<T: Show>(value: T) -> T { return value }\n"
        "function effectful<effects E>(callback: function() -> Int64 effects E) -> Int64 "
        "effects { E } { return callback() }\n"
        "function untouched<effects F>(callback: function() -> Int64 effects F) -> Int64 "
        "effects { F } { return callback() }\n"));
    bool retained_tail = false;
    bool callback_tail = false;
    SolIrEffectParameterId foreign_tail = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.effect_parameter_count; ++index) {
        if (strcmp(compilation.ir.effect_parameters[index].name, "F") == 0) {
            foreign_tail = index;
        }
    }
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        SolIrCallable *callable = &compilation.ir.callables[index];
        if (strcmp(callable->name, "effectful") == 0) {
            retained_tail = callable->effect_parameter < compilation.ir.effect_parameter_count
                && strcmp(compilation.ir.effect_parameters[callable->effect_parameter].name,
                    "E") == 0;
        }
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_CALLBACK) {
            callback_tail = expression->as.call.effect_parameter
                < compilation.ir.effect_parameter_count;
            SolIrEffectParameterId saved = expression->as.call.effect_parameter;
            expression->as.call.effect_parameter = compilation.ir.effect_parameter_count;
            CHECK(validate_rejected(&compilation.ir));
            if (foreign_tail != SOL_IR_NONE && saved != foreign_tail) {
                expression->as.call.effect_parameter = foreign_tail;
                CHECK(validate_rejected(&compilation.ir));
            }
            expression->as.call.effect_parameter = saved;
        }
    }
    CHECK(retained_tail);
    CHECK(callback_tail);
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        if (compilation.ir.types[index].effect_parameter == SOL_IR_NONE) continue;
        SolIrEffectParameterId saved = compilation.ir.types[index].effect_parameter;
        compilation.ir.types[index].effect_parameter = compilation.ir.effect_parameter_count;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.types[index].effect_parameter = saved;
        break;
    }
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        if (compilation.ir.callables[index].effect_parameter == SOL_IR_NONE) continue;
        SolIrEffectParameterId saved = compilation.ir.callables[index].effect_parameter;
        compilation.ir.callables[index].effect_parameter = compilation.ir.effect_parameter_count;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.callables[index].effect_parameter = saved;
        break;
    }
    SolIr forged = compilation.ir;
    forged.generic_parameters = NULL;
    CHECK(validate_rejected(&forged));
    forged = compilation.ir;
    forged.effect_parameters = NULL;
    CHECK(validate_rejected(&forged));
    if (compilation.ir.generic_parameter_count != 0) {
        SolIrGenericParameter *parameter = &compilation.ir.generic_parameters[0];
        size_t saved_owner = parameter->owner;
        parameter->owner = 0;
        CHECK(validate_rejected(&compilation.ir));
        parameter->owner = saved_owner;
        size_t saved_ordinal = parameter->ordinal;
        parameter->ordinal = 1;
        CHECK(validate_rejected(&compilation.ir));
        parameter->ordinal = saved_ordinal;
    }
    if (compilation.ir.effect_parameter_count != 0) {
        SolIrEffectParameter *parameter = &compilation.ir.effect_parameters[0];
        size_t saved_owner = parameter->owner;
        parameter->owner = 0;
        CHECK(validate_rejected(&compilation.ir));
        parameter->owner = saved_owner;
        size_t saved_ordinal = parameter->ordinal;
        parameter->ordinal = 1;
        CHECK(validate_rejected(&compilation.ir));
        parameter->ordinal = saved_ordinal;
    }
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        SolIrCallable *callable = &compilation.ir.callables[index];
        SolIrDefinition *owner = &compilation.ir.definitions[callable->owner];
        if (owner->generic_parameters.count != 0) {
            SolIrSlice saved = callable->generic_parameters;
            callable->generic_parameters = (SolIrSlice){0};
            CHECK(validate_rejected(&compilation.ir));
            callable->generic_parameters = saved;
            break;
        }
    }
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        SolIrCallable *callable = &compilation.ir.callables[index];
        SolIrDefinition *owner = &compilation.ir.definitions[callable->owner];
        if (owner->effect_parameters.count != 0) {
            SolIrSlice saved = callable->effect_parameters;
            callable->effect_parameters = (SolIrSlice){0};
            CHECK(validate_rejected(&compilation.ir));
            callable->effect_parameters = saved;
            break;
        }
    }
    free_compilation(&compilation);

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
        "capability Wrapper derives_from source: capability Root {}\n"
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
        if (expression->kind == SOL_IR_EXPR_CALL) {
            seen[expression->as.call.kind] = true;
            check_call_operand_rejections(&compilation.ir, expression);
        } else if (expression->kind == SOL_IR_EXPR_RECORD
            && compilation.ir.definitions[expression->as.record.definition].kind
                == SOL_IR_DEFINITION_CAPABILITY) {
            SolIrSlice saved = expression->as.record.fields;
            CHECK(saved.count == 1);
            expression->as.record.fields.count = 0;
            CHECK(validate_rejected(&compilation.ir));
            expression->as.record.fields = saved;
            SolIrExpressionId value = compilation.ir.operands[saved.offset].value;
            compilation.ir.operands[saved.offset].value = compilation.ir.expression_count;
            CHECK(validate_rejected(&compilation.ir));
            compilation.ir.operands[saved.offset].value = value;
            size_t formal = compilation.ir.operands[saved.offset].formal;
            compilation.ir.operands[saved.offset].formal = 1;
            CHECK(validate_rejected(&compilation.ir));
            compilation.ir.operands[saved.offset].formal = formal;
            expression->as.record.fields.count = 2;
            CHECK(validate_rejected(&compilation.ir));
            expression->as.record.fields = saved;
        }
    }
    for (size_t kind = 0; kind <= SOL_IR_CALL_DISTINCT_CONSTRUCTOR; ++kind) {
        CHECK(seen[kind]);
    }
    free_compilation(&compilation);
}

static void test_exact_member_table_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module member_ownership\n"
        "capability PairCap {\n"
        "    function first() -> Bool effects { pure }\n"
        "    function second() -> Bool effects { pure }\n"
        "}\n"
        "trait Pair {\n"
        "    function first(self: Self) -> Bool effects { pure }\n"
        "    function second(self: Self) -> Bool effects { pure }\n"
        "}\n"
        "implementation Pair for Bool {\n"
        "    function first(self: Self) -> Bool effects { pure } { return self }\n"
        "    function second(self: Self) -> Bool effects { pure } { return self }\n"
        "}\n"));
    SolIrDefinitionId owners[3] = {SOL_IR_NONE, SOL_IR_NONE, SOL_IR_NONE};
    for (size_t definition = 0; definition < compilation.ir.definition_count;
        ++definition) {
        SolIrDefinitionKind kind = compilation.ir.definitions[definition].kind;
        if (kind == SOL_IR_DEFINITION_CAPABILITY) owners[0] = definition;
        else if (kind == SOL_IR_DEFINITION_TRAIT) owners[1] = definition;
        else if (kind == SOL_IR_DEFINITION_IMPLEMENTATION) owners[2] = definition;
    }
    for (size_t owner_index = 0; owner_index < 3; ++owner_index) {
        CHECK(owners[owner_index] != SOL_IR_NONE);
        if (owners[owner_index] == SOL_IR_NONE) continue;
        SolIrDefinition *owner = &compilation.ir.definitions[owners[owner_index]];
        CHECK(owner->members.count == 2);
        if (owner->members.count != 2) continue;
        SolIrSlice saved = owner->members;
        owner->members = (SolIrSlice){0};
        CHECK(validate_rejected(&compilation.ir));
        owner->members = saved;

        SolIrCallableId second
            = compilation.ir.members[saved.offset + 1].callable;
        compilation.ir.members[saved.offset + 1].callable
            = compilation.ir.members[saved.offset].callable;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.members[saved.offset + 1].callable = second;

        SolIrDefinitionId foreign_owner = owners[(owner_index + 1) % 3];
        CHECK(foreign_owner != SOL_IR_NONE);
        if (foreign_owner != SOL_IR_NONE) {
            SolIrCallableId first = compilation.ir.members[saved.offset].callable;
            SolIrSlice foreign = compilation.ir.definitions[foreign_owner].members;
            compilation.ir.members[saved.offset].callable
                = compilation.ir.members[foreign.offset].callable;
            CHECK(validate_rejected(&compilation.ir));
            compilation.ir.members[saved.offset].callable = first;
        }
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
        "function copies(value: Pair) -> Text { let first = value return value.right }\n"
        "function two(first: Int64, second: Int64) -> Int64 { return first + second }\n"
        "function unpack(value: Payload) -> Int64 "
        "{ return match value { pair(left, right) => left + right } }\n"
        "function repeated(clock: capability Clock) -> Int64 effects { pure } "
        "{ let first = clock.read() return clock.read() + first }\n"
        "function scope(clock: capability Clock) -> capability Clock "
        "{ let outer = { let inner = clock inner } return outer }\n"));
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

    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        SolIrCallable *callable = &compilation.ir.callables[index];
        if (strcmp(callable->name, "two") != 0) continue;
        CHECK(callable->parameters.count == 2);
        SolIrLocalId saved = compilation.ir.roots[callable->parameters.offset + 1];
        compilation.ir.roots[callable->parameters.offset + 1]
            = compilation.ir.roots[callable->parameters.offset];
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.roots[callable->parameters.offset + 1] = saved;
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_BINARY) continue;
        SolIrExpressionId saved = expression->as.binary.right;
        expression->as.binary.right = expression->as.binary.left;
        CHECK(validate_rejected(&compilation.ir));
        expression->as.binary.right = saved;
        break;
    }
    for (size_t index = 0; index < compilation.ir.arm_count; ++index) {
        SolIrArm *arm = &compilation.ir.arms[index];
        if (arm->bindings.count != 2) continue;
        SolIrLocalId saved = compilation.ir.roots[arm->bindings.offset + 1];
        compilation.ir.roots[arm->bindings.offset + 1]
            = compilation.ir.roots[arm->bindings.offset];
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.roots[arm->bindings.offset + 1] = saved;
        break;
    }
    SolIrLocalId inner = SOL_IR_NONE;
    SolIrLocalId outer = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.local_count; ++index) {
        if (strcmp(compilation.ir.locals[index].name, "inner") == 0) inner = index;
        if (strcmp(compilation.ir.locals[index].name, "outer") == 0) outer = index;
    }
    CHECK(inner != SOL_IR_NONE && outer != SOL_IR_NONE);
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_PLACE
            || compilation.ir.places[expression->as.place].root_kind
                != SOL_IR_PLACE_ROOT_LOCAL
            || compilation.ir.places[expression->as.place].local != outer) continue;
        compilation.ir.places[expression->as.place].local = inner;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.places[expression->as.place].local = outer;
        break;
    }
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind != SOL_IR_STATEMENT_LET || statement->local != outer) continue;
        statement->local = inner;
        CHECK(validate_rejected(&compilation.ir));
        statement->local = outer;
        break;
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->local_use == SOL_IR_LOCAL_USE_SHARED
            || expression->local_use == SOL_IR_LOCAL_USE_EXCLUSIVE) {
            SolIrLocalUse saved = expression->local_use;
            expression->local_use = SOL_IR_LOCAL_USE_MOVE;
            CHECK(validate_rejected(&compilation.ir));
            expression->local_use = (SolIrLocalUse)(SOL_IR_LOCAL_USE_EXCLUSIVE + 1);
            CHECK(validate_rejected(&compilation.ir));
            expression->local_use = saved;
            break;
        }
    }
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
    for (size_t index = 0; index < compilation.ir.operand_count; ++index) {
        if (compilation.ir.operands[index].access != SOL_ACCESS_SHARED) continue;
        SolAccessMode saved = compilation.ir.operands[index].access;
        compilation.ir.operands[index].access = SOL_ACCESS_OWNED;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.operands[index].access = saved;
        break;
    }
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        SolIrType *type = &compilation.ir.types[index];
        if (type->kind != SOL_IR_TYPE_FUNCTION || type->parameter_count == 0) continue;
        size_t access = type->parameter_access_offset;
        SolAccessMode saved = compilation.ir.accesses[access];
        compilation.ir.accesses[access]
            = (SolAccessMode)(SOL_ACCESS_EXCLUSIVE + 1);
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.accesses[access] = saved;
        break;
    }
    free_compilation(&compilation);

    const struct { const char *source; const char *code; } borrow_invalid[] = {
        {
            "module borrow_conflict\n"
            "capability Token { function read() -> Int64 effects { pure } }\n"
            "function clash(left: inout capability Token, "
            "right: borrow capability Token) -> Int64 { return 0 }\n"
            "function bad(value: capability Token) -> Int64 "
            "{ var local = value return clash(local, local) }\n",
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
            "function bad(value: Text) -> Int64 { var local = value "
            "return clash(local, local) }\n",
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
            "{ return 0 inspect(if flag { left } else { right }) }\n",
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
            "{ return exclusive(value) }\n",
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
        "{ let alias = clock return clock.read() }\n",
        "module moved_operation\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function bad(clock: capability Clock) -> Int64 effects { pure } "
        "{ let operation = clock.read let first = operation() return operation() + first }\n",
        "module branch_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Int64 { return 0 }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let choice = if flag { consume(clock) } else { 0 } return clock.read() }\n",
        "module match_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Int64 { return 0 }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let choice = match flag { true => consume(clock) false => 0 } "
        "return clock.read() }\n",
        "module short_join\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function consume(value: capability Clock) -> Bool { return false }\n"
        "function bad(flag: Bool, clock: capability Clock) -> Int64 effects { pure } "
        "{ let result = flag && consume(clock) return clock.read() }\n",
        "module aggregate_move\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "record Holder { clock: capability Clock }\n"
        "function bad(value: Holder) -> Holder "
        "{ let alias = value return value }\n",
        "module generic_move\n"
        "record Box<T> { value: T }\n"
        "function bad<T>(value: Box<T>) -> Box<T> "
        "{ let alias = value return value }\n",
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
        "{ if flag { return clock } else { () } return clock }\n"));
    free_compilation(&compilation);
}

static void test_region_cleanup_metadata(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module region_ir\n"
        "enum Payload { item(value: Text) }\n"
        "function first(input: Text, payload: Payload) -> () { "
        "region outer { let a = input region inner { let b = input } } "
        "match payload { item(text) => () } }\n"
        "function second() -> () { let foreign = \"x\" }\n"));
    SolIrExpression *block = NULL;
    SolIrStatement *region = NULL;
    SolIrArm *arm = NULL;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *candidate = &compilation.ir.expressions[index];
        if (candidate->kind == SOL_IR_EXPR_BLOCK
            && candidate->as.block.cleanup.count == 1 && block == NULL) block = candidate;
    }
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_REGION) {
            region = &compilation.ir.statements[index];
            break;
        }
    }
    for (size_t index = 0; index < compilation.ir.arm_count; ++index) {
        if (compilation.ir.arms[index].cleanup.count != 0) {
            arm = &compilation.ir.arms[index];
            break;
        }
    }
    CHECK(block != NULL && region != NULL && arm != NULL);
    if (block != NULL) {
        SolIrLocalId saved = compilation.ir.cleanup_locals[
            block->as.block.cleanup.offset];
        compilation.ir.cleanup_locals[block->as.block.cleanup.offset] = SOL_IR_NONE;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.cleanup_locals[block->as.block.cleanup.offset] = saved;
        SolIrSlice saved_slice = block->as.block.cleanup;
        block->as.block.cleanup.count = 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        block->as.block.cleanup = saved_slice;
    }
    if (arm != NULL) {
        SolIrLocalId saved = compilation.ir.cleanup_locals[arm->cleanup.offset];
        compilation.ir.cleanup_locals[arm->cleanup.offset] = SOL_IR_NONE;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.cleanup_locals[arm->cleanup.offset] = saved;
    }
    if (region != NULL) {
        char *saved_label = region->region_label;
        region->region_label = NULL;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        region->region_label = saved_label;
        SolIrExpressionId saved_body = region->expression;
        region->expression = 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        region->expression = saved_body;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module region_result_propagation\n"
        "capability Token {}\n"
        "function checked(value: capability Token) -> capability Token "
        "effects { fails<Text> } { return value }\n"
        "function pass(value: capability Token) "
        "-> Int64 effects { fails<Text> } { region temporary { "
        "let token = try checked(value) } return 1 }\n"));
    free_compilation(&compilation);
}

static void test_mutable_assignment_ir_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module mutable_ir\n"
        "capability Token {}\n"
        "function update(flag: Bool) -> Int64 { var value = 1 "
        "if flag { let moved = value } else { () } value = 2 return value }\n"
        "function self_update(value: capability Token) -> Int64 { var slot = value "
        "slot = slot return 0 }\n"
        "function declaration_order() -> Int64 { var first = 1 first = 2 "
        "var later = 3 return later }\n"));
    SolIrStatement *assignment = NULL;
    SolIrStatement *later_let = NULL;
    SolIrStatement *later_return = NULL;
    SolIrExpression *block = NULL;
    SolIrExpression *order_block = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && strcmp(compilation.ir.locals[compilation.ir.places[
                compilation.ir.expressions[statement->target].as.place].local].name,
                "first") == 0) {
            assignment = statement;
        } else if (statement->kind == SOL_IR_STATEMENT_LET
            && strcmp(compilation.ir.locals[statement->local].name, "later") == 0) {
            later_let = statement;
        } else if (statement->kind == SOL_IR_STATEMENT_RETURN
            && compilation.ir.expressions[statement->expression].kind == SOL_IR_EXPR_PLACE
            && strcmp(compilation.ir.locals[
                compilation.ir.places[compilation.ir.expressions[
                    statement->expression].as.place].local].name,
                "later") == 0) {
            later_return = statement;
        }
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        if (compilation.ir.expressions[index].kind == SOL_IR_EXPR_BLOCK
            && compilation.ir.expressions[index].as.block.cleanup.count == 1) {
            block = &compilation.ir.expressions[index];
        }
    }
    for (size_t index = 0; assignment != NULL && index < compilation.ir.expression_count;
        ++index) {
        SolIrExpression *candidate = &compilation.ir.expressions[index];
        if (candidate->kind != SOL_IR_EXPR_BLOCK) continue;
        for (size_t statement = 0; statement < candidate->as.block.statements.count;
            ++statement) {
            SolIrStatementId id = compilation.ir.statement_ids[
                candidate->as.block.statements.offset + statement];
            if (&compilation.ir.statements[id] == assignment) order_block = candidate;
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
        SolIrExpressionId saved = assignment->target;
        assignment->target = assignment->expression;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        assignment->target = saved;
        bool saved_mutable = compilation.ir.locals[target_local].mutable;
        compilation.ir.locals[target_local].mutable = false;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.locals[target_local].mutable = saved_mutable;
    }
    CHECK(assignment != NULL && later_let != NULL && later_return != NULL
        && order_block != NULL);
    if (assignment != NULL && later_let != NULL && later_return != NULL
        && order_block != NULL) {
        SolIrExpressionId saved_return = later_return->expression;
        later_return->expression = assignment->target;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        later_return->expression = saved_return;

        SolIrExpressionId saved_target = assignment->target;
        assignment->target = saved_return;
        later_return->expression = saved_target;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));

        size_t assignment_slot = SIZE_MAX;
        size_t let_slot = SIZE_MAX;
        size_t return_slot = SIZE_MAX;
        for (size_t index = 0; index < order_block->as.block.statements.count; ++index) {
            size_t slot = order_block->as.block.statements.offset + index;
            SolIrStatement *statement
                = &compilation.ir.statements[compilation.ir.statement_ids[slot]];
            if (statement == assignment) assignment_slot = slot;
            else if (statement == later_let) let_slot = slot;
            else if (statement == later_return) return_slot = slot;
        }
        CHECK(assignment_slot != SIZE_MAX && let_slot != SIZE_MAX
            && return_slot != SIZE_MAX);
        if (assignment_slot != SIZE_MAX && let_slot != SIZE_MAX
            && return_slot != SIZE_MAX) {
            SolIrStatementId assignment_id = compilation.ir.statement_ids[assignment_slot];
            SolIrStatementId let_id = compilation.ir.statement_ids[let_slot];
            SolIrStatementId return_id = compilation.ir.statement_ids[return_slot];
            compilation.ir.statement_ids[assignment_slot] = return_id;
            compilation.ir.statement_ids[let_slot] = assignment_id;
            compilation.ir.statement_ids[return_slot] = let_id;
            CHECK(!sol_ir_validate(&compilation.ir, NULL));
            compilation.ir.statement_ids[assignment_slot] = assignment_id;
            compilation.ir.statement_ids[let_slot] = let_id;
            compilation.ir.statement_ids[return_slot] = return_id;
        }
        assignment->target = saved_target;
        later_return->expression = saved_return;

        SolIrLocalId target_local = compilation.ir.places[
            compilation.ir.expressions[assignment->target].as.place].local;
        SolIrSlice saved_roots = compilation.ir.locals[target_local].capability_roots;
        compilation.ir.locals[target_local].capability_roots
            = (SolIrSlice){.offset = compilation.ir.root_count + 1, .count = 1};
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.locals[target_local].capability_roots = saved_roots;
    }
    CHECK(block == NULL || block->as.block.cleanup.count == 1);
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module region_update\ncapability Token {}\n"
        "function bad(value: capability Token) -> Int64 { var slot = value "
        "region deeper { slot = slot } return 0 }\n"));
    CHECK(has_code(&compilation, "SOL-REGION-001"));
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module loan_update\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "function bad(source: capability Read, mock: capability Mock) -> Int64 "
        "effects { pure } { var slot = source return handle service.read<slot> "
        "with mock { slot = slot 1 } }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-003"));
    free_compilation(&compilation);
}

static void test_initialization_modify_and_compound_ir(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module initialization_ir\n"
        "function direct() -> Int64 { var value: Int64 value = 1 return value }\n"
        "function branches(flag: Bool) -> Int64 { var value: Int64 "
        "if flag { value = 1 } else { value = 2 } return value }\n"
        "function terminating(flag: Bool) -> Int64 { var value: Int64 "
        "if flag { value = 3 } else { return 4 } return value }\n"
        "function matched(flag: Bool) -> Int64 { var value: Int64 match flag "
        "{ true => { value = 5 } false => { value = 6 } } return value }\n"
        "function local() -> Int64 { let value = 10 modify value { value += 2 "
        "value -= 1 value *= 3 value /= 2 value %= 8 } return value }\n"
        "function parameter(value: Int64) -> Int64 { modify value { value = 7 } "
        "return value }\n"
        "function set(value: inout Int64) -> () { value = 9 }\n"
        "function exclusive() -> Int64 { let value = 1 modify value { set(value) } "
        "return value }\n"
        "function terminating_match(flag: Bool) -> Int64 { var value: Int64 "
        "match flag { true => { value = 8 } false => { return 9 } } return value }\n"));
    size_t declarations = 0;
    size_t modifies = 0;
    size_t compounds = 0;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        const SolIrStatement *statement = &compilation.ir.statements[index];
        declarations += statement->kind == SOL_IR_STATEMENT_DECLARE;
        modifies += statement->kind == SOL_IR_STATEMENT_MODIFY;
        compounds += statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && statement->operator_kind != SOL_TOKEN_EQUAL;
    }
    CHECK(declarations == 5 && modifies == 3 && compounds == 5);
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    const char *invalid[] = {
        "function bad() -> Int64 { var value: Int64 return value }",
        "function bad() -> Int64 { var value: Int64 value += 1 return value }",
        "record Pair { value: Int64 } function bad() -> () { var pair: Pair "
            "pair.value = 1 }",
        "function bad(flag: Bool) -> Int64 { var value: Int64 if flag "
            "{ value = 1 } else { () } return value }",
        "function bad(flag: Bool) -> Int64 { var value: Int64 "
            "let used = flag && { value = 1 true } return value }",
        "function bad(flag: Bool) -> Int64 { var value: Int64 "
            "let used = flag || { value = 1 false } return value }",
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        char source[512];
        snprintf(source, sizeof(source), "module initialization_bad_%zu\n%s\n",
            index, invalid[index]);
        CHECK(!compile_ir(&compilation, source));
        CHECK(has_code(&compilation, "SOL-INITIALIZATION-001"));
        free_compilation(&compilation);
    }
}

static void test_place_representation_and_validation(void) {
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
        "function update() -> Int64 { var value = 1 value = 2 return value }\n"));
    SolIrExpressionId local = SOL_IR_NONE;
    SolIrExpressionId local_field = SOL_IR_NONE;
    SolIrExpressionId nested_local = SOL_IR_NONE;
    SolIrExpressionId temporary = SOL_IR_NONE;
    SolIrExpressionId temporary_if = SOL_IR_NONE;
    bool generic_path = false;
    bool root_kinds[SOL_IR_PLACE_ROOT_TEMPORARY + 1] = {false};
    bool projection_kinds[SOL_IR_PROJECTION_DEREFERENCE + 1] = {false};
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
            CHECK((int)kind >= 0 && kind <= SOL_IR_PROJECTION_DEREFERENCE);
            if ((int)kind >= 0 && kind <= SOL_IR_PROJECTION_DEREFERENCE) {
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
    CHECK(!projection_kinds[SOL_IR_PROJECTION_DEREFERENCE]);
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
        CHECK(compilation.ir.expressions[nested_local].local_use
            == SOL_IR_LOCAL_USE_MOVE);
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
        SolIrLocalUse saved
            = compilation.ir.expressions[assignment->target].local_use;
        compilation.ir.expressions[assignment->target].local_use
            = SOL_IR_LOCAL_USE_NONE;
        CHECK(validate_rejected(&compilation.ir));
        compilation.ir.expressions[assignment->target].local_use = saved;
    }

    SolIrDefinitionId enum_definition = SOL_IR_NONE;
    SolIrDefinitionId one_definition = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_ENUM) {
            enum_definition = index;
        }
        if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_FUNCTION
            && strcmp(compilation.ir.definitions[index].name, "one") == 0) {
            one_definition = index;
        }
    }
    SolIrTypeId enum_type = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        if (compilation.ir.types[index].kind == SOL_IR_TYPE_NOMINAL
            && compilation.ir.types[index].definition == enum_definition) enum_type = index;
    }
    SolIrLocalId one_local = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.local_count; ++index) {
        if (compilation.ir.locals[index].owner == one_definition) one_local = index;
    }
    SolIrExpressionId one_root = SOL_IR_NONE;
    SolIrExpressionId one_field = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_PLACE) continue;
        const SolIrPlace *place = &compilation.ir.places[expression->as.place];
        if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL || place->local != one_local) continue;
        if (place->projections.count == 0) one_root = index;
        if (place->projections.count == 1) one_field = index;
    }
    CHECK(enum_definition != SOL_IR_NONE && enum_type != SOL_IR_NONE
        && one_local != SOL_IR_NONE && one_root != SOL_IR_NONE
        && one_field != SOL_IR_NONE);
    if (enum_definition != SOL_IR_NONE && enum_type != SOL_IR_NONE
        && one_local != SOL_IR_NONE && one_root != SOL_IR_NONE
        && one_field != SOL_IR_NONE) {
        SolIrSlice variants = compilation.ir.definitions[enum_definition].variants;
        CHECK(variants.count == 1);
        SolIrSlice payload = compilation.ir.variants[variants.offset].fields;
        CHECK(payload.count == 1);
        if (variants.count == 1 && payload.count == 1) {
            SolIrFieldId enum_field = payload.offset;
            SolIrTypeId result_type = compilation.ir.fields[enum_field].type;
            SolIrPlace *root_place = &compilation.ir.places[
                compilation.ir.expressions[one_root].as.place];
            SolIrPlace *field_place = &compilation.ir.places[
                compilation.ir.expressions[one_field].as.place];
            SolIrProjection *field_projection = &compilation.ir.projections[
                field_place->projections.offset];
            SolIrTypeId saved_local_type = compilation.ir.locals[one_local].type;
            SolIrTypeId saved_root_type = root_place->type;
            SolIrTypeId saved_root_expression_type
                = compilation.ir.expressions[one_root].type;
            SolIrTypeId saved_field_type = field_place->type;
            SolIrTypeId saved_field_expression_type
                = compilation.ir.expressions[one_field].type;
            SolIrProjection saved_projection = *field_projection;
            compilation.ir.locals[one_local].type = enum_type;
            root_place->type = enum_type;
            compilation.ir.expressions[one_root].type = enum_type;
            field_place->type = result_type;
            compilation.ir.expressions[one_field].type = result_type;
            field_projection->field = enum_field;
            field_projection->type = result_type;
            CHECK(validate_rejected(&compilation.ir));
            compilation.ir.locals[one_local].type = saved_local_type;
            root_place->type = saved_root_type;
            compilation.ir.expressions[one_root].type = saved_root_expression_type;
            field_place->type = saved_field_type;
            compilation.ir.expressions[one_field].type = saved_field_expression_type;
            *field_projection = saved_projection;
        }
    }

    if (local != SOL_IR_NONE) {
        SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[local].as.place];
        SolIrPlaceRootKind saved_kind = place->root_kind;
        place->root_kind = (SolIrPlaceRootKind)-1;
        CHECK(validate_rejected(&compilation.ir));
        place->root_kind = saved_kind;
        SolIrExpressionId saved_temporary = place->temporary;
        place->temporary = 0;
        CHECK(validate_rejected(&compilation.ir));
        place->temporary = saved_temporary;
        SolIrLocalId saved_local = place->local;
        place->local = compilation.ir.local_count;
        CHECK(validate_rejected(&compilation.ir));
        place->local = saved_local;
        SolIrTypeId saved_type = place->type;
        place->type = compilation.ir.type_count;
        CHECK(validate_rejected(&compilation.ir));
        place->type = saved_type;
        SolIrSlice saved_slice = place->projections;
        place->projections = (SolIrSlice){compilation.ir.projection_count, 1};
        CHECK(validate_rejected(&compilation.ir));
        place->projections = saved_slice;
        SolSpan saved_span = place->root_span;
        place->root_span.end = compilation.ir.source_length + 1;
        CHECK(validate_rejected(&compilation.ir));
        place->root_span = saved_span;
    }
    if (temporary != SOL_IR_NONE && local != SOL_IR_NONE) {
        SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[temporary].as.place];
        SolIrExpressionId saved = place->temporary;
        SolIrLocalId saved_local = place->local;
        place->local = 0;
        CHECK(validate_rejected(&compilation.ir));
        place->local = saved_local;
        place->temporary = local;
        CHECK(validate_rejected(&compilation.ir));
        place->temporary = compilation.ir.expression_count;
        CHECK(validate_rejected(&compilation.ir));
        place->temporary = saved;
    }
    if (temporary_if != SOL_IR_NONE) {
        SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[temporary_if].as.place];
        SolIrExpression *root = &compilation.ir.expressions[place->temporary];
        CHECK(root->kind == SOL_IR_EXPR_IF);
        if (root->kind == SOL_IR_EXPR_IF) {
            SolIrExpressionId saved = root->as.if_expr.then_branch;
            root->as.if_expr.then_branch = temporary_if;
            CHECK(validate_rejected(&compilation.ir));
            root->as.if_expr.then_branch = saved;
        }
    }
    if (nested_local != SOL_IR_NONE) {
        SolIrPlace *place = &compilation.ir.places[
            compilation.ir.expressions[nested_local].as.place];
        SolIrProjection *projection
            = &compilation.ir.projections[place->projections.offset];
        SolIrProjection saved = *projection;
        projection->kind = (SolIrProjectionKind)-1;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->kind = SOL_IR_PROJECTION_INDEX;
        projection->field = SOL_IR_NONE;
        projection->index = 0;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->kind = SOL_IR_PROJECTION_DEREFERENCE;
        projection->field = SOL_IR_NONE;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->index = 0;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->field = compilation.ir.field_count;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->type = compilation.ir.type_count;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->span.end = compilation.ir.source_length + 1;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        SolIrProjection *next
            = &compilation.ir.projections[place->projections.offset + 1];
        projection->type = next->type;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        SolIrTypeId saved_place_type = place->type;
        place->type = projection->type;
        CHECK(validate_rejected(&compilation.ir));
        place->type = saved_place_type;
        projection->field = next->field;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
    }
    if (local != SOL_IR_NONE && local_field != SOL_IR_NONE) {
        SolIrPlaceId *place_id = &compilation.ir.expressions[local_field].as.place;
        SolIrPlaceId saved = *place_id;
        *place_id = compilation.ir.expressions[local].as.place;
        CHECK(validate_rejected(&compilation.ir));
        *place_id = compilation.ir.place_count;
        CHECK(validate_rejected(&compilation.ir));
        *place_id = saved;
    }
    if (local_field != SOL_IR_NONE && nested_local != SOL_IR_NONE) {
        SolIrPlace *one = &compilation.ir.places[
            compilation.ir.expressions[local_field].as.place];
        const SolIrPlace *two = &compilation.ir.places[
            compilation.ir.expressions[nested_local].as.place];
        SolIrSlice saved = one->projections;
        one->projections = (SolIrSlice){two->projections.offset, 1};
        CHECK(validate_rejected(&compilation.ir));
        one->projections = saved;
    }
    if (compilation.ir.place_count != 0) {
        SolIr *ir = &compilation.ir;
        SolIrPlace *saved = ir->places;
        ir->places = NULL;
        CHECK(validate_rejected(ir));
        ir->places = saved;
    }
    if (compilation.ir.projection_count != 0) {
        SolIr *ir = &compilation.ir;
        SolIrProjection *saved = ir->projections;
        ir->projections = NULL;
        CHECK(validate_rejected(ir));
        ir->projections = saved;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module projected_assignment\nrecord Pair { value: Int64 }\n"
        "function good() -> Int64 { var pair = Pair { value = 1 } "
        "pair.value = 2 return pair.value }\n"));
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
        "module partial_move\ncapability Token {}\n"
        "record Pair { left: capability Token, right: capability Token }\n"
        "function sibling(value: Pair) -> capability Token { let moved = value.left "
        "return value.right }\n",
        "module copy_leaf\nrecord Pair { left: Int64, right: Int64 }\n"
        "function repeated(value: Pair) -> Int64 { return value.left + value.left }\n",
        "module projected_reinit\nrecord Pair<T> { left: T, right: T }\n"
        "record Box<T> { value: T }\nrecord Outer<T> { box: Box<T>, other: T }\n"
        "function exact(input: Pair<Box<Int64>>) -> Pair<Box<Int64>> { var value = input "
        "let moved = value.left value.left = moved return value }\n"
        "function ancestor(input: Outer<Box<Int64>>, replacement: Box<Box<Int64>>) "
        "-> Outer<Box<Int64>> { "
        "var value = input let moved = value.box.value value.box = replacement "
        "return value }\n",
        "module projected_loans\nrecord Pair { left: Text, right: Text }\n"
        "function both(left: inout Text, right: inout Text) -> () {}\n"
        "function read2(left: borrow Pair, right: borrow Text) -> () {}\n"
        "function apply(callback: function(inout Text) -> () effects { pure }, "
        "value: inout Text) -> () effects { pure } { callback(value) }\n"
        "function set(value: inout Text) -> () effects { pure } { value = \"set\" }\n"
        "function good(callback: function(inout Text) -> () effects { pure }) -> () "
        "effects { pure } { var pair = Pair { left = \"a\", right = \"b\" } "
        "both(pair.left, pair.right) read2(pair, pair.left) callback(pair.left) "
        "apply(set, pair.right) }\n",
        "module terminated_partial\nrecord Pair<T> { left: T, right: T }\n"
        "function keep<T>(flag: Bool, value: Pair<T>) -> T { if flag { "
        "return value.left } else { () } return value.left }\n",
        "module recursive_projected\nenum Chain { end, next(value: Chain) }\n"
        "record Holder { value: Chain }\n"
        "function replace(target: inout Holder, source: Chain) -> () { "
        "target.value = source }\n",
        "module phantom_projected\ncapability Token {}\nrecord Phantom<T> {}\n"
        "record Holder { value: Phantom<capability Token> }\n"
        "function replace(target: inout Holder, "
        "source: Phantom<capability Token>) -> () { target.value = source }\n",
    };
    for (size_t index = 0; index < sizeof(valid) / sizeof(valid[0]); ++index) {
        CHECK(compile_ir(&compilation, valid[index]));
        free_compilation(&compilation);
    }

    const char *invalid[] = {
        "module partial_parent\nrecord Pair<T> { left: T, right: T }\n"
        "function bad<T>(value: Pair<T>) -> Pair<T> { let moved = value.left return value }\n",
        "module partial_repeat\nrecord Pair<T> { left: T, right: T }\n"
        "function bad<T>(value: Pair<T>) -> T { let moved = value.left return value.left }\n",
        /* A generic record is move-only while its type argument is unknown. */
        "module below_parent\n"
        "record Box<T> { value: Int64, other: T }\nrecord Outer<T> { box: Box<T> }\n"
        "function bad<T>(input: Outer<T>, replacement: Int64) "
        "-> () { var value = input "
        "let moved = value.box value.box.value = replacement }\n",
        "module branch_partial\nrecord Pair<T> { left: T, right: T }\n"
        "function bad<T>(flag: Bool, value: Pair<T>, other: T) -> T { "
        "let choice = if flag { value.left } else { other } return value.left }\n",
        "module match_partial\nrecord Pair<T> { left: T, right: T }\n"
        "function bad<T>(flag: Bool, value: Pair<T>, other: T) -> T { "
        "let choice = match flag { true => value.left false => other } "
        "return value.left }\n",
        "module short_partial\nrecord Pair<T> { left: T, right: T }\n"
        "function consume<T>(value: T) -> Bool { return true }\n"
        "function bad<T>(flag: Bool, value: Pair<T>) -> T { "
        "let choice = flag && consume(value.left) return value.left }\n",
        "module prefix_loan\nrecord Box { value: Text }\n"
        "function clash(left: borrow Box, right: inout Text) -> () {}\n"
        "function bad(value: Box) -> () { var local = value clash(local, local.value) }\n",
        "module computed_loan\nrecord Pair { value: Text }\n"
        "function make() -> Pair { return Pair { value = \"x\" } }\n"
        "function inspect(value: borrow Text) -> () {}\n"
        "function bad() -> () { inspect(make().value) }\n",
        "module immutable_inout\nfunction set(value: inout Text) -> () {}\n"
        "function bad() -> () { let value = \"x\" set(value) }\n",
        "module owned_inout\nfunction set(value: inout Text) -> () {}\n"
        "function bad(value: Text) -> () { set(value) }\n",
        /* A generic record is move-only while its type argument is unknown. */
        "module region_inout\nrecord Box<T> { value: T }\n"
        "function set<T>(value: inout Box<T>) -> () {}\n"
        "function bad<T>(input: Box<T>) -> () { var value = input "
        "region r { set(value) } }\n",
    };
    for (size_t index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index) {
        CHECK(frontend(&compilation, invalid[index]));
        CHECK(!sol_ir_lower(&compilation.source, &compilation.syntax,
            &compilation.hir, &compilation.types, &compilation.effects,
            &compilation.contracts, &compilation.ir, &compilation.diagnostics));
        const char *code = index < 6 ? "SOL-OWNERSHIP-001"
            : index == 6 ? "SOL-OWNERSHIP-002"
            : index < 10 ? "SOL-OWNERSHIP-004" : "SOL-REGION-001";
        CHECK(has_code(&compilation, code));
        free_compilation(&compilation);
    }

    CHECK(compile_ir(&compilation,
        "module malformed_projected_target\ncapability Token {}\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "function update(input: Pair, token: capability Token) -> Int64 { "
        "var value = input value.left = 3 return value.left }\n"));
    SolIrStatement *assignment = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_ASSIGNMENT) {
            assignment = &compilation.ir.statements[index];
            break;
        }
    }
    CHECK(assignment != NULL);
    if (assignment != NULL) {
        SolIrExpression *target = &compilation.ir.expressions[assignment->target];
        SolIrPlace *place = &compilation.ir.places[target->as.place];
        SolIrLocal *local = &compilation.ir.locals[place->local];
        bool saved_mutable = local->mutable;
        local->mutable = false;
        CHECK(validate_rejected(&compilation.ir));
        local->mutable = saved_mutable;
        SolAccessMode saved_access = local->access;
        local->access = SOL_ACCESS_SHARED;
        CHECK(validate_rejected(&compilation.ir));
        local->access = saved_access;
        SolIrLocalUse saved_use = target->local_use;
        target->local_use = SOL_IR_LOCAL_USE_COPY;
        CHECK(validate_rejected(&compilation.ir));
        target->local_use = saved_use;
        SolIrTypeId saved_type = target->type;
        for (size_t type = 0; type < compilation.ir.type_count; ++type) {
            if (compilation.ir.types[type].kind != SOL_IR_TYPE_BOOL) continue;
            target->type = type;
            CHECK(validate_rejected(&compilation.ir));
            target->type = saved_type;
            break;
        }
        SolIrPlaceRootKind saved_root = place->root_kind;
        SolIrLocalId saved_local = place->local;
        SolIrExpressionId saved_temporary = place->temporary;
        place->root_kind = SOL_IR_PLACE_ROOT_TEMPORARY;
        place->local = SOL_IR_NONE;
        place->temporary = assignment->expression;
        CHECK(validate_rejected(&compilation.ir));
        place->root_kind = saved_root;
        place->local = saved_local;
        place->temporary = saved_temporary;
        if (compilation.ir.root_count != 0) {
            SolIrSlice saved = target->capability_roots;
            target->capability_roots = (SolIrSlice){0, 1};
            CHECK(validate_rejected(&compilation.ir));
            target->capability_roots = saved;
        }
    }
    free_compilation(&compilation);
}

static void test_exhaustive_validation_domains(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module exhaustive_validation\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "record Bundle { pair: (Int64, Bool) }\n"
        "enum Choice<T> { yes(value: T), no }\n"
        "type Positive = refined Int64 where self > 0\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "trait Display { function display(self: Self) -> Text effects { pure } "
        "function count(self: Self) -> Int64 effects { pure } }\n"
        "implementation Display for Int64 { "
        "function display(self: Self) -> Text effects { pure } { return \"shown\" } "
        "function count(self: Self) -> Int64 effects { pure } { return self } }\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function plain(value: Int64) -> Int64 effects { pure } { return value }\n"
        "function apply(callback: function(Int64) -> Int64 effects { pure }) "
        "-> Int64 effects { pure } { return callback(1) }\n"
        "function callback_use() -> Int64 effects { pure } { return apply(plain) }\n"
        "function empty() -> Choice<Int64> { return Choice<Int64>.no }\n"
        "function displayed(value: Int64) -> Text effects { pure } "
        "{ return value.display() }\n"
        "function retained(value: capability Read, ignored: Int64) -> capability Read "
        "authority { result derives_from value } { return value }\n"
        "function operation(source: capability Read) -> Int64 "
        "{ let bound = source.read return 0 }\n"
        "function contracted(value: Int64) -> Int64 "
        "ensures { result == old(value) } { return value }\n"
        "function metadata(value: Int64, source: capability Read, mock: capability Mock) "
        "-> Int64 effects { pure } "
        "{ let text = \"metadata\" let unit = () 1 "
        "return handle service.read<source> with mock { source.read() } }\n"
        "function cover(flag: Bool) -> Int64 effects { panic } { var value = 1 "
        "var pending: Int64 pending = 0 let fixed = 4 modify fixed { fixed += 1 } "
        "value = identity(-value + 2) let pair = Pair { left = value, right = 3 } "
        "let selected = if true { pair.left } else { 0 } "
        "let tuple = (selected, flag,) let tuple_item = tuple.0 "
        "region scratch { let scoped = selected } "
        "return match Choice<Int64>.yes(selected) { yes(item) => item _ => 0 } }\n"
        "function raising(value: Int64) -> Int64 effects { fails<Bool> } "
        "{ if value < 0 { fail false } return value }\n"
        "function propagated(value: Int64) -> Int64 effects { fails<Bool> } "
        "{ let item = try raising(value) "
        "return item + try raising(item) recover { true => 1 false => 0 } }\n"
        "function boolean(value: Bool) -> Int64 { return match value "
        "{ true => 1 false => 0 } }\n"
        "function destructure(value: Bundle) -> Int64 { return match value "
        "{ Bundle { pair = (item, _) } => item } }\n"
        "function loops(flag: Bool) -> () { while flag decreases { 1 } "
            "{ continue } loop { break } }\n"
        "function terminating(message: Text, flag: Bool) -> () effects { panic } "
            "{ require flag else { panic \"required\" } panic message "
            "unreachable because { flag == false } }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source, &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    SolIrExpressionId integer = SOL_IR_NONE;
    SolIrExpressionId local = SOL_IR_NONE;
    SolIrExpressionId unary = SOL_IR_NONE;
    SolIrExpressionId binary = SOL_IR_NONE;
    SolIrExpressionId call = SOL_IR_NONE;
    SolIrExpressionId record = SOL_IR_NONE;
    SolIrExpressionId if_expression = SOL_IR_NONE;
    SolIrExpressionId propagation = SOL_IR_NONE;
    SolIrExpressionId recovery = SOL_IR_NONE;
    SolIrExpressionId generic_call = SOL_IR_NONE;
    SolIrExpressionId constructor_call = SOL_IR_NONE;
    SolIrExpressionId method_call = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpressionKind kind = compilation.ir.expressions[index].kind;
        if (integer == SOL_IR_NONE && kind == SOL_IR_EXPR_INTEGER) integer = index;
        if (local == SOL_IR_NONE && kind == SOL_IR_EXPR_PLACE
            && compilation.ir.places[compilation.ir.expressions[index].as.place]
                .root_kind == SOL_IR_PLACE_ROOT_LOCAL) local = index;
        if (unary == SOL_IR_NONE && kind == SOL_IR_EXPR_UNARY) unary = index;
        if (binary == SOL_IR_NONE && kind == SOL_IR_EXPR_BINARY) binary = index;
        if (call == SOL_IR_NONE && kind == SOL_IR_EXPR_CALL) call = index;
        if (kind == SOL_IR_EXPR_CALL) {
            const SolIrExpression *expression = &compilation.ir.expressions[index];
            if (expression->as.call.kind == SOL_IR_CALL_FUNCTION
                && expression->as.call.callable < compilation.ir.callable_count
                && compilation.ir.callables[expression->as.call.callable]
                    .generic_parameters.count != 0) generic_call = index;
            if (expression->as.call.kind == SOL_IR_CALL_ENUM_CONSTRUCTOR) {
                constructor_call = index;
            }
            if (expression->as.call.kind == SOL_IR_CALL_METHOD) method_call = index;
        }
        if (record == SOL_IR_NONE && kind == SOL_IR_EXPR_RECORD) record = index;
        if (if_expression == SOL_IR_NONE && kind == SOL_IR_EXPR_IF) if_expression = index;
        if (kind == SOL_IR_EXPR_TRY) {
            if (compilation.ir.expressions[index].as.try_expr.arms.count == 0) {
                propagation = index;
            } else {
                recovery = index;
            }
        }
    }
    SolIrTypeId bool_type = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        if (compilation.ir.types[index].kind == SOL_IR_TYPE_BOOL) bool_type = index;
    }
    CHECK(integer != SOL_IR_NONE && local != SOL_IR_NONE && unary != SOL_IR_NONE
        && binary != SOL_IR_NONE && call != SOL_IR_NONE && record != SOL_IR_NONE
        && if_expression != SOL_IR_NONE && propagation != SOL_IR_NONE
        && recovery != SOL_IR_NONE && bool_type != SOL_IR_NONE && compilation.ir.statement_count != 0
        && compilation.ir.arm_count != 0 && compilation.ir.callable_count != 0
        && compilation.ir.local_count != 0 && compilation.ir.type_count != 0
        && compilation.ir.effect_count != 0 && compilation.ir.access_count != 0);
    CHECK(generic_call != SOL_IR_NONE && constructor_call != SOL_IR_NONE
        && method_call != SOL_IR_NONE);
    bool expression_kinds[SOL_IR_EXPR_BOUND_OPERATION + 1] = {false};
    bool statement_kinds[SOL_IR_STATEMENT_FAIL + 1] = {false};
    bool pattern_kinds[SOL_IR_PATTERN_TUPLE + 1] = {false};
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpressionKind kind = compilation.ir.expressions[index].kind;
        CHECK((int)kind >= 0 && kind <= SOL_IR_EXPR_BOUND_OPERATION);
        if ((int)kind >= 0 && kind <= SOL_IR_EXPR_BOUND_OPERATION) {
            expression_kinds[kind] = true;
        }
    }
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatementKind kind = compilation.ir.statements[index].kind;
        CHECK((int)kind >= 0 && kind <= SOL_IR_STATEMENT_FAIL);
        if ((int)kind >= 0 && kind <= SOL_IR_STATEMENT_FAIL) {
            statement_kinds[kind] = true;
        }
    }
    for (size_t index = 0; index < compilation.ir.pattern_count; ++index) {
        SolIrPatternKind kind = compilation.ir.patterns[index].kind;
        CHECK((int)kind >= 0 && kind <= SOL_IR_PATTERN_TUPLE);
        if ((int)kind >= 0 && kind <= SOL_IR_PATTERN_TUPLE) pattern_kinds[kind] = true;
    }
    for (size_t kind = 0; kind <= SOL_IR_EXPR_BOUND_OPERATION; ++kind) {
        CHECK(expression_kinds[kind]);
    }
    for (size_t kind = 0; kind <= SOL_IR_STATEMENT_FAIL; ++kind) {
        CHECK(statement_kinds[kind]);
    }
    for (size_t kind = 0; kind <= SOL_IR_PATTERN_TUPLE; ++kind) {
        CHECK(pattern_kinds[kind]);
    }

#define CHECK_REJECTED_MUTATION(place, type, value) \
    do { \
        type saved_value = (place); \
        (place) = (value); \
        CHECK(!sol_ir_validate(&compilation.ir, NULL)); \
        (place) = saved_value; \
    } while (0)

    SolIrStatement *declaration = NULL;
    SolIrStatement *compound = NULL;
    SolIrStatement *modify = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind == SOL_IR_STATEMENT_DECLARE) declaration = statement;
        if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && statement->operator_kind != SOL_TOKEN_EQUAL) compound = statement;
        if (statement->kind == SOL_IR_STATEMENT_MODIFY) modify = statement;
    }
    CHECK(declaration != NULL && compound != NULL && modify != NULL);
    if (declaration != NULL) {
        CHECK_REJECTED_MUTATION(declaration->expression, SolIrExpressionId, 0);
        CHECK_REJECTED_MUTATION(declaration->operator_kind, SolTokenKind,
            SOL_TOKEN_EQUAL);
    }
    if (compound != NULL) {
        CHECK_REJECTED_MUTATION(compound->operator_kind, SolTokenKind,
            SOL_TOKEN_EQUAL_EQUAL);
        CHECK_REJECTED_MUTATION(compound->local, SolIrLocalId, 0);
    }
    if (modify != NULL) {
        CHECK_REJECTED_MUTATION(modify->operator_kind, SolTokenKind,
            SOL_TOKEN_EQUAL);
        CHECK_REJECTED_MUTATION(modify->local, SolIrLocalId, 0);
        CHECK_REJECTED_MUTATION(modify->expression, SolIrExpressionId,
            modify->target);
    }

    if (integer != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[integer].kind,
            SolIrExpressionKind,
            (SolIrExpressionKind)-1);
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[integer].type,
            SolIrTypeId, bool_type);
    }
    if (local != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[local].local_use,
            SolIrLocalUse,
            (SolIrLocalUse)-1);
        if (compilation.ir.expressions[local].type != bool_type) {
            CHECK_REJECTED_MUTATION(compilation.ir.expressions[local].type,
                SolIrTypeId, bool_type);
        }
    }
    if (unary != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[unary].as.unary.operator_kind,
            SolTokenKind, SOL_TOKEN_ARROW);
    }
    if (binary != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[binary].as.binary.operator_kind,
            SolTokenKind, SOL_TOKEN_MODULE);
    }
    if (call != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[call].as.call.kind,
            SolIrCallKind,
            (SolIrCallKind)-1);
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[call].type,
            SolIrTypeId, bool_type);
    }
    if (generic_call != SOL_IR_NONE) {
        SolIrCallableId target
            = compilation.ir.expressions[generic_call].as.call.callable;
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[generic_call].type,
            SolIrTypeId, compilation.ir.callables[target].result);
    }
    if (constructor_call != SOL_IR_NONE && compilation.ir.type_id_count != 0) {
        SolIrSlice saved
            = compilation.ir.expressions[constructor_call].as.call.type_arguments;
        compilation.ir.expressions[constructor_call].as.call.type_arguments
            = (SolIrSlice){.offset = 0, .count = 1};
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.expressions[constructor_call].as.call.type_arguments = saved;
    }
    if (method_call != SOL_IR_NONE) {
        SolIrExpression *method = &compilation.ir.expressions[method_call];
        CHECK(method->as.call.evidence.count == 1);
        if (method->as.call.evidence.count == 1) {
            SolIrDispatchEvidence *entry
                = &compilation.ir.evidence[method->as.call.evidence.offset];
            SolIrCallableId other_requirement = SOL_IR_NONE;
            SolIrCallableId other_method = SOL_IR_NONE;
            SolIrSlice requirements = compilation.ir.definitions[entry->trait].members;
            SolIrSlice implementations
                = compilation.ir.definitions[entry->implementation].members;
            for (size_t index = 0; index < requirements.count; ++index) {
                SolIrCallableId candidate
                    = compilation.ir.members[requirements.offset + index].callable;
                if (candidate != entry->requirement) other_requirement = candidate;
            }
            for (size_t index = 0; index < implementations.count; ++index) {
                SolIrCallableId candidate
                    = compilation.ir.members[implementations.offset + index].callable;
                if (candidate != entry->method) other_method = candidate;
            }
            CHECK(other_requirement != SOL_IR_NONE && other_method != SOL_IR_NONE);
            if (other_requirement != SOL_IR_NONE) {
                CHECK_REJECTED_MUTATION(entry->requirement, SolIrCallableId,
                    other_requirement);
            }
            if (other_method != SOL_IR_NONE) {
                CHECK_REJECTED_MUTATION(entry->method, SolIrCallableId, other_method);
            }
            SolIrCallable *implementation
                = &compilation.ir.callables[entry->method];
            CHECK(implementation->receiver < compilation.ir.local_count);
            if (implementation->receiver < compilation.ir.local_count) {
                CHECK_REJECTED_MUTATION(
                    compilation.ir.locals[implementation->receiver].type,
                    SolIrTypeId, bool_type);
                SolIrCallable *requirement
                    = &compilation.ir.callables[entry->requirement];
                CHECK(requirement->receiver < compilation.ir.local_count);
                if (requirement->receiver < compilation.ir.local_count) {
                    SolIrTypeId saved_implementation
                        = compilation.ir.locals[implementation->receiver].type;
                    SolIrTypeId saved_requirement
                        = compilation.ir.locals[requirement->receiver].type;
                    compilation.ir.locals[implementation->receiver].type = bool_type;
                    compilation.ir.locals[requirement->receiver].type = bool_type;
                    CHECK(!sol_ir_validate(&compilation.ir, NULL));
                    compilation.ir.locals[implementation->receiver].type
                        = saved_implementation;
                    compilation.ir.locals[requirement->receiver].type
                        = saved_requirement;
                }
            }
            SolIrSlice malformed = implementation->parameters;
            implementation->parameters
                = (SolIrSlice){.offset = compilation.ir.root_count + 1, .count = 1};
            CHECK(!sol_ir_validate(&compilation.ir, NULL));
            implementation->parameters = malformed;
        }
    }
    if (record != SOL_IR_NONE) {
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[record].type,
            SolIrTypeId, bool_type);
    }
    if (if_expression != SOL_IR_NONE) {
        SolIrExpressionId condition
            = compilation.ir.expressions[if_expression].as.if_expr.condition;
        CHECK_REJECTED_MUTATION(compilation.ir.expressions[condition].type,
            SolIrTypeId, compilation.ir.expressions[if_expression].type);
    }
    if (propagation != SOL_IR_NONE && integer != SOL_IR_NONE) {
        /* A `try` covers a call of its own type. */
        SolIrExpression *tried = &compilation.ir.expressions[propagation];
        CHECK(compilation.ir.expressions[tried->as.try_expr.call].kind == SOL_IR_EXPR_CALL);
        CHECK_REJECTED_MUTATION(tried->as.try_expr.call, SolIrExpressionId,
            compilation.ir.expression_count);
        CHECK_REJECTED_MUTATION(tried->as.try_expr.call, SolIrExpressionId, integer);
        CHECK_REJECTED_MUTATION(tried->type, SolIrTypeId, bool_type);
        CHECK_REJECTED_MUTATION(tried->as.try_expr.arms, SolIrSlice,
            ((SolIrSlice){.offset = compilation.ir.arm_id_count, .count = 1}));
    }
    if (recovery != SOL_IR_NONE) {
        /* Its arms are its own, each with a pattern, and yield its type. */
        SolIrExpression *recovered = &compilation.ir.expressions[recovery];
        CHECK(recovered->as.try_expr.arms.count == 2);
        CHECK_REJECTED_MUTATION(recovered->as.try_expr.arms.count, size_t,
            compilation.ir.arm_id_count + 1);
        CHECK_REJECTED_MUTATION(recovered->as.try_expr.arms.count, size_t, 1);
        SolIrArm *arm = &compilation.ir.arms[
            compilation.ir.arm_ids[recovered->as.try_expr.arms.offset]];
        CHECK(compilation.ir.patterns[arm->pattern].type == bool_type);
        CHECK_REJECTED_MUTATION(arm->pattern, SolIrPatternId, compilation.ir.pattern_count);
        CHECK_REJECTED_MUTATION(arm->body, SolIrExpressionId,
            compilation.ir.expression_count);
        for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
            if (compilation.ir.expressions[index].kind != SOL_IR_EXPR_BOOL) continue;
            CHECK_REJECTED_MUTATION(arm->body, SolIrExpressionId, index);
            break;
        }
        /* The failure of the covered call is an effect of that call. */
        const SolIrExpression *covered
            = &compilation.ir.expressions[recovered->as.try_expr.call];
        bool fails = false;
        for (size_t index = 0; index < covered->as.call.effects.count; ++index) {
            fails = fails || compilation.ir.effects[
                covered->as.call.effects.offset + index].error_type == bool_type;
        }
        CHECK(fails);
    }
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind != SOL_IR_STATEMENT_FAIL) continue;
        CHECK_REJECTED_MUTATION(statement->expression, SolIrExpressionId,
            compilation.ir.expression_count);
        CHECK_REJECTED_MUTATION(statement->expression, SolIrExpressionId, SOL_IR_NONE);
        break;
    }
    CHECK_REJECTED_MUTATION(compilation.ir.statements[0].kind,
        SolIrStatementKind,
        (SolIrStatementKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.patterns[0].kind, SolIrPatternKind,
        (SolIrPatternKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.callables[0].kind, SolIrCallableKind,
        (SolIrCallableKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.callables[0].result, SolIrTypeId, bool_type);
    CHECK_REJECTED_MUTATION(compilation.ir.callables[0].span.end,
        size_t, compilation.ir.source_length + 1);
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        SolIrCallable *callable = &compilation.ir.callables[index];
        if (callable->result_authority_kind != SOL_IR_AUTHORITY_LOCAL
            || callable->parameters.count < 2) continue;
        SolIrLocalId non_capability
            = compilation.ir.roots[callable->parameters.offset + 1];
        CHECK_REJECTED_MUTATION(callable->result_authority, SolIrLocalId,
            non_capability);
        break;
    }
    CHECK_REJECTED_MUTATION(compilation.ir.locals[0].kind, SolIrLocalKind,
        (SolIrLocalKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.types[0].kind, SolIrTypeKind,
        (SolIrTypeKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.effects[0].authority_kind,
        SolIrAuthorityKind,
        (SolIrAuthorityKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.accesses[0], SolAccessMode,
        (SolAccessMode)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.definitions[0].kind,
        SolIrDefinitionKind,
        (SolIrDefinitionKind)-1);
    CHECK_REJECTED_MUTATION(compilation.ir.definitions[0].span.end,
        size_t, compilation.ir.source_length + 1);
    if (local != SOL_IR_NONE) {
        SolIrLocalId local_id = compilation.ir.places[
            compilation.ir.expressions[local].as.place].local;
        SolIrSlice saved = compilation.ir.locals[local_id].capability_roots;
        compilation.ir.locals[local_id].capability_roots
            = (SolIrSlice){.offset = compilation.ir.root_count + 1,
                .count = compilation.ir.expressions[local].capability_roots.count};
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.locals[local_id].capability_roots = saved;
    }
    if (compilation.ir.variant_count != 0) {
        CHECK_REJECTED_MUTATION(compilation.ir.variants[0].owner,
            SolIrDefinitionId, compilation.ir.definition_count);
        SolIrDefinitionId wrong_owner = SOL_IR_NONE;
        for (size_t definition = 0; definition < compilation.ir.definition_count;
            ++definition) {
            if (compilation.ir.definitions[definition].kind
                == SOL_IR_DEFINITION_RECORD) wrong_owner = definition;
        }
        if (wrong_owner != SOL_IR_NONE) {
            CHECK_REJECTED_MUTATION(compilation.ir.variants[0].owner,
                SolIrDefinitionId, wrong_owner);
        }
    }
    if (compilation.ir.field_count != 0) {
        CHECK_REJECTED_MUTATION(compilation.ir.fields[0].owner,
            SolIrDefinitionId, compilation.ir.definition_count);
    }
#undef CHECK_REJECTED_MUTATION

    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);
}

static void test_loop_ir_and_ownership(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module loop_ir\n"
        "function count() -> Int64 { var n = 0 while n < 3 decreases { 3 - n } "
            "{ n += 1 } return n }\n"
        "function initialized() -> Int64 { var value: Int64 loop { value = 7 break } "
            "return value }\n"
        "function nested() -> Int64 { var value = 0 loop { loop { break } "
            "value = 9 break } return value }\n"
        "function forever() -> Int64 effects { diverge } { loop {} }\n"
        "function never_condition() -> Int64 effects { diverge } { var value: Int64 "
            "while { loop {} } {} return value }\n"));
    SolIrStatement *loop = NULL;
    SolIrStatement *while_statement = NULL;
    SolIrStatement *exit = NULL;
    SolIrStatement *outside = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        SolIrStatement *statement = &compilation.ir.statements[index];
        if (statement->kind == SOL_IR_STATEMENT_LOOP && loop == NULL) loop = statement;
        if (statement->kind == SOL_IR_STATEMENT_WHILE) while_statement = statement;
        if (statement->kind == SOL_IR_STATEMENT_BREAK) exit = statement;
        if (statement->kind == SOL_IR_STATEMENT_RETURN && outside == NULL) {
            outside = statement;
        }
    }
    CHECK(loop != NULL && while_statement != NULL && exit != NULL);
    if (loop != NULL) {
        CHECK(loop->condition == SOL_IR_NONE && loop->local == SOL_IR_NONE
            && loop->target == SOL_IR_NONE);
        SolIrExpressionId saved = loop->condition;
        loop->condition = loop->expression;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        loop->condition = saved;
    }
    if (while_statement != NULL) {
        SolIrExpressionId saved = while_statement->condition;
        while_statement->condition = while_statement->expression;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        while_statement->condition = saved;
        saved = while_statement->expression;
        while_statement->expression = while_statement->condition;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        while_statement->expression = saved;
    }
    if (exit != NULL) {
        CHECK(exit->expression == SOL_IR_NONE && exit->condition == SOL_IR_NONE
            && exit->target == SOL_IR_NONE && exit->local == SOL_IR_NONE);
        exit->condition = 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        exit->condition = SOL_IR_NONE;
    }
    if (outside != NULL) {
        SolIrStatement saved = *outside;
        outside->kind = SOL_IR_STATEMENT_BREAK;
        outside->expression = SOL_IR_NONE;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        *outside = saved;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module zero_iteration\n"
        "function bad(flag: Bool) -> Int64 { var value: Int64 "
            "while flag decreases { 1 } { value = 1 } return value }\n"));
    CHECK(has_code(&compilation, "SOL-INITIALIZATION-001"));
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module loop_move\ncapability Token {}\n"
        "function bad(value: capability Token) -> Int64 effects { diverge } "
            "{ loop { let moved = value continue } }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module loop_restore\ncapability Token {}\n"
        "function keep(value: capability Token) -> capability Token "
            "authority { result derives_from value } { var slot = value "
            "loop decreases { 1 } { slot = slot if true { break } else { continue } } "
            "return slot }\n"));
    free_compilation(&compilation);
}

static void test_loop_obligation_ir(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module loop_obligation_ir\n"
        "function valid(value: Int64) -> Bool effects { pure } { return value >= 0 }\n"
        "function noisy(value: Int64) -> Bool effects { panic } { return value >= 0 }\n"
        "function count() -> Int64 requires { true } { var n = 0 while n < 2 "
            "invariant { valid(n), n <= 2 } decreases { 2 - n } "
            "{ n += 1 } return n }\n"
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
    CHECK(sol_ir_validate(&compilation.ir, NULL));
        CHECK(memcmp(compilation.ir.source_bytes
                + compilation.ir.loop_obligations[0].span.start,
            "valid(n)", strlen("valid(n)")) == 0);

    SolIrLoopObligation *first
        = &compilation.ir.loop_obligations[loop->loop_obligations.offset];
    size_t saved_id = first->id;
    first->id = compilation.ir.loop_obligation_count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->id = saved_id;
    SolLoopObligationKind saved_kind = first->kind;
    first->kind = (SolLoopObligationKind)99;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->kind = saved_kind;
    first->kind = SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->kind = saved_kind;
    SolIrStatementId saved_owner = first->loop_statement;
    first->loop_statement = compilation.ir.statement_count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->loop_statement = saved_owner;
    SolIrTypeId saved_type = first->expression_type;
    first->expression_type = compilation.ir.type_count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->expression_type = saved_type;
    first->expression_type = compilation.ir.loop_obligations[
        loop->loop_obligations.offset + 4].expression_type;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->expression_type = saved_type;
    SolSpan saved_span = first->span;
    first->span.end = first->span.start;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->span = saved_span;
    size_t saved_count = loop->loop_obligations.count;
    --loop->loop_obligations.count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    loop->loop_obligations.count = saved_count;
    SolIrLoopObligation *saved_obligations = compilation.ir.loop_obligations;
    compilation.ir.loop_obligations = NULL;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    compilation.ir.loop_obligations = saved_obligations;

    SolIrLoopObligation *second = first + 1;
    SolIrExpressionId saved_expression = second->expression;
    second->expression = compilation.ir.loop_obligations[
        loop->loop_obligations.offset + 2].expression;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    second->expression = saved_expression;

    CHECK(compilation.ir.expressions[first->expression].kind == SOL_IR_EXPR_CALL);
    SolIrCallableId noisy = SOL_IR_NONE;
    for (SolIrCallableId index = 0; index < compilation.ir.callable_count; ++index) {
        if (strcmp(compilation.ir.callables[index].name, "noisy") == 0) noisy = index;
    }
    CHECK(noisy != SOL_IR_NONE);
    if (noisy != SOL_IR_NONE
        && compilation.ir.expressions[first->expression].kind == SOL_IR_EXPR_CALL) {
        SolIrCallableId pure = compilation.ir.expressions[
            first->expression].as.call.callable;
        compilation.ir.expressions[first->expression].as.call.callable = noisy;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.expressions[first->expression].as.call.callable = pure;
    }

    CHECK(compilation.ir.obligation_count == 1);
    if (compilation.ir.obligation_count == 1) {
        SolIrExpressionId predicate = compilation.ir.obligations[0].predicate;
        SolIrExpressionId original_first = first->expression;
        SolIrExpressionId original_second = second->expression;
        SolIrTypeId original_first_type = first->expression_type;
        SolIrTypeId original_second_type = second->expression_type;
        SolSpan original_first_span = first->span;
        SolSpan original_second_span = second->span;
        first->expression = predicate;
        second->expression = predicate;
        first->expression_type = compilation.ir.expressions[predicate].type;
        second->expression_type = first->expression_type;
        first->span = compilation.ir.expressions[predicate].span;
        second->span = first->span;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        first->expression = original_first;
        second->expression = original_second;
        first->expression_type = original_first_type;
        second->expression_type = original_second_type;
        first->span = original_first_span;
        second->span = original_second_span;
    }

    SolIrCallableId saved_callable = first->callable;
    SolIrCallableId other_callable = SOL_IR_NONE;
    for (SolIrCallableId index = 0; index < compilation.ir.callable_count; ++index) {
        if (index != saved_callable) other_callable = index;
    }
    CHECK(other_callable != SOL_IR_NONE);
    if (other_callable != SOL_IR_NONE) {
        first->callable = other_callable;
        second->callable = other_callable;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        first->callable = saved_callable;
        second->callable = saved_callable;
    }

    SolIrLoopObligation *third = first + 2;
    SolIrLoopObligation *fourth = first + 3;
    SolIrExpressionId duplicate_first_expression = first->expression;
    SolIrExpressionId duplicate_second_expression = second->expression;
    SolIrTypeId duplicate_first_type = first->expression_type;
    SolIrTypeId duplicate_second_type = second->expression_type;
    SolSpan duplicate_first_span = first->span;
    SolSpan duplicate_second_span = second->span;
    first->expression = third->expression;
    second->expression = fourth->expression;
    first->expression_type = third->expression_type;
    second->expression_type = fourth->expression_type;
    first->span = third->span;
    second->span = fourth->span;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->expression = duplicate_first_expression;
    second->expression = duplicate_second_expression;
    first->expression_type = duplicate_first_type;
    second->expression_type = duplicate_second_type;
    first->span = duplicate_first_span;
    second->span = duplicate_second_span;

    SolIrExpressionId first_expression = first->expression;
    SolIrExpressionId second_expression = second->expression;
    SolIrTypeId first_type = first->expression_type;
    SolIrTypeId second_type = second->expression_type;
    SolSpan first_span = first->span;
    SolSpan second_span = second->span;
    first->expression = loop->condition;
    second->expression = loop->condition;
    first->expression_type = compilation.ir.expressions[loop->condition].type;
    second->expression_type = first->expression_type;
    first->span = compilation.ir.expressions[loop->condition].span;
    second->span = first->span;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    first->expression = first_expression;
    second->expression = second_expression;
    first->expression_type = first_type;
    second->expression_type = second_type;
    first->span = first_span;
    second->span = second_span;
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_terminating_statement_ir(void) {
    const char *source =
        "module terminating_ir\n"
        "function panic_value(message: Text) -> () effects { panic } "
            "{ panic message }\n"
        "function impossible(flag: Bool) -> () "
            "{ while flag invariant { flag } { break } "
            "unreachable because { flag == false } }\n"
        "function guarded(flag: Bool) -> Int64 effects { panic } "
            "{ require flag else { panic \"required\" } return 1 }\n"
        "function contracted(flag: Bool) -> () requires { flag } "
            "{ unreachable because { flag == false } }\n";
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
    CHECK(compilation.ir.unreachable_obligation_count == 2);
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
            CHECK(statement->unreachable_obligations.count == 1);
        }
    }
    CHECK(panic_count == 2 && unreachable_count == 2 && require_count == 1);
    for (size_t index = 0;
        index < compilation.ir.unreachable_obligation_count; ++index) {
        const SolIrUnreachableObligation *obligation
            = &compilation.ir.unreachable_obligations[index];
        CHECK(obligation->id == index);
        CHECK(obligation->statement < compilation.ir.statement_count);
        CHECK(obligation->callable < compilation.ir.callable_count);
        CHECK(obligation->proof < compilation.ir.expression_count);
        CHECK(compilation.ir.types[obligation->proof_type].kind
            == SOL_IR_TYPE_BOOL);
    }
    size_t unreachable_capacity
        = compilation.contracts.unreachable_obligation_capacity;
    compilation.contracts.unreachable_obligation_capacity = 0;
    CHECK(lower_rejected(&compilation));
    compilation.contracts.unreachable_obligation_capacity = unreachable_capacity;
    SolUnreachableObligation *semantic_unreachable
        = compilation.contracts.unreachable_obligations;
    compilation.contracts.unreachable_obligations = NULL;
    CHECK(lower_rejected(&compilation));
    compilation.contracts.unreachable_obligations = semantic_unreachable;
    free_frontend(&compilation);
    CHECK(sol_ir_validate(&compilation.ir, NULL));

    if (compilation.ir.unreachable_obligation_count == 2) {
        SolIrUnreachableObligation first = compilation.ir.unreachable_obligations[0];
        SolIrUnreachableObligation second = compilation.ir.unreachable_obligations[1];
        SolIrSlice first_slice
            = compilation.ir.statements[first.statement].unreachable_obligations;
        SolIrSlice second_slice
            = compilation.ir.statements[second.statement].unreachable_obligations;
        compilation.ir.unreachable_obligations[0] = second;
        compilation.ir.unreachable_obligations[0].id = 0;
        compilation.ir.unreachable_obligations[1] = first;
        compilation.ir.unreachable_obligations[1].id = 1;
        compilation.ir.statements[first.statement].unreachable_obligations.offset = 1;
        compilation.ir.statements[second.statement].unreachable_obligations.offset = 0;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        compilation.ir.unreachable_obligations[0] = first;
        compilation.ir.unreachable_obligations[1] = second;
        compilation.ir.statements[first.statement].unreachable_obligations = first_slice;
        compilation.ir.statements[second.statement].unreachable_obligations = second_slice;
    }

    SolIrUnreachableObligation *obligation
        = &compilation.ir.unreachable_obligations[0];
    SolIrStatement *panic_statement = NULL;
    SolIrStatement *require_statement = NULL;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (panic_statement == NULL
            && compilation.ir.statements[index].kind == SOL_IR_STATEMENT_PANIC) {
            panic_statement = &compilation.ir.statements[index];
        }
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_REQUIRE) {
            require_statement = &compilation.ir.statements[index];
        }
    }
    CHECK(panic_statement != NULL && require_statement != NULL);
    if (panic_statement != NULL && require_statement != NULL) {
        SolIrExpressionId saved_expression = panic_statement->expression;
        panic_statement->expression = require_statement->condition;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        panic_statement->expression = saved_expression;
        SolIrExpressionId saved_condition = require_statement->condition;
        require_statement->condition = panic_statement->expression;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        require_statement->condition = saved_condition;
        saved_expression = require_statement->expression;
        require_statement->expression = require_statement->condition;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        require_statement->expression = saved_expression;
    }
    size_t saved_id = obligation->id;
    obligation->id = compilation.ir.unreachable_obligation_count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    obligation->id = saved_id;

    SolIrStatement *owner = &compilation.ir.statements[obligation->statement];
    owner->expression = obligation->proof;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    owner->expression = SOL_IR_NONE;
    SolIrSlice saved_slice = owner->unreachable_obligations;
    owner->unreachable_obligations.count = 0;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    owner->unreachable_obligations = saved_slice;

    SolIrCallableId saved_callable = obligation->callable;
    obligation->callable = (saved_callable + 1) % compilation.ir.callable_count;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    obligation->callable = saved_callable;

    SolIrExpressionId saved_proof = obligation->proof;
    SolIrTypeId saved_type = obligation->proof_type;
    SolSpan saved_span = obligation->span;
    SolIrExpressionId runtime_bool = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.statement_count; ++index) {
        if (compilation.ir.statements[index].kind == SOL_IR_STATEMENT_REQUIRE) {
            runtime_bool = compilation.ir.statements[index].condition;
        }
    }
    CHECK(runtime_bool != SOL_IR_NONE);
    if (runtime_bool != SOL_IR_NONE) {
        obligation->proof = runtime_bool;
        obligation->proof_type = compilation.ir.expressions[runtime_bool].type;
        obligation->span = compilation.ir.expressions[runtime_bool].span;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
    }
    obligation->proof = saved_proof;
    obligation->proof_type = saved_type;
    obligation->span = saved_span;

    CHECK(compilation.ir.obligation_count != 0);
    if (compilation.ir.obligation_count != 0) {
        SolIrExpressionId predicate = compilation.ir.obligations[0].predicate;
        SolIrCallableId contract_callable = compilation.ir.definitions[
            compilation.ir.obligations[0].owner].callable;
        SolIrUnreachableObligation *contract_proof = NULL;
        for (size_t index = 0;
            index < compilation.ir.unreachable_obligation_count; ++index) {
            if (compilation.ir.unreachable_obligations[index].callable
                == contract_callable) {
                contract_proof = &compilation.ir.unreachable_obligations[index];
            }
        }
        CHECK(contract_proof != NULL);
        SolIrExpressionId contract_saved_proof = contract_proof->proof;
        SolIrTypeId contract_saved_type = contract_proof->proof_type;
        SolSpan contract_saved_span = contract_proof->span;
        contract_proof->proof = predicate;
        contract_proof->proof_type = compilation.ir.expressions[predicate].type;
        contract_proof->span = compilation.ir.expressions[predicate].span;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        contract_proof->proof = contract_saved_proof;
        contract_proof->proof_type = contract_saved_type;
        contract_proof->span = contract_saved_span;
    }
    CHECK(compilation.ir.loop_obligation_count != 0);
    if (compilation.ir.loop_obligation_count != 0) {
        const SolIrLoopObligation *loop = &compilation.ir.loop_obligations[0];
        SolIrUnreachableObligation *loop_proof = NULL;
        for (size_t index = 0;
            index < compilation.ir.unreachable_obligation_count; ++index) {
            if (compilation.ir.unreachable_obligations[index].callable
                == loop->callable) {
                loop_proof = &compilation.ir.unreachable_obligations[index];
            }
        }
        CHECK(loop_proof != NULL);
        SolIrExpressionId loop_saved_proof = loop_proof->proof;
        SolIrTypeId loop_saved_type = loop_proof->proof_type;
        SolSpan loop_saved_span = loop_proof->span;
        loop_proof->proof = loop->expression;
        loop_proof->proof_type = loop->expression_type;
        loop_proof->span = loop->span;
        CHECK(!sol_ir_validate(&compilation.ir, NULL));
        loop_proof->proof = loop_saved_proof;
        loop_proof->proof_type = loop_saved_type;
        loop_proof->span = loop_saved_span;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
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

static void test_failure_ir_and_validation(void) {
    TestCompilation compilation;
    bool compiled = compile_ir(&compilation,
        "module failure_ir\n"
        "enum Problem { low(by: Int64), odd }\n"
        "function check(value: Int64) -> Int64 effects { fails<Problem>, fails<Text> }\n"
        "requires { value < 100 }\n"
        "ensures { result == value }\n"
        "fails {\n"
        "    low(by) when value < 0\n"
        "    odd\n"
        "    Text when value == 7\n"
        "}\n"
        "{\n"
        "    if value < 0 { fail Problem.low(0 - value) }\n"
        "    if value == 7 { fail \"seven\" }\n"
        "    if value == 3 { fail Problem.odd }\n"
        "    return value\n"
        "}\n"
        "function forwards(value: Int64) -> Int64 { return try check(value) }\n"
        "function partial(value: Int64) -> Int64 effects { fails<Text> } "
        "{ return try check(value) recover { Problem => 0 } }\n"
        "function total(value: Int64) -> Int64 effects { pure } "
        "{ return try check(value) recover { low(by) if by > 9 => 9 low(by) => by "
        "odd => 1 Text => 2 } }\n");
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
        } else if (strcmp(callable->name, "partial") == 0) {
            CHECK(count == 1 && text && !problem);
        } else {
            CHECK(strcmp(callable->name, "total") == 0 && count == 0);
        }
    }

    /* Each `try` covers a call that carries both; its arms are for one
       error type each, and a type test matches every error of its type. */
    size_t tries = 0;
    for (size_t index = 0; index < ir->expression_count; ++index) {
        const SolIrExpression *expression = &ir->expressions[index];
        if (expression->kind != SOL_IR_EXPR_TRY) continue;
        ++tries;
        const SolIrExpression *call = &ir->expressions[expression->as.try_expr.call];
        bool text = false;
        CHECK(call->kind == SOL_IR_EXPR_CALL
            && row_error_count(ir, call->as.call.effects, text_type, &text) == 2 && text);
        SolIrSlice arms = expression->as.try_expr.arms;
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
    CHECK(tries == 3);

    size_t fail_statements = 0;
    for (size_t index = 0; index < ir->statement_count; ++index) {
        const SolIrStatement *statement = &ir->statements[index];
        if (statement->kind != SOL_IR_STATEMENT_FAIL) continue;
        ++fail_statements;
        CHECK(statement->expression < ir->expression_count);
        SolIrTypeId type = ir->expressions[statement->expression].type;
        CHECK(type == text_type || type == problem_type);
    }
    CHECK(fail_statements == 3);

    /* requires, ensures, then one obligation per `fails` line. */
    CHECK(ir->obligation_count == 5);
    SolIrObligation *lines[3] = {NULL, NULL, NULL};
    SolIrObligation *requirement = NULL;
    size_t line_count = 0;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == SOL_CONTRACT_REQUIRES) requirement = obligation;
        if (obligation->kind != SOL_CONTRACT_FAILS) {
            CHECK(obligation->pattern == SOL_IR_NONE);
            continue;
        }
        if (line_count < 3) lines[line_count] = obligation;
        ++line_count;
        CHECK(obligation->pattern < ir->pattern_count);
        CHECK(!obligation->result_available && obligation->result_type == SOL_IR_NONE);
        CHECK(obligation->snapshots.count == 0);
    }
    CHECK(line_count == 3 && requirement != NULL);
    if (line_count == 3 && requirement != NULL) {
        CHECK(lines[0]->predicate != SOL_IR_NONE && lines[1]->predicate == SOL_IR_NONE
            && lines[2]->predicate != SOL_IR_NONE);
        CHECK(ir->patterns[lines[0]->pattern].kind == SOL_IR_PATTERN_VARIANT
            && ir->patterns[lines[0]->pattern].type == problem_type);
        CHECK(ir->patterns[lines[1]->pattern].kind == SOL_IR_PATTERN_VARIANT
            && ir->patterns[lines[1]->pattern].type == problem_type);
        CHECK(ir->patterns[lines[2]->pattern].kind == SOL_IR_PATTERN_WILDCARD
            && ir->patterns[lines[2]->pattern].type == text_type);

        /* The error type of a `fails` effect is a type, held without authority. */
        for (size_t index = 0; index < ir->effect_count; ++index) {
            SolIrEffect *effect = &ir->effects[index];
            if (effect->error_type == SOL_IR_NONE) continue;
            SolIrTypeId error_type = effect->error_type;
            effect->error_type = ir->type_count;
            CHECK(validate_rejected(ir));
            effect->error_type = error_type;
            effect->authority_kind = SOL_IR_AUTHORITY_SELF;
            CHECK(validate_rejected(ir));
            effect->authority_kind = SOL_IR_AUTHORITY_NONE;
        }

        SolIrObligation saved = *lines[0];
        lines[0]->pattern = SOL_IR_NONE;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        lines[0]->pattern = ir->pattern_count;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        lines[0]->predicate = ir->expression_count;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        /* A condition is a Bool over the entry state: no result, no `old`. */
        for (size_t index = 0; index < ir->expression_count; ++index) {
            if (ir->expressions[index].kind != SOL_IR_EXPR_INTEGER) continue;
            lines[0]->predicate = index;
            CHECK(validate_rejected(ir));
            break;
        }
        *lines[0] = saved;
        lines[0]->result_available = true;
        lines[0]->result_type = ir->expressions[saved.predicate].type;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        lines[0]->kind = SOL_CONTRACT_REQUIRES;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        lines[0]->kind = SOL_CONTRACT_ENSURES;
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        lines[0]->kind = (SolContractClauseKind)(SOL_CONTRACT_FAILS + 1);
        CHECK(validate_rejected(ir));
        *lines[0] = saved;
        /* Two lines cannot share a pattern, nor a line take an arm's. */
        SolIrPatternId first_pattern = saved.pattern;
        saved = *lines[1];
        lines[1]->pattern = first_pattern;
        CHECK(validate_rejected(ir));
        lines[1]->pattern = ir->arms[0].pattern;
        CHECK(validate_rejected(ir));
        *lines[1] = saved;
        /* Only a `fails` line may be unconditional. */
        saved = *requirement;
        requirement->predicate = SOL_IR_NONE;
        CHECK(validate_rejected(ir));
        *requirement = saved;
        requirement->pattern = lines[1]->pattern;
        CHECK(validate_rejected(ir));
        *requirement = saved;
    }
    CHECK(sol_ir_validate(ir, NULL));
    free_compilation(&compilation);
}

static void test_tuple_ir_ownership_and_validation(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module tuple_ir\n"
        "capability Token { function read() -> Int64 effects { token.read<Self> } }\n"
        "function construct() -> (Int64, Bool) { return (1, true,) }\n"
        "function nested(value: ((Int64, Bool), Text)) -> Bool "
        "{ return value.0.1 }\n"
        "function partial(value: (capability Token, Int64)) -> Int64 { "
        "let moved = value.0 return value.1 }\n"
        "function authority(token: capability Token) -> Int64 "
            "effects { token.read<token> } { let pair = (token, 1) "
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
    if (tuple_type != NULL) {
        SolIrType saved = *tuple_type;
        tuple_type->definition = 0;
        CHECK(validate_rejected(&compilation.ir));
        *tuple_type = saved;
        tuple_type->argument_count = 1;
        CHECK(validate_rejected(&compilation.ir));
        *tuple_type = saved;
        tuple_type->argument_count = 17;
        CHECK(validate_rejected(&compilation.ir));
        *tuple_type = saved;
    }
    if (tuple != NULL) {
        CHECK(tuple->type < compilation.ir.type_count
            && compilation.ir.types[tuple->type].kind == SOL_IR_TYPE_TUPLE);
        CHECK(tuple->as.tuple.operands.count == 2);
        SolIrSlice saved = tuple->as.tuple.operands;
        tuple->as.tuple.operands.count = 1;
        CHECK(validate_rejected(&compilation.ir));
        tuple->as.tuple.operands = saved;
        SolIrOperand *operand = &compilation.ir.operands[saved.offset];
        SolIrOperand saved_operand = *operand;
        operand->formal = 1;
        CHECK(validate_rejected(&compilation.ir));
        *operand = saved_operand;
        operand->access = SOL_ACCESS_SHARED;
        CHECK(validate_rejected(&compilation.ir));
        *operand = saved_operand;
    }
    if (projection != NULL) {
        SolIrProjection saved = *projection;
        CHECK(projection->field == SOL_IR_NONE && projection->index == SOL_IR_NONE);
        projection->field = 0;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->ordinal = 16;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
        projection->type = projection->type == 0 ? 1 : 0;
        CHECK(validate_rejected(&compilation.ir));
        *projection = saved;
    }
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(!compile_ir(&compilation,
        "module tuple_partial_bad\n"
        "function bad<T>(value: (T, Int64)) -> Int64 { "
        "let moved = value.0 let whole = value return whole.1 }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-001"));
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
        "wrapped(Packet { data = (number, true) }) if gate => number "
        "wrapped(Packet { data = (number, true), ignored = _ }) => number + 1 "
        "_ => 0 } }\n"
        "function flags(value: Flags) -> Bool { return match value { "
        "Flags { pair = (left, right) } => left && right } }\n"
        "enum List { nil, cons(tail: List) }\n"
        "function list(value: List, gate: Bool) -> Int64 { return match value { "
        "nil => 0 cons(_) if gate => 1 cons(_) => 2 } }\n"
        "function effectful() -> Bool effects { panic } { panic \"effect\" }\n"
        "function call_effect() -> Bool effects { panic } { return effectful() }\n"
        "function raise(value: Bool) -> Bool effects { fails<Bool> } { "
        "if value { fail value } return value }\n"
        "function propagate(value: Bool) -> Bool effects { fails<Bool> } { "
        "return try raise(value) }\n"
        "function imperative(flag: Bool) -> Bool { return if flag { "
        "var changed: Bool changed = false changed = true changed } else { false } }\n");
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

    if (tuple != NULL) {
        SolIrPatternChild *edge
            = &compilation.ir.pattern_children[tuple->children.offset];
        size_t saved = edge->ordinal;
        edge->ordinal = 1;
        CHECK(validate_rejected(&compilation.ir));
        edge->ordinal = saved;
        SolIrPatternId child = edge->pattern;
        edge->pattern = (SolIrPatternId)(tuple - compilation.ir.patterns);
        CHECK(validate_rejected(&compilation.ir));
        edge->pattern = child;
    }
    for (size_t index = 0; index < compilation.ir.pattern_count; ++index) {
        SolIrPattern *candidate = &compilation.ir.patterns[index];
        if (candidate->kind != SOL_IR_PATTERN_TUPLE
            || candidate->children.count != 2) continue;
        SolIrPatternChild *first = &compilation.ir.pattern_children[
            candidate->children.offset];
        SolIrPatternChild *second = first + 1;
        if (compilation.ir.patterns[first->pattern].type
            != compilation.ir.patterns[second->pattern].type) continue;
        SolIrPatternId saved = second->pattern;
        second->pattern = first->pattern;
        CHECK(validate_rejected(&compilation.ir));
        second->pattern = saved;
        break;
    }
    if (record != NULL) {
        SolIrPatternChild *edge
            = &compilation.ir.pattern_children[record->children.offset];
        SolIrFieldId saved = edge->field;
        edge->field = compilation.ir.field_count;
        CHECK(validate_rejected(&compilation.ir));
        edge->field = saved;
    }
    if (guarded != NULL) {
        SolIrExpressionId saved = guarded->guard;
        for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
            if (compilation.ir.types[compilation.ir.expressions[index].type].kind
                == SOL_IR_TYPE_INT64) {
                guarded->guard = index;
                break;
            }
        }
        CHECK(validate_rejected(&compilation.ir));
        guarded->guard = saved;

        SolIrExpressionId effectful = SOL_IR_NONE;
        SolIrExpressionId imperative = SOL_IR_NONE;
        SolIrExpressionId propagating = SOL_IR_NONE;
        for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
            const SolIrExpression *candidate = &compilation.ir.expressions[index];
            if (candidate->type >= compilation.ir.type_count
                || compilation.ir.types[candidate->type].kind != SOL_IR_TYPE_BOOL) continue;
            if (candidate->kind == SOL_IR_EXPR_CALL
                && candidate->as.call.effects.count != 0) effectful = index;
            if (candidate->kind == SOL_IR_EXPR_TRY) propagating = index;
            if (candidate->kind == SOL_IR_EXPR_BLOCK) {
                for (size_t statement = 0;
                    statement < candidate->as.block.statements.count; ++statement) {
                    SolIrStatementKind kind = compilation.ir.statements[
                        compilation.ir.statement_ids[
                            candidate->as.block.statements.offset + statement]].kind;
                    if (kind == SOL_IR_STATEMENT_ASSIGNMENT
                        || kind == SOL_IR_STATEMENT_DECLARE) imperative = index;
                }
            }
        }
        CHECK(effectful != SOL_IR_NONE && imperative != SOL_IR_NONE
            && propagating != SOL_IR_NONE);
        if (effectful != SOL_IR_NONE) {
            guarded->guard = effectful;
            CHECK(validate_rejected(&compilation.ir));
        }
        if (imperative != SOL_IR_NONE) {
            guarded->guard = imperative;
            CHECK(validate_rejected(&compilation.ir));
        }
        if (propagating != SOL_IR_NONE) {
            guarded->guard = propagating;
            CHECK(validate_rejected(&compilation.ir));
        }
        guarded->guard = saved;
    }

    SolIrPattern *list_nil = NULL;
    SolIrPattern *list_wildcard = NULL;
    SolIrArm *list_guarded = NULL;
    for (size_t index = 0; index < compilation.ir.arm_count; ++index) {
        SolIrArm *arm = &compilation.ir.arms[index];
        SolIrPattern *pattern = &compilation.ir.patterns[arm->pattern];
        if (pattern->kind != SOL_IR_PATTERN_VARIANT) continue;
        const char *name = compilation.ir.variants[pattern->variant].name;
        if (strcmp(name, "nil") == 0) list_nil = pattern;
        if (strcmp(name, "cons") == 0 && pattern->children.count == 1) {
            SolIrPattern *child = &compilation.ir.patterns[
                compilation.ir.pattern_children[pattern->children.offset].pattern];
            if (child->kind == SOL_IR_PATTERN_WILDCARD) list_wildcard = child;
            if (arm->guard != SOL_IR_NONE) list_guarded = arm;
        }
    }
    CHECK(list_nil != NULL && list_wildcard != NULL && list_guarded != NULL);
    if (list_nil != NULL && list_wildcard != NULL) {
        SolIrPattern saved = *list_wildcard;
        *list_wildcard = *list_nil;
        list_wildcard->span = saved.span;
        CHECK(validate_rejected(&compilation.ir));
        *list_wildcard = saved;
    }
    if (list_guarded != NULL) {
        SolIrExpressionId saved = list_guarded->guard;
        list_guarded->guard = SOL_IR_NONE;
        CHECK(validate_rejected(&compilation.ir));
        list_guarded->guard = saved;
    }
    SolIr forged = compilation.ir;
    forged.patterns = NULL;
    CHECK(validate_rejected(&forged));
    forged = compilation.ir;
    forged.pattern_children = NULL;
    CHECK(validate_rejected(&forged));
    free_frontend(&compilation);
    CHECK(sol_ir_validate(&compilation.ir, &compilation.diagnostics));
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);

    CHECK(!compile_ir(&compilation,
        "module guard_move\n"
        /* A generic record is move-only while its type argument is unknown. */
        "record Box<T> { value: T }\n"
        "enum Hold<T> { one(item: Box<T>) }\n"
        "function consume<T>(value: Box<T>, result: Bool) -> Bool { return result }\n"
        "function bad<T>(value: Hold<T>) -> Int64 { return match value { "
        "one(item) if consume(item, true) => 1 one(_) => 0 } }\n"
        "function outer_true<T>(value: Hold<T>, box: Box<T>) -> Bool { "
        "return match value { one(_) if consume(box, true) => consume(box, true) "
        "one(_) => false } }\n"
        "function outer_false<T>(value: Hold<T>, box: Box<T>) -> Bool { "
        "return match value { one(_) if consume(box, false) => true "
        "one(_) => consume(box, true) } }\n"));
    CHECK(has_code(&compilation, "SOL-OWNERSHIP-005"));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module forged_coverage\n"
        "function value(input: Bool) -> Int64 { return match input { "
        "true => 1 false => 0 } }\n"));
    SolIrPattern *false_pattern = NULL;
    for (size_t index = 0; index < compilation.ir.pattern_count; ++index) {
        if (compilation.ir.patterns[index].kind == SOL_IR_PATTERN_BOOL
            && !compilation.ir.patterns[index].boolean) {
            false_pattern = &compilation.ir.patterns[index];
        }
    }
    CHECK(false_pattern != NULL);
    if (false_pattern != NULL) {
        false_pattern->boolean = true;
        CHECK(validate_rejected(&compilation.ir));
    }
    free_compilation(&compilation);
}

static void test_recursive_uninhabited_ir_coverage(void) {
    static const char source[] =
        "module recursive_uninhabited_ir\n"
        "enum Loop { next(value: Loop) }\n"
        "enum First { second(value: Second) }\n"
        "enum Second { first(value: First) }\n"
        "record Holder { value: Nested }\n"
        "enum Nested { tuple(value: (Nested, Bool)), boxed(value: Holder) }\n"
        "enum Generic<T> { next(value: Generic<T>) }\n"
        "enum List { nil, cons(value: List) }\n"
        "function direct(value: Loop) -> Int64 { return match value {} }\n"
        "function mutual(value: First) -> Int64 { return match value {} }\n"
        "function nested(value: Nested) -> Int64 { return match value {} }\n"
        "function generic(value: Generic<Int64>) -> Int64 { return match value {} }\n"
        "function list(value: List) -> Int64 { return match value { "
            "nil => 0 cons(_) => 1 } }\n";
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

    CHECK(compile_ir(&compilation,
        "module malformed_recursive_coverage\n"
        "enum Loop { next(value: Loop) }\n"
        "function direct(value: Loop) -> Int64 { return match value {} }\n"
        "function boolean(value: Bool) -> Bool { return value }\n"));
    SolIrTypeId bool_type = SOL_IR_NONE;
    SolIrTypeId never_type = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.type_count; ++index) {
        if (compilation.ir.types[index].kind == SOL_IR_TYPE_BOOL) bool_type = index;
        if (compilation.ir.types[index].kind == SOL_IR_TYPE_NEVER) never_type = index;
    }
    CHECK(bool_type != SOL_IR_NONE && never_type != SOL_IR_NONE);
    SolIrField *loop_field = NULL;
    for (size_t index = 0; index < compilation.ir.field_count; ++index) {
        SolIrDefinitionId owner = compilation.ir.fields[index].owner;
        if (owner < compilation.ir.definition_count
            && strcmp(compilation.ir.definitions[owner].name, "Loop") == 0) {
            loop_field = &compilation.ir.fields[index];
        }
    }
    CHECK(loop_field != NULL);
    if (loop_field != NULL && bool_type != SOL_IR_NONE && never_type != SOL_IR_NONE) {
        SolIrTypeId saved = loop_field->type;
        loop_field->type = bool_type;
        CHECK(validate_rejected(&compilation.ir));
        loop_field->type = never_type;
        CHECK(sol_ir_validate(&compilation.ir, NULL));
        loop_field->type = saved;
        CHECK(sol_ir_validate(&compilation.ir, NULL));
    }
    free_compilation(&compilation);
}

static void test_entrypoint_metadata_validation(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module entrypoint_ir\n"
        "capability Console {}\n"
        "@entry public function launch() -> Int64 effects { pure } { return 0 }\n"
        "public function other() -> Int64 effects { pure } { return 1 }\n"
        "function value(input: Bool) -> Int64 { return match input { "
        "true => 1 false => 0 } }\n"
        "function truth() -> Bool { return true }\n"));
    CHECK(sol_ir_validate(&compilation.ir, NULL));

    SolIrDefinition *launch = &compilation.ir.definitions[1];
    SolIrDefinition *other = &compilation.ir.definitions[2];
    SolIrDefinition *value = &compilation.ir.definitions[3];
    SolIrDefinition *truth = &compilation.ir.definitions[4];
    other->is_entrypoint = true;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    other->is_entrypoint = false;

    SolIrTypeId result = compilation.ir.callables[launch->callable].result;
    compilation.ir.callables[launch->callable].result
        = compilation.ir.callables[truth->callable].result;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    compilation.ir.callables[launch->callable].result = result;

    launch->is_entrypoint = false;
    value->is_entrypoint = true;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    value->is_entrypoint = false;
    compilation.ir.definitions[0].is_entrypoint = true;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    compilation.ir.definitions[0].is_entrypoint = false;
    launch->is_entrypoint = true;
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);

    CHECK(compile_ir(&compilation,
        "module derived_entry_ir\n"
        "capability Root {}\n"
        "capability Derived derives_from source: capability Root {}\n"
        "public function launch(value: capability Derived) -> () "
        "effects { pure } { () }\n"));
    compilation.ir.definitions[2].is_entrypoint = true;
    CHECK(!sol_ir_validate(&compilation.ir, NULL));
    compilation.ir.definitions[2].is_entrypoint = false;
    CHECK(sol_ir_validate(&compilation.ir, NULL));
    free_compilation(&compilation);
}

static void test_forged_callable_restore_authority_components(void) {
    TestCompilation compilation;
    CHECK(compile_ir(&compilation,
        "module forged_callable_restore_authority\n"
        "capability Token {}\n"
        "record Plain {}\n"
        "record Carries { token: capability Token }\n"
        "enum Choice { empty, token(value: capability Token) }\n"
        "type Wrapped = distinct Int64\n"
        "type Positive = refined Int64 where self > 0\n"
        "record Slot { callback: function() -> Int64 effects { pure } }\n"
        "function restore(callback: function() -> Int64 effects { pure }) -> () effects { pure } "
        "{ var slot = Slot { callback = callback } let saved = slot.callback slot.callback = saved }\n"));
    SolIrType *signature = NULL;
    for (size_t i = 0; i < compilation.ir.type_count; ++i) {
        SolIrType *candidate = &compilation.ir.types[i];
        if (candidate->kind == SOL_IR_TYPE_FUNCTION && candidate->parameter_count == 0
            && candidate->result < compilation.ir.type_count
            && compilation.ir.types[candidate->result].kind == SOL_IR_TYPE_INT64) {
            signature = candidate;
            break;
        }
    }
    CHECK(signature != NULL);
    if (signature != NULL) {
        SolIrTypeId saved = signature->result;
        const SolIrDefinitionKind forbidden[] = {
            SOL_IR_DEFINITION_RECORD, SOL_IR_DEFINITION_ENUM,
            SOL_IR_DEFINITION_DISTINCT, SOL_IR_DEFINITION_REFINED,
            SOL_IR_DEFINITION_CAPABILITY,
        };
        for (size_t kind = 0; kind < sizeof(forbidden) / sizeof(forbidden[0]); ++kind) {
            bool tested = false;
            for (size_t type = 0; type < compilation.ir.type_count; ++type) {
                const SolIrType *candidate = &compilation.ir.types[type];
                if (candidate->kind != SOL_IR_TYPE_NOMINAL
                    || candidate->definition >= compilation.ir.definition_count
                    || compilation.ir.definitions[candidate->definition].kind != forbidden[kind])
                    continue;
                signature->result = type;
                CHECK(!sol_ir_validate(&compilation.ir, NULL));
                tested = true;
            }
            CHECK(tested);
        }
        signature->result = saved;
        CHECK(sol_ir_validate(&compilation.ir, NULL));
    }
    free_compilation(&compilation);
}

int main(void) {
    test_geometric_growth();
    test_complete_ir_and_lifetime();
    test_classified_calls_handler_contract();
    test_variants_nested_arenas_and_evidence();
    test_context_probes_and_escapes();
    test_generic_metadata_and_cycles();
    test_builtin_context_and_propagation_rejection();
    test_record_resolution_and_malformed_rejection();
    test_package_file_lifetime();
    test_forged_ir_domains();
    test_exact_validation_findings();
    test_release_gate_domains();
    test_exact_member_table_ownership();
    test_affine_ownership();
    test_region_cleanup_metadata();
    test_mutable_assignment_ir_and_ownership();
    test_initialization_modify_and_compound_ir();
    test_place_representation_and_validation();
    test_projected_ownership();
    test_exhaustive_validation_domains();
    test_loop_ir_and_ownership();
    test_loop_obligation_ir();
    test_terminating_statement_ir();
    test_failure_ir_and_validation();
    test_tuple_ir_ownership_and_validation();
    test_recursive_pattern_ir_and_guards();
    test_recursive_uninhabited_ir_coverage();
    test_entrypoint_metadata_validation();
    test_forged_callable_restore_authority_components();
    if (failures != 0) fprintf(stderr, "%d IR test failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
