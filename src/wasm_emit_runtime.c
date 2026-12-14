#include "wasm_emit_internal.h"

#include <string.h>

/*
 * The runtime routines a module carries: the failure protocol, the call-depth
 * check, the bump allocator, checked Int64 arithmetic, and the helpers for
 * heap values. Each is defined in the module only if something uses it.
 */

#define GLOBAL_DEPTH SOL_WASM_GLOBAL_DEPTH
#define GLOBAL_HEAP SOL_WASM_GLOBAL_HEAP
#define WASM_PAGE_BYTES 65536u

static const char *const runtime_names[SOL_WASM_RUNTIME_COUNT] = {
    [SOL_WASM_RUNTIME_FAIL] = "sol:fail",
    [SOL_WASM_RUNTIME_ENTER] = "sol:enter",
    [SOL_WASM_RUNTIME_ALLOC] = "sol:alloc",
    [SOL_WASM_RUNTIME_ADD] = "sol:add",
    [SOL_WASM_RUNTIME_SUB] = "sol:sub",
    [SOL_WASM_RUNTIME_MUL] = "sol:mul",
    [SOL_WASM_RUNTIME_DIV] = "sol:div",
    [SOL_WASM_RUNTIME_REM] = "sol:rem",
    [SOL_WASM_RUNTIME_NEG] = "sol:neg",
    [SOL_WASM_RUNTIME_TEXT_EQUAL] = "sol:text_equal",
    [SOL_WASM_RUNTIME_WITH_SLOT] = "sol:with_slot",
    [SOL_WASM_RUNTIME_RENDER_BYTE] = "sol:render_byte",
    [SOL_WASM_RUNTIME_RENDER_TEXT] = "sol:render_text",
    [SOL_WASM_RUNTIME_RENDER_QUOTED] = "sol:render_quoted",
    [SOL_WASM_RUNTIME_RENDER_DIGITS] = "sol:render_digits",
    [SOL_WASM_RUNTIME_RENDER_INT] = "sol:render_int",
};

/* Failure protocol */

const char *sol_wasm_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    emitter->runtime_used[routine] = true;
    return runtime_names[routine] != NULL ? runtime_names[routine]
        : sol_wasm_data_runtime_name(routine);
}

static SolWasmExpr fail_call(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, SolWasmExpr message) {
    SolWasmExpr operands[4] = {sol_wasm_i32(emitter, (int32_t)code), start, end, message};
    SolWasmExpr children[2] = {
        BinaryenCall(emitter->module, sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_FAIL),
            operands, 4, BinaryenTypeNone()),
        BinaryenUnreachable(emitter->module),
    };
    return BinaryenBlock(emitter->module, NULL, children, 2, BinaryenTypeUnreachable());
}

SolWasmExpr sol_wasm_fail_at(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, const char *message) {
    return fail_call(emitter, code, start, end, sol_wasm_i64(emitter,
        (int64_t)sol_wasm_static_text(emitter, message, strlen(message))));
}

SolWasmExpr sol_wasm_fail_at_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, SolWasmExpr message) {
    return fail_call(emitter, code, start, end, message);
}

SolWasmExpr sol_wasm_fail_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, SolWasmExpr message) {
    return fail_call(emitter, code, sol_wasm_offset(emitter, span.start),
        sol_wasm_offset(emitter, span.end), message);
}

SolWasmExpr sol_wasm_fail(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, const char *message) {
    return sol_wasm_fail_text(emitter, code, span, sol_wasm_i64(emitter,
        (int64_t)sol_wasm_static_text(emitter, message, strlen(message))));
}

/* Runtime routines */

static BinaryenType type_of(const BinaryenType *types, size_t count) {
    BinaryenType copy[4];
    memcpy(copy, types, count * sizeof(*copy));
    return BinaryenTypeCreate(copy, (BinaryenIndex)count);
}

static SolWasmExpr local_get(SolWasmEmitter *emitter, BinaryenIndex index, BinaryenType type) {
    return BinaryenLocalGet(emitter->module, index, type);
}

static SolWasmExpr binary(SolWasmEmitter *emitter, BinaryenOp op,
    SolWasmExpr left, SolWasmExpr right) {
    return BinaryenBinary(emitter->module, op, left, right);
}

