#ifndef BONE_TYPE_H
#define BONE_TYPE_H

#include <stddef.h>

/*
 * A checked type: a kind and, for the kinds that need one, an index into the
 * table that kind names (a definition, an interned application or function
 * signature, a type parameter, ...). Two BoneType values denote the same type
 * exactly when both members are equal.
 */
typedef enum {
    BONE_TYPE_UNKNOWN,
    BONE_TYPE_ERROR,
    BONE_TYPE_INT64,
    BONE_TYPE_BOOL,
    BONE_TYPE_TEXT,
    BONE_TYPE_UNIT,
    BONE_TYPE_NOMINAL,
    BONE_TYPE_APPLICATION,
    BONE_TYPE_FUNCTION,
    BONE_TYPE_FUNCTION_SIGNATURE,
    BONE_TYPE_CAPABILITY_OPERATION,
    BONE_TYPE_VARIANT,
    BONE_TYPE_NEVER,
    BONE_TYPE_PARAMETER,
    BONE_TYPE_SELF,
    BONE_TYPE_TRAIT_METHOD,
} BoneTypeKind;

typedef struct {
    BoneTypeKind kind;
    size_t definition;
} BoneType;

#endif
