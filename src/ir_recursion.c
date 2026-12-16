#include "bone/ir.h"

#include <stdlib.h>
#include <string.h>

/*
 * Recursion (specification, Recursion). The call graph has a node for every
 * callable, each lambda included, and one after them for the predicate of
 * each refined type, in the order of the definitions, and an edge from a
 * callable to each callable its body, its contracts or its loop clauses may
 * call, and from a predicate to each its predicate and its error may call:
 *   - a direct call, and a method call whose implementation is known;
 *   - a method call through a type parameter: every implementation of that
 *     trait method;
 *   - a capability operation with a body, and a call through an interface:
 *     every capability's operation that implements the interface's;
 *   - naming a function as a value;
 *   - taking a capability operation with a body as a value, other than as
 *     the callee of a call, and through an interface every operation with a
 *     body that implements it: like naming a function;
 *   - a call through a name known to hold a lambda (a `let` bound to a
 *     lambda, or a name a lambda captures from one): that lambda;
 *   - a call through a function value whose type's row is the effect-row
 *     parameter of the callable making it (an open callback): none;
 *   - any other call through a function value: every function named as a
 *     value anywhere in the program, every operation taken as a value and
 *     every lambda, whose type matches the type of the value called (see
 *     types_match);
 *   - a construction of a refined type, or a record update of one: its
 *     predicate; and from an entry point, the predicate of each refined
 *     type, not generic, that a value of a data parameter's type can hold,
 *     since the program checks those arguments before the body runs.
 * Creating a lambda adds no edge, except where an open callback may hold
 * it (below): every other way it can run has an edge from the code that
 * calls it.
 *
 * Why an open callback needs no edge. Its value can only be one the caller
 * was given for a parameter of the row's type, since the row parameter
 * occurs in no result type and in no type argument, or a lambda whose row
 * is the row parameter, created by the callable itself. So the callable
 * that chose the value is on the call stack, below the call. It passed,
 * for that parameter, or created, one of:
 *   - a lambda, or a name known to hold one: it has an edge to the lambda,
 *     placed where the lambda is passed, or where it is created when its
 *     row is the row parameter;
 *   - a function's name, an operation taken as a value, or a `let` bound
 *     to one of those, also where a lambda captures that `let`: it has the
 *     naming edge;
 *   - an open callback of its own: the argument repeats one level down;
 *   - anything else: it gets the edges of a call through a function value
 *     of the type of the value passed (see passes_callbacks).
 * Any infinite chain of calls through open callbacks therefore runs through
 * an edge of the graph from the callable that chose the value to what the
 * value calls, and lies on a cycle of the graph.
 *
 * A callable is recursive when it lies on a cycle of that graph. A lambda
 * has no measure: a cycle of lambdas alone, one of the graph with only the
 * edges from a lambda to a lambda, is an error at the function whose body
 * contains them, unless it declares `diverge`. Every function on a cycle
 * needs a `decreases` measure or the `diverge` effect, unless the cycle
 * recurses only on parts of a parameter: then no call along the cycle
 * passes a larger value, the calls that may pass one no smaller form no
 * cycle of their own, and values are finite. A cycle through a lambda never
 * does, since a lambda is called through a value. A predicate has no
 * measure and cannot declare `diverge`, and is reached by a construction,
 * not by a call with arguments: a cycle through one is an error at its
 * refined type, and no other error is reported on it. A wrapper's source is a
 * strict part of the wrapper, so a wrapper's operation that calls an
 * operation on its source recurses on a part of `Self`.
 */

typedef struct {
    BoneIrCallableId from;
    BoneIrCallableId to;
    /* The call, when its arguments can be inspected; BONE_IR_NONE for a
       function named as a value and a call through a value. */
    BoneIrExpressionId call;
    /* Made by a contract (requires, ensures, fails): a measure does not
       bound it, since a measure is checked on calls from bodies. */
    bool contract;
} Edge;

/* A callable a call through a function value may run: a function named as a
   value, an operation taken as one, or a lambda, with the type of that
   value. */
typedef struct {
    BoneIrCallableId callable;
    BoneIrTypeId type;
} Holder;

/* A call through a function value whose calls the graph does not have, made
   by `from`, of a value of `type`. */
typedef struct {
    BoneIrCallableId from;
    BoneIrTypeId type;
    bool contract;
} ValueCall;

typedef struct {
    const BoneIr *ir;
    /* The node whose edges are being collected: a callable, or a refined
       type's predicate. */
    size_t from;
    /* Per definition: the node of its predicate when it is a refined type,
       else BONE_IR_NONE; and the number of nodes. */
    const size_t *predicate_node;
    size_t nodes;
    /* Per local: the expression an immutable `let` binds it to, or
       BONE_IR_NONE. */
    const BoneIrExpressionId *initializers;
    /* Per local: for a lambda's capture, the local of the body around the
       lambda it copies, or BONE_IR_NONE. */
    BoneIrLocalId *copies;
    Edge *edges;
    size_t count;
    size_t capacity;
    Holder *holders;
    size_t holder_count;
    size_t holder_capacity;
    ValueCall *value_calls;
    size_t value_call_count;
    size_t value_call_capacity;
    bool in_contract;
    bool failed;
} Graph;

typedef void (*Visit)(void *context, BoneIrExpressionId expression);

/* The expressions still to visit in a walk. */
typedef struct {
    BoneIrExpressionId *items;
    size_t count;
    size_t capacity;
    bool failed;
} Pending;

static void push(Pending *pending, BoneIrExpressionId id) {
    if (id == BONE_IR_NONE || pending->failed) return;
    if (pending->count == pending->capacity) {
        size_t capacity = pending->capacity == 0 ? 64 : pending->capacity * 2;
        BoneIrExpressionId *items = realloc(pending->items, capacity * sizeof(*items));
        if (items == NULL) {
            pending->failed = true;
            return;
        }
        pending->items = items;
        pending->capacity = capacity;
    }
    pending->items[pending->count++] = id;
}

static void push_operands(const BoneIr *ir, Pending *pending, BoneIrSlice operands) {
    for (size_t index = 0; index < operands.count; ++index) {
        push(pending, ir->operands[operands.offset + index].value);
    }
}

static void push_arms(const BoneIr *ir, Pending *pending, BoneIrSlice arms) {
    for (size_t index = 0; index < arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        push(pending, arm->guard);
        push(pending, arm->body);
    }
}

/* Pushes what is inside the expression, in the order it is visited. */
static void push_inside(const BoneIr *ir, Pending *pending, const BoneIrExpression *expression) {
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) push(pending, place->temporary);
            for (size_t index = 0; index < place->projections.count; ++index) {
                const BoneIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX) push(pending, projection->index);
            }
            break;
        }
        case BONE_IR_EXPR_UNARY: push(pending, expression->as.unary.operand); break;
        case BONE_IR_EXPR_BINARY:
            push(pending, expression->as.binary.left);
            push(pending, expression->as.binary.right);
            break;
        case BONE_IR_EXPR_CALL: {
            /* The operation a capability call is bound to is called, not
               taken as a value: only its receiver is visited. */
            BoneIrExpressionId callee = expression->as.call.callee;
            if (expression->as.call.kind == BONE_IR_CALL_CAPABILITY && callee < ir->expression_count
                && ir->expressions[callee].kind == BONE_IR_EXPR_BOUND_OPERATION) {
                push(pending, ir->expressions[callee].as.operation.receiver);
            } else if (expression->as.call.kind == BONE_IR_CALL_CALLBACK
                || expression->as.call.kind == BONE_IR_CALL_CAPABILITY) {
                push(pending, callee);
            }
            if (expression->as.call.kind == BONE_IR_CALL_METHOD) {
                push(pending, expression->as.call.receiver);
            }
            push_operands(ir, pending, expression->as.call.operands);
            break;
        }
        case BONE_IR_EXPR_BOUND_OPERATION: push(pending, expression->as.operation.receiver); break;
        case BONE_IR_EXPR_RECORD:
            push(pending, expression->as.record.base);
            push_operands(ir, pending, expression->as.record.fields);
            break;
        case BONE_IR_EXPR_TUPLE: push_operands(ir, pending, expression->as.tuple.operands); break;
        case BONE_IR_EXPR_COLLECTION:
            push_operands(ir, pending, expression->as.collection.operands);
            break;
        case BONE_IR_EXPR_IF:
            push(pending, expression->as.if_expr.condition);
            push(pending, expression->as.if_expr.then_branch);
            push(pending, expression->as.if_expr.else_branch);
            break;
        case BONE_IR_EXPR_MATCH:
            push(pending, expression->as.match_expr.scrutinee);
            push_arms(ir, pending, expression->as.match_expr.arms);
            break;
        case BONE_IR_EXPR_TRY:
            push(pending, expression->as.try_expr.call);
            push_arms(ir, pending, expression->as.try_expr.arms);
            break;
        case BONE_IR_EXPR_ITERATION:
            push(pending, expression->as.iteration.source);
            push(pending, expression->as.iteration.range_end);
            push(pending, expression->as.iteration.body);
            break;
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
                    expression->as.block.statements.offset + index]];
                push(pending, statement->target);
                push(pending, statement->condition);
                push(pending, statement->expression);
                push(pending, statement->else_block);
                for (size_t clause = 0; clause < statement->loop_obligations.count; ++clause) {
                    push(pending, ir->loop_obligations[
                        statement->loop_obligations.offset + clause].expression);
                }
            }
            break;
        default: break;
    }
}

/* Visits the expression and everything inside it, outer before inner and in
   order, to any depth; false when memory runs out. */
