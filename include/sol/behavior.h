#ifndef SOL_BEHAVIOR_H
#define SOL_BEHAVIOR_H

#include "sol/compilation.h"
#include "sol/hir.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * Compares what one function does in two versions of a program by running
 * both on the same generated inputs.
 *
 * Inputs are generated from the parameter types of the old version. Integers
 * and texts are drawn from small values, from the literals of the function
 * and of both programs, so that the boundaries the code tests are likely to
 * be hit, and from the values the input already holds, so that its parts are
 * related. A record, an enum or a distinct value is built field by field,
 * repeats one the input already holds, or is returned by a function of the
 * old program called with generated arguments. An input the old version's
 * `requires` refuses is discarded. Each remaining
 * input is given to both versions and what they do is compared: the value
 * returned and what every `inout` parameter holds at the end, the error a
 * call fails with, or the defect that stops it.
 *
 * The same generator state is used on every run, so a comparison is
 * repeatable. "Same" means that no generated input told the versions apart,
 * not that they are equivalent.
 */
typedef struct SolBehavior SolBehavior;

typedef enum {
    SOL_BEHAVIOR_NOT_COMPARED,
    SOL_BEHAVIOR_SAME,
    SOL_BEHAVIOR_DIFFERS,
} SolBehaviorVerdict;

typedef struct {
    SolBehaviorVerdict verdict;
    /* Inputs both versions were run on, and on how many they differed. */
    size_t inputs;
    size_t differing;
    /* On how many of the inputs the old version returned, as opposed to
       failing or stopping on a defect. */
    size_t returned;
    bool takes_arguments;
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

#endif
