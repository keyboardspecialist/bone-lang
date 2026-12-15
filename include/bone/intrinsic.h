#ifndef BONE_INTRINSIC_H
#define BONE_INTRINSIC_H

#include <stddef.h>

/*
 * Intrinsics: declarations of the standard prelude whose implementation the
 * compiler supplies, once in the interpreter and once in the Wasm backend.
 * The prelude declares each with its Bone signature and marks it
 * `@intrinsic("name")`; the name selects the implementation. A function has
 * no body and is otherwise an ordinary callable: its contracts are checked
 * and a call of it counts toward the call depth. A type has no fields a
 * program can name, and its values are built by the compiler.
 */
typedef enum {
    BONE_INTRINSIC_NONE,
    /* Types. */
    BONE_INTRINSIC_LIST,
    BONE_INTRINSIC_MAP,
    BONE_INTRINSIC_BYTES,
    /* Functions. */
    BONE_INTRINSIC_TEXT_LENGTH,
    BONE_INTRINSIC_INT_TO_TEXT,
    BONE_INTRINSIC_INT_ABS,
    BONE_INTRINSIC_INT_BIT_AND,
    BONE_INTRINSIC_INT_BIT_OR,
    BONE_INTRINSIC_INT_BIT_XOR,
    BONE_INTRINSIC_INT_BIT_NOT,
    BONE_INTRINSIC_INT_SHIFT_LEFT,
    BONE_INTRINSIC_INT_SHIFT_RIGHT,
    BONE_INTRINSIC_INT_SHIFT_RIGHT_LOGICAL,
    BONE_INTRINSIC_TEXT_TO_INT,
    BONE_INTRINSIC_TEXT_BYTE_LENGTH,
    BONE_INTRINSIC_TEXT_IS_BOUNDARY,
    BONE_INTRINSIC_TEXT_SLICE,
    BONE_INTRINSIC_TEXT_FIND_FROM,
    BONE_INTRINSIC_TEXT_MATCHES_AT,
    BONE_INTRINSIC_TEXT_TO_BYTES,
    BONE_INTRINSIC_BYTES_LENGTH,
    BONE_INTRINSIC_BYTES_SLICE,
    BONE_INTRINSIC_BYTES_FIND_FROM,
    BONE_INTRINSIC_BYTES_TO_TEXT,
    BONE_INTRINSIC_LIST_LENGTH,
    BONE_INTRINSIC_MAP_LENGTH,
    BONE_INTRINSIC_MAP_GET,
    BONE_INTRINSIC_MAP_REMOVE,
} BoneIntrinsic;

/* The intrinsic with this name, or BONE_INTRINSIC_NONE. */
BoneIntrinsic bone_intrinsic_named(const char *name, size_t length);
/* Whether the intrinsic is a type rather than a function. */
static inline int bone_intrinsic_is_type(BoneIntrinsic intrinsic) {
    return intrinsic == BONE_INTRINSIC_LIST || intrinsic == BONE_INTRINSIC_MAP
        || intrinsic == BONE_INTRINSIC_BYTES;
}

#endif
