#include "wasm_emit_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Lowering of Sol constructs to Wasm, one function per construct, mirroring
 * the interpreter's evaluate()/evaluate_block()/invoke() (src/interpreter.c).
 * Every Sol value is one i64, so each expression lowers to a Wasm expression
 * of type i64 (or `unreachable` when it cannot complete) and each statement
 * to one of type none.
 */

#define I64 BinaryenTypeInt64()

static SolWasmExpr lower_expression(SolWasmFunction *function, SolIrExpressionId id);

/* Builders */

static BinaryenModuleRef module_of(const SolWasmFunction *function) {
    return function->emitter->module;
}

static SolWasmExpr constant(SolWasmFunction *function, int64_t value) {
    return sol_wasm_i64(function->emitter, value);
}

static BinaryenIndex new_local(SolWasmFunction *function) {
    return function->parameter_count + function->local_count++;
}

static SolWasmExpr get(SolWasmFunction *function, BinaryenIndex local) {
    return BinaryenLocalGet(module_of(function), local, I64);
}

static SolWasmExpr set(SolWasmFunction *function, BinaryenIndex local, SolWasmExpr value) {
    return BinaryenLocalSet(module_of(function), local, value);
}

/* Sol Bool (i64 0/1) -> Wasm condition (i32). */
static SolWasmExpr truthy(SolWasmFunction *function, SolWasmExpr boolean) {
    return BinaryenUnary(module_of(function), BinaryenWrapInt64(), boolean);
}

/* Wasm condition (i32 0/1) -> Sol Bool. */
static SolWasmExpr boolean_of(SolWasmFunction *function, SolWasmExpr condition) {
    return BinaryenUnary(module_of(function), BinaryenExtendUInt32(), condition);
}

static SolWasmExpr span_start(SolWasmFunction *function, SolSpan span) {
    return sol_wasm_i32(function->emitter,
        span.start > INT32_MAX ? INT32_MAX : (int32_t)span.start);
}

static SolWasmExpr span_end(SolWasmFunction *function, SolSpan span) {
    return sol_wasm_i32(function->emitter,
        span.end > INT32_MAX ? INT32_MAX : (int32_t)span.end);
}

static SolWasmExpr unsupported(SolWasmFunction *function, SolSpan span, const char *what) {
    return sol_wasm_unsupported(function->emitter, span, what);
}

static SolWasmExpr fail(SolWasmFunction *function, SolInterpreterCode code,
    SolSpan span, const char *message) {
    return sol_wasm_fail(function->emitter, code, span, message);
}

static SolWasmExpr sequence(SolWasmFunction *function, SolWasmExprList *list,
    BinaryenType type) {
    SolWasmExpr block = BinaryenBlock(module_of(function), NULL, list->items,
        (BinaryenIndex)list->count, type);
    sol_wasm_list_free(list);
    return block;
}

static void push(SolWasmFunction *function, SolWasmExprList *list, SolWasmExpr item) {
    (void)sol_wasm_list_push(function->emitter, list, item);
}

/* Locals */

static BinaryenIndex local_slot(SolWasmFunction *function, SolIrLocalId local) {
    if (function->local_slots[local] == SOL_WASM_NO_LOCAL) {
        function->local_slots[local] = new_local(function);
    }
    return function->local_slots[local];
}

static SolIrTypeKind type_kind(const SolWasmFunction *function, SolIrTypeId type) {
    return function->emitter->ir->types[type].kind;
}

/* Checked arithmetic */

static SolWasmExpr checked_binary(SolWasmFunction *function, SolWasmRuntime routine,
    SolWasmExpr left, SolWasmExpr right, SolSpan span) {
    SolWasmExpr operands[4] = {
        left, right, span_start(function, span), span_end(function, span),
    };
    return BinaryenCall(module_of(function),
        sol_wasm_runtime(function->emitter, routine), operands, 4, I64);
}

