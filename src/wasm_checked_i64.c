#include "wasm_checked_i64_internal.h"

#include <limits.h>

unsigned sol_wasm_checked_i64_opcode_failures(SolMirOperationOpcode opcode) {
    switch (opcode) {
        case SOL_MIR_OPERATION_I64_NEG: case SOL_MIR_OPERATION_I64_ADD:
        case SOL_MIR_OPERATION_I64_SUB: case SOL_MIR_OPERATION_I64_MUL:
            return SOL_MIR_OPERATION_FAILURE_OVERFLOW;
        case SOL_MIR_OPERATION_I64_DIV: case SOL_MIR_OPERATION_I64_REM:
            return SOL_MIR_OPERATION_FAILURE_OVERFLOW
                | SOL_MIR_OPERATION_FAILURE_DIVISION_BY_ZERO;
        default: return SOL_MIR_OPERATION_FAILURE_NONE;
    }
}

uint32_t sol_wasm_checked_i64_failure_mask(unsigned failures) {
    uint32_t mask = 0;
    if ((failures & SOL_MIR_OPERATION_FAILURE_OVERFLOW) != 0)
        mask |= UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_INTEGER_OVERFLOW - 1);
    if ((failures & SOL_MIR_OPERATION_FAILURE_DIVISION_BY_ZERO) != 0)
        mask |= UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_DIVISION_BY_ZERO - 1);
    return mask;
}

bool sol_wasm_checked_i64_opcode(const SolMirOperationArithmeticPlan *plan) {
    return sol_wasm_checked_i64_opcode_failures(plan->opcode) != SOL_MIR_OPERATION_FAILURE_NONE
        && plan->failures == sol_wasm_checked_i64_opcode_failures(plan->opcode);
}

static BinaryenExpressionRef i64(const SolWasmCheckedI64Adapter *a, int64_t value) {
    return a->constant(a->module, BinaryenLiteralInt64(value));
}

static BinaryenExpressionRef mul_overflow(const SolWasmCheckedI64Adapter *a,
    BinaryenExpressionRef left, BinaryenExpressionRef right) {
    BinaryenModuleRef m = a->module;
    BinaryenExpressionRef zero = i64(a, 0), minus_one = i64(a, -1);
    BinaryenExpressionRef minimum = i64(a, INT64_MIN);
    BinaryenExpressionRef maximum = i64(a, INT64_MAX);
    BinaryenExpressionRef positive_left = a->binary(m, BinaryenGtSInt64(), left, zero);
    BinaryenExpressionRef positive_right = a->binary(m, BinaryenGtSInt64(), right, zero);
    BinaryenExpressionRef positive = a->branch(m, positive_right,
        a->binary(m, BinaryenGtSInt64(), left,
            a->binary(m, BinaryenDivSInt64(), maximum, right)),
        a->binary(m, BinaryenLtSInt64(), right,
            a->binary(m, BinaryenDivSInt64(), minimum, left)));
    BinaryenExpressionRef negative = a->branch(m, positive_right,
        a->binary(m, BinaryenLtSInt64(), left,
            a->binary(m, BinaryenDivSInt64(), minimum, right)),
        a->binary(m, BinaryenLtSInt64(), left,
            a->binary(m, BinaryenDivSInt64(), maximum, right)));
    BinaryenExpressionRef ordinary = a->branch(m, positive_left, positive, negative);
    return a->branch(m, a->binary(m, BinaryenEqInt64(), left, zero),
        a->constant(m, BinaryenLiteralInt32(0)), a->branch(m,
            a->binary(m, BinaryenEqInt64(), right, zero),
            a->constant(m, BinaryenLiteralInt32(0)), a->branch(m,
                a->binary(m, BinaryenEqInt64(), left, minus_one),
                a->binary(m, BinaryenEqInt64(), right, minimum), a->branch(m,
                    a->binary(m, BinaryenEqInt64(), right, minus_one),
                    a->binary(m, BinaryenEqInt64(), left, minimum), ordinary))));
}

static bool operands(const SolWasmCheckedI64Adapter *a,
    const SolMirOperationArithmeticPlan *plan, BinaryenExpressionRef *left,
    BinaryenExpressionRef *right) {
    *left = plan->compound ? a->read_temporary(a->context, plan->previous)
        : a->read_value(a->context, plan->left);
    *right = plan->opcode == SOL_MIR_OPERATION_I64_NEG ? NULL
        : a->read_value(a->context, plan->right);
    return *left != NULL && (*right != NULL || plan->opcode == SOL_MIR_OPERATION_I64_NEG);
}

static BinaryenExpressionRef checked_value(const SolWasmCheckedI64Adapter *a,
    const SolMirOperationArithmeticPlan *plan) {
    BinaryenExpressionRef left, right;
    if (!operands(a, plan, &left, &right)) return NULL;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_I64_NEG: return a->binary(a->module,
            BinaryenSubInt64(), i64(a, 0), left);
        case SOL_MIR_OPERATION_I64_ADD: return a->binary(a->module,
            BinaryenAddInt64(), left, right);
        case SOL_MIR_OPERATION_I64_SUB: return a->binary(a->module,
            BinaryenSubInt64(), left, right);
        case SOL_MIR_OPERATION_I64_MUL: return a->binary(a->module,
            BinaryenMulInt64(), left, right);
        case SOL_MIR_OPERATION_I64_DIV: return a->binary(a->module,
            BinaryenDivSInt64(), left, right);
        case SOL_MIR_OPERATION_I64_REM: return a->binary(a->module,
            BinaryenRemSInt64(), left, right);
        default: return NULL;
    }
}

