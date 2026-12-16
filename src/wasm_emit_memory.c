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
    [BONE_WASM_RUNTIME_RENDER_GROW] = "bone:render_grow",
    [BONE_WASM_RUNTIME_WALK_PUSH] = "bone:walk_push",
    [BONE_WASM_RUNTIME_RETAIN] = "bone:retain",
    [BONE_WASM_RUNTIME_RELEASE] = "bone:release",
    [BONE_WASM_RUNTIME_CHILDREN] = "bone:children",
    [BONE_WASM_RUNTIME_FREE_BLOCK] = "bone:free_block",
    [BONE_WASM_RUNTIME_COPY] = "bone:copy",
    [BONE_WASM_RUNTIME_OWN] = "bone:own",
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
static X eq(E e, X left, X right) { return op(e, BinaryenEqInt64(), left, right); }
static X ne(E e, X left, X right) { return op(e, BinaryenNeInt64(), left, right); }
static X le_u(E e, X left, X right) { return op(e, BinaryenLeUInt64(), left, right); }
static X lt_u(E e, X left, X right) { return op(e, BinaryenLtUInt64(), left, right); }
static X when(E e, X condition, X then) { return BinaryenIf(e->module, condition, then, NULL); }
static X give(E e, X value) { return BinaryenReturn(e->module, value); }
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

/* The header word of the object at `object`, and its count (an i32). */
static X header(E e, X object) { return load(e, sub(e, object, k(e, 8)), 0); }
static X count_of(E e, X object) {
    return BinaryenLoad(e->module, 4, false, 0, 0, I32, address(e, sub(e, object, k(e, 8))),
        BONE_WASM_MEMORY);
}
static X set_count(E e, X object, X count) {
    return BinaryenStore(e->module, 4, 0, 0, address(e, sub(e, object, k(e, 8))), count, I32,
        BONE_WASM_MEMORY);
}
static X i32(E e, int32_t value) { return bone_wasm_i32(e, value); }
static X op32(E e, BinaryenOp operation, X left, X right) {
    return BinaryenBinary(e->module, operation, left, right);
}
/* The bytes a block of the object's class has, header included. */
static X block_size(E e, X object) {
    X class = shr(e, shl(e, header(e, object), k(e, 24)), k(e, 56));
    return call(e, BONE_WASM_RUNTIME_CLASS_SIZE, &class, 1, I64);
}
static X copy_words(E e, X destination, X source, X bytes) {
    X operands[3] = {destination, source, bytes};
    return call(e, BONE_WASM_RUNTIME_COPY_BYTES, operands, 3, NONE);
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

/* (heap base): the heap of a new entry call, empty, with no free blocks and
   nothing being freed (a trap may have ended the last call mid-way). */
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
    /* The walk stack's frames were in the heap. */
    bool walks = e->runtime_used[BONE_WASM_RUNTIME_WALK_PUSH];
    X body[7] = {
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_HEAP, local(e, BASE)),
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_DEAD, k(e, 0)),
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_FREEING, k(e, 0)),
        block(e, "cleared", &loop, 1, NONE),
        walks ? BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_WALK, k(e, 0)) : BinaryenNop(e->module),
        walks ? BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_WALK_TOP, k(e, 0))
            : BinaryenNop(e->module),
        walks ? BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_WALK_ROOM, k(e, 0))
            : BinaryenNop(e->module),
    };
    define(e, BONE_WASM_RUNTIME_RESET, 1, 1, NONE, block(e, NULL, body, 7, NONE));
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

/* (): `bone.render` moved to a new block with room for twice the bytes it
   holds, never freed either; its old block is freed. Rendering a value of a
   recursive type allocates as it goes (see bone:walk_push), so the text
   cannot simply grow past the top of the heap. */
static void define_render_grow(E e) {
    enum { TEXT, BYTES, GROWN };
    X body[6] = {
        set(e, TEXT, BinaryenGlobalGet(e->module, BONE_WASM_GLOBAL_RENDER, I64)),
        set(e, BYTES, add(e, load(e, local(e, TEXT), 0), k(e, 8))),
        set(e, GROWN, bone_wasm_alloc(e, shl(e, local(e, BYTES), k(e, 1)), 0)),
        set_count(e, local(e, GROWN), i32(e, (int32_t)BONE_WASM_STICKY)),
        copy_words(e, local(e, GROWN), local(e, TEXT), local(e, BYTES)),
        call(e, BONE_WASM_RUNTIME_FREE_BLOCK, (X[]){local(e, TEXT)}, 1, NONE),
    };
    X all[2] = {
        block(e, NULL, body, 6, NONE),
        BinaryenGlobalSet(e->module, BONE_WASM_GLOBAL_RENDER, local(e, GROWN)),
    };
    define(e, BONE_WASM_RUNTIME_RENDER_GROW, 0, 3, NONE, block(e, NULL, all, 2, NONE));
}

