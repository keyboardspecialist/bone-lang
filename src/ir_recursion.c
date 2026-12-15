#include "bone/ir.h"

#include <stdlib.h>
#include <string.h>

/*
 * Recursion (specification, Recursion). The call graph has a node for every
 * callable and an edge from a callable to each callable its body, its
 * contracts or its loop clauses may call:
 *   - a direct call, and a method call whose implementation is known;
 *   - a method call through a type parameter: every implementation of that
 *     trait method;
 *   - a capability operation with a body, and a call through an interface:
 *     every capability's operation that implements the interface's;
 *   - naming a function as a value;
 *   - a call through a function value whose type's row is the effect-row
 *     parameter of the function making it (an open callback): none;
 *   - any other call through a function value: every function named as a
 *     value anywhere in the program.
 * A lambda belongs to the function whose body contains it: the edges of its
 * body, and of the lambdas inside it, are that function's, so a lambda is
 * never itself on a cycle.
 *
 * Why an open callback needs no edge. Its value can only be one the caller
 * was given for a parameter of the row's type, since the row parameter
 * occurs in no result type and in no type argument. So the function that
 * chose the value is on the call stack, below the call. It passed, for that
 * parameter, one of:
 *   - a function's name: it has the naming edge to that function;
 *   - a lambda, or a `let` bound to a function's name or a lambda: the
 *     lambda's edges are its own, as is the naming edge;
 *   - an open callback of its own: the argument repeats one level down;
 *   - anything else: it gets the edges of a call through a function value
 *     (see passes_unknown_value).
 * Any infinite chain of calls through open callbacks therefore runs through
 * an edge of the graph from the function that chose the value to what the
 * value calls, and lies on a cycle of the graph.
 *
 * A callable is recursive when it lies on a cycle of that graph. Every
 * callable on a cycle needs a `decreases` measure or the `diverge` effect,
 * unless the cycle recurses only on parts of a parameter: then each call
 * along the cycle passes a strictly smaller value, and values are finite. A
 * wrapper's source is a strict part of the wrapper, so a wrapper's operation
 * that calls an operation on its source recurses on a part of `Self`.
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

typedef struct {
    const BoneIr *ir;
    BoneIrCallableId from;
    /* Per local: the expression an immutable `let` binds it to, or
       BONE_IR_NONE. */
    const BoneIrExpressionId *initializers;
    Edge *edges;
    size_t count;
    size_t capacity;
    bool *named;
    bool calls_value;
    bool in_contract;
    bool failed;
} Graph;

typedef void (*Visit)(void *context, BoneIrExpressionId expression);

static void walk(const BoneIr *ir, BoneIrExpressionId id, Visit visit, void *context,
    size_t depth);

static void walk_operands(const BoneIr *ir, BoneIrSlice operands, Visit visit, void *context,
    size_t depth) {
    for (size_t index = 0; index < operands.count; ++index) {
        walk(ir, ir->operands[operands.offset + index].value, visit, context, depth);
    }
}

static void walk_arms(const BoneIr *ir, BoneIrSlice arms, Visit visit, void *context,
    size_t depth) {
    for (size_t index = 0; index < arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        walk(ir, arm->guard, visit, context, depth);
        walk(ir, arm->body, visit, context, depth);
    }
}

