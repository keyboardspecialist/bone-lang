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

int sol_wasm_cli_build(int argc, char **argv, size_t call_depth_limit) {
    (void)argc;
    (void)argv;
    (void)call_depth_limit;
    (void)sol_wasm_cli_enabled("build");
    return 1;
}

bool sol_wasm_cli_compile(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, SolWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)program;
    return false;
}

bool sol_wasm_cli_compile_tests(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, SolWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)program;
    return false;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    (void)program;
}

bool sol_wasm_cli_run_test(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, size_t callable,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)callable;
    (void)request;
    (void)result;
    return false;
}

bool sol_wasm_cli_run_i64(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const int64_t *values, size_t count,
    const SolInterpreterRequest *budget, SolInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)values;
    (void)count;
    (void)budget;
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
    /* The callables the module exports: the entry point, or every test. */
    SolIrCallableId *entries;
    size_t entry_count;
    /* Describes the entry point; unused for a test program. */
    SolEntrypointView entry;
    /* The limit compiled into the module, used when a request sets none. */
    size_t call_depth_limit;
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

/* Compilation */

/* Takes ownership of entries; reports failures itself and returns NULL. */
static SolWasmCliProgram *compile_program(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, SolIrCallableId *entries, size_t entry_count) {
    SolWasmCliProgram *program = calloc(1, sizeof(*program));
    if (program == NULL || (entry_count != 0 && entries == NULL)) {
        fputs("sol: cannot prepare the Wasm backend\n", stderr);
        free(program);
        free(entries);
        return NULL;
    }
    program->entries = entries;
    program->entry_count = entry_count;
    program->call_depth_limit = call_depth_limit;
    (void)sol_validated_ir_entrypoint(validated, &program->entry);
    SolWasmEmitRequest request = {
        .ir = &validated->ir,
        .entries = entries,
        .entry_count = entry_count,
        .call_depth_limit = call_depth_limit,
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
    size_t call_depth_limit, SolWasmCliProgram **program) {
    SolEntrypointView entry;
    if (validated == NULL || program == NULL
        || !sol_validated_ir_entrypoint(validated, &entry)) return false;
    SolIrCallableId *entries = malloc(sizeof(*entries));
    if (entries != NULL) entries[0] = entry.callable;
    *program = compile_program(validated, json, call_depth_limit, entries, 1);
    return *program != NULL;
}

bool sol_wasm_cli_compile_tests(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, SolWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    const SolIr *ir = &validated->ir;
    size_t count = 0;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST) ++count;
    }
    /* One spare slot so a program without tests still has an array. */
    SolIrCallableId *entries = malloc((count + 1) * sizeof(*entries));
    size_t used = 0;
    for (size_t index = 0; entries != NULL && index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST) {
            entries[used++] = ir->definitions[index].callable;
        }
    }
    *program = compile_program(validated, json, call_depth_limit, entries, count);
    return *program != NULL;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    if (program == NULL) return;
    sol_wasm_module_free(&program->module);
    free(program->entries);
    free(program);
}

/* Host operations */

/*
 * The module's imports are served by the same registry grants the interpreter
 * dispatches to, so both back ends reach the application host through the
 * callbacks main.c registered. This is the Wasm-side counterpart of
 * host_registry_dispatch(): values are converted between the module's
 * representation and SolHostValue by the operation's IR types.
 */
typedef struct {
    const SolIr *ir;
    const SolHostRegistry *registry;
    /* Shared by all imports of one run; mirrors SolInterpreterLimits.host_calls. */
    size_t host_calls;
    size_t host_call_limit;
} HostState;

typedef struct {
    HostState *state;
    SolIrCallableId operation;
} HostImport;

static bool host_fail(SolWasmHostCall *call, SolInterpreterCode code, const char *message) {
    sol_wasm_host_fail(call, (int32_t)code, message, strlen(message));
    return false;
}

static bool host_invalid_value(SolWasmHostCall *call) {
    return host_fail(call, SOL_INTERPRETER_INTERNAL_INVARIANT,
        "the Wasm module passed an invalid value to a host operation");
}

static void host_value_release(SolHostValue *value) {
    if ((value->kind == SOL_HOST_VALUE_OPTION || value->kind == SOL_HOST_VALUE_RESULT)
        && value->as.sum.value != NULL) {
        host_value_release((SolHostValue *)value->as.sum.value);
        free((SolHostValue *)value->as.sum.value);
    }
    memset(value, 0, sizeof(*value));
}

