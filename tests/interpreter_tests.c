#include "sol/interpreter.h"
#include "sol/lexer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree syntax;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    SolIr ir;
} Compilation;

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

/* The Option enum a test source declares, located the way the prelude's is. */
static bool find_option(const SolIr *ir, SolIrOption *option) {
    *option = (SolIrOption){SOL_IR_NONE, SOL_IR_NONE, SOL_IR_NONE};
    for (size_t index = 0; index < ir->definition_count; ++index) {
        const SolIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != SOL_IR_DEFINITION_ENUM
            || strcmp(definition->name, "Option") != 0) continue;
        option->definition = index;
        for (size_t variant = 0; variant < definition->variants.count; ++variant) {
            SolIrVariantId id = definition->variants.offset + variant;
            if (strcmp(ir->variants[id].name, "none") == 0) option->none = id;
            if (strcmp(ir->variants[id].name, "some") == 0) option->some = id;
        }
    }
    return option->definition != SOL_IR_NONE && option->none != SOL_IR_NONE
        && option->some != SOL_IR_NONE;
}

static bool make_option(SolInterpreterValue *value, const SolIrOption *option,
    const SolInterpreterValue *payload) {
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_ENUM;
    value->as.aggregate.definition = option->definition;
    value->as.aggregate.variant = payload == NULL ? option->none : option->some;
    if (payload == NULL) return true;
    value->as.aggregate.fields = calloc(1, sizeof(*value->as.aggregate.fields));
    if (value->as.aggregate.fields == NULL) return false;
    value->as.aggregate.field_count = 1;
    return sol_interpreter_value_clone(&value->as.aggregate.fields[0], payload);
}

/* A value of the enum variant with this name, with at most one payload. */
static bool make_variant(SolInterpreterValue *value, const SolIr *ir, const char *name,
    const SolInterpreterValue *payload) {
    sol_interpreter_value_init(value);
    for (size_t index = 0; index < ir->variant_count; ++index) {
        if (strcmp(ir->variants[index].name, name) != 0) continue;
        value->kind = SOL_INTERPRETER_VALUE_ENUM;
        value->as.aggregate.definition = ir->variants[index].owner;
        value->as.aggregate.variant = index;
        if (payload == NULL) return true;
        value->as.aggregate.fields = calloc(1, sizeof(*value->as.aggregate.fields));
        if (value->as.aggregate.fields == NULL) return false;
        value->as.aggregate.field_count = 1;
        return sol_interpreter_value_clone(&value->as.aggregate.fields[0], payload);
    }
    return false;
}

/* The span of the first `needle` after the first `anchor` in the IR's source. */
static SolSpan span_after(const SolIr *ir, const char *anchor, const char *needle) {
    size_t anchor_length = strlen(anchor);
    size_t needle_length = strlen(needle);
    size_t start = 0;
    while (start + anchor_length <= ir->source_length
        && memcmp(ir->source_bytes + start, anchor, anchor_length) != 0) ++start;
    while (start + needle_length <= ir->source_length
        && memcmp(ir->source_bytes + start, needle, needle_length) != 0) ++start;
    CHECK(start + needle_length <= ir->source_length);
    return (SolSpan){start, start + needle_length};
}


/* The run ended with exactly this diagnostic. */
static void check_diagnostic(const SolInterpreterResult *result, SolInterpreterCode code,
    SolSpan span, const char *message) {
    CHECK(result->diagnostic.code == code);
    CHECK(result->diagnostic.span.start == span.start
        && result->diagnostic.span.end == span.end);
    CHECK(strcmp(result->diagnostic.message, message) == 0);
}

static bool compile(Compilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    sol_tokens_init(&compilation->tokens);
    sol_diagnostics_init(&compilation->diagnostics);
    sol_syntax_tree_init(&compilation->syntax);
    sol_hir_module_init(&compilation->hir);
    sol_type_table_init(&compilation->types);
    sol_effect_table_init(&compilation->effects);
    sol_contract_table_init(&compilation->contracts);
    sol_ir_init(&compilation->ir);
    return test_source_from_text(&compilation->source, "interpreter.sol", text)
        && sol_lex(&compilation->source, &compilation->tokens,
            &compilation->diagnostics)
        && sol_parse(&compilation->source, &compilation->tokens,
            &compilation->syntax, &compilation->diagnostics)
        && sol_hir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->diagnostics)
        && sol_type_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->diagnostics)
        && sol_effect_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->diagnostics)
        && sol_contract_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics)
        && sol_ir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->ir,
            &compilation->diagnostics);
}

static void free_frontend(Compilation *compilation) {
    sol_contract_table_free(&compilation->contracts);
    sol_effect_table_free(&compilation->effects);
    sol_type_table_free(&compilation->types);
    sol_hir_module_free(&compilation->hir);
    sol_syntax_tree_free(&compilation->syntax);
    sol_tokens_free(&compilation->tokens);
    sol_source_free(&compilation->source);
}

static void free_compilation(Compilation *compilation) {
    sol_ir_free(&compilation->ir);
    free_frontend(compilation);
    sol_diagnostics_free(&compilation->diagnostics);
}

static SolIrCallableId callable(const SolIr *ir, const char *name) {
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (ir->callables[index].kind == SOL_IR_CALLABLE_FUNCTION
            && strcmp(ir->callables[index].name, name) == 0) return index;
    }
    return SOL_IR_NONE;
}

static bool has_code(const Compilation *compilation, const char *code) {
    for (size_t index = 0; index < compilation->diagnostics.count; ++index) {
        if (strcmp(compilation->diagnostics.items[index].code, code) == 0) return true;
    }
    return false;
}

static bool run(const SolIr *ir, const char *name,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterLimits limits,
    SolInterpreterHostOperation host, void *context,
    SolInterpreterResult *result) {
    SolInterpreterRequest request;
    memset(&request, 0, sizeof(request));
    request.ir = ir;
    request.callable = callable(ir, name);
    request.definition = SOL_IR_NONE;
    request.arguments = arguments;
    request.argument_count = argument_count;
    request.limits = limits;
    request.host_operation = host;
    request.host_context = context;
    return sol_interpret(&request, result);
}