/* Visits the expression and everything inside it, outer before inner. */
static void walk(const BoneIr *ir, BoneIrExpressionId id, Visit visit, void *context,
    size_t depth) {
    if (id >= ir->expression_count || depth > 100000) return;
    visit(context, id);
    const BoneIrExpression *expression = &ir->expressions[id];
    ++depth;
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                walk(ir, place->temporary, visit, context, depth);
            }
            for (size_t index = 0; index < place->projections.count; ++index) {
                const BoneIrProjection *projection
                    = &ir->projections[place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX) {
                    walk(ir, projection->index, visit, context, depth);
                }
            }
            break;
        }
        case BONE_IR_EXPR_UNARY: walk(ir, expression->as.unary.operand, visit, context, depth); break;
        case BONE_IR_EXPR_BINARY:
            walk(ir, expression->as.binary.left, visit, context, depth);
            walk(ir, expression->as.binary.right, visit, context, depth);
            break;
        case BONE_IR_EXPR_CALL:
            if (expression->as.call.kind == BONE_IR_CALL_CALLBACK
                || expression->as.call.kind == BONE_IR_CALL_CAPABILITY) {
                walk(ir, expression->as.call.callee, visit, context, depth);
            }
            if (expression->as.call.kind == BONE_IR_CALL_METHOD) {
                walk(ir, expression->as.call.receiver, visit, context, depth);
            }
            walk_operands(ir, expression->as.call.operands, visit, context, depth);
            break;
        case BONE_IR_EXPR_BOUND_OPERATION:
            walk(ir, expression->as.operation.receiver, visit, context, depth);
            break;
        case BONE_IR_EXPR_RECORD:
            if (expression->as.record.base != BONE_IR_NONE) {
                walk(ir, expression->as.record.base, visit, context, depth);
            }
            walk_operands(ir, expression->as.record.fields, visit, context, depth);
            break;
        case BONE_IR_EXPR_TUPLE:
            walk_operands(ir, expression->as.tuple.operands, visit, context, depth);
            break;
        case BONE_IR_EXPR_COLLECTION:
            walk_operands(ir, expression->as.collection.operands, visit, context, depth);
            break;
        case BONE_IR_EXPR_IF:
            walk(ir, expression->as.if_expr.condition, visit, context, depth);
            walk(ir, expression->as.if_expr.then_branch, visit, context, depth);
            walk(ir, expression->as.if_expr.else_branch, visit, context, depth);
            break;
        case BONE_IR_EXPR_MATCH:
            walk(ir, expression->as.match_expr.scrutinee, visit, context, depth);
            walk_arms(ir, expression->as.match_expr.arms, visit, context, depth);
            break;
        case BONE_IR_EXPR_TRY:
            walk(ir, expression->as.try_expr.call, visit, context, depth);
            walk_arms(ir, expression->as.try_expr.arms, visit, context, depth);
            break;
        case BONE_IR_EXPR_ITERATION:
            walk(ir, expression->as.iteration.source, visit, context, depth);
            walk(ir, expression->as.iteration.range_end, visit, context, depth);
            walk(ir, expression->as.iteration.body, visit, context, depth);
            break;
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
                const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
                    expression->as.block.statements.offset + index]];
                walk(ir, statement->target, visit, context, depth);
                walk(ir, statement->condition, visit, context, depth);
                walk(ir, statement->expression, visit, context, depth);
                walk(ir, statement->else_block, visit, context, depth);
                for (size_t clause = 0; clause < statement->loop_obligations.count; ++clause) {
                    walk(ir, ir->loop_obligations[
                        statement->loop_obligations.offset + clause].expression,
                        visit, context, depth);
                }
            }
            break;
        default: break;
    }
}

static void add_edge(Graph *graph, BoneIrCallableId to, BoneIrExpressionId call) {
    if (graph->failed || to >= graph->ir->callable_count) return;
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

/* Whether a value passed for an open callback is one whose calls the graph
   already has (see the comment at the top). */
static bool known_callback(const Graph *graph, BoneIrExpressionId id) {
    const BoneIr *ir = graph->ir;
    if (id >= ir->expression_count) return false;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_PLACE) {
        const BoneIrPlace *place = &ir->places[expression->as.place];
        if (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && place->projections.count == 0
            && place->local < ir->local_count
            && graph->initializers[place->local] != BONE_IR_NONE) {
            expression = &ir->expressions[graph->initializers[place->local]];
        } else {
            return open_row(ir, expression->type, graph->from);
        }
    }
    return expression->kind == BONE_IR_EXPR_LAMBDA
        || named_function(ir, expression) != BONE_IR_NONE;
}