/* (code, span start, span end, message): publish the failure, then trap. */
static void define_fail(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    SolWasmExpr body[5] = {
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_CODE, local_get(emitter, 0, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_START,
            local_get(emitter, 1, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_END,
            local_get(emitter, 2, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_MESSAGE,
            local_get(emitter, 3, i64)),
        BinaryenUnreachable(module),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_FAIL],
        type_of((BinaryenType[]){i32, i32, i32, i64}, 4), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 5, BinaryenTypeUnreachable()));
}

/*
 * (span start, span end): the interpreter's call-depth check, made by the
 * caller once its arguments are evaluated. The callee leaves in its epilogue.
 */
static void define_enter(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    static const char message[] = "call depth limit exceeded";
    SolWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), BinaryenGlobalGet(module, GLOBAL_DEPTH, i64),
                BinaryenGlobalGet(module, SOL_WASM_EXPORT_CALL_DEPTH_LIMIT, i64)),
            fail_call(emitter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, local_get(emitter, 0, i32),
                local_get(emitter, 1, i32), sol_wasm_i64(emitter,
                    (int64_t)sol_wasm_static_text(emitter, message, sizeof(message) - 1))),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, binary(emitter, BinaryenAddInt64(),
            BinaryenGlobalGet(module, GLOBAL_DEPTH, i64), sol_wasm_i64(emitter, 1))),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_ENTER],
        type_of((BinaryenType[]){i32, i32}, 2), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 2, BinaryenTypeNone()));
}

/*
 * (size) -> address: bump allocation of 8-aligned storage. Memory grows on
 * demand; reaching the module's maximum is a Sol failure, not a bare trap.
 */
static void define_alloc(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { SIZE, ADDRESS, END, MEMORY_END };
    SolSpan nowhere = {0, 0};
    static const char message[] = "Wasm memory limit exceeded";
    SolWasmExpr grow_pages = BinaryenUnary(module, BinaryenWrapInt64(),
        binary(emitter, BinaryenShrUInt64(),
            binary(emitter, BinaryenAddInt64(),
                binary(emitter, BinaryenSubInt64(), local_get(emitter, END, i64),
                    local_get(emitter, MEMORY_END, i64)),
                sol_wasm_i64(emitter, WASM_PAGE_BYTES - 1)),
            sol_wasm_i64(emitter, 16)));
    SolWasmExpr body[7] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, SIZE, i64),
                sol_wasm_i64(emitter, (int64_t)UINT32_MAX)),
            sol_wasm_fail(emitter, SOL_INTERPRETER_VALUE_LIMIT, nowhere, message), NULL),
        BinaryenLocalSet(module, ADDRESS, BinaryenGlobalGet(module, GLOBAL_HEAP, i64)),
        BinaryenLocalSet(module, END, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, ADDRESS, i64),
            binary(emitter, BinaryenAndInt64(),
                binary(emitter, BinaryenAddInt64(), local_get(emitter, SIZE, i64),
                    sol_wasm_i64(emitter, 7)),
                sol_wasm_i64(emitter, -8)))),
        BinaryenLocalSet(module, MEMORY_END, binary(emitter, BinaryenShlInt64(),
            BinaryenUnary(module, BinaryenExtendUInt32(),
                BinaryenMemorySize(module, SOL_WASM_MEMORY, false)),
            sol_wasm_i64(emitter, 16))),
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, END, i64),
                local_get(emitter, MEMORY_END, i64)),
            BinaryenIf(module,
                binary(emitter, BinaryenEqInt32(),
                    BinaryenMemoryGrow(module, grow_pages, SOL_WASM_MEMORY, false),
                    sol_wasm_i32(emitter, -1)),
                sol_wasm_fail(emitter, SOL_INTERPRETER_VALUE_LIMIT, nowhere, message),
                NULL),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_HEAP, local_get(emitter, END, i64)),
        local_get(emitter, ADDRESS, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_ALLOC],
        type_of((BinaryenType[]){i64}, 1), i64,
        (BinaryenType[]){i64, i64, i64}, 3, BinaryenBlock(module, NULL, body, 7, i64));
    (void)BinaryenAddFunctionExport(module, runtime_names[SOL_WASM_RUNTIME_ALLOC],
        SOL_WASM_EXPORT_ALLOC);
}

static const char overflow_message[] = "checked Int64 arithmetic overflow";