/* The routine for `+ - * / %` and their compound-assignment forms. */
static bool arithmetic_routine(SolTokenKind operator_kind, SolWasmRuntime *routine) {
    switch (operator_kind) {
        case SOL_TOKEN_PLUS:
        case SOL_TOKEN_PLUS_EQUAL: *routine = SOL_WASM_RUNTIME_ADD; return true;
        case SOL_TOKEN_MINUS:
        case SOL_TOKEN_MINUS_EQUAL: *routine = SOL_WASM_RUNTIME_SUB; return true;
        case SOL_TOKEN_STAR:
        case SOL_TOKEN_STAR_EQUAL: *routine = SOL_WASM_RUNTIME_MUL; return true;
        case SOL_TOKEN_SLASH:
        case SOL_TOKEN_SLASH_EQUAL: *routine = SOL_WASM_RUNTIME_DIV; return true;
        case SOL_TOKEN_PERCENT:
        case SOL_TOKEN_PERCENT_EQUAL: *routine = SOL_WASM_RUNTIME_REM; return true;
        default: return false;
    }
}

static bool comparison_op(SolTokenKind operator_kind, BinaryenOp *op) {
    switch (operator_kind) {
        case SOL_TOKEN_LESS: *op = BinaryenLtSInt64(); return true;
        case SOL_TOKEN_LESS_EQUAL: *op = BinaryenLeSInt64(); return true;
        case SOL_TOKEN_GREATER: *op = BinaryenGtSInt64(); return true;
        case SOL_TOKEN_GREATER_EQUAL: *op = BinaryenGeSInt64(); return true;
        default: return false;
    }
}

/* Expressions */

static SolWasmExpr lower_place(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIrPlace *place = &function->emitter->ir->places[expression->as.place];
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) {
        return unsupported(function, expression->span, "field and tuple projection");
    }
    return get(function, local_slot(function, place->local));
}

static SolWasmExpr lower_unary(SolWasmFunction *function, const SolIrExpression *expression) {
    SolWasmExpr operand = lower_expression(function, expression->as.unary.operand);
    if (expression->as.unary.operator_kind == SOL_TOKEN_BANG) {
        return boolean_of(function,
            BinaryenUnary(module_of(function), BinaryenEqZInt64(), operand));
    }
    SolWasmExpr operands[3] = {
        operand, span_start(function, expression->span), span_end(function, expression->span),
    };
    return BinaryenCall(module_of(function),
        sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_NEG), operands, 3, I64);
}

/* `==` on two already-evaluated values of the given type, as a Wasm condition. */
static SolWasmExpr lower_equality(SolWasmFunction *function, SolIrTypeId type,
    SolWasmExpr left, SolWasmExpr right, SolSpan span) {
    switch (type_kind(function, type)) {
        case SOL_IR_TYPE_INT64:
        case SOL_IR_TYPE_BOOL:
        case SOL_IR_TYPE_UNIT:
        case SOL_IR_TYPE_NEVER:
            return BinaryenBinary(module_of(function), BinaryenEqInt64(), left, right);
        default:
            return unsupported(function, span, "equality on this type");
    }
}

static SolWasmExpr lower_binary(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    SolTokenKind operator_kind = expression->as.binary.operator_kind;
    SolWasmExpr left = lower_expression(function, expression->as.binary.left);
    SolWasmExpr right = lower_expression(function, expression->as.binary.right);
    /* The right operand is only evaluated when the left one does not decide. */
    if (operator_kind == SOL_TOKEN_AMP_AMP) {
        return BinaryenIf(module, truthy(function, left), right, constant(function, 0));
    }
    if (operator_kind == SOL_TOKEN_PIPE_PIPE) {
        return BinaryenIf(module, truthy(function, left), constant(function, 1), right);
    }
    SolWasmRuntime routine;
    if (arithmetic_routine(operator_kind, &routine)) {
        return checked_binary(function, routine, left, right, expression->span);
    }
    BinaryenOp comparison;
    if (comparison_op(operator_kind, &comparison)) {
        return boolean_of(function, BinaryenBinary(module, comparison, left, right));
    }
    if (operator_kind == SOL_TOKEN_EQUAL_EQUAL || operator_kind == SOL_TOKEN_BANG_EQUAL) {
        SolWasmExpr equal = lower_equality(function,
            ir->expressions[expression->as.binary.left].type, left, right, expression->span);
        if (operator_kind == SOL_TOKEN_BANG_EQUAL) {
            equal = BinaryenUnary(module, BinaryenEqZInt32(), equal);
        }
        return boolean_of(function, equal);
    }
    return unsupported(function, expression->span, "this binary operator");
}

