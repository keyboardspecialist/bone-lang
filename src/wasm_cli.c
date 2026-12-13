#define _POSIX_C_SOURCE 200809L

#include "wasm_cli.h"

#include <stdio.h>
#include <string.h>

#ifndef SOL_CLI_HAS_WASM

bool sol_wasm_cli_enabled(const char *command) {
    fprintf(stderr, "sol: %s: Wasm backend is disabled (SOL_ENABLE_WASM_BACKEND=OFF)\n",
        command);
    return false;
}

int sol_wasm_cli_build(int argc, char **argv) {
    (void)argc;
    (void)argv;
    (void)sol_wasm_cli_enabled("build");
    return 1;
}

bool sol_wasm_cli_compile(const SolValidatedIr *validated, bool json,
    SolWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)program;
    return false;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    (void)program;
}

bool sol_wasm_cli_run_i64(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const int64_t *values, size_t count,
    SolInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)values;
    (void)count;
    (void)result;
    return false;
}

bool sol_wasm_cli_run_entrypoint(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const SolHostRegistry *registry,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)registry;
    (void)request;
    (void)result;
    return false;
}

#else

#include "sol/package.h"
#include "sol/wasm_emit.h"
#include "sol/wasm_host.h"

#include "host_internal.h"
#include "validated_ir_internal.h"

#include <errno.h>
#include <stdlib.h>

struct SolWasmCliProgram {
    SolWasmModule module;
    SolEntrypointView entry;
    /* The interpreter's call-depth limit when a request does not set one. */
    size_t default_call_depth;
};

bool sol_wasm_cli_enabled(const char *command) {
    (void)command;
    return true;
}

/* Diagnostics */

/*
 * Renders backend diagnostics exactly like front-end ones. The compilation
 * session (and its package) is gone by the time the backend runs, so a
 * package view is rebuilt over the source text the IR retains.
 */
static void render_diagnostics(const SolIr *ir, const SolDiagnostics *diagnostics,
    bool json) {
    SolPackage package;
    memset(&package, 0, sizeof(package));
    char *text = malloc(ir->source_length + 1);
    SolPackageFile *files = ir->file_count == 0 ? NULL
        : calloc(ir->file_count, sizeof(*files));
    bool ready = text != NULL && (ir->file_count == 0 || files != NULL);
    if (ready) {
        memcpy(text, ir->source_bytes, ir->source_length);
        text[ir->source_length] = '\0';
        ready = sol_source_from_text(&package.source, ir->source_path, text);
    }
    size_t loaded = 0;
    for (; ready && loaded < ir->file_count; ++loaded) {
        const SolIrSourceFile *file = &ir->files[loaded];
        size_t length = file->aggregate_end - file->aggregate_start;
        memcpy(text, ir->source_bytes + file->aggregate_start, length);
        text[length] = '\0';
        files[loaded].path = file->path;
        files[loaded].aggregate_start = file->aggregate_start;
        files[loaded].aggregate_end = file->aggregate_end;
        ready = sol_source_from_text(&files[loaded].source, file->path, text);
    }
    if (ready) {
        package.files = files;
        package.file_count = ir->file_count;
        if (json) sol_package_diagnostics_render_json(stdout, &package, diagnostics);
        else sol_package_diagnostics_render_human(stderr, &package, diagnostics);
    } else {
        fputs("sol: out of memory while rendering Wasm backend diagnostics\n", stderr);
    }
    for (size_t index = 0; index < loaded; ++index) sol_source_free(&files[index].source);
    sol_source_free(&package.source);
    free(files);
    free(text);
}

/* Interpreter limits */

/*
 * The interpreter's default call-depth limit is private to it, so it is
 * measured: unbounded recursion in a tiny program stops exactly at the limit.
 * Replace this with an accessor once the interpreter exposes its defaults.
 */
static bool interpreter_call_depth_limit(size_t *limit) {
    static const char source[] =
        "module sol.wasm.depth_probe\n\n"
        "function descend() -> Int64 effects { pure } { return descend() }\n";
    SolCompilationSession *session = sol_compilation_create();
    SolValidatedIr *validated = NULL;
    bool measured = false;
    if (session != NULL
        && sol_compilation_compile_text(session, "depth_probe.sol", source)
            == SOL_COMPILATION_SUCCEEDED
        && sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED) {
        size_t count = sol_validated_ir_definition_count(validated);
        for (size_t index = 0; index < count && !measured; ++index) {
            SolValidatedDefinitionView definition;
            if (!sol_validated_ir_definition_at(validated, index, &definition)
                || definition.kind != SOL_VALIDATED_DEFINITION_FUNCTION) continue;
            SolInterpreterRequest request = {
                .callable = definition.callable,
                .definition = SOL_IR_NONE,
                .contracts = SOL_INTERPRETER_CONTRACTS_CHECK,
            };
            SolInterpreterResult result;
            (void)sol_validated_ir_interpret(validated, &request, &result);
            if (result.diagnostic.code == SOL_INTERPRETER_CALL_DEPTH_LIMIT) {
                *limit = result.used.call_depth;
                measured = true;
            }
            sol_interpreter_result_free(&result);
        }
    }
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    return measured;
}

