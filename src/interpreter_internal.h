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
} Interpreter;

/* Records the run's failure unless one is already recorded. */
void sol_interpreter_fail(Interpreter *interpreter, SolInterpreterCode code,
    SolSpan span, const char *format, ...);

/* Budgets: each charges work the interpreter is about to do, or reports the
   limit that work would exceed. */
bool sol_interpreter_charge_steps(Interpreter *interpreter, SolSpan span, size_t steps);
bool sol_interpreter_charge_values(Interpreter *interpreter, SolSpan span, size_t nodes);
bool sol_interpreter_charge_text(Interpreter *interpreter, SolSpan span, size_t bytes);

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
