#include "host.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *bone_host_failure_message(const BoneHostFailure *failure, size_t *length) {
    const char *message;
    if (failure->length == 0) {
        message = "host operation failed";
    } else if (failure->bytes == NULL || memchr(failure->bytes, '\0', failure->length) != NULL) {
        message = "host operation returned invalid failure text";
    } else {
        *length = failure->length;
        return failure->bytes;
    }
    *length = strlen(message);
    return message;
}

static char empty_message[] = "";
static char exhausted_message[] = "out of memory while reporting a runtime error";

static void release_message(BoneRuntimeError *error) {
    if (error->message != empty_message && error->message != exhausted_message) {
        free(error->message);
    }
    error->message = empty_message;
}

void bone_run_outcome_init(BoneRunOutcome *outcome) {
    memset(outcome, 0, sizeof(*outcome));
    outcome->error.message = empty_message;
}

void bone_run_outcome_free(BoneRunOutcome *outcome) {
    release_message(&outcome->error);
    bone_run_outcome_init(outcome);
}

void bone_runtime_error_message(BoneRuntimeError *error, const char *format, ...) {
    release_message(error);
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char *message = length < 0 ? NULL : malloc((size_t)length + 1);
    if (message == NULL) {
        error->message = exhausted_message;
        return;
    }
    va_start(arguments, format);
    (void)vsnprintf(message, (size_t)length + 1, format, arguments);
    va_end(arguments);
    error->message = message;
}

void bone_test_explanation_free(BoneTestExplanation *explanation) {
    free(explanation->source);
    free(explanation->left);
    free(explanation->right);
    memset(explanation, 0, sizeof(*explanation));
}
