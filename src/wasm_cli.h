#ifndef BONE_WASM_CLI_H
#define BONE_WASM_CLI_H

#include "host.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Command-line front of the WebAssembly back end: `bone build`, and the
 * pieces `bone check`, `bone run` and `bone test` are made of. The compiler
 * module `bone` embeds checks every program and builds every module
 * (embedded_compiler.h).
 */

/* A program compiled for `bone run`, or its tests for `bone test`. */
typedef struct BoneWasmCliProgram BoneWasmCliProgram;

/*
 * `bone build <file.bone|package-directory> -o <out.wasm>`; returns the exit
 * status. `-O` names an optimizer, and there is none yet: it is refused.
 */
int bone_wasm_cli_build(int argc, char **argv);

/* What the embedded compiler is asked to do with a program. */
typedef enum {
    /* Check it, as `bone check`. */
    BONE_WASM_CLI_CHECK,
    /* Build the module `bone build` writes. */
    BONE_WASM_CLI_BUILD,
    /* Build that module and open it, as `bone run` opens a built one, so
       running a program exercises exactly what its built module does. */
    BONE_WASM_CLI_RUN,
    /* Build the module of its tests and open it, for `bone test`. */
    BONE_WASM_CLI_TESTS,
    /* Check it and print its names, types and effect rows, as `bone
       inspect`: BONE_WASM_CLI_CHECKED with the JSON as text. */
    BONE_WASM_CLI_INSPECT,
    /* Format the files of its root package, as `bone fmt`. */
    BONE_WASM_CLI_FORMAT,
} BoneWasmCliMode;

/* What the embedded compiler made of a program. */
typedef enum {
    /* It could not be run, or failed itself: text says why. */
    BONE_WASM_CLI_FAILED,
    /* The program cannot be loaded: text is the message. */
    BONE_WASM_CLI_LOAD,
    /* The program has errors: text is their lines, as `bone check` prints them. */
    BONE_WASM_CLI_ERRORS,
    /* `bone check` found no errors: text is the lines it prints. */
    BONE_WASM_CLI_CHECKED,
    /* The module is built: module, or program when it was opened. */
    BONE_WASM_CLI_BUILT,
    /* The module cannot run as `bone run` would: code is the application
       error's code and text its message. */
    BONE_WASM_CLI_APPLICATION,
    /* There is no module for another reason: text. */
    BONE_WASM_CLI_REJECTED,
    /* The back end does not support the program yet: text is the lines of
       the constructs, each `file:line:col: what`. */
    BONE_WASM_CLI_UNSUPPORTED,
    /* The files of the root package are formatted: files, in order. When
       the formatter stops at a file, that file is the last, and text is
       its errors, as `bone check` prints them for people. */
    BONE_WASM_CLI_FORMATTED,
} BoneWasmCliVerdict;

/* A test of a module of tests: the offset of its definition, the path of
   its file as diagnostics name it, and its label. */
typedef struct {
    size_t offset;
    char *path;
    char *label;
} BoneWasmCliTest;

/* A file of the root package as the formatter read it, named as
   diagnostics name it, and the file formatted: formatted is NULL when
   formatting leaves it as it is. */
typedef struct {
    char *path;
    char *original;
    size_t original_length;
    char *formatted;
    size_t formatted_length;
} BoneWasmCliFormatted;

typedef struct {
    BoneWasmCliVerdict verdict;
    char *text;
    char *code;
    uint8_t *module;
    size_t module_length;
    BoneWasmCliProgram *program;
    /* For BONE_WASM_CLI_TESTS, the tests in the order of the module's. */
    BoneWasmCliTest *tests;
    size_t test_count;
    /* For BONE_WASM_CLI_FORMATTED, the files it formatted. */
    BoneWasmCliFormatted *files;
    size_t file_count;
} BoneWasmCliCompiled;

