#include "bone/ir.h"

#include <stdlib.h>

/*
 * Whether evaluating an expression can change what a local holds: by an
 * assignment statement whose target is a place in the local, or by a call
 * that takes a place in it as an `inout` argument. Nothing else can: a
 * callee reaches a caller's local only through such an argument. The answer
 * is static and errs toward yes.
 *
 * The walk keeps the expressions still to visit on a stack of its own, so
 * that no depth of nesting changes the answer.
 */

typedef struct {
    const BoneIr *ir;
    BoneIrLocalId local;
    BoneIrExpressionId *pending;
    size_t count;
    size_t capacity;
    bool failed;
} Writes;

/* Whether the expression is a place in the local. */
static bool rooted_in(const BoneIr *ir, BoneIrExpressionId id, BoneIrLocalId local) {
    if (id >= ir->expression_count || ir->expressions[id].kind != BONE_IR_EXPR_PLACE) {
        return false;
    }
    const BoneIrPlace *place = &ir->places[ir->expressions[id].as.place];
    return place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && place->local == local;
}

static void push(Writes *writes, BoneIrExpressionId id) {
    if (id == BONE_IR_NONE || writes->failed) return;
    if (writes->count == writes->capacity) {
        size_t capacity = writes->capacity == 0 ? 64 : writes->capacity * 2;
        BoneIrExpressionId *pending = realloc(writes->pending, capacity * sizeof(*pending));
        if (pending == NULL) {
            writes->failed = true;
            return;
        }
        writes->pending = pending;
        writes->capacity = capacity;
    }
    writes->pending[writes->count++] = id;
}

/* Pushes the operands' values; whether one is a place in the local that the
   call takes `inout`, whose value the callee leaves is written back. */
static bool push_operands(Writes *writes, BoneIrSlice operands) {
    const BoneIr *ir = writes->ir;
    for (size_t index = 0; index < operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[operands.offset + index];
        if (operand->access == BONE_ACCESS_EXCLUSIVE
            && rooted_in(ir, operand->value, writes->local)) return true;
        push(writes, operand->value);
    }
    return false;
}

static void push_arms(Writes *writes, BoneIrSlice arms) {
    const BoneIr *ir = writes->ir;
    for (size_t index = 0; index < arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        push(writes, arm->guard);
        push(writes, arm->body);
    }
}

/* Whether the expression itself writes the local; pushes its parts. */
static bool visit(Writes *writes, BoneIrExpressionId id) {
    const BoneIr *ir = writes->ir;
    if (id >= ir->expression_count) return false;
    const BoneIrExpression *expression = &ir->expressions[id];
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) push(writes, place->temporary);
            for (size_t index = 0; index < place->projections.count; ++index) {
                const BoneIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX) push(writes, projection->index);
            }
            return false;
        }
        case BONE_IR_EXPR_UNARY:
            push(writes, expression->as.unary.operand);
            return false;
        case BONE_IR_EXPR_BINARY:
            push(writes, expression->as.binary.left);
            push(writes, expression->as.binary.right);
            return false;
        case BONE_IR_EXPR_CALL:
            if (expression->as.call.kind == BONE_IR_CALL_CALLBACK
                || expression->as.call.kind == BONE_IR_CALL_CAPABILITY) {
                push(writes, expression->as.call.callee);
            }
            if (expression->as.call.kind == BONE_IR_CALL_METHOD) {
                if (expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE
                    && rooted_in(ir, expression->as.call.receiver, writes->local)) return true;
                push(writes, expression->as.call.receiver);
            }
            return push_operands(writes, expression->as.call.operands);
        case BONE_IR_EXPR_BOUND_OPERATION:
            push(writes, expression->as.operation.receiver);
            return false;
        case BONE_IR_EXPR_RECORD:
            push(writes, expression->as.record.base);
            return push_operands(writes, expression->as.record.fields);
        case BONE_IR_EXPR_TUPLE:
            return push_operands(writes, expression->as.tuple.operands);
        case BONE_IR_EXPR_COLLECTION:
            return push_operands(writes, expression->as.collection.operands);
        case BONE_IR_EXPR_IF:
            push(writes, expression->as.if_expr.condition);
            push(writes, expression->as.if_expr.then_branch);
            push(writes, expression->as.if_expr.else_branch);
            return false;
        case BONE_IR_EXPR_MATCH:
            push(writes, expression->as.match_expr.scrutinee);
            push_arms(writes, expression->as.match_expr.arms);
            return false;
        case BONE_IR_EXPR_TRY:
            push(writes, expression->as.try_expr.call);
            push_arms(writes, expression->as.try_expr.arms);
            return false;
        case BONE_IR_EXPR_ITERATION:
            push(writes, expression->as.iteration.source);
            push(writes, expression->as.iteration.range_end);
            push(writes, expression->as.iteration.body);
            return false;
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
                    expression->as.block.statements.offset + index]];
                if (statement->kind == BONE_IR_STATEMENT_ASSIGNMENT) {
                    if (rooted_in(ir, statement->target, writes->local)) return true;
                    push(writes, statement->target);
                }
                push(writes, statement->condition);
                push(writes, statement->else_block);
                push(writes, statement->expression);
            }
            return false;
        default: return false;
    }
}

bool bone_ir_expression_assigns(const BoneIr *ir, BoneIrExpressionId expression,
    BoneIrLocalId local, bool *failed) {
    Writes writes = {.ir = ir, .local = local};
    push(&writes, expression);
    bool assigns = false;
    while (!assigns && !writes.failed && writes.count != 0) {
        assigns = visit(&writes, writes.pending[--writes.count]);
    }
    free(writes.pending);
    if (writes.failed && failed != NULL) *failed = true;
    return assigns || writes.failed;
}
