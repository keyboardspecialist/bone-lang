#include "sol/ir.h"

/*
 * Whether evaluating an expression can change what a local holds: by an
 * assignment statement whose target is a place in the local, or by a call
 * that takes a place in it as an `inout` argument. Nothing else can: a
 * callee reaches a caller's local only through such an argument. The answer
 * is static and errs toward yes.
 */

static bool expression_assigns(const SolIr *ir, SolIrExpressionId id, SolIrLocalId local,
    size_t depth);

/* Whether the expression is a place in the local. */
static bool rooted_in(const SolIr *ir, SolIrExpressionId id, SolIrLocalId local) {
    if (id >= ir->expression_count || ir->expressions[id].kind != SOL_IR_EXPR_PLACE) {
        return false;
    }
    const SolIrPlace *place = &ir->places[ir->expressions[id].as.place];
    return place->root_kind == SOL_IR_PLACE_ROOT_LOCAL && place->local == local;
}

static bool operands_assign(const SolIr *ir, SolIrSlice operands, SolIrLocalId local,
    size_t depth) {
    for (size_t index = 0; index < operands.count; ++index) {
        const SolIrOperand *operand = &ir->operands[operands.offset + index];
        /* What the callee leaves in an `inout` argument is written back. */
        if (operand->access == SOL_ACCESS_EXCLUSIVE && rooted_in(ir, operand->value, local)) {
            return true;
        }
        if (expression_assigns(ir, operand->value, local, depth)) return true;
    }
    return false;
}

static bool arms_assign(const SolIr *ir, SolIrSlice arms, SolIrLocalId local, size_t depth) {
    for (size_t index = 0; index < arms.count; ++index) {
        const SolIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        if ((arm->guard != SOL_IR_NONE && expression_assigns(ir, arm->guard, local, depth))
            || expression_assigns(ir, arm->body, local, depth)) return true;
    }
    return false;
}

static bool expression_assigns(const SolIr *ir, SolIrExpressionId id, SolIrLocalId local,
    size_t depth) {
    if (id >= ir->expression_count || depth >= 256) return id < ir->expression_count;
    const SolIrExpression *expression = &ir->expressions[id];
#define ASSIGNS(child) expression_assigns(ir, (child), local, depth + 1)
    switch (expression->kind) {
        case SOL_IR_EXPR_PLACE: {
            const SolIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY
                && ASSIGNS(place->temporary)) return true;
            for (size_t index = 0; index < place->projections.count; ++index) {
                const SolIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == SOL_IR_PROJECTION_INDEX
                    && ASSIGNS(projection->index)) return true;
            }
            return false;
        }
        case SOL_IR_EXPR_UNARY: return ASSIGNS(expression->as.unary.operand);
        case SOL_IR_EXPR_BINARY:
            return ASSIGNS(expression->as.binary.left) || ASSIGNS(expression->as.binary.right);
        case SOL_IR_EXPR_CALL:
            return ((expression->as.call.kind == SOL_IR_CALL_CALLBACK
                        || expression->as.call.kind == SOL_IR_CALL_CAPABILITY)
                    && ASSIGNS(expression->as.call.callee))
                || (expression->as.call.kind == SOL_IR_CALL_METHOD
                    && (ASSIGNS(expression->as.call.receiver)
                        || (expression->as.call.receiver_access == SOL_ACCESS_EXCLUSIVE
                            && rooted_in(ir, expression->as.call.receiver, local))))
                || operands_assign(ir, expression->as.call.operands, local, depth + 1);
        case SOL_IR_EXPR_BOUND_OPERATION: return ASSIGNS(expression->as.operation.receiver);
        case SOL_IR_EXPR_RECORD:
            return (expression->as.record.base != SOL_IR_NONE
                    && ASSIGNS(expression->as.record.base))
                || operands_assign(ir, expression->as.record.fields, local, depth + 1);
        case SOL_IR_EXPR_TUPLE:
            return operands_assign(ir, expression->as.tuple.operands, local, depth + 1);
        case SOL_IR_EXPR_COLLECTION:
            return operands_assign(ir, expression->as.collection.operands, local, depth + 1);
        case SOL_IR_EXPR_IF:
            return ASSIGNS(expression->as.if_expr.condition)
                || ASSIGNS(expression->as.if_expr.then_branch)
                || (expression->as.if_expr.else_branch != SOL_IR_NONE
                    && ASSIGNS(expression->as.if_expr.else_branch));
        case SOL_IR_EXPR_MATCH:
            return ASSIGNS(expression->as.match_expr.scrutinee)
                || arms_assign(ir, expression->as.match_expr.arms, local, depth + 1);
        case SOL_IR_EXPR_TRY:
            return ASSIGNS(expression->as.try_expr.call)
                || arms_assign(ir, expression->as.try_expr.arms, local, depth + 1);
        case SOL_IR_EXPR_HANDLE:
            return ASSIGNS(expression->as.handler.authority)
                || ASSIGNS(expression->as.handler.provider)
                || ASSIGNS(expression->as.handler.body);
        case SOL_IR_EXPR_ITERATION:
            return ASSIGNS(expression->as.iteration.source)
                || (expression->as.iteration.range_end != SOL_IR_NONE
                    && ASSIGNS(expression->as.iteration.range_end))
                || ASSIGNS(expression->as.iteration.body);
        case SOL_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                const SolIrStatement *statement = &ir->statements[ir->statement_ids[
                    expression->as.block.statements.offset + index]];
                if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT) {
                    if (rooted_in(ir, statement->target, local)
                        || ASSIGNS(statement->target)) return true;
                }
                if ((statement->condition != SOL_IR_NONE && ASSIGNS(statement->condition))
                    || (statement->expression != SOL_IR_NONE
                        && ASSIGNS(statement->expression))) return true;
            }
            return false;
        default: return false;
    }
#undef ASSIGNS
}

bool sol_ir_expression_assigns(const SolIr *ir, SolIrExpressionId expression,
    SolIrLocalId local) {
    return expression_assigns(ir, expression, local, 0);
}
