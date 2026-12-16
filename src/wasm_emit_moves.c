#include "wasm_emit_internal.h"

#include <stdlib.h>

/*
 * Last uses of locals. A read of a local that nothing reads after it can take
 * the local's reference instead of adding one, leaving 0 in the local, which
 * every later release ignores. Then `state = step(state)` hands `step` the
 * only reference, and `step` can change the value in place.
 *
 * The rule is syntactic and errs toward no move. In a block, a read of a
 * local is its last use when it is the only mention of the local in its
 * statement, no statement after it in the block mentions the local, the
 * local's life ends with the block (it is bound in the block, by the arm or
 * loop the block is the body of, or is a parameter and the block is the
 * function's body), and no loop inside the statement can run it twice. And
 * in `x = e`, a read of `x` that is the only mention of `x` in `e` is a last
 * use when `e` contains no `break` or `continue`, since `x` is overwritten
 * once `e` has a value, and nothing can read `x` if `e` leaves the function.
 * A mention is anything that names the local: a read, a place written, an
 * `inout` argument.
 */

typedef struct {
    const BoneIr *ir;
    BoneWasmMoves *moves;
    bool failed;
} Analysis;

typedef struct {
    BoneIrLocalId local;
    /* Mentions found so far, and the last one: its expression, and whether
       it is a whole-local read outside any loop. */
    size_t count;
    BoneIrExpressionId mention;
    bool movable;
    /* A `break` or `continue` was found. */
    bool jumps;
} Mentions;

static void add_move(Analysis *analysis, BoneIrExpressionId id) {
    BoneWasmMoves *moves = analysis->moves;
    if (moves->count == moves->capacity) {
        size_t capacity = moves->capacity == 0 ? 8 : moves->capacity * 2;
        BoneIrExpressionId *grown = realloc(moves->ids, capacity * sizeof(*grown));
        if (grown == NULL) {
            analysis->failed = true;
            return;
        }
        moves->ids = grown;
        moves->capacity = capacity;
    }
    moves->ids[moves->count++] = id;
}

/* Too deep to look at is treated as many mentions. */
enum { MAX_DEPTH = 512 };

static void mentions_in(const BoneIr *ir, BoneIrExpressionId id, Mentions *found,
    bool looped, size_t depth);
static void place_mentions(const BoneIr *ir, BoneIrExpressionId id, Mentions *found,
    bool looped, size_t depth);

static void mentions_in_statement(const BoneIr *ir, BoneIrStatementId id, Mentions *found,
    bool looped, size_t depth) {
    const BoneIrStatement *statement = &ir->statements[id];
    if (statement->kind == BONE_IR_STATEMENT_BREAK
        || statement->kind == BONE_IR_STATEMENT_CONTINUE) found->jumps = true;
    bool loop = statement->kind == BONE_IR_STATEMENT_LOOP
        || statement->kind == BONE_IR_STATEMENT_WHILE
        || statement->kind == BONE_IR_STATEMENT_FOR;
    if (statement->target != BONE_IR_NONE) {
        place_mentions(ir, statement->target, found, looped || loop, depth + 1);
    }
    BoneIrExpressionId parts[3] = {
        statement->expression, statement->condition, statement->else_block,
    };
    for (size_t index = 0; index < 3; ++index) {
        if (parts[index] != BONE_IR_NONE) {
            mentions_in(ir, parts[index], found, looped || loop, depth + 1);
        }
    }
    for (size_t index = 0; index < statement->loop_obligations.count; ++index) {
        mentions_in(ir, ir->loop_obligations[statement->loop_obligations.offset + index]
            .expression, found, true, depth + 1);
    }
}

/* A mention that is a place written, or passed `inout`, is never a move. */
static void place_mentions(const BoneIr *ir, BoneIrExpressionId id, Mentions *found,
    bool looped, size_t depth) {
    mentions_in(ir, id, found, looped, depth);
    if (found->mention == id) found->movable = false;
}

