#ifndef BONE_INTERPRETER_H
#define BONE_INTERPRETER_H

#include "bone/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BONE_INTERPRETER_VALUE_INVALID,
    BONE_INTERPRETER_VALUE_INT64,
    BONE_INTERPRETER_VALUE_BOOL,
    BONE_INTERPRETER_VALUE_TEXT,
    BONE_INTERPRETER_VALUE_UNIT,
    BONE_INTERPRETER_VALUE_TUPLE,
    BONE_INTERPRETER_VALUE_RECORD,
    BONE_INTERPRETER_VALUE_ENUM,
    BONE_INTERPRETER_VALUE_DISTINCT,
    BONE_INTERPRETER_VALUE_CAPABILITY,
    BONE_INTERPRETER_VALUE_FUNCTION,
    BONE_INTERPRETER_VALUE_BOUND_OPERATION,
    BONE_INTERPRETER_VALUE_LIST,
    BONE_INTERPRETER_VALUE_MAP,
    /* The prelude's Bytes: its bytes in `as.text`, held as a text's are. */
    BONE_INTERPRETER_VALUE_BYTES,
} BoneInterpreterValueKind;

typedef struct BoneInterpreterValue BoneInterpreterValue;

/*
 * Values are immutable and share what they are built from. A value's parts
 * (the bytes of a text, the fields of a record, tuple or enum value, the
 * value inside a distinct value, a capability's source, a bound operation's
 * receiver) live in a block that counts the values referring to it: cloning
 * a value adds a reference instead of copying, and freeing one drops it. The
 * interpreter writes into a block only while one value refers to it, and
 * copies it first otherwise, so sharing is never observable.
 *
 * A value that is freed with bone_interpreter_value_free must have been
 * built from such blocks: by the constructors below, with parts from
 * bone_interpreter_parts_new, or by the interpreter. A value the interpreter
 * is only given to read (an entry argument, a host operation's result) may
 * instead be a borrowed tree of any memory; the interpreter copies it.
 */

typedef struct {
    char *bytes;
    size_t length;
    /* Bytes the block has room for, when the text was given room to grow
       where it is; 0 when it holds exactly the text and its terminator. */
    size_t capacity;
} BoneInterpreterText;

typedef struct {
    BoneIrDefinitionId definition;
    BoneIrVariantId variant;
    BoneInterpreterValue *fields;
    size_t field_count;
} BoneInterpreterAggregate;

typedef struct {
    BoneIrDefinitionId definition;
    BoneInterpreterValue *value;
} BoneInterpreterDistinct;

typedef struct {
    BoneIrDefinitionId definition;
    void *root;
    BoneInterpreterValue *source;
    /* The host's handle for a capability the host supplied or minted (the
       result of a host operation that derives from its receiver); 0 for
       one the program built. */
    uint64_t handle;
} BoneInterpreterCapability;

/*
 * A function value, or a capability operation bound to its receiver. A
 * lambda's value holds, as its receiver, a tuple of what it captured, in the
 * order of the lambda's captures, followed in a generic function by the type
 * arguments and evidence the lambda was created with.
 */
typedef struct {
    BoneIrCallableId callable;
    BoneInterpreterValue *receiver;
} BoneInterpreterCallableValue;

/*
 * The storage of a list or a map, shared like the parts of other values (see
 * above) but with its count of references in the open, since a caller may
 * build one itself. A list holds `count` items; a map holds `count` entries
 * as 2 * count items, each key before its value, in insertion order.
 */
typedef struct BoneInterpreterCollection {
    size_t references;
    size_t count;
    /* Items the allocation has room for. */
    size_t capacity;
    BoneInterpreterValue *items;
    /* A map's hash index over its keys, which the interpreter builds on the
       first lookup and keeps up to date (see map_index in interpreter_data.c);
       one who builds a map leaves it NULL. `index_size` slots, a power of two,
       each 0 or one more than the position of an entry. */
    size_t *index;
    size_t index_size;
} BoneInterpreterCollection;

