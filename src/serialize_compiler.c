/*
 * A tool of the build, not installed: writes Wasmtime's compilation of the
 * compiler module B for the engine `bone` runs it on, which `bone` embeds
 * with B (docs/design/bone-wasm-backend.md, section 8).
 *
 *     bone_serialize_compiler <compiler.wasm> <out.cwasm>
 */
#include "wasm_cli.h"

#include <stdio.h>

int main(int argc, char **argv) {
    if (argc != 3) {
        fputs("usage: bone_serialize_compiler <compiler.wasm> <out.cwasm>\n", stderr);
        return 2;
    }
    return bone_wasm_cli_serialize_compiler(argv[1], argv[2]);
}