/* Failure whose span arrives in the routine's two trailing i32 parameters. */
static SolWasmExpr fail_at_parameters(SolWasmEmitter *emitter, SolInterpreterCode code,
    BinaryenIndex start, const char *message) {
    return fail_call(emitter, code, local_get(emitter, start, BinaryenTypeInt32()),
        local_get(emitter, start + 1, BinaryenTypeInt32()), sol_wasm_i64(emitter,
            (int64_t)sol_wasm_static_text(emitter, message, strlen(message))));
}

/* (left, right, span start, span end) -> left op right, or an overflow failure. */
static void define_add_sub(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    bool add = routine == SOL_WASM_RUNTIME_ADD;
    /* add overflows iff both operands differ in sign from the result;
       sub iff the operands differ in sign and so do left and the result. */
    SolWasmExpr sign = binary(emitter, BinaryenAndInt64(),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, LEFT, i64),
            local_get(emitter, add ? RESULT : RIGHT, i64)),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, add ? RIGHT : LEFT, i64),
            local_get(emitter, RESULT, i64)));
    SolWasmExpr body[3] = {
        BinaryenLocalSet(module, RESULT, binary(emitter,
            add ? BinaryenAddInt64() : BinaryenSubInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module,
            binary(emitter, BinaryenLtSInt64(), sign, sol_wasm_i64(emitter, 0)),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 3, i64));
}

static void define_mul(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    /* With left == -1 the division below could itself overflow, so that case
       is decided directly: only -1 * INT64_MIN overflows. */
    SolWasmExpr overflowed = BinaryenIf(module,
        binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
            sol_wasm_i64(emitter, -1)),
        binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
            sol_wasm_i64(emitter, INT64_MIN)),
        binary(emitter, BinaryenNeInt64(),
            binary(emitter, BinaryenDivSInt64(), local_get(emitter, RESULT, i64),
                local_get(emitter, LEFT, i64)),
            local_get(emitter, RIGHT, i64)));
    SolWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, LEFT, i64)),
            BinaryenReturn(module, sol_wasm_i64(emitter, 0)), NULL),
        BinaryenLocalSet(module, RESULT, binary(emitter, BinaryenMulInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module, overflowed,
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_MUL],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 4, i64));
}

static void define_div_rem(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END };
    SolWasmExpr body[3] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, RIGHT, i64)),
            fail_at_parameters(emitter, SOL_INTERPRETER_DIVISION_BY_ZERO, SPAN,
                "integer division by zero"), NULL),
        BinaryenIf(module,
            binary(emitter, BinaryenAndInt32(),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
                    sol_wasm_i64(emitter, INT64_MIN)),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
                    sol_wasm_i64(emitter, -1))),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        binary(emitter,
            routine == SOL_WASM_RUNTIME_DIV ? BinaryenDivSInt64() : BinaryenRemSInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 3, i64));
}

/* (operand, span start, span end) -> -operand, or an overflow failure. */
static void define_neg(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { OPERAND, SPAN, SPAN_END };
    SolWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenEqInt64(), local_get(emitter, OPERAND, i64),
                sol_wasm_i64(emitter, INT64_MIN)),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                "invalid unary operation"), NULL),
        binary(emitter, BinaryenSubInt64(), sol_wasm_i64(emitter, 0),
            local_get(emitter, OPERAND, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_NEG],
        type_of((BinaryenType[]){i64, i32, i32}, 3), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 2, i64));
}

static SolWasmExpr byte_at(SolWasmEmitter *emitter, BinaryenIndex text, BinaryenIndex index) {
    const BinaryenType i64 = BinaryenTypeInt64();
    return BinaryenLoad(emitter->module, 1, false, 8, 0, BinaryenTypeInt32(),
        BinaryenUnary(emitter->module, BinaryenWrapInt64(),
            binary(emitter, BinaryenAddInt64(), local_get(emitter, text, i64),
                local_get(emitter, index, i64))),
        SOL_WASM_MEMORY);
}

/* (left, right) -> i32: whether two Text values hold the same bytes. */
static void define_text_equal(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, LENGTH, INDEX };
    SolWasmExpr scan[4] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, INDEX, i64),
                local_get(emitter, LENGTH, i64)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 1)), NULL),
        BinaryenIf(module,
            binary(emitter, BinaryenNeInt32(), byte_at(emitter, LEFT, INDEX),
                byte_at(emitter, RIGHT, INDEX)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, INDEX, i64), sol_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "scan", NULL, NULL),
    };
    SolWasmExpr body[3] = {
        BinaryenLocalSet(module, LENGTH,
            sol_wasm_load(emitter, local_get(emitter, LEFT, i64), 0)),
        BinaryenIf(module,
            binary(emitter, BinaryenNeInt64(), local_get(emitter, LENGTH, i64),
                sol_wasm_load(emitter, local_get(emitter, RIGHT, i64), 0)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
        BinaryenLoop(module, "scan",
            BinaryenBlock(module, NULL, scan, 4, BinaryenTypeUnreachable())),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_TEXT_EQUAL],
        type_of((BinaryenType[]){i64, i64}, 2), BinaryenTypeInt32(),
        (BinaryenType[]){i64, i64}, 2,
        BinaryenBlock(module, NULL, body, 3, BinaryenTypeUnreachable()));
}