static bool walk(const BoneIr *ir, BoneIrExpressionId id, Visit visit, void *context) {
    Pending pending = {0};
    push(&pending, id);
    while (pending.count != 0 && !pending.failed) {
        BoneIrExpressionId next = pending.items[--pending.count];
        if (next >= ir->expression_count) continue;
        visit(context, next);
        size_t mark = pending.count;
        push_inside(ir, &pending, &ir->expressions[next]);
        /* The stack takes the last first, so what is inside is reversed. */
        for (size_t low = mark, high = pending.count; !pending.failed && low + 1 < high;) {
            BoneIrExpressionId swap = pending.items[low];
            pending.items[low++] = pending.items[--high];
            pending.items[high] = swap;
        }
    }
    free(pending.items);
    return !pending.failed;
}

static void add_edge(Graph *graph, size_t to, BoneIrExpressionId call) {
    if (graph->failed || to >= graph->nodes) return;
    if (graph->count == graph->capacity) {
        size_t capacity = graph->capacity == 0 ? 64 : graph->capacity * 2;
        Edge *edges = realloc(graph->edges, capacity * sizeof(*edges));
        if (edges == NULL) {
            graph->failed = true;
            return;
        }
        graph->edges = edges;
        graph->capacity = capacity;
    }
    graph->edges[graph->count++] = (Edge){
        .from = graph->from, .to = to, .call = call, .contract = graph->in_contract,
    };
}

/* Makes room for one more item in an array that grows by doubling. */
static bool reserve(void **items, size_t count, size_t *capacity, size_t size) {
    if (count < *capacity) return true;
    size_t grown = *capacity == 0 ? 64 : *capacity * 2;
    void *larger = realloc(*items, grown * size);
    if (larger == NULL) return false;
    *items = larger;
    *capacity = grown;
    return true;
}

static void add_holder(Graph *graph, BoneIrCallableId callable, BoneIrTypeId type) {
    if (graph->failed) return;
    if (!reserve((void **)&graph->holders, graph->holder_count, &graph->holder_capacity,
            sizeof(*graph->holders))) {
        graph->failed = true;
        return;
    }
    graph->holders[graph->holder_count++] = (Holder){.callable = callable, .type = type};
}

static void add_value_call(Graph *graph, BoneIrTypeId type) {
    if (graph->failed) return;
    if (!reserve((void **)&graph->value_calls, graph->value_call_count,
            &graph->value_call_capacity, sizeof(*graph->value_calls))) {
        graph->failed = true;
        return;
    }
    graph->value_calls[graph->value_call_count++] = (ValueCall){
        .from = graph->from, .type = type, .contract = graph->in_contract,
    };
}

/* The parameters, their modes and the result of a function type: a
   signature, or a function's own type, read from its callable. */
typedef struct {
    size_t count;
    const BoneIrTypeId *types;
    const BoneAccessMode *accesses;
    const BoneIrLocalId *locals;
    BoneIrTypeId result;
} Signature;

static bool signature_of(const BoneIr *ir, BoneIrTypeId id, Signature *signature) {
    if (id >= ir->type_count || ir->types[id].kind != BONE_IR_TYPE_FUNCTION) return false;
    const BoneIrType *type = &ir->types[id];
    if (type->definition == BONE_IR_NONE) {
        *signature = (Signature){
            .count = type->parameter_count, .types = ir->type_ids + type->parameter_offset,
            .accesses = ir->accesses + type->parameter_access_offset, .result = type->result,
        };
        return true;
    }
    if (type->definition >= ir->definition_count) return false;
    BoneIrCallableId callable = ir->definitions[type->definition].callable;
    if (callable >= ir->callable_count) return false;
    BoneIrSlice parameters = ir->callables[callable].parameters;
    *signature = (Signature){
        .count = parameters.count, .locals = ir->roots + parameters.offset,
        .result = ir->callables[callable].result,
    };
    return true;
}

static BoneIrTypeId parameter_type(const BoneIr *ir, const Signature *signature, size_t index) {
    return signature->locals != NULL ? ir->locals[signature->locals[index]].type
        : signature->types[index];
}

static BoneAccessMode parameter_access(const BoneIr *ir, const Signature *signature,
    size_t index) {
    return signature->locals != NULL ? ir->locals[signature->locals[index]].access
        : signature->accesses[index];
}

/*
 * Whether a value of one type may hold a function of the other
 * (specification, Recursion, "matches"). A type parameter, `Self` and
 * `Never` match any type; two function types match when they have as many
 * parameters, with the same modes, and their parameter and result types
 * match; other types match when they have the same constructor and their
 * arguments match. Effect rows are not compared. The walk ends: a type is
 * no deeper than the source that wrote it.
 */
static bool types_match(const BoneIr *ir, BoneIrTypeId left, BoneIrTypeId right) {
    if (left == right) return true;
    if (left >= ir->type_count || right >= ir->type_count) return true;
    const BoneIrType *a = &ir->types[left];
    const BoneIrType *b = &ir->types[right];
    bool wild_a = a->kind == BONE_IR_TYPE_PARAMETER || a->kind == BONE_IR_TYPE_SELF
        || a->kind == BONE_IR_TYPE_NEVER;
    bool wild_b = b->kind == BONE_IR_TYPE_PARAMETER || b->kind == BONE_IR_TYPE_SELF
        || b->kind == BONE_IR_TYPE_NEVER;
    if (wild_a || wild_b) return true;
    if (a->kind != b->kind) return false;
    if (a->kind == BONE_IR_TYPE_FUNCTION) {
        Signature x;
        Signature y;
        if (!signature_of(ir, left, &x) || !signature_of(ir, right, &y)) return true;
        if (x.count != y.count) return false;
        for (size_t index = 0; index < x.count; ++index) {
            if (parameter_access(ir, &x, index) != parameter_access(ir, &y, index)
                || !types_match(ir, parameter_type(ir, &x, index),
                    parameter_type(ir, &y, index))) return false;
        }
        return types_match(ir, x.result, y.result);
    }
    if (a->kind != BONE_IR_TYPE_NOMINAL && a->kind != BONE_IR_TYPE_TUPLE) return true;
    if (a->definition != b->definition || a->argument_count != b->argument_count) return false;
    for (size_t index = 0; index < a->argument_count; ++index) {
        if (!types_match(ir, ir->type_ids[a->argument_offset + index],
                ir->type_ids[b->argument_offset + index])) return false;
    }
    return true;
}

/* The function a definition expression names as a value, or BONE_IR_NONE. */
static BoneIrCallableId named_function(const BoneIr *ir, const BoneIrExpression *expression) {
    if (expression->kind != BONE_IR_EXPR_DEFINITION
        || expression->as.definition >= ir->definition_count) return BONE_IR_NONE;
    const BoneIrDefinition *definition = &ir->definitions[expression->as.definition];
    return definition->kind == BONE_IR_DEFINITION_FUNCTION ? definition->callable : BONE_IR_NONE;
}

/* Whether a function type's row is an effect-row parameter of the callable. */
static bool open_row(const BoneIr *ir, BoneIrTypeId type, BoneIrCallableId callable) {
    if (type >= ir->type_count || callable >= ir->callable_count) return false;
    BoneIrEffectParameterId parameter = ir->types[type].effect_parameter;
    BoneIrSlice own = ir->callables[callable].effect_parameters;
    return ir->types[type].kind == BONE_IR_TYPE_FUNCTION && parameter != BONE_IR_NONE
        && parameter >= own.offset && parameter - own.offset < own.count;
}

/* The lambda a value holds, when it is known: a lambda, or a name known to
   hold one (a `let` bound to a lambda, or a name a lambda captures from
   one); BONE_IR_NONE otherwise. */
static BoneIrCallableId held_lambda(const Graph *graph, BoneIrExpressionId id) {
    const BoneIr *ir = graph->ir;
    if (id >= ir->expression_count) return BONE_IR_NONE;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_PLACE) {
        const BoneIrPlace *place = &ir->places[expression->as.place];
        if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) {
            return BONE_IR_NONE;
        }
        /* A name a lambda captures is the name it copies. */
        BoneIrLocalId local = place->local;
        while (local < ir->local_count && graph->copies[local] != BONE_IR_NONE) {
            local = graph->copies[local];
        }
        if (local >= ir->local_count || graph->initializers[local] == BONE_IR_NONE) {
            return BONE_IR_NONE;
        }
        expression = &ir->expressions[graph->initializers[local]];
    }
    return expression->kind == BONE_IR_EXPR_LAMBDA ? expression->as.lambda.callable
        : BONE_IR_NONE;
}

/* Whether a value passed for an open callback is one whose calls the graph
   already has, apart from a lambda (see the comment at the top): a
   function's name, a capability operation taken as a value, a `let` bound
   to one of those, also where a lambda captures that `let`, or an open
   callback of the caller's own. */
static bool known_callback(const Graph *graph, BoneIrExpressionId id) {
    const BoneIr *ir = graph->ir;
    if (id >= ir->expression_count) return false;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_PLACE) {
        const BoneIrPlace *place = &ir->places[expression->as.place];
        /* A name a lambda captures is the name it copies. */
        BoneIrLocalId local = place->local;
        while (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && local < ir->local_count
            && graph->copies[local] != BONE_IR_NONE) local = graph->copies[local];
        if (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && place->projections.count == 0
            && local < ir->local_count && graph->initializers[local] != BONE_IR_NONE) {
            expression = &ir->expressions[graph->initializers[local]];
        } else {
            return open_row(ir, expression->type, graph->from);
        }
    }
    return expression->kind == BONE_IR_EXPR_BOUND_OPERATION
        || named_function(ir, expression) != BONE_IR_NONE;
}

/* For each parameter whose type's row is the callee's row parameter: an
   edge to the lambda passed for it, when it is known, or else, when the
   value passed is not one whose calls the graph has, the edges of a call
   through a value of its type. */
