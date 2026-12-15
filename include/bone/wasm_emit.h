#ifndef BONE_WASM_EMIT_H
#define BONE_WASM_EMIT_H

#include "bone/diagnostic.h"
#include "bone/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Bone -> WebAssembly emitter. Compiles the typed IR the interpreter executes
 * directly to a Binaryen module; see docs/wasm-backend.md for the design.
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

/* Module name of every import. */
#define BONE_WASM_IMPORT_MODULE "bone"
/*
 * The import an entry point with data parameters calls, once per data
 * parameter and after the heap is reset, with the parameter's position: the
 * host returns the argument's value, allocated through bone_alloc.
 */
#define BONE_WASM_IMPORT_ARGUMENT "bone:argument"
/* The host's capability operations: `<Capability>.<operation>`. */
#define BONE_WASM_IMPORT_CONSOLE_WRITE "Console.write"
#define BONE_WASM_IMPORT_ERROR_CONSOLE_WRITE "ErrorConsole.write"
#define BONE_WASM_IMPORT_CONFIGURATION_READ "Configuration.read"

#define BONE_WASM_UNSUPPORTED_CODE "BONE-WASM-001"
#define BONE_WASM_INTERNAL_CODE "BONE-WASM-002"

typedef struct {
    uint8_t *bytes;
    size_t length;
    /* Export name of each requested entry, in request order; owned. */
    char **exports;
    size_t export_count;
    /*
     * Upper bound, in bytes, on the engine stack one level of Bone call depth
     * can use. A host sizes its Wasm stack from this and the depth limit so
     * the module's own call-depth failure always fires first.
     */
    size_t frame_bytes;
} BoneWasmModule;

typedef struct {
    const BoneIr *ir;
    /*
     * Emission roots. A function is exported under its Bone name; a test,
     * whose label need not be unique, as "test:<callable id>".
     */
    const BoneIrCallableId *entries;
    size_t entry_count;
    /* Initial call-depth limit; same meaning as BoneInterpreterLimits.call_depth. */
    size_t call_depth_limit;
    /* Linear-memory ceiling in 64 KiB pages; 0 selects the default. */
    uint32_t memory_page_limit;
    /*
     * Run Binaryen's standard optimization pipeline on the validated module
     * before serializing it. Behavior, including failures, is unchanged.
     */
    bool optimize;
} BoneWasmEmitRequest;

void bone_wasm_module_free(BoneWasmModule *module);

/*
 * Emits one validated module for the request's entries and everything they
 * reach. On failure the module is left empty and diagnostics explains why:
 * BONE-WASM-001 for a construct the backend does not support yet (with its
 * source span), BONE-WASM-002 for an internal compiler error. The same request
 * always produces the same bytes.
 */
bool bone_wasm_emit(
    const BoneWasmEmitRequest *request,
    BoneWasmModule *module,
    BoneDiagnostics *diagnostics
);

#endif