/*
 * Gives the program at path to the compiler module `bone` embeds, which
 * checks it and, as mode asks, builds it, or formats it. Diagnostics are in JSON when json
 * is true, else for people. Fills compiled; free it with
 * bone_wasm_cli_compiled_free.
 */
void bone_wasm_cli_compile_path(BoneWasmCliMode mode, const char *path, bool json,
    BoneWasmCliCompiled *compiled);
void bone_wasm_cli_compiled_free(BoneWasmCliCompiled *compiled);
/* The number of tests in a module of tests. */
size_t bone_wasm_cli_test_count(const BoneWasmCliProgram *program);
void bone_wasm_cli_program_free(BoneWasmCliProgram *program);

/* A file the host gives a contract tool in memory, beside the prelude: the
   patch `bone patch` applies, for example. */
typedef struct {
    const char *path;
    const uint8_t *bytes;
    size_t length;
} BoneWasmCliInput;

/* A file a contract tool rewrites (`@@ write`): its path, the bytes it
   read, and its new bytes. original is NULL for a file the tool creates
   (`@@ create`), and rewritten is NULL for one it removes (`@@ remove`). */
typedef struct {
    char *path;
    char *original;
    size_t original_length;
    char *rewritten;
    size_t rewritten_length;
} BoneWasmCliWrite;

/* Writes the files a contract tool rewrites, all or none; false when it
   wrote none, having said why. The tool's `@@ commit` record calls it with
   the files collected so far; on false the command exits with the status
   `@@ commit S` gives, or 1 (see tool_main in compiler/tools.bone). */
typedef bool (*BoneWasmCliCommit)(void *context, const BoneWasmCliWrite *writes, size_t count);

/*
 * Runs a contract tool on the compiler module `bone` embeds (tool_main in
 * compiler/tools.bone): arguments[0] is its mode, such as "--show". Each
 * argument marked in operands is a path the user wrote, which the compiler
 * is given as two arguments: the path, and the path it resolves to or why
 * it cannot be resolved. inputs are files in memory beside the prelude.
 * Prints what the tool prints on standard output and standard error, has
 * commit write the files it rewrites, and returns the status the command
 * exits with.
 */
int bone_wasm_cli_tool(const char *const *arguments, const bool *operands, size_t count,
    const BoneWasmCliInput *inputs, size_t input_count, BoneWasmCliCommit commit, void *context);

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

/* The host operations `bone run` supplies. */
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

/* The limits of a run (specification, "Execution limits"). */
typedef struct {
    /* Units of engine fuel: `--max-steps`. */
    uint64_t steps;
    size_t call_depth;
    /* 0 for no limit but the module's own maximum. */
    uint64_t memory_bytes;
} BoneWasmCliLimits;

/*
 * Reads the arguments as values of the entry's data parameters (refined
 * values are checked by the module), then calls the entry.
 * BONE_ARGUMENTS_REJECTED means the entry was not called and error says why;
 * on BONE_ARGUMENTS_BOUND, outcome says how the call ended. Without limits
 * the call has the program's own call-depth limit and no other.
 */
BoneArgumentsOutcome bone_wasm_cli_run_entrypoint(
    const BoneWasmCliProgram *program,
    const BoneWasmCliHost *host,
    const char *const *arguments,
    size_t argument_count,
    const BoneWasmCliLimits *limits,
    BoneRunOutcome *outcome,
    char *error,
    size_t capacity
);

/*
 * Runs the test at this position of a module of tests, whose source begins
 * at offset. The module is instantiated by the first test run and reused,
 * so every run of a program must have the same limits. When the test is
 * false, explanation, if not NULL, receives the module's explanation of it
 * (bone_test_explanation), or is left as it is when there is none.
 */
void bone_wasm_cli_run_test(
    BoneWasmCliProgram *program,
    size_t test,
    size_t offset,
    const BoneWasmCliLimits *limits,
    BoneRunOutcome *outcome,
    BoneTestExplanation *explanation
);

#endif
