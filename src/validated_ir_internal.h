#ifndef BONE_VALIDATED_IR_INTERNAL_H
#define BONE_VALIDATED_IR_INTERNAL_H

#include "bone/compilation.h"
#include "bone/interpreter.h"
#include "bone/ir.h"

struct BoneValidatedIr {
    BoneIr ir;
};

/*
 * Runs any free function of the program with the request's arguments, the
 * entry point included, for tools that call functions directly. Host
 * callbacks are not accepted, so a function that needs a capability cannot
 * be given one.
 */
bool bone_validated_ir_interpret_function(
    const BoneValidatedIr *validated,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
);
/*
 * Whether value, a value of the underlying type, satisfies the predicate of
 * the refined type `definition`, which takes no type parameters. False with
 * BONE_INTERPRETER_REFINEMENT_VIOLATION when it does not, and with another
 * code when the predicate could not be evaluated. Only limits and stack_bytes
 * are taken from budget, when it is not NULL.
 */
bool bone_validated_ir_refinement_holds(
    const BoneValidatedIr *validated,
    BoneIrDefinitionId definition,
    const BoneInterpreterValue *value,
    const BoneInterpreterRequest *budget,
    BoneInterpreterResult *result
);

#endif
