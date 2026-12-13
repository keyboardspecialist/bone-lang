#ifndef SOL_VALIDATED_IR_INTERNAL_H
#define SOL_VALIDATED_IR_INTERNAL_H

#include "sol/compilation.h"
#include "sol/interpreter.h"
#include "sol/ir.h"
#include "sol/parser.h"

struct SolValidatedIr {
    SolIr ir;
    /* Transferred parser items, present only for the private scalar take. */
    SolSyntaxItem *declaration_items;
    size_t declaration_item_count;
};

SolCompilationOutcome sol_compilation_take_ir_with_declarations(
    SolCompilationSession *session, SolValidatedIr **validated);
SolCompilationOutcome sol_compilation_compile_wasm_path(
    SolCompilationSession *session, const char *path);
bool sol_validated_ir_interpret_run_i64(const SolValidatedIr *validated,
    const int64_t *values, size_t count, SolInterpreterResult *result);
/* As above, taking only limits and stack_bytes from budget when it is not NULL. */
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

#endif
