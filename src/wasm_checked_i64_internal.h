#ifndef SOL_WASM_CHECKED_I64_INTERNAL_H
#define SOL_WASM_CHECKED_I64_INTERNAL_H

#include <binaryen-c.h>
#include <sol/mir_runtime_lowered_program.h>

#include <stdbool.h>
#include <stdint.h>

/* The adapter owns physical storage, metering and packet/cleanup encoding.
 * The operation and its route are borrowed from the authenticated owner. */
typedef struct {
    void *context;
    BinaryenModuleRef module;
    BinaryenExpressionRef (*constant)(BinaryenModuleRef, struct BinaryenLiteral);
    BinaryenExpressionRef (*binary)(BinaryenModuleRef, BinaryenOp,
        BinaryenExpressionRef, BinaryenExpressionRef);
    BinaryenExpressionRef (*branch)(BinaryenModuleRef, BinaryenExpressionRef,
        BinaryenExpressionRef, BinaryenExpressionRef);
    BinaryenExpressionRef (*read_value)(void *, SolMirMaterializedValueId);
    BinaryenExpressionRef (*read_temporary)(void *, SolMirMaterializedTemporaryId);
    BinaryenExpressionRef (*store)(void *, size_t, BinaryenExpressionRef);
    bool (*failure)(void *, const SolMirRuntimeCleanupEvent *,
        const SolMirRuntimeCleanupTransition *, size_t, SolMirRuntimeFailureCode,
        BinaryenExpressionRef *);
    bool (*append)(void *, BinaryenExpressionRef);
    bool (*consume)(void *, SolMirMaterializedTemporaryId);
} SolWasmCheckedI64Adapter;

unsigned sol_wasm_checked_i64_opcode_failures(SolMirOperationOpcode opcode);
uint32_t sol_wasm_checked_i64_failure_mask(unsigned failures);
bool sol_wasm_checked_i64_opcode(const SolMirOperationArithmeticPlan *plan);
bool sol_wasm_checked_i64_emit(const SolWasmCheckedI64Adapter *adapter,
    const SolMirRuntimeLoweredProgram *owner, size_t instruction,
    const SolMirOperationArithmeticPlan *plan, size_t destination);

#endif
