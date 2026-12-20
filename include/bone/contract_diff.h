#ifndef BONE_CONTRACT_DIFF_H
#define BONE_CONTRACT_DIFF_H

#include "bone/behavior.h"
#include "bone/boundary.h"
#include "bone/compilation.h"
#include "bone/declaration_index.h"

#include <stdbool.h>
#include <stdio.h>

/*
 * The contract delta between two checked packages. Top-level declarations
 * are matched by semantic identity and reported in module, then name, order
 * as added, removed or changed, with one line per facet that differs
 * (signature, effects, capability parameters, requires and ensures clauses,
 * type shape, attributes, visibility, implementation), followed by a summary.
 * Clauses are compared as sets of normalized texts and contract changes are
 * classified conservatively for callers. Returns false only when memory runs
 * out; out is then left unchanged apart from its failed flag.
 *
 * options may be NULL, which is the report with neither of these:
 * - source: BONE_DIFF_SOURCE_ALL follows an added declaration by its source,
 *   and a changed one whose implementation, documentation or comments changed
 *   by its changed lines. BONE_DIFF_SOURCE_WHERE_NEEDED leaves out the changed
 *   lines of a function's body when the body was seen to behave as the old
 *   one did without newly breaking a contract (showing its changed
 *   documentation alone), and leaves out the whole entry of such a function
 *   when it broke no contract and nothing else about it changed: the summary
 *   names it. Without behavior it is the same as BONE_DIFF_SOURCE_ALL.
 *   BONE_DIFF_SOURCE_NONE prints no source and leaves out the same entries;
 * - behavior, opened on the programs the two indexes were built from: when
 *   any declaration differs, a changed or added function is run in the new
 *   version on generated inputs with its contracts checked (`contract
 *   honored:` or `contract broken:`), and every function both versions have
 *   with the same signature is run in both on the same inputs. A changed
 *   function gets a `behavior:` line, a function whose text is unchanged is
 *   reported, as `affected`, only when it was seen to behave differently, and
 *   the summary counts both;
 * - newly_broken, with behavior: receives the paths of the functions that
 *   broke a contract on an input the old version did not break it on in the
 *   same way, separated by ", "; left empty when there are none.
 */
typedef enum {
    BONE_DIFF_SOURCE_NONE,
    BONE_DIFF_SOURCE_WHERE_NEEDED,
    BONE_DIFF_SOURCE_ALL,
} BoneContractDiffSource;

typedef struct {
    BoneContractDiffSource source;
    BoneBehavior *behavior;
    BoneText *newly_broken;
    /* What each declaration holds (bone/boundary.h), ordered by identity,
       for the holds facets; and the boundaries' entry and summary, from
       bone_boundary_compare. All may be empty. */
    const BoneHeldName *old_held;
    size_t old_held_count;
    const BoneHeldName *new_held;
    size_t new_held_count;
    const char *manifest_entry;
    const char *boundaries_summary;
} BoneContractDiffOptions;

bool bone_contract_diff_render(
    BoneText *out,
    const BoneDeclarationIndex *old_index,
    const BoneDeclarationIndex *new_index,
    const BoneContractDiffOptions *options
);

/*
 * Appends the facet lines `bone diff` prints under a "changed" entry for one
 * declaration of old_index compared with one of new_index, followed by a
 * `changed:` line naming what the entry header would put in parentheses
 * (body, documentation, comments), without the header, the contract check,
 * behavior and source lines or the summary. Returns false only when memory
 * runs out.
 */
bool bone_contract_diff_render_declaration(
    BoneText *out,
    const BoneDeclarationIndex *old_index,
    const BoneIndexDeclaration *old_declaration,
    const BoneDeclarationIndex *new_index,
    const BoneIndexDeclaration *new_declaration
);

/* Renders the delta of two successfully compiled sessions to stream, with the
   source lines and the comparison of behavior that are asked for; seed
   chooses the generated inputs, as for bone_behavior_open. */
bool bone_compilation_contract_diff_render(
    FILE *stream,
    const BoneCompilationSession *old_session,
    const BoneCompilationSession *new_session,
    BoneContractDiffSource source,
    bool compare_behavior,
    uint64_t seed
);

/*
 * Renders `bone show` for one target of a compiled session: a target header
 * line and the declaration's full normalized source. On an unknown or
 * ambiguous target, writes an error listing the candidates to errors.
 */
typedef enum {
    BONE_SHOW_PRINTED,
    BONE_SHOW_NOT_FOUND,
    BONE_SHOW_NO_MEMORY,
} BoneShowOutcome;

BoneShowOutcome bone_compilation_show_render(
    FILE *stream,
    FILE *errors,
    const BoneCompilationSession *session,
    const char *target
);

#endif
