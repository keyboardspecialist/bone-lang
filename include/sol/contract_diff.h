#ifndef SOL_CONTRACT_DIFF_H
#define SOL_CONTRACT_DIFF_H

#include "sol/behavior.h"
#include "sol/compilation.h"
#include "sol/declaration_index.h"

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
 * - show_source: an added declaration is followed by its source, and a
 *   changed one whose implementation, documentation or comments changed by
 *   its changed lines;
 * - behavior, a comparison opened on the programs the two indexes were built
 *   from: when any declaration differs, every function both versions have
 *   with the same signature is run on generated inputs in both. A changed
 *   function gets a `behavior:` line, a function whose text is unchanged is
 *   reported, as `affected`, only when it was seen to behave differently, and
 *   the summary counts the functions that differ, are the same and could not
 *   be compared.
 */
typedef struct {
    bool show_source;
    SolBehavior *behavior;
} SolContractDiffOptions;

bool sol_contract_diff_render(
    SolText *out,
    const SolDeclarationIndex *old_index,
    const SolDeclarationIndex *new_index,
    const SolContractDiffOptions *options
);

/*
 * Appends the facet lines `sol diff` prints under a "changed" entry for one
 * declaration of old_index compared with one of new_index, without the entry
 * header, the behavior and source lines or the summary. Returns false only when memory runs out.
 */
bool sol_contract_diff_render_declaration(
    SolText *out,
    const SolDeclarationIndex *old_index,
    const SolIndexDeclaration *old_declaration,
    const SolDeclarationIndex *new_index,
    const SolIndexDeclaration *new_declaration
);

/* Renders the delta of two successfully compiled sessions to stream, with the
   source lines and the comparison of behavior that are asked for. */
bool sol_compilation_contract_diff_render(
    FILE *stream,
    const SolCompilationSession *old_session,
    const SolCompilationSession *new_session,
    bool show_source,
    bool compare_behavior
);

/*
 * Renders `sol show` for one target of a compiled session: a target header
 * line and the declaration's full normalized source. On an unknown or
 * ambiguous target, writes an error listing the candidates to errors.
 */
typedef enum {
    SOL_SHOW_PRINTED,
    SOL_SHOW_NOT_FOUND,
    SOL_SHOW_NO_MEMORY,
} SolShowOutcome;

SolShowOutcome sol_compilation_show_render(
    FILE *stream,
    FILE *errors,
    const SolCompilationSession *session,
    const char *target
);

#endif