static void mentions_in_operands(const BoneIr *ir, BoneIrSlice operands, Mentions *found,
    bool looped, size_t depth) {
    for (size_t index = 0; index < operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[operands.offset + index];
        if (operand->access == BONE_ACCESS_EXCLUSIVE) {
            place_mentions(ir, operand->value, found, looped, depth);
        } else {
            mentions_in(ir, operand->value, found, looped, depth);
        }
    }
}

static void mentions_in_arms(const BoneIr *ir, BoneIrSlice arms, Mentions *found,
    bool looped, size_t depth) {
    for (size_t index = 0; index < arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        if (arm->guard != BONE_IR_NONE) mentions_in(ir, arm->guard, found, looped, depth);
        mentions_in(ir, arm->body, found, looped, depth);
    }
}

static void mentions_in(const BoneIr *ir, BoneIrExpressionId id, Mentions *found,
    bool looped, size_t depth) {
    if (id >= ir->expression_count || depth >= MAX_DEPTH) {
        found->count += 2;
        return;
    }
    const BoneIrExpression *expression = &ir->expressions[id];
    ++depth;
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                mentions_in(ir, place->temporary, found, looped, depth);
            } else if (place->local == found->local) {
                ++found->count;
                found->mention = id;
                found->movable = !looped && place->projections.count == 0;
            }
            for (size_t index = 0; index < place->projections.count; ++index) {
                const BoneIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX) {
                    mentions_in(ir, projection->index, found, looped, depth);
                }
            }
            return;
        }
        case BONE_IR_EXPR_UNARY:
            mentions_in(ir, expression->as.unary.operand, found, looped, depth);
            return;
        case BONE_IR_EXPR_BINARY:
            mentions_in(ir, expression->as.binary.left, found, looped, depth);
            mentions_in(ir, expression->as.binary.right, found, looped, depth);
            return;
        case BONE_IR_EXPR_CALL:
            if (expression->as.call.callee != BONE_IR_NONE) {
                mentions_in(ir, expression->as.call.callee, found, looped, depth);
            }
            if (expression->as.call.receiver != BONE_IR_NONE
                && expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE) {
                place_mentions(ir, expression->as.call.receiver, found, looped, depth);
            } else if (expression->as.call.receiver != BONE_IR_NONE) {
                mentions_in(ir, expression->as.call.receiver, found, looped, depth);
            }
            mentions_in_operands(ir, expression->as.call.operands, found, looped, depth);
            return;
        case BONE_IR_EXPR_BOUND_OPERATION:
            mentions_in(ir, expression->as.operation.receiver, found, looped, depth);
            return;
        case BONE_IR_EXPR_LAMBDA:
            /* A lambda copies what it captures, and holds the copy. */
            for (size_t index = 0; index < expression->as.lambda.captures.count; ++index) {
                if (ir->roots[expression->as.lambda.captures.offset + index] != found->local) {
                    continue;
                }
                ++found->count;
                found->mention = id;
                found->movable = false;
            }
            return;
        case BONE_IR_EXPR_RECORD:
            if (expression->as.record.base != BONE_IR_NONE) {
                mentions_in(ir, expression->as.record.base, found, looped, depth);
            }
            mentions_in_operands(ir, expression->as.record.fields, found, looped, depth);
            return;
        case BONE_IR_EXPR_TUPLE:
            mentions_in_operands(ir, expression->as.tuple.operands, found, looped, depth);
            return;
        case BONE_IR_EXPR_COLLECTION:
            mentions_in_operands(ir, expression->as.collection.operands, found, looped, depth);
            return;
        case BONE_IR_EXPR_ITERATION:
            mentions_in(ir, expression->as.iteration.source, found, true, depth);
            if (expression->as.iteration.range_end != BONE_IR_NONE) {
                mentions_in(ir, expression->as.iteration.range_end, found, true, depth);
            }
            mentions_in(ir, expression->as.iteration.body, found, true, depth);
            return;
        case BONE_IR_EXPR_IF:
            mentions_in(ir, expression->as.if_expr.condition, found, looped, depth);
            mentions_in(ir, expression->as.if_expr.then_branch, found, looped, depth);
            if (expression->as.if_expr.else_branch != BONE_IR_NONE) {
                mentions_in(ir, expression->as.if_expr.else_branch, found, looped, depth);
            }
            return;
        case BONE_IR_EXPR_MATCH:
            mentions_in(ir, expression->as.match_expr.scrutinee, found, looped, depth);
            mentions_in_arms(ir, expression->as.match_expr.arms, found, looped, depth);
            return;
        case BONE_IR_EXPR_TRY:
            mentions_in(ir, expression->as.try_expr.call, found, looped, depth);
            mentions_in_arms(ir, expression->as.try_expr.arms, found, looped, depth);
            return;
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                mentions_in_statement(ir,
                    ir->statement_ids[expression->as.block.statements.offset + index], found,
                    looped, depth);
            }
            return;
        default: return;
    }
}

