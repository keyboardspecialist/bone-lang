#ifndef SOL_BEHAVIOR_H
#define SOL_BEHAVIOR_H

#include "sol/compilation.h"
#include "sol/hir.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * Evidence about a change that comes from running it: whether a function of
 * the new version of a program honors its contract (sol_behavior_check), and
 * whether it does what the old version did (sol_behavior_compare), on the
 * calls the program's tests make and on generated inputs.
 *
 * The tests of both programs are run once and the arguments of the calls
 * they make to top-level functions are kept, as inputs and, by type, as
 * values for the generator: of a type with an invariant they are often the
 * only well-formed values there are. An input is run and counted once.
 *
 * Inputs are generated from the parameter types: of the new version for the
 * check, of the old version for the comparison. Integers and texts are drawn
 * from small values, from the literals of the function and of both programs,
 * so that the boundaries the code tests are likely to be hit, and from the
 * values the input already holds, so that its parts are related. A record,
 * an enum or a distinct value is built field by field, repeats one the input
 * already holds, is one the tests built, or is returned by a function of the
 * same program called with generated arguments. An input the function's `requires` refuses is
 * discarded.
 *
 * What a call does is the value returned and what every `inout` parameter
 * holds at the end, the error the call fails with, or what stops it: a
 * contract that is checked as the program runs, or a defect no contract
 * describes.
 *
 * The same generator state is used on every run, so a result is repeatable.
 * "Honored" and "same" mean that no input tried showed otherwise, not that
 * none can.
 */
typedef struct SolBehavior SolBehavior;

typedef enum {
    SOL_BEHAVIOR_NOT_COMPARED,
    SOL_BEHAVIOR_SAME,
    SOL_BEHAVIOR_DIFFERS,
} SolBehaviorVerdict;

typedef struct {
    SolBehaviorVerdict verdict;
    /* Inputs both versions were run on, how many of them are calls the old
       version's tests make rather than generated, and on how many the
       versions differed. */
    size_t inputs;
    size_t from_tests;
    size_t differing;
    /* On how many of the inputs the old version returned, as opposed to
       failing or stopping on a defect. */
    size_t returned;
    bool takes_arguments;
    /* What the new version did on the differing inputs: on how many it
       stopped on a contract that is checked as it runs, on how many it
       refused the input (its `requires`, or a refined type the input no
       longer satisfies), and on how many it stopped on a defect no contract
       describes. On the rest it returned or failed as its contract allows,
       so the contract does not tell the two versions apart there. */
    size_t breaking;
    size_t refused;
    size_t stopped;
    /* SOL_BEHAVIOR_NOT_COMPARED: why. */
    char reason[96];
    /* SOL_BEHAVIOR_DIFFERS: an input that told the versions apart and what
       each did with it: the shortest one on which both returned, when there
       is one. Owned; long texts are cut. input is NULL for a function
       without parameters. */
    char *input;
    char *was;
    char *now;
} SolBehaviorResult;

/* NULL when either program is NULL or memory runs out. */
SolBehavior *sol_behavior_open(const SolValidatedIr *old_program,
    const SolValidatedIr *new_program);
void sol_behavior_close(SolBehavior *behavior);

/*
 * Compares the top-level function with identity old_function in the old
 * program with new_function in the new one. False only when memory runs out.
 */
bool sol_behavior_compare(SolBehavior *behavior, SolSemanticId old_function,
    SolSemanticId new_function, SolBehaviorResult *result);
void sol_behavior_result_free(SolBehaviorResult *result);

typedef enum {
    SOL_BEHAVIOR_NOT_CHECKED,
    SOL_BEHAVIOR_HONORED,
    SOL_BEHAVIOR_BROKEN,
} SolBehaviorCheckVerdict;

typedef struct {
    SolBehaviorCheckVerdict verdict;
    /* Inputs the function's `requires` admits that it was run on; how many
       of them are calls the new version's tests make rather than generated;
       on how many of them it stopped on a contract that is checked as the
       program runs (its `ensures` or `fails` clause, a refinement, the
       `requires` of something it calls); and on how many it stopped on a
       defect no contract describes, such as an overflow. */
    size_t inputs;
    size_t from_tests;
    size_t broken;
    size_t stopped;
    /* Whether an old version was there to run on the inputs the new one
       stopped on, and on how many of them it stopped in the same way: those
       are not the change's doing. */
    bool compared;
    size_t broken_before;
    size_t stopped_before;
    bool takes_arguments;
    /* Whether it states an `ensures`: without one, "honored" says only that
       it did not stop. */
    bool has_ensures;
    /* SOL_BEHAVIOR_NOT_CHECKED: why. */
    char reason[96];
    /* An input on which it broke a contract, or else one on which it stopped
       on a defect, and what happened; one on which the old version did not do
       the same, when there is one. Owned; NULL when there is none. input is
       also NULL for a function without parameters. */
    char *input;
    char *outcome;
} SolBehaviorCheck;

/*
 * Runs the top-level function with this identity in the new program on
 * inputs generated from its parameter types that its `requires` admits, with
 * every contract checked as it runs. "Honored" means that no generated input
 * broke a contract, not that none can. old_function is the identity of the
 * function in the old program, or NULL when it has none to be compared with.
 * False only when memory runs out.
 */
bool sol_behavior_check(SolBehavior *behavior, const SolSemanticId *old_function,
    SolSemanticId function, SolBehaviorCheck *check);
void sol_behavior_check_free(SolBehaviorCheck *check);

#endif