static void test_primitives_control_and_lifetime(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module runtime\n"
        "function arithmetic() -> Int64 { return (2 + 3) * 4 - 6 / 2 + 7 % 4 }\n"
        "function compare() -> Bool { return 2 < 3 && 4 >= 4 && !(1 == 2) }\n"
        "function short(flag: Bool) -> Bool { return flag && (1 / 0 == 0) }\n"
        "function choose(flag: Bool) -> Int64 { return if flag { 7 } else { 9 } }\n"
        "function nested() -> Int64 { { { return 12 }\n0 } }\n"
        "function recurse(value: Int64) -> Int64 effects { diverge } "
        "{ return if value == 0 { 0 } else { recurse(value - 1) } }\n"
        "function overflow() -> Int64 { return 9223372036854775807 + 1 }\n"
        "function sub_overflow() -> Int64 { return (-9223372036854775807 - 1) - 1 }\n"
        "function mul_overflow() -> Int64 { return 9223372036854775807 * 2 }\n"
        "function neg_overflow() -> Int64 { return -(-9223372036854775807 - 1) }\n"
        "function min_div() -> Int64 { return (-9223372036854775807 - 1) / -1 }\n"
        "function min_rem() -> Int64 { return (-9223372036854775807 - 1) % -1 }\n"
        "function zero() -> Int64 { return 1 / 0 }\n"
        "function text() -> Text { return \"abcd\" }\n"));
    free_frontend(&compilation);

    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "arithmetic", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64);
    CHECK(result.value.as.integer == 20);
    sol_interpreter_result_free(&result);

    CHECK(run(&compilation.ir, "compare", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL && result.value.as.boolean);
    sol_interpreter_result_free(&result);

    SolInterpreterValue argument;
    sol_interpreter_value_bool(&argument, false);
    CHECK(run(&compilation.ir, "short", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL && !result.value.as.boolean);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    CHECK(run(&compilation.ir, "nested", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 12);
    sol_interpreter_result_free(&result);

    CHECK(!run(&compilation.ir, "overflow", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INTEGER_OVERFLOW);
    sol_interpreter_result_free(&result);
    static const char *overflow_names[] = {
        "sub_overflow", "mul_overflow", "neg_overflow", "min_div", "min_rem",
    };
    for (size_t index = 0; index < 5; ++index) {
        CHECK(!run(&compilation.ir, overflow_names[index], NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INTEGER_OVERFLOW);
        sol_interpreter_result_free(&result);
    }
    CHECK(!run(&compilation.ir, "zero", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    CHECK(result.diagnostic.line == 15 && result.diagnostic.column == 35);
    CHECK(result.diagnostic.file_offset
        == (size_t)(strstr(compilation.ir.source_bytes, "1 / 0 }")
            - compilation.ir.source_bytes));
    sol_interpreter_result_free(&result);

    /* A native stack budget ends runaway recursion with a diagnostic even when
       the nominal call depth limit is far beyond what the C stack can hold. */
    sol_interpreter_value_int64(&argument, 100000000);
    SolInterpreterRequest budgeted;
    memset(&budgeted, 0, sizeof(budgeted));
    budgeted.ir = &compilation.ir;
    budgeted.callable = callable(&compilation.ir, "recurse");
    budgeted.definition = SOL_IR_NONE;
    budgeted.arguments = &argument;
    budgeted.argument_count = 1;
    budgeted.limits = (SolInterpreterLimits){
        1000000000, 100000000, 1000000000, 1000, 10};
    budgeted.stack_bytes = 256 * 1024;
    CHECK(!sol_interpret(&budgeted, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT);
    CHECK(strcmp(result.diagnostic.message, "call stack budget exceeded") == 0);
    CHECK(result.used.call_depth > 1 && result.used.call_depth < 100000000);
    /* Frame sizes depend on the build (sanitizers make them several times
       larger), so size the sufficient budget from the depth the first budget
       reached: room for twice the eight levels needed, on top of it. */
    size_t level_bytes = budgeted.stack_bytes
        / (result.used.call_depth > 1 ? result.used.call_depth : 1);
    sol_interpreter_result_free(&result);
    budgeted.stack_bytes += 16 * level_bytes;
    budgeted.limits.call_depth = 8;
    CHECK(!sol_interpret(&budgeted, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT);
    CHECK(strcmp(result.diagnostic.message, "call depth limit exceeded") == 0);
    CHECK(result.used.call_depth == 8);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    sol_interpreter_value_int64(&argument, 20);
    CHECK(!run(&compilation.ir, "recurse", &argument, 1,
        (SolInterpreterLimits){1000, 3, 1000, 1000, 10},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "recurse", &argument, 1,
        (SolInterpreterLimits){3, 100, 1000, 1000, 10},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_STEP_LIMIT);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);
    CHECK(!run(&compilation.ir, "arithmetic", NULL, 0,
        (SolInterpreterLimits){100, 100, 1, 100, 10},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_VALUE_LIMIT);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "text", NULL, 0,
        (SolInterpreterLimits){100, 100, 100, 3, 10},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_TEXT_LIMIT);
    sol_interpreter_result_free(&result);
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_STRING) continue;
        char *saved = expression->as.string;
        expression->as.string = NULL;
        SolDiagnostics malformed;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        CHECK(!run(&compilation.ir, "text", NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        sol_interpreter_result_free(&result);
        expression->as.string = saved;
        break;
    }
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_place_projection_execution(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module place_runtime\n"
        "record Box<T> { value: T }\n"
        "record Outer<T> { box: Box<T> }\n"
        "function make() -> Outer<Int64> { return Outer<Int64> { "
        "box = Box<Int64> { value = 17 } } }\n"
        "function computed() -> Int64 { return make().box.value }\n"
        "function local() -> Int64 { let value = make()\nreturn value.box.value }\n"
        "record Inner { value: Int64 }\n"
        "record CopyOuter { inner: Inner }\n"
        "function repeated() -> Int64 { let value = CopyOuter { inner = Inner { value = 8 } }\n"
        "let first = value.inner.value\nreturn first + value.inner.value }\n"));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "computed", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 17);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "local", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 17);
    size_t local_steps = result.used.steps;
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "repeated", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 16);
    sol_interpreter_result_free(&result);
    CHECK(local_steps > 2);
    SolSpan expected_limit_span = {0};
    for (size_t index = 0; index < compilation.ir.place_count; ++index) {
        const SolIrPlace *place = &compilation.ir.places[index];
        if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL
            || place->local >= compilation.ir.local_count
            || place->projections.count != 2) continue;
        SolIrDefinitionId owner = compilation.ir.locals[place->local].owner;
        if (owner < compilation.ir.definition_count
            && strcmp(compilation.ir.definitions[owner].name, "local") == 0) {
            expected_limit_span
                = compilation.ir.projections[place->projections.offset].span;
        }
    }
    CHECK(expected_limit_span.end > expected_limit_span.start);
    CHECK(!run(&compilation.ir, "local", NULL, 0,
        (SolInterpreterLimits){local_steps - 2, SIZE_MAX, SIZE_MAX, SIZE_MAX,
            SIZE_MAX}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_STEP_LIMIT);
    CHECK(result.diagnostic.span.start == expected_limit_span.start
        && result.diagnostic.span.end == expected_limit_span.end);
    CHECK(result.used.steps == local_steps - 2);
    sol_interpreter_result_free(&result);
    free_compilation(&compilation);
}

static void test_assignment_replacement_and_failure(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module assignment_runtime\n"
        "function replaced() -> Int64 { var value = 1\nvalue = 2\nreturn value }\n"
        "function failed() -> Int64 { var value = 1\nvalue = 2\nvalue = 1 / 0\n"
        "return value }\n"));
    free_frontend(&compilation);
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "replaced", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_OK);
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 2);
    sol_interpreter_result_free(&result);

    CHECK(!run(&compilation.ir, "failed", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_compound_runtime(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module compound_runtime\n"
        "record Pair { value: Int64 }\n"
        "function direct() -> Int64 { var value: Int64 = 20\nvalue += 5\n"
        "value -= 3\nvalue *= 2\nvalue /= 4\nvalue %= 9\nreturn value }\n"
        "function projected() -> Int64 { var pair = Pair { value = 7 }\n"
        "pair.value *= 6\npair.value %= 10\nreturn pair.value }\n"
        "function set(value: inout Int64) -> () { value = 9 }\n"
        "function modified_call() -> Int64 { var value = 1\nset(value)\n"
        "return value }\n"
        "function returned() -> Int64 { var value = 1\nvalue += { return 7 } }\n"
        "function projected_only() -> () { var pair = Pair { value = 7 }\n"
        "pair.value += 2 }\n"
        "function overflow() -> Int64 { var value = 9223372036854775807\n"
        "value += 1\nreturn value }\n"
        "function zero() -> Int64 { var value = 8\nvalue /= 0\nreturn value }\n");
    if (!compiled) sol_diagnostics_render_human(
        stderr, &compilation.source, &compilation.diagnostics);
    CHECK(compiled);
    free_frontend(&compilation);
    SolInterpreterResult result;
    const struct { const char *name; int64_t expected; } values[] = {
        {"direct", 2}, {"projected", 2},
        {"modified_call", 9}, {"returned", 7},
    };
    for (size_t index = 0; index < sizeof(values) / sizeof(values[0]); ++index) {
        CHECK(run(&compilation.ir, values[index].name, NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == values[index].expected);
        sol_interpreter_result_free(&result);
    }
    CHECK(!run(&compilation.ir, "overflow", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INTEGER_OVERFLOW);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "zero", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "projected_only", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    size_t projected_steps = result.used.steps;
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "projected_only", NULL, 0,
        (SolInterpreterLimits){projected_steps - 1, SIZE_MAX, SIZE_MAX, SIZE_MAX,
            SIZE_MAX}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_STEP_LIMIT);
    sol_interpreter_result_free(&result);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_projected_moves_assignments_and_inout(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module projected_runtime\n"
        "record Payload<T> { value: T }\n"
        "record AffinePair { payload: Payload<Int64>, right: Int64 }\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "trait Bump { function bump(self: inout Self) -> () effects { pure } }\n"
        "implementation Bump for Pair { function bump(self: inout Self) -> () "
        "effects { pure } { self.left = 6 } }\n"
        "trait SetValue { function set_value(self: inout Self) -> () effects { pure } }\n"
        "implementation SetValue for Int64 { function set_value(self: inout Self) -> () "
        "effects { pure } { self = 12 } }\n"
        "function hole() -> Int64 effects { pure } { let pair = AffinePair { "
        "payload = Payload<Int64> { value = 1 }, right = 9 }\n"
        "let moved = pair.payload\nreturn pair.right }\n"
        "function reinit() -> Int64 effects { pure } { var pair = AffinePair { "
        "payload = Payload<Int64> { value = 1 }, right = 4 }\n"
        "let moved = pair.payload\npair.payload = moved\n"
        "return pair.payload.value + pair.right }\n"
        "function replaced() -> Int64 { var pair = Pair { left = 1, right = 3 }\n"
        "pair.left = 2\nreturn pair.left + pair.right }\n"
        "function failed() -> Int64 { var pair = Pair { left = 1, right = 3 }\n"
        "pair.left = 1 / 0\nreturn pair.left }\n"
        "function set(value: inout Int64) -> () { value = 7 }\n"
        "function set_both(left: inout Int64, right: inout Int64) -> () { "
        "left = 7\nright = 8 }\n"
        "function early(value: inout Int64) -> () { value = 10\nreturn () }\n"
        "function changed(value: inout Int64) -> () effects { fails<Text> } "
        "{ value = 11\nfail \"stop\" }\n"
        "function swap_in(pair: inout Pair) -> () effects { fails<Text> } "
        "{ pair = Pair { left = 40, right = 50 }\nfail \"whole\" }\n"
        "function forward(value: inout Int64) -> () { set(value) }\n"
        "function apply(callback: function(inout Int64) -> () effects { pure }, "
        "value: inout Int64) -> () effects { pure } { callback(value) }\n"
        "function trap(value: inout Int64) -> () { value = 8\nlet bad = 1 / 0 }\n"
        "function scalar() -> Int64 { var value = 1\nset(value)\nreturn value }\n"
        "function early_return() -> Int64 { var value = 1\nearly(value)\nreturn value }\n"
        "function propagation() -> Int64 effects { fails<Text> } { var value = 1\n"
        "try changed(value)\nreturn value }\n"
        "function rolled_back() -> Int64 { var value = 1\n"
        "try changed(value) recover { Text => () }\nreturn value }\n"
        "function rolled_back_field() -> Int64 { var pair = Pair { left = 1, right = 2 }\n"
        "try changed(pair.left) recover { Text => () }\n"
        "return pair.left * 10 + pair.right }\n"
        "function rolled_back_record() -> Int64 { var pair = Pair { left = 1, right = 2 }\n"
        "try swap_in(pair) recover { Text => () }\n"
        "return pair.left * 10 + pair.right }\n"
        "function retried() -> Int64 { var value = 1\n"
        "try changed(value) recover { Text => { set(value) } }\nreturn value }\n"
        "function nested() -> Int64 { var pair = Pair { left = 1, right = 2 }\n"
        "set(pair.left)\nreturn pair.left + pair.right }\n"
        "function recursive() -> Int64 { var value = 1\nforward(value)\nreturn value }\n"
        "function callback() -> Int64 effects { pure } { var value = 1\n"
        "apply(set, value)\nreturn value }\n"
        "function method() -> Int64 effects { pure } { var pair = Pair { "
        "left = 1, right = 2 }\npair.bump()\nreturn pair.left + pair.right }\n"
        "function projected_method() -> Int64 effects { pure } { var pair = Pair { "
        "left = 1, right = 2 }\npair.left.set_value()\nreturn pair.left + pair.right }\n"
        "function failed_writeback() -> Int64 { var value = 1\ntrap(value)\nreturn value }\n"
        "function projected_only() -> () { var pair = Pair { left = 1, right = 2 }\n"
        "pair.left = 3 }\n"
        "function atomic_writeback() -> () { var pair = Pair { left = 1, right = 2 }\n"
        "set_both(pair.left, pair.right) }\n");
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(compiled);
    free_frontend(&compilation);
    SolInterpreterResult result;
    const struct { const char *name; int64_t expected; } values[] = {
        {"hole", 9}, {"reinit", 5}, {"replaced", 5}, {"scalar", 7},
        {"early_return", 10}, {"nested", 9}, {"recursive", 7}, {"callback", 7},
        {"method", 8},
        {"projected_method", 14},
        /* A failed call leaves its `inout` arguments as they were. */
        {"rolled_back", 1}, {"rolled_back_field", 12}, {"rolled_back_record", 12},
        {"retried", 7},
    };
    for (size_t index = 0; index < sizeof(values) / sizeof(values[0]); ++index) {
        CHECK(run(&compilation.ir, values[index].name, NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == values[index].expected);
        sol_interpreter_result_free(&result);
    }
    CHECK(run(&compilation.ir, "reinit", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);
    /* The failure passes through `propagation` and ends the run. */
    CHECK(!run(&compilation.ir, "propagation", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function changed", "fail \"stop\""),
        "unhandled failure: \"stop\"");
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "replaced", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "failed", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "failed_writeback", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    const char *metered[] = {"projected_only", "atomic_writeback"};
    for (size_t index = 0; index < sizeof(metered) / sizeof(metered[0]); ++index) {
        CHECK(run(&compilation.ir, metered[index], NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        size_t steps = result.used.steps;
        sol_interpreter_result_free(&result);
        CHECK(!run(&compilation.ir, metered[index], NULL, 0,
            (SolInterpreterLimits){steps - 1, SIZE_MAX, SIZE_MAX, SIZE_MAX,
                SIZE_MAX}, NULL, NULL, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_STEP_LIMIT);
        CHECK(result.used.steps == steps - 1);
        sol_interpreter_result_free(&result);
    }
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void check_invalid_request(const SolInterpreterRequest *request) {
    SolInterpreterResult result;
    CHECK(!sol_interpret(request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
}

static void test_malformed_top_level_requests(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module malformed_requests\n"
        "function value() -> Int64 { return 1 }\n"
        "function mutate(value: inout Int64) -> () { value = 2 }\n"
        "test \"truth\" true\n"));
    SolIrCallableId function = callable(&compilation.ir, "value");
    SolIrCallableId test = SOL_IR_NONE;
    SolIrDefinitionId function_definition = SOL_IR_NONE;
    SolIrDefinitionId test_definition = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        if (compilation.ir.callables[index].kind == SOL_IR_CALLABLE_TEST) test = index;
    }
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_FUNCTION) {
            function_definition = index;
        } else if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_TEST) {
            test_definition = index;
        }
    }
    CHECK(function != SOL_IR_NONE && test != SOL_IR_NONE);
    CHECK(function_definition != SOL_IR_NONE && test_definition != SOL_IR_NONE);

    SolInterpreterResult result;
    CHECK(!sol_interpret(NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    SolInterpreterRequest request;
    memset(&request, 0, sizeof(request));
    request.callable = SOL_IR_NONE;
    request.definition = SOL_IR_NONE;
    check_invalid_request(&request);
    request.ir = &compilation.ir;
    check_invalid_request(&request);

    request.callable = compilation.ir.callable_count;
    request.definition = SOL_IR_NONE;
    check_invalid_request(&request);
    request.callable = function;
    request.argument_count = 1;
    check_invalid_request(&request);
    request.argument_count = 0;
    request.type_argument_count = 1;
    check_invalid_request(&request);
    request.type_argument_count = 0;
    request.evidence.count = 1;
    check_invalid_request(&request);
    request.evidence.count = 0;

    request.callable = test;
    check_invalid_request(&request);
    request.callable = function;
    request.test_entry = true;
    check_invalid_request(&request);
    request.callable = SOL_IR_NONE;
    request.definition = function_definition;
    check_invalid_request(&request);
    request.test_entry = false;
    request.definition = test_definition;
    check_invalid_request(&request);
    CHECK(!sol_interpret(&request, NULL));

    SolInterpreterValue input;
    sol_interpreter_value_int64(&input, 1);
    CHECK(!run(&compilation.ir, "mutate", &input, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(input.kind == SOL_INTERPRETER_VALUE_INT64 && input.as.integer == 1);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&input);

    free_compilation(&compilation);
}

static void test_data_callbacks_generics_and_traits(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module values\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "record Box { value: Int64 }\n"
        "enum Choice { yes(value: Int64), no }\n"
        "enum Single { one(value: Int64) }\n"
        "enum Duo { pair(left: Int64, right: Int64) }\n"
        "type Meter = distinct Int64\n"
        "trait Increment { function increment(self: Self) -> Int64 effects { pure } }\n"
        "implementation Increment for Int64 { "
        "function increment(self: Self) -> Int64 effects { pure } { return self + 1 } }\n"
        "function pair() -> Int64 { let value = Pair { right = 8, left = 3 }\n"
        "return value.left + value.right }\n"
        "function box_value(value: Box) -> Int64 { return value.value }\n"
        "function single_value(value: Single) -> Int64 "
        "{ return match value { one(item) => item } }\n"
        "function choice(flag: Bool) -> Int64 { return match if flag { Choice.yes(5) } "
        "else { Choice.no } { yes(value) => value, no => 0 } }\n"
        "function enum_pair() -> Int64 { let value = Duo.pair(right = 4, left = 3)\n"
        "return match value { pair(left, right) => left * 10 + right } }\n"
        "function unwrap(value: Option<Int64>) -> Option<Int64> "
        "{ return match value { some(item) => Option.some(item + 1), "
        "none => Option.none } }\n"
        "enum Failure { bad }\n"
        "enum Outcome<T, E> { ok(value: T), err(error: E) }\n"
        "function unwrap_outcome(value: Outcome<Int64, Failure>) -> Int64 "
        "effects { fails<Failure> } "
        "{ return match value { ok(item) => item + 1, err(error) => { fail error } } }\n"
        "function relay(value: Outcome<Int64, Failure>) -> Int64 "
        "effects { fails<Failure> } { return try unwrap_outcome(value) + 100 }\n"
        "function recovered(value: Outcome<Int64, Failure>) -> Int64 "
        "{ return try relay(value) recover { bad => 0 - 1 } }\n"
        "function sum(left: Int64, right: Int64) -> Int64 effects { fails<Failure> } "
        "{ return left + right }\n"
        "function operand(value: Outcome<Int64, Failure>) -> Int64 "
        "effects { fails<Failure> } "
        "{ return try sum(1, try unwrap_outcome(value)) recover { bad => 0 - 2 } }\n"
        "function structural() -> Bool { return Pair { left = 1, right = 2 } "
        "== Pair { right = 2, left = 1 } && Option.some(1) != Option.none }\n"
        "function identity(value: Int64) -> Int64 { return value }\n"
        "function apply(callback: function(Int64) -> Int64 effects { pure }, value: Int64) "
        "-> Int64 { return callback(value) }\n"
        "function callback() -> Int64 { return apply(identity, 11) }\n"
        "function generic<T>(value: T) -> T { return value }\n"
        "function generic_int() -> Int64 { return generic(17) }\n"
        "function bounded<T: Increment>(value: T) -> Int64 effects { pure } "
        "{ return value.increment() }\n"
        "function trait_value(value: Int64) -> Int64 effects { pure } "
        "{ return bounded(value) }\n"
        "function meter() -> Meter { return Meter(4) }\n"));

    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "pair", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.as.integer == 11);
    sol_interpreter_result_free(&result);

    SolIrDefinitionId box_definition = SOL_IR_NONE;
    SolIrDefinitionId single_definition = SOL_IR_NONE;
    SolIrVariantId single_variant = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Box") == 0) {
            box_definition = index;
        } else if (strcmp(compilation.ir.definitions[index].name, "Single") == 0) {
            single_definition = index;
        }
    }
    for (size_t index = 0; index < compilation.ir.variant_count; ++index) {
        if (compilation.ir.variants[index].owner == single_definition) {
            single_variant = index;
        }
    }
    SolInterpreterValue malformed_aggregate;
    sol_interpreter_value_init(&malformed_aggregate);
    malformed_aggregate.kind = SOL_INTERPRETER_VALUE_RECORD;
    malformed_aggregate.as.aggregate.definition = box_definition;
    malformed_aggregate.as.aggregate.variant = SOL_IR_NONE;
    malformed_aggregate.as.aggregate.field_count = 1;
    CHECK(!run(&compilation.ir, "box_value", &malformed_aggregate, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_aggregate);
    sol_interpreter_value_init(&malformed_aggregate);
    malformed_aggregate.kind = SOL_INTERPRETER_VALUE_RECORD;
    malformed_aggregate.as.aggregate.definition = box_definition;
    malformed_aggregate.as.aggregate.variant = SOL_IR_NONE;
    malformed_aggregate.as.aggregate.fields = &malformed_aggregate;
    malformed_aggregate.as.aggregate.field_count = 1;
    CHECK(!run(&compilation.ir, "box_value", &malformed_aggregate, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_aggregate);
    sol_interpreter_value_init(&malformed_aggregate);
    malformed_aggregate.kind = SOL_INTERPRETER_VALUE_ENUM;
    malformed_aggregate.as.aggregate.definition = single_definition;
    malformed_aggregate.as.aggregate.variant = single_variant;
    malformed_aggregate.as.aggregate.field_count = 1;
    CHECK(!run(&compilation.ir, "single_value", &malformed_aggregate, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_aggregate);
    CHECK(run(&compilation.ir, "callback", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 11);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "generic_int", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 17);
    sol_interpreter_result_free(&result);

    SolInterpreterValue boolean;
    sol_interpreter_value_bool(&boolean, true);
    CHECK(run(&compilation.ir, "choice", &boolean, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 5);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&boolean);
    CHECK(run(&compilation.ir, "enum_pair", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 34);
    sol_interpreter_result_free(&result);

    SolInterpreterValue payload;
    SolInterpreterValue sum;
    sol_interpreter_value_int64(&payload, 6);
    SolIrOption option;
    /* The test source declares Option itself, as the prelude does. */
    CHECK(find_option(&compilation.ir, &option));
    CHECK(make_option(&sum, &option, &payload));
    CHECK(run(&compilation.ir, "unwrap", &sum, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_ENUM
        && result.value.as.aggregate.variant == option.some
        && result.value.as.aggregate.field_count == 1
        && result.value.as.aggregate.fields[0].as.integer == 7);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&sum);
    CHECK(make_option(&sum, &option, NULL));
    CHECK(run(&compilation.ir, "unwrap", &sum, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_ENUM
        && result.value.as.aggregate.variant == option.none
        && result.value.as.aggregate.field_count == 0);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&sum);
    sol_interpreter_value_free(&payload);

    /* A call that returns: its value, through one frame, two, and a `try`
       with arms that are not needed. */
    sol_interpreter_value_int64(&payload, 3);
    CHECK(make_variant(&sum, &compilation.ir, "ok", &payload));
    const struct { const char *name; int64_t returned; } returning[] = {
        {"unwrap_outcome", 4}, {"relay", 104}, {"recovered", 104}, {"operand", 5},
    };
    for (size_t index = 0; index < sizeof(returning) / sizeof(returning[0]); ++index) {
        CHECK(run(&compilation.ir, returning[index].name, &sum, 1,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == returning[index].returned);
        sol_interpreter_result_free(&result);
    }
    sol_interpreter_value_free(&sum);
    sol_interpreter_value_free(&payload);

    /* One that fails: nothing recovers it in the first two, so the run ends
       with the error and the `fail` site; `recovered` takes it in its arm. */
    CHECK(make_variant(&payload, &compilation.ir, "bad", NULL));
    CHECK(make_variant(&sum, &compilation.ir, "err", &payload));
    SolSpan raised = span_after(&compilation.ir, "function unwrap_outcome", "fail error");
    const char *const escaping[] = {"unwrap_outcome", "relay", "operand"};
    for (size_t index = 0; index < sizeof(escaping) / sizeof(escaping[0]); ++index) {
        /* In `operand` the failing call is an operand of the call the
           `try ... recover` covers, so those arms do not apply to it. */
        CHECK(!run(&compilation.ir, escaping[index], &sum, 1,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE, raised,
            "unhandled failure: Failure.bad");
        /* The result holds the error the run failed with. */
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_ENUM
            && result.value.as.aggregate.field_count == 0);
        sol_interpreter_result_free(&result);
    }
    CHECK(run(&compilation.ir, "recovered", &sum, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == -1);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&sum);
    sol_interpreter_value_free(&payload);

    CHECK(run(&compilation.ir, "structural", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL && result.value.as.boolean);
    SolInterpreterLimits first_used = result.used;
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "structural", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(memcmp(&first_used, &result.used, sizeof(first_used)) == 0);
    sol_interpreter_result_free(&result);

    SolInterpreterValue argument;
    sol_interpreter_value_int64(&argument, 9);
    CHECK(run(&compilation.ir, "trait_value", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 10);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    CHECK(run(&compilation.ir, "meter", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_DISTINCT);
    CHECK(result.value.as.distinct.value->as.integer == 4);
    sol_interpreter_result_free(&result);

    SolIrArm *payload_arm = NULL;
    SolIrArm *payloadless_arm = NULL;
    for (size_t index = 0; index < compilation.ir.arm_count; ++index) {
        SolIrArm *arm = &compilation.ir.arms[index];
        if (compilation.ir.patterns[arm->pattern].kind
            != SOL_IR_PATTERN_VARIANT) continue;
        if (arm->bindings.count == 0) payloadless_arm = arm;
        else if (payload_arm == NULL) payload_arm = arm;
    }
    CHECK(payload_arm != NULL && payloadless_arm != NULL);
    if (payload_arm != NULL && payloadless_arm != NULL) {
        SolIrSlice saved = payload_arm->bindings;
        payload_arm->bindings.count = 0;
        SolDiagnostics malformed;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        sol_interpreter_value_bool(&boolean, true);
        CHECK(!run(&compilation.ir, "choice", &boolean, 1,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        sol_interpreter_result_free(&result);
        sol_interpreter_value_free(&boolean);
        payload_arm->bindings = saved;
        SolIrLocalId local = compilation.ir.roots[saved.offset];
        SolIrTypeId saved_type = compilation.ir.locals[local].type;
        for (size_t type = 0; type < compilation.ir.type_count; ++type) {
            if (compilation.ir.types[type].kind == SOL_IR_TYPE_BOOL) {
                compilation.ir.locals[local].type = type;
                break;
            }
        }
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        compilation.ir.locals[local].type = saved_type;
        SolIrSlice saved_payloadless = payloadless_arm->bindings;
        payloadless_arm->bindings = saved;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        payloadless_arm->bindings = saved_payloadless;
    }
    free_compilation(&compilation);
}

static void test_exact_generic_evidence_bindings(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module evidence_bindings\n"
        "trait Identify { function identify(self: Self) -> Int64 effects { pure } }\n"
        "implementation Identify for Int64 { function identify(self: Self) -> Int64 "
        "effects { pure } { return 11 } }\n"
        "implementation Identify for Bool { function identify(self: Self) -> Int64 "
        "effects { pure } { return 22 } }\n"
        "function second<T: Identify, U: Identify>(first: T, right: U) -> Int64 "
        "effects { pure } { return right.identify() }\n"
        "function middle<A: Identify, B: Identify>(first: A, right: B) -> Int64 "
        "effects { pure } { return second(first, right) }\n"
        "function outer<X: Identify, Y: Identify>(first: X, right: Y) -> Int64 "
        "effects { pure } { return middle(first, right) }\n"
        "function bool_callback(value: Bool) -> Int64 effects { pure } { return 100 }\n"
        "function callback_second<T: Identify, U: Identify>(first: T, right: U, "
        "callback: function(U) -> Int64 effects { pure }) -> Int64 effects { pure } "
        "{ return first.identify() + callback(right) }\n"
        "function callback_middle<A: Identify, B: Identify>(first: A, right: B, "
        "callback: function(B) -> Int64 effects { pure }) -> Int64 effects { pure } "
        "{ return callback_second(first, right, callback) }\n"
        "function direct() -> Int64 effects { pure } { return second(1, true) }\n"
        "function forwarded() -> Int64 effects { pure } { return outer(1, true) }\n"
        "function callback_forwarded() -> Int64 effects { pure } "
        "{ return callback_middle(1, true, bool_callback) }\n"));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "direct", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 22);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "forwarded", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 22);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "callback_forwarded", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.as.integer == 111);
    sol_interpreter_result_free(&result);

    SolIrExpression *forwarded_call = NULL;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_CALL
            || expression->as.call.kind != SOL_IR_CALL_FUNCTION) continue;
        for (size_t evidence = 0; evidence < expression->as.call.evidence.count;
            ++evidence) {
            if (compilation.ir.evidence[expression->as.call.evidence.offset
                + evidence].forwarded) {
                forwarded_call = expression;
                break;
            }
        }
        if (forwarded_call != NULL) break;
    }
    CHECK(forwarded_call != NULL);
    if (forwarded_call != NULL) {
        SolIrTypeId *type_id = &compilation.ir.type_ids[
            forwarded_call->as.call.type_arguments.offset
        ];
        SolIrTypeId saved = *type_id;
        *type_id = compilation.ir.type_count;
        SolDiagnostics malformed;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        CHECK(!run(&compilation.ir, "forwarded", NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        sol_interpreter_result_free(&result);
        *type_id = saved;
    }

    SolIrCallableId second_callable = callable(&compilation.ir, "second");
    const SolIrExpression *concrete_call = NULL;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind == SOL_IR_EXPR_CALL
            && expression->as.call.kind == SOL_IR_CALL_FUNCTION
            && expression->as.call.callable == second_callable
            && expression->as.call.type_arguments.count == 2
            && compilation.ir.types[compilation.ir.type_ids[
                expression->as.call.type_arguments.offset]].kind == SOL_IR_TYPE_INT64
            && compilation.ir.types[compilation.ir.type_ids[
                expression->as.call.type_arguments.offset + 1]].kind == SOL_IR_TYPE_BOOL) {
            concrete_call = expression;
            break;
        }
    }
    CHECK(concrete_call != NULL);
    if (concrete_call != NULL) {
        SolIrDispatchEvidence *first_evidence = &compilation.ir.evidence[
            concrete_call->as.call.evidence.offset
        ];
        SolIrGenericParameterId saved_binding = first_evidence->binding;
        SolDiagnostics validation;
        sol_diagnostics_init(&validation);
        first_evidence->binding = SOL_IR_NONE;
        CHECK(!sol_ir_validate(&compilation.ir, &validation));
        first_evidence->binding = saved_binding;
        sol_diagnostics_free(&validation);
        SolInterpreterValue arguments[2];
        sol_interpreter_value_int64(&arguments[0], 1);
        sol_interpreter_value_bool(&arguments[1], true);
        SolInterpreterRequest request;
        memset(&request, 0, sizeof(request));
        request.ir = &compilation.ir;
        request.callable = second_callable;
        request.definition = SOL_IR_NONE;
        request.arguments = arguments;
        request.argument_count = 2;
        request.type_arguments = compilation.ir.type_ids
            + concrete_call->as.call.type_arguments.offset;
        request.type_argument_count = 2;
        request.evidence.items = compilation.ir.evidence
            + concrete_call->as.call.evidence.offset;
        request.evidence.count = concrete_call->as.call.evidence.count;
        CHECK(sol_interpret(&request, &result));
        CHECK(result.value.as.integer == 22);
        sol_interpreter_result_free(&result);
        SolInterpreterEvidence saved_evidence = request.evidence;
        request.evidence.count = saved_evidence.count - 1;
        CHECK(!sol_interpret(&request, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
        sol_interpreter_result_free(&result);
        request.evidence = saved_evidence;
        size_t malformed_count = request.evidence.count + 1;
        SolIrDispatchEvidence *malformed = malloc(
            malformed_count * sizeof(*malformed));
        CHECK(malformed != NULL);
        if (malformed != NULL) {
            memcpy(malformed, request.evidence.items,
                request.evidence.count * sizeof(*malformed));
            malformed[0].binding = SOL_IR_NONE;
            request.evidence.items = malformed;
            CHECK(!sol_interpret(&request, &result));
            CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
            sol_interpreter_result_free(&result);
            memcpy(malformed, saved_evidence.items,
                saved_evidence.count * sizeof(*malformed));
            malformed[malformed_count - 1] = malformed[0];
            request.evidence.count = malformed_count;
            CHECK(!sol_interpret(&request, &result));
            CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
            sol_interpreter_result_free(&result);
            free(malformed);
        }
        sol_interpreter_value_free(&arguments[0]);
        sol_interpreter_value_free(&arguments[1]);
    }
    free_compilation(&compilation);

    CHECK(!compile(&compilation,
        "module generic_function_value\n"
        "function identity<T>(value: T) -> T effects { pure } { return value }\n"
        "function apply(callback: function(Int64) -> Int64 effects { pure }) -> Int64 "
        "effects { pure } { return callback(1) }\n"
        "function invalid() -> Int64 effects { pure } { return apply(identity) }\n"));
    CHECK(has_code(&compilation, "SOL-TYPE-020"));
    free_compilation(&compilation);
}

typedef struct {
    int calls;
    bool fail;
    bool empty_failure;
    bool embedded_failure;
    bool maximum_failure;
    size_t failure_length;
    bool malformed_cycle;
    void *special_root;
    int64_t special_value;
} Host;

static bool host_read(void *context, const SolIr *ir,
    SolIrCallableId operation, void *root,
    const SolInterpreterValue *private_source,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *result, SolInterpreterHostFailure *failure) {
    Host *host = context;
    (void)root;
    (void)private_source;
    (void)arguments;
    (void)argument_count;
    ++host->calls;
    if (host->fail) {
        static const char message[] = "fixture host failure";
        if (!host->empty_failure) {
            memcpy(failure->bytes, message, sizeof(message) - 1);
            failure->length = sizeof(message) - 1;
        }
        if (host->embedded_failure) {
            memcpy(failure->bytes, "bad\0text", 8);
            failure->length = 8;
        }
        if (host->maximum_failure) {
            memset(failure->bytes, 'x', sizeof(failure->bytes));
            failure->length = sizeof(failure->bytes);
        }
        if (host->failure_length != 0) failure->length = host->failure_length;
        return false;
    }
    if (host->malformed_cycle) {
        sol_interpreter_value_init(result);
        result->kind = SOL_INTERPRETER_VALUE_DISTINCT;
        result->as.distinct.definition = 0;
        result->as.distinct.value = result;
        return true;
    }
    const char *owner = ir->definitions[ir->callables[operation].owner].name;
    int64_t value = strcmp(owner, "Mock") == 0 ? 99 : 41;
    if (root == host->special_root) value = host->special_value;
    return sol_interpreter_value_int64(result, value);
}

static bool host_borrow_argument(void *context, const SolIr *ir,
    SolIrCallableId operation, void *root,
    const SolInterpreterValue *private_source,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *result, SolInterpreterHostFailure *failure) {
    int *calls = context;
    (void)ir;
    (void)operation;
    (void)root;
    (void)private_source;
    (void)failure;
    ++*calls;
    if (arguments == NULL || argument_count != 1) return false;
    *result = arguments[0];
    return true;
}

static void test_borrowed_host_results(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module borrowed_host_results\n"
        "record Inner { value: Text }\n"
        "record Outer { inner: Inner }\n"
        "capability Echo { "
        "function text(value: Text) -> Text effects { pure } "
        "function nested(value: Outer) -> Outer effects { pure } }\n"
        "function echo_text(host: capability Echo, value: Text) -> Text effects { pure } "
        "{ return host.text(value) }\n"
        "function echo_nested(host: capability Echo, value: Text) -> Outer effects { pure } "
        "{ return host.nested(Outer { inner = Inner { value = value } }) }\n"));
    SolIrDefinitionId echo = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Echo") == 0) echo = index;
    }
    CHECK(echo != SOL_IR_NONE);
    int root;
    SolInterpreterValue arguments[2];
    CHECK(sol_interpreter_value_capability(&arguments[0], echo, &root, NULL));
    CHECK(sol_interpreter_value_text(&arguments[1], "borrowed text", 13));
    int calls = 0;
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "echo_text", arguments, 2,
        (SolInterpreterLimits){0},
        host_borrow_argument, &calls, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_TEXT
        && result.value.as.text.length == 13
        && memcmp(result.value.as.text.bytes, "borrowed text", 13) == 0);
    sol_interpreter_result_free(&result);

    CHECK(run(&compilation.ir, "echo_nested", arguments, 2,
        (SolInterpreterLimits){0},
        host_borrow_argument, &calls, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_RECORD
        && result.value.as.aggregate.field_count == 1
        && result.value.as.aggregate.fields[0].kind == SOL_INTERPRETER_VALUE_RECORD
        && result.value.as.aggregate.fields[0].as.aggregate.field_count == 1
        && result.value.as.aggregate.fields[0].as.aggregate.fields[0].kind
            == SOL_INTERPRETER_VALUE_TEXT
        && result.value.as.aggregate.fields[0].as.aggregate.fields[0].as.text.length == 13
        && memcmp(result.value.as.aggregate.fields[0].as.aggregate.fields[0].as.text.bytes,
            "borrowed text", 13) == 0);
    CHECK(calls == 2);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);
    free_compilation(&compilation);
}

static void test_computed_bound_operations(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module computed_operations\n"
        "capability Clock { function offset(delta: Int64) -> Int64 effects { pure } }\n"
        "capability Other { function offset(delta: Int64) -> Int64 effects { pure } "
        "function flag(delta: Int64) -> Bool effects { pure } }\n"
        "function invoke(callback: function(Int64) -> Int64 effects { pure }, "
        "value: Int64) -> Int64 effects { pure } { return callback(value) }\n"
        "function direct_if(flag: Bool, first: capability Clock, "
        "second: capability Clock) -> Int64 effects { pure } "
        "{ return (if flag { first.offset } else { second.offset })(1) }\n"
        "function direct_match(flag: Bool, first: capability Clock, "
        "second: capability Clock) -> Int64 effects { pure } "
        "{ let operation = match flag { true => first.offset, false => second.offset }\n"
        "return operation(1) }\n"
        "function callback_if(flag: Bool, first: capability Clock, "
        "second: capability Clock) -> Int64 effects { pure } "
        "{ return invoke(if flag { first.offset } else { second.offset }, 1) }\n"
        "function callback_match(flag: Bool, first: capability Clock, "
        "second: capability Clock) -> Int64 effects { pure } "
        "{ return invoke(match flag { true => first.offset, false => second.offset }, 1) }\n"
        "function other_flag(other: capability Other) -> Bool effects { pure } "
        "{ return other.flag(1) }\n"));
    size_t exact_joins = 0;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        const SolIrExpression *expression = &compilation.ir.expressions[index];
        if ((expression->kind == SOL_IR_EXPR_IF
                || expression->kind == SOL_IR_EXPR_MATCH)
            && expression->type < compilation.ir.type_count
            && compilation.ir.types[expression->type].kind == SOL_IR_TYPE_FUNCTION) {
            ++exact_joins;
        }
    }
    CHECK(exact_joins == 4);
    SolIrDefinitionId clock = SOL_IR_NONE;
    SolIrDefinitionId other = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Clock") == 0) clock = index;
        if (strcmp(compilation.ir.definitions[index].name, "Other") == 0) other = index;
    }
    int first_root;
    int second_root;
    SolInterpreterValue arguments[3];
    sol_interpreter_value_bool(&arguments[0], false);
    CHECK(sol_interpreter_value_capability(&arguments[1], clock, &first_root, NULL));
    CHECK(sol_interpreter_value_capability(&arguments[2], clock, &second_root, NULL));
    Host host = {.special_root = &second_root, .special_value = 77};
    static const char *names[] = {
        "direct_if", "direct_match", "callback_if", "callback_match",
    };
    SolInterpreterResult result;
    for (size_t index = 0; index < 4; ++index) {
        CHECK(run(&compilation.ir, names[index], arguments, 3,
            (SolInterpreterLimits){0},
            host_read, &host, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == 77);
        sol_interpreter_result_free(&result);
    }
    SolIrExpression *clock_operation = NULL;
    SolIrExpression *other_flag = NULL;
    SolIrCallableId other_offset = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        if (compilation.ir.callables[index].owner == other
            && strcmp(compilation.ir.callables[index].name, "offset") == 0) {
            other_offset = index;
        }
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        SolIrExpression *expression = &compilation.ir.expressions[index];
        if (expression->kind != SOL_IR_EXPR_BOUND_OPERATION) continue;
        SolIrDefinitionId owner
            = compilation.ir.callables[expression->as.operation.callable].owner;
        if (owner == clock && clock_operation == NULL) clock_operation = expression;
        if (owner == other
            && strcmp(compilation.ir.callables[expression->as.operation.callable].name,
                "flag") == 0) other_flag = expression;
    }
    CHECK(clock_operation != NULL && other_flag != NULL && other_offset != SOL_IR_NONE);
    if (clock_operation != NULL && other_flag != NULL && other_offset != SOL_IR_NONE) {
        SolIrCallableId saved_callable = clock_operation->as.operation.callable;
        clock_operation->as.operation.callable = other_offset;
        SolDiagnostics malformed;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        CHECK(!run(&compilation.ir, "direct_if", arguments, 3,
            (SolInterpreterLimits){0},
            host_read, &host, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        sol_interpreter_result_free(&result);
        clock_operation->as.operation.callable = saved_callable;
        SolIrTypeId saved_type = clock_operation->type;
        clock_operation->type = other_flag->type;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        CHECK(!run(&compilation.ir, "direct_if", arguments, 3,
            (SolInterpreterLimits){0},
            host_read, &host, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        sol_interpreter_result_free(&result);
        clock_operation->type = saved_type;

        SolInterpreterValue bypass[2];
        sol_interpreter_value_init(&bypass[0]);
        bypass[0].kind = SOL_INTERPRETER_VALUE_FUNCTION;
        bypass[0].as.callable.callable = other_offset;
        sol_interpreter_value_int64(&bypass[1], 1);
        int forged_calls = host.calls;
        CHECK(!run(&compilation.ir, "invoke", bypass, 2,
            (SolInterpreterLimits){0},
            host_read, &host, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
            && result.diagnostic.message[0] != '\0');
        CHECK(host.calls == forged_calls);
        sol_interpreter_result_free(&result);
        sol_interpreter_value_free(&bypass[0]);
        sol_interpreter_value_free(&bypass[1]);
        sol_interpreter_value_init(&bypass[0]);
        bypass[0].kind = SOL_INTERPRETER_VALUE_BOUND_OPERATION;
        bypass[0].as.callable.callable = other_offset;
        bypass[0].as.callable.receiver = malloc(
            sizeof(*bypass[0].as.callable.receiver));
        CHECK(bypass[0].as.callable.receiver != NULL);
        if (bypass[0].as.callable.receiver != NULL) {
            CHECK(sol_interpreter_value_clone(bypass[0].as.callable.receiver,
                &arguments[1]));
            sol_interpreter_value_int64(&bypass[1], 1);
            int calls = host.calls;
            CHECK(!run(&compilation.ir, "invoke", bypass, 2,
                (SolInterpreterLimits){0},
                host_read, &host, &result));
            CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
            CHECK(host.calls == calls);
            sol_interpreter_result_free(&result);
            sol_interpreter_value_free(&bypass[1]);
        }
        sol_interpreter_value_free(&bypass[0]);
    }
    for (size_t index = 0; index < 3; ++index) {
        sol_interpreter_value_free(&arguments[index]);
    }
    free_compilation(&compilation);
}

static void test_capability_policy_and_malformed(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module host\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } "
        "ensures { result == 41 } }\n"
        "capability Write { function write(value: inout Int64) -> () "
        "effects { service.write<Self> } }\n"
        "capability Wrapped derives_from private_source: capability Read { "
        "function read() -> Int64 effects { service.read<Self> } "
        "{ return private_source.read() } }\n"
        "capability Wrong {}\n"
        "function invoke_read(source: capability Read) -> Int64 effects { service.read<source> } "
        "ensures { result == result } { let operation = source.read\nreturn operation() }\n"
        "function invoke_wrapped(source: capability Read) -> Int64 "
        "effects { service.read<source> } { let wrapper = Wrapped { private_source = source }\n"
        "return wrapper.read() }\n"
        "function invoke_wrapped_value(value: capability Wrapped) -> Int64 "
        "effects { service.read<value> } { return value.read() }\n"
        "function invoke_write(source: capability Write) -> Int64 "
        "effects { service.write<source> } { var value = 1\nsource.write(value)\n"
        "return value }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    SolIrDefinitionId capability_definition = SOL_IR_NONE;
    SolIrDefinitionId write_definition = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_CAPABILITY
            && strcmp(compilation.ir.definitions[index].name, "Read") == 0) {
            capability_definition = index;
        } else if (compilation.ir.definitions[index].kind == SOL_IR_DEFINITION_CAPABILITY
            && strcmp(compilation.ir.definitions[index].name, "Write") == 0) {
            write_definition = index;
        }
    }
    int root;
    SolInterpreterValue argument;
    CHECK(sol_interpreter_value_capability(&argument, capability_definition,
        &root, NULL));
    SolInterpreterResult result;
    Host host = {0};
    CHECK(run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.as.integer == 41 && host.calls == 1);
    sol_interpreter_result_free(&result);
    SolInterpreterValue write_argument;
    CHECK(sol_interpreter_value_capability(&write_argument, write_definition,
        &root, NULL));
    CHECK(!run(&compilation.ir, "invoke_write", &write_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNBOUND_OPERATION);
    CHECK(host.calls == 1);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&write_argument);
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){100, 100, 100, 100, 0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_CALL_LIMIT);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "invoke_wrapped", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.as.integer == 41 && host.calls == 2);
    sol_interpreter_result_free(&result);
    SolIrDefinitionId wrapped_definition = SOL_IR_NONE;
    SolIrDefinitionId wrong_definition = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Wrapped") == 0) {
            wrapped_definition = index;
        } else if (strcmp(compilation.ir.definitions[index].name, "Wrong") == 0) {
            wrong_definition = index;
        }
    }
    SolInterpreterValue malformed_argument;
    CHECK(sol_interpreter_value_capability(&malformed_argument,
        wrapped_definition, &root, &argument));
    CHECK(run(&compilation.ir, "invoke_wrapped_value", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.as.integer == 41);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "invoke_read", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_argument);
    CHECK(sol_interpreter_value_capability(&malformed_argument,
        wrapped_definition, &root, NULL));
    CHECK(!run(&compilation.ir, "invoke_wrapped_value", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_argument);
    int wrong_root;
    CHECK(sol_interpreter_value_capability(&malformed_argument,
        wrapped_definition, &wrong_root, &argument));
    CHECK(!run(&compilation.ir, "invoke_wrapped_value", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_argument);
    SolInterpreterValue wrong_source;
    CHECK(sol_interpreter_value_capability(&wrong_source,
        wrong_definition, &root, NULL));
    CHECK(sol_interpreter_value_capability(&malformed_argument,
        wrapped_definition, &root, &wrong_source));
    CHECK(!run(&compilation.ir, "invoke_wrapped_value", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_argument);
    sol_interpreter_value_free(&wrong_source);
    sol_interpreter_value_init(&malformed_argument);
    malformed_argument.kind = SOL_INTERPRETER_VALUE_CAPABILITY;
    malformed_argument.as.capability.definition = wrapped_definition;
    malformed_argument.as.capability.root = &root;
    malformed_argument.as.capability.source = &malformed_argument;
    CHECK(!run(&compilation.ir, "invoke_wrapped_value", &malformed_argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&malformed_argument);
    host.malformed_cycle = true;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_TYPE_INVARIANT
        && result.diagnostic.message[0] != '\0');
    sol_interpreter_result_free(&result);
    host.malformed_cycle = false;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNBOUND_OPERATION);
    sol_interpreter_result_free(&result);
    host.fail = true;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR
        && strcmp(result.diagnostic.message, "fixture host failure") == 0);
    sol_interpreter_result_free(&result);
    host.empty_failure = true;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR
        && strcmp(result.diagnostic.message, "host operation failed") == 0);
    sol_interpreter_result_free(&result);
    host.empty_failure = false;
    host.embedded_failure = true;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR
        && strcmp(result.diagnostic.message,
            "host operation returned invalid failure text") == 0);
    sol_interpreter_result_free(&result);
    host.embedded_failure = false;
    host.maximum_failure = true;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR
        && strlen(result.diagnostic.message) == SOL_INTERPRETER_HOST_FAILURE_CAPACITY);
    sol_interpreter_result_free(&result);
    host.maximum_failure = false;
    host.failure_length = SOL_INTERPRETER_HOST_FAILURE_CAPACITY + 1;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR
        && strcmp(result.diagnostic.message,
            "host operation returned an invalid failure length") == 0);
    sol_interpreter_result_free(&result);
    host.failure_length = 0;
    host.fail = false;
    CHECK(run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_OK);
    sol_interpreter_result_free(&result);

    SolIrExpressionId saved = compilation.ir.callables[callable(
        &compilation.ir, "invoke_read")].body;
    compilation.ir.callables[callable(&compilation.ir, "invoke_read")].body
        = compilation.ir.expression_count;
    CHECK(!run(&compilation.ir, "invoke_read", &argument, 1,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
    sol_interpreter_result_free(&result);
    compilation.ir.callables[callable(&compilation.ir, "invoke_read")].body = saved;
    sol_interpreter_value_free(&argument);
    free_compilation(&compilation);
}

static void test_deep_handler(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module handlers\n"
        "capability Read { function read() -> Int64 effects { service.read<Self> } }\n"
        "capability Mock { function read() -> Int64 effects { pure } }\n"
        "function helper(source: borrow capability Read) -> Int64 effects { service.read<source> } "
        "{ return source.read() }\n"
        "function handled(source: capability Read, mock: capability Mock) -> Int64 "
        "effects { pure } { return handle service.read<source> with mock { helper(source) } }\n"
        "function other_root(source: capability Read, other: capability Read, "
        "mock: capability Mock) -> Int64 effects { service.read<other> } "
        "{ return handle service.read<source> with mock { helper(other) } }\n"
        "function nested(source: capability Read, outer: capability Mock, "
        "inner: capability Mock) -> Int64 effects { pure } "
        "{ return handle service.read<source> with outer { "
        "handle service.read<source> with inner { helper(source) } } }\n"
        "capability Guarded { function read() -> Int64 "
        "effects { guard.read<Self> } requires { false } }\n"
        "function guarded(source: capability Guarded, mock: capability Mock) -> Int64 "
        "effects { pure } { return handle guard.read<source> with mock "
        "{ source.read() } }\n"));
    SolIrDefinitionId read_definition = SOL_IR_NONE;
    SolIrDefinitionId mock_definition = SOL_IR_NONE;
    SolIrDefinitionId guarded_definition = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Read") == 0) {
            read_definition = index;
        } else if (strcmp(compilation.ir.definitions[index].name, "Mock") == 0) {
            mock_definition = index;
        } else if (strcmp(compilation.ir.definitions[index].name, "Guarded") == 0) {
            guarded_definition = index;
        }
    }
    int read_root;
    int mock_root;
    SolInterpreterValue arguments[2];
    CHECK(sol_interpreter_value_capability(&arguments[0], read_definition,
        &read_root, NULL));
    CHECK(sol_interpreter_value_capability(&arguments[1], mock_definition,
        &mock_root, NULL));
    Host host = {0};
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "handled", arguments, 2,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 99 && host.calls == 1);
    sol_interpreter_result_free(&result);
    int guarded_root;
    SolInterpreterValue guarded_arguments[2];
    CHECK(sol_interpreter_value_capability(&guarded_arguments[0],
        guarded_definition, &guarded_root, NULL));
    CHECK(sol_interpreter_value_clone(&guarded_arguments[1], &arguments[1]));
    CHECK(!run(&compilation.ir, "guarded", guarded_arguments, 2,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_REQUIRE_VIOLATION
        && host.calls == 1);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&guarded_arguments[0]);
    sol_interpreter_value_free(&guarded_arguments[1]);
    SolIrExpression *handler_expression = NULL;
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        if (compilation.ir.expressions[index].kind == SOL_IR_EXPR_HANDLE) {
            handler_expression = &compilation.ir.expressions[index];
            break;
        }
    }
    CHECK(handler_expression != NULL);
    if (handler_expression != NULL) {
        SolIrCallableId saved_provider
            = handler_expression->as.handler.provider_callable;
        handler_expression->as.handler.provider_callable
            = handler_expression->as.handler.source;
        SolDiagnostics malformed;
        sol_diagnostics_init(&malformed);
        CHECK(!sol_ir_validate(&compilation.ir, &malformed));
        sol_diagnostics_free(&malformed);
        CHECK(!run(&compilation.ir, "handled", arguments, 2,
            (SolInterpreterLimits){0},
            host_read, &host, &result));
        CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
        CHECK(host.calls == 1);
        sol_interpreter_result_free(&result);
        handler_expression->as.handler.provider_callable = saved_provider;
    }
    int other_root;
    SolInterpreterValue other_arguments[3];
    CHECK(sol_interpreter_value_clone(&other_arguments[0], &arguments[0]));
    CHECK(sol_interpreter_value_capability(&other_arguments[1], read_definition,
        &other_root, NULL));
    CHECK(sol_interpreter_value_clone(&other_arguments[2], &arguments[1]));
    CHECK(run(&compilation.ir, "other_root", other_arguments, 3,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.as.integer == 41 && host.calls == 2);
    sol_interpreter_result_free(&result);
    for (size_t index = 0; index < 3; ++index) {
        sol_interpreter_value_free(&other_arguments[index]);
    }
    int inner_root;
    SolInterpreterValue nested_arguments[3];
    CHECK(sol_interpreter_value_clone(&nested_arguments[0], &arguments[0]));
    CHECK(sol_interpreter_value_clone(&nested_arguments[1], &arguments[1]));
    CHECK(sol_interpreter_value_capability(&nested_arguments[2], mock_definition,
        &inner_root, NULL));
    host.special_root = &inner_root;
    host.special_value = 77;
    CHECK(run(&compilation.ir, "nested", nested_arguments, 3,
        (SolInterpreterLimits){0},
        host_read, &host, &result));
    CHECK(result.value.as.integer == 77 && host.calls == 3);
    sol_interpreter_result_free(&result);
    for (size_t index = 0; index < 3; ++index) {
        sol_interpreter_value_free(&nested_arguments[index]);
    }
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);
    free_compilation(&compilation);
}

