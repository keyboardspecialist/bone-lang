#ifndef SOL_MIR_RUNTIME_CONVENTIONS_INTERNAL_H
#define SOL_MIR_RUNTIME_CONVENTIONS_INTERNAL_H

#include "sol/mir_runtime_conventions.h"

static inline bool sol_mir_runtime_signature_is_owned_i64_scalars(
    const SolMirRuntimeConventions *owner, const SolMirRuntimeSignature *signature) {
    if (!owner || !owner->concrete || !signature || !owner->signature_slots
        || signature->origin != SOL_MIR_RUNTIME_SIGNATURE_INTERNAL
        || signature->slots.count < 1 || signature->slots.count > 2
        || signature->slots.offset > owner->signature_slot_count
        || signature->slots.count > owner->signature_slot_count - signature->slots.offset
        || signature->result_class != SOL_MIR_RUNTIME_RESULT_VALUE)
        return false;
    const SolMirRepresentation *representation = &owner->concrete->representation;
    if (!representation->recipes || signature->result >= representation->recipe_count
        || representation->recipes[signature->result].kind != SOL_MIR_RECIPE_INT64)
        return false;
    for (size_t i = 0; i < signature->slots.count; ++i) {
        const SolMirRuntimeSignatureSlot *slot = &owner->signature_slots[signature->slots.offset + i];
        if (slot->role != SOL_MIR_RUNTIME_SLOT_PARAMETER || slot->formal != i
            || slot->access != SOL_ACCESS_OWNED || slot->recipe >= representation->recipe_count
            || representation->recipes[slot->recipe].kind != SOL_MIR_RECIPE_INT64)
            return false;
    }
    return true;
}

bool sol_mir_runtime_conventions_internal_validation_requirements(
    const SolMirRuntimeConventions *owner,
    size_t *work,
    size_t *scratch,
    SolDiagnostics *diagnostics
);

#endif
