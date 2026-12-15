#ifndef SOL_CONTRACT_EVIDENCE_H
#define SOL_CONTRACT_EVIDENCE_H

#include "sol/compilation.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The contract view with the evidence for each function that states a
 * contract: a `// evidence:` line above it. Every clause the compiler accepts
 * is checked at run time, so each line starts `runtime-checked`. It then says
 * what running the function showed: it is run, with every contract checked,
 * on the calls the package's tests make to it and on inputs generated from
 * its parameter types that its `requires` admits (see sol/behavior.h), and
 * the line says whether its contract held on all of them, how many came from
 * the tests, and an input on which it did not hold. "Held" means that no
 * input tried showed otherwise, not that none can.
 */
typedef struct {
    /* Functions with an evidence line. */
    size_t functions;
    /* Of those: whose contract held, and of them how many state no `ensures`;
       which broke a contract on some input; which stopped on a defect no
       contract describes on some input (and broke none); which could not be
       run; and which no test calls. */
    size_t held;
    size_t held_without_ensures;
    size_t broken;
    size_t stopped;
    size_t not_run;
    size_t untested;
} SolContractEvidence;

/* False when memory runs out or the session holds no compiled program. seed
   chooses the generated inputs, as for sol_behavior_open. */
bool sol_contract_evidence_render(const SolCompilationSession *session, bool all,
    bool targets, uint64_t seed, SolContractView *view, SolContractEvidence *evidence);

#endif
