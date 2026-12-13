#ifndef SOL_NATIVE_TEST_PROGRESS_H
#define SOL_NATIVE_TEST_PROGRESS_H

/* Compatibility shim: see test_progress.h. This header used to macro-wrap
 * compiler APIs; it now only provides what the including tests still rely on:
 * the test-hook declarations and two transitive includes. */
#ifndef SOL_MIR_PLAN_TEST_HOOKS
#define SOL_MIR_PLAN_TEST_HOOKS 1
#endif
#include "test_progress.h"
#include "sol/mir_runtime_lowered_program.h"
#include "sol/package.h"

#endif