/*
 * (object, slot count, slot, value) -> a copy of the object with one slot
 * replaced. Heap objects are immutable, so this is how a place is assigned.
 */
static void define_with_slot(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { OBJECT, COUNT, SLOT, VALUE, COPY, OFFSET, BYTES };
    SolWasmExpr size[1] = {local_get(emitter, BYTES, i64)};
    SolWasmExpr copy_word[3] = {
        BinaryenBreak(module, "copied",
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, OFFSET, i64),
                local_get(emitter, BYTES, i64)), NULL),
        sol_wasm_store(emitter,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, COPY, i64),
                local_get(emitter, OFFSET, i64)), 0,
            sol_wasm_load(emitter,
                binary(emitter, BinaryenAddInt64(), local_get(emitter, OBJECT, i64),
                    local_get(emitter, OFFSET, i64)), 0)),
        BinaryenLocalSet(module, OFFSET, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, OFFSET, i64), sol_wasm_i64(emitter, 8))),
    };
    SolWasmExpr loop_body[2] = {
        BinaryenBlock(module, NULL, copy_word, 3, BinaryenTypeNone()),
        BinaryenBreak(module, "copy", NULL, NULL),
    };
    SolWasmExpr loop = BinaryenLoop(module, "copy",
        BinaryenBlock(module, NULL, loop_body, 2, BinaryenTypeUnreachable()));
    SolWasmExpr body[5] = {
        BinaryenLocalSet(module, BYTES, binary(emitter, BinaryenShlInt64(),
            local_get(emitter, COUNT, i64), sol_wasm_i64(emitter, 3))),
        BinaryenLocalSet(module, COPY, BinaryenCall(module,
            sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_ALLOC), size, 1, i64)),
        BinaryenBlock(module, "copied", &loop, 1, BinaryenTypeNone()),
        sol_wasm_store(emitter,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, COPY, i64),
                binary(emitter, BinaryenShlInt64(), local_get(emitter, SLOT, i64),
                    sol_wasm_i64(emitter, 3))), 0,
            local_get(emitter, VALUE, i64)),
        local_get(emitter, COPY, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_WITH_SLOT],
        type_of((BinaryenType[]){i64, i64, i64, i64}, 4), i64,
        (BinaryenType[]){i64, i64, i64}, 3, BinaryenBlock(module, NULL, body, 5, i64));
}

/*
 * Rendering an error as text. The routines append to the Text in the global
 * `sol.render`, whose length is its first slot. That Text is the last thing
 * allocated, and rendering allocates nothing else, so it grows by allocating
 * past its end.
 */

static SolWasmExpr render_buffer(SolWasmEmitter *emitter) {
    return BinaryenGlobalGet(emitter->module, SOL_WASM_GLOBAL_RENDER, BinaryenTypeInt64());
}

static SolWasmExpr render_byte_call(SolWasmEmitter *emitter, SolWasmExpr byte) {
    return BinaryenCall(emitter->module,
        sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_BYTE), &byte, 1,
        BinaryenTypeNone());
}

/* (byte): appends one byte, first allocating 8 more bytes when the text
   has filled the storage it has. */