/* Compilation */

static SolWasmCliProgram *compile_entry(const SolValidatedIr *validated, bool json) {
    SolWasmCliProgram *program = calloc(1, sizeof(*program));
    if (program == NULL || !sol_validated_ir_entrypoint(validated, &program->entry)
        || !interpreter_call_depth_limit(&program->default_call_depth)) {
        fputs("sol: cannot prepare the Wasm backend\n", stderr);
        free(program);
        return NULL;
    }
    SolIrCallableId entry = program->entry.callable;
    SolWasmEmitRequest request = {
        .ir = &validated->ir,
        .entries = &entry,
        .entry_count = 1,
        .call_depth_limit = program->default_call_depth,
    };
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    bool emitted = sol_wasm_emit(&request, &program->module, &diagnostics);
    if (!emitted) {
        if (diagnostics.count != 0) render_diagnostics(&validated->ir, &diagnostics, json);
        else fputs("sol: the Wasm backend ran out of memory\n", stderr);
        sol_wasm_cli_program_free(program);
        program = NULL;
    }
    sol_diagnostics_free(&diagnostics);
    return program;
}

bool sol_wasm_cli_compile(const SolValidatedIr *validated, bool json,
    SolWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    *program = compile_entry(validated, json);
    return *program != NULL;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    if (program == NULL) return;
    sol_wasm_module_free(&program->module);
    free(program);
}

/* Execution */

/* Same file attribution as the interpreter's own diagnostics. */
static void locate(const SolIr *ir, SolSpan span, SolInterpreterDiagnostic *diagnostic) {
    const char *file = ir->source_path;
    diagnostic->span = span;
    diagnostic->file_offset = span.start;
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (span.start >= ir->files[index].aggregate_start
            && span.start <= ir->files[index].aggregate_end) {
            file = ir->files[index].path;
            diagnostic->file_offset = span.start - ir->files[index].aggregate_start;
            break;
        }
    }
    if (file != NULL) (void)snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", file);
}

static bool reject(SolInterpreterResult *result, const char *message) {
    result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
    (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
        "%s", message);
    return false;
}

/*
 * Runs the compiled entry and translates the outcome into the interpreter's
 * result shape: a value, or a diagnostic with the failure's code, location
 * and message.
 */
static bool execute(const SolWasmCliProgram *program, const SolValidatedIr *validated,
    const int64_t *arguments, size_t argument_count, size_t call_depth_limit,
    SolInterpreterResult *result) {
    const SolIr *ir = &validated->ir;
    SolSpan entry_span = {program->entry.span.start, program->entry.span.end};
    /*
     * Each level of Sol call depth is at most two Wasm frames (a function and
     * a runtime routine it calls); the entry wrapper adds a few more.
     */
    size_t frames = call_depth_limit > (SIZE_MAX - 8) / 2 ? SIZE_MAX
        : 2 * call_depth_limit + 8;
    SolWasmHostRequest request = {
        .bytes = program->module.bytes,
        .length = program->module.length,
        .entry = program->entry.name,
        .arguments = arguments,
        .argument_count = argument_count,
        .call_depth_limit = call_depth_limit,
        .stack_bytes = frames > (SIZE_MAX - 65536) / program->module.frame_bytes
            ? SIZE_MAX : frames * program->module.frame_bytes + 65536,
    };
    SolWasmHostOutcome outcome;
    (void)sol_wasm_host_run(&request, &outcome);
    bool returned = outcome.status == SOL_WASM_HOST_RETURNED;
    if (returned && program->entry.result == SOL_ENTRYPOINT_RESULT_UNIT) {
        (void)sol_interpreter_value_unit(&result->value);
    } else if (returned) {
        (void)sol_interpreter_value_int64(&result->value, outcome.value);
    } else if (outcome.status == SOL_WASM_HOST_FAILED) {
        result->diagnostic.code = (SolInterpreterCode)outcome.failure_code;
        locate(ir, (SolSpan){outcome.failure_span_start, outcome.failure_span_end},
            &result->diagnostic);
        (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
            "%.*s", (int)(outcome.failure_message_length > 4096
                ? 4096 : outcome.failure_message_length),
            outcome.failure_message == NULL ? "" : outcome.failure_message);
    } else {
        result->diagnostic.code = SOL_INTERPRETER_INTERNAL_INVARIANT;
        locate(ir, entry_span, &result->diagnostic);
        (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
            "Wasm backend: %s", outcome.error);
    }
    sol_wasm_host_outcome_free(&outcome);
    return returned;
}

