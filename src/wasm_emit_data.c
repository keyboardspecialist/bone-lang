#include "wasm_emit_internal.h"

#include <stdio.h>
#include <string.h>

/*
 * The data layer of the Wasm backend: the runtime routines for text and the
 * bodies of the standard prelude's intrinsic functions. It mirrors
 * src/interpreter_data.c, which defines what each operation means.
 *
 * Text is `[length: i64][bytes...]`; every routine works on the bytes, as the
 * interpreter does, so text that is not valid UTF-8 behaves the same in both
 * back ends.
 */

#define I32 BinaryenTypeInt32()
#define I64 BinaryenTypeInt64()
#define NONE BinaryenTypeNone()
#define UNREACHABLE BinaryenTypeUnreachable()

static const char *const names[BONE_WASM_RUNTIME_COUNT] = {
    [BONE_WASM_RUNTIME_COPY_BYTES] = "bone:copy_bytes",
    [BONE_WASM_RUNTIME_TEXT_CONCAT] = "bone:text_concat",
    [BONE_WASM_RUNTIME_TEXT_COMPARE] = "bone:text_compare",
    [BONE_WASM_RUNTIME_TEXT_LENGTH] = "bone:text_length",
    [BONE_WASM_RUNTIME_INT_TO_TEXT] = "bone:int_to_text",
    [BONE_WASM_RUNTIME_TEXT_TO_INT] = "bone:text_to_int",
    [BONE_WASM_RUNTIME_TEXT_APPEND] = "bone:text_append",
    [BONE_WASM_RUNTIME_TEXT_RESERVE] = "bone:text_reserve",
    [BONE_WASM_RUNTIME_IS_BOUNDARY] = "bone:is_boundary",
    [BONE_WASM_RUNTIME_MATCHES_AT] = "bone:matches_at",
    [BONE_WASM_RUNTIME_SLICE] = "bone:slice",
    [BONE_WASM_RUNTIME_FIND] = "bone:find",
    [BONE_WASM_RUNTIME_UTF8_VALID] = "bone:utf8_valid",
    [BONE_WASM_RUNTIME_INDEX_FAILURE] = "bone:index_failure",
    [BONE_WASM_RUNTIME_LIST_SLOT] = "bone:list_slot",
    [BONE_WASM_RUNTIME_BYTES_INDEX_FAILURE] = "bone:bytes_index_failure",
    [BONE_WASM_RUNTIME_BYTES_AT] = "bone:bytes_at",
    [BONE_WASM_RUNTIME_BYTE_CHECK] = "bone:byte_check",
    [BONE_WASM_RUNTIME_LIST_APPEND] = "bone:list_append",
    [BONE_WASM_RUNTIME_LIST_CONCAT] = "bone:list_concat",
    [BONE_WASM_RUNTIME_TEXT_HASH] = "bone:text_hash",
};

const char *bone_wasm_data_runtime_name(BoneWasmRuntime routine) {
    return names[routine] != NULL ? names[routine] : "bone:missing";
}

/*
 * Builders for routine bodies. Every local and parameter of a routine is an
 * i64 and is named by its index.
 */

typedef BoneWasmEmitter *E;
typedef BoneWasmExpr X;

static X local(E e, BinaryenIndex index) {
    return BinaryenLocalGet(e->module, index, I64);
}

static X set(E e, BinaryenIndex index, X value) {
    return BinaryenLocalSet(e->module, index, value);
}

static X k(E e, int64_t value) {
    return bone_wasm_i64(e, value);
}

static X op(E e, BinaryenOp operation, X left, X right) {
    return BinaryenBinary(e->module, operation, left, right);
}

static X add(E e, X left, X right) { return op(e, BinaryenAddInt64(), left, right); }
static X sub(E e, X left, X right) { return op(e, BinaryenSubInt64(), left, right); }
static X mul(E e, X left, X right) { return op(e, BinaryenMulInt64(), left, right); }
/* Comparisons are Wasm conditions (i32). */
static X eq(E e, X left, X right) { return op(e, BinaryenEqInt64(), left, right); }
static X ne(E e, X left, X right) { return op(e, BinaryenNeInt64(), left, right); }
static X lt_u(E e, X left, X right) { return op(e, BinaryenLtUInt64(), left, right); }
static X ge_u(E e, X left, X right) { return op(e, BinaryenGeUInt64(), left, right); }
static X lt_s(E e, X left, X right) { return op(e, BinaryenLtSInt64(), left, right); }
static X both(E e, X left, X right) { return op(e, BinaryenAndInt32(), left, right); }

static X to_i64(E e, X condition) {
    return BinaryenUnary(e->module, BinaryenExtendUInt32(), condition);
}

static X address(E e, X pointer) {
    return BinaryenUnary(e->module, BinaryenWrapInt64(), pointer);
}

/* The byte at `pointer`, zero-extended. */
static X load8(E e, X pointer) {
    return BinaryenLoad(e->module, 1, false, 0, 0, I64, address(e, pointer), BONE_WASM_MEMORY);
}

static X store8(E e, X pointer, X value) {
    return BinaryenStore(e->module, 1, 0, 0, address(e, pointer), value, I64,
        BONE_WASM_MEMORY);
}

static X load(E e, X object, size_t slot) { return bone_wasm_load(e, object, slot); }

static X store(E e, X object, size_t slot, X value) {
    return bone_wasm_store(e, object, slot, value);
}

static X when(E e, X condition, X then) {
    return BinaryenIf(e->module, condition, then, NULL);
}

static X give(E e, X value) { return BinaryenReturn(e->module, value); }

static X call(E e, BoneWasmRuntime routine, X *operands, BinaryenIndex count,
    BinaryenType result) {
    return BinaryenCall(e->module, bone_wasm_runtime(e, routine), operands, count, result);
}

/* A new object without counted slots: a text, or a list or map whose
   routine is given no shape. */
static X alloc(E e, X bytes) {
    return bone_wasm_alloc(e, bytes, 0);
}

static X block(E e, const char *name, X *items, size_t count, BinaryenType type) {
    return BinaryenBlock(e->module, name, items, (BinaryenIndex)count, type);
}

/*
 * `while (condition) { steps }`: the steps run while the condition holds. The
 * labels are unique within a routine as long as its loops are not nested
 * under one name.
 */
static X repeat_while(E e, const char *name, X condition, X *steps, size_t count) {
    char done[32];
    X items[10];
    (void)snprintf(done, sizeof(done), "%s.done", name);
    items[0] = BinaryenBreak(e->module, done,
        BinaryenUnary(e->module, BinaryenEqZInt32(), condition), NULL);
    for (size_t index = 0; index < count; ++index) items[index + 1] = steps[index];
    items[count + 1] = BinaryenBreak(e->module, name, NULL, NULL);
    X body = BinaryenLoop(e->module, name, block(e, NULL, items, count + 2, NONE));
    return block(e, done, &body, 1, NONE);
}

/* Adds a routine taking `parameters` i64 values and using `locals` more. */
static void define(E e, BoneWasmRuntime routine, BinaryenIndex parameters,
    BinaryenIndex locals, BinaryenType result, X body) {
    BinaryenType types[12];
    for (BinaryenIndex index = 0; index < 12; ++index) types[index] = I64;
    (void)BinaryenAddFunction(e->module, names[routine],
        BinaryenTypeCreate(types, parameters), result, types, locals, body);
}

/* Text */

/* (destination, source, count): copies bytes forward, eight at a time while
   that many remain. The ranges do not overlap. */
static void define_copy_bytes(E e) {
    enum { DESTINATION, SOURCE, COUNT, INDEX };
    X words[2] = {
        store(e, add(e, local(e, DESTINATION), local(e, INDEX)), 0,
            load(e, add(e, local(e, SOURCE), local(e, INDEX)), 0)),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 8))),
    };
    X bytes[2] = {
        store8(e, add(e, local(e, DESTINATION), local(e, INDEX)),
            load8(e, add(e, local(e, SOURCE), local(e, INDEX)))),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[2] = {
        repeat_while(e, "words",
            op(e, BinaryenLeUInt64(), add(e, local(e, INDEX), k(e, 8)), local(e, COUNT)),
            words, 2),
        repeat_while(e, "bytes", lt_u(e, local(e, INDEX), local(e, COUNT)), bytes, 2),
    };
    define(e, BONE_WASM_RUNTIME_COPY_BYTES, 3, 1, NONE, block(e, NULL, body, 2, NONE));
}

