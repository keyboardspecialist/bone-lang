#ifndef SOL_EFFECT_H
#define SOL_EFFECT_H

#include "sol/ast.h"
#include "sol/type.h"

#include <stddef.h>

typedef enum {
    SOL_EFFECT_ATOM_NO_ARGUMENT,
    SOL_EFFECT_ATOM_STATIC_PATH,
    SOL_EFFECT_ATOM_PARAMETER,
    SOL_EFFECT_ATOM_SELF,
    /* `fails<E>`: the argument is the error type E, not an authority. */
    SOL_EFFECT_ATOM_ERROR,
} SolEffectAtomArgumentKind;

typedef struct {
    /* For SOL_EFFECT_ATOM_ERROR the spans locate the atom where it was
       declared, or the `fail` or call it was inferred from; two such atoms
       are the same effect exactly when their error types are. */
    SolSpan name;
    SolSpan argument;
    SolSpan span;
    SolEffectAtomArgumentKind argument_kind;
    SolParameterId parameter;
    /* Meaningful only for SOL_EFFECT_ATOM_ERROR. */
    SolType error;
} SolEffectAtom;

typedef struct {
    SolEffectAtom *atoms;
    size_t count;
} SolEffectSet;

#endif
