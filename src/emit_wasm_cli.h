#ifndef SOL_EMIT_WASM_CLI_H
#define SOL_EMIT_WASM_CLI_H

#include <stdbool.h>
#include <stdint.h>

int sol_cli_emit_wasm(const char *package_path, const char *output_path, bool represented,
    int64_t max_steps);

#endif