static X copy_bytes(E e, X destination, X source, X count) {
    X operands[3] = {destination, source, count};
    return call(e, BONE_WASM_RUNTIME_COPY_BYTES, operands, 3, NONE);
}

/* (left, right) -> the text holding left's bytes followed by right's. An
   empty operand makes the other one the result, one more reference to it. */
static void define_text_concat(E e) {
    enum { LEFT, RIGHT, LEFT_LENGTH, RIGHT_LENGTH, RESULT };
    X body[8] = {
        set(e, LEFT_LENGTH, load(e, local(e, LEFT), 0)),
        set(e, RIGHT_LENGTH, load(e, local(e, RIGHT), 0)),
        when(e, eq(e, local(e, LEFT_LENGTH), k(e, 0)),
            give(e, bone_wasm_retain(e, local(e, RIGHT)))),
        when(e, eq(e, local(e, RIGHT_LENGTH), k(e, 0)),
            give(e, bone_wasm_retain(e, local(e, LEFT)))),
        set(e, RESULT, alloc(e, add(e, k(e, 8),
            add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))))),
        store(e, local(e, RESULT), 0, add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8)), add(e, local(e, LEFT), k(e, 8)),
            local(e, LEFT_LENGTH)),
        copy_bytes(e, add(e, add(e, local(e, RESULT), k(e, 8)), local(e, LEFT_LENGTH)),
            add(e, local(e, RIGHT), k(e, 8)), local(e, RIGHT_LENGTH)),
    };
    X all[2] = {block(e, NULL, body, 8, NONE), local(e, RESULT)};
    define(e, BONE_WASM_RUNTIME_TEXT_CONCAT, 2, 3, I64, block(e, NULL, all, 2, I64));
}

/*
 * (text, added) -> a text holding the bytes of `text`, then `added` more,
 * which the caller writes. When the text's holder holds it alone and its
 * block has room, that is the text itself, lengthened; otherwise a new text
 * with as much room again as it holds, so that appending piece by piece
 * copies each byte a bounded number of times. Either way the caller's
 * reference to `text` is still its own to release.
 */
static void define_text_reserve(E e) {
    enum { TEXT, ADDED, LENGTH, TOTAL, ROOM, RESULT };
    X in_place[2] = {
        store(e, local(e, TEXT), 0, local(e, TOTAL)),
        give(e, local(e, TEXT)),
    };
    X body[8] = {
        set(e, LENGTH, load(e, local(e, TEXT), 0)),
        set(e, TOTAL, add(e, local(e, LENGTH), local(e, ADDED))),
        when(e, both(e, bone_wasm_is_unique(e, local(e, TEXT)),
                op(e, BinaryenLeUInt64(), add(e, local(e, TOTAL), k(e, 8)),
                    bone_wasm_block_room(e, local(e, TEXT)))),
            block(e, NULL, in_place, 2, UNREACHABLE)),
        set(e, ROOM, BinaryenSelect(e->module, lt_u(e, local(e, TOTAL), k(e, 8)),
            k(e, 16), op(e, BinaryenShlInt64(), local(e, TOTAL), k(e, 1)))),
        set(e, RESULT, alloc(e, add(e, k(e, 8), local(e, ROOM)))),
        store(e, local(e, RESULT), 0, local(e, TOTAL)),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8)), add(e, local(e, TEXT), k(e, 8)),
            local(e, LENGTH)),
        local(e, RESULT),
    };
    define(e, BONE_WASM_RUNTIME_TEXT_RESERVE, 2, 4, I64, block(e, NULL, body, 8, I64));
}

/* (text, more) -> text followed by more, through text_reserve: `text += more`.
   Takes over the reference to `text`; `more` is only looked at. */
static void define_text_append(E e) {
    enum { TEXT, MORE, ADDED, RESULT };
    X reserve[2] = {local(e, TEXT), local(e, ADDED)};
    X body[5] = {
        set(e, ADDED, load(e, local(e, MORE), 0)),
        set(e, RESULT, call(e, BONE_WASM_RUNTIME_TEXT_RESERVE, reserve, 2, I64)),
        copy_bytes(e, sub(e, add(e, add(e, local(e, RESULT), k(e, 8)),
                load(e, local(e, RESULT), 0)), local(e, ADDED)),
            add(e, local(e, MORE), k(e, 8)), local(e, ADDED)),
        /* Only now: `more` may be the text. */
        when(e, ne(e, local(e, RESULT), local(e, TEXT)), bone_wasm_release(e, local(e, TEXT))),
        local(e, RESULT),
    };
    define(e, BONE_WASM_RUNTIME_TEXT_APPEND, 2, 2, I64, block(e, NULL, body, 5, I64));
}

/* (text) -> a hash of the text's bytes (FNV-1a), for the index of a map. */
static void define_text_hash(E e) {
    enum { TEXT, LENGTH, INDEX, HASH };
    X step[2] = {
        set(e, HASH, mul(e, op(e, BinaryenXorInt64(), local(e, HASH),
            load8(e, add(e, add(e, local(e, TEXT), k(e, 8)), local(e, INDEX)))),
            k(e, INT64_C(0x100000001B3)))),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[4] = {
        set(e, LENGTH, load(e, local(e, TEXT), 0)),
        set(e, HASH, k(e, (int64_t)UINT64_C(0xCBF29CE484222325))),
        repeat_while(e, "bytes", lt_u(e, local(e, INDEX), local(e, LENGTH)), step, 2),
        local(e, HASH),
    };
    define(e, BONE_WASM_RUNTIME_TEXT_HASH, 1, 3, I64, block(e, NULL, body, 4, I64));
}

/* The byte `index` of the text `text`. */
static X text_byte(E e, BinaryenIndex text, BinaryenIndex index) {
    return load8(e, add(e, add(e, local(e, text), k(e, 8)), local(e, index)));
}

/* (bytes) -> 1 when the bytes are well-formed UTF-8, else 0: shortest
   encodings of scalar values, no surrogates, nothing above U+10FFFF. Each
   lead byte gives the number of bytes that follow it and the range of the
   first of them, as in the interpreter's utf8_valid(). */
static void define_utf8_valid(E e) {
    enum { BYTES, LENGTH, INDEX, LEAD, FOLLOW, LOW, HIGH, NEXT, BYTE };
    X invalid = give(e, k(e, 0));
    X first[3] = {
        set(e, BYTE, text_byte(e, BYTES, NEXT)),
        when(e, op(e, BinaryenOrInt32(), lt_u(e, local(e, BYTE), local(e, LOW)),
                lt_u(e, local(e, HIGH), local(e, BYTE))), BinaryenExpressionCopy(invalid,
                    e->module)),
        set(e, NEXT, add(e, local(e, NEXT), k(e, 1))),
    };
    X follow[3] = {
        first[0], first[1],
        block(e, NULL, (X[]){
            set(e, LOW, k(e, 0x80)), set(e, HIGH, k(e, 0xBF)), first[2],
        }, 3, NONE),
    };
    X three[3] = {
        set(e, FOLLOW, k(e, 2)),
        set(e, LOW, BinaryenSelect(e->module, eq(e, local(e, LEAD), k(e, 0xE0)),
            k(e, 0xA0), k(e, 0x80))),
        set(e, HIGH, BinaryenSelect(e->module, eq(e, local(e, LEAD), k(e, 0xED)),
            k(e, 0x9F), k(e, 0xBF))),
    };
    X four[3] = {
        set(e, FOLLOW, k(e, 3)),
        set(e, LOW, BinaryenSelect(e->module, eq(e, local(e, LEAD), k(e, 0xF0)),
            k(e, 0x90), k(e, 0x80))),
        set(e, HIGH, BinaryenSelect(e->module, eq(e, local(e, LEAD), k(e, 0xF4)),
            k(e, 0x8F), k(e, 0xBF))),
    };
    X classify = BinaryenIf(e->module, lt_u(e, local(e, LEAD), k(e, 0x80)),
        set(e, FOLLOW, k(e, 0)),
        BinaryenIf(e->module, op(e, BinaryenLeUInt64(),
                sub(e, local(e, LEAD), k(e, 0xC2)), k(e, 0xDF - 0xC2)),
            set(e, FOLLOW, k(e, 1)),
            BinaryenIf(e->module, op(e, BinaryenLeUInt64(),
                    sub(e, local(e, LEAD), k(e, 0xE0)), k(e, 0xEF - 0xE0)),
                block(e, NULL, three, 3, NONE),
                BinaryenIf(e->module, op(e, BinaryenLeUInt64(),
                        sub(e, local(e, LEAD), k(e, 0xF0)), k(e, 0xF4 - 0xF0)),
                    block(e, NULL, four, 3, NONE), invalid))));
    X lead[7] = {
        set(e, LEAD, text_byte(e, BYTES, INDEX)),
        set(e, LOW, k(e, 0x80)),
        set(e, HIGH, k(e, 0xBF)),
        classify,
        when(e, ge_u(e, local(e, FOLLOW), sub(e, local(e, LENGTH), local(e, INDEX))),
            give(e, k(e, 0))),
        set(e, NEXT, add(e, local(e, INDEX), k(e, 1))),
        repeat_while(e, "follow", op(e, BinaryenLeUInt64(), local(e, NEXT),
            add(e, local(e, INDEX), local(e, FOLLOW))), follow, 3),
    };
    X scan[2] = {
        block(e, NULL, lead, 7, NONE),
        set(e, INDEX, add(e, add(e, local(e, INDEX), local(e, FOLLOW)), k(e, 1))),
    };
    X body[3] = {
        set(e, LENGTH, load(e, local(e, BYTES), 0)),
        repeat_while(e, "lead", lt_u(e, local(e, INDEX), local(e, LENGTH)), scan, 2),
        k(e, 1),
    };
    define(e, BONE_WASM_RUNTIME_UTF8_VALID, 1, 8, I64, block(e, NULL, body, 3, I64));
}

/* (left, right) -> -1, 0 or 1: the bytewise order of two texts. */
static void define_text_compare(E e) {
    enum { LEFT, RIGHT, LEFT_LENGTH, RIGHT_LENGTH, SHARED, INDEX, A, B };
    X differ = give(e, BinaryenSelect(e->module, lt_u(e, local(e, A), local(e, B)),
        k(e, -1), k(e, 1)));
    X scan[4] = {
        set(e, A, text_byte(e, LEFT, INDEX)),
        set(e, B, text_byte(e, RIGHT, INDEX)),
        when(e, ne(e, local(e, A), local(e, B)), differ),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[5] = {
        set(e, LEFT_LENGTH, load(e, local(e, LEFT), 0)),
        set(e, RIGHT_LENGTH, load(e, local(e, RIGHT), 0)),
        set(e, SHARED, BinaryenSelect(e->module,
            lt_u(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH)),
            local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))),
        repeat_while(e, "scan", lt_u(e, local(e, INDEX), local(e, SHARED)), scan, 4),
        sub(e,
            to_i64(e, op(e, BinaryenGtUInt64(), local(e, LEFT_LENGTH),
                local(e, RIGHT_LENGTH))),
            to_i64(e, lt_u(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH)))),
    };
    define(e, BONE_WASM_RUNTIME_TEXT_COMPARE, 2, 6, I64, block(e, NULL, body, 5, I64));
}

