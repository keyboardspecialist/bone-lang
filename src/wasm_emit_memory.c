#include "wasm_emit_internal.h"

#include <stdio.h>
#include <string.h>

/*
 * Memory of a module: the size-class allocator over the bump-allocated heap,
 * and the reference counts that free objects during an entry call. See
 * "Memory" in docs/wasm-backend.md.
 *
 * A block is a header and the object after it; the address a value holds is
 * the object's. A freed block goes on the free list of its class, linked
 * through the object's first slot, and allocation takes from that list
 * before it bumps the heap. Blocks are never split or merged.
 */

#define I32 BinaryenTypeInt32()
#define I64 BinaryenTypeInt64()
#define NONE BinaryenTypeNone()
#define UNREACHABLE BinaryenTypeUnreachable()
#define WASM_PAGE_BYTES 65536u

static const char *const names[BONE_WASM_RUNTIME_COUNT] = {
    [BONE_WASM_RUNTIME_BUMP] = "bone:bump",
    [BONE_WASM_RUNTIME_CLASS_SIZE] = "bone:class_size",
    [BONE_WASM_RUNTIME_HOST_ALLOC] = "bone:host_alloc",
    [BONE_WASM_RUNTIME_RESET] = "bone:reset",
    [BONE_WASM_RUNTIME_RENDER_START] = "bone:render_start",
};

const char *bone_wasm_memory_runtime_name(BoneWasmRuntime routine) {
    return names[routine];
}

typedef BoneWasmEmitter *E;
typedef BoneWasmExpr X;

static X local(E e, BinaryenIndex index) { return BinaryenLocalGet(e->module, index, I64); }
static X set(E e, BinaryenIndex index, X value) {
    return BinaryenLocalSet(e->module, index, value);
}
static X k(E e, int64_t value) { return bone_wasm_i64(e, value); }
static X op(E e, BinaryenOp operation, X left, X right) {
    return BinaryenBinary(e->module, operation, left, right);
}
static X add(E e, X left, X right) { return op(e, BinaryenAddInt64(), left, right); }
static X sub(E e, X left, X right) { return op(e, BinaryenSubInt64(), left, right); }
static X shl(E e, X left, X right) { return op(e, BinaryenShlInt64(), left, right); }
static X shr(E e, X left, X right) { return op(e, BinaryenShrUInt64(), left, right); }
static X ne(E e, X left, X right) { return op(e, BinaryenNeInt64(), left, right); }
static X le_u(E e, X left, X right) { return op(e, BinaryenLeUInt64(), left, right); }
static X lt_u(E e, X left, X right) { return op(e, BinaryenLtUInt64(), left, right); }
static X when(E e, X condition, X then) { return BinaryenIf(e->module, condition, then, NULL); }
static X block(E e, const char *name, X *items, size_t count, BinaryenType type) {
    return BinaryenBlock(e->module, name, items, (BinaryenIndex)count, type);
}
static X address(E e, X pointer) { return BinaryenUnary(e->module, BinaryenWrapInt64(), pointer); }
static X load(E e, X object, size_t slot) { return bone_wasm_load(e, object, slot); }
static X store(E e, X object, size_t slot, X value) {
    return bone_wasm_store(e, object, slot, value);
}
static X call(E e, BoneWasmRuntime routine, X *operands, BinaryenIndex count,
    BinaryenType result) {
    return BinaryenCall(e->module, bone_wasm_runtime(e, routine), operands, count, result);
}

/* Sets the header word of the object at `object`. */
static X set_header(E e, X object, X value) {
    return store(e, sub(e, object, k(e, 8)), 0, value);
}

static void define(E e, BoneWasmRuntime routine, BinaryenIndex parameters,
    BinaryenIndex locals, BinaryenType result, X body) {
    BinaryenType types[16];
    for (BinaryenIndex index = 0; index < 16; ++index) types[index] = I64;
    (void)BinaryenAddFunction(e->module, bone_wasm_runtime(e, routine),
        BinaryenTypeCreate(types, parameters), result, types, locals, body);
}

static const char memory_message[] = "Wasm memory limit exceeded";

static X out_of_memory(E e) {
    return bone_wasm_fail(e, BONE_INTERPRETER_VALUE_LIMIT, (BoneSpan){0, 0}, memory_message);
}

/*
 * (bytes) -> address: `bytes`, a multiple of 8, taken from the top of the
 * heap. Memory grows on demand; reaching the module's maximum is a Bone
 * failure, not a bare trap.
 */
