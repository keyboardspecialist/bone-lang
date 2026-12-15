#include "wasm_emit_internal.h"

#include <string.h>

/*
 * The runtime routines a module carries: the failure protocol, the call-depth
 * check, the bump allocator, checked Int64 arithmetic, and the helpers for
 * heap values. Each is defined in the module only if something uses it.
 */

#define GLOBAL_DEPTH BONE_WASM_GLOBAL_DEPTH
#define GLOBAL_HEAP BONE_WASM_GLOBAL_HEAP
#define WASM_PAGE_BYTES 65536u

static const char *const runtime_names[BONE_WASM_RUNTIME_COUNT] = {
    [BONE_WASM_RUNTIME_FAIL] = "bone:fail",
    [BONE_WASM_RUNTIME_ENTER] = "bone:enter",
    [BONE_WASM_RUNTIME_ALLOC] = "bone:alloc",
    [BONE_WASM_RUNTIME_ADD] = "bone:add",
    [BONE_WASM_RUNTIME_SUB] = "bone:sub",
    [BONE_WASM_RUNTIME_MUL] = "bone:mul",
    [BONE_WASM_RUNTIME_DIV] = "bone:div",
    [BONE_WASM_RUNTIME_REM] = "bone:rem",
    [BONE_WASM_RUNTIME_NEG] = "bone:neg",
    [BONE_WASM_RUNTIME_TEXT_EQUAL] = "bone:text_equal",
    [BONE_WASM_RUNTIME_WITH_SLOT] = "bone:with_slot",
    [BONE_WASM_RUNTIME_RENDER_BYTE] = "bone:render_byte",
    [BONE_WASM_RUNTIME_RENDER_TEXT] = "bone:render_text",
    [BONE_WASM_RUNTIME_RENDER_QUOTED] = "bone:render_quoted",
    [BONE_WASM_RUNTIME_RENDER_DIGITS] = "bone:render_digits",
    [BONE_WASM_RUNTIME_RENDER_INT] = "bone:render_int",
};

/* Failure protocol */

const char *bone_wasm_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    emitter->runtime_used[routine] = true;
    return runtime_names[routine] != NULL ? runtime_names[routine]
        : bone_wasm_data_runtime_name(routine);
}

static BoneWasmExpr fail_call(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneWasmExpr start, BoneWasmExpr end, BoneWasmExpr message) {
    BoneWasmExpr operands[4] = {bone_wasm_i32(emitter, (int32_t)code), start, end, message};
    BoneWasmExpr children[2] = {
        BinaryenCall(emitter->module, bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_FAIL),
            operands, 4, BinaryenTypeNone()),
        BinaryenUnreachable(emitter->module),
    };
    return BinaryenBlock(emitter->module, NULL, children, 2, BinaryenTypeUnreachable());
}

BoneWasmExpr bone_wasm_fail_at(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneWasmExpr start, BoneWasmExpr end, const char *message) {
    return fail_call(emitter, code, start, end, bone_wasm_i64(emitter,
        (int64_t)bone_wasm_static_text(emitter, message, strlen(message))));
}

BoneWasmExpr bone_wasm_fail_at_text(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneWasmExpr start, BoneWasmExpr end, BoneWasmExpr message) {
    return fail_call(emitter, code, start, end, message);
}

BoneWasmExpr bone_wasm_fail_text(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneSpan span, BoneWasmExpr message) {
    return fail_call(emitter, code, bone_wasm_offset(emitter, span.start),
        bone_wasm_offset(emitter, span.end), message);
}

BoneWasmExpr bone_wasm_fail(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneSpan span, const char *message) {
    return bone_wasm_fail_text(emitter, code, span, bone_wasm_i64(emitter,
        (int64_t)bone_wasm_static_text(emitter, message, strlen(message))));
}

/* Runtime routines */