/* Whether a direct call passes, for a parameter whose type's row is the
   callee's row parameter, a value whose calls the graph does not have. */
static bool passes_unknown_value(const Graph *graph, const BoneIrExpression *call) {
    const BoneIr *ir = graph->ir;
    BoneIrCallableId callee = call->as.call.callable;
    if (callee >= ir->callable_count) return false;
    BoneIrSlice parameters = ir->callables[callee].parameters;
    for (size_t index = 0; index < call->as.call.operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[call->as.call.operands.offset + index];
        if (operand->formal >= parameters.count) continue;
        BoneIrLocalId parameter = ir->roots[parameters.offset + operand->formal];
        if (open_row(ir, ir->locals[parameter].type, callee)
            && !known_callback(graph, operand->value)) return true;
    }
    return false;
}

static void collect(void *context, BoneIrExpressionId id) {
    Graph *graph = context;
    const BoneIr *ir = graph->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_LAMBDA) {
        /* The lambda's body is part of the function that creates it. */
        BoneIrCallableId lambda = expression->as.lambda.callable;
        if (lambda < ir->callable_count) walk(ir, ir->callables[lambda].body, collect, graph, 0);
        return;
    }
    BoneIrCallableId named = named_function(ir, expression);
    if (named != BONE_IR_NONE) {
        /* The callee of a direct call is not visited: this is a value. */
        if (named < ir->callable_count) graph->named[named] = true;
        add_edge(graph, named, BONE_IR_NONE);
        return;
    }
    if (expression->kind != BONE_IR_EXPR_CALL) return;
    switch (expression->as.call.kind) {
        case BONE_IR_CALL_FUNCTION:
            add_edge(graph, expression->as.call.callable, id);
            if (passes_unknown_value(graph, expression)) graph->calls_value = true;
            break;
        case BONE_IR_CALL_CALLBACK:
            if (!open_row(ir, ir->expressions[expression->as.call.callee].type, graph->from)) {
                graph->calls_value = true;
            }
            break;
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

/* Strongly connected components (Tarjan), numbered from 1. */
typedef struct {
    const Edge *edges;
    const size_t *first;
    size_t *index;
    size_t *low;
    bool *on_stack;
    size_t *stack;
    size_t depth;
    size_t next_index;
    size_t *component;
    size_t components;
} Tarjan;

static void strongly_connect(Tarjan *tarjan, size_t node) {
    tarjan->index[node] = tarjan->low[node] = ++tarjan->next_index;
    tarjan->stack[tarjan->depth++] = node;
    tarjan->on_stack[node] = true;
    for (size_t edge = tarjan->first[node]; edge < tarjan->first[node + 1]; ++edge) {
        size_t next = tarjan->edges[edge].to;
        if (tarjan->index[next] == 0) {
            strongly_connect(tarjan, next);
            if (tarjan->low[next] < tarjan->low[node]) tarjan->low[node] = tarjan->low[next];
        } else if (tarjan->on_stack[next] && tarjan->index[next] < tarjan->low[node]) {
            tarjan->low[node] = tarjan->index[next];
        }
    }
    if (tarjan->low[node] != tarjan->index[node]) return;
    ++tarjan->components;
    size_t member;
    do {
        member = tarjan->stack[--tarjan->depth];
        tarjan->on_stack[member] = false;
        tarjan->component[member] = tarjan->components;
    } while (member != node);
}

static int edge_order(const void *left, const void *right) {
    const Edge *a = left;
    const Edge *b = right;
    if (a->from != b->from) return a->from < b->from ? -1 : 1;
    if (a->to != b->to) return a->to < b->to ? -1 : 1;
    return a->call < b->call ? -1 : a->call > b->call;
}

/* Structural recursion */

/* A callable's inputs: its parameters, then its receiver when it has one. */
static size_t input_count(const BoneIrCallable *callable) {
    return callable->parameters.count + (callable->receiver != BONE_IR_NONE ? 1u : 0u);
}

static BoneIrLocalId input_local(const BoneIr *ir, const BoneIrCallable *callable, size_t input) {
    return input < callable->parameters.count
        ? ir->roots[callable->parameters.offset + input] : callable->receiver;
}

/* Marks, per local: 2 for the input itself, 1 for a strict part of it. */
typedef struct {
    const BoneIr *ir;
    unsigned char *marks;
} Parts;

static void mark_pattern(Parts *parts, BoneIrPatternId id, bool strict, size_t depth) {
    const BoneIr *ir = parts->ir;
    if (id >= ir->pattern_count || depth > 1000) return;
    const BoneIrPattern *pattern = &ir->patterns[id];
    if (pattern->kind == BONE_IR_PATTERN_BINDING && pattern->binding < ir->local_count
        && strict && parts->marks[pattern->binding] == 0) {
        parts->marks[pattern->binding] = 1;
    }
    /* An alternative stands where the alternatives do; anything else's
       children are strict parts. */
    for (size_t index = 0; index < pattern->children.count; ++index) {
        mark_pattern(parts, ir->pattern_children[pattern->children.offset + index].pattern,
            strict || pattern->kind != BONE_IR_PATTERN_OR, depth + 1);
    }
}

/* The mark of what the place is rooted in, 1 when it is a strict part. */
static unsigned char place_mark(const Parts *parts, BoneIrExpressionId id) {
    const BoneIr *ir = parts->ir;
    if (id >= ir->expression_count || ir->expressions[id].kind != BONE_IR_EXPR_PLACE) return 0;
    const BoneIrPlace *place = &ir->places[ir->expressions[id].as.place];
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL || place->local >= ir->local_count) return 0;
    unsigned char mark = parts->marks[place->local];
    return mark == 2 && place->projections.count != 0 ? 1 : mark;
}

