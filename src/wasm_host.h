#ifndef BONE_WASM_HOST_H
#define BONE_WASM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Runs a module the Bone compiler built in Wasmtime: instantiates it with
 * the given host functions, calls one exported entry, and reports the value
 * it returned or the Bone failure it published before trapping (see
 * "Failures" in docs/wasm-backend.md). Values cross this interface in the
 * module's own representation, one int64_t each.
 */

/* Names the module exports besides its entry points. */
#define BONE_WASM_EXPORT_MEMORY "memory"
#define BONE_WASM_EXPORT_ALLOC "bone_alloc"
#define BONE_WASM_EXPORT_FAILURE_CODE "bone_failure_code"
#define BONE_WASM_EXPORT_FAILURE_SPAN_START "bone_failure_span_start"
#define BONE_WASM_EXPORT_FAILURE_SPAN_END "bone_failure_span_end"
#define BONE_WASM_EXPORT_FAILURE_MESSAGE "bone_failure_message"
/* Mutable i64: a host may set the call-depth limit before calling an entry. */
#define BONE_WASM_EXPORT_CALL_DEPTH_LIMIT "bone_call_depth_limit"
/* In a module of probes: the call depth, and the Text the last call left, or 0. */
#define BONE_WASM_EXPORT_CALL_DEPTH "bone_call_depth"
#define BONE_WASM_EXPORT_PROBE_TEXT "bone_probe_text"
/* In a module of tests: the Text explaining the last false test, or 0. */
#define BONE_WASM_EXPORT_TEST_EXPLANATION "bone_test_explanation"

/* Module name of every import. */
#define BONE_WASM_IMPORT_MODULE "bone"
/*
 * The import an entry point with data parameters calls, once per data
 * parameter and after the heap is reset, with the parameter's position: the
 * host returns the argument's value, allocated through bone_alloc.
 */
#define BONE_WASM_IMPORT_ARGUMENT "bone:argument"
/* In a module of probes: called with a phase's number as the phase begins. */
#define BONE_WASM_IMPORT_PHASE "bone:phase"
/* The host's capability operations: `<Capability>.<operation>`. */
#define BONE_WASM_IMPORT_CONSOLE_WRITE "Console.write"
#define BONE_WASM_IMPORT_ERROR_CONSOLE_WRITE "ErrorConsole.write"
#define BONE_WASM_IMPORT_CONFIGURATION_READ "Configuration.read"
/* Served to the compiler `bone` embeds alone (compiler/host.bone). */
#define BONE_WASM_IMPORT_PACKAGE_PATHS_RESOLVE "PackagePaths.resolve"
#define BONE_WASM_IMPORT_PROBE_MODULES_LOAD "ProbeModules.load"
#define BONE_WASM_IMPORT_PROBE_MODULE_CALL "ProbeModule.call"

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
    /*
     * Optional: Wasmtime's compilation of bytes, as bone_wasm_host_serialize
     * wrote it with the same stack_bytes and fuel metering, which is used
     * instead of compiling bytes unless the engine refuses it.
     */
    const uint8_t *serialized;
    size_t serialized_length;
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
    /* Numeric BoneRuntimeCode (src/host.h). */
    int32_t failure_code;
    size_t failure_span_start;
    size_t failure_span_end;
    /* Owned bytes, not NUL-terminated; NULL when the failure carries no text. */
    char *failure_message;
    size_t failure_message_length;
    /* The fuel left when the entry ended; 0 when it is not metered. */
    uint64_t fuel_left;
    char error[256];
} BoneWasmHostOutcome;

/*
 * Wasmtime's compilation of the request's module for the engine a request
 * with the same stack_bytes and fuel metering runs it on, to give as its
 * serialized compilation. On failure fills outcome with BONE_WASM_HOST_ERROR
 * and returns false; the bytes are the caller's to free.
 */
bool bone_wasm_host_serialize(const BoneWasmHostRequest *request, uint8_t **bytes,
    size_t *length, BoneWasmHostOutcome *outcome);

void bone_wasm_host_outcome_free(BoneWasmHostOutcome *outcome);

/*
 * A module compiled and instantiated once and then called repeatedly, on a
 * thread of its own. Every exported call starts from a reset heap and reset
 * failure state, so calls are independent. Each call's
 * request must have the bytes, import names and parameter counts, stack_bytes
 * and fuel metering (zero or not) of the request the instance was opened
 * with; its entry, arguments, import functions and contexts, call-depth limit,
 * fuel and memory limit may differ.
 */
typedef struct BoneWasmHostInstance BoneWasmHostInstance;

/* On failure fills outcome with BONE_WASM_HOST_ERROR and returns false. */
bool bone_wasm_host_open(const BoneWasmHostRequest *request,
    BoneWasmHostInstance **instance, BoneWasmHostOutcome *outcome);
/* Always fills outcome; returns false when the status is BONE_WASM_HOST_ERROR. */
bool bone_wasm_host_call(BoneWasmHostInstance *instance,
    const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome);
void bone_wasm_host_close(BoneWasmHostInstance *instance);
/*
 * Makes the instance's memory as large as the request's memory limit, so that
 * what a call may use and the steps it takes do not depend on what earlier
 * calls grew: a memory that is larger is replaced, with its instance. On
 * failure fills outcome with BONE_WASM_HOST_ERROR and returns false.
 */
bool bone_wasm_host_set_memory(BoneWasmHostInstance *instance,
    const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome);

/* The value of an exported global of type i64; false when there is none. */
bool bone_wasm_host_global(BoneWasmHostInstance *instance, const char *name, int64_t *value);
/* The instance's linear memory, between calls; NULL when it has none. */
bool bone_wasm_host_instance_memory(BoneWasmHostInstance *instance, const uint8_t **data,
    size_t *size);

/* Guest linear memory; the view is invalidated by bone_wasm_host_alloc. */
bool bone_wasm_host_memory(BoneWasmHostCall *call, uint8_t **data, size_t *size);
/* Allocates guest storage through the module's bone_alloc export. */
bool bone_wasm_host_alloc(BoneWasmHostCall *call, size_t size, int64_t *address);
/* Sets the fuel left to the entry call, and gives in was what was left; false
   when it is not metered. */
bool bone_wasm_host_set_fuel(BoneWasmHostCall *call, uint64_t fuel, uint64_t *was);
/* Describes the failure a host function is about to report by returning false. */
void bone_wasm_host_fail(BoneWasmHostCall *call, int32_t code,
    const char *message, size_t length);

#endif