static void test_package_diagnostic_mapping(void) {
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
        SOL_TEST_SOURCE_DIR "/tests/packages/valid", &diagnostics,
        error, sizeof(error)));
    SolHirFileScope *scopes = package.file_count == 0 ? NULL
        : malloc(package.file_count * sizeof(*scopes));
    CHECK(package.file_count == 0 || scopes != NULL);
    for (size_t index = 0; index < package.file_count; ++index) {
        scopes[index] = (SolHirFileScope){
            package.files[index].module_name,
            package.files[index].import_start,
            package.files[index].import_count,
            package.files[index].item_start,
            package.files[index].item_count,
        };
    }
    CHECK(sol_hir_lower_scoped(&package.source, &package.syntax, scopes,
        package.file_count, &hir, &diagnostics));
    CHECK(sol_type_check(&package.source, &package.syntax, &hir, &types,
        &diagnostics));
    CHECK(sol_effect_check(&package.source, &package.syntax, &hir, &types,
        &effects, &diagnostics));
    CHECK(sol_contract_lower(&package.source, &package.syntax, &hir, &types,
        &effects, &contracts, &diagnostics));
    CHECK(sol_ir_lower_scoped(&package.source, &package.syntax, &hir, &types,
        &effects, &contracts, package.files, package.file_count, &ir,
        &diagnostics));
    free(scopes);
    sol_contract_table_free(&contracts);
    sol_effect_table_free(&effects);
    sol_type_table_free(&types);
    sol_hir_module_free(&hir);
    sol_package_free(&package);
    SolInterpreterValue argument;
    sol_interpreter_value_int64(&argument, 1);
    SolInterpreterResult result;
    CHECK(!run(&ir, "nonnegative", &argument, 1,
        (SolInterpreterLimits){100, 0, 100, 100, 10},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT);
    sol_interpreter_value_free(&argument);
    sol_ir_free(&ir);
    CHECK(result.diagnostic.file[0] != '\0'
        && strstr(result.diagnostic.file, "rules/numbers.sol") != NULL);
    sol_interpreter_result_free(&result);
    sol_diagnostics_free(&diagnostics);
}

