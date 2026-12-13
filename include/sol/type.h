#ifndef SOL_TYPE_H
#define SOL_TYPE_H

#include <stddef.h>

/*
 * A checked type: a kind and, for the kinds that need one, an index into the
 * table that kind names (a definition, an interned application or function
 * signature, a type parameter, ...). Two SolType values denote the same type
 * exactly when both members are equal.
 */
typedef enum {
    SOL_TYPE_UNKNOWN,
    SOL_TYPE_ERROR,
    SOL_TYPE_INT64,
    SOL_TYPE_BOOL,
    SOL_TYPE_TEXT,
    SOL_TYPE_UNIT,
    SOL_TYPE_NOMINAL,
    SOL_TYPE_APPLICATION,
    SOL_TYPE_FUNCTION,
    SOL_TYPE_FUNCTION_SIGNATURE,
    SOL_TYPE_CAPABILITY_OPERATION,
    SOL_TYPE_VARIANT,
    SOL_TYPE_NEVER,
    SOL_TYPE_PARAMETER,
    SOL_TYPE_SELF,
    SOL_TYPE_TRAIT_METHOD,
} SolTypeKind;

typedef struct {
    SolTypeKind kind;
    size_t definition;
} SolType;

#endif