/* Same admission rule as the interpreter's scalar entry (interpreter.c). */
static bool scalar_entry_effects_supported(const SolIr *ir, const SolIrCallable *callable) {
    if (callable->effect_parameter != SOL_IR_NONE) return false;
    if (callable->effects.count == 0) return true;
    if (callable->effects.count != 1) return false;
    const SolIrEffect *effect = &ir->effects[callable->effects.offset];
    return strcmp(effect->name, "panic") == 0
        && effect->authority_kind == SOL_IR_AUTHORITY_NONE
        && effect->authority == SOL_IR_NONE;
}

bool sol_wasm_cli_run_i64(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const int64_t *values, size_t count,
    SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (program == NULL || validated == NULL || values == NULL || count < 1 || count > 2
        || !sol_ir_entry_is_owned_i64_scalars(&validated->ir, program->entry.callable)
        || program->entry.parameter_count != count
        || !scalar_entry_effects_supported(&validated->ir,
            &validated->ir.callables[program->entry.callable])) {
        return reject(result, "entrypoint requires one or two owned Int64 parameters matching the supplied values and no effects or only an unqualified, authority-free panic");
    }
    return execute(program, validated, values, count, program->default_call_depth, result);
}

bool sol_wasm_cli_run_entrypoint(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const SolHostRegistry *registry,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (program == NULL || validated == NULL || registry == NULL || request == NULL) {
        return reject(result, "entrypoint execution requires a matching validated host registry");
    }
    /*
     * Admission (root and grant preflight) is the interpreter's: run its entry
     * with no call depth so it stops before executing anything, and keep only
     * a rejection of the request itself.
     */
    SolInterpreterRequest admission = *request;
    admission.limits = (SolInterpreterLimits){.steps = 1};
    (void)sol_validated_ir_interpret_entrypoint(validated, registry, &admission, result);
    if (result->diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST) return false;
    sol_interpreter_result_free(result);
    sol_interpreter_result_init(result);

    if (program->module.import_count != 0) {
        return reject(result, "entrypoint requires host operations the Wasm backend cannot provide yet");
    }
    /* All-zero limits select the interpreter's defaults, as in sol_interpret. */
    static const SolInterpreterLimits unset;
    size_t call_depth = memcmp(&request->limits, &unset, sizeof(unset)) == 0
        ? program->default_call_depth : request->limits.call_depth;
    return execute(program, validated, NULL, 0, call_depth, result);
}

/* sol build */

static bool write_file(const char *path, const uint8_t *bytes, size_t length) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool written = fwrite(bytes, 1, length, file) == length;
    int error = errno;
    if (fclose(file) != 0 && written) {
        written = false;
        error = errno;
    }
    if (!written) (void)remove(path);
    errno = error;
    return written;
}

int sol_wasm_cli_build(int argc, char **argv) {
    if (argc != 5 || argv[2][0] == '\0' || argv[2][0] == '-'
        || strcmp(argv[3], "-o") != 0 || argv[4][0] == '\0') {
        fputs("usage: sol build <file.sol|package-directory> -o <out.wasm>\n", stderr);
        return 2;
    }
    const char *path = argv[2];
    const char *output = argv[4];
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_wasm_path(session, path);
    SolValidatedIr *validated = NULL;
    SolWasmCliProgram *program = NULL;
    int status = 1;
    if (outcome == SOL_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
    } else if (sol_compilation_diagnostic_count(session) != 0) {
        (void)sol_compilation_diagnostics_render_human(stderr, session);
    } else if (outcome != SOL_COMPILATION_SUCCEEDED) {
        fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
    }
    SolEntrypointView entry;
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        /* Reported above. */
    } else if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED
        || validated == NULL) {
        fputs("sol: validated compilation result is unavailable\n", stderr);
    } else if (!sol_validated_ir_entrypoint(validated, &entry)) {
        fprintf(stderr, "sol: build: %s: package declares no @entry function\n", path);
    } else if (!sol_wasm_cli_compile(validated, false, &program)) {
        /* Reported by the compile step. */
    } else if (!write_file(output, program->module.bytes, program->module.length)) {
        fprintf(stderr, "sol: build: cannot write '%s': %s\n", output, strerror(errno));
    } else {
        status = 0;
    }
    sol_wasm_cli_program_free(program);
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    return status;
}

#endif