static void define_render_byte(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { BYTE, LENGTH };
    SolWasmExpr more = sol_wasm_i64(emitter, 8);
    SolWasmExpr body[4] = {
        BinaryenLocalSet(module, LENGTH, sol_wasm_load(emitter, render_buffer(emitter), 0)),
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(),
                binary(emitter, BinaryenAddInt64(),
                    binary(emitter, BinaryenAddInt64(), render_buffer(emitter),
                        sol_wasm_i64(emitter, 8)),
                    local_get(emitter, LENGTH, i64)),
                BinaryenGlobalGet(module, GLOBAL_HEAP, i64)),
            BinaryenDrop(module, BinaryenCall(module,
                sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_ALLOC), &more, 1, i64)),
            NULL),
        BinaryenStore(module, 1, 8, 0,
            BinaryenUnary(module, BinaryenWrapInt64(),
                binary(emitter, BinaryenAddInt64(), render_buffer(emitter),
                    local_get(emitter, LENGTH, i64))),
            BinaryenUnary(module, BinaryenWrapInt64(), local_get(emitter, BYTE, i64)),
            BinaryenTypeInt32(), SOL_WASM_MEMORY),
        sol_wasm_store(emitter, render_buffer(emitter), 0,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, LENGTH, i64),
                sol_wasm_i64(emitter, 1))),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_RENDER_BYTE],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(),
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 4, BinaryenTypeNone()));
}

static SolWasmExpr byte_at(SolWasmEmitter *emitter, BinaryenIndex text, BinaryenIndex index);

/* (text): appends a Text's bytes as they are, or (quoted) in double quotes
   with `"`, `\`, newline, carriage return and tab escaped. */
static void define_render_text(SolWasmEmitter *emitter, bool quoted) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { TEXT, INDEX, BYTE };
    SolWasmExpr byte = local_get(emitter, BYTE, i64);
    /* The byte to write after a backslash, or 0 when the byte needs none. */
    SolWasmExpr escaped = sol_wasm_i64(emitter, 0);
    static const struct { char byte; char letter; } escapes[] = {
        {'"', '"'}, {'\\', '\\'}, {'\n', 'n'}, {'\r', 'r'}, {'\t', 't'},
    };
    for (size_t index = 0; index < sizeof(escapes) / sizeof(escapes[0]); ++index) {
        escaped = BinaryenSelect(module,
            binary(emitter, BinaryenEqInt64(), local_get(emitter, BYTE, i64),
                sol_wasm_i64(emitter, escapes[index].byte)),
            sol_wasm_i64(emitter, escapes[index].letter), escaped);
    }
    SolWasmExpr escape[2] = {
        render_byte_call(emitter, sol_wasm_i64(emitter, '\\')),
        render_byte_call(emitter, escaped),
    };
    SolWasmExpr step[5] = {
        BinaryenBreak(module, "done",
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, INDEX, i64),
                sol_wasm_load(emitter, local_get(emitter, TEXT, i64), 0)), NULL),
        BinaryenLocalSet(module, BYTE, BinaryenUnary(module, BinaryenExtendUInt32(),
            byte_at(emitter, TEXT, INDEX))),
        quoted ? BinaryenIf(module,
                binary(emitter, BinaryenNeInt64(), BinaryenExpressionCopy(escaped, module),
                    sol_wasm_i64(emitter, 0)),
                BinaryenBlock(module, NULL, escape, 2, BinaryenTypeNone()),
                render_byte_call(emitter, byte))
            : render_byte_call(emitter, byte),
        BinaryenLocalSet(module, INDEX, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, INDEX, i64), sol_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "scan", NULL, NULL),
    };
    SolWasmExpr loop = BinaryenLoop(module, "scan",
        BinaryenBlock(module, NULL, step, 5, BinaryenTypeUnreachable()));
    SolWasmExpr body[3] = {
        quoted ? render_byte_call(emitter, sol_wasm_i64(emitter, '"')) : BinaryenNop(module),
        BinaryenBlock(module, "done", &loop, 1, BinaryenTypeNone()),
        quoted ? render_byte_call(emitter, sol_wasm_i64(emitter, '"')) : BinaryenNop(module),
    };
    (void)BinaryenAddFunction(module,
        runtime_names[quoted ? SOL_WASM_RUNTIME_RENDER_QUOTED : SOL_WASM_RUNTIME_RENDER_TEXT],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(),
        (BinaryenType[]){i64, i64}, 2, BinaryenBlock(module, NULL, body, 3, BinaryenTypeNone()));
}

/* (magnitude): appends an unsigned integer in decimal. */
static void define_render_digits(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { MAGNITUDE };
    SolWasmExpr leading = binary(emitter, BinaryenDivUInt64(),
        local_get(emitter, MAGNITUDE, i64), sol_wasm_i64(emitter, 10));
    SolWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, MAGNITUDE, i64),
                sol_wasm_i64(emitter, 10)),
            BinaryenCall(module, runtime_names[SOL_WASM_RUNTIME_RENDER_DIGITS], &leading, 1,
                BinaryenTypeNone()), NULL),
        render_byte_call(emitter, binary(emitter, BinaryenAddInt64(),
            sol_wasm_i64(emitter, '0'),
            binary(emitter, BinaryenRemUInt64(), local_get(emitter, MAGNITUDE, i64),
                sol_wasm_i64(emitter, 10)))),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_RENDER_DIGITS],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 2, BinaryenTypeNone()));
}

