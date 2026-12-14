#ifndef SOL_INTRINSIC_H
#define SOL_INTRINSIC_H

#include <stddef.h>

/*
 * Intrinsics: declarations of the standard prelude whose implementation the
 * compiler supplies, once in the interpreter and once in the Wasm backend.
 * The prelude declares each with its Sol signature and marks it
 * `@intrinsic("name")`; the name selects the implementation. A function has
 * no body and is otherwise an ordinary callable: its contracts are checked
 * and a call of it counts toward the call depth. A type has no fields a
 * program can name, and its values are built by the compiler.
 */
typedef enum {
    SOL_INTRINSIC_NONE,
    /* Types. */
    SOL_INTRINSIC_LIST,
    SOL_INTRINSIC_MAP,
    /* Functions. */
    SOL_INTRINSIC_TEXT_LENGTH,
    SOL_INTRINSIC_INT_TO_TEXT,
    SOL_INTRINSIC_TEXT_TO_INT,
    SOL_INTRINSIC_LIST_LENGTH,
    SOL_INTRINSIC_MAP_LENGTH,
    SOL_INTRINSIC_MAP_GET,
    SOL_INTRINSIC_MAP_REMOVE,
} SolIntrinsic;

/* The intrinsic with this name, or SOL_INTRINSIC_NONE. */
SolIntrinsic sol_intrinsic_named(const char *name, size_t length);
/* Whether the intrinsic is a type rather than a function. */
static inline int sol_intrinsic_is_type(SolIntrinsic intrinsic) {
    return intrinsic == SOL_INTRINSIC_LIST || intrinsic == SOL_INTRINSIC_MAP;
}

#endif