/*
 * Calls an instance the way invoke() does: arguments first, then the depth
 * check at the call's span, then the body. The check is spliced in after the
 * last argument so no argument has to be spilled to make room for it.
 */
static SolWasmExpr call_instance(SolWasmFunction *function, const char *name,
    SolWasmExpr *arguments, size_t count, SolSpan span) {
    BinaryenModuleRef module = module_of(function);
    SolWasmExpr span_operands[2] = {span_start(function, span), span_end(function, span)};
    SolWasmExpr enter = BinaryenCall(module,
        sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_ENTER), span_operands, 2,
        BinaryenTypeNone());
    if (count > function->max_call_operands) function->max_call_operands = count;
    if (count == 0) {
        SolWasmExpr children[2] = {enter, BinaryenCall(module, name, NULL, 0, I64)};
        return BinaryenBlock(module, NULL, children, 2, I64);
    }
    BinaryenIndex last = new_local(function);
    SolWasmExpr children[3] = {
        set(function, last, arguments[count - 1]), enter, get(function, last),
    };
    arguments[count - 1] = BinaryenBlock(module, NULL, children, 3, I64);
    return BinaryenCall(module, name, arguments, (BinaryenIndex)count, I64);
}

static SolWasmExpr lower_call(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    if (expression->as.call.kind != SOL_IR_CALL_FUNCTION) {
        return unsupported(function, expression->span, "this kind of call");
    }
    const SolIrCallable *callee = &ir->callables[expression->as.call.callable];
    if (callee->generic_parameters.count != 0
        || expression->as.call.type_arguments.count != 0) {
        return unsupported(function, expression->span, "a call to a generic function");
    }
    if (callee->body == SOL_IR_NONE) {
        return unsupported(function, expression->span, "a call to a bodyless callable");
    }
    size_t count = expression->as.call.operands.count;
    SolWasmExpr *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
    if (count != 0 && arguments == NULL) {
        return sol_wasm_internal_error(function->emitter, "out of memory");
    }
    bool exclusive = false;
    for (size_t index = 0; index < count; ++index) {
        const SolIrOperand *operand
            = &ir->operands[expression->as.call.operands.offset + index];
        exclusive = exclusive || operand->access == SOL_ACCESS_EXCLUSIVE;
        arguments[index] = lower_expression(function, operand->value);
    }
    SolWasmExpr call = exclusive
        ? unsupported(function, expression->span, "an inout argument")
        : call_instance(function,
            sol_wasm_instance(function->emitter, expression->as.call.callable),
            arguments, count, expression->span);
    free(arguments);
    return call;
}

static SolWasmExpr lower_if(SolWasmFunction *function, const SolIrExpression *expression) {
    SolWasmExpr condition = lower_expression(function, expression->as.if_expr.condition);
    SolWasmExpr then_branch = lower_expression(function, expression->as.if_expr.then_branch);
    SolWasmExpr else_branch = expression->as.if_expr.else_branch == SOL_IR_NONE
        ? constant(function, 0)
        : lower_expression(function, expression->as.if_expr.else_branch);
    return BinaryenIf(module_of(function), truthy(function, condition),
        then_branch, else_branch);
}

/* Statements */

static SolWasmExpr lower_loop(SolWasmFunction *function, const SolIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    SolWasmLoop loop = {.outer = function->loop};
    size_t label = function->label_count++;
    (void)snprintf(loop.break_label, sizeof(loop.break_label), "break.%zu", label);
    (void)snprintf(loop.continue_label, sizeof(loop.continue_label), "continue.%zu", label);
    function->loop = &loop;
    SolWasmExprList body = {0};
    /* `break`/`continue` inside the condition target this loop too. */
    if (statement->kind == SOL_IR_STATEMENT_WHILE) {
        push(function, &body, BinaryenBreak(module, loop.break_label,
            BinaryenUnary(module, BinaryenEqZInt32(),
                truthy(function, lower_expression(function, statement->condition))),
            NULL));
    }
    push(function, &body, BinaryenDrop(module,
        lower_expression(function, statement->expression)));
    push(function, &body, BinaryenBreak(module, loop.continue_label, NULL, NULL));
    function->loop = loop.outer;
    SolWasmExpr repeat = BinaryenLoop(module, loop.continue_label,
        sequence(function, &body, BinaryenTypeNone()));
    return BinaryenBlock(module, loop.break_label, &repeat, 1, BinaryenTypeNone());
}

