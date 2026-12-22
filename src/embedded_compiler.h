#ifndef BONE_EMBEDDED_COMPILER_H
#define BONE_EMBEDDED_COMPILER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The compiler module `bone` embeds, E (docs/design/bone-wasm-backend.md,
 * section 7): compiler/embedded/ built by the module the seed builds from
 * compiler/, and Wasmtime's compilation of E for the engine that runs it
 * (bone_wasm_cli_serialize_compiler). In `bone_seed` it is the seed. False in
 * the `bone` that builds them, which embeds none.
 */
bool bone_embedded_compiler(const uint8_t **module, size_t *module_length,
    const uint8_t **serialized, size_t *serialized_length);

#endif