static bool guest_slot(const uint8_t *memory, size_t size, int64_t object, size_t slot,
    int64_t *value) {
    uint64_t address = (uint64_t)object;
    if (address > size || size - address < 8 * (slot + 1)) return false;
    uint64_t bits = 0;
    for (size_t byte = 0; byte < 8; ++byte) {
        bits |= (uint64_t)memory[address + 8 * slot + byte] << (8 * byte);
    }
    *value = (int64_t)bits;
    return true;
}

/* A borrowed host view of a guest value; text bytes stay in guest memory. */
static bool guest_to_host(const SolIr *ir, SolIrTypeId type_id, int64_t value,
    const uint8_t *memory, size_t size, SolHostValue *output) {
    const SolIrType *type = &ir->types[type_id];
    memset(output, 0, sizeof(*output));
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
            output->kind = SOL_HOST_VALUE_INT64;
            output->as.integer = value;
            return true;
        case SOL_IR_TYPE_BOOL:
            output->kind = SOL_HOST_VALUE_BOOL;
            output->as.boolean = value != 0;
            return true;
        case SOL_IR_TYPE_UNIT:
            output->kind = SOL_HOST_VALUE_UNIT;
            return true;
        case SOL_IR_TYPE_TEXT: {
            int64_t length;
            if (!guest_slot(memory, size, value, 0, &length)
                || (uint64_t)length > size - (uint64_t)value - 8) return false;
            output->kind = SOL_HOST_VALUE_TEXT;
            output->as.text.bytes = (const char *)memory + value + 8;
            output->as.text.length = (size_t)length;
            return true;
        }
        case SOL_IR_TYPE_OPTION:
        case SOL_IR_TYPE_RESULT: {
            bool option = type->kind == SOL_IR_TYPE_OPTION;
            int64_t tag;
            int64_t payload;
            if (!guest_slot(memory, size, value, 0, &tag) || (tag != 0 && tag != 1)) return false;
            output->kind = option ? SOL_HOST_VALUE_OPTION : SOL_HOST_VALUE_RESULT;
            output->as.sum.is_error = !option && tag == 1;
            if (option && tag == 0) return true;
            SolHostValue *inner = calloc(1, sizeof(*inner));
            if (inner == NULL || !guest_slot(memory, size, value, 1, &payload)
                || !guest_to_host(ir, ir->type_ids[type->argument_offset
                        + (option ? 0 : (size_t)tag)], payload, memory, size, inner)) {
                free(inner);
                return false;
            }
            output->as.sum.value = inner;
            return true;
        }
        default:
            return false;
    }
}

static bool guest_object(SolWasmHostCall *call, const int64_t *slots, size_t count,
    int64_t *object) {
    uint8_t *memory;
    size_t size;
    if (!sol_wasm_host_alloc(call, 8 * count, object)
        || !sol_wasm_host_memory(call, &memory, &size)
        || (uint64_t)*object > size || size - (uint64_t)*object < 8 * count) return false;
    for (size_t slot = 0; slot < count; ++slot) {
        for (size_t byte = 0; byte < 8; ++byte) {
            memory[(uint64_t)*object + 8 * slot + byte]
                = (uint8_t)((uint64_t)slots[slot] >> (8 * byte));
        }
    }
    return true;
}

