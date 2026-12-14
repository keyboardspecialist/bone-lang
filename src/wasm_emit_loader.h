#ifndef SOL_WASM_EMIT_LOADER_H
#define SOL_WASM_EMIT_LOADER_H

#include "sol/wasm_emit.h"

#include <stdbool.h>

/*
 * The emitter (sol/wasm_emit.h) is a module `sol` loads on first use, next to
 * its executable, so that commands which emit no Wasm do not load Binaryen.
 * sol_wasm_emitter_load says on stderr why the module cannot be loaded and
 * returns false; the other two may be called only after it succeeded (the
 * free also on a module that was never emitted).
 */
bool sol_wasm_emitter_load(void);
bool sol_wasm_emitter_emit(const SolWasmEmitRequest *request, SolWasmModule *module,
    SolDiagnostics *diagnostics);
void sol_wasm_emitter_module_free(SolWasmModule *module);

#endif