struct BoneInterpreterValue {
    BoneInterpreterValueKind kind;
    union {
        int64_t integer;
        bool boolean;
        BoneInterpreterText text;
        BoneInterpreterAggregate aggregate;
        BoneInterpreterDistinct distinct;
        BoneInterpreterCapability capability;
        BoneInterpreterCallableValue callable;
        /* Never NULL for BONE_INTERPRETER_VALUE_LIST and _MAP. */
        BoneInterpreterCollection *collection;
    } as;
};

typedef struct {
    size_t steps;
    size_t call_depth;
    size_t value_nodes;
    size_t text_bytes;
    size_t host_calls;
    /* The memory limit (`--max-memory`): what the value and text budgets
       count, a value as 8 bytes and a text or bytes byte as one, may not
       exceed it. 0 means none. Exceeding it is BONE_INTERPRETER_VALUE_LIMIT,
       "memory limit exceeded", reported at the entry. */
    size_t memory_bytes;
} BoneInterpreterLimits;

typedef enum {
    /* The numbers are part of `bone.test-results` and of the built-module
       interface (docs/wasm-backend.md); 2 and 3 are retired. */
    BONE_INTERPRETER_OK = 0,
    BONE_INTERPRETER_INVALID_REQUEST = 1,
    BONE_INTERPRETER_TYPE_INVARIANT = 4,
    BONE_INTERPRETER_UNBOUND_OPERATION = 5,
    BONE_INTERPRETER_HOST_ERROR = 6,
    BONE_INTERPRETER_INTEGER_OVERFLOW = 7,
    BONE_INTERPRETER_DIVISION_BY_ZERO = 8,
    BONE_INTERPRETER_STEP_LIMIT = 9,
    BONE_INTERPRETER_CALL_DEPTH_LIMIT = 10,
    BONE_INTERPRETER_VALUE_LIMIT = 11,
    BONE_INTERPRETER_TEXT_LIMIT = 12,
    BONE_INTERPRETER_HOST_CALL_LIMIT = 13,
    BONE_INTERPRETER_NO_MATCH = 14,
    BONE_INTERPRETER_PANIC = 15,
    BONE_INTERPRETER_REACHED_UNREACHABLE = 16,
    BONE_INTERPRETER_REQUIRE_FALLBACK_RETURNED = 17,
    BONE_INTERPRETER_REQUIRE_VIOLATION = 18,
    BONE_INTERPRETER_ENSURE_VIOLATION = 19,
    BONE_INTERPRETER_REFINEMENT_VIOLATION = 20,
    BONE_INTERPRETER_INTERNAL_INVARIANT = 21,
    /* A `fails` clause did not hold: the body of the function failed with
       an error that no line of the clause allows. */
    BONE_INTERPRETER_FAILS_VIOLATION = 22,
    /* A failure (`fail`) reached the entry point without being recovered. */
    BONE_INTERPRETER_UNHANDLED_FAILURE = 23,
    /* `list[index]` or `bytes[index]` with an index outside 0 .. length - 1. */
    BONE_INTERPRETER_INDEX_OUT_OF_RANGE = 24,
    /* `map[key]` read for a key the map has no entry for. */
    BONE_INTERPRETER_KEY_NOT_FOUND = 25,
    /* A loop's `invariant` did not hold at the head of the loop. */
    BONE_INTERPRETER_LOOP_INVARIANT_VIOLATION = 26,
    /* A loop's `decreases` measure was negative, or no smaller than when
       the body last began. */
    BONE_INTERPRETER_LOOP_MEASURE_VIOLATION = 27,
    /* An element of a bytes literal, or of `+= [...]` on bytes, outside 0 to 255. */
    BONE_INTERPRETER_BYTE_OUT_OF_RANGE = 28,
} BoneInterpreterCode;

#define BONE_INTERPRETER_DIAGNOSTIC_FILE_CAPACITY 512

typedef struct {
    BoneInterpreterCode code;
    BoneSpan span;
    /* Owned, truncated source path. Empty when no source path is available. */
    char file[BONE_INTERPRETER_DIAGNOSTIC_FILE_CAPACITY];
    size_t file_offset;
    /* The failure's message, whole. Never NULL after bone_interpreter_result_init:
       empty until a failure is recorded. Owned by the result; set it with
       bone_interpreter_diagnostic_message. */
    const char *message;
    /* One-based position of file_offset in that file; zero when the owning IR
       carries no source text. */
    size_t line;
    size_t column;
    /* How many calls were in progress when the failure was recorded: 1 for
       the entry call itself, so that a `requires` clause of the entry that
       the arguments do not satisfy has code BONE_INTERPRETER_REQUIRE_VIOLATION
       and call_depth 1. */
    size_t call_depth;
} BoneInterpreterDiagnostic;