static BinaryenType type_of(const BinaryenType *types, size_t count) {
    BinaryenType copy[4];
    memcpy(copy, types, count * sizeof(*copy));
    return BinaryenTypeCreate(copy, (BinaryenIndex)count);
}

static BoneWasmExpr local_get(BoneWasmEmitter *emitter, BinaryenIndex index, BinaryenType type) {
    return BinaryenLocalGet(emitter->module, index, type);
}

static BoneWasmExpr binary(BoneWasmEmitter *emitter, BinaryenOp op,
    BoneWasmExpr left, BoneWasmExpr right) {
    return BinaryenBinary(emitter->module, op, left, right);
}

/* (code, span start, span end, message): publish the failure, then trap. */
static void define_fail(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    BoneWasmExpr body[5] = {
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_CODE, local_get(emitter, 0, i32)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_START,
            local_get(emitter, 1, i32)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_END,
            local_get(emitter, 2, i32)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_MESSAGE,
            local_get(emitter, 3, i64)),
        BinaryenUnreachable(module),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_FAIL],
        type_of((BinaryenType[]){i32, i32, i32, i64}, 4), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 5, BinaryenTypeUnreachable()));
}

/*
 * (span start, span end): the interpreter's call-depth check, made by the
 * caller once its arguments are evaluated. The callee leaves in its epilogue.
 */
static void define_enter(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    static const char message[] = "call depth limit exceeded";
    BoneWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), BinaryenGlobalGet(module, GLOBAL_DEPTH, i64),
                BinaryenGlobalGet(module, BONE_WASM_EXPORT_CALL_DEPTH_LIMIT, i64)),
            fail_call(emitter, BONE_INTERPRETER_CALL_DEPTH_LIMIT, local_get(emitter, 0, i32),
                local_get(emitter, 1, i32), bone_wasm_i64(emitter,
                    (int64_t)bone_wasm_static_text(emitter, message, sizeof(message) - 1))),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, binary(emitter, BinaryenAddInt64(),
            BinaryenGlobalGet(module, GLOBAL_DEPTH, i64), bone_wasm_i64(emitter, 1))),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_ENTER],
        type_of((BinaryenType[]){i32, i32}, 2), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 2, BinaryenTypeNone()));
}

/*
 * (size) -> address: bump allocation of 8-aligned storage. Memory grows on
 * demand; reaching the module's maximum is a Bone failure, not a bare trap.
 */
static void define_alloc(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { SIZE, ADDRESS, END, MEMORY_END };
    BoneSpan nowhere = {0, 0};
    static const char message[] = "Wasm memory limit exceeded";
    BoneWasmExpr grow_pages = BinaryenUnary(module, BinaryenWrapInt64(),
        binary(emitter, BinaryenShrUInt64(),
            binary(emitter, BinaryenAddInt64(),
                binary(emitter, BinaryenSubInt64(), local_get(emitter, END, i64),
                    local_get(emitter, MEMORY_END, i64)),
                bone_wasm_i64(emitter, WASM_PAGE_BYTES - 1)),
            bone_wasm_i64(emitter, 16)));
    BoneWasmExpr body[7] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, SIZE, i64),
                bone_wasm_i64(emitter, (int64_t)UINT32_MAX)),
            bone_wasm_fail(emitter, BONE_INTERPRETER_VALUE_LIMIT, nowhere, message), NULL),
        BinaryenLocalSet(module, ADDRESS, BinaryenGlobalGet(module, GLOBAL_HEAP, i64)),
        BinaryenLocalSet(module, END, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, ADDRESS, i64),
            binary(emitter, BinaryenAndInt64(),
                binary(emitter, BinaryenAddInt64(), local_get(emitter, SIZE, i64),
                    bone_wasm_i64(emitter, 7)),
                bone_wasm_i64(emitter, -8)))),
        BinaryenLocalSet(module, MEMORY_END, binary(emitter, BinaryenShlInt64(),
            BinaryenUnary(module, BinaryenExtendUInt32(),
                BinaryenMemorySize(module, BONE_WASM_MEMORY, false)),
            bone_wasm_i64(emitter, 16))),
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, END, i64),
                local_get(emitter, MEMORY_END, i64)),
            BinaryenIf(module,
                binary(emitter, BinaryenEqInt32(),
                    BinaryenMemoryGrow(module, grow_pages, BONE_WASM_MEMORY, false),
                    bone_wasm_i32(emitter, -1)),
                bone_wasm_fail(emitter, BONE_INTERPRETER_VALUE_LIMIT, nowhere, message),
                NULL),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_HEAP, local_get(emitter, END, i64)),
        local_get(emitter, ADDRESS, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_ALLOC],
        type_of((BinaryenType[]){i64}, 1), i64,
        (BinaryenType[]){i64, i64, i64}, 3, BinaryenBlock(module, NULL, body, 7, i64));
    (void)BinaryenAddFunctionExport(module, runtime_names[BONE_WASM_RUNTIME_ALLOC],
        BONE_WASM_EXPORT_ALLOC);
}