/* (text) -> the number of bytes that do not continue a character. */
static void define_text_length(E e) {
    enum { TEXT, LENGTH, INDEX, COUNT };
    X scan[2] = {
        set(e, COUNT, add(e, local(e, COUNT), to_i64(e,
            ne(e, op(e, BinaryenAndInt64(), text_byte(e, TEXT, INDEX), k(e, 0xC0)),
                k(e, 0x80))))),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[3] = {
        set(e, LENGTH, load(e, local(e, TEXT), 0)),
        repeat_while(e, "scan", lt_u(e, local(e, INDEX), local(e, LENGTH)), scan, 2),
        local(e, COUNT),
    };
    define(e, BONE_WASM_RUNTIME_TEXT_LENGTH, 1, 3, I64, block(e, NULL, body, 3, I64));
}

/* (value) -> its decimal spelling. The magnitude of a negative value is
   taken unsigned, which is right for the least Int64 as well. */
static void define_int_to_text(E e) {
    enum { VALUE, NEGATIVE, MAGNITUDE, REST, LENGTH, RESULT, POSITION };
    X count[2] = {
        set(e, REST, op(e, BinaryenDivUInt64(), local(e, REST), k(e, 10))),
        set(e, LENGTH, add(e, local(e, LENGTH), k(e, 1))),
    };
    X write[3] = {
        set(e, POSITION, sub(e, local(e, POSITION), k(e, 1))),
        store8(e, add(e, add(e, local(e, RESULT), k(e, 8)), local(e, POSITION)),
            add(e, k(e, '0'), op(e, BinaryenRemUInt64(), local(e, MAGNITUDE), k(e, 10)))),
        set(e, MAGNITUDE, op(e, BinaryenDivUInt64(), local(e, MAGNITUDE), k(e, 10))),
    };
    /* The digit steps are used twice, so the second use needs its own copies. */
    X more[3];
    for (size_t index = 0; index < 3; ++index) {
        more[index] = BinaryenExpressionCopy(write[index], e->module);
    }
    X body[11] = {
        set(e, NEGATIVE, to_i64(e, lt_s(e, local(e, VALUE), k(e, 0)))),
        set(e, MAGNITUDE, BinaryenSelect(e->module, lt_s(e, local(e, VALUE), k(e, 0)),
            sub(e, k(e, 0), local(e, VALUE)), local(e, VALUE))),
        set(e, REST, local(e, MAGNITUDE)),
        set(e, LENGTH, add(e, local(e, NEGATIVE), k(e, 1))),
        repeat_while(e, "count", ge_u(e, local(e, REST), k(e, 10)), count, 2),
        set(e, RESULT, alloc(e, add(e, k(e, 8), local(e, LENGTH)))),
        store(e, local(e, RESULT), 0, local(e, LENGTH)),
        set(e, POSITION, local(e, LENGTH)),
        /* At least one digit is written, then one per remaining power of ten. */
        block(e, NULL, write, 3, NONE),
        repeat_while(e, "more", ne(e, local(e, MAGNITUDE), k(e, 0)), more, 3),
        when(e, ne(e, local(e, NEGATIVE), k(e, 0)),
            store8(e, add(e, local(e, RESULT), k(e, 8)), k(e, '-'))),
    };
    X all[2] = {block(e, NULL, body, 11, NONE), local(e, RESULT)};
    define(e, BONE_WASM_RUNTIME_INT_TO_TEXT, 1, 6, I64, block(e, NULL, all, 2, I64));
}

/*
 * Byte offsets. The prelude's `requires` clauses keep the offsets these
 * routines are given in range; is_boundary takes any.
 */

/* (text, offset) -> 1 when offset is 0, the length, or the offset of a byte
   that does not continue a character; else 0. */
static void define_is_boundary(E e) {
    enum { TEXT, OFFSET, LENGTH };
    X body[4] = {
        set(e, LENGTH, load(e, local(e, TEXT), 0)),
        /* Unsigned, so a negative offset is past the end too. */
        when(e, op(e, BinaryenGtUInt64(), local(e, OFFSET), local(e, LENGTH)), give(e, k(e, 0))),
        when(e, eq(e, local(e, OFFSET), local(e, LENGTH)), give(e, k(e, 1))),
        to_i64(e, ne(e, op(e, BinaryenAndInt64(), text_byte(e, TEXT, OFFSET), k(e, 0xC0)),
            k(e, 0x80))),
    };
    define(e, BONE_WASM_RUNTIME_IS_BOUNDARY, 2, 1, I64, block(e, NULL, body, 4, I64));
}

static X is_boundary(E e, X text, X offset) {
    X operands[2] = {text, offset};
    return call(e, BONE_WASM_RUNTIME_IS_BOUNDARY, operands, 2, I64);
}

/* (text, offset, needle) -> 1 when the needle's bytes occur at offset, which
   is at most the text's length; else 0. */
static void define_matches_at(E e) {
    enum { TEXT, OFFSET, NEEDLE, LENGTH, INDEX };
    X scan[2] = {
        when(e, ne(e, load8(e, add(e, add(e, add(e, local(e, TEXT), k(e, 8)),
                    local(e, OFFSET)), local(e, INDEX))),
                text_byte(e, NEEDLE, INDEX)),
            give(e, k(e, 0))),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[4] = {
        set(e, LENGTH, load(e, local(e, NEEDLE), 0)),
        when(e, op(e, BinaryenGtUInt64(), local(e, LENGTH),
                sub(e, load(e, local(e, TEXT), 0), local(e, OFFSET))),
            give(e, k(e, 0))),
        repeat_while(e, "scan", lt_u(e, local(e, INDEX), local(e, LENGTH)), scan, 2),
        k(e, 1),
    };
    define(e, BONE_WASM_RUNTIME_MATCHES_AT, 3, 2, I64, block(e, NULL, body, 4, I64));
}

static X matches_at(E e, X text, X offset, X needle) {
    X operands[3] = {text, offset, needle};
    return call(e, BONE_WASM_RUNTIME_MATCHES_AT, operands, 3, I64);
}

/* (text, start, end) -> a new text of the bytes from start up to end. */
static void define_slice(E e) {
    enum { TEXT, START, END, LENGTH, RESULT };
    X body[5] = {
        set(e, LENGTH, sub(e, local(e, END), local(e, START))),
        set(e, RESULT, alloc(e, add(e, k(e, 8), local(e, LENGTH)))),
        store(e, local(e, RESULT), 0, local(e, LENGTH)),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8)),
            add(e, add(e, local(e, TEXT), k(e, 8)), local(e, START)), local(e, LENGTH)),
        local(e, RESULT),
    };
    define(e, BONE_WASM_RUNTIME_SLICE, 3, 2, I64, block(e, NULL, body, 5, I64));
}