static void passes_callbacks(Graph *graph, const BoneIrExpression *call) {
    const BoneIr *ir = graph->ir;
    BoneIrCallableId callee = call->as.call.callable;
    if (callee >= ir->callable_count) return;
    BoneIrSlice parameters = ir->callables[callee].parameters;
    for (size_t index = 0; index < call->as.call.operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[call->as.call.operands.offset + index];
        if (operand->formal >= parameters.count) continue;
        BoneIrLocalId parameter = ir->roots[parameters.offset + operand->formal];
        if (!open_row(ir, ir->locals[parameter].type, callee)) continue;
        BoneIrCallableId lambda = held_lambda(graph, operand->value);
        if (lambda != BONE_IR_NONE) add_edge(graph, lambda, BONE_IR_NONE);
        else if (!known_callback(graph, operand->value)) {
            add_value_call(graph, ir->expressions[operand->value].type);
        }
    }
}

/* A capability operation taken as a value: like a function named as a
   value, it gets a naming edge, and a call through a value of its type may
   run it. Taken through an interface, that holds for every operation of
   that name in the capabilities that implement the interface. Only an
   operation with a body runs one. */
static void name_operation(Graph *graph, BoneIrCallableId operation, BoneIrTypeId type) {
    const BoneIr *ir = graph->ir;
    if (operation >= ir->callable_count) return;
    if (ir->callables[operation].body != BONE_IR_NONE) {
        add_holder(graph, operation, type);
        add_edge(graph, operation, BONE_IR_NONE);
    }
    for (BoneIrCallableId other = 0; other < ir->callable_count; ++other) {
        if (ir->callables[other].kind == BONE_IR_CALLABLE_CAPABILITY
            && ir->callables[other].requirement == operation
            && ir->callables[other].body != BONE_IR_NONE) {
            add_holder(graph, other, type);
            add_edge(graph, other, BONE_IR_NONE);
        }
    }
}

static void collect(void *context, BoneIrExpressionId id) {
    Graph *graph = context;
    const BoneIr *ir = graph->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_LAMBDA) {
        /* A node of its own, whose body is walked as one. Creating it adds
           no edge, unless its row is the effect-row parameter of the
           callable creating it: an open callback of that callable may then
           hold it, and the edge for calling one is placed where its value
           is chosen. */
        if (open_row(ir, expression->type, graph->from)) {
            add_edge(graph, expression->as.lambda.callable, BONE_IR_NONE);
        }
        return;
    }
    BoneIrCallableId named = named_function(ir, expression);
    if (named != BONE_IR_NONE) {
        /* The callee of a direct call is not visited: this is a value. */
        add_holder(graph, named, expression->type);
        add_edge(graph, named, BONE_IR_NONE);
        return;
    }
    if (expression->kind == BONE_IR_EXPR_BOUND_OPERATION) {
        /* The callee of a capability call is not visited: this is a value. */
        name_operation(graph, expression->as.operation.callable, expression->type);
        return;
    }
    if (expression->kind == BONE_IR_EXPR_RECORD) {
        /* An update of a refined value checks its predicate. */
        if (expression->as.record.wrapper < ir->definition_count) {
            add_edge(graph, graph->predicate_node[expression->as.record.wrapper], BONE_IR_NONE);
        }
        return;
    }
    if (expression->kind != BONE_IR_EXPR_CALL) return;
    switch (expression->as.call.kind) {
        case BONE_IR_CALL_DISTINCT_CONSTRUCTOR:
            if (expression->as.call.definition < ir->definition_count) {
                add_edge(graph, graph->predicate_node[expression->as.call.definition],
                    BONE_IR_NONE);
            }
            break;
        case BONE_IR_CALL_FUNCTION:
            add_edge(graph, expression->as.call.callable, id);
            passes_callbacks(graph, expression);
            break;
        case BONE_IR_CALL_CALLBACK: {
            BoneIrExpressionId callee = expression->as.call.callee;
            BoneIrCallableId lambda = held_lambda(graph, callee);
            if (lambda != BONE_IR_NONE) add_edge(graph, lambda, id);
            else if (!open_row(ir, ir->expressions[callee].type, graph->from)) {
                add_value_call(graph, ir->expressions[callee].type);
            }
            break;
        }
        case BONE_IR_CALL_CAPABILITY: {
            /* The operation itself, or through an interface: every
               capability's operation that implements it. */
            BoneIrCallableId operation = expression->as.call.callable;
            if (operation >= ir->callable_count) break;
            if (ir->callables[operation].body != BONE_IR_NONE) add_edge(graph, operation, id);
            for (BoneIrCallableId other = 0; other < ir->callable_count; ++other) {
                if (ir->callables[other].kind == BONE_IR_CALLABLE_CAPABILITY
                    && ir->callables[other].requirement == operation
                    && ir->callables[other].body != BONE_IR_NONE) {
                    add_edge(graph, other, id);
                }
            }
            break;
        }
        case BONE_IR_CALL_METHOD: {
            BoneIrCallableId requirement = expression->as.call.callable;
            for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
                const BoneIrDispatchEvidence *candidate
                    = &ir->evidence[expression->as.call.evidence.offset + index];
                if (candidate->requirement != requirement) continue;
                if (!candidate->forwarded) {
                    add_edge(graph, candidate->method, id);
                    return;
                }
                /* `Self` in a trait's clauses: the implementation they are
                   checked for. */
                if (candidate->parameter == BONE_IR_NONE) {
                    add_edge(graph, bone_ir_self_method(ir, graph->from, requirement), id);
                    return;
                }
                break;
            }
            /* Through a type parameter: any implementation may run. */
            for (size_t index = 0; index < ir->evidence_count; ++index) {
                const BoneIrDispatchEvidence *candidate = &ir->evidence[index];
                if (candidate->requirement != requirement || candidate->forwarded) continue;
                bool seen = false;
                for (size_t edge = 0; !seen && edge < graph->count; ++edge) {
                    seen = graph->edges[edge].from == graph->from
                        && graph->edges[edge].to == candidate->method
                        && graph->edges[edge].call == id;
                }
                if (!seen) add_edge(graph, candidate->method, id);
            }
            break;
        }
        default: break;
    }
}

const BoneIrObligation *bone_ir_callable_measure(const BoneIr *ir, BoneIrCallableId callable) {
    BoneIrSlice contracts = ir->callables[callable].contracts;
    for (size_t index = 0; index < contracts.count; ++index) {
        const BoneIrObligation *obligation
            = &ir->obligations[ir->obligation_ids[contracts.offset + index]];
        if (obligation->kind == BONE_CONTRACT_DECREASES) return obligation;
    }
    return NULL;
}

BoneIrCallableId bone_ir_self_method(const BoneIr *ir, BoneIrCallableId callable,
    BoneIrCallableId requirement) {
    if (callable >= ir->callable_count
        || ir->callables[callable].kind != BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION) {
        return BONE_IR_NONE;
    }
    BoneIrSlice members = ir->definitions[ir->callables[callable].owner].members;
    for (size_t index = 0; index < members.count; ++index) {
        BoneIrCallableId method = ir->members[members.offset + index].callable;
        if (ir->callables[method].requirement == requirement) return method;
    }
    return BONE_IR_NONE;
}

BoneIrCallableId bone_ir_capability_operation(const BoneIr *ir,
    BoneIrDefinitionId capability, BoneIrCallableId operation) {
    if (capability >= ir->definition_count || operation >= ir->callable_count) {
        return BONE_IR_NONE;
    }
    if (ir->callables[operation].owner == capability) return operation;
    BoneIrSlice members = ir->definitions[capability].members;
    for (size_t index = 0; index < members.count; ++index) {
        BoneIrCallableId member = ir->members[members.offset + index].callable;
        if (ir->callables[member].requirement == operation) return member;
    }
    return BONE_IR_NONE;
}

static bool diverges(const BoneIr *ir, const BoneIrCallable *callable) {
    for (size_t index = 0; index < callable->effects.count; ++index) {
        const BoneIrEffect *effect = &ir->effects[callable->effects.offset + index];
        if (effect->name != NULL && strcmp(effect->name, "diverge") == 0) return true;
    }
    return false;
}

/* Strongly connected components (Tarjan), numbered from 1 as they are
   completed. The depth-first search keeps its own stack of frames, each a
   node and the next of its edges to follow, so a chain of calls of any
   length takes no native stack. */
typedef struct {
    const Edge *edges;
    const size_t *first;
    size_t *index;
    size_t *low;
    bool *on_stack;
    size_t *stack;
    size_t depth;
    size_t *frame_node;
    size_t *frame_edge;
    size_t next_index;
    size_t *component;
    size_t components;
} Tarjan;

static void strongly_connect(Tarjan *tarjan, size_t root) {
    size_t frames = 0;
    tarjan->index[root] = tarjan->low[root] = ++tarjan->next_index;
    tarjan->stack[tarjan->depth++] = root;
    tarjan->on_stack[root] = true;
    tarjan->frame_node[frames] = root;
    tarjan->frame_edge[frames++] = tarjan->first[root];
    while (frames != 0) {
        size_t node = tarjan->frame_node[frames - 1];
        size_t edge = tarjan->frame_edge[frames - 1];
        if (edge < tarjan->first[node + 1]) {
            tarjan->frame_edge[frames - 1] = edge + 1;
            size_t next = tarjan->edges[edge].to;
            if (tarjan->index[next] == 0) {
                tarjan->index[next] = tarjan->low[next] = ++tarjan->next_index;
                tarjan->stack[tarjan->depth++] = next;
                tarjan->on_stack[next] = true;
                tarjan->frame_node[frames] = next;
                tarjan->frame_edge[frames++] = tarjan->first[next];
            } else if (tarjan->on_stack[next] && tarjan->index[next] < tarjan->low[node]) {
                tarjan->low[node] = tarjan->index[next];
            }
            continue;
        }
        --frames;
        if (tarjan->low[node] == tarjan->index[node]) {
            ++tarjan->components;
            size_t member;
            do {
                member = tarjan->stack[--tarjan->depth];
                tarjan->on_stack[member] = false;
                tarjan->component[member] = tarjan->components;
            } while (member != node);
        }
        if (frames != 0) {
            size_t parent = tarjan->frame_node[frames - 1];
            if (tarjan->low[node] < tarjan->low[parent]) tarjan->low[parent] = tarjan->low[node];
        }
    }
}