static const char overflow_message[] = "checked Int64 arithmetic overflow";

/* Failure whose span arrives in the routine's two trailing i32 parameters. */
static BoneWasmExpr fail_at_parameters(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BinaryenIndex start, const char *message) {
    return fail_call(emitter, code, local_get(emitter, start, BinaryenTypeInt32()),
        local_get(emitter, start + 1, BinaryenTypeInt32()), bone_wasm_i64(emitter,
            (int64_t)bone_wasm_static_text(emitter, message, strlen(message))));
}

/* (left, right, span start, span end) -> left op right, or an overflow failure. */
static void define_add_sub(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    bool add = routine == BONE_WASM_RUNTIME_ADD;
    /* add overflows iff both operands differ in sign from the result;
       sub iff the operands differ in sign and so do left and the result. */
    BoneWasmExpr sign = binary(emitter, BinaryenAndInt64(),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, LEFT, i64),
            local_get(emitter, add ? RESULT : RIGHT, i64)),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, add ? RIGHT : LEFT, i64),
            local_get(emitter, RESULT, i64)));
    BoneWasmExpr body[3] = {
        BinaryenLocalSet(module, RESULT, binary(emitter,
            add ? BinaryenAddInt64() : BinaryenSubInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module,
            binary(emitter, BinaryenLtSInt64(), sign, bone_wasm_i64(emitter, 0)),
            fail_at_parameters(emitter, BONE_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 3, i64));
}

static void define_mul(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    /* With left == -1 the division below could itself overflow, so that case
       is decided directly: only -1 * INT64_MIN overflows. */
    BoneWasmExpr overflowed = BinaryenIf(module,
        binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
            bone_wasm_i64(emitter, -1)),
        binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
            bone_wasm_i64(emitter, INT64_MIN)),
        binary(emitter, BinaryenNeInt64(),
            binary(emitter, BinaryenDivSInt64(), local_get(emitter, RESULT, i64),
                local_get(emitter, LEFT, i64)),
            local_get(emitter, RIGHT, i64)));
    BoneWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, LEFT, i64)),
            BinaryenReturn(module, bone_wasm_i64(emitter, 0)), NULL),
        BinaryenLocalSet(module, RESULT, binary(emitter, BinaryenMulInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module, overflowed,
            fail_at_parameters(emitter, BONE_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_MUL],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 4, i64));
}

static void define_div_rem(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END };
    BoneWasmExpr body[3] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, RIGHT, i64)),
            fail_at_parameters(emitter, BONE_INTERPRETER_DIVISION_BY_ZERO, SPAN,
                "integer division by zero"), NULL),
        BinaryenIf(module,
            binary(emitter, BinaryenAndInt32(),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
                    bone_wasm_i64(emitter, INT64_MIN)),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
                    bone_wasm_i64(emitter, -1))),
            fail_at_parameters(emitter, BONE_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        binary(emitter,
            routine == BONE_WASM_RUNTIME_DIV ? BinaryenDivSInt64() : BinaryenRemSInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 3, i64));
}