/* Builds the guest value for a host result; false when it does not fit the type. */
static bool host_to_guest(const SolIr *ir, SolIrTypeId type_id, const SolHostValue *value,
    SolWasmHostCall *call, int64_t *output) {
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
            *output = value->as.integer;
            return value->kind == SOL_HOST_VALUE_INT64;
        case SOL_IR_TYPE_BOOL:
            *output = value->as.boolean ? 1 : 0;
            return value->kind == SOL_HOST_VALUE_BOOL;
        case SOL_IR_TYPE_UNIT:
            *output = 0;
            return value->kind == SOL_HOST_VALUE_UNIT;
        case SOL_IR_TYPE_TEXT: {
            if (value->kind != SOL_HOST_VALUE_TEXT
                || (value->as.text.length != 0 && value->as.text.bytes == NULL)) return false;
            /* The bytes may live in guest memory, which allocation can move. */
            size_t length = value->as.text.length;
            char *copy = malloc(length == 0 ? 1 : length);
            if (copy == NULL) return false;
            if (length != 0) memcpy(copy, value->as.text.bytes, length);
            uint8_t *memory;
            size_t size;
            int64_t header = (int64_t)length;
            bool built = sol_wasm_host_alloc(call, 8 + length, output)
                && sol_wasm_host_memory(call, &memory, &size)
                && (uint64_t)*output <= size && size - (uint64_t)*output >= 8 + length;
            if (built) {
                for (size_t byte = 0; byte < 8; ++byte) {
                    memory[(uint64_t)*output + byte]
                        = (uint8_t)((uint64_t)header >> (8 * byte));
                }
                if (length != 0) memcpy(memory + (uint64_t)*output + 8, copy, length);
            }
            free(copy);
            return built;
        }
        case SOL_IR_TYPE_OPTION:
        case SOL_IR_TYPE_RESULT: {
            bool option = type->kind == SOL_IR_TYPE_OPTION;
            if (value->kind != (option ? SOL_HOST_VALUE_OPTION : SOL_HOST_VALUE_RESULT)
                || (option && value->as.sum.is_error)
                || (!option && value->as.sum.value == NULL)) return false;
            int64_t slots[2] = {0, 0};
            if (value->as.sum.value == NULL) return guest_object(call, slots, 1, output);
            slots[0] = option || value->as.sum.is_error ? 1 : 0;
            return host_to_guest(ir, ir->type_ids[type->argument_offset
                    + (option ? 0 : (size_t)slots[0])], value->as.sum.value, call, &slots[1])
                && guest_object(call, slots, 2, output);
        }
        default:
            return false;
    }
}

static const SolHostGrant *host_grant(const SolHostRegistry *registry, int64_t handle,
    SolIrCallableId operation) {
    /* Capability handles are the entry's parameter positions, counted from 1. */
    if (handle < 1 || (uint64_t)handle > registry->root_count) return NULL;
    for (size_t index = 0; index < registry->grant_count; ++index) {
        if (registry->grants[index].parameter == (size_t)handle - 1
            && registry->grants[index].callable == operation) return &registry->grants[index];
    }
    return NULL;
}

static bool host_import(void *context, SolWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const HostImport *import = context;
    HostState *state = import->state;
    const SolIr *ir = state->ir;
    const SolIrCallable *operation = &ir->callables[import->operation];
    char message[192];
    const SolHostGrant *grant = argument_count == operation->parameters.count + 1
        ? host_grant(state->registry, arguments[0], import->operation) : NULL;
    if (grant == NULL) {
        (void)snprintf(message, sizeof(message),
            "capability operation '%s' is not allowed for this root", operation->name);
        return host_fail(call, SOL_INTERPRETER_UNBOUND_OPERATION, message);
    }
    if (state->host_calls >= state->host_call_limit) {
        return host_fail(call, SOL_INTERPRETER_HOST_CALL_LIMIT, "host call limit exceeded");
    }
    ++state->host_calls;

    size_t count = operation->parameters.count;
    SolHostValue *views = count == 0 ? NULL : calloc(count, sizeof(*views));
    uint8_t *memory;
    size_t size;
    bool viewed = (count == 0 || views != NULL) && sol_wasm_host_memory(call, &memory, &size);
    for (size_t index = 0; viewed && index < count; ++index) {
        SolIrLocalId local = ir->roots[operation->parameters.offset + index];
        viewed = guest_to_host(ir, ir->locals[local].type, arguments[index + 1],
            memory, size, &views[index]);
    }
    bool completed = false;
    if (!viewed) {
        (void)host_invalid_value(call);
    } else {
        SolHostValue host_result = {0};
        SolInterpreterHostFailure failure = {0};
        if (!grant->callback(grant->context, views, count, &host_result, &failure)) {
            /* The same wording rules as the interpreter's invoke_operation(). */
            if (failure.length > sizeof(failure.bytes)) {
                (void)host_fail(call, SOL_INTERPRETER_HOST_ERROR,
                    "host operation returned an invalid failure length");
            } else if (failure.length == 0) {
                (void)host_fail(call, SOL_INTERPRETER_HOST_ERROR, "host operation failed");
            } else if (memchr(failure.bytes, '\0', failure.length) != NULL) {
                (void)host_fail(call, SOL_INTERPRETER_HOST_ERROR,
                    "host operation returned invalid failure text");
            } else {
                sol_wasm_host_fail(call, (int32_t)SOL_INTERPRETER_HOST_ERROR,
                    failure.bytes, failure.length);
            }
        } else if (!host_to_guest(ir, operation->result, &host_result, call, result)) {
            (void)host_fail(call, SOL_INTERPRETER_TYPE_INVARIANT,
                "host operation result does not match its IR type");
        } else {
            completed = true;
        }
    }
    for (size_t index = 0; views != NULL && index < count; ++index) {
        host_value_release(&views[index]);
    }
    free(views);
    return completed;
}