/*
 * (kind, a, b, c): the frame `[kind][a][b][c]` on top of the walk stack. The
 * frames are held by one object; when it is full they move to a new one with
 * room for twice as many, and the old one is freed.
 */
static void define_walk_push(E e) {
    enum { KIND, A, B, C, TOP, AT, ROOM, GROWN };
    BinaryenModuleRef module = e->module;
    X walk = BinaryenGlobalGet(module, BONE_WASM_GLOBAL_WALK, I64);
    X room = BinaryenGlobalGet(module, BONE_WASM_GLOBAL_WALK_ROOM, I64);
    X grow[6] = {
        set(e, ROOM, BinaryenSelect(module, eq(e, room, k(e, 0)), k(e, 64),
            shl(e, BinaryenExpressionCopy(room, module), k(e, 1)))),
        set(e, GROWN, bone_wasm_alloc(e, shl(e, local(e, ROOM), k(e, 5)), 0)),
        copy_words(e, local(e, GROWN), walk, shl(e, local(e, TOP), k(e, 5))),
        when(e, ne(e, BinaryenExpressionCopy(walk, module), k(e, 0)),
            call(e, BONE_WASM_RUNTIME_FREE_BLOCK, (X[]){BinaryenExpressionCopy(walk, module)},
                1, NONE)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_WALK, local(e, GROWN)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_WALK_ROOM, local(e, ROOM)),
    };
    X body[8] = {
        set(e, TOP, BinaryenGlobalGet(module, BONE_WASM_GLOBAL_WALK_TOP, I64)),
        when(e, eq(e, local(e, TOP), BinaryenExpressionCopy(room, module)),
            block(e, NULL, grow, 6, NONE)),
        set(e, AT, add(e, BinaryenExpressionCopy(walk, module), shl(e, local(e, TOP), k(e, 5)))),
        store(e, local(e, AT), 0, local(e, KIND)),
        store(e, local(e, AT), 1, local(e, A)),
        store(e, local(e, AT), 2, local(e, B)),
        store(e, local(e, AT), 3, local(e, C)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_WALK_TOP, add(e, local(e, TOP), k(e, 1))),
    };
    define(e, BONE_WASM_RUNTIME_WALK_PUSH, 4, 4, NONE, block(e, NULL, body, 8, NONE));
}


/* (object) -> object, with one more reference counted to it. */
static void define_retain(E e) {
    enum { OBJECT };
    X counted = op32(e, BinaryenNeInt32(), count_of(e, local(e, OBJECT)),
        i32(e, (int32_t)BONE_WASM_STICKY));
    X body[2] = {
        when(e, ne(e, local(e, OBJECT), k(e, 0)), when(e, counted,
            set_count(e, local(e, OBJECT), op32(e, BinaryenAddInt32(),
                count_of(e, local(e, OBJECT)), i32(e, 1))))),
        local(e, OBJECT),
    };
    define(e, BONE_WASM_RUNTIME_RETAIN, 1, 0, I64, block(e, NULL, body, 2, I64));
}

/*
 * (object): one reference fewer. At none the object is dead: it goes on the
 * `bone.dead` stack, linked through its count. Unless a release further out
 * is already freeing, the stack is then emptied: each dead object releases
 * what it refers to, which may add to the stack, and its block goes on its
 * free list. So freeing a value of any depth takes no Wasm stack.
 */
