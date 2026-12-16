#ifndef BONE_INTERPRETER_INTERNAL_H
#define BONE_INTERPRETER_INTERNAL_H

#include "bone/interpreter.h"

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
    BoneInterpreterValue value;
    BoneIrTypeId error_type;
    BoneSpan fail_span;
    /* The call that failed, once the failure has left the function that
       raised it: a `try` recovers only from failures of its own call. */
    const BoneIrExpression *failed_call;
} Flow;

typedef struct Frame Frame;
typedef struct FrameStorage FrameStorage;

struct Frame {
    Frame *parent;
    /* The call that made the frame, when a call made it: a function's or an
       operation's frame, and the frame that checks their contracts. */
    BoneSpan call;
    bool called;
    /* Where the arrays below are kept (interpreter.c). */
    FrameStorage *storage;
    BoneInterpreterValue *locals;
    bool *bound;
    bool *registered;
    void **authority_roots;
    bool *authority_known;
    BoneIrLocalId *binding_order;
    size_t binding_count;
    const BoneIrTypeId *type_arguments;
    size_t type_argument_count;
    BoneIrGenericParameterId type_parameter_offset;
    const BoneIrDispatchEvidence *evidence;
    size_t evidence_count;
    /* In a frame that checks contracts, the callable whose they are. */
    BoneIrCallableId contract_callable;
    const BoneIrObligation *contract_obligation;
    const BoneInterpreterValue *contract_result;
    const BoneInterpreterValue *contract_self;
    BoneInterpreterValue *contract_snapshots;
};

/* A cycle's most recent activation on the call stack: whether it runs, or
   passes on, a measure, that measure, the lambda it is plus one, or 0 when
   it is a function, and the call depth of the cycle's most recent function
   activation, or 0 when none is running. */
typedef struct {
    bool measured;
    int64_t measure;
    BoneIrCallableId lambda;
    size_t base;
} CycleMeasure;

typedef struct {
    const BoneInterpreterRequest *request;
    BoneInterpreterResult *result;
    Frame *frame;
    size_t depth;
    uintptr_t stack_base;
    /* The call a `try` is about to evaluate; the call takes the mark when it
       starts, so that it covers no call among its operands. */
    const BoneIrExpression *tried_call;
    /* The measure of the recursive function whose body is running, and its
       cycle (BoneIrCallable.cycle); cycle is 0 when the body running has no
       measure, and while contracts are evaluated. */
    size_t measure_cycle;
    int64_t measure;
    /* For each cycle of calls (indexed by BoneIrCallable.cycle), its most
       recent activation on the call stack: a function's measure, if it has
       one and is running its body, or the measure a lambda passes on, which
       the lambda's calls into the cycle are compared against. Allocated
       when the first callable on a cycle is called. */
    CycleMeasure *cycle_measures;
    size_t cycle_count;
    /* For each lambda that lies on a cycle of lambdas alone, the `base`
       plus one of its cycle when the lambda's most recent activation began,
       or 0 when it is not running: it may not be entered again before a
       function of its cycle is. Allocated with cycle_measures. */
    size_t *lambda_marks;
    /* Arrays of frames that have ended, for the frames to come. */
    FrameStorage *spare;
    /* When the request asks why a test is false: which expressions are the
       conjuncts of its final expression (see BoneInterpreterExplanation). */
    bool *conjuncts;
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
} BoneValueWalk;

bool bone_value_walk_push(BoneValueWalk *walk, const void *item);
/* False when the stack is empty. */
bool bone_value_walk_pop(BoneValueWalk *walk, void *item);
void bone_value_walk_free(BoneValueWalk *walk);

/* Records the run's failure unless one is already recorded. */
void bone_interpreter_fail(Interpreter *interpreter, BoneInterpreterCode code,
    BoneSpan span, const char *format, ...);

/* Budgets: each charges work the interpreter is about to do, or reports the
   limit that work would exceed. */
bool bone_interpreter_charge_steps(Interpreter *interpreter, BoneSpan span, size_t steps);
bool bone_interpreter_charge_values(Interpreter *interpreter, BoneSpan span, size_t nodes);
bool bone_interpreter_charge_text(Interpreter *interpreter, BoneSpan span, size_t bytes);
/* Whether what the value and text budgets have counted is within the memory
   limit; fails the run when it is not. */
bool bone_interpreter_within_memory(Interpreter *interpreter);

/* The evaluator, for the data layer. */
Flow bone_interpreter_evaluate(Interpreter *interpreter, BoneIrExpressionId expression);
Flow bone_interpreter_flow(FlowKind kind);
/* Another holder of a value, sharing its parts, charged as one value node. */
bool bone_interpreter_clone(Interpreter *interpreter, BoneSpan span,
    BoneInterpreterValue *destination, const BoneInterpreterValue *source);