/* (operand, span start, span end) -> -operand, or an overflow failure. */
static void define_neg(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { OPERAND, SPAN, SPAN_END };
    BoneWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenEqInt64(), local_get(emitter, OPERAND, i64),
                bone_wasm_i64(emitter, INT64_MIN)),
            fail_at_parameters(emitter, BONE_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        binary(emitter, BinaryenSubInt64(), bone_wasm_i64(emitter, 0),
            local_get(emitter, OPERAND, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_NEG],
        type_of((BinaryenType[]){i64, i32, i32}, 3), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 2, i64));
}

static BoneWasmExpr byte_at(BoneWasmEmitter *emitter, BinaryenIndex text, BinaryenIndex index) {
    const BinaryenType i64 = BinaryenTypeInt64();
    return BinaryenLoad(emitter->module, 1, false, 8, 0, BinaryenTypeInt32(),
        BinaryenUnary(emitter->module, BinaryenWrapInt64(),
            binary(emitter, BinaryenAddInt64(), local_get(emitter, text, i64),
                local_get(emitter, index, i64))),
        BONE_WASM_MEMORY);
}

/* (left, right) -> i32: whether two Text values hold the same bytes. */
static void define_text_equal(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, LENGTH, INDEX };
    BoneWasmExpr scan[4] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, INDEX, i64),
                local_get(emitter, LENGTH, i64)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 1)), NULL),
        BinaryenIf(module,
            binary(emitter, BinaryenNeInt32(), byte_at(emitter, LEFT, INDEX),
                byte_at(emitter, RIGHT, INDEX)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, INDEX, i64), bone_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "scan", NULL, NULL),
    };
    BoneWasmExpr body[3] = {
        BinaryenLocalSet(module, LENGTH,
            bone_wasm_load(emitter, local_get(emitter, LEFT, i64), 0)),
        BinaryenIf(module,
            binary(emitter, BinaryenNeInt64(), local_get(emitter, LENGTH, i64),
                bone_wasm_load(emitter, local_get(emitter, RIGHT, i64), 0)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLoop(module, "scan",
            BinaryenBlock(module, NULL, scan, 4, BinaryenTypeUnreachable())),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_TEXT_EQUAL],
        type_of((BinaryenType[]){i64, i64}, 2), BinaryenTypeInt32(),
        (BinaryenType[]){i64, i64}, 2,
        BinaryenBlock(module, NULL, body, 3, BinaryenTypeUnreachable()));
}

/*
 * (object, slot count, slot, value) -> a copy of the object with one slot
 * replaced. Heap objects are immutable, so this is how a place is assigned.
 */
static void define_with_slot(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { OBJECT, COUNT, SLOT, VALUE, COPY, OFFSET, BYTES };
    BoneWasmExpr size[1] = {local_get(emitter, BYTES, i64)};
    BoneWasmExpr copy_word[3] = {
        BinaryenBreak(module, "copied",
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, OFFSET, i64),
                local_get(emitter, BYTES, i64)), NULL),
        bone_wasm_store(emitter,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, COPY, i64),
                local_get(emitter, OFFSET, i64)), 0,
            bone_wasm_load(emitter,
                binary(emitter, BinaryenAddInt64(), local_get(emitter, OBJECT, i64),
                    local_get(emitter, OFFSET, i64)), 0)),
        BinaryenLocalSet(module, OFFSET, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, OFFSET, i64), bone_wasm_i64(emitter, 8))),
    };
    BoneWasmExpr loop_body[2] = {
        BinaryenBlock(module, NULL, copy_word, 3, BinaryenTypeNone()),
        BinaryenBreak(module, "copy", NULL, NULL),
    };
    BoneWasmExpr loop = BinaryenLoop(module, "copy",
        BinaryenBlock(module, NULL, loop_body, 2, BinaryenTypeUnreachable()));
    BoneWasmExpr body[5] = {
        BinaryenLocalSet(module, BYTES, binary(emitter, BinaryenShlInt64(),
            local_get(emitter, COUNT, i64), bone_wasm_i64(emitter, 3))),
        BinaryenLocalSet(module, COPY, BinaryenCall(module,
            bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_ALLOC), size, 1, i64)),
        BinaryenBlock(module, "copied", &loop, 1, BinaryenTypeNone()),
        bone_wasm_store(emitter,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, COPY, i64),
                binary(emitter, BinaryenShlInt64(), local_get(emitter, SLOT, i64),
                    bone_wasm_i64(emitter, 3))), 0,
            local_get(emitter, VALUE, i64)),
        local_get(emitter, COPY, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_WITH_SLOT],
        type_of((BinaryenType[]){i64, i64, i64, i64}, 4), i64,
        (BinaryenType[]){i64, i64, i64}, 3, BinaryenBlock(module, NULL, body, 5, i64));
}