static void define_release(E e) {
    enum { OBJECT, COUNT, DEAD };
    BinaryenModuleRef module = e->module;
    X dead = BinaryenGlobalGet(module, BONE_WASM_GLOBAL_DEAD, I64);
    X free_one[4] = {
        set(e, DEAD, BinaryenGlobalGet(module, BONE_WASM_GLOBAL_DEAD, I64)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_DEAD, BinaryenUnary(module,
            BinaryenExtendUInt32(), count_of(e, local(e, DEAD)))),
        call(e, BONE_WASM_RUNTIME_CHILDREN, (X[]){local(e, DEAD), k(e, 0), k(e, 0)}, 3, NONE),
        call(e, BONE_WASM_RUNTIME_FREE_BLOCK, (X[]){local(e, DEAD)}, 1, NONE),
    };
    X drain[2] = {
        BinaryenBreak(module, "drained", eq(e, dead, k(e, 0)), NULL),
        block(e, NULL, free_one, 4, NONE),
    };
    X repeat[2] = {block(e, NULL, drain, 2, NONE), BinaryenBreak(module, "drain", NULL, NULL)};
    X loop = BinaryenLoop(module, "drain", block(e, NULL, repeat, 2, UNREACHABLE));
    X body[9] = {
        when(e, eq(e, local(e, OBJECT), k(e, 0)), BinaryenReturn(module, NULL)),
        set(e, COUNT, BinaryenUnary(module, BinaryenExtendUInt32(),
            count_of(e, local(e, OBJECT)))),
        when(e, eq(e, local(e, COUNT), k(e, BONE_WASM_STICKY)), BinaryenReturn(module, NULL)),
        when(e, ne(e, local(e, COUNT), k(e, 1)), block(e, NULL, (X[]){
            set_count(e, local(e, OBJECT), BinaryenUnary(module, BinaryenWrapInt64(),
                sub(e, local(e, COUNT), k(e, 1)))),
            BinaryenReturn(module, NULL),
        }, 2, UNREACHABLE)),
        set_count(e, local(e, OBJECT), BinaryenUnary(module, BinaryenWrapInt64(),
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_DEAD, I64))),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_DEAD, local(e, OBJECT)),
        when(e, ne(e, BinaryenGlobalGet(module, BONE_WASM_GLOBAL_FREEING, I64), k(e, 0)),
            BinaryenReturn(module, NULL)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_FREEING, k(e, 1)),
        block(e, "drained", &loop, 1, NONE),
    };
    X all[2] = {
        block(e, NULL, body, 9, NONE),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_FREEING, k(e, 0)),
    };
    define(e, BONE_WASM_RUNTIME_RELEASE, 1, 2, NONE, block(e, NULL, all, 2, NONE));
}

/* Retains (retain nonzero) or releases one slot's value. */
static X visit(E e, BinaryenIndex retain, X value) {
    X copy = BinaryenExpressionCopy(value, e->module);
    return BinaryenIf(e->module, BinaryenUnary(e->module, BinaryenWrapInt64(), local(e, retain)),
        BinaryenDrop(e->module, call(e, BONE_WASM_RUNTIME_RETAIN, &value, 1, I64)),
        call(e, BONE_WASM_RUNTIME_RELEASE, &copy, 1, NONE));
}

/*
 * (object, retain, first): retains (retain nonzero) or releases what the
 * object's counted slots refer to, as its shape says: for a list or map the
 * elements or entries from `first` on, for anything else every counted slot.
 */