/* The slot of a bound local in the innermost frame that binds it, or NULL. */
BoneInterpreterValue *bone_interpreter_local(Interpreter *interpreter, BoneIrLocalId local);
/* The part of `base` a field, tuple or value projection selects, or NULL. */
BoneInterpreterValue *bone_interpreter_place_part(Interpreter *interpreter,
    BoneInterpreterValue *base, const BoneIrProjection *projection);
/* Stores a value, which is taken, in a local or in a part of one reached
   through fields alone; false when the run failed. */
bool bone_interpreter_update_place(Interpreter *interpreter, const BoneIrPlace *place,
    BoneInterpreterValue *value);
/* One step per projection of a place that is about to be written. */
bool bone_interpreter_charge_place(Interpreter *interpreter, const BoneIrPlace *place,
    BoneSpan span);
bool bone_interpreter_compound_integer(Interpreter *interpreter, BoneTokenKind operator_kind,
    int64_t left, int64_t right, BoneSpan span, int64_t *result);
/* Structural equality. Two maps are equal when they hold the same keys with
   equal values, in whatever order. */
bool bone_interpreter_values_equal(const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, bool *supported);
/* A hash of a value that agrees with structural equality: equal values have
   equal hashes. False when memory ran out. */
bool bone_interpreter_value_hash(const BoneInterpreterValue *value, uint64_t *hash);
/* 1 when the pattern matches, with the values its bindings take appended to
   `leaves` in binding order; 0 when it does not; -1 when the run failed. */
int bone_interpreter_match(Interpreter *interpreter, BoneIrPatternId pattern,
    const BoneInterpreterValue *value, const BoneInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity);
bool bone_interpreter_bind(Interpreter *interpreter, BoneIrLocalId local,
    const BoneInterpreterValue *value, BoneSpan span);
void bone_interpreter_unbind(Interpreter *interpreter, BoneIrSlice cleanup);

/* The shared blocks text bytes are kept in (see BoneInterpreterText). */

/* A block for `bytes` bytes of text, referred to once; NULL when memory runs out. */
char *bone_interpreter_text_block(size_t bytes);
/* The block of a text referred to once, grown or shrunk to `capacity` bytes;
   NULL, with the block as it was, when memory runs out. */
char *bone_interpreter_text_block_resize(char *bytes, size_t capacity);
/* Whether another value refers to the bytes of the text too. */
bool bone_interpreter_text_shared(const BoneInterpreterText *text);
/* Drops the text's reference to its bytes, freeing them at the last. */
void bone_interpreter_text_drop(BoneInterpreterText *text);

/* Lists and maps (interpreter_data.c). */

/* Builds the index of a map that has none (see BoneInterpreterCollection);
   false when memory ran out. */
bool bone_interpreter_map_index(BoneInterpreterCollection *map);
/* Drops one reference to a storage, freeing it with its items at the last. */
void bone_interpreter_collection_release(BoneInterpreterCollection *collection, bool map);
bool bone_interpreter_list_concat(Interpreter *interpreter, const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, BoneSpan span, BoneInterpreterValue *output);
/* `[a, b]` or `[k: v]`. */
Flow bone_interpreter_collection(Interpreter *interpreter, const BoneIrExpression *expression);
/* A `for` loop or a quantifier. */
Flow bone_interpreter_iteration(Interpreter *interpreter, const BoneIrExpression *expression);
/* Whether a place has a `base[index]` step. */
bool bone_interpreter_place_indexed(const BoneIr *ir, const BoneIrPlace *place);
/* Reads a place that has one. */
Flow bone_interpreter_read_indexed(Interpreter *interpreter,
    const BoneIrExpression *expression, const BoneIrPlace *place);
/* `place = value` and `place op= value`: yields unit once the place is written. */
Flow bone_interpreter_assign(Interpreter *interpreter, const BoneIrStatement *statement);

/* `+` joins two texts; `<`, `<=`, `>` and `>=` order them. */
bool bone_interpreter_text_binary(Interpreter *interpreter, BoneTokenKind operator_kind,
    const BoneInterpreterText *left, const BoneInterpreterText *right, BoneSpan span,
    BoneInterpreterValue *output);

/*
 * Runs the implementation of an intrinsic function on its arguments, in
 * parameter order, and stores what it returns in `result`. False when the
 * run failed; the failure is then recorded.
 */
bool bone_interpreter_intrinsic(Interpreter *interpreter, BoneIntrinsic intrinsic,
    const BoneInterpreterValue *arguments, BoneSpan span,
    BoneInterpreterValue *result);

#endif
