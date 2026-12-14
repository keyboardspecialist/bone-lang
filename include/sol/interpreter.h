#ifndef SOL_INTERPRETER_H
#define SOL_INTERPRETER_H

#include "sol/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SOL_INTERPRETER_VALUE_INVALID,
    SOL_INTERPRETER_VALUE_INT64,
    SOL_INTERPRETER_VALUE_BOOL,
    SOL_INTERPRETER_VALUE_TEXT,
    SOL_INTERPRETER_VALUE_UNIT,
    SOL_INTERPRETER_VALUE_TUPLE,
    SOL_INTERPRETER_VALUE_RECORD,
    SOL_INTERPRETER_VALUE_ENUM,
    SOL_INTERPRETER_VALUE_DISTINCT,
    SOL_INTERPRETER_VALUE_CAPABILITY,
    SOL_INTERPRETER_VALUE_FUNCTION,
    SOL_INTERPRETER_VALUE_BOUND_OPERATION,
    SOL_INTERPRETER_VALUE_LIST,
    SOL_INTERPRETER_VALUE_MAP,
} SolInterpreterValueKind;

typedef struct SolInterpreterValue SolInterpreterValue;

typedef struct {
    char *bytes;
    size_t length;
    /* Bytes allocated, when the text was given room to grow where it is;
       0 when the allocation holds exactly the text and its terminator. */
    size_t capacity;
} SolInterpreterText;

typedef struct {
    SolIrDefinitionId definition;
    SolIrVariantId variant;
    SolInterpreterValue *fields;
    size_t field_count;
} SolInterpreterAggregate;

typedef struct {
    SolIrDefinitionId definition;
    SolInterpreterValue *value;
} SolInterpreterDistinct;

typedef struct {
    SolIrDefinitionId definition;
    void *root;
    SolInterpreterValue *source;
} SolInterpreterCapability;

typedef struct {
    SolIrCallableId callable;
    SolInterpreterValue *receiver;
} SolInterpreterCallableValue;

/*
 * The storage of a list or a map. Unlike every other value it is shared:
 * cloning a list or map value adds a reference instead of copying, and
 * freeing one drops it. The interpreter writes into a storage only while it
 * holds the one reference to it, and copies it first otherwise, so sharing
 * is never observable. A list holds `count` items; a map holds `count`
 * entries as 2 * count items, each key before its value, in insertion order.
 */
typedef struct SolInterpreterCollection {
    size_t references;
    size_t count;
    /* Items the allocation has room for. */
    size_t capacity;
    SolInterpreterValue *items;
} SolInterpreterCollection;

struct SolInterpreterValue {
    SolInterpreterValueKind kind;
    union {
        int64_t integer;
        bool boolean;
        SolInterpreterText text;
        SolInterpreterAggregate aggregate;
        SolInterpreterDistinct distinct;
        SolInterpreterCapability capability;
        SolInterpreterCallableValue callable;
        /* Never NULL for SOL_INTERPRETER_VALUE_LIST and _MAP. */
        SolInterpreterCollection *collection;
    } as;
};

typedef struct {
    size_t steps;
    size_t call_depth;
    size_t value_nodes;
    size_t text_bytes;
    size_t host_calls;
} SolInterpreterLimits;