static void define_children(E e) {
    enum { OBJECT, RETAIN, FIRST, ENTRY, WORD, KIND, LIMIT, INDEX, MASK, BASE, SLOT };
    BinaryenModuleRef module = e->module;
    /* Slots marked in the bitmask words at ENTRY + 8, WORD of them. */
    X bits[3] = {
        set(e, SLOT, add(e, local(e, BASE), shl(e,
            BinaryenUnary(module, BinaryenCtzInt64(), local(e, MASK)), k(e, 3)))),
        visit(e, RETAIN, load(e, local(e, SLOT), 0)),
        set(e, MASK, op(e, BinaryenAndInt64(), local(e, MASK), sub(e, local(e, MASK), k(e, 1)))),
    };
    X bit_loop[2] = {
        BinaryenBreak(module, "bits.done", eq(e, local(e, MASK), k(e, 0)), NULL),
        block(e, NULL, bits, 3, NONE),
    };
    X words[4] = {
        set(e, MASK, load(e, add(e, local(e, ENTRY), shl(e, add(e, local(e, INDEX), k(e, 1)),
            k(e, 3))), 0)),
        set(e, BASE, add(e, local(e, OBJECT), shl(e, local(e, INDEX), k(e, 9)))),
        block(e, "bits.done", (X[]){BinaryenLoop(module, "bits", block(e, NULL, (X[]){
            block(e, NULL, bit_loop, 2, NONE), BinaryenBreak(module, "bits", NULL, NULL),
        }, 2, UNREACHABLE))}, 1, NONE),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
    };
    X slots_loop = block(e, "words.done", (X[]){BinaryenLoop(module, "words", block(e, NULL, (X[]){
        BinaryenBreak(module, "words.done", op(e, BinaryenGeUInt64(), local(e, INDEX),
            local(e, LIMIT)), NULL),
        block(e, NULL, words, 4, NONE),
        BinaryenBreak(module, "words", NULL, NULL),
    }, 3, UNREACHABLE))}, 1, NONE);
    X slots[3] = {
        set(e, LIMIT, shr(e, local(e, WORD), k(e, 8))),
        set(e, INDEX, k(e, 0)),
        slots_loop,
    };
    /* Element or entry INDEX of a list or map: STEP bytes each. */
    X element = add(e, add(e, local(e, OBJECT), k(e, 8 * BONE_WASM_COLLECTION_HEADER)),
        shl(e, local(e, INDEX), local(e, SLOT)));
    X items[2] = {
        BinaryenIf(module, BinaryenUnary(module, BinaryenWrapInt64(),
                op(e, BinaryenAndInt64(), local(e, WORD), k(e, 1 << 8))),
            visit(e, RETAIN, load(e, element, 0)), NULL),
        BinaryenIf(module, BinaryenUnary(module, BinaryenWrapInt64(),
                op(e, BinaryenAndInt64(), local(e, WORD), k(e, 2 << 8))),
            visit(e, RETAIN, load(e, BinaryenExpressionCopy(element, module), 1)), NULL),
    };
    X items_loop = block(e, "items.done", (X[]){BinaryenLoop(module, "items", block(e, NULL, (X[]){
        BinaryenBreak(module, "items.done", op(e, BinaryenGeUInt64(), local(e, INDEX),
            local(e, LIMIT)), NULL),
        block(e, NULL, items, 2, NONE),
        set(e, INDEX, add(e, local(e, INDEX), k(e, 1))),
        BinaryenBreak(module, "items", NULL, NULL),
    }, 4, UNREACHABLE))}, 1, NONE);
    /* A list's elements are one slot each and its flag is bit 0; a map's
       entries are two, its keys' flag bit 0 and its values' bit 1. A map
       that is freed frees its index, which nothing else refers to. */
    X index = load(e, local(e, OBJECT), BONE_WASM_COLLECTION_INDEX);
    X collection[6] = {
        when(e, op32(e, BinaryenAndInt32(), eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_MAP)),
                op32(e, BinaryenAndInt32(), eq(e, local(e, RETAIN), k(e, 0)),
                    ne(e, index, k(e, 0)))),
            call(e, BONE_WASM_RUNTIME_FREE_BLOCK,
                (X[]){BinaryenExpressionCopy(index, module)}, 1, NONE)),
        when(e, eq(e, shr(e, local(e, WORD), k(e, 8)), k(e, 0)), BinaryenReturn(module, NULL)),
        set(e, LIMIT, load(e, local(e, OBJECT), BONE_WASM_COLLECTION_COUNT)),
        set(e, INDEX, local(e, FIRST)),
        set(e, SLOT, BinaryenSelect(module, eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_LIST)),
            k(e, 3), k(e, 4))),
        items_loop,
    };
    /* An enum value has the shape of its tag's payload, SLOTS or LEAF. */
    X variant[4] = {
        set(e, ENTRY, shl(e, load(e, add(e, local(e, ENTRY), shl(e,
            add(e, load(e, local(e, OBJECT), 0), k(e, 1)), k(e, 3))), 0), k(e, 3))),
        when(e, eq(e, local(e, ENTRY), k(e, 0)), BinaryenReturn(module, NULL)),
        set(e, WORD, load(e, local(e, ENTRY), 0)),
        set(e, KIND, op(e, BinaryenAndInt64(), local(e, WORD), k(e, 255))),
    };
    X body[6] = {
        set(e, ENTRY, shl(e, shr(e, header(e, local(e, OBJECT)), k(e, 40)), k(e, 3))),
        when(e, eq(e, local(e, ENTRY), k(e, 0)), BinaryenReturn(module, NULL)),
        set(e, WORD, load(e, local(e, ENTRY), 0)),
        set(e, KIND, op(e, BinaryenAndInt64(), local(e, WORD), k(e, 255))),
        when(e, eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_ENUM)),
            block(e, NULL, variant, 4, NONE)),
        BinaryenIf(module, eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_SLOTS)),
            block(e, NULL, slots, 3, NONE), block(e, NULL, collection, 6, NONE)),
    };
    define(e, BONE_WASM_RUNTIME_CHILDREN, 3, 8, NONE, block(e, NULL, body, 6, NONE));
}