static int edge_order(const void *left, const void *right) {
    const Edge *a = left;
    const Edge *b = right;
    if (a->from != b->from) return a->from < b->from ? -1 : 1;
    if (a->to != b->to) return a->to < b->to ? -1 : 1;
    return a->call < b->call ? -1 : a->call > b->call;
}

/* Structural recursion */

/*
 * What a value is to the chosen input of the function whose body is read
 * (specification, Recursion): not a part, a part (no larger than the input),
 * or a strict part (smaller). They are ordered, so the meet of branches is
 * the least of them. UNSET is a local no binding has reached yet in a pass.
 */
enum { NOT_PART = 0, PART = 1, STRICT = 2, UNSET = 3 };

/* A callable's inputs: its parameters, then its receiver when it has one. */
static size_t input_count(const BoneIrCallable *callable) {
    return callable->parameters.count + (callable->receiver != BONE_IR_NONE ? 1u : 0u);
}

static BoneIrLocalId input_local(const BoneIr *ir, const BoneIrCallable *callable, size_t input) {
    return input < callable->parameters.count
        ? ir->roots[callable->parameters.offset + input] : callable->receiver;
}

/* Whether the input may be chosen: it is not `inout` and not assigned to. */
static bool choosable(const BoneIr *ir, const BoneIrCallable *callable, size_t input,
    bool *failed) {
    BoneIrLocalId local = input_local(ir, callable, input);
    return local < ir->local_count && ir->locals[local].access != BONE_ACCESS_EXCLUSIVE
        && !(input >= callable->parameters.count
            && callable->receiver_access == BONE_ACCESS_EXCLUSIVE)
        && !bone_ir_expression_assigns(ir, callable->body, local, failed);
}

/* The argument a call passes for the callee's input, or BONE_IR_NONE. */
static BoneIrExpressionId argument(const BoneIr *ir, BoneIrExpressionId call,
    const BoneIrCallable *callee, size_t input) {
    const BoneIrExpression *expression = &ir->expressions[call];
    if (input >= callee->parameters.count) {
        if (expression->as.call.kind == BONE_IR_CALL_METHOD) return expression->as.call.receiver;
        BoneIrExpressionId callee_expression = expression->as.call.callee;
        return expression->as.call.kind == BONE_IR_CALL_CAPABILITY
            && callee_expression < ir->expression_count
            && ir->expressions[callee_expression].kind == BONE_IR_EXPR_BOUND_OPERATION
            ? ir->expressions[callee_expression].as.operation.receiver : BONE_IR_NONE;
    }
    BoneIrSlice operands = expression->as.call.operands;
    for (size_t index = 0; index < operands.count; ++index) {
        if (ir->operands[operands.offset + index].formal == input) {
            return ir->operands[operands.offset + index].value;
        }
    }
    return BONE_IR_NONE;
}

typedef struct {
    const BoneIr *ir;
    const size_t *component;
    /* Per callable, from summary_offset on: for each input, whether the
       result of a call is a part of its argument for it (a helper). */
    const bool *summary;
    const size_t *summary_offset;
    /* The component of the function whose body is read. A call into it is
       a call of a helper only while its summary is assumed (`assume`). */
    size_t own;
    bool assume;
    /* Per local: its mark. `next` collects the marks of a pass, UNSET where
       no binding has reached; `touched` lists the locals a pass reached. */
    unsigned char *marks;
    unsigned char *next;
    size_t *touched;
    size_t touched_count;
    size_t touched_capacity;
    bool failed;
} Parts;

/* Whether evaluating the expression never completes: it returns, fails,
   panics, breaks or continues on every path, or its type is Never. */
static bool leaves(const BoneIr *ir, BoneIrExpressionId id) {
    if (id >= ir->expression_count) return false;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->type < ir->type_count
        && ir->types[expression->type].kind == BONE_IR_TYPE_NEVER) return true;
    switch (expression->kind) {
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
                    expression->as.block.statements.offset + index]];
                switch (statement->kind) {
                    case BONE_IR_STATEMENT_RETURN:
                    case BONE_IR_STATEMENT_BREAK:
                    case BONE_IR_STATEMENT_CONTINUE:
                    case BONE_IR_STATEMENT_PANIC:
                    case BONE_IR_STATEMENT_UNREACHABLE:
                    case BONE_IR_STATEMENT_FAIL:
                        return true;
                    case BONE_IR_STATEMENT_EXPRESSION:
                        if (leaves(ir, statement->expression)) return true;
                        break;
                    default: break;
                }
            }
            return false;
        case BONE_IR_EXPR_IF:
            return expression->as.if_expr.else_branch != BONE_IR_NONE
                && leaves(ir, expression->as.if_expr.then_branch)
                && leaves(ir, expression->as.if_expr.else_branch);
        case BONE_IR_EXPR_MATCH: {
            BoneIrSlice arms = expression->as.match_expr.arms;
            for (size_t index = 0; index < arms.count; ++index) {
                if (!leaves(ir, ir->arms[ir->arm_ids[arms.offset + index]].body)) {
                    return false;
                }
            }
            return arms.count != 0;
        }
        default: return false;
    }
}

static unsigned char part_of(const Parts *parts, BoneIrExpressionId id);

/* A branch that does not complete yields nothing, so it does not lower the
   meet of the branches. */
static unsigned char branch(const Parts *parts, BoneIrExpressionId id) {
    return leaves(parts->ir, id) ? STRICT : part_of(parts, id);
}

static unsigned char least(unsigned char a, unsigned char b) {
    return a < b ? a : b;
}

/* What the value of the expression is to the root. */
static unsigned char part_of(const Parts *parts, BoneIrExpressionId id) {
    const BoneIr *ir = parts->ir;
    if (id >= ir->expression_count) return NOT_PART;
    const BoneIrExpression *expression = &ir->expressions[id];
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            /* A field, element or underlying value of a part is a strict
               part. */
            const BoneIrPlace *place = &ir->places[expression->as.place];
            unsigned char root = NOT_PART;
            if (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && place->local < ir->local_count) {
                root = parts->marks[place->local];
            } else if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                root = part_of(parts, place->temporary);
            }
            return root != NOT_PART && place->projections.count != 0 ? STRICT : root;
        }
        case BONE_IR_EXPR_IF:
            if (expression->as.if_expr.else_branch == BONE_IR_NONE) return NOT_PART;
            return least(branch(parts, expression->as.if_expr.then_branch),
                branch(parts, expression->as.if_expr.else_branch));
        case BONE_IR_EXPR_MATCH: {
            BoneIrSlice arms = expression->as.match_expr.arms;
            unsigned char kind = arms.count != 0 ? STRICT : NOT_PART;
            for (size_t index = 0; kind != NOT_PART && index < arms.count; ++index) {
                kind = least(kind, branch(parts, ir->arms[ir->arm_ids[arms.offset + index]].body));
            }
            return kind;
        }
        case BONE_IR_EXPR_BLOCK: {
            if (leaves(ir, id)) return STRICT;
            BoneIrSlice statements = expression->as.block.statements;
            if (statements.count == 0) return NOT_PART;
            const BoneIrStatement *last = &ir->statements[ir->statement_ids[
                statements.offset + statements.count - 1]];
            return last->kind == BONE_IR_STATEMENT_EXPRESSION
                ? part_of(parts, last->expression) : NOT_PART;
        }
        case BONE_IR_EXPR_CALL: {
            /* A variant with one field built around a strict part is no
               larger than the value that part came from. */
            if (expression->as.call.kind == BONE_IR_CALL_ENUM_CONSTRUCTOR) {
                BoneIrSlice operands = expression->as.call.operands;
                return operands.count == 1
                    && part_of(parts, ir->operands[operands.offset].value) == STRICT
                    ? PART : NOT_PART;
            }
            /* A helper's result is a part of its argument for an input of
               its summary. */
            BoneIrCallableId callee = expression->as.call.callable;
            if (expression->as.call.kind != BONE_IR_CALL_FUNCTION
                || callee >= ir->callable_count
                || (parts->component[callee] == parts->own && !parts->assume)) return NOT_PART;
            const bool *summary = parts->summary + parts->summary_offset[callee];
            unsigned char kind = NOT_PART;
            for (size_t input = 0; input < input_count(&ir->callables[callee]); ++input) {
                if (!summary[input]) continue;
                unsigned char of = part_of(parts, argument(ir, id, &ir->callables[callee], input));
                if (of > kind) kind = of;
            }
            return kind;
        }
        default: return NOT_PART;
    }
}

/* Records, for this pass, that a binding gives the local this kind; a local
   bound in several places (alternatives) gets the least. */
static void bind(Parts *parts, BoneIrLocalId local, unsigned char kind) {
    const BoneIr *ir = parts->ir;
    if (local >= ir->local_count || ir->locals[local].mutable) return;
    if (parts->next[local] != UNSET) {
        parts->next[local] = least(parts->next[local], kind);
        return;
    }
    if (parts->touched_count == parts->touched_capacity) {
        size_t capacity = parts->touched_capacity == 0 ? 64 : parts->touched_capacity * 2;
        size_t *touched = realloc(parts->touched, capacity * sizeof(*touched));
        if (touched == NULL) {
            parts->failed = true;
            return;
        }
        parts->touched = touched;
        parts->touched_capacity = capacity;
    }
    parts->touched[parts->touched_count++] = local;
    parts->next[local] = kind;
}

/* A name at the top of a pattern matched against a value is the same kind
   of part as the value; a name inside a variant, record or tuple pattern is
   a strict part. An alternative stands where the alternatives do. */