static Mentions statement_mentions(const BoneIr *ir, BoneIrStatementId id,
    BoneIrLocalId local) {
    Mentions found = {.local = local};
    mentions_in_statement(ir, id, &found, false, 0);
    return found;
}

/* The local `x` that `x = e` assigns as a whole, or BONE_IR_NONE. */
static BoneIrLocalId whole_assignment(const BoneIr *ir, const BoneIrStatement *statement) {
    if (statement->kind != BONE_IR_STATEMENT_ASSIGNMENT
        || statement->operator_kind != BONE_TOKEN_EQUAL) return BONE_IR_NONE;
    const BoneIrExpression *target = &ir->expressions[statement->target];
    if (target->kind != BONE_IR_EXPR_PLACE) return BONE_IR_NONE;
    const BoneIrPlace *place = &ir->places[target->as.place];
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) {
        return BONE_IR_NONE;
    }
    return place->local;
}

/* The last use of `local` among a block's statements, whose end ends its life. */
static void last_use(Analysis *analysis, BoneIrSlice statements, BoneIrLocalId local) {
    for (size_t index = statements.count; index != 0; --index) {
        Mentions found = statement_mentions(analysis->ir,
            analysis->ir->statement_ids[statements.offset + index - 1], local);
        if (found.count == 0) continue;
        if (found.count == 1 && found.movable) add_move(analysis, found.mention);
        return;
    }
}

static void analyze(Analysis *analysis, BoneIrExpressionId id, BoneIrSlice ending,
    BoneIrSlice parameters, size_t depth);

static void analyze_operands(Analysis *analysis, BoneIrSlice operands, size_t depth) {
    for (size_t index = 0; index < operands.count; ++index) {
        analyze(analysis, analysis->ir->operands[operands.offset + index].value,
            (BoneIrSlice){0}, (BoneIrSlice){0}, depth);
    }
}

static void analyze_arms(Analysis *analysis, BoneIrSlice arms, size_t depth) {
    const BoneIr *ir = analysis->ir;
    for (size_t index = 0; index < arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        if (arm->guard != BONE_IR_NONE) {
            analyze(analysis, arm->guard, (BoneIrSlice){0}, (BoneIrSlice){0}, depth);
        }
        analyze(analysis, arm->body, arm->cleanup, (BoneIrSlice){0}, depth);
    }
}

static void analyze_block(Analysis *analysis, const BoneIrExpression *block,
    BoneIrSlice ending, BoneIrSlice parameters, size_t depth) {
    const BoneIr *ir = analysis->ir;
    BoneIrSlice statements = block->as.block.statements;
    BoneIrSlice cleanup = block->as.block.cleanup;
    for (size_t index = 0; index < cleanup.count; ++index) {
        last_use(analysis, statements, ir->cleanup_locals[cleanup.offset + index]);
    }
    for (size_t index = 0; index < ending.count; ++index) {
        last_use(analysis, statements, ir->cleanup_locals[ending.offset + index]);
    }
    for (size_t index = 0; index < parameters.count; ++index) {
        last_use(analysis, statements, ir->roots[parameters.offset + index]);
    }
    for (size_t index = 0; index < statements.count; ++index) {
        const BoneIrStatement *statement
            = &ir->statements[ir->statement_ids[statements.offset + index]];
        BoneIrLocalId assigned = whole_assignment(ir, statement);
        if (assigned != BONE_IR_NONE) {
            Mentions found = {.local = assigned};
            mentions_in(ir, statement->expression, &found, false, 0);
            if (found.count == 1 && found.movable && !found.jumps) {
                add_move(analysis, found.mention);
            }
        }
        BoneIrExpressionId parts[4] = {
            statement->target, statement->expression, statement->condition,
            statement->else_block,
        };
        for (size_t part = 0; part < 4; ++part) {
            if (parts[part] != BONE_IR_NONE) {
                analyze(analysis, parts[part], (BoneIrSlice){0}, (BoneIrSlice){0}, depth);
            }
        }
    }
}

