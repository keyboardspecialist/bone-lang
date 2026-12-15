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
 * - source: SOL_DIFF_SOURCE_ALL follows an added declaration by its source,
 *   and a changed one whose implementation, documentation or comments changed
 *   by its changed lines. SOL_DIFF_SOURCE_WHERE_NEEDED leaves out the changed
 *   lines of a function when all that the facet lines do not spell out is its
 *   body, and the body was seen to honor its contract and to behave as the
 *   old one did; without behavior it is the same as SOL_DIFF_SOURCE_ALL;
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
    SOL_DIFF_SOURCE_NONE,
    SOL_DIFF_SOURCE_WHERE_NEEDED,
    SOL_DIFF_SOURCE_ALL,
} SolContractDiffSource;

typedef struct {
    SolContractDiffSource source;
    SolBehavior *behavior;
    SolText *newly_broken;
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
 * header, the contract check, behavior and source lines or the summary. Returns false only when memory runs out.
 */
bool sol_contract_diff_render_declaration(
    SolText *out,
    const SolDeclarationIndex *old_index,
    const SolIndexDeclaration *old_declaration,
    const SolDeclarationIndex *new_index,
    const SolIndexDeclaration *new_declaration
);

/* Renders the delta of two successfully compiled sessions to stream, with the
   source lines and the comparison of behavior that are asked for; seed
   chooses the generated inputs, as for sol_behavior_open. */
bool sol_compilation_contract_diff_render(
    FILE *stream,
    const SolCompilationSession *old_session,
    const SolCompilationSession *new_session,
    SolContractDiffSource source,
    bool compare_behavior,
    uint64_t seed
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
