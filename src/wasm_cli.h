#ifndef BONE_WASM_CLI_H
#define BONE_WASM_CLI_H

#include "bone/compilation.h"
#include "bone/interpreter.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Command-line front of the Wasm backend: `bone build` and the pieces `bone run
 * --wasm` and `bone test --wasm` substitute for the interpreter. The compiler
 * module `bone` embeds builds every module (embedded_compiler.h). The run
 * functions fill the same BoneInterpreterResult the interpreter would, so
 * main.c renders outcomes of both back ends with the same code.
 */

/* A program compiled for `bone run --wasm`, or its tests for `bone test --wasm`. */
typedef struct BoneWasmCliProgram BoneWasmCliProgram;

/*
 * True when this executable was built with the Wasm backend. Otherwise says
 * on stderr that `command` needs it and returns false.
 */
bool bone_wasm_cli_enabled(const char *command);

/*
 * `bone build <file.bone|package-directory> -o <out.wasm>`; returns the exit
 * status. `-O` names an optimizer, and there is none yet: it is refused.
 */
int bone_wasm_cli_build(int argc, char **argv);

/*
 * Builds the program at path, which the front end has checked, into the
 * module `bone build` would write, and opens that module as `bone run` opens
 * a built one, so `bone run --wasm` exercises exactly what a built module
 * does. On failure says why on stderr and returns false.
 */
bool bone_wasm_cli_compile(const char *path, BoneWasmCliProgram **program);
/*
 * As bone_wasm_cli_compile, the module of the program's tests: one export
 * per test, in the order of the tests. call_depth_limit is the limit a test
 * gets when its request sets none.
 */
bool bone_wasm_cli_compile_tests(const char *path, size_t call_depth_limit,
    BoneWasmCliProgram **program);
/* The number of tests in a module of tests. */
size_t bone_wasm_cli_test_count(const BoneWasmCliProgram *program);
void bone_wasm_cli_program_free(BoneWasmCliProgram *program);

/*
 * Writes Wasmtime's compilation of the compiler module at module to output,
 * for the engine `bone` runs the compiler on; returns the exit status. For
 * the build of `bone` (src/serialize_compiler.c).
 */
int bone_wasm_cli_serialize_compiler(const char *module, const char *output);

/* Whether `bone run` should treat path as a built module: it ends in ".wasm". */
bool bone_wasm_cli_is_module(const char *path);
/*
 * Reads a module `bone build` wrote: its code and, in its custom section
 * "bone", the description of its program (see "Module interface" in
 * docs/wasm-backend.md). On failure *reason says why (a static string) and
 * false is returned.
 */
bool bone_wasm_cli_open_module(const char *path, BoneWasmCliProgram **program,
    const char **reason);
/* The program path the module was built from, for messages. */
const char *bone_wasm_cli_program_path(const BoneWasmCliProgram *program);
/* Whether the module's entry point returns an Int64 exit status. */
bool bone_wasm_cli_returns_status(const BoneWasmCliProgram *program);

/* The host operations `bone run` supplies: the callbacks it gives the interpreter. */
typedef struct {
    BoneHostOperation console_write;
    BoneHostOperation error_console_write;
    BoneHostOperation configuration_read;
    void *context;
    /* The context of the directory operations (host_files.h). */
    void *files;
} BoneWasmCliHost;

/* The entry point's name and parameters, from the module's description: each
   parameter's name, and its capability's name or NULL for a data parameter. */
const char *bone_wasm_cli_entry(const BoneWasmCliProgram *program);
size_t bone_wasm_cli_parameter_count(const BoneWasmCliProgram *program);
void bone_wasm_cli_parameter(const BoneWasmCliProgram *program, size_t index,
    const char **name, const char **capability);

/*
 * Counterpart of reading the program arguments and then calling
 * bone_validated_ir_interpret_entrypoint: reads the arguments as values of the
 * entry's data parameters (refined values are checked by the module), then
 * calls the entry. BONE_ARGUMENTS_REJECTED means the entry was not called and
 * error says why; on BONE_ARGUMENTS_BOUND, result holds the outcome and
 * *returned whether the entry returned.
 */
BoneArgumentsOutcome bone_wasm_cli_run_entrypoint(
    const BoneWasmCliProgram *program,
    const BoneWasmCliHost *host,
    const char *const *arguments,
    size_t argument_count,
    const BoneInterpreterLimits *limits,
    BoneInterpreterResult *result,
    bool *returned,
    char *error,
    size_t capacity
);

/*
 * Counterpart of bone_validated_ir_interpret for the test at this position
 * of a module of tests, whose source begins at offset; only the request's
 * limits are read. The module is instantiated by the first test run and
 * reused, so every run of a program must have the same limits. When the
 * test is false, explanation, if not NULL, receives the module's explanation
 * of it (bone_test_explanation), with conjunct 0, or is left as it is when
 * there is none.
 */
bool bone_wasm_cli_run_test(
    BoneWasmCliProgram *program,
    size_t test,
    size_t offset,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result,
    BoneInterpreterExplanation *explanation
);

#endif
