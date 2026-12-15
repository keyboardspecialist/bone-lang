#ifndef BONE_INSPECTION_H
#define BONE_INSPECTION_H

#include "bone/contract.h"
#include "bone/package.h"

#include <stdbool.h>
#include <stdio.h>

/*
 * Unstable compiler-internal API. Inputs must be one mutually consistent set of
 * successful frontend tables. Malformed shapes are rejected before output.
 * Construction failure writes nothing; a transport failure may truncate output.
 */
bool bone_inspection_render(
    FILE *stream,
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    const BoneContractTable *contracts,
    const BoneDiagnostics *diagnostics
);

#endif
