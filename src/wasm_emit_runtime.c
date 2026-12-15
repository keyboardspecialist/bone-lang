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
    [BONE_WASM_RUNTIME_RENDER_BYTE] = "bone:render_byte",
    [BONE_WASM_RUNTIME_RENDER_TEXT] = "bone:render_text",
    [BONE_WASM_RUNTIME_RENDER_QUOTED] = "bone:render_quoted",
    [BONE_WASM_RUNTIME_RENDER_DIGITS] = "bone:render_digits",
    [BONE_WASM_RUNTIME_RENDER_INT] = "bone:render_int",
};

/* Failure protocol */

const char *bone_wasm_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    emitter->runtime_used[routine] = true;
    if (runtime_names[routine] != NULL) return runtime_names[routine];
    const char *memory = bone_wasm_memory_runtime_name(routine);
    return memory != NULL ? memory : bone_wasm_data_runtime_name(routine);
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

/*
 * (code, span start, span end, message): publish the failure, then trap. A
 * span in the prelude is replaced by the call that entered it, which the
 * program's call left in bone.call.span (specification, Runtime errors).
 */
static void define_fail(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    size_t prelude = bone_ir_prelude_start(emitter->ir);
    BoneWasmExpr in_prelude[2];
    for (size_t index = 0; index < 2; ++index) {
        in_prelude[index] = binary(emitter, BinaryenGeUInt32(), local_get(emitter, 1, i32),
            bone_wasm_offset(emitter, prelude));
    }
    BoneWasmExpr call_start = BinaryenUnary(module, BinaryenWrapInt64(),
        binary(emitter, BinaryenShrUInt64(),
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_CALL_SPAN, i64),
            bone_wasm_i64(emitter, 32)));
    BoneWasmExpr call_end = BinaryenUnary(module, BinaryenWrapInt64(),
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_CALL_SPAN, i64));
    BoneWasmExpr body[5] = {
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_CODE, local_get(emitter, 0, i32)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_START, BinaryenSelect(module,
            in_prelude[0], call_start, local_get(emitter, 1, i32))),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_END, BinaryenSelect(module,
            in_prelude[1], call_end, local_get(emitter, 2, i32))),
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
 * Rendering an error as text. The routines append to the Text in the global
 * `bone.render`, whose length is its first slot. That Text is on top of the
 * heap (bone:render_start), and rendering allocates nothing else, so it grows
 * by bumping the heap past its end. The entry call ends right after.
 */

static BoneWasmExpr render_buffer(BoneWasmEmitter *emitter) {
    return BinaryenGlobalGet(emitter->module, BONE_WASM_GLOBAL_RENDER, BinaryenTypeInt64());
}

static BoneWasmExpr render_byte_call(BoneWasmEmitter *emitter, BoneWasmExpr byte) {
    return BinaryenCall(emitter->module,
        bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_BYTE), &byte, 1,
        BinaryenTypeNone());
}

/* (byte): appends one byte, first taking 8 more bytes from the heap when the
   text has filled the storage it has. */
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
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_BUMP), &more, 1, i64)),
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

/* The hexadecimal digit, `0`–`9` or `A`–`F`, for a value from 0 to 15:
   digit and copy are two copies of the expression that computes it. */
static BoneWasmExpr hex_digit(BoneWasmEmitter *emitter, BoneWasmExpr digit, BoneWasmExpr copy) {
    return BinaryenSelect(emitter->module,
        binary(emitter, BinaryenLtUInt64(), BinaryenExpressionCopy(digit, emitter->module),
            bone_wasm_i64(emitter, 10)),
        binary(emitter, BinaryenAddInt64(), digit, bone_wasm_i64(emitter, '0')),
        binary(emitter, BinaryenAddInt64(), copy, bone_wasm_i64(emitter, 'A' - 10)));
}

/* (text): appends a Text's bytes as they are, or (quoted) in double quotes
   with `"`, `\`, newline, carriage return and tab escaped, and every other
   control character written `\u{h}`. */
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
    /* `\u{1B}`: one hexadecimal digit below 16, two from 16. */
    BoneWasmExpr high = binary(emitter, BinaryenShrUInt64(), local_get(emitter, BYTE, i64),
        bone_wasm_i64(emitter, 4));
    BoneWasmExpr low = binary(emitter, BinaryenAndInt64(), local_get(emitter, BYTE, i64),
        bone_wasm_i64(emitter, 15));
    BoneWasmExpr control[6] = {
        render_byte_call(emitter, bone_wasm_i64(emitter, '\\')),
        render_byte_call(emitter, bone_wasm_i64(emitter, 'u')),
        render_byte_call(emitter, bone_wasm_i64(emitter, '{')),
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), local_get(emitter, BYTE, i64),
                bone_wasm_i64(emitter, 16)),
            render_byte_call(emitter, hex_digit(emitter, high,
                BinaryenExpressionCopy(high, module))),
            NULL),
        render_byte_call(emitter, hex_digit(emitter, low, BinaryenExpressionCopy(low, module))),
        render_byte_call(emitter, bone_wasm_i64(emitter, '}')),
    };
    BoneWasmExpr is_control = BinaryenBinary(module, BinaryenOrInt32(),
        binary(emitter, BinaryenLtUInt64(), local_get(emitter, BYTE, i64),
            bone_wasm_i64(emitter, 32)),
        binary(emitter, BinaryenEqInt64(), local_get(emitter, BYTE, i64),
            bone_wasm_i64(emitter, 127)));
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
                BinaryenIf(module, is_control,
                    BinaryenBlock(module, NULL, control, 6, BinaryenTypeNone()),
                    render_byte_call(emitter, byte)))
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
    /* Entry wrappers always need these; bone_alloc is an export. */
    emitter->runtime_used[BONE_WASM_RUNTIME_FAIL] = true;
    emitter->runtime_used[BONE_WASM_RUNTIME_ENTER] = true;
    emitter->runtime_used[BONE_WASM_RUNTIME_RESET] = true;
    emitter->runtime_used[BONE_WASM_RUNTIME_HOST_ALLOC] = true;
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
            case BONE_WASM_RUNTIME_RENDER_BYTE: define_render_byte(emitter); break;
            case BONE_WASM_RUNTIME_RENDER_TEXT: define_render_text(emitter, false); break;
            case BONE_WASM_RUNTIME_RENDER_QUOTED: define_render_text(emitter, true); break;
            case BONE_WASM_RUNTIME_RENDER_DIGITS: define_render_digits(emitter); break;
            case BONE_WASM_RUNTIME_RENDER_INT: define_render_int(emitter); break;
            case BONE_WASM_RUNTIME_COUNT: break;
            default:
                if (!bone_wasm_define_memory_runtime(emitter, (BoneWasmRuntime)routine)) {
                    bone_wasm_define_data_runtime(emitter, (BoneWasmRuntime)routine);
                }
                break;
        }
        /* Start over: an earlier routine may have become used. */
        routine = -1;
    }
}