/* (object): the object's block on the free list of its class. */
static void define_free_block(E e) {
    enum { OBJECT, HEAD };
    X class = BinaryenLoad(e->module, 1, false, 0, 0, I64,
        address(e, sub(e, local(e, OBJECT), k(e, 4))), BONE_WASM_MEMORY);
    X body[3] = {
        set(e, HEAD, add(e, k(e, BONE_WASM_FREE_LISTS), shl(e, class, k(e, 3)))),
        store(e, local(e, OBJECT), 0, load(e, local(e, HEAD), 0)),
        store(e, local(e, HEAD), 0, local(e, OBJECT)),
    };
    define(e, BONE_WASM_RUNTIME_FREE_BLOCK, 1, 1, NONE, block(e, NULL, body, 3, NONE));
}

/*
 * (object, shape) -> a copy of one level of the object, with the shape and a
 * count of one, whose counted slots refer to what the object's do, each of
 * those retained. A list or map is copied with as much room as it has
 * elements or entries, and a map without its index; anything else, its
 * whole block.
 */
static void define_copy(E e) {
    enum { OBJECT, SHAPE, KIND, BYTES, COPY };
    BinaryenModuleRef module = e->module;
    X entries = load(e, local(e, OBJECT), BONE_WASM_COLLECTION_COUNT);
    X collection_bytes = add(e, k(e, 8 * BONE_WASM_COLLECTION_HEADER),
        shl(e, entries, BinaryenSelect(module, eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_LIST)),
            k(e, 3), k(e, 4))));
    X collection = op32(e, BinaryenOrInt32(), eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_LIST)),
        eq(e, local(e, KIND), k(e, BONE_WASM_SHAPE_MAP)));
    X body[6] = {
        set(e, KIND, BinaryenSelect(module, eq(e, local(e, SHAPE), k(e, 0)), k(e, 0),
            op(e, BinaryenAndInt64(), load(e, shl(e, local(e, SHAPE), k(e, 3)), 0), k(e, 255)))),
        set(e, BYTES, BinaryenSelect(module, collection, collection_bytes,
            sub(e, block_size(e, local(e, OBJECT)), k(e, 8)))),
        set(e, COPY, bone_wasm_alloc_shaped(e, local(e, BYTES), local(e, SHAPE))),
        copy_words(e, local(e, COPY), local(e, OBJECT), local(e, BYTES)),
        BinaryenIf(module, BinaryenExpressionCopy(collection, module), block(e, NULL, (X[]){
            store(e, local(e, COPY), BONE_WASM_COLLECTION_INDEX, k(e, 0)),
            store(e, local(e, COPY), BONE_WASM_COLLECTION_CAPACITY,
                load(e, local(e, COPY), BONE_WASM_COLLECTION_COUNT)),
        }, 2, NONE), NULL),
        call(e, BONE_WASM_RUNTIME_CHILDREN, (X[]){local(e, COPY), k(e, 1), k(e, 0)}, 3, NONE),
    };
    X all[2] = {block(e, NULL, body, 6, NONE), local(e, COPY)};
    define(e, BONE_WASM_RUNTIME_COPY, 2, 3, I64, block(e, NULL, all, 2, I64));
}

/* (object, shape) -> see bone_wasm_own. */
static void define_own(E e) {
    enum { OBJECT, SHAPE, COPY };
    X operands[2] = {local(e, OBJECT), local(e, SHAPE)};
    X body[4] = {
        when(e, op32(e, BinaryenEqInt32(), count_of(e, local(e, OBJECT)), i32(e, 1)),
            give(e, local(e, OBJECT))),
        set(e, COPY, call(e, BONE_WASM_RUNTIME_COPY, operands, 2, I64)),
        call(e, BONE_WASM_RUNTIME_RELEASE, (X[]){local(e, OBJECT)}, 1, NONE),
        local(e, COPY),
    };
    define(e, BONE_WASM_RUNTIME_OWN, 2, 1, I64, block(e, NULL, body, 4, I64));
}

BoneWasmExpr bone_wasm_retain(BoneWasmEmitter *emitter, BoneWasmExpr value) {
    return call(emitter, BONE_WASM_RUNTIME_RETAIN, &value, 1, I64);
}