static SolWasmExpr lower_assignment(SolWasmFunction *function,
    const SolIrStatement *statement) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *target = &ir->expressions[statement->target];
    const SolIrPlace *place = &ir->places[target->as.place];
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) {
        return unsupported(function, statement->span,
            "assignment through a field or tuple place");
    }
    BinaryenIndex slot = local_slot(function, place->local);
    if (statement->operator_kind == SOL_TOKEN_EQUAL) {
        return set(function, slot, lower_expression(function, statement->expression));
    }
    SolWasmRuntime routine;
    if (!arithmetic_routine(statement->operator_kind, &routine)) {
        return unsupported(function, statement->span, "this assignment operator");
    }
    /* The target is read before the right-hand side runs. */
    return set(function, slot, checked_binary(function, routine, get(function, slot),
        lower_expression(function, statement->expression), statement->span));
}

static SolWasmExpr lower_statement(SolWasmFunction *function,
    const SolIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    switch (statement->kind) {
        case SOL_IR_STATEMENT_LET:
            return set(function, local_slot(function, statement->local),
                lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_DECLARE:
            return BinaryenNop(module);
        case SOL_IR_STATEMENT_ASSIGNMENT:
            return lower_assignment(function, statement);
        case SOL_IR_STATEMENT_RETURN:
            return BinaryenBreak(module, SOL_WASM_RETURN_LABEL, NULL,
                statement->expression == SOL_IR_NONE ? constant(function, 0)
                    : lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_EXPRESSION:
        case SOL_IR_STATEMENT_REGION:
        case SOL_IR_STATEMENT_MODIFY:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_LOOP:
        case SOL_IR_STATEMENT_WHILE:
            return lower_loop(function, statement);
        case SOL_IR_STATEMENT_BREAK:
        case SOL_IR_STATEMENT_CONTINUE:
            if (function->loop == NULL) {
                return sol_wasm_internal_error(function->emitter,
                    "break or continue outside a loop");
            }
            return BinaryenBreak(module, statement->kind == SOL_IR_STATEMENT_BREAK
                ? function->loop->break_label : function->loop->continue_label, NULL, NULL);
        case SOL_IR_STATEMENT_PANIC:
            return sol_wasm_fail_text(function->emitter, SOL_INTERPRETER_PANIC,
                statement->span, lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_UNREACHABLE:
            return fail(function, SOL_INTERPRETER_REACHED_UNREACHABLE, statement->span,
                "execution reached an unreachable statement");
        case SOL_IR_STATEMENT_REQUIRE: {
            /* A fallback that completes instead of leaving is itself a failure. */
            SolWasmExpr fallback[2] = {
                BinaryenDrop(module, lower_expression(function, statement->expression)),
                fail(function, SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED, statement->span,
                    "require fallback returned a value instead of terminating"),
            };
            return BinaryenIf(module,
                BinaryenUnary(module, BinaryenEqZInt32(),
                    truthy(function, lower_expression(function, statement->condition))),
                BinaryenBlock(module, NULL, fallback, 2, BinaryenTypeUnreachable()), NULL);
        }
    }
    return sol_wasm_internal_error(function->emitter, "unknown statement kind");
}

static bool statement_yields_value(const SolIrStatement *statement) {
    return statement->kind == SOL_IR_STATEMENT_EXPRESSION
        || statement->kind == SOL_IR_STATEMENT_REGION;
}

/*
 * A block's value is that of its final expression statement, else unit.
 *
 * The interpreter additionally lets an earlier expression statement's value
 * survive trailing `let`s; when that value is not unit the block's runtime
 * value disagrees with its static type, which the interpreter only notices
 * later as a type-invariant failure. That shape is rejected here rather than
 * given a meaning of its own.
 */
static SolWasmExpr lower_block(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice statements = expression->as.block.statements;
    SolWasmExprList list = {0};
    SolWasmExpr value = NULL;
    size_t trailing_bindings = 0;
    for (size_t index = statements.count; index != 0; --index) {
        const SolIrStatement *statement
            = &ir->statements[ir->statement_ids[statements.offset + index - 1]];
        if (statement->kind != SOL_IR_STATEMENT_LET
            && statement->kind != SOL_IR_STATEMENT_DECLARE) {
            SolIrTypeKind kind = statement_yields_value(statement)
                ? type_kind(function, ir->expressions[statement->expression].type)
                : SOL_IR_TYPE_UNIT;
            if (trailing_bindings != 0 && kind != SOL_IR_TYPE_UNIT
                && kind != SOL_IR_TYPE_NEVER) {
                push(function, &list, unsupported(function, statement->span,
                    "a block whose value is an expression statement followed by `let`"));
            }
            break;
        }
        ++trailing_bindings;
    }
    for (size_t index = 0; index < statements.count; ++index) {
        const SolIrStatement *statement
            = &ir->statements[ir->statement_ids[statements.offset + index]];
        if (index + 1 == statements.count && statement_yields_value(statement)) {
            value = lower_expression(function, statement->expression);
        } else {
            push(function, &list, lower_statement(function, statement));
        }
    }
    push(function, &list, value != NULL ? value : constant(function, 0));
    return sequence(function, &list, I64);
}

static SolWasmExpr lower_expression(SolWasmFunction *function, SolIrExpressionId id) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *expression = &ir->expressions[id];
    if (++function->expression_depth > function->max_expression_depth) {
        function->max_expression_depth = function->expression_depth;
    }
    SolWasmExpr result;
    switch (expression->kind) {
        case SOL_IR_EXPR_INTEGER:
            result = constant(function, expression->as.integer);
            break;
        case SOL_IR_EXPR_BOOL:
            result = constant(function, expression->as.boolean ? 1 : 0);
            break;
        case SOL_IR_EXPR_UNIT:
            result = constant(function, 0);
            break;
        case SOL_IR_EXPR_STRING:
            result = constant(function, (int64_t)sol_wasm_static_text(function->emitter,
                expression->as.string, strlen(expression->as.string)));
            break;
        case SOL_IR_EXPR_PLACE: result = lower_place(function, expression); break;
        case SOL_IR_EXPR_UNARY: result = lower_unary(function, expression); break;
        case SOL_IR_EXPR_BINARY: result = lower_binary(function, expression); break;
        case SOL_IR_EXPR_CALL: result = lower_call(function, expression); break;
        case SOL_IR_EXPR_IF: result = lower_if(function, expression); break;
        case SOL_IR_EXPR_BLOCK: result = lower_block(function, expression); break;
        case SOL_IR_EXPR_RESULT:
            result = function->contract_result == SOL_WASM_NO_LOCAL
                ? sol_wasm_internal_error(function->emitter,
                    "`result` used outside an ensures clause")
                : get(function, function->contract_result);
            break;
        case SOL_IR_EXPR_SNAPSHOT_READ:
            result = function->snapshot_slots[expression->as.snapshot] == SOL_WASM_NO_LOCAL
                ? sol_wasm_internal_error(function->emitter,
                    "`old` snapshot read before it was captured")
                : get(function, function->snapshot_slots[expression->as.snapshot]);
            break;
        case SOL_IR_EXPR_RECORD:
            result = unsupported(function, expression->span, "record construction");
            break;
        case SOL_IR_EXPR_TUPLE:
            result = unsupported(function, expression->span, "tuple construction");
            break;
        case SOL_IR_EXPR_VARIANT:
            result = unsupported(function, expression->span, "enum values");
            break;
        case SOL_IR_EXPR_MATCH:
            result = unsupported(function, expression->span, "match");
            break;
        case SOL_IR_EXPR_PROPAGATE:
            result = unsupported(function, expression->span, "`?` propagation");
            break;
        case SOL_IR_EXPR_HANDLE:
            result = unsupported(function, expression->span, "effect handlers");
            break;
        case SOL_IR_EXPR_DEFINITION:
            result = unsupported(function, expression->span, "function values");
            break;
        case SOL_IR_EXPR_BOUND_OPERATION:
            result = unsupported(function, expression->span, "bound capability operations");
            break;
        case SOL_IR_EXPR_REFINEMENT_SELF:
            result = unsupported(function, expression->span, "refined types");
            break;
        case SOL_IR_EXPR_COMPILE_TIME_HEAD:
        default:
            result = sol_wasm_internal_error(function->emitter,
                "a compile-time expression reached code generation");
            break;
    }
    --function->expression_depth;
    return result;
}

/* Contracts and the function frame */

/* Mirrors contract_owner_matches() in the interpreter. */
static bool contract_owned(const SolWasmFunction *function,
    const SolIrObligation *obligation) {
    if (obligation->owner_kind == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER) {
        return obligation->owner == function->instance->callable;
    }
    return obligation->owner_kind == SOL_CONTRACT_OWNER_ITEM
        && obligation->owner == function->callable->owner;
}

static SolWasmExpr check_contract(SolWasmFunction *function,
    const SolIrObligation *obligation, SolInterpreterCode code, const char *message) {
    BinaryenModuleRef module = module_of(function);
    return BinaryenIf(module,
        BinaryenUnary(module, BinaryenEqZInt32(),
            truthy(function, lower_expression(function, obligation->predicate))),
        fail(function, code, function->emitter->ir->expressions[obligation->predicate].span,
            message),
        NULL);
}

/*
 * requires -> old(...) snapshots -> body -> ensures -> result, as invoke()
 * orders them. `return` and `?` leave the body by branching to its block, so
 * every normal exit runs the postconditions.
 */
SolWasmExpr sol_wasm_lower_function(SolWasmFunction *function) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    SolWasmExprList list = {0};

    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == SOL_CONTRACT_REQUIRES && contract_owned(function, obligation)) {
            push(function, &list, check_contract(function, obligation,
                SOL_INTERPRETER_REQUIRE_VIOLATION, "requires contract was not satisfied"));
        }
    }
    for (size_t index = 0; index < ir->snapshot_count; ++index) {
        const SolIrSnapshot *snapshot = &ir->snapshots[index];
        const SolIrObligation *obligation = &ir->obligations[snapshot->obligation];
        if (obligation->kind != SOL_CONTRACT_ENSURES
            || !contract_owned(function, obligation)) continue;
        SolWasmExpr value = lower_expression(function, snapshot->operand);
        function->snapshot_slots[index] = new_local(function);
        push(function, &list, set(function, function->snapshot_slots[index], value));
    }

    BinaryenIndex result = new_local(function);
    SolWasmExpr body = lower_expression(function, function->callable->body);
    push(function, &list, set(function, result,
        BinaryenBlock(module, SOL_WASM_RETURN_LABEL, &body, 1, I64)));

    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind != SOL_CONTRACT_ENSURES
            || !contract_owned(function, obligation)) continue;
        if (obligation->outcome != SOL_CONTRACT_OUTCOME_ALWAYS) {
            push(function, &list, unsupported(function,
                ir->expressions[obligation->predicate].span,
                "a success/failure-qualified ensures clause"));
            continue;
        }
        function->contract_result = obligation->result_available ? result : SOL_WASM_NO_LOCAL;
        push(function, &list, check_contract(function, obligation,
            SOL_INTERPRETER_ENSURE_VIOLATION, "ensures contract was not satisfied"));
        function->contract_result = SOL_WASM_NO_LOCAL;
    }

    /* Leave the call depth this function's caller entered. */
    push(function, &list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_DEPTH,
        BinaryenBinary(module, BinaryenSubInt64(),
            BinaryenGlobalGet(module, SOL_WASM_GLOBAL_DEPTH, I64), constant(function, 1))));
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}
