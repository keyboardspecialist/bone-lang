#ifndef BONE_EFFECTCHECK_H
#define BONE_EFFECTCHECK_H

#include "bone/diagnostic.h"
#include "bone/effect.h"
#include "bone/hir.h"
#include "bone/parser.h"
#include "bone/typecheck.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    BoneEffectAtom *atoms;
    size_t count;
    /* Omitted private rows are inferred, including rows in recursive call SCCs. */
    bool inferred;
    BoneEffectParameterId effect_parameter;
} BoneEffectRow;

typedef struct {
    /* Indexed by call expression; arguments and rows are table-owned slices. */
    BoneExprId call;
    BoneDefId function;
    BoneEffectParameterId parameter;
    size_t argument_offset;
    size_t argument_count;
    size_t row_offset;
    size_t row_count;
} BoneEffectCallInstantiation;

typedef struct {
    /* Function rows are indexed by BoneDefId; non-function entries are empty. */
    BoneEffectRow *functions;
    size_t function_count;
    BoneEffectRow *capability_members;
    size_t capability_member_count;
    BoneEffectRow *trait_methods;
    size_t trait_method_count;
    BoneEffectCallInstantiation *call_instantiations;
    size_t call_instantiation_count;
    size_t call_instantiation_capacity;
    BoneEffectAtom *call_arguments;
    size_t call_argument_count;
    size_t call_argument_capacity;
    BoneEffectAtom *call_rows;
    size_t call_row_count;
    size_t call_row_capacity;
} BoneEffectTable;

void bone_effect_table_init(BoneEffectTable *table);
void bone_effect_table_free(BoneEffectTable *table);
const BoneEffectCallInstantiation *bone_effect_call_instantiation(
    const BoneEffectTable *table,
    BoneExprId call
);
bool bone_effect_call_arguments(
    const BoneEffectTable *table,
    BoneExprId call,
    const BoneEffectAtom **atoms,
    size_t *count
);
bool bone_effect_call_row(
    const BoneEffectTable *table,
    BoneExprId call,
    const BoneEffectAtom **atoms,
    size_t *count
);

bool bone_effect_check(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneEffectTable *effects,
    BoneDiagnostics *diagnostics
);

#endif