/*
 * (text, needle, start, boundaries) -> the least position at or after start
 * where the needle's bytes occur, or -1. With `boundaries` nonzero the
 * position and the end of the occurrence must both be boundaries, as for
 * text; bytes have no such condition.
 */
static void define_find(E e) {
    enum { TEXT, NEEDLE, START, BOUNDARIES, LAST, POSITION };
    X boundary_ok = BinaryenSelect(e->module, eq(e, local(e, BOUNDARIES), k(e, 0)), k(e, 1),
        op(e, BinaryenAndInt64(), is_boundary(e, local(e, TEXT), local(e, POSITION)),
            is_boundary(e, local(e, TEXT),
                add(e, local(e, POSITION), load(e, local(e, NEEDLE), 0)))));
    X scan[2] = {
        when(e, ne(e, op(e, BinaryenAndInt64(), boundary_ok,
                matches_at(e, local(e, TEXT), local(e, POSITION), local(e, NEEDLE))), k(e, 0)),
            give(e, local(e, POSITION))),
        set(e, POSITION, add(e, local(e, POSITION), k(e, 1))),
    };
    X body[5] = {
        when(e, op(e, BinaryenGtUInt64(), load(e, local(e, NEEDLE), 0),
                load(e, local(e, TEXT), 0)), give(e, k(e, -1))),
        set(e, LAST, sub(e, load(e, local(e, TEXT), 0), load(e, local(e, NEEDLE), 0))),
        set(e, POSITION, local(e, START)),
        repeat_while(e, "scan", op(e, BinaryenLeSInt64(), local(e, POSITION), local(e, LAST)),
            scan, 2),
        k(e, -1),
    };
    define(e, BONE_WASM_RUNTIME_FIND, 4, 2, I64, block(e, NULL, body, 5, I64));
}

/* The prelude's `Option.none` and the tag of `Option.some`. */
static bool option_shape(E e, X *none, int64_t *some_tag) {
    BoneIrOption option;
    if (!bone_ir_prelude_option(e->ir, &option)) {
        (void)bone_wasm_internal_error(e, "the standard prelude has no Option");
        return false;
    }
    size_t first = e->ir->definitions[option.definition].variants.offset;
    *none = k(e, (int64_t)bone_wasm_static_tag(e, option.none - first));
    *some_tag = (int64_t)(option.some - first);
    return true;
}

/*
 * (text) -> Option<Int64>: an optional `-`, then one or more decimal digits
 * and nothing else, naming a value of Int64. The value is accumulated as a
 * non-positive number, whose range includes the least Int64.
 */
