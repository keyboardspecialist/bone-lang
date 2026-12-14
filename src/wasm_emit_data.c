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

static const char *const names[SOL_WASM_RUNTIME_COUNT] = {
    [SOL_WASM_RUNTIME_COPY_BYTES] = "sol:copy_bytes",
    [SOL_WASM_RUNTIME_TEXT_CONCAT] = "sol:text_concat",
    [SOL_WASM_RUNTIME_TEXT_COMPARE] = "sol:text_compare",
    [SOL_WASM_RUNTIME_TEXT_LENGTH] = "sol:text_length",
    [SOL_WASM_RUNTIME_INT_TO_TEXT] = "sol:int_to_text",
    [SOL_WASM_RUNTIME_TEXT_TO_INT] = "sol:text_to_int",
};

const char *sol_wasm_data_runtime_name(SolWasmRuntime routine) {
    return names[routine] != NULL ? names[routine] : "sol:missing";
}

/*
 * Builders for routine bodies. Every local and parameter of a routine is an
 * i64 and is named by its index.
 */

typedef SolWasmEmitter *E;
typedef SolWasmExpr X;

static X local(E e, BinaryenIndex index) {
    return BinaryenLocalGet(e->module, index, I64);
}

static X set(E e, BinaryenIndex index, X value) {
    return BinaryenLocalSet(e->module, index, value);
}

static X k(E e, int64_t value) {
    return sol_wasm_i64(e, value);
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
    return BinaryenLoad(e->module, 1, false, 0, 0, I64, address(e, pointer), SOL_WASM_MEMORY);
}

static X store8(E e, X pointer, X value) {
    return BinaryenStore(e->module, 1, 0, 0, address(e, pointer), value, I64,
        SOL_WASM_MEMORY);
}

static X load(E e, X object, size_t slot) { return sol_wasm_load(e, object, slot); }

static X store(E e, X object, size_t slot, X value) {
    return sol_wasm_store(e, object, slot, value);
}

static X when(E e, X condition, X then) {
    return BinaryenIf(e->module, condition, then, NULL);
}

static X give(E e, X value) { return BinaryenReturn(e->module, value); }

static X call(E e, SolWasmRuntime routine, X *operands, BinaryenIndex count,
    BinaryenType result) {
    return BinaryenCall(e->module, sol_wasm_runtime(e, routine), operands, count, result);
}

static X alloc(E e, X bytes) {
    return call(e, SOL_WASM_RUNTIME_ALLOC, &bytes, 1, I64);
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
static void define(E e, SolWasmRuntime routine, BinaryenIndex parameters,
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
    define(e, SOL_WASM_RUNTIME_COPY_BYTES, 3, 1, NONE, block(e, NULL, body, 2, NONE));
}

static X copy_bytes(E e, X destination, X source, X count) {
    X operands[3] = {destination, source, count};
    return call(e, SOL_WASM_RUNTIME_COPY_BYTES, operands, 3, NONE);
}

/* (left, right) -> the text holding left's bytes followed by right's. An
   empty operand makes the other one the result, which texts being immutable
   allows. */
static void define_text_concat(E e) {
    enum { LEFT, RIGHT, LEFT_LENGTH, RIGHT_LENGTH, RESULT };
    X body[8] = {
        set(e, LEFT_LENGTH, load(e, local(e, LEFT), 0)),
        set(e, RIGHT_LENGTH, load(e, local(e, RIGHT), 0)),
        when(e, eq(e, local(e, LEFT_LENGTH), k(e, 0)), give(e, local(e, RIGHT))),
        when(e, eq(e, local(e, RIGHT_LENGTH), k(e, 0)), give(e, local(e, LEFT))),
        set(e, RESULT, alloc(e, add(e, k(e, 8),
            add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))))),
        store(e, local(e, RESULT), 0, add(e, local(e, LEFT_LENGTH), local(e, RIGHT_LENGTH))),
        copy_bytes(e, add(e, local(e, RESULT), k(e, 8)), add(e, local(e, LEFT), k(e, 8)),
            local(e, LEFT_LENGTH)),
        copy_bytes(e, add(e, add(e, local(e, RESULT), k(e, 8)), local(e, LEFT_LENGTH)),
            add(e, local(e, RIGHT), k(e, 8)), local(e, RIGHT_LENGTH)),
    };
    X all[2] = {block(e, NULL, body, 8, NONE), local(e, RESULT)};
    define(e, SOL_WASM_RUNTIME_TEXT_CONCAT, 2, 3, I64, block(e, NULL, all, 2, I64));
}

