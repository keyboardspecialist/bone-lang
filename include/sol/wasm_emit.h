#ifndef SOL_WASM_EMIT_H
#define SOL_WASM_EMIT_H

#include "sol/diagnostic.h"
#include "sol/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Sol -> WebAssembly emitter. Compiles the typed IR the interpreter executes
 * directly to a Binaryen module; see docs/wasm-backend.md for the design.
 */

/* Names the module exports besides its entry points. */
#define SOL_WASM_EXPORT_MEMORY "memory"
#define SOL_WASM_EXPORT_ALLOC "sol_alloc"
#define SOL_WASM_EXPORT_FAILURE_CODE "sol_failure_code"
#define SOL_WASM_EXPORT_FAILURE_SPAN_START "sol_failure_span_start"
#define SOL_WASM_EXPORT_FAILURE_SPAN_END "sol_failure_span_end"
#define SOL_WASM_EXPORT_FAILURE_MESSAGE "sol_failure_message"
/* Mutable i64: a host may set the call-depth limit before calling an entry. */
#define SOL_WASM_EXPORT_CALL_DEPTH_LIMIT "sol_call_depth_limit"

/* Module name of every import. */
#define SOL_WASM_IMPORT_MODULE "sol"
/*
 * The import an entry point with data parameters calls, once per data
 * parameter and after the heap is reset, with the parameter's position: the
 * host returns the argument's value, allocated through sol_alloc.
 */
#define SOL_WASM_IMPORT_ARGUMENT "sol:argument"

#define SOL_WASM_UNSUPPORTED_CODE "SOL-WASM-001"
#define SOL_WASM_INTERNAL_CODE "SOL-WASM-002"

/* A capability operation the module imports from the host, or the entry
   point's arguments (SOL_WASM_IMPORT_ARGUMENT, operation SOL_IR_NONE). */
typedef struct {
    SolIrCallableId operation;
    /* "<Capability>.<operation>", owned by the module. */
    char *name;
    /* The capability handle followed by the operation's operands. */
    size_t parameter_count;
} SolWasmImport;

typedef struct {
    uint8_t *bytes;
    size_t length;
    /* Export name of each requested entry, in request order; owned. */
    char **exports;
    size_t export_count;
    SolWasmImport *imports;
    size_t import_count;
    /*
     * Upper bound, in bytes, on the engine stack one level of Sol call depth
     * can use. A host sizes its Wasm stack from this and the depth limit so
     * the module's own call-depth failure always fires first.
     */
    size_t frame_bytes;
} SolWasmModule;

typedef struct {
    const SolIr *ir;
    /*
     * Emission roots. A function is exported under its Sol name; a test,
     * whose label need not be unique, as "test:<callable id>".
     */
    const SolIrCallableId *entries;
    size_t entry_count;
    /* Initial call-depth limit; same meaning as SolInterpreterLimits.call_depth. */
    size_t call_depth_limit;
    /* Linear-memory ceiling in 64 KiB pages; 0 selects the default. */
    uint32_t memory_page_limit;
    /*
     * Run Binaryen's standard optimization pipeline on the validated module
     * before serializing it. Behavior, including failures, is unchanged.
     */
    bool optimize;
} SolWasmEmitRequest;

void sol_wasm_module_free(SolWasmModule *module);

/*
 * Emits one validated module for the request's entries and everything they
 * reach. On failure the module is left empty and diagnostics explains why:
 * SOL-WASM-001 for a construct the backend does not support yet (with its
 * source span), SOL-WASM-002 for an internal compiler error. The same request
 * always produces the same bytes.
 */
bool sol_wasm_emit(
    const SolWasmEmitRequest *request,
    SolWasmModule *module,
    SolDiagnostics *diagnostics
);

#endif