static void mark_pattern(Parts *parts, BoneIrPatternId id, unsigned char kind) {
    const BoneIr *ir = parts->ir;
    /* The patterns still to mark, each with its kind, to any depth. */
    typedef struct {
        BoneIrPatternId pattern;
        unsigned char kind;
    } Mark;
    Mark *pending = NULL;
    size_t count = 0;
    size_t capacity = 0;
    Mark next = {id, kind};
    for (;;) {
        if (next.pattern < ir->pattern_count) {
            const BoneIrPattern *pattern = &ir->patterns[next.pattern];
            if (pattern->kind == BONE_IR_PATTERN_BINDING) bind(parts, pattern->binding, next.kind);
            unsigned char inner = pattern->kind == BONE_IR_PATTERN_OR ? next.kind : STRICT;
            for (size_t index = 0; index < pattern->children.count; ++index) {
                if (count == capacity) {
                    capacity = capacity == 0 ? 16 : capacity * 2;
                    Mark *grown = realloc(pending, capacity * sizeof(*grown));
                    if (grown == NULL) {
                        parts->failed = true;
                        free(pending);
                        return;
                    }
                    pending = grown;
                }
                pending[count++] = (Mark){
                    ir->pattern_children[pattern->children.offset + index].pattern, inner,
                };
            }
        }
        if (count == 0) break;
        next = pending[--count];
    }
    free(pending);
}

static void find_parts(void *context, BoneIrExpressionId id) {
    Parts *parts = context;
    const BoneIr *ir = parts->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_MATCH) {
        unsigned char kind = part_of(parts, expression->as.match_expr.scrutinee);
        if (kind == NOT_PART) return;
        BoneIrSlice arms = expression->as.match_expr.arms;
        for (size_t index = 0; index < arms.count; ++index) {
            mark_pattern(parts, ir->arms[ir->arm_ids[arms.offset + index]].pattern, kind);
        }
    } else if (expression->kind == BONE_IR_EXPR_ITERATION
        && expression->as.iteration.range_end == BONE_IR_NONE
        && part_of(parts, expression->as.iteration.source) != NOT_PART) {
        /* The elements of a list, the entries of a map. */
        mark_pattern(parts, expression->as.iteration.pattern, STRICT);
    } else if (expression->kind == BONE_IR_EXPR_BLOCK) {
        /* `let` and `let … else`; a `var` is never a part. */
        for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
            const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
                expression->as.block.statements.offset + index]];
            if (statement->kind != BONE_IR_STATEMENT_LET) continue;
            unsigned char kind = part_of(parts, statement->expression);
            if (kind == NOT_PART) continue;
            if (statement->pattern != BONE_IR_NONE) {
                mark_pattern(parts, statement->pattern, kind);
            } else {
                bind(parts, statement->local, kind);
            }
        }
    }
}

/* Marks the root input of the callable and every local that holds a part
   of it. A binding may read a name bound further on in the walk, so the
   body is walked again until no mark changes; marks only grow, so this
   ends. Afterwards `touched` lists every local marked besides the roots. */
static void find_all_parts(Parts *parts, const BoneIrCallable *callable, size_t input) {
    const BoneIr *ir = parts->ir;
    BoneIrLocalId local = input_local(ir, callable, input);
    parts->marks[local] = PART;
    /* A wrapper's source is a strict part of the wrapper. */
    BoneIrLocalId source = callable->capability_source;
    if (local == callable->receiver && source < ir->local_count
        && !bone_ir_expression_assigns(ir, callable->body, source, &parts->failed)) {
        parts->marks[source] = STRICT;
    }
    for (;;) {
        parts->touched_count = 0;
        if (!walk(ir, callable->body, find_parts, parts)) parts->failed = true;
        bool changed = false;
        for (size_t index = 0; index < parts->touched_count; ++index) {
            BoneIrLocalId touched = parts->touched[index];
            unsigned char kind = parts->next[touched];
            parts->next[touched] = UNSET;
            if (parts->marks[touched] != kind) {
                parts->marks[touched] = kind;
                changed = true;
            }
        }
        if (!changed || parts->failed) return;
    }
}

static void clear_parts(Parts *parts, const BoneIrCallable *callable, size_t input) {
    const BoneIr *ir = parts->ir;
    for (size_t index = 0; index < parts->touched_count; ++index) {
        parts->marks[parts->touched[index]] = NOT_PART;
    }
    parts->touched_count = 0;
    parts->marks[input_local(ir, callable, input)] = NOT_PART;
    if (callable->capability_source < ir->local_count) {
        parts->marks[callable->capability_source] = NOT_PART;
    }
}

typedef struct {
    Parts *parts;
    bool holds;
} Results;

static void check_returns(void *context, BoneIrExpressionId id) {
    Results *results = context;
    const BoneIr *ir = results->parts->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (!results->holds || expression->kind != BONE_IR_EXPR_BLOCK) return;
    for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
        const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
            expression->as.block.statements.offset + index]];
        if (statement->kind == BONE_IR_STATEMENT_RETURN
            && part_of(results->parts, statement->expression) == NOT_PART) {
            results->holds = false;
        }
    }
}

/* Whether a pure function may be a helper: one whose result is a part of an
   input (specification, Recursion). */
static bool may_help(const BoneIrCallable *callable) {
    return callable->kind == BONE_IR_CALLABLE_FUNCTION && callable->body != BONE_IR_NONE
        && callable->effects.count == 0 && callable->effect_parameter == BONE_IR_NONE;
}

/*
 * Finds the helpers: pure functions every result of which is, by the rules
 * of part_of, a part of an input. Components are summarized callees first
 * (Tarjan numbers them so). Inside a component the summaries are assumed
 * for its own calls and inputs that fail are dropped until none does: the
 * value a call that returns gives back is then, by induction on the length
 * of its evaluation, a part of what it was passed.
 */
static bool summarize(const BoneIr *ir, const size_t *component, size_t components,
    bool *summary, const size_t *summary_offset) {
    size_t count = ir->callable_count;
    size_t *order = malloc((count + 1) * sizeof(*order));
    size_t *first = calloc(components + 2, sizeof(*first));
    Parts parts = {
        .ir = ir, .component = component, .summary = summary,
        .summary_offset = summary_offset, .assume = true,
        .marks = calloc(ir->local_count + 1, 1), .next = malloc(ir->local_count + 1),
    };
    bool failed = order == NULL || first == NULL || parts.marks == NULL || parts.next == NULL;
    if (!failed) {
        memset(parts.next, UNSET, ir->local_count + 1);
        for (size_t callable = 0; callable < count; ++callable) ++first[component[callable] + 1];
        for (size_t number = 0; number <= components; ++number) first[number + 1] += first[number];
        for (size_t callable = 0; callable < count; ++callable) {
            order[first[component[callable]]++] = callable;
        }
        /* first[c] is now where component c + 1 begins. */
    }
    size_t begin = 0;
    for (size_t number = 1; !failed && number <= components; ++number) {
        size_t end = first[number];
        for (size_t index = begin; index < end; ++index) {
            const BoneIrCallable *callable = &ir->callables[order[index]];
            if (!may_help(callable)) continue;
            for (size_t input = 0; input < input_count(callable); ++input) {
                summary[summary_offset[order[index]] + input]
                    = choosable(ir, callable, input, &failed);
            }
        }
        parts.own = number;
        for (bool changed = true; changed && !failed;) {
            changed = false;
            for (size_t index = begin; index < end && !failed; ++index) {
                const BoneIrCallable *callable = &ir->callables[order[index]];
                bool *bits = summary + summary_offset[order[index]];
                for (size_t input = 0; input < input_count(callable); ++input) {
                    if (!bits[input]) continue;
                    find_all_parts(&parts, callable, input);
                    Results results = {.parts = &parts, .holds = true};
                    if (!walk(ir, callable->body, check_returns, &results)) parts.failed = true;
                    if (!leaves(ir, callable->body)
                        && part_of(&parts, callable->body) == NOT_PART) {
                        results.holds = false;
                    }
                    failed = parts.failed;
                    clear_parts(&parts, callable, input);
                    if (!results.holds) {
                        bits[input] = false;
                        changed = true;
                    }
                }
            }
        }
        begin = end;
    }
    free(order);
    free(first);
    free(parts.marks);
    free(parts.next);
    free(parts.touched);
    return !failed;
}

typedef struct {
    const BoneIr *ir;
    const size_t *members;
    size_t member_count;
    /* Per member and input: a mark per local, NULL when the input cannot be
       chosen (it is `inout` or assigned to). */
    unsigned char **marks;
    size_t *input_offset;
    const Edge *edges;
    size_t edge_count;
    size_t *chosen;
    size_t *position;
    /* For the test that the calls passing a part that is not strict form no
       cycle: per member, whether it is still in the graph. */
    bool *remaining;
    bool *part_edge;
    const size_t *component;
    const bool *summary;
    const size_t *summary_offset;
    /* Steps of the search left; see SEARCH_LIMIT. */
    size_t budget;
} Search;

/* What the call passes for the callee's chosen input, to the caller's. */
static unsigned char edge_kind(const Search *search, const Edge *edge) {
    const BoneIr *ir = search->ir;
    size_t from = search->position[edge->from];
    size_t to = search->position[edge->to];
    unsigned char *marks = search->marks[search->input_offset[from] + search->chosen[from]];
    if (edge->call == BONE_IR_NONE || marks == NULL) return NOT_PART;
    Parts parts = {
        .ir = ir, .component = search->component, .summary = search->summary,
        .summary_offset = search->summary_offset, .own = search->component[edge->from], .marks = marks,
    };
    return part_of(&parts, argument(ir, edge->call, &ir->callables[edge->to],
        search->chosen[to]));
}

/* Whether the calls that pass a part that is not strict form no cycle:
   members with no such call to a remaining member are taken away until
   none is left. */
