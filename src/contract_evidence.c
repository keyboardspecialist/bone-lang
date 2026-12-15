#include "sol/contract_evidence.h"

#include "sol/behavior.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    SolBehavior *behavior;
    SolContractEvidence *evidence;
    bool failed;
    char line[512];
} Noter;

/* "on 13 test calls and 200 generated inputs" */
static void inputs_phrase(char *out, size_t capacity, size_t inputs, size_t from_tests) {
    size_t generated = inputs - from_tests;
    if (from_tests == 0) {
        snprintf(out, capacity, "on %zu generated input%s", generated, generated == 1 ? "" : "s");
    } else if (generated == 0) {
        snprintf(out, capacity, "on %zu test call%s", from_tests, from_tests == 1 ? "" : "s");
    } else {
        snprintf(out, capacity, "on %zu test call%s and %zu generated input%s", from_tests,
            from_tests == 1 ? "" : "s", generated, generated == 1 ? "" : "s");
    }
}

static const char *note(void *context, const SolIndexDeclaration *declaration,
    bool has_clauses) {
    Noter *noter = context;
    if (noter->failed || !has_clauses || declaration->kind != SOL_ITEM_FUNCTION) return NULL;
    SolContractEvidence *evidence = noter->evidence;
    ++evidence->functions;
    SolBehaviorCheck check = {0};
    if (!declaration->has_id) {
        snprintf(check.reason, sizeof(check.reason), "it has no identity");
    } else if (!sol_behavior_check(noter->behavior, NULL, declaration->id, &check)) {
        noter->failed = true;
        return NULL;
    }
    char *line = noter->line;
    size_t capacity = sizeof(noter->line);
    char inputs[96];
    int length = 0;
    if (check.verdict == SOL_BEHAVIOR_NOT_CHECKED) {
        ++evidence->not_run;
        length = snprintf(line, capacity, "evidence: runtime-checked; not run (%s)", check.reason);
    } else {
        if (check.from_tests == 0) ++evidence->untested;
        if (!check.takes_arguments) {
            snprintf(inputs, sizeof(inputs), "when run (it takes no arguments)");
        } else {
            inputs_phrase(inputs, sizeof(inputs), check.inputs, check.from_tests);
        }
        if (check.verdict == SOL_BEHAVIOR_BROKEN) {
            ++evidence->broken;
            length = check.takes_arguments
                ? snprintf(line, capacity, "evidence: runtime-checked; broken on %zu input%s, "
                    "tried %s", check.broken, check.broken == 1 ? "" : "s", inputs)
                : snprintf(line, capacity, "evidence: runtime-checked; broken %s", inputs);
        } else if (check.stopped != 0) {
            ++evidence->stopped;
            length = check.takes_arguments
                ? snprintf(line, capacity, "evidence: runtime-checked; stopped on a defect on "
                    "%zu input%s, tried %s", check.stopped, check.stopped == 1 ? "" : "s", inputs)
                : snprintf(line, capacity, "evidence: runtime-checked; stopped on a defect %s",
                    inputs);
        } else {
            ++evidence->held;
            if (!check.has_ensures) ++evidence->held_without_ensures;
            length = snprintf(line, capacity, "evidence: runtime-checked; held %s%s", inputs,
                check.has_ensures ? "" : " (it states no ensures)");
        }
        if (check.from_tests == 0 && check.takes_arguments && length > 0
            && (size_t)length < capacity) {
            length += snprintf(line + length, capacity - (size_t)length, "; no test calls it");
        }
        if (check.outcome != NULL && length > 0
            && (size_t)length < capacity) {
            if (check.input != NULL) {
                length += snprintf(line + length, capacity - (size_t)length, "; with %s",
                    check.input);
            }
            if ((size_t)length < capacity) {
                snprintf(line + length, capacity - (size_t)length, ": %s", check.outcome);
            }
        }
    }
    sol_behavior_check_free(&check);
    /* One line: an input or outcome printed over several is joined. */
    for (char *cursor = line; *cursor != '\0'; ++cursor) {
        if (*cursor == '\n') *cursor = ' ';
    }
    return line;
}

bool sol_contract_evidence_render(const SolCompilationSession *session, bool all,
    bool targets, uint64_t seed, SolContractView *view, SolContractEvidence *evidence) {
    if (evidence == NULL) return false;
    memset(evidence, 0, sizeof(*evidence));
    const SolValidatedIr *program = sol_compilation_program(session);
    if (program == NULL) return false;
    Noter noter = {.behavior = sol_behavior_open(program, program, seed), .evidence = evidence};
    if (noter.behavior == NULL) return false;
    bool rendered = sol_compilation_contract_view_render_noted(session, all, targets, note,
        &noter, view);
    sol_behavior_close(noter.behavior);
    if (noter.failed) {
        sol_contract_view_free(view);
        return false;
    }
    return rendered;
}
