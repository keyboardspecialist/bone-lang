#include "interpreter_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The interpreter's data layer: text operations and the intrinsic functions
 * of the standard prelude. It is the reference for what the Wasm backend's
 * runtime (src/wasm_emit_data.c) does.
 *
 * Text is a sequence of bytes that is UTF-8 whenever it comes from source
 * text or from operations on such text. Every operation is defined on the
 * bytes, in a way that agrees with Unicode for valid UTF-8, so text the host
 * supplies that is not valid UTF-8 is handled the same way in both back ends:
 * equality and ordering compare bytes, and the length counts the bytes that
 * do not continue a character (those not of the form 10xxxxxx).
 */

/* Budgets */

static bool charge(Interpreter *interpreter, size_t *used, size_t limit, size_t amount,
    SolInterpreterCode code, SolSpan span, const char *name) {
    if (*used > limit || amount > limit - *used) {
        sol_interpreter_fail(interpreter, code, span, "%s limit exceeded", name);
        return false;
    }
    *used += amount;
    return true;
}

bool sol_interpreter_charge_steps(Interpreter *interpreter, SolSpan span, size_t steps) {
    return charge(interpreter, &interpreter->result->used.steps,
        interpreter->request->limits.steps, steps, SOL_INTERPRETER_STEP_LIMIT, span, "step");
}

bool sol_interpreter_charge_values(Interpreter *interpreter, SolSpan span, size_t nodes) {
    return charge(interpreter, &interpreter->result->used.value_nodes,
        interpreter->request->limits.value_nodes, nodes, SOL_INTERPRETER_VALUE_LIMIT, span,
        "value node");
}

bool sol_interpreter_charge_text(Interpreter *interpreter, SolSpan span, size_t bytes) {
    return charge(interpreter, &interpreter->result->used.text_bytes,
        interpreter->request->limits.text_bytes, bytes, SOL_INTERPRETER_TEXT_LIMIT, span,
        "text byte");
}

/* Text */

/* A text value that takes ownership of `bytes`, which holds `length` bytes
   and a terminating NUL. */
static void text_adopt(SolInterpreterValue *value, char *bytes, size_t length) {
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_TEXT;
    value->as.text.bytes = bytes;
    value->as.text.length = length;
}

static bool allocation_failed(Interpreter *interpreter, SolSpan span) {
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
        "runtime value allocation failed");
    return false;
}

/* Bytewise order of two texts: negative, zero or positive. For valid UTF-8
   this is the order of their Unicode code points. */
static int text_compare(const SolInterpreterText *left, const SolInterpreterText *right) {
    size_t shared = left->length < right->length ? left->length : right->length;
    int order = shared == 0 ? 0 : memcmp(left->bytes, right->bytes, shared);
    if (order != 0) return order;
    return left->length < right->length ? -1 : left->length > right->length ? 1 : 0;
}

bool sol_interpreter_text_binary(Interpreter *interpreter, SolTokenKind operator_kind,
    const SolInterpreterText *left, const SolInterpreterText *right, SolSpan span,
    SolInterpreterValue *output) {
    if (operator_kind == SOL_TOKEN_PLUS) {
        if (left->length >= SIZE_MAX - right->length
            || !sol_interpreter_charge_text(interpreter, span,
                left->length + right->length)) return false;
        char *bytes = malloc(left->length + right->length + 1);
        if (bytes == NULL) return allocation_failed(interpreter, span);
        if (left->length != 0) memcpy(bytes, left->bytes, left->length);
        if (right->length != 0) memcpy(bytes + left->length, right->bytes, right->length);
        bytes[left->length + right->length] = '\0';
        text_adopt(output, bytes, left->length + right->length);
        return true;
    }
    int order = text_compare(left, right);
    switch (operator_kind) {
        case SOL_TOKEN_LESS: return sol_interpreter_value_bool(output, order < 0);
        case SOL_TOKEN_LESS_EQUAL: return sol_interpreter_value_bool(output, order <= 0);
        case SOL_TOKEN_GREATER: return sol_interpreter_value_bool(output, order > 0);
        case SOL_TOKEN_GREATER_EQUAL: return sol_interpreter_value_bool(output, order >= 0);
        default: break;
    }
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
        "binary operand runtime types are invalid");
    return false;
}

/* The number of characters: bytes that do not continue one. */
static int64_t text_length(const SolInterpreterText *text) {
    int64_t count = 0;
    for (size_t index = 0; index < text->length; ++index) {
        if (((unsigned char)text->bytes[index] & 0xC0) != 0x80) ++count;
    }
    return count;
}

static bool int_to_text(Interpreter *interpreter, int64_t value, SolSpan span,
    SolInterpreterValue *result) {
    char digits[24];
    int length = snprintf(digits, sizeof(digits), "%lld", (long long)value);
    if (length < 0 || !sol_interpreter_charge_text(interpreter, span, (size_t)length)) {
        return false;
    }
    if (!sol_interpreter_value_text(result, digits, (size_t)length)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * An optional `-`, then one or more decimal digits and nothing else, naming
 * a value of Int64: that value, else none.
 */
static bool text_to_int(Interpreter *interpreter, const SolInterpreterText *text,
    SolSpan span, SolInterpreterValue *result) {
    const SolIr *ir = interpreter->request->ir;
    bool negative = text->length != 0 && text->bytes[0] == '-';
    size_t index = negative ? 1 : 0;
    bool valid = index < text->length;
    /* Accumulated as a non-positive number, whose range includes -2^63. */
    int64_t value = 0;
    for (; valid && index < text->length; ++index) {
        char byte = text->bytes[index];
        if (byte < '0' || byte > '9') {
            valid = false;
            break;
        }
        int64_t digit = byte - '0';
        if (value < (INT64_MIN + digit) / 10) valid = false;
        else value = value * 10 - digit;
    }
    if (valid && !negative && value == INT64_MIN) valid = false;
    SolInterpreterValue payload;
    sol_interpreter_value_int64(&payload, negative ? value : -value);
    if (!sol_interpreter_charge_values(interpreter, span, valid ? 2 : 1)) return false;
    if (!sol_interpreter_value_option(result, ir, valid ? &payload : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/* Intrinsics */

bool sol_interpreter_intrinsic(Interpreter *interpreter, SolIntrinsic intrinsic,
    const SolInterpreterValue *arguments, size_t argument_count, SolSpan span,
    SolInterpreterValue *result) {
    switch (intrinsic) {
        case SOL_INTRINSIC_TEXT_LENGTH:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_TEXT) break;
            return sol_interpreter_charge_values(interpreter, span, 1)
                && sol_interpreter_value_int64(result, text_length(&arguments[0].as.text));
        case SOL_INTRINSIC_INT_TO_TEXT:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_INT64) break;
            return sol_interpreter_charge_values(interpreter, span, 1)
                && int_to_text(interpreter, arguments[0].as.integer, span, result);
        case SOL_INTRINSIC_TEXT_TO_INT:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_TEXT) break;
            return text_to_int(interpreter, &arguments[0].as.text, span, result);
        default: break;
    }
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
        "intrinsic arguments do not match its declaration");
    return false;
}
