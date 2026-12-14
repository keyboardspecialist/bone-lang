#ifndef SOL_VALIDATED_IR_INTERNAL_H
#define SOL_VALIDATED_IR_INTERNAL_H

#include "sol/compilation.h"
#include "sol/interpreter.h"
#include "sol/ir.h"

struct SolValidatedIr {
    SolIr ir;
};

/*
 * Runs the entry point with one or two Int64 values, taking only limits and
 * stack_bytes from budget when it is not NULL.
 */
bool sol_validated_ir_interpret_run_i64_limited(const SolValidatedIr *validated,
    const int64_t *values, size_t count, const SolInterpreterRequest *budget,
    SolInterpreterResult *result);
/*
 * The admission checks of sol_validated_ir_interpret_run_i64_limited,
 * executing nothing: true when it would run the entry with these values,
 * otherwise result holds the rejection it would return.
 */
bool sol_validated_ir_scalar_entry_admit(const SolValidatedIr *validated,
    const int64_t *values, size_t count, SolInterpreterResult *result);
bool sol_ir_entry_is_owned_i64_scalars(const SolIr *ir, SolIrCallableId callable);

/*
 * Runs any free function of the program with the request's arguments, the
 * entry point included, for tools that call functions directly. Host
 * callbacks are not accepted, so a function that needs a capability cannot
 * be given one.
 */
bool sol_validated_ir_interpret_function(
    const SolValidatedIr *validated,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
);
/*
 * Whether value, a value of the underlying type, satisfies the predicate of
 * the refined type `definition`, which takes no type parameters. False with
 * SOL_INTERPRETER_REFINEMENT_VIOLATION when it does not, and with another
 * code when the predicate could not be evaluated. Only limits and stack_bytes
 * are taken from budget, when it is not NULL.
 */
bool sol_validated_ir_refinement_holds(
    const SolValidatedIr *validated,
    SolIrDefinitionId definition,
    const SolInterpreterValue *value,
    const SolInterpreterRequest *budget,
    SolInterpreterResult *result
);

#endif
