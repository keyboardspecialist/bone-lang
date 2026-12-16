#ifndef BONE_WASM_HOST_H
#define BONE_WASM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Runs a module produced by bone_wasm_emit in Wasmtime: instantiates it with
 * the given host functions, calls one exported entry, and reports the value
 * it returned or the Bone failure it published before trapping (see
 * "Failures" in docs/wasm-backend.md). Values cross this interface in the
 * module's own representation, one int64_t each.
 */

/* Access to the guest during one host-function call. */
typedef struct BoneWasmHostCall BoneWasmHostCall;

/*
 * A host function behind one import of module "bone". Returning false abandons
 * the entry call; call bone_wasm_host_fail first to say why.
 */
typedef bool (*BoneWasmHostFunction)(
    void *context,
    BoneWasmHostCall *call,
    const int64_t *arguments,
    size_t argument_count,
    int64_t *result
);

typedef struct {
    /* Import name, for example "Console.write". */
    const char *name;
    size_t parameter_count;
    BoneWasmHostFunction function;
    void *context;
} BoneWasmHostImport;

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
    bool (*prepare)(void *context, BoneWasmHostCall *call, int64_t *arguments);
    void *prepare_context;
    const BoneWasmHostImport *imports;
    size_t import_count;
    /* Written to the module's bone_call_depth_limit before the call. */
    size_t call_depth_limit;
    /* Engine fuel for the call, roughly one unit per Wasm instruction; 0 = unmetered. */
    uint64_t fuel;
    /*
     * Bytes the module's memory may grow to during the call, below the
     * maximum it declares; 0 = that maximum. Growing past it fails as at the
     * maximum. Memory the module already has is not taken back.
     */
    uint64_t memory_bytes;
    /*
     * Engine stack available to Wasm frames, in bytes. Size it so the module's
     * call-depth limit is reached first: the run happens on a dedicated thread
     * whose stack is this plus fixed headroom for host functions.
     */
    size_t stack_bytes;
} BoneWasmHostRequest;

typedef enum {
    /* The entry returned; value holds its result. */
    BONE_WASM_HOST_RETURNED,
    /* A Bone runtime failure; the failure_* fields describe it. */
    BONE_WASM_HOST_FAILED,
    /* The call used up its fuel. */
    BONE_WASM_HOST_OUT_OF_FUEL,
    /* The engine could not run the module; error says why. */
    BONE_WASM_HOST_ERROR,
} BoneWasmHostStatus;

typedef struct {
    BoneWasmHostStatus status;
    int64_t value;
    /* Numeric BoneInterpreterCode. */
    int32_t failure_code;
    size_t failure_span_start;
    size_t failure_span_end;
    /* Owned bytes, not NUL-terminated; NULL when the failure carries no text. */
    char *failure_message;
    size_t failure_message_length;
    char error[256];
} BoneWasmHostOutcome;

/* Always fills outcome; returns false when the status is BONE_WASM_HOST_ERROR. */
bool bone_wasm_host_run(const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome);
void bone_wasm_host_outcome_free(BoneWasmHostOutcome *outcome);

/*
 * A module compiled and instantiated once and then called repeatedly, as
 * bone_wasm_host_run would call it each time. Every exported call starts from
 * a reset heap and reset failure state, so calls are independent. Each call's
 * request must have the bytes, import names and parameter counts, stack_bytes
 * and fuel metering (zero or not) of the request the instance was opened
 * with; its entry, arguments, import functions and contexts, call-depth limit,
 * fuel and memory limit may differ.
 */
typedef struct BoneWasmHostInstance BoneWasmHostInstance;

/* On failure fills outcome with BONE_WASM_HOST_ERROR and returns false. */
bool bone_wasm_host_open(const BoneWasmHostRequest *request,
    BoneWasmHostInstance **instance, BoneWasmHostOutcome *outcome);
/* As bone_wasm_host_run, on an open instance. */
bool bone_wasm_host_call(BoneWasmHostInstance *instance,
    const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome);
void bone_wasm_host_close(BoneWasmHostInstance *instance);

/* Guest linear memory; the view is invalidated by bone_wasm_host_alloc. */
bool bone_wasm_host_memory(BoneWasmHostCall *call, uint8_t **data, size_t *size);
/* Allocates guest storage through the module's bone_alloc export. */
bool bone_wasm_host_alloc(BoneWasmHostCall *call, size_t size, int64_t *address);
/* Describes the failure a host function is about to report by returning false. */
void bone_wasm_host_fail(BoneWasmHostCall *call, int32_t code,
    const char *message, size_t length);

#endif
