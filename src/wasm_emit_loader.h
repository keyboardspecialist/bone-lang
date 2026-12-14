#ifndef SOL_WASM_EMIT_LOADER_H
#define SOL_WASM_EMIT_LOADER_H

#include "sol/wasm_emit.h"

#include <stdbool.h>

/*
 * The emitter (sol/wasm_emit.h) is a module `sol` loads on first use, next to
 * its executable, so that commands which emit no Wasm do not load Binaryen.
 * sol_wasm_emitter_load says on stderr why the module cannot be loaded and
 * returns false; sol_wasm_emitter_emit may be called only after it succeeded.
 * An emitted module is plain allocated memory, freed by its owner.
 */
bool sol_wasm_emitter_load(void);
bool sol_wasm_emitter_emit(const SolWasmEmitRequest *request, SolWasmModule *module,
    SolDiagnostics *diagnostics);

#endif
