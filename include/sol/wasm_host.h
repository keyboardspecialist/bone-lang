#ifndef SOL_WASM_HOST_H
#define SOL_WASM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Runs a module produced by sol_wasm_emit in Wasmtime: instantiates it with
 * the given host functions, calls one exported entry, and reports the value
 * it returned or the Sol failure it published before trapping (see
 * "Failures" in docs/wasm-backend.md). Values cross this interface in the
 * module's own representation, one int64_t each.
 */

/* Access to the guest during one host-function call. */
typedef struct SolWasmHostCall SolWasmHostCall;

/*
 * A host function behind one import of module "sol". Returning false abandons
 * the entry call; call sol_wasm_host_fail first to say why.
 */
typedef bool (*SolWasmHostFunction)(
    void *context,
    SolWasmHostCall *call,
    const int64_t *arguments,
    size_t argument_count,
    int64_t *result
);

typedef struct {
    /* Import name, for example "Console.write". */
    const char *name;
    size_t parameter_count;
    SolWasmHostFunction function;
    void *context;
} SolWasmHostImport;

typedef struct {
    const uint8_t *bytes;
    size_t length;
    /* Export to call. */
    const char *entry;
    const int64_t *arguments;
    size_t argument_count;
    /*
     * Optional: called on the engine's thread just before the export, to
     * build the arguments in guest memory instead (argument_count of them;
     * `arguments` is then unused). Returning false abandons the call, as a
     * failing host function does.
     */
    bool (*prepare)(void *context, SolWasmHostCall *call, int64_t *arguments);
    void *prepare_context;
    const SolWasmHostImport *imports;
    size_t import_count;
    /* Written to the module's sol_call_depth_limit before the call. */
    size_t call_depth_limit;
    /* Engine fuel for the call, roughly one unit per Wasm instruction; 0 = unmetered. */
    uint64_t fuel;
    /*
     * Engine stack available to Wasm frames, in bytes. Size it so the module's
     * call-depth limit is reached first: the run happens on a dedicated thread
     * whose stack is this plus fixed headroom for host functions.
     */
    size_t stack_bytes;
} SolWasmHostRequest;

typedef enum {
    /* The entry returned; value holds its result. */
    SOL_WASM_HOST_RETURNED,
    /* A Sol runtime failure; the failure_* fields describe it. */
    SOL_WASM_HOST_FAILED,
    /* The call used up its fuel. */
    SOL_WASM_HOST_OUT_OF_FUEL,
    /* The engine could not run the module; error says why. */
    SOL_WASM_HOST_ERROR,
} SolWasmHostStatus;

typedef struct {
    SolWasmHostStatus status;
    int64_t value;
    /* Numeric SolInterpreterCode. */
    int32_t failure_code;
    size_t failure_span_start;
    size_t failure_span_end;
    /* Owned bytes, not NUL-terminated; NULL when the failure carries no text. */
    char *failure_message;
    size_t failure_message_length;
    char error[256];
} SolWasmHostOutcome;

/* Always fills outcome; returns false when the status is SOL_WASM_HOST_ERROR. */
bool sol_wasm_host_run(const SolWasmHostRequest *request, SolWasmHostOutcome *outcome);
void sol_wasm_host_outcome_free(SolWasmHostOutcome *outcome);

/*
 * A module compiled and instantiated once and then called repeatedly, as
 * sol_wasm_host_run would call it each time. Every exported call starts from
 * a reset heap and reset failure state, so calls are independent. Each call's
 * request must have the bytes, import names and parameter counts, stack_bytes
 * and fuel metering (zero or not) of the request the instance was opened
 * with; its entry, arguments, import functions and contexts, call-depth limit
 * and fuel may differ.
 */
typedef struct SolWasmHostInstance SolWasmHostInstance;

/* On failure fills outcome with SOL_WASM_HOST_ERROR and returns false. */
bool sol_wasm_host_open(const SolWasmHostRequest *request,
    SolWasmHostInstance **instance, SolWasmHostOutcome *outcome);
/* As sol_wasm_host_run, on an open instance. */
bool sol_wasm_host_call(SolWasmHostInstance *instance,
    const SolWasmHostRequest *request, SolWasmHostOutcome *outcome);
void sol_wasm_host_close(SolWasmHostInstance *instance);

/* Guest linear memory; the view is invalidated by sol_wasm_host_alloc. */
bool sol_wasm_host_memory(SolWasmHostCall *call, uint8_t **data, size_t *size);
/* Allocates guest storage through the module's sol_alloc export. */
bool sol_wasm_host_alloc(SolWasmHostCall *call, size_t size, int64_t *address);
/* Describes the failure a host function is about to report by returning false. */
void sol_wasm_host_fail(SolWasmHostCall *call, int32_t code,
    const char *message, size_t length);

#endif