BoneWasmExpr bone_wasm_release(BoneWasmEmitter *emitter, BoneWasmExpr value) {
    return call(emitter, BONE_WASM_RUNTIME_RELEASE, &value, 1, NONE);
}

BoneWasmExpr bone_wasm_retain_children(BoneWasmEmitter *emitter, BoneWasmExpr object,
    BoneWasmExpr first) {
    X operands[3] = {object, k(emitter, 1), first};
    return call(emitter, BONE_WASM_RUNTIME_CHILDREN, operands, 3, NONE);
}

BoneWasmExpr bone_wasm_free_block(BoneWasmEmitter *emitter, BoneWasmExpr object) {
    return call(emitter, BONE_WASM_RUNTIME_FREE_BLOCK, &object, 1, NONE);
}

BoneWasmExpr bone_wasm_is_unique(BoneWasmEmitter *emitter, BoneWasmExpr object) {
    return op32(emitter, BinaryenEqInt32(), count_of(emitter, object), i32(emitter, 1));
}

BoneWasmExpr bone_wasm_block_room(BoneWasmEmitter *emitter, BoneWasmExpr object) {
    return sub(emitter, block_size(emitter, object), k(emitter, 8));
}

BoneWasmExpr bone_wasm_own(BoneWasmEmitter *emitter, BoneWasmExpr object, size_t shape) {
    X operands[2] = {object, k(emitter, (int64_t)shape)};
    return call(emitter, BONE_WASM_RUNTIME_OWN, operands, 2, I64);
}

BoneWasmExpr bone_wasm_alloc(BoneWasmEmitter *emitter, BoneWasmExpr size, size_t shape) {
    return bone_wasm_alloc_shaped(emitter, size, k(emitter, (int64_t)shape));
}

BoneWasmExpr bone_wasm_alloc_shaped(BoneWasmEmitter *emitter, BoneWasmExpr size,
    BoneWasmExpr shape) {
    X operands[2] = {size, shape};
    return call(emitter, BONE_WASM_RUNTIME_ALLOC, operands, 2, I64);
}

BoneWasmExpr bone_wasm_render_start(BoneWasmEmitter *emitter) {
    emitter->render_used = true;
    return call(emitter, BONE_WASM_RUNTIME_RENDER_START, NULL, 0, NONE);
}

BoneWasmExpr bone_wasm_render_grow(BoneWasmEmitter *emitter) {
    return call(emitter, BONE_WASM_RUNTIME_RENDER_GROW, NULL, 0, NONE);
}

BoneWasmExpr bone_wasm_walk_push(BoneWasmEmitter *emitter, BoneWasmExpr kind, BoneWasmExpr a,
    BoneWasmExpr b, BoneWasmExpr c) {
    X operands[4] = {kind, a, b, c};
    return call(emitter, BONE_WASM_RUNTIME_WALK_PUSH, operands, 4, NONE);
}

bool bone_wasm_define_memory_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine) {
    switch (routine) {
        case BONE_WASM_RUNTIME_ALLOC: define_alloc(emitter); return true;
        case BONE_WASM_RUNTIME_BUMP: define_bump(emitter); return true;
        case BONE_WASM_RUNTIME_CLASS_SIZE: define_class_size(emitter); return true;
        case BONE_WASM_RUNTIME_HOST_ALLOC: define_host_alloc(emitter); return true;
        case BONE_WASM_RUNTIME_RESET: define_reset(emitter); return true;
        case BONE_WASM_RUNTIME_RENDER_START: define_render_start(emitter); return true;
        case BONE_WASM_RUNTIME_RENDER_GROW: define_render_grow(emitter); return true;
        case BONE_WASM_RUNTIME_WALK_PUSH: define_walk_push(emitter); return true;
        case BONE_WASM_RUNTIME_RETAIN: define_retain(emitter); return true;
        case BONE_WASM_RUNTIME_RELEASE: define_release(emitter); return true;
        case BONE_WASM_RUNTIME_CHILDREN: define_children(emitter); return true;
        case BONE_WASM_RUNTIME_FREE_BLOCK: define_free_block(emitter); return true;
        case BONE_WASM_RUNTIME_COPY: define_copy(emitter); return true;
        case BONE_WASM_RUNTIME_OWN: define_own(emitter); return true;
        default: return false;
    }
}