static void find_parts(void *context, BoneIrExpressionId id) {
    Parts *parts = context;
    const BoneIr *ir = parts->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_MATCH) {
        unsigned char mark = place_mark(parts, expression->as.match_expr.scrutinee);
        if (mark == 0) return;
        BoneIrSlice arms = expression->as.match_expr.arms;
        for (size_t index = 0; index < arms.count; ++index) {
            mark_pattern(parts, ir->arms[ir->arm_ids[arms.offset + index]].pattern,
                mark == 1, 0);
        }
    } else if (expression->kind == BONE_IR_EXPR_ITERATION
        && expression->as.iteration.range_end == BONE_IR_NONE
        && place_mark(parts, expression->as.iteration.source) != 0) {
        /* The elements of a list, the entries of a map. */
        mark_pattern(parts, expression->as.iteration.pattern, true, 0);
    }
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
    size_t budget;
} Search;

static bool edge_holds(const Search *search, const Edge *edge) {
    const BoneIr *ir = search->ir;
    size_t from = search->position[edge->from];
    size_t to = search->position[edge->to];
    unsigned char *marks = search->marks[search->input_offset[from] + search->chosen[from]];
    if (edge->call == BONE_IR_NONE || marks == NULL) return false;
    BoneIrExpressionId value = argument(ir, edge->call, &ir->callables[edge->to],
        search->chosen[to]);
    Parts parts = {.ir = ir, .marks = marks};
    return place_mark(&parts, value) == 1;
}

static bool choose(Search *search, size_t member) {
    if (search->budget == 0) return false;
    --search->budget;
    if (member == search->member_count) return true;
    const BoneIrCallable *callable = &search->ir->callables[search->members[member]];
    for (size_t input = 0; input < input_count(callable); ++input) {
        if (search->marks[search->input_offset[member] + input] == NULL) continue;
        search->chosen[member] = input;
        bool holds = true;
        for (size_t index = 0; holds && index < search->edge_count; ++index) {
            const Edge *edge = &search->edges[index];
            size_t from = search->position[edge->from];
            size_t to = search->position[edge->to];
            if ((from == member && to <= member) || (to == member && from < member)) {
                holds = edge_holds(search, edge);
            }
        }
        if (holds && choose(search, member + 1)) return true;
    }
    return false;
}