static bool no_part_cycle(Search *search) {
    for (size_t index = 0; index < search->edge_count; ++index) {
        search->part_edge[index] = edge_kind(search, &search->edges[index]) == PART;
    }
    for (size_t member = 0; member < search->member_count; ++member) {
        search->remaining[member] = true;
    }
    for (size_t left = search->member_count; left != 0;) {
        size_t removed = 0;
        for (size_t member = 0; member < search->member_count; ++member) {
            if (!search->remaining[member]) continue;
            bool calls = false;
            for (size_t index = 0; !calls && index < search->edge_count; ++index) {
                const Edge *edge = &search->edges[index];
                calls = search->position[edge->from] == member
                    && search->remaining[search->position[edge->to]]
                    && search->part_edge[index];
            }
            if (!calls) {
                search->remaining[member] = false;
                ++removed;
            }
        }
        if (removed == 0) return false;
        left -= removed;
    }
    return true;
}

/* Whether the calls between the members before and at `member` pass a
   part of the caller's chosen input for the callee's. */
static bool consistent(Search *search, size_t member) {
    for (size_t index = 0; index < search->edge_count; ++index) {
        const Edge *edge = &search->edges[index];
        size_t from = search->position[edge->from];
        size_t to = search->position[edge->to];
        if (((from == member && to <= member) || (to == member && from < member))
            && edge_kind(search, edge) == NOT_PART) return false;
    }
    return true;
}

/* The compiler's limit on the steps of the search for a choice of inputs:
   the search is exponential in the size of a cycle at worst. */
enum { SEARCH_LIMIT = 100000 };

typedef enum { CHOICE_NONE, CHOICE_FOUND, CHOICE_LIMIT } Choice;

/* Chooses an input of each member in turn, in order, going back to the last
   member with an input left to try when no input of a member is consistent
   with the members before it. Each member reached, and the end, takes one
   step of the budget. `next` holds, per member, the next input to try. */
static Choice choose(Search *search, size_t *next) {
    size_t member = 0;
    bool entering = true;
    for (;;) {
        if (entering) {
            if (search->budget == 0) return CHOICE_LIMIT;
            --search->budget;
            if (member == search->member_count) {
                if (no_part_cycle(search)) return CHOICE_FOUND;
                --member;
                entering = false;
                continue;
            }
            next[member] = 0;
        }
        const BoneIrCallable *callable = &search->ir->callables[search->members[member]];
        bool advanced = false;
        for (size_t input = next[member]; !advanced && input < input_count(callable); ++input) {
            if (search->marks[search->input_offset[member] + input] == NULL) continue;
            search->chosen[member] = input;
            if (!consistent(search, member)) continue;
            next[member] = input + 1;
            advanced = true;
        }
        if (advanced) {
            ++member;
            entering = true;
            continue;
        }
        if (member == 0) return CHOICE_NONE;
        --member;
        entering = false;
    }
}

/* Whether every call along the cycle passes a part of a parameter, and
   every cycle of calls passes a strict part. */
static Choice structural(const BoneIr *ir, const size_t *members, size_t member_count,
    const Edge *edges, size_t edge_count, size_t *position, const size_t *component,
    const bool *summary, const size_t *summary_offset, bool *failed) {
    for (size_t index = 0; index < edge_count; ++index) {
        if (edges[index].call == BONE_IR_NONE) return CHOICE_NONE;
    }
    size_t total = 0;
    size_t *input_offset = calloc(member_count + 1, sizeof(*input_offset));
    size_t *chosen = calloc(member_count + 1, sizeof(*chosen));
    size_t *next_input = calloc(member_count + 1, sizeof(*next_input));
    bool *remaining = calloc(member_count + 1, sizeof(*remaining));
    bool *part_edge = calloc(edge_count + 1, sizeof(*part_edge));
    unsigned char *next = malloc(ir->local_count + 1);
    if (input_offset == NULL || chosen == NULL || next_input == NULL || remaining == NULL
        || part_edge == NULL || next == NULL) {
        free(input_offset);
        free(chosen);
        free(next_input);
        free(remaining);
        free(part_edge);
        free(next);
        *failed = true;
        return CHOICE_NONE;
    }
    memset(next, UNSET, ir->local_count + 1);
    for (size_t member = 0; member < member_count; ++member) {
        input_offset[member] = total;
        total += input_count(&ir->callables[members[member]]);
    }
    unsigned char **marks = calloc(total + 1, sizeof(*marks));
    bool any = marks != NULL;
    if (marks == NULL) *failed = true;
    Parts parts = {
        .ir = ir, .component = component, .summary = summary,
        .summary_offset = summary_offset, .next = next,
    };
    for (size_t member = 0; marks != NULL && member < member_count && !*failed; ++member) {
        const BoneIrCallable *callable = &ir->callables[members[member]];
        parts.own = component[members[member]];
        bool member_any = false;
        for (size_t input = 0; input < input_count(callable); ++input) {
            if (!choosable(ir, callable, input, failed)) continue;
            parts.marks = calloc(ir->local_count + 1, 1);
            if (parts.marks == NULL) {
                *failed = true;
                break;
            }
            find_all_parts(&parts, callable, input);
            marks[input_offset[member] + input] = parts.marks;
            member_any = true;
            if (parts.failed) *failed = true;
        }
        any = any && member_any;
    }
    free(parts.touched);
    free(next);
    Choice holds = CHOICE_NONE;
    if (any && !*failed) {
        Search search = {
            .ir = ir, .members = members, .member_count = member_count, .marks = marks,
            .input_offset = input_offset, .edges = edges, .edge_count = edge_count,
            .chosen = chosen, .position = position, .remaining = remaining,
            .part_edge = part_edge, .component = component, .summary = summary,
            .summary_offset = summary_offset, .budget = SEARCH_LIMIT,
        };
        holds = choose(&search, next_input);
    }
    for (size_t index = 0; marks != NULL && index < total; ++index) free(marks[index]);
    free(marks);
    free(input_offset);
    free(chosen);
    free(next_input);
    free(remaining);
    free(part_edge);
    return holds;
}

/* The function, test, capability operation or method whose body or
   contracts contain a lambda, through any lambdas around it; the callable
   itself when it is not a lambda, and BONE_IR_NONE for a lambda in a
   refined type's predicate. */
static BoneIrCallableId outermost(const BoneIr *ir, BoneIrCallableId callable) {
    while (callable < ir->callable_count
        && ir->callables[callable].kind == BONE_IR_CALLABLE_LAMBDA) {
        callable = ir->callables[callable].lambda_owner;
    }
    return callable;
}

/* The refined type whose predicate or error contains a callable, or
   BONE_IR_NONE. */
static BoneIrDefinitionId refined_type_of(const BoneIr *ir, BoneIrCallableId callable) {
    BoneSpan span = ir->callables[callable].span;
    for (BoneIrDefinitionId definition = 0; definition < ir->definition_count; ++definition) {
        const BoneIrDefinition *type = &ir->definitions[definition];
        if (type->kind == BONE_IR_DEFINITION_REFINED && type->span.start <= span.start
            && span.end <= type->span.end) return definition;
    }
    return BONE_IR_NONE;
}

/* Marks the lambdas that lie on a cycle of the graph with only the edges
   from a lambda to a lambda (`edges` is sorted by source). Uses the work
   arrays of `arrays`, whose components it leaves alone. */
static bool lambda_cycles(const BoneIr *ir, const Edge *edges, size_t edge_count,
    const Tarjan *arrays, bool *lambda_only) {
    size_t count = ir->callable_count;
    Edge *kept = calloc(edge_count + 1, sizeof(*kept));
    size_t *first = calloc(count + 2, sizeof(*first));
    size_t *component = calloc(count + 1, sizeof(*component));
    bool *cyclic = calloc(count + 1, sizeof(*cyclic));
    bool done = kept != NULL && first != NULL && component != NULL && cyclic != NULL;
    size_t kept_count = 0;
    for (size_t edge = 0; done && edge < edge_count; ++edge) {
        if (edges[edge].from < count && edges[edge].to < count
            && ir->callables[edges[edge].from].kind == BONE_IR_CALLABLE_LAMBDA
            && ir->callables[edges[edge].to].kind == BONE_IR_CALLABLE_LAMBDA) {
            kept[kept_count++] = edges[edge];
        }
    }
    if (done) {
        for (size_t edge = 0; edge < kept_count; ++edge) ++first[kept[edge].from + 1];
        for (size_t node = 0; node < count; ++node) first[node + 1] += first[node];
        Tarjan tarjan = *arrays;
        memset(tarjan.index, 0, count * sizeof(*tarjan.index));
        memset(tarjan.low, 0, count * sizeof(*tarjan.low));
        memset(tarjan.on_stack, 0, count * sizeof(*tarjan.on_stack));
        tarjan.edges = kept;
        tarjan.first = first;
        tarjan.component = component;
        tarjan.depth = 0;
        tarjan.next_index = 0;
        tarjan.components = 0;
        for (size_t node = 0; node < count; ++node) {
            if (tarjan.index[node] == 0) strongly_connect(&tarjan, node);
        }
        for (size_t edge = 0; edge < kept_count; ++edge) {
            if (component[kept[edge].from] == component[kept[edge].to]) {
                cyclic[component[kept[edge].from]] = true;
            }
        }
        for (size_t node = 0; node < count; ++node) {
            lambda_only[node] = ir->callables[node].kind == BONE_IR_CALLABLE_LAMBDA
                && cyclic[component[node]];
        }
    }
    free(kept);
    free(first);
    free(component);
    free(cyclic);
    return done;
}

/* Adds an edge from an entry point to the predicate of each refined type,
   not generic, that a value of `type` can hold: the program checks those
   before the entry point's body runs. `seen` marks the definitions walked. */