typedef enum {
    /* The numbers are part of `sol.test-results` and of the built-module
       interface (docs/wasm-backend.md); 3 is retired. */
    SOL_INTERPRETER_OK = 0,
    SOL_INTERPRETER_INVALID_REQUEST = 1,
    SOL_INTERPRETER_INVALID_IR = 2,
    SOL_INTERPRETER_TYPE_INVARIANT = 4,
    SOL_INTERPRETER_UNBOUND_OPERATION = 5,
    SOL_INTERPRETER_HOST_ERROR = 6,
    SOL_INTERPRETER_INTEGER_OVERFLOW = 7,
    SOL_INTERPRETER_DIVISION_BY_ZERO = 8,
    SOL_INTERPRETER_STEP_LIMIT = 9,
    SOL_INTERPRETER_CALL_DEPTH_LIMIT = 10,
    SOL_INTERPRETER_VALUE_LIMIT = 11,
    SOL_INTERPRETER_TEXT_LIMIT = 12,
    SOL_INTERPRETER_HOST_CALL_LIMIT = 13,
    SOL_INTERPRETER_NO_MATCH = 14,
    SOL_INTERPRETER_PANIC = 15,
    SOL_INTERPRETER_REACHED_UNREACHABLE = 16,
    SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED = 17,
    SOL_INTERPRETER_REQUIRE_VIOLATION = 18,
    SOL_INTERPRETER_ENSURE_VIOLATION = 19,
    SOL_INTERPRETER_REFINEMENT_VIOLATION = 20,
    SOL_INTERPRETER_INTERNAL_INVARIANT = 21,
    /* A `fails` clause did not hold: the body of the function failed with
       an error that no line of the clause allows. */
    SOL_INTERPRETER_FAILS_VIOLATION = 22,
    /* A failure (`fail`) reached the entry point without being recovered. */
    SOL_INTERPRETER_UNHANDLED_FAILURE = 23,
    /* `list[index]` with an index outside 0 .. length - 1. */
    SOL_INTERPRETER_INDEX_OUT_OF_RANGE = 24,
    /* `map[key]` read for a key the map has no entry for. */
    SOL_INTERPRETER_KEY_NOT_FOUND = 25,
    /* A loop's `invariant` did not hold at the head of the loop. */
    SOL_INTERPRETER_LOOP_INVARIANT_VIOLATION = 26,
    /* A loop's `decreases` measure was negative, or no smaller than when
       the body last began. */
    SOL_INTERPRETER_LOOP_MEASURE_VIOLATION = 27,
} SolInterpreterCode;

#define SOL_INTERPRETER_DIAGNOSTIC_FILE_CAPACITY 512

typedef struct {
    SolInterpreterCode code;
    SolSpan span;
    /* Owned, truncated source path. Empty when no source path is available. */
    char file[SOL_INTERPRETER_DIAGNOSTIC_FILE_CAPACITY];
    size_t file_offset;
    /* The failure's message, whole. Never NULL after sol_interpreter_result_init:
       empty until a failure is recorded. Owned by the result; set it with
       sol_interpreter_diagnostic_message. */
    const char *message;
    /* One-based position of file_offset in that file; zero when the owning IR
       carries no source text. */
    size_t line;
    size_t column;
    /* How many calls were in progress when the failure was recorded: 1 for
       the entry call itself, so that a `requires` clause of the entry that
       the arguments do not satisfy has code SOL_INTERPRETER_REQUIRE_VIOLATION
       and call_depth 1. */
    size_t call_depth;
} SolInterpreterDiagnostic;

typedef struct {
    const SolIrDispatchEvidence *items;
    size_t count;
} SolInterpreterEvidence;

typedef struct SolInterpreterHostFailure {
    /* Host-owned text that stays valid until the enclosing interpretation call
       returns. length is authoritative; NUL is forbidden. */
    const char *bytes;
    size_t length;
} SolInterpreterHostFailure;

/*
 * Raw trusted-interpreter callback. sol_validated_ir_interpret rejects requests
 * containing this callback because a validated handle never exposes its IR.
 * A safe application host profile is deferred to E3.
 *
 * The callback writes a borrowed value view to result. Its storage remains
 * host-owned, may alias callback inputs, and must remain valid until the
 * enclosing interpretation call returns. The interpreter validates and
 * deep-clones it synchronously after the callback. On failure, the callback may
 * point failure at its message, which the interpreter copies whole; length zero
 * selects the default failure message.
 */
typedef bool (*SolInterpreterHostOperation)(
    void *context,
    const SolIr *ir,
    SolIrCallableId operation,
    void *root,
    const SolInterpreterValue *private_source,
    const SolInterpreterValue *arguments,
    size_t argument_count,
    SolInterpreterValue *result,
    SolInterpreterHostFailure *failure
);

/* Raw trusted-interpreter authorization hook with the same IR exposure. */
typedef bool (*SolInterpreterHostAllows)(
    void *context,
    const SolIr *ir,
    SolIrCallableId operation,
    void *root
);

/* Told of each call of a top-level function without type parameters that the
   run makes, once its `requires` holds, with the arguments it was given. The
   arguments are only valid during the call. */