static void test_copy_and_move_reads(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module ownership_runtime\n"
        "capability Token {}\n"
        "function transfer(value: capability Token) -> capability Token "
        "authority { result derives_from value } { return value }\n"
        "function copied(value: Text) -> Text { let first = value\nreturn value }\n"));
    SolIrDefinitionId token = SOL_IR_NONE;
    bool saw_copy = false;
    bool saw_move = false;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Token") == 0) token = index;
    }
    for (size_t index = 0; index < compilation.ir.expression_count; ++index) {
        saw_copy = saw_copy
            || compilation.ir.expressions[index].local_use == SOL_IR_LOCAL_USE_COPY;
        saw_move = saw_move
            || compilation.ir.expressions[index].local_use == SOL_IR_LOCAL_USE_MOVE;
    }
    CHECK(token != SOL_IR_NONE);
    CHECK(saw_copy && saw_move);
    free_frontend(&compilation);

    int root;
    SolInterpreterValue argument;
    CHECK(sol_interpreter_value_capability(&argument, token, &root, NULL));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "transfer", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_CAPABILITY
        && result.value.as.capability.root == &root);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    CHECK(sol_interpreter_value_text(&argument, "copy", 4));
    CHECK(run(&compilation.ir, "copied", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_TEXT
        && result.value.as.text.length == 4
        && memcmp(result.value.as.text.bytes, "copy", 4) == 0);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_callable_borrow_execution(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module borrow_execution\n"
        "function identity(value: borrow Text) -> Text { return value }\n"
        "function owned(value: Text) -> Text { return value }\n"
        "function apply(callback: function(borrow Text) -> Text effects { pure }, "
        "value: borrow Text) -> Text effects { pure } { return callback(value) }\n"));
    bool saw_shared = false;
    for (size_t index = 0; index < compilation.ir.local_count; ++index) {
        saw_shared = saw_shared
            || compilation.ir.locals[index].access == SOL_ACCESS_SHARED;
    }
    CHECK(saw_shared);
    SolInterpreterValue argument;
    CHECK(sol_interpreter_value_text(&argument, "borrowed", 8));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "identity", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_TEXT
        && result.value.as.text.length == 8
        && memcmp(result.value.as.text.bytes, "borrowed", 8) == 0);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    SolIrCallableId owned = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.callable_count; ++index) {
        if (strcmp(compilation.ir.callables[index].name, "owned") == 0) owned = index;
    }
    CHECK(owned != SOL_IR_NONE);
    SolInterpreterValue mismatch[2];
    sol_interpreter_value_init(&mismatch[0]);
    mismatch[0].kind = SOL_INTERPRETER_VALUE_FUNCTION;
    mismatch[0].as.callable.callable = owned;
    CHECK(sol_interpreter_value_text(&mismatch[1], "borrowed", 8));
    CHECK(!run(&compilation.ir, "apply", mismatch, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&mismatch[0]);
    sol_interpreter_value_free(&mismatch[1]);
    free_compilation(&compilation);
}