/* The byte `index` of the text `text`. */
static X text_byte(E e, BinaryenIndex text, BinaryenIndex index) {
    return load8(e, add(e, add(e, local(e, text), k(e, 8)), local(e, index)));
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
    define(e, SOL_WASM_RUNTIME_TEXT_COMPARE, 2, 6, I64, block(e, NULL, body, 5, I64));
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
    define(e, SOL_WASM_RUNTIME_TEXT_LENGTH, 1, 3, I64, block(e, NULL, body, 3, I64));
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
    define(e, SOL_WASM_RUNTIME_INT_TO_TEXT, 1, 6, I64, block(e, NULL, all, 2, I64));
}

/* The prelude's `Option.none` and the tag of `Option.some`. */
static bool option_shape(E e, X *none, int64_t *some_tag) {
    SolIrOption option;
    if (!sol_ir_prelude_option(e->ir, &option)) {
        (void)sol_wasm_internal_error(e, "the standard prelude has no Option");
        return false;
    }
    size_t first = e->ir->definitions[option.definition].variants.offset;
    *none = k(e, (int64_t)sol_wasm_static_tag(e, option.none - first));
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
    define(e, SOL_WASM_RUNTIME_TEXT_TO_INT, 1, 6, I64, block(e, NULL, all, 2, I64));
}

void sol_wasm_define_data_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    switch (routine) {
        case SOL_WASM_RUNTIME_COPY_BYTES: define_copy_bytes(emitter); break;
        case SOL_WASM_RUNTIME_TEXT_CONCAT: define_text_concat(emitter); break;
        case SOL_WASM_RUNTIME_TEXT_COMPARE: define_text_compare(emitter); break;
        case SOL_WASM_RUNTIME_TEXT_LENGTH: define_text_length(emitter); break;
        case SOL_WASM_RUNTIME_INT_TO_TEXT: define_int_to_text(emitter); break;
        case SOL_WASM_RUNTIME_TEXT_TO_INT: define_text_to_int(emitter); break;
        default:
            (void)sol_wasm_internal_error(emitter, "an undefined runtime routine is used");
            break;
    }
}

SolWasmExpr sol_wasm_text_binary(SolWasmEmitter *emitter, SolTokenKind operator_kind,
    SolWasmExpr left, SolWasmExpr right) {
    E e = emitter;
    X operands[2] = {left, right};
    if (operator_kind == SOL_TOKEN_PLUS || operator_kind == SOL_TOKEN_PLUS_EQUAL) {
        return call(e, SOL_WASM_RUNTIME_TEXT_CONCAT, operands, 2, I64);
    }
    X order = call(e, SOL_WASM_RUNTIME_TEXT_COMPARE, operands, 2, I64);
    switch (operator_kind) {
        case SOL_TOKEN_LESS: return to_i64(e, lt_s(e, order, k(e, 0)));
        case SOL_TOKEN_LESS_EQUAL:
            return to_i64(e, op(e, BinaryenLeSInt64(), order, k(e, 0)));
        case SOL_TOKEN_GREATER:
            return to_i64(e, op(e, BinaryenGtSInt64(), order, k(e, 0)));
        case SOL_TOKEN_GREATER_EQUAL:
            return to_i64(e, op(e, BinaryenGeSInt64(), order, k(e, 0)));
        default:
            return sol_wasm_internal_error(e, "an operator that does not apply to text");
    }
}

/* Intrinsics */

SolWasmExpr sol_wasm_lower_intrinsic(SolWasmFunction *function) {
    E e = function->emitter;
    const SolIrCallable *callable = function->callable;
    X parameters[4];
    if (callable->parameters.count > 4) {
        return sol_wasm_internal_error(e, "an intrinsic has too many parameters");
    }
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        parameters[index] = local(e, function->first_parameter + (BinaryenIndex)index);
    }
    switch (e->ir->definitions[callable->owner].intrinsic) {
        case SOL_INTRINSIC_TEXT_LENGTH:
            return call(e, SOL_WASM_RUNTIME_TEXT_LENGTH, parameters, 1, I64);
        case SOL_INTRINSIC_INT_TO_TEXT:
            return call(e, SOL_WASM_RUNTIME_INT_TO_TEXT, parameters, 1, I64);
        case SOL_INTRINSIC_TEXT_TO_INT:
            return call(e, SOL_WASM_RUNTIME_TEXT_TO_INT, parameters, 1, I64);
        default:
            return sol_wasm_unsupported(e, callable->span, "this intrinsic");
    }
}
