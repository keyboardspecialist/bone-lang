#ifndef SOL_WASM_CLI_H
#define SOL_WASM_CLI_H

#include "sol/compilation.h"
#include "sol/interpreter.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Command-line front of the Wasm backend: `sol build` and the pieces `sol run
 * --wasm` substitutes for the interpreter. The run functions fill the same
 * SolInterpreterResult the interpreter would, so main.c renders outcomes of
 * both back ends with the same code.
 */

/* A program compiled for `sol run --wasm`. */
typedef struct SolWasmCliProgram SolWasmCliProgram;

/*
 * True when this executable was built with the Wasm backend. Otherwise says
 * on stderr that `command` needs it and returns false.
 */
bool sol_wasm_cli_enabled(const char *command);

/*
 * `sol build [-O] <file.sol|package-directory> -o <out.wasm>`; returns the
 * exit status. call_depth_limit is the limit a host gets unless it sets its
 * own.
 */
int sol_wasm_cli_build(int argc, char **argv, size_t call_depth_limit);

/*
 * Compiles the validated program's entry point; call_depth_limit becomes the
 * module's built-in limit, and optimize runs Binaryen's optimizer (`-O`). On
 * failure the diagnostics have been rendered
 * (human on stderr, JSON on stdout) and false is returned.
 */
bool sol_wasm_cli_compile(
    const SolValidatedIr *validated,
    bool json,
    size_t call_depth_limit,
    bool optimize,
    SolWasmCliProgram **program
);
/* As sol_wasm_cli_compile, for every authored test of the program instead. */
bool sol_wasm_cli_compile_tests(
    const SolValidatedIr *validated,
    bool json,
    size_t call_depth_limit,
    bool optimize,
    SolWasmCliProgram **program
);
void sol_wasm_cli_program_free(SolWasmCliProgram *program);

/*
 * A module `sol build` wrote carries, in a custom section named "sol", the
 * compiler's build identity, what running the module needs besides its code
 * (its imports and stack frame size) and the program it was built from. `sol
 * run <module.wasm>` compiles that program's front end again (no Wasm is
 * emitted) to get the IR the run needs, and runs the module as built.
 */
typedef struct {
    char *root;
    bool is_directory;
    size_t count;
    char **paths;
    char **texts;
} SolWasmCliSource;

/* Whether `sol run` should treat path as a built module: it ends in ".wasm". */
bool sol_wasm_cli_is_module(const char *path);
/*
 * Reads a built module and the program it carries. On failure *reason says
 * why (a static string) and false is returned.
 */
bool sol_wasm_cli_open_module(const char *path, SolWasmCliProgram **program,
    SolWasmCliSource *source, const char **reason);
void sol_wasm_cli_source_free(SolWasmCliSource *source);
/* Matches the module's entry point with the recompiled program's. */
bool sol_wasm_cli_bind_module(SolWasmCliProgram *program, const SolValidatedIr *validated);

/* Counterpart of sol_validated_ir_interpret_entrypoint. */
bool sol_wasm_cli_run_entrypoint(
    const SolWasmCliProgram *program,
    const SolValidatedIr *validated,
    const SolHostRegistry *registry,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
);

/*
 * Counterpart of sol_validated_ir_interpret for one test callable; only the
 * request's limits are read. The module is instantiated by the first test run
 * and reused, so every run of a program must have the same limits.
 */
bool sol_wasm_cli_run_test(
    SolWasmCliProgram *program,
    const SolValidatedIr *validated,
    size_t callable,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
);

#endif