/* (value): appends an Int64 in decimal. The magnitude of a negative value
   is taken unsigned, which is right for the least Int64 as well. */
static void define_render_int(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { VALUE };
    SolWasmExpr negated = binary(emitter, BinaryenSubInt64(), sol_wasm_i64(emitter, 0),
        local_get(emitter, VALUE, i64));
    SolWasmExpr negative[2] = {
        render_byte_call(emitter, sol_wasm_i64(emitter, '-')),
        BinaryenCall(module, sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_DIGITS),
            &negated, 1, BinaryenTypeNone()),
    };
    SolWasmExpr plain = local_get(emitter, VALUE, i64);
    SolWasmExpr body = BinaryenIf(module,
        binary(emitter, BinaryenLtSInt64(), local_get(emitter, VALUE, i64),
            sol_wasm_i64(emitter, 0)),
        BinaryenBlock(module, NULL, negative, 2, BinaryenTypeNone()),
        BinaryenCall(module, sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_DIGITS),
            &plain, 1, BinaryenTypeNone()));
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_RENDER_INT],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(), NULL, 0, body);
}

void sol_wasm_define_runtime(SolWasmEmitter *emitter) {
    /* Entry wrappers always need these three; sol_alloc is also an export. */
    emitter->runtime_used[SOL_WASM_RUNTIME_FAIL] = true;
    emitter->runtime_used[SOL_WASM_RUNTIME_ENTER] = true;
    emitter->runtime_used[SOL_WASM_RUNTIME_ALLOC] = true;
    /* Routines that use others, so that those are marked before the loop. */
    if (emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_INT]) {
        emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_DIGITS] = true;
    }
    if (emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_INT]
        || emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_DIGITS]
        || emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_TEXT]
        || emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_QUOTED]) {
        emitter->runtime_used[SOL_WASM_RUNTIME_RENDER_BYTE] = true;
    }
    /* Defining a routine may mark others as used, so this runs until every
       used routine is defined. */
    for (int routine = 0; routine < SOL_WASM_RUNTIME_COUNT; ++routine) {
        if (!emitter->runtime_used[routine] || emitter->runtime_defined[routine]) continue;
        emitter->runtime_defined[routine] = true;
        switch ((SolWasmRuntime)routine) {
            case SOL_WASM_RUNTIME_FAIL: define_fail(emitter); break;
            case SOL_WASM_RUNTIME_ENTER: define_enter(emitter); break;
            case SOL_WASM_RUNTIME_ALLOC: define_alloc(emitter); break;
            case SOL_WASM_RUNTIME_ADD:
            case SOL_WASM_RUNTIME_SUB:
                define_add_sub(emitter, (SolWasmRuntime)routine);
                break;
            case SOL_WASM_RUNTIME_MUL: define_mul(emitter); break;
            case SOL_WASM_RUNTIME_DIV:
            case SOL_WASM_RUNTIME_REM:
                define_div_rem(emitter, (SolWasmRuntime)routine);
                break;
            case SOL_WASM_RUNTIME_NEG: define_neg(emitter); break;
            case SOL_WASM_RUNTIME_TEXT_EQUAL: define_text_equal(emitter); break;
            case SOL_WASM_RUNTIME_WITH_SLOT: define_with_slot(emitter); break;
            case SOL_WASM_RUNTIME_RENDER_BYTE: define_render_byte(emitter); break;
            case SOL_WASM_RUNTIME_RENDER_TEXT: define_render_text(emitter, false); break;
            case SOL_WASM_RUNTIME_RENDER_QUOTED: define_render_text(emitter, true); break;
            case SOL_WASM_RUNTIME_RENDER_DIGITS: define_render_digits(emitter); break;
            case SOL_WASM_RUNTIME_RENDER_INT: define_render_int(emitter); break;
            case SOL_WASM_RUNTIME_COUNT: break;
            default:
                sol_wasm_define_data_runtime(emitter, (SolWasmRuntime)routine);
                break;
        }
        /* Start over: an earlier routine may have become used. */
        routine = -1;
    }
}

