#ifndef BONE_WASM_EMIT_LOADER_H
#define BONE_WASM_EMIT_LOADER_H

#include "bone/wasm_emit.h"

#include <stdbool.h>

/*
 * The emitter (bone/wasm_emit.h) is a module `bone` loads on first use, next to
 * its executable, so that commands which emit no Wasm do not load Binaryen.
 * bone_wasm_emitter_load says on stderr why the module cannot be loaded and
 * returns false; bone_wasm_emitter_emit may be called only after it succeeded.
 * An emitted module is plain allocated memory, freed by its owner.
 */
bool bone_wasm_emitter_load(void);
bool bone_wasm_emitter_emit(const BoneWasmEmitRequest *request, BoneWasmModule *module,
    BoneDiagnostics *diagnostics);

#endif