static void define_bump(E e) {
    enum { BYTES, START, END, MEMORY_END };
    BinaryenModuleRef module = e->module;
    X grow_pages = BinaryenUnary(module, BinaryenWrapInt64(),
        shr(e, add(e, sub(e, local(e, END), local(e, MEMORY_END)),
            k(e, WASM_PAGE_BYTES - 1)), k(e, 16)));
    X body[6] = {
        set(e, START, BinaryenGlobalGet(module, BONE_WASM_GLOBAL_HEAP, I64)),
        set(e, END, add(e, local(e, START), local(e, BYTES))),
        set(e, MEMORY_END, shl(e, BinaryenUnary(module, BinaryenExtendUInt32(),
            BinaryenMemorySize(module, BONE_WASM_MEMORY, false)), k(e, 16))),
        when(e, op(e, BinaryenGtUInt64(), local(e, END), local(e, MEMORY_END)),
            when(e, BinaryenBinary(module, BinaryenEqInt32(),
                    BinaryenMemoryGrow(module, grow_pages, BONE_WASM_MEMORY, false),
                    bone_wasm_i32(e, -1)),
                out_of_memory(e))),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_HEAP, local(e, END)),
        local(e, START),
    };
    define(e, BONE_WASM_RUNTIME_BUMP, 1, 3, I64, block(e, NULL, body, 6, I64));
}

/* (class) -> the bytes a block of the class has, header included. */
static void define_class_size(E e) {
    enum { CLASS };
    X step = sub(e, local(e, CLASS), k(e, 2));
    X body = BinaryenSelect(e->module, lt_u(e, local(e, CLASS), k(e, 2)),
        add(e, k(e, 16), shl(e, local(e, CLASS), k(e, 3))),
        shl(e, add(e, k(e, 4), op(e, BinaryenAndInt64(), step, k(e, 3))),
            add(e, k(e, 3), shr(e, BinaryenExpressionCopy(step, e->module), k(e, 2)))));
    define(e, BONE_WASM_RUNTIME_CLASS_SIZE, 1, 0, I64, body);
}

/*
 * (size, shape) -> a new object of `size` bytes and that shape, whose count
 * is one. The block is the smallest class that holds the header and the
 * object: from the class's free list when it has one, else from the heap.
 * Its contents are not cleared.
 */
static void define_alloc(E e) {
    enum { SIZE, SHAPE, BYTES, LAST, POWER, CLASS, HEAD, OBJECT };
    BinaryenModuleRef module = e->module;
    /* Above 32 bytes, with 2^POWER <= BYTES - 1 < 2^(POWER + 1): the four
       classes of that power, by the two bits below the leading one. */
    X large[3] = {
        set(e, LAST, sub(e, local(e, BYTES), k(e, 1))),
        set(e, POWER, sub(e, k(e, 63),
            BinaryenUnary(module, BinaryenClzInt64(), local(e, LAST)))),
        set(e, CLASS, sub(e, add(e, shl(e, sub(e, local(e, POWER), k(e, 5)), k(e, 2)),
            shr(e, local(e, LAST), sub(e, local(e, POWER), k(e, 2)))), k(e, 1))),
    };
    X small = set(e, CLASS, BinaryenSelect(module, le_u(e, local(e, BYTES), k(e, 16)), k(e, 0),
        BinaryenSelect(module, le_u(e, local(e, BYTES), k(e, 24)), k(e, 1), k(e, 2))));
    X size = local(e, CLASS);
    X fresh = add(e, call(e, BONE_WASM_RUNTIME_BUMP, (X[]){
        call(e, BONE_WASM_RUNTIME_CLASS_SIZE, &size, 1, I64)}, 1, I64), k(e, 8));
    X body[7] = {
        when(e, op(e, BinaryenGtUInt64(), local(e, SIZE), k(e, (int64_t)UINT32_MAX)),
            out_of_memory(e)),
        set(e, BYTES, add(e, local(e, SIZE), k(e, 8))),
        BinaryenIf(module, le_u(e, local(e, BYTES), k(e, 32)), small,
            block(e, NULL, large, 3, NONE)),
        set(e, HEAD, add(e, k(e, BONE_WASM_FREE_LISTS), shl(e, local(e, CLASS), k(e, 3)))),
        set(e, OBJECT, load(e, local(e, HEAD), 0)),
        BinaryenIf(module, ne(e, local(e, OBJECT), k(e, 0)),
            store(e, local(e, HEAD), 0, load(e, local(e, OBJECT), 0)),
            set(e, OBJECT, fresh)),
        set_header(e, local(e, OBJECT), op(e, BinaryenOrInt64(),
            op(e, BinaryenOrInt64(), k(e, 1), shl(e, local(e, CLASS), k(e, 32))),
            shl(e, local(e, SHAPE), k(e, 40)))),
    };
    X all[2] = {block(e, NULL, body, 7, NONE), local(e, OBJECT)};
    define(e, BONE_WASM_RUNTIME_ALLOC, 2, 6, I64, block(e, NULL, all, 2, I64));
}