typedef void (*SolInterpreterCallObserver)(
    void *context,
    SolIrCallableId callable,
    const SolInterpreterValue *arguments,
    size_t argument_count
);

typedef struct SolInterpreterRequest {
    const SolIr *ir;
    SolIrCallableId callable;
    SolIrDefinitionId definition;
    const SolInterpreterValue *arguments;
    size_t argument_count;
    /* Optional: argument_count initialized values. With it the entry may take
       `inout` parameters, and a call that returns stores what each of them
       holds at the end in the value of the same position, which the caller
       frees. Without it an entry with an `inout` parameter is rejected. */
    SolInterpreterValue *argument_writebacks;
    const SolIrTypeId *type_arguments;
    size_t type_argument_count;
    SolInterpreterEvidence evidence;
    SolInterpreterLimits limits;
    SolInterpreterHostOperation host_operation;
    SolInterpreterHostAllows host_allows;
    void *host_context;
    /* Required to select a TEST callable; forbidden for ordinary functions. */
    bool test_entry;
    /* Optional; see SolInterpreterCallObserver. */
    SolInterpreterCallObserver observe_call;
    void *observe_context;
    /* Optional C stack budget in bytes for the interpreter's own recursion,
       measured from the interpret call. Exceeding it reports
       SOL_INTERPRETER_CALL_DEPTH_LIMIT instead of overflowing the native stack.
       Zero disables the check; callers then keep limits.call_depth small enough
       for the calling thread's stack. */
    size_t stack_bytes;
} SolInterpreterRequest;

typedef struct SolInterpreterResult {
    /* What the entry returned; or, when the run ended with
       SOL_INTERPRETER_UNHANDLED_FAILURE, the error it failed with. */
    SolInterpreterValue value;
    SolInterpreterDiagnostic diagnostic;
    SolInterpreterLimits used;
} SolInterpreterResult;

void sol_interpreter_value_init(SolInterpreterValue *value);
void sol_interpreter_value_free(SolInterpreterValue *value);
bool sol_interpreter_value_clone(SolInterpreterValue *destination,
    const SolInterpreterValue *source);
bool sol_interpreter_value_int64(SolInterpreterValue *value, int64_t integer);
bool sol_interpreter_value_bool(SolInterpreterValue *value, bool boolean);
bool sol_interpreter_value_text(SolInterpreterValue *value,
    const char *bytes, size_t length);
bool sol_interpreter_value_unit(SolInterpreterValue *value);
/* A value of the prelude's Option in ir: `some(payload)`, or `none` for NULL. */
bool sol_interpreter_value_option(SolInterpreterValue *value, const SolIr *ir,
    const SolInterpreterValue *payload);
bool sol_interpreter_value_capability(SolInterpreterValue *value,
    SolIrDefinitionId definition, void *root,
    const SolInterpreterValue *private_source);
/*
 * A value as the diagnostics show it, close to how it is written in source
 * (see the unhandled-failure message): an owned NUL-terminated string the
 * caller frees, with its length in *length. NULL when memory runs out.
 */
char *sol_interpreter_value_render(const SolIr *ir, const SolInterpreterValue *value,
    size_t *length);
void sol_interpreter_result_init(SolInterpreterResult *result);
void sol_interpreter_result_free(SolInterpreterResult *result);
/*
 * Attributes a runtime failure at span in ir: sets the diagnostic's span and
 * its file, file offset, line and column (the latter two when ir carries its
 * source text). Leaves the code and message alone.
 */
void sol_interpreter_diagnostic_locate(const SolIr *ir, SolSpan span,
    SolInterpreterDiagnostic *diagnostic);
/*
 * Replaces the diagnostic's message with the formatted text, whole. When
 * memory runs out the message says so instead.
 */
__attribute__((format(printf, 2, 3)))
void sol_interpreter_diagnostic_message(SolInterpreterDiagnostic *diagnostic,
    const char *format, ...);
/*
 * The message a failed host operation is reported with: the host's failure
 * text, or fixed wording when it supplied none or an invalid one. The text is
 * not NUL-terminated when it is the host's; its length is stored in *length.
 */
const char *sol_interpreter_host_failure_message(
    const SolInterpreterHostFailure *failure, size_t *length);
bool sol_interpret(const SolInterpreterRequest *request, SolInterpreterResult *result);

#endif