static void define_text_to_int(E e) {
    enum { TEXT, LENGTH, NEGATIVE, INDEX, VALUE, DIGIT, RESULT };
    X none;
    int64_t some_tag;
    if (!option_shape(e, &none, &some_tag)) return;
    X fail = give(e, none);
    X digit[5] = {
        set(e, DIGIT, sub(e, text_byte(e, TEXT, INDEX), k(e, '0'))),
        /* Unsigned, so a byte below '0' is out of range too. */
        when(e, op(e, BinaryenGtUInt64(), local(e, DIGIT), k(e, 9)), fail),
        when(e, lt_s(e, local(e, VALUE),
                op(e, BinaryenDivSInt64(), add(e, k(e, INT64_MIN), local(e, DIGIT)),
                    k(e, 10))),
            BinaryenExpressionCopy(fail, e->module)),
        set(e, VALUE, sub(e, mul(e, local(e, VALUE), k(e, 10)), local(e, DIGIT))),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X body[9] = {
        set(e, LENGTH, load(e, local(e, TEXT), 0)),
        when(e, ne(e, local(e, LENGTH), k(e, 0)),
            set(e, NEGATIVE, to_i64(e,
                eq(e, load8(e, add(e, local(e, TEXT), k(e, 8))), k(e, '-'))))),
        set(e, INDEX, local(e, NEGATIVE)),
        when(e, ge_u(e, local(e, INDEX), local(e, LENGTH)),
            BinaryenExpressionCopy(fail, e->module)),
        repeat_while(e, "digits", lt_u(e, local(e, INDEX), local(e, LENGTH)), digit, 5),
        when(e, both(e, eq(e, local(e, NEGATIVE), k(e, 0)),
                eq(e, local(e, VALUE), k(e, INT64_MIN))),
            BinaryenExpressionCopy(fail, e->module)),
        set(e, RESULT, alloc(e, k(e, 16))),
        store(e, local(e, RESULT), 0, k(e, some_tag)),
        store(e, local(e, RESULT), 1, BinaryenSelect(e->module,
            ne(e, local(e, NEGATIVE), k(e, 0)), local(e, VALUE),
            sub(e, k(e, 0), local(e, VALUE)))),
    };
    X all[2] = {block(e, NULL, body, 9, NONE), local(e, RESULT)};
    define(e, BONE_WASM_RUNTIME_TEXT_TO_INT, 1, 6, I64, block(e, NULL, all, 2, I64));
}

/*
 * Lists
 *
 * `[reserved][length][capacity][elements...]`, the first word always 0. A
 * list is written in place only through a holder that holds it alone: one
 * whose count is one. See "In-place update" in docs/wasm-backend.md.
 */

enum { RESERVED = BONE_WASM_COLLECTION_RESERVED, INDEX_WORD = BONE_WASM_COLLECTION_INDEX,
    COUNT = BONE_WASM_COLLECTION_COUNT,
    CAPACITY = BONE_WASM_COLLECTION_CAPACITY, HEADER = BONE_WASM_COLLECTION_HEADER };

/* The address of slot `index` (an expression) after a collection's header. */
static X slot_address(E e, X collection, X index) {
    return add(e, add(e, collection, k(e, 8 * HEADER)),
        op(e, BinaryenShlInt64(), index, k(e, 3)));
}

static X words(E e, X count) {
    return op(e, BinaryenShlInt64(), count, k(e, 3));
}

/* (index, length, span start, span end): the failure of `list[index]`, or of
   `bytes[index]`, with an index that is no position in it. Does not return. */
static void define_out_of_range(E e, BoneWasmRuntime routine, const char *what) {
    enum { INDEX, LENGTH, START, END };
    const char *const parts[2] = {"index ", what};
    X text[2];
    for (size_t part = 0; part < 2; ++part) {
        text[part] = k(e, (int64_t)bone_wasm_static_text(e, parts[part], strlen(parts[part])));
    }
    X index = local(e, INDEX);
    X length = local(e, LENGTH);
    X body[6] = {
        bone_wasm_render_start(e),
        call(e, BONE_WASM_RUNTIME_RENDER_TEXT, &text[0], 1, NONE),
        call(e, BONE_WASM_RUNTIME_RENDER_INT, &index, 1, NONE),
        call(e, BONE_WASM_RUNTIME_RENDER_TEXT, &text[1], 1, NONE),
        call(e, BONE_WASM_RUNTIME_RENDER_INT, &length, 1, NONE),
        bone_wasm_fail_at_text(e, BONE_INTERPRETER_INDEX_OUT_OF_RANGE,
            address(e, local(e, START)), address(e, local(e, END)),
            BinaryenGlobalGet(e->module, BONE_WASM_GLOBAL_RENDER, I64)),
    };
    define(e, routine, 4, 0, NONE, block(e, NULL, body, 6, UNREACHABLE));
}

/* (bytes, index, span start, span end) -> the byte at the index, after
   checking that the index is a position in the bytes. */
static void define_bytes_at(E e) {
    enum { BYTES, INDEX, START, END };
    X failure[4] = {
        local(e, INDEX), load(e, local(e, BYTES), 0), local(e, START), local(e, END),
    };
    X body[2] = {
        when(e, ge_u(e, local(e, INDEX), load(e, local(e, BYTES), 0)),
            call(e, BONE_WASM_RUNTIME_BYTES_INDEX_FAILURE, failure, 4, NONE)),
        load8(e, add(e, add(e, local(e, BYTES), k(e, 8)), local(e, INDEX))),
    };
    define(e, BONE_WASM_RUNTIME_BYTES_AT, 4, 0, I64, block(e, NULL, body, 2, I64));
}

/* (value, span start, span end) -> the value, after checking that it is a
   byte: an element of a bytes literal. */
static void define_byte_check(E e) {
    enum { VALUE, START, END };
    static const char *const suffix = " is not a byte (0 to 255)";
    X value = local(e, VALUE);
    X text = k(e, (int64_t)bone_wasm_static_text(e, suffix, strlen(suffix)));
    X failure[4] = {
        bone_wasm_render_start(e),
        call(e, BONE_WASM_RUNTIME_RENDER_INT, &value, 1, NONE),
        call(e, BONE_WASM_RUNTIME_RENDER_TEXT, &text, 1, NONE),
        bone_wasm_fail_at_text(e, BONE_INTERPRETER_BYTE_OUT_OF_RANGE,
            address(e, local(e, START)), address(e, local(e, END)),
            BinaryenGlobalGet(e->module, BONE_WASM_GLOBAL_RENDER, I64)),
    };
    X body[2] = {
        /* Unsigned, so a negative value is out of range as well. */
        when(e, lt_u(e, k(e, 255), local(e, VALUE)), block(e, NULL, failure, 4, UNREACHABLE)),
        local(e, VALUE),
    };
    define(e, BONE_WASM_RUNTIME_BYTE_CHECK, 3, 0, I64, block(e, NULL, body, 2, I64));
}

/* (list, index, span start, span end) -> the address of the element, after
   checking that the index is a position in the list. */
static void define_list_slot(E e) {
    enum { LIST, INDEX, START, END };
    X failure[4] = {
        local(e, INDEX), load(e, local(e, LIST), COUNT), local(e, START), local(e, END),
    };
    X body[2] = {
        /* Unsigned, so a negative index is out of range as well. */
        when(e, ge_u(e, local(e, INDEX), load(e, local(e, LIST), COUNT)),
            call(e, BONE_WASM_RUNTIME_INDEX_FAILURE, failure, 4, NONE)),
        slot_address(e, local(e, LIST), local(e, INDEX)),
    };
    define(e, BONE_WASM_RUNTIME_LIST_SLOT, 4, 0, I64, block(e, NULL, body, 2, I64));
}

/*
 * (list, more, shape) -> the list with the elements of `more` after its own,
 * for `list += more`; takes over the reference to `list`, and only looks at
 * `more`, which may be the list. A list held alone that has room is extended
 * in place; otherwise the result is a new list of the shape with as much
 * room again as it holds, so that appending one element at a time copies
 * each element a bounded number of times.
 */
static void define_list_append(E e) {
    enum { LIST, MORE, SHAPE, LENGTH, ADDED, TOTAL, ROOM, RESULT };
    X in_place[4] = {
        copy_bytes(e, slot_address(e, local(e, LIST), local(e, LENGTH)),
            add(e, local(e, MORE), k(e, 8 * HEADER)), words(e, local(e, ADDED))),
        store(e, local(e, LIST), COUNT, local(e, TOTAL)),
        bone_wasm_retain_children(e, local(e, LIST), local(e, LENGTH)),
        give(e, local(e, LIST)),
    };
    /* The new list's own elements move from the old one when nothing else
       holds it, else are shared with it. */
    X moved[2] = {
        bone_wasm_retain_children(e, local(e, RESULT), local(e, LENGTH)),
        bone_wasm_free_block(e, local(e, LIST)),
    };
    X shared[2] = {
        bone_wasm_retain_children(e, local(e, RESULT), k(e, 0)),
        bone_wasm_release(e, local(e, LIST)),
    };
    X body[13] = {
        set(e, LENGTH, load(e, local(e, LIST), COUNT)),
        set(e, ADDED, load(e, local(e, MORE), COUNT)),
        set(e, TOTAL, add(e, local(e, LENGTH), local(e, ADDED))),
        when(e, both(e, bone_wasm_is_unique(e, local(e, LIST)),
                op(e, BinaryenLeUInt64(), local(e, TOTAL),
                    load(e, local(e, LIST), CAPACITY))),
            block(e, NULL, in_place, 4, UNREACHABLE)),
        set(e, ROOM, BinaryenSelect(e->module, lt_u(e, local(e, TOTAL), k(e, 2)),
            k(e, 4), op(e, BinaryenShlInt64(), local(e, TOTAL), k(e, 1)))),
        set(e, RESULT, bone_wasm_alloc_shaped(e, words(e, add(e, local(e, ROOM), k(e, HEADER))),
            local(e, SHAPE))),
        store(e, local(e, RESULT), RESERVED, k(e, 0)),
        store(e, local(e, RESULT), COUNT, local(e, TOTAL)),
        store(e, local(e, RESULT), CAPACITY, local(e, ROOM)),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8 * HEADER)),
            add(e, local(e, LIST), k(e, 8 * HEADER)), words(e, local(e, LENGTH))),
        copy_bytes(e, slot_address(e, local(e, RESULT), local(e, LENGTH)),
            add(e, local(e, MORE), k(e, 8 * HEADER)), words(e, local(e, ADDED))),
        BinaryenIf(e->module, bone_wasm_is_unique(e, local(e, LIST)),
            block(e, NULL, moved, 2, NONE), block(e, NULL, shared, 2, NONE)),
        local(e, RESULT),
    };
    define(e, BONE_WASM_RUNTIME_LIST_APPEND, 3, 5, I64, block(e, NULL, body, 13, I64));
}

/* (left, right, shape) -> a new list of the shape holding the elements of
   left followed by those of right. */
static void define_list_concat(E e) {
    enum { LEFT, RIGHT, SHAPE, LEFT_LENGTH, RIGHT_LENGTH, RESULT };
    X body[10] = {
        set(e, LEFT_LENGTH, load(e, local(e, LEFT), COUNT)),
        set(e, RIGHT_LENGTH, load(e, local(e, RIGHT), COUNT)),
        set(e, RESULT, bone_wasm_alloc_shaped(e, words(e, add(e, k(e, HEADER),
            add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH)))), local(e, SHAPE))),
        store(e, local(e, RESULT), RESERVED, k(e, 0)),
        store(e, local(e, RESULT), COUNT,
            add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))),
        store(e, local(e, RESULT), CAPACITY,
            add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8 * HEADER)),
            add(e, local(e, LEFT), k(e, 8 * HEADER)), words(e, local(e, LEFT_LENGTH))),
        copy_bytes(e, slot_address(e, local(e, RESULT), local(e, LEFT_LENGTH)),
            add(e, local(e, RIGHT), k(e, 8 * HEADER)), words(e, local(e, RIGHT_LENGTH))),
        bone_wasm_retain_children(e, local(e, RESULT), k(e, 0)),
        local(e, RESULT),
    };
    define(e, BONE_WASM_RUNTIME_LIST_CONCAT, 3, 3, I64, block(e, NULL, body, 10, I64));
}

/*
 * Maps
 *
 * `[index][count][capacity][key, value, ...]`, entries in insertion order. A
 * map is written in place as a list is. The index finds the entry of a key
 * without looking at the others: `[mask][slot: i32...]`, mask + 1 slots (a
 * power of two), each 0 or one more than the position of an entry, the
 * entries placed by the hash of their keys with linear probing. It is built
 * on the first lookup in a map that has entries (a map someone else built,
 * a copy, a map `remove` returned) at most a quarter full; an insertion
 * adds to it, and frees it when it would be more than half full, so that
 * the next lookup builds it again twice as large. Only the map refers to
 * its index, which is a leaf object freed with the map (see bone:children);
 * a copy of the map has none.
 */

