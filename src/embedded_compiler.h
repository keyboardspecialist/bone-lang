#ifndef BONE_EMBEDDED_COMPILER_H
#define BONE_EMBEDDED_COMPILER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The compiler module `bone` embeds, B (docs/design/bone-wasm-backend.md,
 * section 8): compiler/ built by the module the seed builds from it, and
 * Wasmtime's compilation of B for the engine that runs it
 * (bone_wasm_cli_serialize_compiler). False in the `bone` that builds them,
 * which embeds none.
 */
bool bone_embedded_compiler(const uint8_t **module, size_t *module_length,
    const uint8_t **serialized, size_t *serialized_length);

#endif