/*
 * Rendering an error as text. The routines append to the Text in the global
 * `bone.render`, whose length is its first slot. That Text is the last thing
 * allocated, and rendering allocates nothing else, so it grows by allocating
 * past its end.
 */

static BoneWasmExpr render_buffer(BoneWasmEmitter *emitter) {
    return BinaryenGlobalGet(emitter->module, BONE_WASM_GLOBAL_RENDER, BinaryenTypeInt64());
}

static BoneWasmExpr render_byte_call(BoneWasmEmitter *emitter, BoneWasmExpr byte) {
    return BinaryenCall(emitter->module,
        bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_BYTE), &byte, 1,
        BinaryenTypeNone());
}

/* (byte): appends one byte, first allocating 8 more bytes when the text
   has filled the storage it has. */
static void define_render_byte(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { BYTE, LENGTH };
    BoneWasmExpr more = bone_wasm_i64(emitter, 8);
    BoneWasmExpr body[4] = {
        BinaryenLocalSet(module, LENGTH, bone_wasm_load(emitter, render_buffer(emitter), 0)),
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(),
                binary(emitter, BinaryenAddInt64(),
                    binary(emitter, BinaryenAddInt64(), render_buffer(emitter),
                        bone_wasm_i64(emitter, 8)),
                    local_get(emitter, LENGTH, i64)),
                BinaryenGlobalGet(module, GLOBAL_HEAP, i64)),
            BinaryenDrop(module, BinaryenCall(module,
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_ALLOC), &more, 1, i64)),
            NULL),
        BinaryenStore(module, 1, 8, 0,
            BinaryenUnary(module, BinaryenWrapInt64(),
                binary(emitter, BinaryenAddInt64(), render_buffer(emitter),
                    local_get(emitter, LENGTH, i64))),
            BinaryenUnary(module, BinaryenWrapInt64(), local_get(emitter, BYTE, i64)),
            BinaryenTypeInt32(), BONE_WASM_MEMORY),
        bone_wasm_store(emitter, render_buffer(emitter), 0,
            binary(emitter, BinaryenAddInt64(), local_get(emitter, LENGTH, i64),
                bone_wasm_i64(emitter, 1))),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_RENDER_BYTE],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(),
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 4, BinaryenTypeNone()));
}

static BoneWasmExpr byte_at(BoneWasmEmitter *emitter, BinaryenIndex text, BinaryenIndex index);

/* (text): appends a Text's bytes as they are, or (quoted) in double quotes
   with `"`, `\`, newline, carriage return and tab escaped. */