typedef struct {
    const BoneIrDispatchEvidence *items;
    size_t count;
} BoneInterpreterEvidence;

typedef struct BoneInterpreterHostFailure {
    /* Host-owned text that stays valid until the enclosing interpretation call
       returns. length is authoritative; NUL is forbidden. */
    const char *bytes;
    size_t length;
    /* Set by a callback that returns true to raise its result as an error of
       the operation instead of returning it: the position, counted from 1,
       of the error's type among the `fails<E>` effects of the operation's
       row, in declaration order. 0 when the operation returned. */
    size_t error_index;
} BoneInterpreterHostFailure;

/*
 * Raw trusted-interpreter callback. bone_validated_ir_interpret rejects requests
 * containing this callback because a validated handle never exposes its IR.
 *
 * The callback writes a borrowed value view to result. Its storage remains
 * host-owned, may alias callback inputs, and must remain valid until the
 * enclosing interpretation call returns. The interpreter validates and
 * deep-clones it synchronously after the callback. A callback that returns
 * true with failure->error_index set raises result as that error (see
 * BoneInterpreterHostFailure). On failure (false), the callback may point
 * failure at its message, which the interpreter copies whole; length zero
 * selects the default failure message.
 */
typedef bool (*BoneInterpreterHostOperation)(
    void *context,
    const BoneIr *ir,
    BoneIrCallableId operation,
    const BoneInterpreterCapability *receiver,
    const BoneInterpreterValue *arguments,
    size_t argument_count,
    BoneInterpreterValue *result,
    BoneInterpreterHostFailure *failure
);

/* Raw trusted-interpreter authorization hook with the same IR exposure. */
typedef bool (*BoneInterpreterHostAllows)(
    void *context,
    const BoneIr *ir,
    BoneIrCallableId operation,
    const BoneInterpreterCapability *receiver
);

/* Told of each call of a top-level function without type parameters that the
   run makes, once its `requires` holds, with the arguments it was given. The
   arguments are only valid during the call. */
typedef void (*BoneInterpreterCallObserver)(
    void *context,
    BoneIrCallableId callable,
    const BoneInterpreterValue *arguments,
    size_t argument_count
);

/*
 * Why a test is false (`bone test`): the first conjunct of the test's final
 * expression that evaluated to false. The final expression is the body, or
 * a block's last expression, taken again while that is a block; its
 * conjuncts are itself, the operands of `&&` that are conjuncts, and, for a
 * test `value is pattern` that is one, what follows it.
 */
typedef struct {
    /* BONE_IR_NONE when no conjunct evaluated to false. */
    BoneIrExpressionId conjunct;
    /* Where the conjunct is, as for a diagnostic: span, file, file_offset,
       line and column; code and message are unused. */
    BoneInterpreterDiagnostic location;
    /* The conjunct's source text with each run of white space that spans
       lines written as one space; NULL when the IR carries no source. */
    char *source;
    /* For a comparison: its operator ("==", "<", ...) and its operands as
       diagnostics write values; NULL otherwise. */
    const char *operator_text;
    char *left;
    char *right;
} BoneInterpreterExplanation;

void bone_interpreter_explanation_free(BoneInterpreterExplanation *explanation);