static void entry_predicates(Graph *graph, BoneIrTypeId type, bool *seen) {
    const BoneIr *ir = graph->ir;
    if (type >= ir->type_count) return;
    const BoneIrType *walked = &ir->types[type];
    if (walked->kind != BONE_IR_TYPE_NOMINAL && walked->kind != BONE_IR_TYPE_TUPLE) return;
    for (size_t index = 0; index < walked->argument_count; ++index) {
        entry_predicates(graph, ir->type_ids[walked->argument_offset + index], seen);
    }
    if (walked->kind != BONE_IR_TYPE_NOMINAL || walked->definition >= ir->definition_count
        || seen[walked->definition]) return;
    seen[walked->definition] = true;
    const BoneIrDefinition *definition = &ir->definitions[walked->definition];
    switch (definition->kind) {
        case BONE_IR_DEFINITION_RECORD:
            for (size_t index = 0; index < definition->fields.count; ++index) {
                entry_predicates(graph, ir->fields[definition->fields.offset + index].type, seen);
            }
            break;
        case BONE_IR_DEFINITION_ENUM:
            for (size_t index = 0; index < definition->variants.count; ++index) {
                BoneIrSlice fields = ir->variants[definition->variants.offset + index].fields;
                for (size_t field = 0; field < fields.count; ++field) {
                    entry_predicates(graph, ir->fields[fields.offset + field].type, seen);
                }
            }
            break;
        case BONE_IR_DEFINITION_REFINED:
            if (definition->generic_parameters.count == 0) {
                add_edge(graph, graph->predicate_node[walked->definition], BONE_IR_NONE);
            }
            entry_predicates(graph, definition->representation, seen);
            break;
        case BONE_IR_DEFINITION_DISTINCT:
            entry_predicates(graph, definition->representation, seen);
            break;
        default: break;
    }
}

/* For each lambda on a cycle, the lambdas of its cycle it may be entered on
   top of at run time: those from which a path of edges from a lambda to a
   lambda reaches it (specification, Recursion). A walk back from each such
   lambda along those edges, kept inside its cycle, finds them; they are
   stored in increasing order. */
static bool lambda_predecessors(BoneIr *ir, const Edge *edges, size_t edge_count,
    const bool *lambda_only) {
    size_t count = ir->callable_count;
    size_t *first = calloc(count + 2, sizeof(*first));
    BoneIrCallableId *incoming = calloc(edge_count + 1, sizeof(*incoming));
    size_t *seen = calloc(count + 1, sizeof(*seen));
    BoneIrCallableId *queue = calloc(count + 1, sizeof(*queue));
    BoneIrCallableId *found = NULL;
    size_t found_count = 0;
    size_t found_capacity = 0;
    bool done = first != NULL && incoming != NULL && seen != NULL && queue != NULL;
    for (size_t edge = 0; done && edge < edge_count; ++edge) {
        if (edges[edge].from >= count || edges[edge].to >= count) continue;
        const BoneIrCallable *from = &ir->callables[edges[edge].from];
        const BoneIrCallable *to = &ir->callables[edges[edge].to];
        if (from->kind == BONE_IR_CALLABLE_LAMBDA && to->kind == BONE_IR_CALLABLE_LAMBDA
            && from->cycle != 0 && from->cycle == to->cycle) ++first[edges[edge].to + 1];
    }
    for (size_t node = 0; done && node < count; ++node) first[node + 1] += first[node];
    for (size_t edge = 0; done && edge < edge_count; ++edge) {
        if (edges[edge].from >= count || edges[edge].to >= count) continue;
        const BoneIrCallable *from = &ir->callables[edges[edge].from];
        const BoneIrCallable *to = &ir->callables[edges[edge].to];
        if (from->kind == BONE_IR_CALLABLE_LAMBDA && to->kind == BONE_IR_CALLABLE_LAMBDA
            && from->cycle != 0 && from->cycle == to->cycle) {
            incoming[first[edges[edge].to] + seen[edges[edge].to]++] = edges[edge].from;
        }
    }
    /* `seen` counted each node's incoming edges above; from here it marks
       the walk, with the lambda the walk started from plus one. */
    if (done) memset(seen, 0, (count + 1) * sizeof(*seen));
    for (BoneIrCallableId lambda = 0; done && lambda < count; ++lambda) {
        BoneIrCallable *callable = &ir->callables[lambda];
        callable->lambda_predecessors = (BoneIrSlice){0};
        callable->lambda_reenters = false;
        if (callable->kind != BONE_IR_CALLABLE_LAMBDA || callable->cycle == 0) continue;
        callable->lambda_reenters = lambda_only[lambda];
        size_t start = found_count;
        size_t head = 0;
        size_t tail = 0;
        queue[tail++] = lambda;
        while (done && head < tail) {
            BoneIrCallableId node = queue[head++];
            for (size_t edge = first[node]; edge < first[node + 1]; ++edge) {
                BoneIrCallableId from = incoming[edge];
                if (seen[from] == lambda + 1) continue;
                seen[from] = lambda + 1;
                if (from != lambda) queue[tail++] = from;
                if (!reserve((void **)&found, found_count, &found_capacity, sizeof(*found))) {
                    done = false;
                    break;
                }
                found[found_count++] = from;
            }
        }
        for (size_t low = start + 1; low < found_count; ++low) {
            for (size_t at = low; at > start && found[at - 1] > found[at]; --at) {
                BoneIrCallableId swap = found[at];
                found[at] = found[at - 1];
                found[at - 1] = swap;
            }
        }
        callable->lambda_predecessors = (BoneIrSlice){start, found_count - start};
    }
    free(first);
    free(incoming);
    free(seen);
    free(queue);
    if (!done) {
        free(found);
        return false;
    }
    free(ir->lambda_predecessors);
    ir->lambda_predecessors = found;
    ir->lambda_predecessor_count = found_count;
    return true;
}