/* The address of entry `index` (an expression): its key; its value follows. */
static X entry_address(E e, X map, X index) {
    return add(e, add(e, map, k(e, 8 * HEADER)), op(e, BinaryenShlInt64(), index, k(e, 4)));
}

/* The address of slot `position` of the index `index`. */
static X index_slot(E e, X index, X position) {
    return add(e, add(e, index, k(e, 8)), op(e, BinaryenShlInt64(), position, k(e, 2)));
}

static X load32(E e, X pointer) {
    return BinaryenLoad(e->module, 4, false, 0, 0, I64, address(e, pointer), BONE_WASM_MEMORY);
}

static X store32(E e, X pointer, X value) {
    return BinaryenStore(e->module, 4, 0, 0, address(e, pointer), value, I64,
        BONE_WASM_MEMORY);
}

/* The first slot to look at for a key whose hash is `hash`: the hash, mixed
   so that its low bits depend on all of it, under the index's mask. */
static X first_slot(E e, X hash, X mask) {
    X mixed = mul(e, hash, k(e, (int64_t)UINT64_C(0x9E3779B97F4A7C15)));
    return op(e, BinaryenAndInt64(), op(e, BinaryenXorInt64(), mixed,
        op(e, BinaryenShrUInt64(), BinaryenExpressionCopy(mixed, e->module), k(e, 32))), mask);
}

static void map_helper_name(BoneWasmTypeId map, BoneWasmMapHelper helper, char *name,
    size_t capacity) {
    static const char *const helpers[] = {"find", "slot", "insert", "remove", "index", "probe"};
    (void)snprintf(name, capacity, "bone:map_%s:%zu", helpers[helper], map);
}

BoneWasmExpr bone_wasm_map_call(BoneWasmEmitter *emitter, BoneWasmTypeId map,
    BoneWasmMapHelper helper, BoneWasmExpr *operands, size_t count) {
    char name[48];
    map_helper_name(map, helper, name, sizeof(name));
    emitter->types[map].map_requested = true;
    return BinaryenCall(emitter->module, name, operands, (BinaryenIndex)count, I64);
}

static void define_map_helper(E e, BoneWasmTypeId map, BoneWasmMapHelper helper,
    BinaryenIndex parameters, BinaryenIndex locals, X body) {
    char name[48];
    BinaryenType types[12];
    for (BinaryenIndex index = 0; index < 12; ++index) types[index] = I64;
    map_helper_name(map, helper, name, sizeof(name));
    (void)BinaryenAddFunction(e->module, name, BinaryenTypeCreate(types, parameters),
        I64, types, locals, body);
}

static X map_find(E e, BoneWasmTypeId map, X target, X key) {
    X operands[2] = {target, key};
    return bone_wasm_map_call(e, map, BONE_WASM_MAP_FIND, operands, 2);
}

static X map_probe(E e, BoneWasmTypeId map, X target, X key) {
    X operands[2] = {target, key};
    return bone_wasm_map_call(e, map, BONE_WASM_MAP_PROBE, operands, 2);
}

/* (map) -> the map's index, built from its entries and stored in the map. */
static void define_map_index(E e, BoneWasmTypeId map, BoneWasmTypeId key_type) {
    enum { MAP, ENTRIES, SIZE, INDEX, AT, ENTRY };
    BoneSpan nowhere = {0, 0};
    X mask = sub(e, local(e, SIZE), k(e, 1));
    X widen = set(e, SIZE, op(e, BinaryenShlInt64(), local(e, SIZE), k(e, 1)));
    X clear[2] = {
        store(e, add(e, add(e, local(e, INDEX), k(e, 8)), local(e, AT)), 0, k(e, 0)),
        set(e, AT, add(e, local(e, AT), k(e, 8))),
    };
    X next = set(e, AT, op(e, BinaryenAndInt64(), add(e, local(e, AT), k(e, 1)),
        BinaryenExpressionCopy(mask, e->module)));
    X place[4] = {
        set(e, AT, first_slot(e, bone_wasm_hash(e, key_type,
            load(e, entry_address(e, local(e, MAP), local(e, ENTRY)), 0), nowhere),
            BinaryenExpressionCopy(mask, e->module))),
        repeat_while(e, "taken", ne(e, load32(e, index_slot(e, local(e, INDEX),
            local(e, AT))), k(e, 0)), &next, 1),
        store32(e, index_slot(e, local(e, INDEX), local(e, AT)),
            add(e, local(e, ENTRY), k(e, 1))),
        set(e, ENTRY, add(e, local(e, ENTRY), k(e, 1))),
    };
    X body[9] = {
        set(e, ENTRIES, load(e, local(e, MAP), COUNT)),
        set(e, SIZE, k(e, 8)),
        repeat_while(e, "widen", lt_u(e, op(e, BinaryenShrUInt64(), local(e, SIZE), k(e, 2)),
            local(e, ENTRIES)), &widen, 1),
        set(e, INDEX, alloc(e, add(e, k(e, 8), op(e, BinaryenShlInt64(), local(e, SIZE),
            k(e, 2))))),
        store(e, local(e, INDEX), 0, mask),
        repeat_while(e, "clear", lt_u(e, local(e, AT), op(e, BinaryenShlInt64(),
            local(e, SIZE), k(e, 2))), clear, 2),
        repeat_while(e, "entries", lt_u(e, local(e, ENTRY), local(e, ENTRIES)), place, 4),
        store(e, local(e, MAP), INDEX_WORD, local(e, INDEX)),
        local(e, INDEX),
    };
    define_map_helper(e, map, BONE_WASM_MAP_INDEX, 1, 5, block(e, NULL, body, 9, I64));
}

/* (map, key) -> the address of the slot of the map's index that holds the
   entry of the key, or that is empty where an entry for it would go. */
static void define_map_probe(E e, BoneWasmTypeId map, BoneWasmTypeId key_type) {
    enum { MAP, KEY, INDEX, MASK, AT, ENTRY };
    BoneSpan nowhere = {0, 0};
    X found = give(e, index_slot(e, local(e, INDEX), local(e, AT)));
    X step[4] = {
        set(e, ENTRY, load32(e, index_slot(e, local(e, INDEX), local(e, AT)))),
        when(e, eq(e, local(e, ENTRY), k(e, 0)), found),
        when(e, bone_wasm_equal(e, key_type,
                load(e, entry_address(e, local(e, MAP), sub(e, local(e, ENTRY), k(e, 1))), 0),
                local(e, KEY), nowhere),
            BinaryenExpressionCopy(found, e->module)),
        set(e, AT, op(e, BinaryenAndInt64(), add(e, local(e, AT), k(e, 1)), local(e, MASK))),
    };
    X loop = BinaryenLoop(e->module, "slots", block(e, NULL, (X[]){
        block(e, NULL, step, 4, NONE), BinaryenBreak(e->module, "slots", NULL, NULL),
    }, 2, UNREACHABLE));
    X body[5] = {
        set(e, INDEX, load(e, local(e, MAP), INDEX_WORD)),
        when(e, eq(e, local(e, INDEX), k(e, 0)), set(e, INDEX,
            bone_wasm_map_call(e, map, BONE_WASM_MAP_INDEX, (X[]){local(e, MAP)}, 1))),
        set(e, MASK, load(e, local(e, INDEX), 0)),
        set(e, AT, first_slot(e, bone_wasm_hash(e, key_type, local(e, KEY), nowhere),
            local(e, MASK))),
        loop,
    };
    define_map_helper(e, map, BONE_WASM_MAP_PROBE, 2, 4, block(e, NULL, body, 5, UNREACHABLE));
}

/* (map, key) -> the position of the key's entry, or -1. A map without
   entries gets no index. */
static void define_map_find(E e, BoneWasmTypeId map) {
    enum { MAP, KEY };
    X body[2] = {
        when(e, eq(e, load(e, local(e, MAP), COUNT), k(e, 0)), give(e, k(e, -1))),
        sub(e, load32(e, map_probe(e, map, local(e, MAP), local(e, KEY))), k(e, 1)),
    };
    define_map_helper(e, map, BONE_WASM_MAP_FIND, 2, 0, block(e, NULL, body, 2, I64));
}