static void define_render_text(BoneWasmEmitter *emitter, bool quoted) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { TEXT, INDEX, BYTE };
    BoneWasmExpr byte = local_get(emitter, BYTE, i64);
    /* The byte to write after a backslash, or 0 when the byte needs none. */
    BoneWasmExpr escaped = bone_wasm_i64(emitter, 0);
    static const struct { char byte; char letter; } escapes[] = {
        {'"', '"'}, {'\\', '\\'}, {'\n', 'n'}, {'\r', 'r'}, {'\t', 't'},
    };
    for (size_t index = 0; index < sizeof(escapes) / sizeof(escapes[0]); ++index) {
        escaped = BinaryenSelect(module,
            binary(emitter, BinaryenEqInt64(), local_get(emitter, BYTE, i64),
                bone_wasm_i64(emitter, escapes[index].byte)),
            bone_wasm_i64(emitter, escapes[index].letter), escaped);
    }
    BoneWasmExpr escape[2] = {
        render_byte_call(emitter, bone_wasm_i64(emitter, '\\')),
        render_byte_call(emitter, escaped),
    };
    BoneWasmExpr step[5] = {
        BinaryenBreak(module, "done",
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, INDEX, i64),
                bone_wasm_load(emitter, local_get(emitter, TEXT, i64), 0)), NULL),
        BinaryenLocalSet(module, BYTE, BinaryenUnary(module, BinaryenExtendUInt32(),
            byte_at(emitter, TEXT, INDEX))),
        quoted ? BinaryenIf(module,
                binary(emitter, BinaryenNeInt64(), BinaryenExpressionCopy(escaped, module),
                    bone_wasm_i64(emitter, 0)),
                BinaryenBlock(module, NULL, escape, 2, BinaryenTypeNone()),
                render_byte_call(emitter, byte))
            : render_byte_call(emitter, byte),
        BinaryenLocalSet(module, INDEX, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, INDEX, i64), bone_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "scan", NULL, NULL),
    };
    BoneWasmExpr loop = BinaryenLoop(module, "scan",
        BinaryenBlock(module, NULL, step, 5, BinaryenTypeUnreachable()));
    BoneWasmExpr body[3] = {
        quoted ? render_byte_call(emitter, bone_wasm_i64(emitter, '"')) : BinaryenNop(module),
        BinaryenBlock(module, "done", &loop, 1, BinaryenTypeNone()),
        quoted ? render_byte_call(emitter, bone_wasm_i64(emitter, '"')) : BinaryenNop(module),
    };
    (void)BinaryenAddFunction(module,
        runtime_names[quoted ? BONE_WASM_RUNTIME_RENDER_QUOTED : BONE_WASM_RUNTIME_RENDER_TEXT],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(),
        (BinaryenType[]){i64, i64}, 2, BinaryenBlock(module, NULL, body, 3, BinaryenTypeNone()));
}

/* (magnitude): appends an unsigned integer in decimal. */
static void define_render_digits(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { MAGNITUDE };
    BoneWasmExpr leading = binary(emitter, BinaryenDivUInt64(),
        local_get(emitter, MAGNITUDE, i64), bone_wasm_i64(emitter, 10));
    BoneWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, MAGNITUDE, i64),
                bone_wasm_i64(emitter, 10)),
            BinaryenCall(module, runtime_names[BONE_WASM_RUNTIME_RENDER_DIGITS], &leading, 1,
                BinaryenTypeNone()), NULL),
        render_byte_call(emitter, binary(emitter, BinaryenAddInt64(),
            bone_wasm_i64(emitter, '0'),
            binary(emitter, BinaryenRemUInt64(), local_get(emitter, MAGNITUDE, i64),
                bone_wasm_i64(emitter, 10)))),
    };
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_RENDER_DIGITS],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 2, BinaryenTypeNone()));
}

/* (value): appends an Int64 in decimal. The magnitude of a negative value
   is taken unsigned, which is right for the least Int64 as well. */