/* Execution */

/* Same file, line and column attribution as the interpreter's diagnostic(). */
static void locate(const SolIr *ir, SolSpan span, SolInterpreterDiagnostic *diagnostic) {
    const char *file = ir->source_path;
    size_t file_start = 0;
    diagnostic->span = span;
    diagnostic->file_offset = span.start;
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (span.start >= ir->files[index].aggregate_start
            && span.start <= ir->files[index].aggregate_end) {
            file = ir->files[index].path;
            file_start = ir->files[index].aggregate_start;
            diagnostic->file_offset = span.start - file_start;
            break;
        }
    }
    if (ir->source_bytes != NULL && span.start <= ir->source_length) {
        /* Same line rules as sol_source_position: LF, CR, or CRLF. */
        size_t line_start = file_start;
        diagnostic->line = 1;
        for (size_t index = file_start; index < span.start; ++index) {
            char byte = ir->source_bytes[index];
            if (byte == '\r' && index + 1 < span.start
                && ir->source_bytes[index + 1] == '\n') ++index;
            if (byte == '\r' || byte == '\n') {
                ++diagnostic->line;
                line_start = index + 1;
            }
        }
        diagnostic->column = span.start - line_start + 1;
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
 * Engine fuel granted per interpreter step. Fuel counts Wasm instructions, and
 * compiled Sol runs about five to eleven of them per interpreter step, so this
 * rate lets a program that fits a step budget in the interpreter fit it here
 * too while still stopping a runaway loop.
 */
#define FUEL_PER_STEP 16u

/*
 * Runs the compiled entry and translates the outcome into the interpreter's
 * result shape: a value, or a diagnostic with the failure's code, location
 * and message. Of the limits, the call depth is enforced by the module and
 * the step count by engine fuel; all-zero limits leave both to the module.
 */
static bool execute(const SolWasmCliProgram *program, const SolValidatedIr *validated,
    const SolHostRegistry *registry, size_t entry, const int64_t *arguments,
    size_t argument_count, const SolInterpreterLimits *limits,
    SolInterpreterResult *result) {
    const SolIr *ir = &validated->ir;
    const SolIrCallable *callable = &ir->callables[program->entries[entry]];
    SolSpan entry_span = callable->span;
    SolIrTypeKind result_kind = ir->types[callable->result].kind;
    static const SolInterpreterLimits unset;
    bool limited = limits != NULL && memcmp(limits, &unset, sizeof(unset)) != 0;
    size_t call_depth = limited ? limits->call_depth : program->call_depth_limit;
    /* One frame per level of Sol call depth, plus the entry wrapper and the
       runtime routines the innermost function may be inside. */
    size_t frames = call_depth > SIZE_MAX - 8 ? SIZE_MAX : call_depth + 8;
    HostState state = {
        .ir = ir,
        .registry = registry,
        .host_call_limit = limited ? limits->host_calls : SIZE_MAX,
    };
    size_t import_count = program->module.import_count;
    HostImport *contexts = import_count == 0 ? NULL : calloc(import_count, sizeof(*contexts));
    SolWasmHostImport *imports = import_count == 0 ? NULL
        : calloc(import_count, sizeof(*imports));
    if (import_count != 0 && (contexts == NULL || imports == NULL || registry == NULL)) {
        free(contexts);
        free(imports);
        return reject(result, "cannot prepare the Wasm host operations");
    }
    for (size_t index = 0; index < import_count; ++index) {
        contexts[index] = (HostImport){
            .state = &state, .operation = program->module.imports[index].operation,
        };
        imports[index] = (SolWasmHostImport){
            .name = program->module.imports[index].name,
            .parameter_count = program->module.imports[index].parameter_count,
            .function = host_import,
            .context = &contexts[index],
        };
    }
    SolWasmHostRequest request = {
        .bytes = program->module.bytes,
        .length = program->module.length,
        .entry = program->module.exports[entry],
        .arguments = arguments,
        .argument_count = argument_count,
        .imports = imports,
        .import_count = import_count,
        .call_depth_limit = call_depth,
        .fuel = !limited ? 0 : limits->steps > UINT64_MAX / FUEL_PER_STEP
            ? UINT64_MAX : (uint64_t)limits->steps * FUEL_PER_STEP,
        .stack_bytes = frames > (SIZE_MAX - 65536) / program->module.frame_bytes
            ? SIZE_MAX : frames * program->module.frame_bytes + 65536,
    };
    SolWasmHostOutcome outcome;
    (void)sol_wasm_host_run(&request, &outcome);
    bool returned = outcome.status == SOL_WASM_HOST_RETURNED;
    if (returned && result_kind == SOL_IR_TYPE_UNIT) {
        (void)sol_interpreter_value_unit(&result->value);
    } else if (returned && result_kind == SOL_IR_TYPE_BOOL) {
        (void)sol_interpreter_value_bool(&result->value, outcome.value != 0);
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
    } else if (outcome.status == SOL_WASM_HOST_OUT_OF_FUEL) {
        /* Fuel counts Wasm instructions, not interpreter steps, and the engine
           does not say where it ran out; the entry stands in for the location. */
        result->diagnostic.code = SOL_INTERPRETER_STEP_LIMIT;
        locate(ir, entry_span, &result->diagnostic);
        (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
            "step limit exceeded");
    } else {
        result->diagnostic.code = SOL_INTERPRETER_INTERNAL_INVARIANT;
        locate(ir, entry_span, &result->diagnostic);
        (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
            "Wasm backend: %s", outcome.error);
    }
    sol_wasm_host_outcome_free(&outcome);
    free(imports);
    free(contexts);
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
    const SolInterpreterRequest *budget, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (program == NULL || validated == NULL || values == NULL || count < 1 || count > 2
        || !sol_ir_entry_is_owned_i64_scalars(&validated->ir, program->entry.callable)
        || program->entry.parameter_count != count
        || !scalar_entry_effects_supported(&validated->ir,
            &validated->ir.callables[program->entry.callable])) {
        return reject(result, "entrypoint requires one or two owned Int64 parameters matching the supplied values and no effects or only an unqualified, authority-free panic");
    }
    return execute(program, validated, NULL, 0, values, count,
        budget == NULL ? NULL : &budget->limits, result);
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

    /* Each capability parameter receives its handle: its position, from 1. */
    int64_t handles[SOL_HOST_ROOT_LIMIT];
    size_t count = program->entry.parameter_count;
    if (count > SOL_HOST_ROOT_LIMIT) {
        return reject(result, "entrypoint host registry root count mismatch");
    }
    for (size_t index = 0; index < count; ++index) handles[index] = (int64_t)index + 1;
    return execute(program, validated, registry, 0, handles, count, &request->limits,
        result);
}

bool sol_wasm_cli_run_test(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, size_t callable,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    for (size_t index = 0; program != NULL && validated != NULL && request != NULL
        && index < program->entry_count; ++index) {
        if (program->entries[index] != callable) continue;
        return execute(program, validated, NULL, index, NULL, 0, &request->limits, result);
    }
    return reject(result, "test request must select a test callable");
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

int sol_wasm_cli_build(int argc, char **argv, size_t call_depth_limit) {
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
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolValidatedIr *validated = NULL;
    SolWasmCliProgram *program = NULL;
    int status = 1;
    if (outcome == SOL_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
    } else if (outcome != SOL_COMPILATION_SUCCEEDED
        || sol_compilation_diagnostic_count(session) != 0) {
        (void)sol_compilation_diagnostics_render_human(stderr, session);
        const char *limit = sol_compilation_resource_limit(session);
        if (limit != NULL) {
            fprintf(stderr, "sol: compilation stopped at a compiler resource limit: %s\n",
                limit);
        } else if (outcome != SOL_COMPILATION_SUCCEEDED
            && sol_compilation_diagnostic_count(session) == 0) {
            fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        }
    }
    SolEntrypointView entry;
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        /* Reported above. */
    } else if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED
        || validated == NULL) {
        fputs("sol: validated compilation result is unavailable\n", stderr);
    } else if (!sol_validated_ir_entrypoint(validated, &entry)) {
        fprintf(stderr, "sol: build: %s: package declares no @entry function\n", path);
    } else if (!sol_wasm_cli_compile(validated, false, call_depth_limit, &program)) {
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
