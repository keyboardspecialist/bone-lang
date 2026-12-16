#include "bone/contract_evidence.h"

#include "bone/behavior.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    BoneBehavior *behavior;
    BoneContractEvidence *evidence;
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

static const char *note(void *context, const BoneIndexDeclaration *declaration,
    bool has_clauses) {
    Noter *noter = context;
    if (noter->failed || !has_clauses || declaration->kind != BONE_ITEM_FUNCTION) return NULL;
    BoneContractEvidence *evidence = noter->evidence;
    ++evidence->functions;
    BoneBehaviorCheck check = {0};
    if (!declaration->has_id) {
        snprintf(check.reason, sizeof(check.reason), "it has no identity");
    } else if (!bone_behavior_check(noter->behavior, NULL, declaration->id, &check)) {
        noter->failed = true;
        return NULL;
    }
    char *line = noter->line;
    size_t capacity = sizeof(noter->line);
    char inputs[96];
    int length = 0;
    if (check.verdict == BONE_BEHAVIOR_NOT_CHECKED) {
        ++evidence->not_run;
        length = snprintf(line, capacity, "evidence: runtime-checked; not run (%s)", check.reason);
    } else {
        if (check.from_tests == 0) ++evidence->untested;
        if (!check.takes_arguments) {
            snprintf(inputs, sizeof(inputs), "when run (it takes no arguments)");
        } else {
            inputs_phrase(inputs, sizeof(inputs), check.inputs, check.from_tests);
        }
        if (check.verdict == BONE_BEHAVIOR_BROKEN) {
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
    bone_behavior_check_free(&check);
    /* One line: an input or outcome printed over several is joined. */
    for (char *cursor = line; *cursor != '\0'; ++cursor) {
        if (*cursor == '\n') *cursor = ' ';
    }
    return line;
}

bool bone_contract_evidence_render(const BoneCompilationSession *session,
    BoneContractViewOptions options, uint64_t seed, BoneContractView *view,
    BoneContractEvidence *evidence) {
    if (evidence == NULL) return false;
    memset(evidence, 0, sizeof(*evidence));
    const BoneValidatedIr *program = bone_compilation_program(session);
    if (program == NULL) return false;
    Noter noter = {.behavior = bone_behavior_open(program, program, seed), .evidence = evidence};
    if (noter.behavior == NULL) return false;
    options.note = note;
    options.context = &noter;
    bool rendered = bone_compilation_contract_view_render(session, &options, view);
    bone_behavior_close(noter.behavior);
    if (noter.failed) {
        bone_contract_view_free(view);
        return false;
    }
    return rendered;
}
