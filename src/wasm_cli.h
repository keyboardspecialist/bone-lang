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
 * Compiles the validated program's entry point into the module `sol build`
 * would write, and opens that module as `sol run` opens a built one, so `sol
 * run --wasm` exercises exactly what a built module does. call_depth_limit
 * becomes the module's built-in limit, and optimize runs Binaryen's optimizer
 * (`-O`). On failure the diagnostics have been rendered (human on stderr,
 * JSON on stdout) and false is returned.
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

/* Whether `sol run` should treat path as a built module: it ends in ".wasm". */
bool sol_wasm_cli_is_module(const char *path);
/*
 * Reads a module `sol build` wrote: its code and, in its custom section
 * "sol", the description of its program (see "Module interface" in
 * docs/wasm-backend.md). On failure *reason says why (a static string) and
 * false is returned.
 */
bool sol_wasm_cli_open_module(const char *path, SolWasmCliProgram **program,
    const char **reason);
/* The program path the module was built from, for messages. */
const char *sol_wasm_cli_program_path(const SolWasmCliProgram *program);
/* Whether the module's entry point returns an Int64 exit status. */
bool sol_wasm_cli_returns_status(const SolWasmCliProgram *program);

/* The host operations `sol run` supplies: the callbacks it gives the interpreter. */
typedef struct {
    SolHostOperation console_write;
    SolHostOperation configuration_read;
    void *context;
} SolWasmCliHost;

/*
 * Counterpart of reading the program arguments and then calling
 * sol_validated_ir_interpret_entrypoint: reads the arguments as values of the
 * entry's data parameters (refined values are checked by the module), then
 * calls the entry. SOL_ARGUMENTS_REJECTED means the entry was not called and
 * error says why; on SOL_ARGUMENTS_BOUND, result holds the outcome and
 * *returned whether the entry returned.
 */
SolArgumentsOutcome sol_wasm_cli_run_entrypoint(
    const SolWasmCliProgram *program,
    const SolWasmCliHost *host,
    const char *const *arguments,
    size_t argument_count,
    const SolInterpreterLimits *limits,
    SolInterpreterResult *result,
    bool *returned,
    char *error,
    size_t capacity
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