/* Finds the moves in every block of an expression. A block that is the body
   of an arm or a loop also ends the life of what `ending` lists, and the
   function's body that of the parameters. */
static void analyze(Analysis *analysis, BoneIrExpressionId id, BoneIrSlice ending,
    BoneIrSlice parameters, size_t depth) {
    const BoneIr *ir = analysis->ir;
    if (id >= ir->expression_count || depth >= MAX_DEPTH) return;
    const BoneIrExpression *expression = &ir->expressions[id];
    ++depth;
    BoneIrSlice none = {0};
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                analyze(analysis, place->temporary, none, none, depth);
            }
            for (size_t index = 0; index < place->projections.count; ++index) {
                const BoneIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX) {
                    analyze(analysis, projection->index, none, none, depth);
                }
            }
            return;
        }
        case BONE_IR_EXPR_UNARY:
            analyze(analysis, expression->as.unary.operand, none, none, depth);
            return;
        case BONE_IR_EXPR_BINARY:
            analyze(analysis, expression->as.binary.left, none, none, depth);
            analyze(analysis, expression->as.binary.right, none, none, depth);
            return;
        case BONE_IR_EXPR_CALL:
            if (expression->as.call.callee != BONE_IR_NONE) {
                analyze(analysis, expression->as.call.callee, none, none, depth);
            }
            if (expression->as.call.receiver != BONE_IR_NONE) {
                analyze(analysis, expression->as.call.receiver, none, none, depth);
            }
            analyze_operands(analysis, expression->as.call.operands, depth);
            return;
        case BONE_IR_EXPR_BOUND_OPERATION:
            analyze(analysis, expression->as.operation.receiver, none, none, depth);
            return;
        case BONE_IR_EXPR_RECORD:
            if (expression->as.record.base != BONE_IR_NONE) {
                analyze(analysis, expression->as.record.base, none, none, depth);
            }
            analyze_operands(analysis, expression->as.record.fields, depth);
            return;
        case BONE_IR_EXPR_TUPLE: analyze_operands(analysis, expression->as.tuple.operands, depth);
            return;
        case BONE_IR_EXPR_COLLECTION:
            analyze_operands(analysis, expression->as.collection.operands, depth);
            return;
        case BONE_IR_EXPR_ITERATION:
            analyze(analysis, expression->as.iteration.source, none, none, depth);
            if (expression->as.iteration.range_end != BONE_IR_NONE) {
                analyze(analysis, expression->as.iteration.range_end, none, none, depth);
            }
            analyze(analysis, expression->as.iteration.body, expression->as.iteration.cleanup,
                none, depth);
            return;
        case BONE_IR_EXPR_IF:
            analyze(analysis, expression->as.if_expr.condition, none, none, depth);
            analyze(analysis, expression->as.if_expr.then_branch, none, none, depth);
            if (expression->as.if_expr.else_branch != BONE_IR_NONE) {
                analyze(analysis, expression->as.if_expr.else_branch, none, none, depth);
            }
            return;
        case BONE_IR_EXPR_MATCH:
            analyze(analysis, expression->as.match_expr.scrutinee, none, none, depth);
            analyze_arms(analysis, expression->as.match_expr.arms, depth);
            return;
        case BONE_IR_EXPR_TRY:
            analyze(analysis, expression->as.try_expr.call, none, none, depth);
            analyze_arms(analysis, expression->as.try_expr.arms, depth);
            return;
        case BONE_IR_EXPR_BLOCK:
            analyze_block(analysis, expression, ending, parameters, depth);
            return;
        default: return;
    }
}