static BinaryenExpressionRef checked_overflow(const SolWasmCheckedI64Adapter *a,
    const SolMirOperationArithmeticPlan *plan) {
    BinaryenExpressionRef left, right;
    if (!operands(a, plan, &left, &right)) return NULL;
    BinaryenModuleRef m = a->module;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_I64_NEG:
            return a->binary(m, BinaryenEqInt64(), left, i64(a, INT64_MIN));
        case SOL_MIR_OPERATION_I64_ADD:
            return a->binary(m, BinaryenOrInt32(),
                a->binary(m, BinaryenAndInt32(),
                    a->binary(m, BinaryenGtSInt64(), right, i64(a, 0)),
                    a->binary(m, BinaryenGtSInt64(), left,
                        a->binary(m, BinaryenSubInt64(), i64(a, INT64_MAX), right))),
                a->binary(m, BinaryenAndInt32(),
                    a->binary(m, BinaryenLtSInt64(), right, i64(a, 0)),
                    a->binary(m, BinaryenLtSInt64(), left,
                        a->binary(m, BinaryenSubInt64(), i64(a, INT64_MIN), right))));
        case SOL_MIR_OPERATION_I64_SUB:
            return a->binary(m, BinaryenOrInt32(),
                a->binary(m, BinaryenAndInt32(),
                    a->binary(m, BinaryenLtSInt64(), right, i64(a, 0)),
                    a->binary(m, BinaryenGtSInt64(), left,
                        a->binary(m, BinaryenAddInt64(), i64(a, INT64_MAX), right))),
                a->binary(m, BinaryenAndInt32(),
                    a->binary(m, BinaryenGtSInt64(), right, i64(a, 0)),
                    a->binary(m, BinaryenLtSInt64(), left,
                        a->binary(m, BinaryenAddInt64(), i64(a, INT64_MIN), right))));
        case SOL_MIR_OPERATION_I64_MUL: return mul_overflow(a, left, right);
        case SOL_MIR_OPERATION_I64_DIV: case SOL_MIR_OPERATION_I64_REM:
            return a->binary(m, BinaryenAndInt32(),
                a->binary(m, BinaryenEqInt64(), left, i64(a, INT64_MIN)),
                a->binary(m, BinaryenEqInt64(), right, i64(a, -1)));
        default: return NULL;
    }
}

bool sol_wasm_checked_i64_emit(const SolWasmCheckedI64Adapter *a,
    const SolMirRuntimeLoweredProgram *owner, size_t instruction,
    const SolMirOperationArithmeticPlan *plan, size_t destination) {
    if (instruction >= owner->image_instruction_count || !sol_wasm_checked_i64_opcode(plan))
        return false;
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[instruction];
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    if (row->cleanup_event >= cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    if (event->transitions.offset > cleanup->transition_count
        || event->transitions.count > cleanup->transition_count - event->transitions.offset)
        return false;
    const SolMirRuntimeCleanupTransition *failure = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *candidate = &cleanup->transitions[
            event->transitions.offset + i];
        if (candidate->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) {
            if (failure != NULL) return false;
            failure = candidate;
        }
    }
    if (failure == NULL || failure->actions.offset > cleanup->action_count
        || failure->actions.count > cleanup->action_count - failure->actions.offset) return false;
    BinaryenExpressionRef overflow = checked_overflow(a, plan);
    BinaryenExpressionRef success = checked_value(a, plan);
    if (overflow == NULL || success == NULL || destination == SIZE_MAX) return false;
    BinaryenExpressionRef overflow_body = NULL;
    bool ok = a->failure(a->context, event, failure, row->failure_site,
        SOL_MIR_RUNTIME_FAILURE_INTEGER_OVERFLOW, &overflow_body);
    BinaryenExpressionRef success_set = ok ? a->store(a->context, destination, success) : NULL;
    if (plan->opcode == SOL_MIR_OPERATION_I64_DIV || plan->opcode == SOL_MIR_OPERATION_I64_REM) {
        BinaryenExpressionRef divisor = a->read_value(a->context, plan->right);
        BinaryenExpressionRef zero_body = NULL;
        ok = ok && divisor != NULL && a->failure(a->context, event, failure,
            row->failure_site, SOL_MIR_RUNTIME_FAILURE_DIVISION_BY_ZERO, &zero_body);
        BinaryenExpressionRef otherwise = ok ? a->branch(a->module, overflow,
            overflow_body, success_set) : NULL;
        ok = ok && a->append(a->context, a->branch(a->module,
            a->binary(a->module, BinaryenEqInt64(), divisor, i64(a, 0)),
            zero_body, otherwise));
    } else {
        ok = ok && a->append(a->context, a->branch(a->module, overflow,
            overflow_body, success_set));
    }
    return ok && (!plan->compound || a->consume(a->context, plan->previous));
}
