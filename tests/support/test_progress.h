#ifndef SOL_TEST_PROGRESS_H
#define SOL_TEST_PROGRESS_H

/* Compatibility shim. The test sources were written against a progress-event
 * reporting layer that no longer exists. These definitions keep them compiling
 * unchanged: nothing is printed, and every argument is still evaluated exactly
 * once. New tests do not need this header. */
#include <stddef.h>

static inline void sol_test_progress_begin(const char *name) { (void)name; }
static inline void sol_test_progress_case(const char *name) { (void)name; }
static inline void sol_test_progress_case_end(void) {}
static inline void sol_test_progress_phase(const char *name, const char *unit,
    size_t total) { (void)name; (void)unit; (void)total; }
static inline void sol_test_progress_completed(size_t completed) { (void)completed; }
static inline void sol_test_progress_phase_end(void) {}
static inline void sol_test_progress_operation_begin(const char *name) { (void)name; }
static inline void sol_test_progress_operation_at(const char *group,
    const char *name) { (void)group; (void)name; }
static inline void sol_test_progress_operation_end(void) {}
static inline void sol_test_progress_fixture(const char *name) { (void)name; }
static inline void sol_test_progress_ordinal(const char *kind, size_t ordinal,
    size_t total) { (void)kind; (void)ordinal; (void)total; }
static inline void sol_test_progress_hook(const char *kind, size_t after) {
    (void)kind; (void)after;
}
static inline int sol_test_progress_finish(int status) { return status; }

/* Test files rename their original main to sol_test_body. */
#define SOL_TEST_ENTRY(name) \
    int main(void) { return sol_test_body(); }
#define SOL_TEST_ARGV_ENTRY(name) \
    int main(int argc, char **argv) { return sol_test_body(argc, argv); }

#define SOL_TEST_RUN(call) do { call; } while (0)

#endif