/* Whether every call along the cycle passes a strict part of a parameter. */
static bool structural(const BoneIr *ir, const size_t *members, size_t member_count,
    const Edge *edges, size_t edge_count, size_t *position, bool *failed) {
    for (size_t index = 0; index < edge_count; ++index) {
        if (edges[index].call == BONE_IR_NONE) return false;
    }
    size_t total = 0;
    size_t *input_offset = calloc(member_count + 1, sizeof(*input_offset));
    size_t *chosen = calloc(member_count + 1, sizeof(*chosen));
    if (input_offset == NULL || chosen == NULL) {
        free(input_offset);
        free(chosen);
        *failed = true;
        return false;
    }
    for (size_t member = 0; member < member_count; ++member) {
        input_offset[member] = total;
        total += input_count(&ir->callables[members[member]]);
    }
    unsigned char **marks = calloc(total + 1, sizeof(*marks));
    bool any = marks != NULL;
    if (marks == NULL) *failed = true;
    for (size_t member = 0; marks != NULL && member < member_count && !*failed; ++member) {
        const BoneIrCallable *callable = &ir->callables[members[member]];
        bool member_any = false;
        for (size_t input = 0; input < input_count(callable); ++input) {
            BoneIrLocalId local = input_local(ir, callable, input);
            if (local >= ir->local_count || ir->locals[local].access == BONE_ACCESS_EXCLUSIVE
                || (input >= callable->parameters.count
                    && callable->receiver_access == BONE_ACCESS_EXCLUSIVE)
                || bone_ir_expression_assigns(ir, callable->body, local)) continue;
            unsigned char *mark = calloc(ir->local_count + 1, 1);
            if (mark == NULL) {
                *failed = true;
                break;
            }
            mark[local] = 2;
            /* A wrapper's source is a strict part of the wrapper. */
            BoneIrLocalId source = callable->capability_source;
            if (local == callable->receiver && source < ir->local_count
                && !bone_ir_expression_assigns(ir, callable->body, source)) {
                mark[source] = 1;
            }
            Parts parts = {.ir = ir, .marks = mark};
            walk(ir, callable->body, find_parts, &parts, 0);
            marks[input_offset[member] + input] = mark;
            member_any = true;
        }
        any = any && member_any;
    }
    bool holds = false;
    if (any && !*failed) {
        Search search = {
            .ir = ir, .members = members, .member_count = member_count, .marks = marks,
            .input_offset = input_offset, .edges = edges, .edge_count = edge_count,
            .chosen = chosen, .position = position, .budget = 100000,
        };
        holds = choose(&search, 0);
    }
    for (size_t index = 0; marks != NULL && index < total; ++index) free(marks[index]);
    free(marks);
    free(input_offset);
    free(chosen);
    return holds;
}

