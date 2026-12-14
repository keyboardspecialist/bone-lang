#ifndef SOL_INTERPRETER_INTERNAL_H
#define SOL_INTERPRETER_INTERNAL_H

#include "sol/interpreter.h"

/*
 * Shared between the evaluator (interpreter.c) and the data layer it calls
 * (interpreter_data.c): text operations and the intrinsics of the standard
 * prelude.
 */

typedef enum {
    FLOW_VALUE, FLOW_RETURN, FLOW_BREAK, FLOW_CONTINUE, FLOW_ERROR,
    /* A `fail`: like FLOW_RETURN it unwinds to the enclosing call, but the
       call then fails in turn unless a `try ... recover` arm takes it. */
    FLOW_FAIL
} FlowKind;

typedef struct {
    FlowKind kind;
    /* For FLOW_FAIL the error value, with its type and the `fail` site. */
    SolInterpreterValue value;
    SolIrTypeId error_type;
    SolSpan fail_span;
    /* The call that failed, once the failure has left the function that
       raised it: a `try` recovers only from failures of its own call. */
    const SolIrExpression *failed_call;
} Flow;

typedef struct Frame Frame;
typedef struct Handler Handler;

struct Frame {
    Frame *parent;
    SolInterpreterValue *locals;
    bool *bound;
    bool *registered;
    void **authority_roots;
    bool *authority_known;
    SolIrLocalId *binding_order;
    size_t binding_count;
    const SolIrTypeId *type_arguments;
    size_t type_argument_count;
    SolIrGenericParameterId type_parameter_offset;
    const SolIrDispatchEvidence *evidence;
    size_t evidence_count;
    /* In a frame that checks contracts, the callable whose they are. */
    SolIrCallableId contract_callable;
    const SolIrObligation *contract_obligation;
    const SolInterpreterValue *contract_result;
    const SolInterpreterValue *contract_self;
    SolInterpreterValue *contract_snapshots;
    bool *contract_snapshot_bound;
};

struct Handler {
    Handler *parent;
    SolIrCallableId source;
    SolIrCallableId provider_callable;
    const char *effect_name;
    void *root;
    SolInterpreterValue provider;
};

typedef struct {
    const SolInterpreterRequest *request;
    SolInterpreterResult *result;
    Frame *frame;
    Handler *handler;
    size_t depth;
    uintptr_t stack_base;
    /* The call a `try` is about to evaluate; the call takes the mark when it
       starts, so that it covers no call among its operands. */
    const SolIrExpression *tried_call;
    /* The measure of the recursive function whose body is running, and its
       cycle (SolIrCallable.cycle); cycle is 0 when the body running has no
       measure, and while contracts are evaluated. */
    size_t measure_cycle;
    int64_t measure;
} Interpreter;

/*
 * A stack of items of `size` bytes. Values are trees of any depth, so the
 * walks over them (copy, free, equality, rendering) keep their own stack
 * instead of recursing on the native one.
 */
typedef struct {
    unsigned char *items;
    size_t size;
    size_t count;
    size_t capacity;
} SolValueWalk;

bool sol_value_walk_push(SolValueWalk *walk, const void *item);
/* False when the stack is empty. */
bool sol_value_walk_pop(SolValueWalk *walk, void *item);
void sol_value_walk_free(SolValueWalk *walk);

/* Records the run's failure unless one is already recorded. */
void sol_interpreter_fail(Interpreter *interpreter, SolInterpreterCode code,
    SolSpan span, const char *format, ...);

/* Budgets: each charges work the interpreter is about to do, or reports the
   limit that work would exceed. */
bool sol_interpreter_charge_steps(Interpreter *interpreter, SolSpan span, size_t steps);
bool sol_interpreter_charge_values(Interpreter *interpreter, SolSpan span, size_t nodes);
bool sol_interpreter_charge_text(Interpreter *interpreter, SolSpan span, size_t bytes);

