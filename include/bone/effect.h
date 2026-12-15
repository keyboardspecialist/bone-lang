#ifndef BONE_EFFECT_H
#define BONE_EFFECT_H

#include "bone/ast.h"
#include "bone/type.h"

#include <stddef.h>

typedef enum {
    BONE_EFFECT_ATOM_NO_ARGUMENT,
    BONE_EFFECT_ATOM_STATIC_PATH,
    BONE_EFFECT_ATOM_PARAMETER,
    BONE_EFFECT_ATOM_SELF,
    /* `fails<E>`: the argument is the error type E, not an authority. */
    BONE_EFFECT_ATOM_ERROR,
} BoneEffectAtomArgumentKind;

typedef struct {
    /* For BONE_EFFECT_ATOM_ERROR the spans locate the atom where it was
       declared, or the `fail` or call it was inferred from; two such atoms
       are the same effect exactly when their error types are. */
    BoneSpan name;
    BoneSpan argument;
    BoneSpan span;
    BoneEffectAtomArgumentKind argument_kind;
    BoneParameterId parameter;
    /* Meaningful only for BONE_EFFECT_ATOM_ERROR. */
    BoneType error;
} BoneEffectAtom;

typedef struct {
    BoneEffectAtom *atoms;
    size_t count;
} BoneEffectSet;

#endif
