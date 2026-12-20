#ifndef BONE_HOST_H
#define BONE_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * What the host and a module exchange: the values of host operations and of
 * the program arguments, how a call of an entry point or a test ended, and
 * the runtime error codes a module reports.
 */

/*
 * The runtime error codes, as a module reports them (compiler/wasm_emit.bone)
 * and as `bone.test-results` writes them; the specification names them
 * (`BONE-RUNTIME-...`). 2, 3, 12, 13 and 14 are retired.
 */
typedef enum {
    BONE_RUNTIME_OK = 0,
    BONE_RUNTIME_INVALID_REQUEST = 1,
    BONE_RUNTIME_TYPE_INVARIANT = 4,
    BONE_RUNTIME_UNBOUND_OPERATION = 5,
    BONE_RUNTIME_HOST_ERROR = 6,
    BONE_RUNTIME_INTEGER_OVERFLOW = 7,
    BONE_RUNTIME_DIVISION_BY_ZERO = 8,
    BONE_RUNTIME_STEP_LIMIT = 9,
    BONE_RUNTIME_CALL_DEPTH_LIMIT = 10,
    /* The memory limit. */
    BONE_RUNTIME_VALUE_LIMIT = 11,
    BONE_RUNTIME_PANIC = 15,
    BONE_RUNTIME_REACHED_UNREACHABLE = 16,
    BONE_RUNTIME_REQUIRE_FALLBACK_RETURNED = 17,
    BONE_RUNTIME_REQUIRE_VIOLATION = 18,
    BONE_RUNTIME_ENSURE_VIOLATION = 19,
    BONE_RUNTIME_REFINEMENT_VIOLATION = 20,
    BONE_RUNTIME_INTERNAL_INVARIANT = 21,
    BONE_RUNTIME_FAILS_VIOLATION = 22,
    BONE_RUNTIME_UNHANDLED_FAILURE = 23,
    BONE_RUNTIME_INDEX_OUT_OF_RANGE = 24,
    BONE_RUNTIME_KEY_NOT_FOUND = 25,
    BONE_RUNTIME_LOOP_INVARIANT_VIOLATION = 26,
    BONE_RUNTIME_LOOP_MEASURE_VIOLATION = 27,
    BONE_RUNTIME_BYTE_OUT_OF_RANGE = 28,
} BoneRuntimeCode;

typedef enum {
    BONE_HOST_VALUE_INVALID,
    BONE_HOST_VALUE_INT64,
    BONE_HOST_VALUE_BOOL,
    BONE_HOST_VALUE_TEXT,
    BONE_HOST_VALUE_UNIT,
    BONE_HOST_VALUE_OPTION,
    /* The prelude's Bytes, in as.text. */
    BONE_HOST_VALUE_BYTES,
    /* as.aggregate.items: a tuple's elements, a record's fields in
       declaration order, a list's items. */
    BONE_HOST_VALUE_TUPLE,
    BONE_HOST_VALUE_RECORD,
    BONE_HOST_VALUE_LIST,
    /* A value of an enum other than Option: as.aggregate.variant is the
       variant's position in the declaration, from 0, and items its payload. */
    BONE_HOST_VALUE_ENUM,
    /* A program argument only: a map's entries, each key followed by its
       value, so as.aggregate.count is twice the number of entries. */
    BONE_HOST_VALUE_MAP,
    /* A program argument only: a value of a distinct or refined type, its
       representation the one item. */
    BONE_HOST_VALUE_DISTINCT,
    /* A result only: a capability the host mints, which derives from the
       operation's receiver; as.capability.handle is the host's choice, not 0
       and not the handle of any other capability of the same entry call. */
    BONE_HOST_VALUE_CAPABILITY,
    /* A result only: the operation fails with as.failed.error, of the type of
       the as.failed.index-th `fails<E>` of its row, counted from 1. */
    BONE_HOST_VALUE_FAILED,
} BoneHostValueKind;

typedef struct BoneHostValue BoneHostValue;

/* A value as the host sees it: a view whose storage someone else owns. */
struct BoneHostValue {
    BoneHostValueKind kind;
    union {
        int64_t integer;
        bool boolean;
        struct {
            const char *bytes;
            size_t length;
        } text;
        /* The payload of `Option.some`, or NULL for `Option.none`. */
        struct {
            const BoneHostValue *value;
        } option;
        struct {
            size_t variant;
            const BoneHostValue *items;
            size_t count;
        } aggregate;
        struct {
            uint64_t handle;
        } capability;
        struct {
            size_t index;
            const BoneHostValue *error;
        } failed;
    } as;
};

/* Why a host operation failed: text the host owns until the call returns,
   or nothing (length 0) for a default message. NUL is not allowed. */
typedef struct {
    const char *bytes;
    size_t length;
} BoneHostFailure;

/*
 * A host operation. receiver is the handle of the capability it is called
 * on: an entry point's root has its parameter position plus 1, a minted
 * capability the handle the host gave it. The arguments are borrowed for the
 * call; the result may point into them, or at storage the host keeps until
 * the run ends. False when the operation fails, with failure saying why.
 */
typedef bool (*BoneHostOperation)(
    void *context,
    uint64_t receiver,
    const BoneHostValue *arguments,
    size_t argument_count,
    BoneHostValue *result,
    BoneHostFailure *failure
);

/* The message of a failed host operation: the host's text, or a fixed one
   when it gave none or one holding NUL. Not NUL-terminated; *length is set. */
const char *bone_host_failure_message(const BoneHostFailure *failure, size_t *length);

typedef enum {
    BONE_ARGUMENTS_BOUND,
    /* The arguments do not fit the data parameters; the error says why. */
    BONE_ARGUMENTS_REJECTED,
    BONE_ARGUMENTS_EXHAUSTED,
} BoneArgumentsOutcome;

#define BONE_RUNTIME_FILE_CAPACITY 512

/* A runtime error, where it happened, and its message. */
typedef struct {
    BoneRuntimeCode code;
    /* Truncated source path; empty when there is none. */
    char file[BONE_RUNTIME_FILE_CAPACITY];
    size_t file_offset;
    /* One-based; 0 when unknown. */
    size_t line;
    size_t column;
    /* Owned and never NULL once initialized. */
    char *message;
} BoneRuntimeError;

/* How a call of an entry point or of a test ended. */
typedef struct {
    bool returned;
    /* What it returned: an Int64, a Bool as 0 or 1, () as 0. */
    int64_t value;
    /* When it did not return. */
    BoneRuntimeError error;
} BoneRunOutcome;

void bone_run_outcome_init(BoneRunOutcome *outcome);
void bone_run_outcome_free(BoneRunOutcome *outcome);
/* Replaces the error's message with the formatted text; when memory runs out
   the message says so. */
__attribute__((format(printf, 2, 3)))
void bone_runtime_error_message(BoneRuntimeError *error, const char *format, ...);

/*
 * Why a test is false, as the module of tests explains it: the first
 * conjunct of its final expression that is false, where it is, its source,
 * and for a comparison the operator and the operands as diagnostics write
 * values.
 */
typedef struct {
    bool found;
    size_t file_offset;
    size_t line;
    size_t column;
    char *source;
    /* NULL unless the conjunct is a comparison. */
    const char *operator_text;
    char *left;
    char *right;
} BoneTestExplanation;

void bone_test_explanation_free(BoneTestExplanation *explanation);

#endif