static void define_map_slot(E e, BoneWasmTypeId map) {
    enum { MAP, KEY, START, END, INDEX };
    static const char message[] = "the map has no entry for this key";
    X body[3] = {
        set(e, INDEX, map_find(e, map, local(e, MAP), local(e, KEY))),
        when(e, lt_s(e, local(e, INDEX), k(e, 0)),
            bone_wasm_fail_at(e, BONE_INTERPRETER_KEY_NOT_FOUND,
                address(e, local(e, START)), address(e, local(e, END)), message)),
        add(e, entry_address(e, local(e, MAP), local(e, INDEX)), k(e, 8)),
    };
    define_map_helper(e, map, BONE_WASM_MAP_SLOT, 4, 1, block(e, NULL, body, 3, I64));
}

/* Retains the value when values of the type are counted. */
static X retain_if(E e, BoneWasmTypeId type, X value) {
    return bone_wasm_type_counted(e, type) ? bone_wasm_retain(e, value) : value;
}

/* (map, key) -> the map, held alone, with an entry for the key: the map
   itself unless it had to grow. The entry's value is 0 until the caller
   stores one; the key is only looked at. */
static void define_map_insert(E e, BoneWasmTypeId map) {
    enum { MAP, KEY, ENTRIES, ROOM, COPY, SLOT, INDEX };
    size_t shape = bone_wasm_shape(e, map);
    BoneWasmTypeId key_type = e->types[map].arguments[0];
    X grow[8] = {
        set(e, ROOM, BinaryenSelect(e->module, lt_u(e, local(e, ENTRIES), k(e, 2)),
            k(e, 4), op(e, BinaryenShlInt64(), local(e, ENTRIES), k(e, 1)))),
        set(e, COPY, bone_wasm_alloc(e, add(e, k(e, 8 * HEADER),
            op(e, BinaryenShlInt64(), local(e, ROOM), k(e, 4))), shape)),
        store(e, local(e, COPY), INDEX_WORD, load(e, local(e, MAP), INDEX_WORD)),
        store(e, local(e, COPY), COUNT, local(e, ENTRIES)),
        store(e, local(e, COPY), CAPACITY, local(e, ROOM)),
        copy_bytes(e, add(e, local(e, COPY), k(e, 8 * HEADER)),
            add(e, local(e, MAP), k(e, 8 * HEADER)),
            op(e, BinaryenShlInt64(), local(e, ENTRIES), k(e, 4))),
        /* The entries and the index moved: nothing else held the map. */
        bone_wasm_free_block(e, local(e, MAP)),
        set(e, MAP, local(e, COPY)),
    };
    /* The index has room for the entry, or is dropped. */
    X drop[2] = {
        bone_wasm_free_block(e, local(e, INDEX)),
        store(e, local(e, MAP), INDEX_WORD, k(e, 0)),
    };
    X body[10] = {
        set(e, SLOT, map_probe(e, map, local(e, MAP), local(e, KEY))),
        when(e, ne(e, load32(e, local(e, SLOT)), k(e, 0)), give(e, local(e, MAP))),
        set(e, ENTRIES, load(e, local(e, MAP), COUNT)),
        when(e, ge_u(e, local(e, ENTRIES), load(e, local(e, MAP), CAPACITY)),
            block(e, NULL, grow, 8, NONE)),
        store(e, entry_address(e, local(e, MAP), local(e, ENTRIES)), 0,
            retain_if(e, key_type, local(e, KEY))),
        store(e, entry_address(e, local(e, MAP), local(e, ENTRIES)), 1, k(e, 0)),
        store(e, local(e, MAP), COUNT, add(e, local(e, ENTRIES), k(e, 1))),
        set(e, INDEX, load(e, local(e, MAP), INDEX_WORD)),
        BinaryenIf(e->module, lt_u(e, op(e, BinaryenShlInt64(), local(e, ENTRIES), k(e, 1)),
                load(e, local(e, INDEX), 0)),
            store32(e, local(e, SLOT), add(e, local(e, ENTRIES), k(e, 1))),
            block(e, NULL, drop, 2, NONE)),
        local(e, MAP),
    };
    define_map_helper(e, map, BONE_WASM_MAP_INSERT, 2, 5, block(e, NULL, body, 10, I64));
}

/* (map, key) -> the map without the key's entry: a new map, without an
   index, or the map itself, one more reference to it, when it has no such
   entry. */
static void define_map_remove(E e, BoneWasmTypeId map) {
    enum { MAP, KEY, INDEX, REST, RESULT };
    size_t shape = bone_wasm_shape(e, map);
    X sixteen_index = op(e, BinaryenShlInt64(), local(e, INDEX), k(e, 4));
    X body[11] = {
        set(e, INDEX, map_find(e, map, local(e, MAP), local(e, KEY))),
        when(e, lt_s(e, local(e, INDEX), k(e, 0)),
            give(e, bone_wasm_retain(e, local(e, MAP)))),
        set(e, REST, sub(e, load(e, local(e, MAP), COUNT), k(e, 1))),
        set(e, RESULT, bone_wasm_alloc(e, add(e, k(e, 8 * HEADER),
            op(e, BinaryenShlInt64(), local(e, REST), k(e, 4))), shape)),
        store(e, local(e, RESULT), INDEX_WORD, k(e, 0)),
        store(e, local(e, RESULT), COUNT, local(e, REST)),
        store(e, local(e, RESULT), CAPACITY, local(e, REST)),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8 * HEADER)),
            add(e, local(e, MAP), k(e, 8 * HEADER)), sixteen_index),
        copy_bytes(e, entry_address(e, local(e, RESULT), local(e, INDEX)),
            entry_address(e, local(e, MAP), add(e, local(e, INDEX), k(e, 1))),
            op(e, BinaryenShlInt64(), sub(e, local(e, REST), local(e, INDEX)), k(e, 4))),
        bone_wasm_retain_children(e, local(e, RESULT), k(e, 0)),
        local(e, RESULT),
    };
    define_map_helper(e, map, BONE_WASM_MAP_REMOVE, 2, 3, block(e, NULL, body, 11, I64));
}

bool bone_wasm_define_map_helpers(BoneWasmEmitter *emitter) {
    bool defined = false;
    /* Defining a helper can intern types, which extends the table. */
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].map_requested || emitter->types[id].map_defined) continue;
        emitter->types[id].map_defined = true;
        BoneWasmTypeId key_type = emitter->types[id].arguments[0];
        define_map_index(emitter, id, key_type);
        define_map_probe(emitter, id, key_type);
        define_map_find(emitter, id);
        define_map_slot(emitter, id);
        define_map_insert(emitter, id);
        define_map_remove(emitter, id);
        defined = true;
    }
    return defined;
}

BoneWasmExpr bone_wasm_data_call(BoneWasmEmitter *emitter, BoneWasmRuntime routine,
    BoneWasmExpr *operands, size_t count) {
    return call(emitter, routine, operands, (BinaryenIndex)count, I64);
}

