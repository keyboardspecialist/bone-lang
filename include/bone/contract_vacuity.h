#ifndef BONE_CONTRACT_VACUITY_H
#define BONE_CONTRACT_VACUITY_H

#include "bone/declaration_index.h"

#include <stdbool.h>

/*
 * Contracts that say nothing, found by syntactic rules that need no prover
 * (specification, `bone contracts`). A `requires` or `ensures` condition of a
 * top-level function says nothing when
 *   - it mentions no parameter and, in `ensures`, not `result`; or
 *   - each of its `&&` operands is `x.value` compared with something that
 *     the refinement predicate of x's declared type already states, where x
 *     is `result` or a parameter: the same expression with `self` for
 *     `x.value`, or an Int64 bound no tighter than the predicate's bounds.
 * Appends one "contracts: says nothing: <module::name> <clause> <condition>:
 * <reason>\n" line per such condition of the declaration.
 */
void bone_contract_vacuity_append(
    BoneText *out,
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *declaration
);

/*
 * True when a public top-level function states no `ensures` although it
 * returns a value or has an `inout` parameter, so a postcondition could say
 * what it produces.
 */
bool bone_contract_lacks_postcondition(
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *declaration
);

#endif
