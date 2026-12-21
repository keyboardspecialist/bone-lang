#ifndef BONE_CONTRACT_DIFF_H
#define BONE_CONTRACT_DIFF_H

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
 * Functions are not run (specification, `bone diff`: not supported until
 * functions run as WebAssembly), so the summary says `behavior: unknown (not
 * analyzed)`.
 *
 * options may be NULL, which is the report without source lines. Its
 * source: BONE_DIFF_SOURCE_ALL and BONE_DIFF_SOURCE_WHERE_NEEDED follow an
 * added declaration by its source, and a changed one whose implementation,
 * documentation or comments changed by its changed lines;
 * BONE_DIFF_SOURCE_NONE prints no source.
 */
typedef enum {
    BONE_DIFF_SOURCE_NONE,
    BONE_DIFF_SOURCE_WHERE_NEEDED,
    BONE_DIFF_SOURCE_ALL,
} BoneContractDiffSource;

typedef struct {
    BoneContractDiffSource source;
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
 * (body, documentation, comments), without the header, the source lines or
 * the summary. Returns false only when memory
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
   source lines that are asked for. */
bool bone_compilation_contract_diff_render(
    FILE *stream,
    const BoneCompilationSession *old_session,
    const BoneCompilationSession *new_session,
    BoneContractDiffSource source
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