typedef struct BoneInterpreterRequest {
    const BoneIr *ir;
    BoneIrCallableId callable;
    BoneIrDefinitionId definition;
    const BoneInterpreterValue *arguments;
    size_t argument_count;
    /* Optional: argument_count initialized values. With it the entry may take
       `inout` parameters, and a call that returns stores what each of them
       holds at the end in the value of the same position, which the caller
       frees. Without it an entry with an `inout` parameter is rejected. */
    BoneInterpreterValue *argument_writebacks;
    const BoneIrTypeId *type_arguments;
    size_t type_argument_count;
    BoneInterpreterEvidence evidence;
    BoneInterpreterLimits limits;
    BoneInterpreterHostOperation host_operation;
    BoneInterpreterHostAllows host_allows;
    void *host_context;
    /* Required to select a TEST callable; forbidden for ordinary functions. */
    bool test_entry;
    /* Optional with test_entry: filled in with why the test is false; the
       caller frees it with bone_interpreter_explanation_free. */
    BoneInterpreterExplanation *explain;
    /* Optional; see BoneInterpreterCallObserver. */
    BoneInterpreterCallObserver observe_call;
    void *observe_context;
    /* Optional C stack budget in bytes for the interpreter's own recursion,
       measured from the interpret call. Exceeding it reports
       BONE_INTERPRETER_CALL_DEPTH_LIMIT instead of overflowing the native stack.
       Zero disables the check; callers then keep limits.call_depth small enough
       for the calling thread's stack. */
    size_t stack_bytes;
} BoneInterpreterRequest;

typedef struct BoneInterpreterResult {
    /* What the entry returned; or, when the run ended with
       BONE_INTERPRETER_UNHANDLED_FAILURE, the error it failed with. */
    BoneInterpreterValue value;
    BoneInterpreterDiagnostic diagnostic;
    BoneInterpreterLimits used;
} BoneInterpreterResult;

void bone_interpreter_value_init(BoneInterpreterValue *value);
void bone_interpreter_value_free(BoneInterpreterValue *value);
/* Shares source, which must be built from shared blocks: destination refers
   to the same parts. False only when a reference count would overflow. */
bool bone_interpreter_value_clone(BoneInterpreterValue *destination,
    const BoneInterpreterValue *source);
/* A block for `count` parts of a value, initialized and referred to once;
   NULL when memory runs out or count is 0. */
BoneInterpreterValue *bone_interpreter_parts_new(size_t count);
/* Makes the value the only one referring to its own parts (not to theirs),
   copying them when they are shared, so that they can be changed in place.
   False when memory runs out. */
bool bone_interpreter_value_own(BoneInterpreterValue *value);
bool bone_interpreter_value_int64(BoneInterpreterValue *value, int64_t integer);
bool bone_interpreter_value_bool(BoneInterpreterValue *value, bool boolean);
bool bone_interpreter_value_text(BoneInterpreterValue *value,
    const char *bytes, size_t length);
bool bone_interpreter_value_unit(BoneInterpreterValue *value);
/* A value of the prelude's Option in ir: `some(payload)`, or `none` for NULL. */
bool bone_interpreter_value_option(BoneInterpreterValue *value, const BoneIr *ir,
    const BoneInterpreterValue *payload);
bool bone_interpreter_value_capability(BoneInterpreterValue *value,
    BoneIrDefinitionId definition, void *root,
    const BoneInterpreterValue *private_source);
/*
 * A value as the diagnostics show it, close to how it is written in source
 * (see the unhandled-failure message): an owned NUL-terminated string the
 * caller frees, with its length in *length. NULL when memory runs out.
 */
char *bone_interpreter_value_render(const BoneIr *ir, const BoneInterpreterValue *value,
    size_t *length);
void bone_interpreter_result_init(BoneInterpreterResult *result);
void bone_interpreter_result_free(BoneInterpreterResult *result);
/*
 * Attributes a runtime failure at span in ir: sets the diagnostic's span and
 * its file, file offset, line and column (the latter two when ir carries its
 * source text). Leaves the code and message alone.
 */
void bone_interpreter_diagnostic_locate(const BoneIr *ir, BoneSpan span,
    BoneInterpreterDiagnostic *diagnostic);
/*
 * Replaces the diagnostic's message with the formatted text, whole. When
 * memory runs out the message says so instead.
 */
__attribute__((format(printf, 2, 3)))
void bone_interpreter_diagnostic_message(BoneInterpreterDiagnostic *diagnostic,
    const char *format, ...);
/*
 * The message a failed host operation is reported with: the host's failure
 * text, or fixed wording when it supplied none or an invalid one. The text is
 * not NUL-terminated when it is the host's; its length is stored in *length.
 */
const char *bone_interpreter_host_failure_message(
    const BoneInterpreterHostFailure *failure, size_t *length);
bool bone_interpret(const BoneInterpreterRequest *request, BoneInterpreterResult *result);

#endif
