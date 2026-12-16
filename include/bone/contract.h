#ifndef BONE_CONTRACT_H
#define BONE_CONTRACT_H

#include "bone/diagnostic.h"
#include "bone/effectcheck.h"
#include "bone/hir.h"
#include "bone/parser.h"
#include "bone/typecheck.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint64_t BoneObligationId;
typedef size_t BoneSnapshotId;

typedef struct {
    bool available;
    BoneType type;
} BoneResultBinding;

typedef struct {
    BoneObligationId id;
    BoneContractConditionId condition;
    BoneContractOwnerKind owner_kind;
    size_t owner;
    BoneContractClauseKind kind;
    /* The condition; BONE_AST_NONE for a `fails` line without `when`. */
    BoneExprId predicate;
    BoneType predicate_type;
    /* The error pattern of a `fails` line without `when`; else BONE_AST_NONE. */
    BonePatternId pattern;
    /* The error of a `fails` guard line, `<error> when <condition>`: the
       function fails with it on entry when the condition holds. BONE_AST_NONE
       for every other line. */
    BoneExprId error;
    /* The whole line. */
    BoneSpan span;
    BoneResultBinding result;
    BoneSnapshotId first_snapshot;
    size_t snapshot_count;
} BoneObligation;

typedef struct {
    BoneSnapshotId id;
    BoneObligationId obligation;
    BoneExprId old_expression;
    BoneExprId operand;
    BoneType type;
} BoneSnapshot;

typedef enum {
    BONE_LOOP_OBLIGATION_INVARIANT_ENTRY,
    BONE_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
    BONE_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
    BONE_LOOP_OBLIGATION_DECREASES_STRICT,
} BoneLoopObligationKind;

typedef struct {
    size_t id;
    BoneLoopObligationKind kind;
    BoneStatementId loop_statement;
    BoneDefId owner;
    BoneCapabilityMemberId owner_member;
    BoneTraitMethodId owner_trait_method;
    BoneExprId expression;
    BoneType expression_type;
    BoneSpan span;
} BoneLoopObligation;

typedef struct {
    BoneObligation *obligations;
    size_t obligation_count;
    BoneSnapshot *snapshots;
    size_t snapshot_count;
    size_t snapshot_capacity;
    /* Indexed by BoneExprId; BONE_AST_NONE means the expression is not old(...). */
    BoneSnapshotId *expression_snapshots;
    size_t expression_count;
    BoneLoopObligation *loop_obligations;
    size_t loop_obligation_count;
    size_t loop_obligation_capacity;
} BoneContractTable;

void bone_contract_table_init(BoneContractTable *table);
void bone_contract_table_free(BoneContractTable *table);

/*
 * Whether span lies in a predicate other than own (BONE_AST_NONE for none),
 * which is checked as a whole: a contract or refinement condition or the
 * error of a `fails` line, a match or recover guard, the body of a
 * quantifier, or a loop invariant or measure. The body of a lambda written
 * in a predicate is a function body, not part of the predicate.
 */
bool bone_contract_in_predicate(
    const BoneSyntaxTree *syntax,
    BoneSpan span,
    BoneExprId own
);

bool bone_contract_validate_guard(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    BoneExprId guard,
    BoneDiagnostics *diagnostics
);

bool bone_contract_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    BoneContractTable *contracts,
    BoneDiagnostics *diagnostics
);

#endif