bool bone_ir_check_recursion(BoneIr *ir, BoneDiagnostics *diagnostics) {
    size_t count = ir->callable_count;
    if (count == 0) return true;
    BoneIrExpressionId *initializers = malloc((ir->local_count + 1) * sizeof(*initializers));
    Graph graph = {.ir = ir, .named = calloc(count, sizeof(bool)), .initializers = initializers};
    bool *calls_value = calloc(count, sizeof(bool));
    if (graph.named == NULL || calls_value == NULL || initializers == NULL) {
        free(graph.named);
        free(calls_value);
        free(initializers);
        return false;
    }
    for (size_t local = 0; local < ir->local_count; ++local) initializers[local] = BONE_IR_NONE;
    for (size_t index = 0; index < ir->statement_count; ++index) {
        const BoneIrStatement *statement = &ir->statements[index];
        if (statement->kind == BONE_IR_STATEMENT_LET && statement->local < ir->local_count
            && !ir->locals[statement->local].mutable) {
            initializers[statement->local] = statement->expression;
        }
    }
    for (BoneIrCallableId callable = 0; callable < count && !graph.failed; ++callable) {
        /* A lambda's body is walked with the function that contains it. */
        if (ir->callables[callable].kind == BONE_IR_CALLABLE_LAMBDA) continue;
        graph.from = callable;
        graph.calls_value = false;
        walk(ir, ir->callables[callable].body, collect, &graph, 0);
        graph.in_contract = true;
        BoneIrSlice contracts = ir->callables[callable].contracts;
        for (size_t index = 0; index < contracts.count; ++index) {
            const BoneIrObligation *obligation
                = &ir->obligations[ir->obligation_ids[contracts.offset + index]];
            walk(ir, obligation->predicate, collect, &graph, 0);
            walk(ir, obligation->error, collect, &graph, 0);
            for (size_t snapshot = 0; snapshot < obligation->snapshots.count; ++snapshot) {
                walk(ir, ir->snapshots[obligation->snapshots.offset + snapshot].operand,
                    collect, &graph, 0);
            }
        }
        graph.in_contract = false;
        calls_value[callable] = graph.calls_value;
    }
    for (BoneIrCallableId callable = 0; callable < count && !graph.failed; ++callable) {
        if (!calls_value[callable]) continue;
        graph.from = callable;
        for (BoneIrCallableId target = 0; target < count; ++target) {
            if (graph.named[target]) add_edge(&graph, target, BONE_IR_NONE);
        }
    }
    free(calls_value);
    free(initializers);
    size_t *first = calloc(count + 2, sizeof(*first));
    size_t *index = calloc(count, sizeof(*index));
    size_t *low = calloc(count, sizeof(*low));
    bool *on_stack = calloc(count, sizeof(*on_stack));
    size_t *stack = calloc(count, sizeof(*stack));
    size_t *component = calloc(count, sizeof(*component));
    size_t *members = calloc(count, sizeof(*members));
    size_t *position = calloc(count, sizeof(*position));
    bool *cyclic = calloc(count + 1, sizeof(*cyclic));
    bool failed = graph.failed || first == NULL || index == NULL || low == NULL
        || on_stack == NULL || stack == NULL || component == NULL || members == NULL
        || position == NULL || cyclic == NULL;
    if (!failed) {
        if (graph.count > 1) qsort(graph.edges, graph.count, sizeof(*graph.edges), edge_order);
        for (size_t edge = 0; edge < graph.count; ++edge) ++first[graph.edges[edge].from + 1];
        for (size_t node = 0; node < count; ++node) first[node + 1] += first[node];
        Tarjan tarjan = {
            .edges = graph.edges, .first = first, .index = index, .low = low,
            .on_stack = on_stack, .stack = stack, .component = component,
        };
        for (size_t node = 0; node < count; ++node) {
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
        for (size_t cycle = 1; cycle <= tarjan.components && !failed; ++cycle) {
            if (!cyclic[cycle]) continue;
            size_t member_count = 0;
            bool unmeasured = false;
            for (size_t node = 0; node < count; ++node) {
                if (component[node] != cycle) continue;
                position[node] = member_count;
                members[member_count++] = node;
                unmeasured = unmeasured || (!diverges(ir, &ir->callables[node])
                    && bone_ir_callable_measure(ir, node) == NULL);
            }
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
            bool exempt = (!unmeasured && !through_contract)
                || structural(ir, members, member_count, edges, inside, position, &failed);
            free(edges);
            for (size_t member = 0; !exempt && !failed && member < member_count; ++member) {
                const BoneIrCallable *callable = &ir->callables[members[member]];
                bool measured = bone_ir_callable_measure(ir, members[member]) != NULL;
                if (diverges(ir, callable) || (measured && !through_contract)) continue;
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
    free(graph.named);
    free(first);
    free(index);
    free(low);
    free(on_stack);
    free(stack);
    free(component);
    free(members);
    free(position);
    free(cyclic);
    return !failed;
}