bool bone_ir_check_recursion(BoneIr *ir, BoneDiagnostics *diagnostics) {
    size_t count = ir->callable_count;
    if (count == 0) return true;
    BoneIrExpressionId *initializers = malloc((ir->local_count + 1) * sizeof(*initializers));
    BoneIrLocalId *copies = malloc((ir->local_count + 1) * sizeof(*copies));
    /* Each refined type's predicate is a node after the callables. */
    size_t *predicate_node = malloc((ir->definition_count + 1) * sizeof(*predicate_node));
    bool *walked = calloc(ir->definition_count + 1, sizeof(bool));
    size_t nodes = count;
    for (BoneIrDefinitionId definition = 0; predicate_node != NULL
        && definition < ir->definition_count; ++definition) {
        predicate_node[definition] = ir->definitions[definition].kind == BONE_IR_DEFINITION_REFINED
            ? nodes++ : BONE_IR_NONE;
    }
    Graph graph = {
        .ir = ir, .initializers = initializers, .copies = copies,
        .predicate_node = predicate_node, .nodes = nodes,
    };
    /* Per callable, whether a call through a value already reached it from
       the body, and from a contract, of the node being linked. */
    bool *reached = calloc(2 * count, sizeof(bool));
    if (reached == NULL || initializers == NULL || copies == NULL || predicate_node == NULL
        || walked == NULL) {
        free(reached);
        free(initializers);
        free(copies);
        free(predicate_node);
        free(walked);
        return false;
    }
    for (size_t local = 0; local < ir->local_count; ++local) {
        initializers[local] = BONE_IR_NONE;
        copies[local] = BONE_IR_NONE;
    }
    for (size_t index = 0; index < ir->statement_count; ++index) {
        const BoneIrStatement *statement = &ir->statements[index];
        if (statement->kind == BONE_IR_STATEMENT_LET && statement->local < ir->local_count
            && !ir->locals[statement->local].mutable) {
            initializers[statement->local] = statement->expression;
        }
    }
    /* Each lambda's captures are copies of names of the body around it, and
       a call through a function value of a matching type may run it. */
    for (BoneIrExpressionId id = 0; id < ir->expression_count; ++id) {
        const BoneIrExpression *expression = &ir->expressions[id];
        if (expression->kind != BONE_IR_EXPR_LAMBDA) continue;
        BoneIrCallableId lambda = expression->as.lambda.callable;
        if (lambda >= count) continue;
        add_holder(&graph, lambda, expression->type);
        BoneIrSlice outer = expression->as.lambda.captures;
        BoneIrSlice inner = ir->callables[lambda].captures;
        for (size_t index = 0; index < outer.count && index < inner.count; ++index) {
            BoneIrLocalId copy = ir->roots[inner.offset + index];
            if (copy < ir->local_count) copies[copy] = ir->roots[outer.offset + index];
        }
    }
    for (BoneIrCallableId callable = 0; callable < count && !graph.failed; ++callable) {
        graph.from = callable;
        if (!walk(ir, ir->callables[callable].body, collect, &graph)) graph.failed = true;
        graph.in_contract = true;
        BoneIrSlice contracts = ir->callables[callable].contracts;
        for (size_t index = 0; index < contracts.count; ++index) {
            const BoneIrObligation *obligation
                = &ir->obligations[ir->obligation_ids[contracts.offset + index]];
            if (!walk(ir, obligation->predicate, collect, &graph)
                || !walk(ir, obligation->error, collect, &graph)) graph.failed = true;
            for (size_t snapshot = 0; snapshot < obligation->snapshots.count; ++snapshot) {
                if (!walk(ir, ir->snapshots[obligation->snapshots.offset + snapshot].operand,
                        collect, &graph)) graph.failed = true;
            }
        }
        graph.in_contract = false;
    }
    /* What each refined type's predicate and its error may call. */
    for (size_t index = 0; index < ir->obligation_count && !graph.failed; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (obligation->owner_kind != BONE_CONTRACT_OWNER_TYPE
            || obligation->owner >= ir->definition_count
            || predicate_node[obligation->owner] == BONE_IR_NONE) continue;
        graph.from = predicate_node[obligation->owner];
        if (!walk(ir, obligation->predicate, collect, &graph)
            || !walk(ir, obligation->error, collect, &graph)) graph.failed = true;
    }
    /* An entry point checks the refined values its arguments hold. */
    for (BoneIrDefinitionId definition = 0; definition < ir->definition_count; ++definition) {
        BoneIrCallableId entry = ir->definitions[definition].callable;
        if (!ir->definitions[definition].is_entrypoint || entry >= count) continue;
        graph.from = entry;
        memset(walked, 0, ir->definition_count * sizeof(*walked));
        BoneIrSlice parameters = ir->callables[entry].parameters;
        for (size_t index = 0; index < parameters.count; ++index) {
            entry_predicates(&graph, ir->locals[ir->roots[parameters.offset + index]].type,
                walked);
        }
    }
    free(walked);
    /* The value calls were recorded node by node. */
    for (size_t call = 0; call < graph.value_call_count && !graph.failed; ++call) {
        const ValueCall *value_call = &graph.value_calls[call];
        if (call == 0 || graph.value_calls[call - 1].from != value_call->from) {
            memset(reached, 0, 2 * count * sizeof(*reached));
        }
        graph.from = value_call->from;
        graph.in_contract = value_call->contract;
        for (size_t holder = 0; holder < graph.holder_count; ++holder) {
            BoneIrCallableId target = graph.holders[holder].callable;
            bool *seen = &reached[(value_call->contract ? count : 0) + target];
            if (*seen || !types_match(ir, value_call->type, graph.holders[holder].type)) continue;
            *seen = true;
            add_edge(&graph, target, BONE_IR_NONE);
        }
    }
    graph.in_contract = false;
    free(reached);
    free(graph.holders);
    free(graph.value_calls);
    free(initializers);
    free(copies);
    size_t *first = calloc(nodes + 2, sizeof(*first));
    size_t *index = calloc(nodes, sizeof(*index));
    size_t *low = calloc(nodes, sizeof(*low));
    bool *on_stack = calloc(nodes, sizeof(*on_stack));
    size_t *stack = calloc(nodes, sizeof(*stack));
    size_t *frame_node = calloc(nodes, sizeof(*frame_node));
    size_t *frame_edge = calloc(nodes, sizeof(*frame_edge));
    size_t *component = calloc(nodes, sizeof(*component));
    size_t *members = calloc(count, sizeof(*members));
    size_t *position = calloc(count, sizeof(*position));
    bool *cyclic = calloc(nodes + 1, sizeof(*cyclic));
    bool *lambda_only = calloc(count + 1, sizeof(*lambda_only));
    bool *reported = calloc(count + 1, sizeof(*reported));
    bool *reported_types = calloc(ir->definition_count + 1, sizeof(*reported_types));
    size_t *summary_offset = calloc(count + 1, sizeof(*summary_offset));
    for (size_t callable = 0; summary_offset != NULL && callable < count; ++callable) {
        summary_offset[callable + 1]
            = summary_offset[callable] + input_count(&ir->callables[callable]);
    }
    bool *summary = summary_offset == NULL ? NULL
        : calloc(summary_offset[count] + 1, sizeof(*summary));
    bool failed = graph.failed || first == NULL || index == NULL || low == NULL
        || on_stack == NULL || stack == NULL || frame_node == NULL || frame_edge == NULL
        || component == NULL || members == NULL
        || position == NULL || cyclic == NULL || summary_offset == NULL || summary == NULL
        || lambda_only == NULL || reported == NULL || reported_types == NULL;
    if (!failed) {
        if (graph.count > 1) qsort(graph.edges, graph.count, sizeof(*graph.edges), edge_order);
        for (size_t edge = 0; edge < graph.count; ++edge) ++first[graph.edges[edge].from + 1];
        for (size_t node = 0; node < nodes; ++node) first[node + 1] += first[node];
        Tarjan tarjan = {
            .edges = graph.edges, .first = first, .index = index, .low = low,
            .on_stack = on_stack, .stack = stack, .frame_node = frame_node,
            .frame_edge = frame_edge, .component = component,
        };
        for (size_t node = 0; node < nodes; ++node) {
            if (index[node] == 0) strongly_connect(&tarjan, node);
        }
        /* A component is a cycle when an edge stays inside it. */
        for (size_t edge = 0; edge < graph.count; ++edge) {
            if (component[graph.edges[edge].from] == component[graph.edges[edge].to]) {
                cyclic[component[graph.edges[edge].from]] = true;
            }
        }
        for (size_t node = 0; node < count; ++node) {
            ir->callables[node].cycle = cyclic[component[node]] ? component[node] : 0;
        }
        failed = !summarize(ir, component, tarjan.components, summary, summary_offset);
        /* The cycles of lambdas alone: those of the graph that keeps only the
           edges from a lambda to a lambda. */
        if (!failed) failed = !lambda_cycles(ir, graph.edges, graph.count, &tarjan, lambda_only);
        if (!failed) failed = !lambda_predecessors(ir, graph.edges, graph.count, lambda_only);
        for (size_t cycle = 1; cycle <= tarjan.components && !failed; ++cycle) {
            if (!cyclic[cycle]) continue;
            size_t member_count = 0;
            bool unmeasured = false;
            bool through_lambda = false;
            for (size_t node = 0; node < count; ++node) {
                if (component[node] != cycle) continue;
                position[node] = member_count;
                members[member_count++] = node;
                if (ir->callables[node].kind == BONE_IR_CALLABLE_LAMBDA) {
                    through_lambda = true;
                    continue;
                }
                unmeasured = unmeasured || (!diverges(ir, &ir->callables[node])
                    && bone_ir_callable_measure(ir, node) == NULL);
            }
            /* A lambda has no measure: a cycle of lambdas alone is reported
               at the function whose body contains them, unless it may
               diverge, and at the refined type whose predicate does, which
               cannot. */
            for (size_t member = 0; member < member_count && !failed; ++member) {
                if (!lambda_only[members[member]]) continue;
                BoneIrCallableId outer = outermost(ir, members[member]);
                BoneIrDefinitionId type = outer == BONE_IR_NONE
                    ? refined_type_of(ir, members[member]) : BONE_IR_NONE;
                if (type != BONE_IR_NONE && !reported_types[type]) {
                    reported_types[type] = true;
                    if (!bone_diagnostics_add(diagnostics, "BONE-CONTRACT-006",
                        BONE_SEVERITY_ERROR, ir->definitions[type].span,
                        "lambdas that call each other in a cycle with no function on it "
                        "cannot be written in a refined type's predicate, which cannot "
                        "declare the 'diverge' effect")) failed = true;
                }
                if (outer >= count || reported[outer] || diverges(ir, &ir->callables[outer])) continue;
                reported[outer] = true;
                if (!bone_diagnostics_add(diagnostics, "BONE-CONTRACT-006", BONE_SEVERITY_ERROR,
                    ir->callables[outer].span,
                    "lambdas that call each other in a cycle with no function on it need "
                    "the 'diverge' effect on the function that contains them")) failed = true;
            }
            /* A predicate has no measure and cannot declare `diverge`, and
               no call passes it a part: the cycle is reported at the type,
               and at nothing else. */
            bool through_predicate = false;
            for (BoneIrDefinitionId type = 0; type < ir->definition_count && !failed; ++type) {
                if (predicate_node[type] == BONE_IR_NONE || component[predicate_node[type]] != cycle) {
                    continue;
                }
                through_predicate = true;
                if (reported_types[type]) continue;
                reported_types[type] = true;
                if (!bone_diagnostics_add(diagnostics, "BONE-CONTRACT-006", BONE_SEVERITY_ERROR,
                    ir->definitions[type].span,
                    "a refined type's predicate cannot lie on a cycle of calls: it has no "
                    "measure and cannot declare the 'diverge' effect")) failed = true;
            }
            if (through_predicate) continue;
            size_t inside = 0;
            Edge *edges = calloc(graph.count + 1, sizeof(*edges));
            if (edges == NULL) {
                failed = true;
                break;
            }
            bool through_contract = false;
            for (size_t edge = 0; edge < graph.count; ++edge) {
                if (component[graph.edges[edge].from] == cycle
                    && component[graph.edges[edge].to] == cycle) {
                    through_contract = through_contract || graph.edges[edge].contract;
                    edges[inside++] = graph.edges[edge];
                }
            }
            /* A call through a function value never passes a part. */
            Choice choice = !unmeasured && !through_contract ? CHOICE_FOUND
                : through_lambda ? CHOICE_NONE
                : structural(ir, members, member_count, edges, inside, position, component,
                    summary, summary_offset, &failed);
            bool exempt = choice == CHOICE_FOUND;
            free(edges);
            for (size_t member = 0; !exempt && !failed && member < member_count; ++member) {
                const BoneIrCallable *callable = &ir->callables[members[member]];
                bool measured = bone_ir_callable_measure(ir, members[member]) != NULL;
                if (callable->kind == BONE_IR_CALLABLE_LAMBDA || diverges(ir, callable)
                    || (measured && !through_contract)) continue;
                if (choice == CHOICE_LIMIT) {
                    /* Not a verdict on the program: the compiler gave up. */
                    if (!bone_diagnostics_add(diagnostics, "BONE-CONTRACT-007",
                        BONE_SEVERITY_ERROR, callable->span,
                        "deciding whether this cycle recurses only on parts of a parameter "
                        "exceeds the compiler limit of %d search steps", SEARCH_LIMIT)) {
                        failed = true;
                    }
                    continue;
                }
                if (!bone_diagnostics_add(diagnostics, "BONE-CONTRACT-006", BONE_SEVERITY_ERROR,
                    callable->span, through_contract
                        ? "a function that a contract calls back into must recurse only on "
                          "parts of a parameter: a measure does not bound calls from contracts"
                        : "a recursive function needs 'decreases' unless it declares the "
                          "'diverge' effect")) {
                    failed = true;
                }
            }
        }
    }
    free(graph.edges);
    free(predicate_node);
    free(first);
    free(index);
    free(low);
    free(on_stack);
    free(stack);
    free(frame_node);
    free(frame_edge);
    free(component);
    free(members);
    free(position);
    free(cyclic);
    free(lambda_only);
    free(reported_types);
    free(reported);
    free(summary);
    free(summary_offset);
    return !failed;
}