/* The evaluator, for the data layer. */
Flow sol_interpreter_evaluate(Interpreter *interpreter, SolIrExpressionId expression);
Flow sol_interpreter_flow(FlowKind kind);
/* A copy of a value for the program to hold, charged to the budgets. */
bool sol_interpreter_clone(Interpreter *interpreter, SolSpan span,
    SolInterpreterValue *destination, const SolInterpreterValue *source);
/* The slot of a bound local in the innermost frame that binds it, or NULL. */
SolInterpreterValue *sol_interpreter_local(Interpreter *interpreter, SolIrLocalId local);
/* The part of `base` a field, tuple or value projection selects, or NULL. */
SolInterpreterValue *sol_interpreter_place_part(Interpreter *interpreter,
    SolInterpreterValue *base, const SolIrProjection *projection);
/* Stores a value, which is taken, in a local or in a part of one reached
   through fields alone. */
bool sol_interpreter_update_place(Interpreter *interpreter, const SolIrPlace *place,
    SolInterpreterValue *value, SolSpan span);
/* One step per projection of a place that is about to be written. */
bool sol_interpreter_charge_place(Interpreter *interpreter, const SolIrPlace *place,
    SolSpan span);
bool sol_interpreter_compound_integer(Interpreter *interpreter, SolTokenKind operator_kind,
    int64_t left, int64_t right, SolSpan span, int64_t *result);
/* Structural equality. Two maps are equal when they hold the same keys with
   equal values, in whatever order. */
bool sol_interpreter_values_equal(const SolInterpreterValue *left,
    const SolInterpreterValue *right, bool *supported);
/* 1 when the pattern matches, with the values its bindings take appended to
   `leaves` in binding order; 0 when it does not; -1 when the run failed. */
int sol_interpreter_match(Interpreter *interpreter, SolIrPatternId pattern,
    const SolInterpreterValue *value, const SolInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity);
bool sol_interpreter_bind(Interpreter *interpreter, SolIrLocalId local,
    const SolInterpreterValue *value, SolSpan span);
void sol_interpreter_unbind(Interpreter *interpreter, SolIrSlice cleanup);

/* Lists and maps (interpreter_data.c). */

/* Drops one reference to a storage, freeing it with its items at the last. */
void sol_interpreter_collection_release(SolInterpreterCollection *collection, bool map);
bool sol_interpreter_list_concat(Interpreter *interpreter, const SolInterpreterValue *left,
    const SolInterpreterValue *right, SolSpan span, SolInterpreterValue *output);
/* `[a, b]` or `[k: v]`. */
Flow sol_interpreter_collection(Interpreter *interpreter, const SolIrExpression *expression);
/* A `for` loop or a quantifier. */
Flow sol_interpreter_iteration(Interpreter *interpreter, const SolIrExpression *expression);
/* Whether a place has a `base[index]` step. */
bool sol_interpreter_place_indexed(const SolIr *ir, const SolIrPlace *place);
/* Reads a place that has one. */
Flow sol_interpreter_read_indexed(Interpreter *interpreter,
    const SolIrExpression *expression, const SolIrPlace *place);
/* `place = value` and `place op= value`: yields unit once the place is written. */
Flow sol_interpreter_assign(Interpreter *interpreter, const SolIrStatement *statement);

/* `+` joins two texts; `<`, `<=`, `>` and `>=` order them. */
bool sol_interpreter_text_binary(Interpreter *interpreter, SolTokenKind operator_kind,
    const SolInterpreterText *left, const SolInterpreterText *right, SolSpan span,
    SolInterpreterValue *output);

/*
 * Runs the implementation of an intrinsic function on its arguments, in
 * parameter order, and stores what it returns in `result`. False when the
 * run failed; the failure is then recorded.
 */
bool sol_interpreter_intrinsic(Interpreter *interpreter, SolIntrinsic intrinsic,
    const SolInterpreterValue *arguments, size_t argument_count, SolSpan span,
    SolInterpreterValue *result);

#endif
