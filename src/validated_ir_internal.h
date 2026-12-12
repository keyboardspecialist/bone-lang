#ifndef SOL_VALIDATED_IR_INTERNAL_H
#define SOL_VALIDATED_IR_INTERNAL_H

#include "sol/compilation.h"
#include "sol/ir.h"

struct SolValidatedIr {
    SolIr ir;
};

SolCompilationOutcome sol_compilation_compile_wasm_path(
    SolCompilationSession *session, const char *path);
bool sol_ir_entry_is_owned_i64_scalars(const SolIr *ir, SolIrCallableId callable);

#endif