static void test_regions_and_deterministic_cleanup(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module cleanup\n"
        "capability Token {}\n"
        "enum Payload { item(value: Text) }\n"
        "function normal() -> () { { let a = \"a\"\n"
            "{ let b = \"b\"\nlet c = \"c\" } } }\n"
        "function returned() -> Int64 { { let a = \"a\"\nreturn 7 } }\n"
        "function refuse() -> () effects { fails<Bool> } { fail false }\n"
        "function propagated() -> Int64 effects { fails<Bool> } { { "
            "let a = \"a\"\ntry refuse()\nlet done = () }\nreturn 1 }\n"
        "function raised() -> Int64 effects { fails<Bool> } { { "
            "let a = \"a\"\nfail true } }\n"
        "function kept() -> Int64 { { let a = \"a\"\n"
            "try refuse() recover { false => (), true => () }\nlet b = \"b\" }\n"
            "return 3 }\n"
        "function failed() -> Int64 { { let a = \"a\"\n"
            "let crash = 1 / 0 }\nreturn 0 }\n"
        "function moved(value: capability Token) -> capability Token "
            "authority { result derives_from value } { return value }\n"
        "function parameters(first: Text, second: Text) -> () { () }\n"
        "function borrowed(value: borrow Text) -> () { () }\n"
        "function matched(value: Payload) -> Text { "
            "return match value { item(text) => text } }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    free_frontend(&compilation);
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "normal", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);

    SolIrLocalId saved_cleanup = compilation.ir.cleanup_locals[0];
    compilation.ir.cleanup_locals[0] = SOL_IR_NONE;
    CHECK(!run(&compilation.ir, "normal", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_IR);
    sol_interpreter_result_free(&result);
    compilation.ir.cleanup_locals[0] = saved_cleanup;

    CHECK(run(&compilation.ir, "returned", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 7);
    sol_interpreter_result_free(&result);

    /* A failure leaving a block releases what the block holds, whether it
       passes through from a call or is raised there. */
    CHECK(!run(&compilation.ir, "propagated", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function refuse", "fail false"),
        "unhandled failure: false");
    sol_interpreter_result_free(&result);

    CHECK(!run(&compilation.ir, "raised", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function raised", "fail true"),
        "unhandled failure: true");
    sol_interpreter_result_free(&result);

    /* A recovered one leaves the block running. */
    CHECK(run(&compilation.ir, "kept", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 3);
    sol_interpreter_result_free(&result);

    CHECK(!run(&compilation.ir, "failed", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);

    SolIrDefinitionId token = SOL_IR_NONE;
    SolIrDefinitionId payload = SOL_IR_NONE;
    SolIrVariantId item = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Token") == 0) token = index;
        if (strcmp(compilation.ir.definitions[index].name, "Payload") == 0) payload = index;
    }
    CHECK(payload != SOL_IR_NONE);
    if (payload != SOL_IR_NONE) item = compilation.ir.definitions[payload].variants.offset;
    int root;
    SolInterpreterValue argument;
    CHECK(sol_interpreter_value_capability(&argument, token, &root, NULL));
    CHECK(run(&compilation.ir, "moved", &argument, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    SolInterpreterValue arguments[2];
    CHECK(sol_interpreter_value_text(&arguments[0], "x", 1));
    sol_interpreter_value_init(&arguments[1]);
    CHECK(!run(&compilation.ir, "parameters", arguments, 2,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    CHECK(sol_interpreter_value_text(&arguments[1], "y", 1));
    CHECK(run(&compilation.ir, "parameters", arguments, 2,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);

    CHECK(sol_interpreter_value_text(&argument, "borrow", 6));
    CHECK(run(&compilation.ir, "borrowed", &argument, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&argument);

    sol_interpreter_value_init(&argument);
    argument.kind = SOL_INTERPRETER_VALUE_ENUM;
    argument.as.aggregate.definition = payload;
    argument.as.aggregate.variant = item;
    argument.as.aggregate.field_count = 1;
    argument.as.aggregate.fields = calloc(1, sizeof(*argument.as.aggregate.fields));
    CHECK(argument.as.aggregate.fields != NULL);
    if (argument.as.aggregate.fields != NULL) {
        CHECK(sol_interpreter_value_text(argument.as.aggregate.fields, "match", 5));
        CHECK(run(&compilation.ir, "matched", &argument, 1,
            (SolInterpreterLimits){0}, NULL, NULL, &result));
        sol_interpreter_result_free(&result);
    }
    sol_interpreter_value_free(&argument);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_loop_execution_and_cleanup(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module loop_runtime\n"
        "function count() -> Int64 { var n = 0\nwhile n < 4 decreases { 4 - n } "
            "{ n += 1 }\nreturn n }\n"
        "function continued() -> Int64 { var n = 0\nvar total = 0\nwhile n < 4 "
            "decreases { 4 - n } { "
            "n += 1\nif n == 2 { continue } else { () }\ntotal += n }\nreturn total }\n"
        "function nested() -> Int64 { var n = 0\nloop { loop { break }\nn += 1\nbreak }\n"
            "return n }\n"
        "function condition_exit(flag: Bool) -> Int64 { var n = 0\nloop { "
            "while if flag { { break } } else { false } {}\nn = 1\nbreak }\nreturn n }\n"
        "function condition_break(flag: Bool) -> Int64 { var n = 0\n"
            "while if flag { { break } } else { false } {}\nn = 1\nreturn n }\n"
        "function direct_condition_break() -> Int64 { while { break } {}\nreturn 6 }\n"
        "function fallthrough_cleanup() -> Int64 { var n = 0\nwhile n < 3 "
            "decreases { 3 - n } { "
            "let item = \"x\"\nn += 1 }\nreturn n }\n"
        "function continue_cleanup() -> Int64 { var n = 0\nwhile n < 3 "
            "decreases { 3 - n } { "
            "let item = \"x\"\nn += 1\ncontinue }\nreturn n }\n"
        "function break_cleanup() -> Int64 { loop { let item = \"x\"\nbreak }\nreturn 1 }\n"
        "function return_cleanup() -> Int64 { loop { let item = \"x\"\nreturn 2 } }\n"
        "function error_cleanup() -> Int64 { loop { let item = \"x\"\nreturn 1 / 0 } }\n"
        "function declarations() -> Int64 { var n = 0\nwhile n < 3 "
            "decreases { 3 - n } { "
            "var item: Int64 = n\nitem += 1\nn += 1 }\nreturn n }\n"
        "function broken_invariant() -> Int64 { var n = 0\nwhile n < 3 "
            "invariant { n < 2 } decreases { 3 - n } { n += 1 }\nreturn n }\n"
        "function stalled_measure() -> Int64 { var n = 0\nwhile n < 3 "
            "decreases { 3 } { n += 1 }\nreturn n }\n"
        "function clause_error() -> Int64 { var n = 0\nwhile n < 1 "
            "decreases { 1 / n } { n += 1 }\nreturn n }\n"
        "function endless() -> () effects { diverge } { loop {} }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    free_frontend(&compilation);
    SolInterpreterResult result;
    const struct { const char *name; int64_t expected; } values[] = {
        {"count", 4}, {"continued", 8}, {"nested", 1}, {"declarations", 3},
        {"direct_condition_break", 6},
    };
    for (size_t index = 0; index < sizeof(values) / sizeof(values[0]); ++index) {
        CHECK(run(&compilation.ir, values[index].name, NULL, 0,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == values[index].expected);
        sol_interpreter_result_free(&result);
    }
    SolInterpreterValue flag;
    sol_interpreter_value_bool(&flag, true);
    CHECK(run(&compilation.ir, "condition_exit", &flag, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 1);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "condition_break", &flag, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 1);
    sol_interpreter_result_free(&result);
    flag.as.boolean = false;
    CHECK(run(&compilation.ir, "condition_exit", &flag, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 1);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&flag);
    const struct { const char *name; int64_t expected; } cleanup[] = {
        {"fallthrough_cleanup", 3}, {"continue_cleanup", 3},
        {"break_cleanup", 1}, {"return_cleanup", 2},
    };
    for (size_t index = 0; index < sizeof(cleanup) / sizeof(cleanup[0]); ++index) {
        CHECK(run(&compilation.ir, cleanup[index].name, NULL, 0,
            (SolInterpreterLimits){0}, NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == cleanup[index].expected);
        sol_interpreter_result_free(&result);
    }
    CHECK(!run(&compilation.ir, "error_cleanup", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);

    const struct { const char *name; SolInterpreterCode code; } clauses[] = {
        {"broken_invariant", SOL_INTERPRETER_LOOP_INVARIANT_VIOLATION},
        {"stalled_measure", SOL_INTERPRETER_LOOP_MEASURE_VIOLATION},
        {"clause_error", SOL_INTERPRETER_DIVISION_BY_ZERO},
    };
    for (size_t index = 0; index < sizeof(clauses) / sizeof(clauses[0]); ++index) {
        CHECK(!run(&compilation.ir, clauses[index].name, NULL, 0,
            (SolInterpreterLimits){0}, NULL, NULL, &result));
        CHECK(result.diagnostic.code == clauses[index].code);
        sol_interpreter_result_free(&result);
    }

    CHECK(!run(&compilation.ir, "endless", NULL, 0,
        (SolInterpreterLimits){12, 100, 1000, 1000, 100}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_STEP_LIMIT);
    CHECK(result.used.steps == 12);
    sol_interpreter_result_free(&result);
    free_compilation(&compilation);
}

static void test_terminating_statements_runtime(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module terminating_runtime\n"
        "capability Token {}\n"
        "function message() -> Text { return \"boom\" }\n"
        "function panic_now() -> () effects { panic } "
            "{ let outer = \"x\"\npanic message() }\n"
        "function unreachable_short(flag: Bool) -> () "
            "{ let outer = \"x\"\nunreachable }\n"
        "function required(flag: Bool) -> Int64 effects { panic } "
            "{ let outer = \"x\"\nrequire flag else { panic \"required\" }\n"
            "return 7 }\n"
        "function required_return(flag: Bool) -> Int64 "
            "{ require flag else { return 9 }\nreturn 7 }\n"
        "function keep(flag: Bool, value: capability Token) -> capability Token "
            "effects { panic } authority { result derives_from value } "
            "{ require flag else { let consumed = value\npanic \"no\" }\n"
            "return value }\n"
        "function required_break() -> Int64 { var value = 0\n"
            "loop { require false else { break }\nvalue = 1 }\nreturn value }\n"
        "function required_continue() -> Int64 { var value = 0\n"
            "while value < 2 { value += 1\nrequire value == 2 else "
            "{ continue }\nreturn value }\nreturn 0 }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    free_frontend(&compilation);
    SolInterpreterResult result;
    CHECK(!run(&compilation.ir, "panic_now", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_PANIC);
    CHECK(strcmp(result.diagnostic.message, "boom") == 0);
    sol_interpreter_result_free(&result);

    SolInterpreterValue flag;
    sol_interpreter_value_bool(&flag, false);
    CHECK(!run(&compilation.ir, "unreachable_short", &flag, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_REACHED_UNREACHABLE);
    sol_interpreter_result_free(&result);

    CHECK(!run(&compilation.ir, "required", &flag, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_PANIC);
    CHECK(strcmp(result.diagnostic.message, "required") == 0);
    sol_interpreter_result_free(&result);
    flag.as.boolean = true;
    CHECK(run(&compilation.ir, "required", &flag, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 7);
    sol_interpreter_result_free(&result);

    flag.as.boolean = false;
    CHECK(run(&compilation.ir, "required_return", &flag, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 9);
    sol_interpreter_result_free(&result);
    flag.as.boolean = true;
    CHECK(run(&compilation.ir, "required_return", &flag, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 7);
    sol_interpreter_result_free(&result);

    SolIrDefinitionId token = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Token") == 0) token = index;
    }
    int root;
    SolInterpreterValue arguments[2];
    sol_interpreter_value_bool(&arguments[0], true);
    CHECK(sol_interpreter_value_capability(&arguments[1], token, &root, NULL));
    CHECK(run(&compilation.ir, "keep", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_CAPABILITY
        && result.value.as.capability.root == &root);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);

    CHECK(run(&compilation.ir, "required_break", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 0);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "required_continue", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 2);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&flag);
    sol_ir_free(&compilation.ir);
    sol_diagnostics_free(&compilation.diagnostics);
}

static void test_value_semantics_runtime(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module value_semantics_runtime\n"
        "record Point { x: Int64 }\n"
        "function take(point: Point) -> Int64 { return point.x }\n"
        "function reuse() -> Int64 { var point = Point { x = 1 }\n"
        "let first = take(point)\npoint.x = 5\nreturn first * 100 + take(point) * 10 "
        "+ point.x }\n"
        "function same<T>(value: T) -> Bool { let copy = value\nreturn copy == value }\n"
        "function generic() -> Bool { return same(3) && same((1, true)) }\n"
        "function swap(left: inout Int64, right: inout Int64) -> () { "
        "let saved = left\nleft = right\nright = saved }\n"
        "function swapped() -> Int64 { var pair = (1, 2)\nswap(pair.0, pair.1)\n"
        "return pair.0 * 10 + pair.1 }\n"));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "reuse", NULL, 0, (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 155);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "generic", NULL, 0, (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL && result.value.as.boolean);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "swapped", NULL, 0, (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 21);
    sol_interpreter_result_free(&result);
    free_compilation(&compilation);
}

static void test_tuple_runtime_and_host_values(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module tuple_runtime\n"
        "capability Token {}\n"
        "function project(value: ((Int64, Bool), Text)) -> Bool "
        "{ return value.0.1 }\n"
        "function update() -> Int64 { var value = ((1, 2,), 3,)\n"
        "value.0.1 = 7\nvalue.0.0 += 4\nreturn value.0.0 + value.0.1 }\n"
        "function ordered() -> Int64 { var state = 0\n"
        "let value = ({ state = 1\nstate }, { state = state + 1\nstate },)\n"
        "return value.0 * 10 + value.1 }\n"
        "function identity(value: (Int64, Bool)) -> (Int64, Bool) "
        "{ return value }\n"
        "function partial(value: (capability Token, Int64)) -> Int64 "
        "{ let data = value.1\nlet moved = value.0\nreturn data }\n"));

    SolInterpreterValue inner_fields[2];
    SolInterpreterValue outer_fields[2];
    sol_interpreter_value_int64(&inner_fields[0], 9);
    sol_interpreter_value_bool(&inner_fields[1], true);
    inner_fields[0].kind = SOL_INTERPRETER_VALUE_INT64;
    SolInterpreterValue argument = {
        .kind = SOL_INTERPRETER_VALUE_TUPLE,
        .as.aggregate = {
            .definition = SOL_IR_NONE,
            .variant = SOL_IR_NONE,
            .fields = outer_fields,
            .field_count = 2,
        },
    };
    outer_fields[0] = (SolInterpreterValue){
        .kind = SOL_INTERPRETER_VALUE_TUPLE,
        .as.aggregate = {
            .definition = SOL_IR_NONE,
            .variant = SOL_IR_NONE,
            .fields = inner_fields,
            .field_count = 2,
        },
    };
    CHECK(sol_interpreter_value_text(&outer_fields[1], "text", 4));
    SolInterpreterResult result;
    CHECK(run(&compilation.ir, "project", &argument, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL
        && result.value.as.boolean);
    sol_interpreter_result_free(&result);

    SolIrDefinitionId token = SOL_IR_NONE;
    for (size_t index = 0; index < compilation.ir.definition_count; ++index) {
        if (strcmp(compilation.ir.definitions[index].name, "Token") == 0) token = index;
    }
    int root;
    SolInterpreterValue affine_fields[2];
    CHECK(sol_interpreter_value_capability(&affine_fields[0], token, &root, NULL));
    sol_interpreter_value_int64(&affine_fields[1], 8);
    SolInterpreterValue affine_tuple = {
        .kind = SOL_INTERPRETER_VALUE_TUPLE,
        .as.aggregate = {SOL_IR_NONE, SOL_IR_NONE, affine_fields, 2},
    };
    CHECK(run(&compilation.ir, "partial", &affine_tuple, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 8);
    sol_interpreter_result_free(&result);

    CHECK(run(&compilation.ir, "update", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 12);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "ordered", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 12);
    sol_interpreter_result_free(&result);

    SolInterpreterValue host_fields[2];
    sol_interpreter_value_int64(&host_fields[0], 3);
    sol_interpreter_value_bool(&host_fields[1], false);
    SolInterpreterValue host_tuple = {
        .kind = SOL_INTERPRETER_VALUE_TUPLE,
        .as.aggregate = {SOL_IR_NONE, SOL_IR_NONE, host_fields, 2},
    };
    CHECK(run(&compilation.ir, "identity", &host_tuple, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_TUPLE
        && result.value.as.aggregate.field_count == 2
        && result.value.as.aggregate.fields[0].as.integer == 3
        && !result.value.as.aggregate.fields[1].as.boolean);
    sol_interpreter_result_free(&result);
    host_tuple.as.aggregate.definition = 0;
    CHECK(!run(&compilation.ir, "identity", &host_tuple, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    SolInterpreterValue shared_fields[2];
    sol_interpreter_value_int64(&shared_fields[0], 1);
    sol_interpreter_value_bool(&shared_fields[1], true);
    SolInterpreterValue aliased_fields[2] = {
        {.kind = SOL_INTERPRETER_VALUE_TUPLE,
            .as.aggregate = {SOL_IR_NONE, SOL_IR_NONE, shared_fields, 2}},
        {.kind = SOL_INTERPRETER_VALUE_TUPLE,
            .as.aggregate = {SOL_IR_NONE, SOL_IR_NONE, shared_fields, 2}},
    };
    SolInterpreterValue aliased = {
        .kind = SOL_INTERPRETER_VALUE_TUPLE,
        .as.aggregate = {SOL_IR_NONE, SOL_IR_NONE, aliased_fields, 2},
    };
    SolInterpreterValue clone;
    sol_interpreter_value_init(&clone);
    CHECK(!sol_interpreter_value_clone(&clone, &aliased));
    sol_interpreter_value_free(&clone);
    sol_interpreter_value_free(&outer_fields[1]);
    free_compilation(&compilation);
}

static void test_recursive_patterns_guards_and_cleanup(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module recursive_runtime\n"
        "record Packet<T> { ignored: Bool, data: (T, Bool) }\n"
        "enum Envelope<T> { wrapped(packet: Packet<T>), empty }\n"
        "function choose(gate: Bool, payload: Bool) -> Int64 { "
        "let value = Envelope<Int64>.wrapped(Packet<Int64> { "
        "data = (7, payload), ignored = false })\n"
        "return match value { "
        "wrapped(Packet { data = (number, true) }) if gate => number,"
        "wrapped(Packet { ignored = ignored, data = (number, true) }) => number + 10,"
        "_ => 0 } }\n"
        "function guard_error() -> Int64 { "
        "let value = Envelope<Int64>.wrapped(Packet<Int64> { "
        "ignored = false, data = (7, true) })\n"
        "return match value { wrapped(Packet { data = (number, true) }) "
        "if 1 / 0 == 0 => number, _ => 0 } }\n");
    if (!compiled) sol_diagnostics_render_human(stderr, &compilation.source,
        &compilation.diagnostics);
    CHECK(compiled);
    if (!compiled) {
        free_compilation(&compilation);
        return;
    }
    SolInterpreterValue arguments[2];
    SolInterpreterResult result;

    sol_interpreter_value_bool(&arguments[0], true);
    sol_interpreter_value_bool(&arguments[1], true);
    CHECK(run(&compilation.ir, "choose", arguments, 2,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 7);
    sol_interpreter_result_free(&result);

    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_bool(&arguments[0], false);
    CHECK(run(&compilation.ir, "choose", arguments, 2,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.as.integer == 17);
    /* The envelope is copyable, so the match reads a copy of `value` and the
       local itself is released with the function's other locals. */
    sol_interpreter_result_free(&result);

    sol_interpreter_value_free(&arguments[1]);
    sol_interpreter_value_bool(&arguments[1], false);
    CHECK(run(&compilation.ir, "choose", arguments, 2,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.value.as.integer == 0);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);

    CHECK(!run(&compilation.ir, "guard_error", NULL, 0,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    free_compilation(&compilation);

    CHECK(!compile(&compilation,
        "module rejected_guard_moves\n"
        "capability Token {}\n"
        "record Box { value: capability Token }\n"
        "enum Hold { one }\n"
        "function consume(value: Box, result: Bool) -> Bool { return result }\n"
        "function true_path(value: Hold, box: Box) -> Bool { "
        "return match value { one if consume(box, true) => consume(box, true),"
        "one => false } }\n"
        "function false_path(value: Hold, box: Box) -> Bool { "
        "return match value { one if consume(box, false) => true,"
        "one => consume(box, true) } }\n"));
    free_compilation(&compilation);
}

static void test_runtime_callable_contracts(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module runtime_contracts\n"
        "enum Failure { bad }\n"
        "type Positive = refined Int64 where self > 0\n"
        "type Identity<T> = refined T where true\n"
        "function exact(value: Int64) -> Int64 requires { value > 0 } "
        "ensures { result == old(value) } { return value }\n"
        "function call_exact(value: Int64) -> Int64 { return exact(value) }\n"
        "function changed(value: Int64) -> Int64 "
        "ensures { result == old(value) } { return value + 1 }\n"
        "function panicking_check(value: Int64) -> Int64 "
        "requires { 1 / 0 == 0 } { return value }\n"
        "enum Other { odd(code: Int64) }\n"
        "function outcome(value: Int64, failing: Bool) -> Int64 "
        "effects { fails<Failure> } "
        "ensures { result == old(value) } fails { Failure.bad when failing } "
        "{ return value }\n"
        "function settled(value: Int64, failing: Bool) -> Int64 "
        "{ return try outcome(value, failing) recover { bad => 0 - value } }\n"
        "function bad_success(value: Int64) -> Int64 effects { fails<Failure> } "
        "ensures { result == old(value) } fails { bad } "
        "{ return value + 1 }\n"
        "function silent(value: Int64, failing: Bool) -> Int64 "
        "effects { fails<Failure> } fails { Failure.bad when failing } "
        "{ return value / 0 }\n"
        "function eager(value: Int64, failing: Bool) -> Int64 "
        "effects { fails<Failure> } ensures { 1 / 0 == 0 } "
        "fails { Failure.bad when failing } { return value }\n"
        "function unlisted(value: Int64) -> Int64 "
        "effects { fails<Failure>, fails<Other> } fails { bad } "
        "{ fail Other.odd(value) }\n"
        "function call_unlisted(value: Int64) -> Int64 "
        "{ return try unlisted(value) recover { bad => 1, odd(code) => code } }\n"
        "function positive(value: Int64) -> Positive { return Positive(value) }\n"
        "function identity(value: Int64) -> Identity<Int64> "
        "{ return Identity<Int64>(value) }\n"
        "function update(value: inout Int64) -> Int64 "
        "ensures { result == value && old(value) == 1 } "
        "{ value = 2\nreturn value }\n"
        "function invoke_update() -> Int64 { var value = 1\nreturn update(value) }\n"));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolInterpreterValue arguments[2];
    SolInterpreterResult result;
    sol_interpreter_value_int64(&arguments[0], 4);
    CHECK(run(&compilation.ir, "exact", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 4);
    sol_interpreter_result_free(&result);

    arguments[0].as.integer = 0;
    CHECK(!run(&compilation.ir, "call_exact", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_REQUIRE_VIOLATION);
    sol_interpreter_result_free(&result);

    arguments[0].as.integer = 4;
    CHECK(!run(&compilation.ir, "changed", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_ENSURE_VIOLATION);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "changed", arguments, 1,
        (SolInterpreterLimits){0}, NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_ENSURE_VIOLATION);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "panicking_check", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);

    /* `ensures` speaks of a normal return and `fails` of a failure; a call
       that keeps both is a value or an error as it would be unchecked. */
    sol_interpreter_value_bool(&arguments[1], false);
    const char *const kept[] = {"outcome", "settled"};
    for (size_t index = 0; index < 2; ++index) {
        CHECK(run(&compilation.ir, kept[index], arguments, 2,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
            && result.value.as.integer == 4);
        sol_interpreter_result_free(&result);
    }
    /* A guard that holds fails the call on entry; the failure that reaches
       the host is located at the guard line. */
    arguments[1].as.boolean = true;
    CHECK(!run(&compilation.ir, "outcome", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function outcome", "Failure.bad when failing"),
        "unhandled failure: Failure.bad");
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "settled", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == -4);
    sol_interpreter_result_free(&result);
    CHECK(!run(&compilation.ir, "bad_success", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_ENSURE_VIOLATION);
    sol_interpreter_result_free(&result);

    /* The guard fires before the body runs: the body of silent would
       divide by zero. */
    CHECK(!run(&compilation.ir, "silent", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function silent", "Failure.bad when failing"),
        "unhandled failure: Failure.bad");
    sol_interpreter_result_free(&result);
    arguments[1].as.boolean = false;
    CHECK(!run(&compilation.ir, "silent", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);

    /* Nor is `ensures` checked after a guard held: eager's could not be
       evaluated. */
    CHECK(!run(&compilation.ir, "eager", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_DIVISION_BY_ZERO);
    sol_interpreter_result_free(&result);
    arguments[1].as.boolean = true;
    CHECK(!run(&compilation.ir, "eager", arguments, 2,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(&compilation.ir, "function eager", "Failure.bad when failing"),
        "unhandled failure: Failure.bad");
    sol_interpreter_result_free(&result);

    /* Failing with an error no line allows: a contract failure where it was
       raised, which the caller's arm for that error does not get to see. */
    SolSpan unlisted_site
        = span_after(&compilation.ir, "function unlisted", "fail Other.odd(value)");
    const char *const unlisted[] = {"unlisted", "call_unlisted"};
    for (size_t index = 0; index < 2; ++index) {
        CHECK(!run(&compilation.ir, unlisted[index], arguments, 1,
            (SolInterpreterLimits){0},
            NULL, NULL, &result));
        check_diagnostic(&result, SOL_INTERPRETER_FAILS_VIOLATION, unlisted_site,
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows");
        sol_interpreter_result_free(&result);
    }
    arguments[0].as.integer = 1;
    CHECK(run(&compilation.ir, "positive", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_DISTINCT);
    sol_interpreter_result_free(&result);
    arguments[0].as.integer = 0;
    CHECK(!run(&compilation.ir, "positive", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_REFINEMENT_VIOLATION);
    sol_interpreter_result_free(&result);
    arguments[0].as.integer = 3;
    CHECK(run(&compilation.ir, "identity", arguments, 1,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_DISTINCT);
    sol_interpreter_result_free(&result);
    CHECK(run(&compilation.ir, "invoke_update", NULL, 0,
        (SolInterpreterLimits){0},
        NULL, NULL, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == 2);
    sol_interpreter_result_free(&result);
    sol_interpreter_value_free(&arguments[0]);
    sol_interpreter_value_free(&arguments[1]);
    free_compilation(&compilation);
}

/* Runs `name` with one Int64 argument. */
static bool run_int64(const SolIr *ir, const char *name, int64_t value,
    SolInterpreterResult *result) {
    SolInterpreterValue argument;
    sol_interpreter_value_int64(&argument, value);
    bool ran = run(ir, name, &argument, 1, (SolInterpreterLimits){0}, NULL, NULL, result);
    sol_interpreter_value_free(&argument);
    return ran;
}

/* `name(value)` returned the Int64 `expected`. */
static void check_int64_call(const SolIr *ir, const char *name, int64_t value,
    int64_t expected) {
    SolInterpreterResult result;
    bool ran = run_int64(ir, name, value, &result);
    CHECK(ran);
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64
        && result.value.as.integer == expected);
    if (!ran || result.value.as.integer != expected) {
        fprintf(stderr, "%s(%lld): %s\n", name, (long long)value,
            ran ? "unexpected value" : result.diagnostic.message);
    }
    sol_interpreter_result_free(&result);
}

/* `name(value)` returned the Text `expected`. */
static void check_text_call(const SolIr *ir, const char *name, int64_t value,
    const char *expected) {
    SolInterpreterResult result;
    CHECK(run_int64(ir, name, value, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_TEXT
        && result.value.as.text.length == strlen(expected)
        && memcmp(result.value.as.text.bytes, expected, strlen(expected)) == 0);
    sol_interpreter_result_free(&result);
}

static void test_runtime_fails_guards(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module runtime_guards\n"
        "enum Failure { bad }\n"
        "enum Other { odd(code: Int64) }\n"
        /* Guards in order: a later condition relies on the earlier ones
           being false, and the error is computed from the arguments. */
        "function ordered(value: Int64) -> Int64 "
        "effects { fails<Failure>, fails<Other> } "
        "fails {\n"
        "    Failure.bad when value == 0\n"
        "    Other.odd(value * 2) when 100 / value > 1\n"
        "} { return value }\n"
        "function order_of(value: Int64) -> Int64 "
        "{ return try ordered(value) recover { bad => -1, odd(code) => code } }\n"
        /* requires is checked before the guards. */
        "function gated(value: Int64) -> Int64 effects { fails<Failure> } "
        "requires { value != 0 } fails { Failure.bad when 100 / value > 1 } "
        "{ return value }\n"
        /* The snapshots are taken after the guards. */
        "function snapshot(value: Int64) -> Int64 effects { fails<Failure> } "
        "ensures { result == old(100 / value) } fails { Failure.bad when value == 0 } "
        "{ return 100 / value }\n"
        /* An inout argument is untouched when a guard holds. */
        "function take(balance: inout Int64, amount: Int64) -> Int64 "
        "effects { fails<Failure> } fails { Failure.bad when amount > balance } "
        "{ balance = balance - amount\nreturn balance }\n"
        "function take_from_ten(amount: Int64) -> Int64 {\n"
        "    var balance = 10\n"
        "    let left = try take(balance, amount) recover { bad => -1 }\n"
        "    return balance * 1000 + left\n"
        "}\n"
        /* The body may fail with what a pattern line allows. */
        "function body_fail(value: Int64) -> Int64 "
        "effects { fails<Failure>, fails<Other> } "
        "fails { Failure.bad when value < 0, odd(_) } "
        "{ if value == 7 { fail Other.odd(value) }\nreturn value }\n"
        "function body_code(value: Int64) -> Int64 "
        "{ return try body_fail(value) recover { bad => -1, odd(code) => code * 10 } }\n"
        /* A clause with only guards forbids the body to fail. */
        "function guards_only(value: Int64) -> Int64 effects { fails<Failure> } "
        "fails { Failure.bad when value < 0 } "
        "{ if value == 1 { fail Failure.bad }\nreturn value }\n"
        /* A whole error bound by type and raised again. */
        "function rethrow(value: Int64) -> Int64 effects { fails<Other> } "
        "{ return try body_fail(value) recover { bad => 0, other: Other => { fail other } } }\n"
        /* A success arm: every arm produces Text. */
        "function classify(value: Int64) -> Text {\n"
        "    return try body_fail(value) recover {\n"
        "        bad => \"bad\"\n"
        "        v: Int64 => if v > 5 { \"large\" } else { \"small\" }\n"
        "        odd(_) => \"odd\"\n"
        "    }\n"
        "}\n"
        /* With a success arm, an error type no arm mentions propagates. */
        "function partial(value: Int64) -> Text effects { fails<Other> } "
        "{ return try body_fail(value) recover { Int64 => \"value\", bad => \"bad\" } }\n"));
    if (sol_diagnostics_has_errors(&compilation.diagnostics)) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const SolIr *ir = &compilation.ir;
    SolInterpreterResult result;

    /* The first guard that holds wins, and no later condition is
       evaluated: for 0 the second would divide by zero. */
    check_int64_call(ir, "order_of", 0, -1);
    check_int64_call(ir, "order_of", 5, 10);
    check_int64_call(ir, "order_of", 200, 200);
    CHECK(!run_int64(ir, "ordered", 0, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(ir, "function ordered", "Failure.bad when value == 0"),
        "unhandled failure: Failure.bad");
    sol_interpreter_result_free(&result);
    CHECK(!run_int64(ir, "ordered", 5, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNHANDLED_FAILURE);
    {
        SolSpan line = span_after(ir, "function ordered",
            "Other.odd(value * 2) when 100 / value > 1");
        CHECK(result.diagnostic.span.start == line.start
            && result.diagnostic.span.end == line.end);
    }
    sol_interpreter_result_free(&result);

    /* requires comes first: 0 is a precondition violation, not a division
       by zero in the guard's condition. */
    CHECK(!run_int64(ir, "gated", 0, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_REQUIRE_VIOLATION);
    sol_interpreter_result_free(&result);
    CHECK(!run_int64(ir, "gated", 4, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNHANDLED_FAILURE);
    sol_interpreter_result_free(&result);
    check_int64_call(ir, "gated", 200, 200);

    /* No snapshot is taken when a guard holds: old(100 / value) would
       divide by zero. */
    CHECK(!run_int64(ir, "snapshot", 0, &result));
    check_diagnostic(&result, SOL_INTERPRETER_UNHANDLED_FAILURE,
        span_after(ir, "function snapshot", "Failure.bad when value == 0"),
        "unhandled failure: Failure.bad");
    sol_interpreter_result_free(&result);
    check_int64_call(ir, "snapshot", 4, 25);

    /* The inout argument keeps its value when the guard holds. */
    check_int64_call(ir, "take_from_ten", 15, 9999);
    check_int64_call(ir, "take_from_ten", 3, 7007);

    /* A body failure a pattern line allows reaches the caller. */
    check_int64_call(ir, "body_code", 7, 70);
    check_int64_call(ir, "body_code", -3, -1);
    check_int64_call(ir, "body_code", 2, 2);

    /* A body failure no line allows is a contract violation at the fail. */
    CHECK(!run_int64(ir, "guards_only", 1, &result));
    check_diagnostic(&result, SOL_INTERPRETER_FAILS_VIOLATION,
        span_after(ir, "function guards_only", "fail Failure.bad"),
        "fails contract was not satisfied: the function failed with an error "
        "that no line of its fails clause allows");
    sol_interpreter_result_free(&result);
    CHECK(!run_int64(ir, "guards_only", -1, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNHANDLED_FAILURE);
    sol_interpreter_result_free(&result);
    check_int64_call(ir, "guards_only", 2, 2);

    /* A whole error bound by type and raised again keeps its value. */
    check_int64_call(ir, "rethrow", -1, 0);
    check_int64_call(ir, "rethrow", 3, 3);
    CHECK(!run_int64(ir, "rethrow", 7, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNHANDLED_FAILURE);
    CHECK(strcmp(result.diagnostic.message, "unhandled failure: Other.odd(7)") == 0);
    {
        SolSpan site = span_after(ir, "function rethrow", "fail other");
        CHECK(result.diagnostic.span.start == site.start
            && result.diagnostic.span.end == site.end);
    }
    sol_interpreter_result_free(&result);

    /* The success arm produces another type than the call's. */
    check_text_call(ir, "classify", 9, "large");
    check_text_call(ir, "classify", 2, "small");
    check_text_call(ir, "classify", -2, "bad");
    check_text_call(ir, "classify", 7, "odd");
    check_text_call(ir, "partial", 3, "value");
    check_text_call(ir, "partial", -3, "bad");
    CHECK(!run_int64(ir, "partial", 7, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_UNHANDLED_FAILURE);
    CHECK(strcmp(result.diagnostic.message, "unhandled failure: Other.odd(7)") == 0);
    {
        SolSpan site = span_after(ir, "function body_fail", "fail Other.odd(value)");
        CHECK(result.diagnostic.span.start == site.start
            && result.diagnostic.span.end == site.end);
    }
    sol_interpreter_result_free(&result);
    free_compilation(&compilation);
}

int main(void) {
    test_primitives_control_and_lifetime();
    test_place_projection_execution();
    test_data_callbacks_generics_and_traits();
    test_exact_generic_evidence_bindings();
    test_borrowed_host_results();
    test_computed_bound_operations();
    test_capability_policy_and_malformed();
    test_deep_handler();
    test_package_diagnostic_mapping();
    test_copy_and_move_reads();
    test_callable_borrow_execution();
    test_regions_and_deterministic_cleanup();
    test_assignment_replacement_and_failure();
    test_compound_runtime();
    test_projected_moves_assignments_and_inout();
    test_malformed_top_level_requests();
    test_loop_execution_and_cleanup();
    test_terminating_statements_runtime();
    test_tuple_runtime_and_host_values();
    test_value_semantics_runtime();
    test_recursive_patterns_guards_and_cleanup();
    test_runtime_callable_contracts();
    test_runtime_fails_guards();
    if (failures != 0) fprintf(stderr, "%d interpreter test failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