static int compare_ids(const void *left, const void *right) {
    BoneIrExpressionId a = *(const BoneIrExpressionId *)left;
    BoneIrExpressionId b = *(const BoneIrExpressionId *)right;
    return (a > b) - (a < b);
}

/* Whether the callable's parameters may be owned: a plain function with a
   body whose `ensures` clauses, which read the parameters as they were
   passed, do not need them kept. */
static bool may_own_parameters(const BoneIr *ir, const BoneIrCallable *callable) {
    if (callable->body == BONE_IR_NONE || callable->receiver != BONE_IR_NONE
        || callable->requirement != BONE_IR_NONE
        || ir->definitions[callable->owner].kind != BONE_IR_DEFINITION_FUNCTION) return false;
    for (size_t index = 0; index < callable->contracts.count; ++index) {
        if (ir->obligations[ir->obligation_ids[callable->contracts.offset + index]].kind
            == BONE_CONTRACT_ENSURES) return false;
    }
    return true;
}

const BoneWasmMoves *bone_wasm_moves(BoneWasmEmitter *emitter, BoneIrCallableId callable) {
    const BoneIr *ir = emitter->ir;
    if (emitter->moves == NULL) {
        emitter->moves = calloc(ir->callable_count + 1, sizeof(*emitter->moves));
        if (emitter->moves == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return NULL;
        }
    }
    BoneWasmMoves *moves = &emitter->moves[callable];
    if (moves->analyzed) return moves;
    moves->analyzed = true;
    const BoneIrCallable *entry = &ir->callables[callable];
    if (entry->body == BONE_IR_NONE) return moves;
    bool own = may_own_parameters(ir, entry);
    Analysis analysis = {.ir = ir, .moves = moves};
    analyze(&analysis, entry->body, (BoneIrSlice){0},
        own ? entry->parameters : (BoneIrSlice){0}, 0);
    if (analysis.failed) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        moves->count = 0;
        return moves;
    }
    qsort(moves->ids, moves->count, sizeof(*moves->ids), compare_ids);
    if (!own) return moves;
    moves->owned = calloc(entry->parameters.count + 1, sizeof(*moves->owned));
    if (moves->owned == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return moves;
    }
    for (size_t index = 0; index < moves->count; ++index) {
        const BoneIrPlace *place = &ir->places[ir->expressions[moves->ids[index]].as.place];
        for (size_t parameter = 0; parameter < entry->parameters.count; ++parameter) {
            BoneIrLocalId local = ir->roots[entry->parameters.offset + parameter];
            if (place->local == local && ir->locals[local].access != BONE_ACCESS_EXCLUSIVE) {
                moves->owned[parameter] = true;
            }
        }
    }
    return moves;
}

bool bone_wasm_is_move(BoneWasmEmitter *emitter, BoneIrCallableId callable,
    BoneIrExpressionId id) {
    const BoneWasmMoves *moves = bone_wasm_moves(emitter, callable);
    return moves != NULL && moves->count != 0
        && bsearch(&id, moves->ids, moves->count, sizeof(*moves->ids), compare_ids) != NULL;
}

bool bone_wasm_parameter_owned(BoneWasmEmitter *emitter, BoneIrCallableId callable,
    size_t parameter) {
    const BoneWasmMoves *moves = bone_wasm_moves(emitter, callable);
    return moves != NULL && moves->owned != NULL
        && parameter < emitter->ir->callables[callable].parameters.count
        && moves->owned[parameter];
}

void bone_wasm_moves_free(BoneWasmEmitter *emitter) {
    if (emitter->moves == NULL) return;
    for (size_t index = 0; index <= emitter->ir->callable_count; ++index) {
        free(emitter->moves[index].ids);
        free(emitter->moves[index].owned);
    }
    free(emitter->moves);
    emitter->moves = NULL;
}