static void define_render_int(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { VALUE };
    BoneWasmExpr negated = binary(emitter, BinaryenSubInt64(), bone_wasm_i64(emitter, 0),
        local_get(emitter, VALUE, i64));
    BoneWasmExpr negative[2] = {
        render_byte_call(emitter, bone_wasm_i64(emitter, '-')),
        BinaryenCall(module, bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_DIGITS),
            &negated, 1, BinaryenTypeNone()),
    };
    BoneWasmExpr plain = local_get(emitter, VALUE, i64);
    BoneWasmExpr body = BinaryenIf(module,
        binary(emitter, BinaryenLtSInt64(), local_get(emitter, VALUE, i64),
            bone_wasm_i64(emitter, 0)),
        BinaryenBlock(module, NULL, negative, 2, BinaryenTypeNone()),
        BinaryenCall(module, bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_DIGITS),
            &plain, 1, BinaryenTypeNone()));
    (void)BinaryenAddFunction(module, runtime_names[BONE_WASM_RUNTIME_RENDER_INT],
        type_of((BinaryenType[]){i64}, 1), BinaryenTypeNone(), NULL, 0, body);
}

void bone_wasm_define_runtime(BoneWasmEmitter *emitter) {
    /* Entry wrappers always need these three; bone_alloc is also an export. */
    emitter->runtime_used[BONE_WASM_RUNTIME_FAIL] = true;
    emitter->runtime_used[BONE_WASM_RUNTIME_ENTER] = true;
    emitter->runtime_used[BONE_WASM_RUNTIME_ALLOC] = true;
    /* Routines that use others, so that those are marked before the loop. */
    if (emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_INT]) {
        emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_DIGITS] = true;
    }
    if (emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_INT]
        || emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_DIGITS]
        || emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_TEXT]
        || emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_QUOTED]) {
        emitter->runtime_used[BONE_WASM_RUNTIME_RENDER_BYTE] = true;
    }
    /* Defining a routine may mark others as used, so this runs until every
       used routine is defined. */
    for (int routine = 0; routine < BONE_WASM_RUNTIME_COUNT; ++routine) {
        if (!emitter->runtime_used[routine] || emitter->runtime_defined[routine]) continue;
        emitter->runtime_defined[routine] = true;
        switch ((BoneWasmRuntime)routine) {
            case BONE_WASM_RUNTIME_FAIL: define_fail(emitter); break;
            case BONE_WASM_RUNTIME_ENTER: define_enter(emitter); break;
            case BONE_WASM_RUNTIME_ALLOC: define_alloc(emitter); break;
            case BONE_WASM_RUNTIME_ADD:
            case BONE_WASM_RUNTIME_SUB:
                define_add_sub(emitter, (BoneWasmRuntime)routine);
                break;
            case BONE_WASM_RUNTIME_MUL: define_mul(emitter); break;
            case BONE_WASM_RUNTIME_DIV:
            case BONE_WASM_RUNTIME_REM:
                define_div_rem(emitter, (BoneWasmRuntime)routine);
                break;
            case BONE_WASM_RUNTIME_NEG: define_neg(emitter); break;
            case BONE_WASM_RUNTIME_TEXT_EQUAL: define_text_equal(emitter); break;
            case BONE_WASM_RUNTIME_WITH_SLOT: define_with_slot(emitter); break;
            case BONE_WASM_RUNTIME_RENDER_BYTE: define_render_byte(emitter); break;
            case BONE_WASM_RUNTIME_RENDER_TEXT: define_render_text(emitter, false); break;
            case BONE_WASM_RUNTIME_RENDER_QUOTED: define_render_text(emitter, true); break;
            case BONE_WASM_RUNTIME_RENDER_DIGITS: define_render_digits(emitter); break;
            case BONE_WASM_RUNTIME_RENDER_INT: define_render_int(emitter); break;
            case BONE_WASM_RUNTIME_COUNT: break;
            default:
                bone_wasm_define_data_runtime(emitter, (BoneWasmRuntime)routine);
                break;
        }
        /* Start over: an earlier routine may have become used. */
        routine = -1;
    }
}