/* (size) -> an object of `size` bytes that is never freed: what the host
   builds in guest memory (bone_alloc). */
static void define_host_alloc(E e) {
    enum { SIZE, OBJECT };
    X operands[2] = {local(e, SIZE), k(e, 0)};
    X body[3] = {
        set(e, OBJECT, call(e, BONE_WASM_RUNTIME_ALLOC, operands, 2, I64)),
        BinaryenStore(e->module, 4, 0, 0, address(e, sub(e, local(e, OBJECT), k(e, 8))),
            bone_wasm_i32(e, (int32_t)BONE_WASM_STICKY), I32, BONE_WASM_MEMORY),
        local(e, OBJECT),
    };
    define(e, BONE_WASM_RUNTIME_HOST_ALLOC, 1, 1, I64, block(e, NULL, body, 3, I64));
    (void)BinaryenAddFunctionExport(e->module, names[BONE_WASM_RUNTIME_HOST_ALLOC],
        BONE_WASM_EXPORT_ALLOC);
}

/* (heap base): the heap of a new entry call, empty, with no free blocks. */
static void define_reset(E e) {
    enum { BASE, CLASS };
    X clear[2] = {
        store(e, add(e, k(e, BONE_WASM_FREE_LISTS), shl(e, local(e, CLASS), k(e, 3))), 0,
            k(e, 0)),
        set(e, CLASS, add(e, local(e, CLASS), k(e, 1))),
    };
    X loop_body[2] = {
        BinaryenBreak(e->module, "cleared",
            op(e, BinaryenGeUInt64(), local(e, CLASS), k(e, BONE_WASM_CLASS_COUNT)), NULL),
        block(e, NULL, clear, 2, NONE),
    };
    X repeat[2] = {block(e, NULL, loop_body, 2, NONE), BinaryenBreak(e->module, "clear", NULL, NULL)};
    X loop = BinaryenLoop(e->module, "clear", block(e, NULL, repeat, 2, UNREACHABLE));
    X body[2] = {
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_HEAP, local(e, BASE)),
        block(e, "cleared", &loop, 1, NONE),
    };
    define(e, BONE_WASM_RUNTIME_RESET, 1, 1, NONE, block(e, NULL, body, 2, NONE));
}

/* (): `bone.render` set to a new empty Text on top of the heap, never freed. */
static void define_render_start(E e) {
    enum { TEXT };
    X bytes = k(e, 16);
    X body[3] = {
        set(e, TEXT, add(e, call(e, BONE_WASM_RUNTIME_BUMP, &bytes, 1, I64), k(e, 8))),
        set_header(e, local(e, TEXT), k(e, BONE_WASM_STICKY)),
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_RENDER, local(e, TEXT)),
    };
    X all[2] = {block(e, NULL, body, 3, NONE), store(e, local(e, TEXT), 0, k(e, 0))};
    define(e, BONE_WASM_RUNTIME_RENDER_START, 0, 1, NONE, block(e, NULL, all, 2, NONE));
}

BoneWasmExpr bone_wasm_alloc(BoneWasmEmitter *emitter, BoneWasmExpr size, size_t shape) {
    X operands[2] = {size, k(emitter, (int64_t)shape)};
    return call(emitter, BONE_WASM_RUNTIME_ALLOC, operands, 2, I64);
}

BoneWasmExpr bone_wasm_render_start(BoneWasmEmitter *emitter) {
    emitter->render_used = true;
    return call(emitter, BONE_WASM_RUNTIME_RENDER_START, NULL, 0, NONE);
}

bool bone_wasm_define_memory_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    switch (routine) {
        case BONE_WASM_RUNTIME_ALLOC: define_alloc(emitter); return true;
        case BONE_WASM_RUNTIME_BUMP: define_bump(emitter); return true;
        case BONE_WASM_RUNTIME_CLASS_SIZE: define_class_size(emitter); return true;
        case BONE_WASM_RUNTIME_HOST_ALLOC: define_host_alloc(emitter); return true;
        case BONE_WASM_RUNTIME_RESET: define_reset(emitter); return true;
        case BONE_WASM_RUNTIME_RENDER_START: define_render_start(emitter); return true;
        default: return false;
    }
}