void bone_wasm_define_data_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    switch (routine) {
        case BONE_WASM_RUNTIME_INDEX_FAILURE:
            define_out_of_range(emitter, routine, " is out of range for a list of length ");
            break;
        case BONE_WASM_RUNTIME_BYTES_INDEX_FAILURE:
            define_out_of_range(emitter, routine, " is out of range for bytes of length ");
            break;
        case BONE_WASM_RUNTIME_BYTES_AT: define_bytes_at(emitter); break;
        case BONE_WASM_RUNTIME_BYTE_CHECK: define_byte_check(emitter); break;
        case BONE_WASM_RUNTIME_LIST_SLOT: define_list_slot(emitter); break;
        case BONE_WASM_RUNTIME_LIST_APPEND: define_list_append(emitter); break;
        case BONE_WASM_RUNTIME_LIST_CONCAT: define_list_concat(emitter); break;
        case BONE_WASM_RUNTIME_COPY_BYTES: define_copy_bytes(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_CONCAT: define_text_concat(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_COMPARE: define_text_compare(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_LENGTH: define_text_length(emitter); break;
        case BONE_WASM_RUNTIME_INT_TO_TEXT: define_int_to_text(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_TO_INT: define_text_to_int(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_APPEND: define_text_append(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_RESERVE: define_text_reserve(emitter); break;
        case BONE_WASM_RUNTIME_IS_BOUNDARY: define_is_boundary(emitter); break;
        case BONE_WASM_RUNTIME_MATCHES_AT: define_matches_at(emitter); break;
        case BONE_WASM_RUNTIME_SLICE: define_slice(emitter); break;
        case BONE_WASM_RUNTIME_FIND: define_find(emitter); break;
        case BONE_WASM_RUNTIME_UTF8_VALID: define_utf8_valid(emitter); break;
        case BONE_WASM_RUNTIME_TEXT_HASH: define_text_hash(emitter); break;
        default:
            (void)bone_wasm_internal_error(emitter, "an undefined runtime routine is used");
            break;
    }
}

BoneWasmExpr bone_wasm_text_binary(BoneWasmEmitter *emitter, BoneTokenKind operator_kind,
    BoneWasmExpr left, BoneWasmExpr right) {
    E e = emitter;
    X operands[2] = {left, right};
    if (operator_kind == BONE_TOKEN_PLUS || operator_kind == BONE_TOKEN_PLUS_EQUAL) {
        return call(e, BONE_WASM_RUNTIME_TEXT_CONCAT, operands, 2, I64);
    }
    X order = call(e, BONE_WASM_RUNTIME_TEXT_COMPARE, operands, 2, I64);
    switch (operator_kind) {
        case BONE_TOKEN_LESS: return to_i64(e, lt_s(e, order, k(e, 0)));
        case BONE_TOKEN_LESS_EQUAL:
            return to_i64(e, op(e, BinaryenLeSInt64(), order, k(e, 0)));
        case BONE_TOKEN_GREATER:
            return to_i64(e, op(e, BinaryenGtSInt64(), order, k(e, 0)));
        case BONE_TOKEN_GREATER_EQUAL:
            return to_i64(e, op(e, BinaryenGeSInt64(), order, k(e, 0)));
        default:
            return bone_wasm_internal_error(e, "an operator that does not apply to text");
    }
}

/* Intrinsics */

/* Option<Int64> of what bone:find returns: none for -1, else some. */
static X found_option(BoneWasmFunction *function, X text, X needle, X start,
    bool boundaries) {
    E e = function->emitter;
    X none;
    int64_t some_tag;
    if (!option_shape(e, &none, &some_tag)) return BinaryenUnreachable(e->module);
    BinaryenIndex position = function->parameter_count + function->local_count++;
    BinaryenIndex found = function->parameter_count + function->local_count++;
    X operands[4] = {text, needle, start, k(e, boundaries ? 1 : 0)};
    X present[4] = {
        set(e, found, alloc(e, k(e, 16))),
        store(e, local(e, found), 0, k(e, some_tag)),
        store(e, local(e, found), 1, local(e, position)),
        local(e, found),
    };
    X items[2] = {
        set(e, position, call(e, BONE_WASM_RUNTIME_FIND, operands, 4, I64)),
        BinaryenIf(e->module, lt_s(e, local(e, position), k(e, 0)), none,
            block(e, NULL, present, 4, I64)),
    };
    return block(e, NULL, items, 2, I64);
}

/* The shape of what the intrinsic function returns. */
static size_t result_shape(BoneWasmFunction *function) {
    return bone_wasm_shape(function->emitter, bone_wasm_type(function->emitter,
        &function->env, function->callable->result, function->callable->span));
}

BoneWasmExpr bone_wasm_lower_intrinsic(BoneWasmFunction *function) {
    E e = function->emitter;
    const BoneIrCallable *callable = function->callable;
    X parameters[4];
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        parameters[index] = local(e, function->first_parameter + (BinaryenIndex)index);
    }
    switch (e->ir->definitions[callable->owner].intrinsic) {
        case BONE_INTRINSIC_TEXT_LENGTH:
            return call(e, BONE_WASM_RUNTIME_TEXT_LENGTH, parameters, 1, I64);
        case BONE_INTRINSIC_INT_TO_TEXT:
            return call(e, BONE_WASM_RUNTIME_INT_TO_TEXT, parameters, 1, I64);
        case BONE_INTRINSIC_INT_BIT_AND:
            return op(e, BinaryenAndInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_INT_BIT_OR:
            return op(e, BinaryenOrInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_INT_BIT_XOR:
            return op(e, BinaryenXorInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_INT_BIT_NOT:
            return op(e, BinaryenXorInt64(), parameters[0], k(e, -1));
        /* The amount is 0 to 63 by the prelude's `requires`. */
        case BONE_INTRINSIC_INT_SHIFT_LEFT:
            return op(e, BinaryenShlInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_INT_SHIFT_RIGHT:
            return op(e, BinaryenShrSInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_INT_SHIFT_RIGHT_LOGICAL:
            return op(e, BinaryenShrUInt64(), parameters[0], parameters[1]);
        case BONE_INTRINSIC_TEXT_TO_INT:
            return call(e, BONE_WASM_RUNTIME_TEXT_TO_INT, parameters, 1, I64);
        case BONE_INTRINSIC_TEXT_BYTE_LENGTH:
        case BONE_INTRINSIC_BYTES_LENGTH:
            return load(e, parameters[0], 0);
        case BONE_INTRINSIC_TEXT_IS_BOUNDARY:
            return is_boundary(e, parameters[0], parameters[1]);
        case BONE_INTRINSIC_TEXT_MATCHES_AT:
            return matches_at(e, parameters[0], parameters[1], parameters[2]);
        case BONE_INTRINSIC_TEXT_SLICE:
            return call(e, BONE_WASM_RUNTIME_SLICE, parameters, 3, I64);
        case BONE_INTRINSIC_TEXT_FIND_FROM:
            return found_option(function, parameters[0], parameters[1], parameters[2], true);
        case BONE_INTRINSIC_TEXT_TO_BYTES:
            /* The same bytes, one more reference to them. */
            return bone_wasm_retain(e, parameters[0]);
        case BONE_INTRINSIC_BYTES_SLICE:
            return call(e, BONE_WASM_RUNTIME_SLICE, parameters, 3, I64);
        case BONE_INTRINSIC_BYTES_FIND_FROM:
            return found_option(function, parameters[0], parameters[1], parameters[2], false);
        case BONE_INTRINSIC_BYTES_TO_TEXT: {
            X none;
            int64_t some_tag;
            if (!option_shape(e, &none, &some_tag)) return BinaryenUnreachable(e->module);
            BinaryenIndex some = function->parameter_count + function->local_count++;
            X present[4] = {
                set(e, some, bone_wasm_alloc(e, k(e, 16), result_shape(function))),
                store(e, local(e, some), 0, k(e, some_tag)),
                store(e, local(e, some), 1, bone_wasm_retain(e, parameters[0])),
                local(e, some),
            };
            return BinaryenIf(e->module,
                ne(e, call(e, BONE_WASM_RUNTIME_UTF8_VALID, parameters, 1, I64), k(e, 0)),
                block(e, NULL, present, 4, I64), none);
        }
        case BONE_INTRINSIC_LIST_LENGTH:
        case BONE_INTRINSIC_MAP_LENGTH:
            return load(e, parameters[0], COUNT);
        case BONE_INTRINSIC_MAP_GET:
        case BONE_INTRINSIC_MAP_REMOVE: {
            /* The map type of this instance: its first parameter's. */
            BoneWasmTypeId map = bone_wasm_type(e, &function->env,
                e->ir->locals[e->ir->roots[callable->parameters.offset]].type,
                callable->span);
            if (e->ir->definitions[callable->owner].intrinsic == BONE_INTRINSIC_MAP_REMOVE) {
                return bone_wasm_map_call(e, map, BONE_WASM_MAP_REMOVE, parameters, 2);
            }
            X none;
            int64_t some_tag;
            if (!option_shape(e, &none, &some_tag)) return BinaryenUnreachable(e->module);
            BinaryenIndex entry = function->parameter_count + function->local_count++;
            BinaryenIndex found = function->parameter_count + function->local_count++;
            X present[4] = {
                set(e, found, bone_wasm_alloc(e, k(e, 16), result_shape(function))),
                store(e, local(e, found), 0, k(e, some_tag)),
                store(e, local(e, found), 1, retain_if(e, e->types[map].arguments[1], load(e,
                    entry_address(e, local(e, function->first_parameter),
                        local(e, entry)), 1))),
                local(e, found),
            };
            X items[2] = {
                set(e, entry, map_find(e, map, parameters[0], parameters[1])),
                BinaryenIf(e->module, lt_s(e, local(e, entry), k(e, 0)), none,
                    block(e, NULL, present, 4, I64)),
            };
            return block(e, NULL, items, 2, I64);
        }
        default:
            return bone_wasm_unsupported(e, callable->span, "this intrinsic");
    }
}
