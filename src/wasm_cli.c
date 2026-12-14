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
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)optimize;
    (void)program;
    return false;
}

bool sol_wasm_cli_compile_tests(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)optimize;
    (void)program;
    return false;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    (void)program;
}

bool sol_wasm_cli_run_test(SolWasmCliProgram *program,
    const SolValidatedIr *validated, size_t callable,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)callable;
    (void)request;
    (void)result;
    return false;
}

bool sol_wasm_cli_is_module(const char *path) {
    size_t length = strlen(path);
    return length > 5 && strcmp(path + length - 5, ".wasm") == 0;
}

bool sol_wasm_cli_open_module(const char *path, SolWasmCliProgram **program,
    SolWasmCliSource *source, const char **reason) {
    (void)path;
    (void)program;
    (void)source;
    *reason = "running a built module needs the Wasm backend (SOL_ENABLE_WASM_BACKEND=OFF)";
    return false;
}

void sol_wasm_cli_source_free(SolWasmCliSource *source) {
    (void)source;
}

bool sol_wasm_cli_bind_module(SolWasmCliProgram *program, const SolValidatedIr *validated) {
    (void)program;
    (void)validated;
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

#include "wasm_emit_loader.h"

#include "host_internal.h"
#include "validated_ir_internal.h"

#include <errno.h>
#include <limits.h>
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
    /* Opened by the first test run and reused by the others. */
    SolWasmHostInstance *instance;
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
    size_t call_depth_limit, bool optimize, SolIrCallableId *entries, size_t entry_count) {
    if (!sol_wasm_emitter_load()) {
        free(entries);
        return NULL;
    }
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
        .optimize = optimize,
    };
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    bool emitted = sol_wasm_emitter_emit(&request, &program->module, &diagnostics);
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
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    SolEntrypointView entry;
    if (validated == NULL || program == NULL
        || !sol_validated_ir_entrypoint(validated, &entry)) return false;
    SolIrCallableId *entries = malloc(sizeof(*entries));
    if (entries != NULL) entries[0] = entry.callable;
    *program = compile_program(validated, json, call_depth_limit, optimize, entries, 1);
    return *program != NULL;
}

bool sol_wasm_cli_compile_tests(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    const SolIr *ir = &validated->ir;
    size_t count = 0;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) ++count;
    }
    /* One spare slot so a program without tests still has an array. */
    SolIrCallableId *entries = malloc((count + 1) * sizeof(*entries));
    size_t used = 0;
    for (size_t index = 0; entries != NULL && index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) {
            entries[used++] = ir->definitions[index].callable;
        }
    }
    *program = compile_program(validated, json, call_depth_limit, optimize, entries, count);
    return *program != NULL;
}

/* A module is plain allocated memory, whether emitted or read from a file. */
static void module_free(SolWasmModule *module) {
    for (size_t index = 0; index < module->import_count; ++index) {
        free(module->imports[index].name);
    }
    free(module->imports);
    for (size_t index = 0; index < module->export_count; ++index) {
        free(module->exports[index]);
    }
    free(module->exports);
    free(module->bytes);
    memset(module, 0, sizeof(*module));
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    if (program == NULL) return;
    sol_wasm_host_close(program->instance);
    module_free(&program->module);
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
    if (value->kind == SOL_HOST_VALUE_OPTION && value->as.option.value != NULL) {
        host_value_release((SolHostValue *)value->as.option.value);
        free((SolHostValue *)value->as.option.value);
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

/* The tag of one of the prelude Option's variants: its ordinal in the enum. */
static size_t option_tag(const SolIr *ir, const SolIrOption *option, SolIrVariantId variant) {
    return variant - ir->definitions[option->definition].variants.offset;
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
        case SOL_IR_TYPE_NOMINAL: {
            /* The prelude's Option<T> is an ordinary enum: `[tag][payload]`
               with the tag its variant's ordinal. */
            SolIrOption shape;
            SolIrTypeId payload_type = SOL_IR_NONE;
            if (!sol_ir_prelude_option(ir, &shape)
                || !sol_ir_type_option_payload(ir, type_id, &payload_type)) return false;
            int64_t tag;
            int64_t payload;
            if (!guest_slot(memory, size, value, 0, &tag) || (tag != 0 && tag != 1)) return false;
            output->kind = SOL_HOST_VALUE_OPTION;
            if ((size_t)tag == option_tag(ir, &shape, shape.none)) return true;
            SolHostValue *inner = calloc(1, sizeof(*inner));
            if (inner == NULL || !guest_slot(memory, size, value, 1, &payload)
                || !guest_to_host(ir, payload_type, payload, memory, size, inner)) {
                free(inner);
                return false;
            }
            output->as.option.value = inner;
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

static bool host_to_guest_text(const SolHostValue *value, SolWasmHostCall *call,
    int64_t *output) {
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
            memory[(uint64_t)*output + byte] = (uint8_t)((uint64_t)header >> (8 * byte));
        }
        if (length != 0) memcpy(memory + (uint64_t)*output + 8, copy, length);
    }
    free(copy);
    return built;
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
        case SOL_IR_TYPE_TEXT:
            return host_to_guest_text(value, call, output);
        case SOL_IR_TYPE_NOMINAL: {
            SolIrOption shape;
            SolIrTypeId payload_type = SOL_IR_NONE;
            if (!sol_ir_prelude_option(ir, &shape)
                || !sol_ir_type_option_payload(ir, type_id, &payload_type)
                || value->kind != SOL_HOST_VALUE_OPTION) return false;
            int64_t slots[2] = {0, 0};
            if (value->as.option.value == NULL) {
                slots[0] = (int64_t)option_tag(ir, &shape, shape.none);
                return guest_object(call, slots, 1, output);
            }
            slots[0] = (int64_t)option_tag(ir, &shape, shape.some);
            return host_to_guest(ir, payload_type, value->as.option.value, call, &slots[1])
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
    const SolHostGrant *grant = argument_count == operation->parameters.count + 1
        ? host_grant(state->registry, arguments[0], import->operation) : NULL;
    if (grant == NULL) {
#define UNBOUND_MESSAGE "capability operation '%s' is not allowed for this root"
        int length = snprintf(NULL, 0, UNBOUND_MESSAGE, operation->name);
        char *message = length < 0 ? NULL : malloc((size_t)length + 1);
        if (message == NULL) {
            return host_fail(call, SOL_INTERPRETER_UNBOUND_OPERATION,
                "capability operation is not allowed for this root");
        }
        (void)snprintf(message, (size_t)length + 1, UNBOUND_MESSAGE, operation->name);
#undef UNBOUND_MESSAGE
        (void)host_fail(call, SOL_INTERPRETER_UNBOUND_OPERATION, message);
        free(message);
        return false;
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
            size_t length = 0;
            const char *text = sol_interpreter_host_failure_message(&failure, &length);
            sol_wasm_host_fail(call, (int32_t)SOL_INTERPRETER_HOST_ERROR, text, length);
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

/*
 * Builds the guest value of an interpreter value, as the module lays values
 * out (docs/wasm-backend.md): a fresh list or map has no owner.
 */
static bool value_to_guest(const SolIr *ir, const SolInterpreterValue *value,
    SolWasmHostCall *call, int64_t *output) {
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INT64:
            *output = value->as.integer;
            return true;
        case SOL_INTERPRETER_VALUE_BOOL:
            *output = value->as.boolean ? 1 : 0;
            return true;
        case SOL_INTERPRETER_VALUE_UNIT:
            *output = 0;
            return true;
        case SOL_INTERPRETER_VALUE_TEXT: {
            SolHostValue text = {
                .kind = SOL_HOST_VALUE_TEXT,
                .as.text = {.bytes = value->as.text.bytes, .length = value->as.text.length},
            };
            return host_to_guest_text(&text, call, output);
        }
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return value_to_guest(ir, value->as.distinct.value, call, output);
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            bool enumeration = value->kind == SOL_INTERPRETER_VALUE_ENUM;
            bool collection = value->kind == SOL_INTERPRETER_VALUE_LIST
                || value->kind == SOL_INTERPRETER_VALUE_MAP;
            size_t items = !collection ? value->as.aggregate.field_count
                : value->kind == SOL_INTERPRETER_VALUE_MAP ? 2 * value->as.collection->count
                : value->as.collection->count;
            size_t header = enumeration ? 1 : collection ? 3 : 0;
            if (items > (SIZE_MAX / 8) - header) return false;
            int64_t *slots = malloc((header + items + 1) * sizeof(*slots));
            if (slots == NULL) return false;
            if (enumeration) {
                slots[0] = (int64_t)(value->as.aggregate.variant
                    - ir->definitions[value->as.aggregate.definition].variants.offset);
            } else if (collection) {
                slots[0] = 0;
                slots[1] = (int64_t)value->as.collection->count;
                slots[2] = (int64_t)value->as.collection->count;
            }
            const SolInterpreterValue *children = collection ? value->as.collection->items
                : value->as.aggregate.fields;
            bool built = true;
            for (size_t index = 0; built && index < items; ++index) {
                built = value_to_guest(ir, &children[index], call, &slots[header + index]);
            }
            built = built && guest_object(call, slots, header + items, output);
            free(slots);
            return built;
        }
        default:
            return false;
    }
}

/* The value of the entry's data parameter at the position the module asks for. */
static bool argument_import(void *context, SolWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const HostState *state = context;
    const SolHostRegistry *registry = state->registry;
    if (argument_count != 1 || registry == NULL || arguments[0] < 0
        || (uint64_t)arguments[0] >= registry->root_count
        || registry->roots[arguments[0]].capability != SOL_IR_NONE) {
        return host_invalid_value(call);
    }
    if (!value_to_guest(state->ir, &registry->roots[arguments[0]].input, call, result)) {
        return host_fail(call, SOL_INTERPRETER_VALUE_LIMIT,
            "cannot place the entry point's argument in the module's memory");
    }
    return true;
}

/* Execution */

static bool reject(SolInterpreterResult *result, const char *message) {
    result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
    sol_interpreter_diagnostic_message(&result->diagnostic, "%s", message);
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
 * With a non-null instance, the module is instantiated on the first call and
 * the instance is kept there for the next ones.
 */
static bool execute(const SolWasmCliProgram *program, SolWasmHostInstance **instance,
    const SolValidatedIr *validated,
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
        bool argument = program->module.imports[index].operation == SOL_IR_NONE;
        imports[index] = (SolWasmHostImport){
            .name = program->module.imports[index].name,
            .parameter_count = program->module.imports[index].parameter_count,
            .function = argument ? argument_import : host_import,
            .context = argument ? (void *)&state : (void *)&contexts[index],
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
    if (instance == NULL) {
        (void)sol_wasm_host_run(&request, &outcome);
    } else if (*instance != NULL || sol_wasm_host_open(&request, instance, &outcome)) {
        (void)sol_wasm_host_call(*instance, &request, &outcome);
    }
    bool returned = outcome.status == SOL_WASM_HOST_RETURNED;
    if (returned && result_kind == SOL_IR_TYPE_UNIT) {
        (void)sol_interpreter_value_unit(&result->value);
    } else if (returned && result_kind == SOL_IR_TYPE_BOOL) {
        (void)sol_interpreter_value_bool(&result->value, outcome.value != 0);
    } else if (returned) {
        (void)sol_interpreter_value_int64(&result->value, outcome.value);
    } else if (outcome.status == SOL_WASM_HOST_FAILED) {
        result->diagnostic.code = (SolInterpreterCode)outcome.failure_code;
        sol_interpreter_diagnostic_locate(ir,
            (SolSpan){outcome.failure_span_start, outcome.failure_span_end},
            &result->diagnostic);
        sol_interpreter_diagnostic_message(&result->diagnostic, "%.*s",
            outcome.failure_message_length > INT_MAX
                ? INT_MAX : (int)outcome.failure_message_length,
            outcome.failure_message == NULL ? "" : outcome.failure_message);
    } else if (outcome.status == SOL_WASM_HOST_OUT_OF_FUEL) {
        /* Fuel counts Wasm instructions, not interpreter steps, and the engine
           does not say where it ran out; the entry stands in for the location. */
        result->diagnostic.code = SOL_INTERPRETER_STEP_LIMIT;
        sol_interpreter_diagnostic_locate(ir, entry_span, &result->diagnostic);
        sol_interpreter_diagnostic_message(&result->diagnostic, "step limit exceeded");
    } else {
        result->diagnostic.code = SOL_INTERPRETER_INTERNAL_INVARIANT;
        sol_interpreter_diagnostic_locate(ir, entry_span, &result->diagnostic);
        sol_interpreter_diagnostic_message(&result->diagnostic, "Wasm backend: %s",
            outcome.error);
    }
    sol_wasm_host_outcome_free(&outcome);
    free(imports);
    free(contexts);
    return returned;
}

bool sol_wasm_cli_run_entrypoint(const SolWasmCliProgram *program,
    const SolValidatedIr *validated, const SolHostRegistry *registry,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (program == NULL || validated == NULL || registry == NULL || request == NULL) {
        return reject(result, "entrypoint execution requires a matching validated host registry");
    }
    /* The interpreter's admission: registry shape, roots and declared authority. */
    if (!sol_validated_ir_entrypoint_admit(validated, registry, result)) return false;

    /* Each capability parameter receives its handle: its position, from 1.
       The data parameters' values come through the argument import. */
    int64_t handles[SOL_HOST_ROOT_LIMIT];
    size_t count = 0;
    if (registry->root_count > SOL_HOST_ROOT_LIMIT) {
        return reject(result, "entrypoint host registry root count mismatch");
    }
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (registry->roots[index].capability != SOL_IR_NONE) {
            handles[count++] = (int64_t)index + 1;
        }
    }
    return execute(program, NULL, validated, registry, 0, handles, count, &request->limits,
        result);
}

bool sol_wasm_cli_run_test(SolWasmCliProgram *program,
    const SolValidatedIr *validated, size_t callable,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    for (size_t index = 0; program != NULL && validated != NULL && request != NULL
        && index < program->entry_count; ++index) {
        if (program->entries[index] != callable) continue;
        return execute(program, &program->instance, validated, NULL, index, NULL, 0,
            &request->limits, result);
    }
    return reject(result, "test request must select a test callable");
}

/* Built modules */

extern const char sol_build_id[];

#define SECTION_NAME "sol"
#define FORMAT_VERSION 1u

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool failed;
} Bytes;

static void bytes_put(Bytes *bytes, const void *data, size_t length) {
    if (bytes->failed) return;
    if (length > bytes->capacity - bytes->length) {
        size_t capacity = bytes->capacity == 0 ? 256 : bytes->capacity;
        while (length > capacity - bytes->length) {
            if (capacity > SIZE_MAX / 2) {
                bytes->failed = true;
                return;
            }
            capacity *= 2;
        }
        uint8_t *grown = realloc(bytes->data, capacity);
        if (grown == NULL) {
            bytes->failed = true;
            return;
        }
        bytes->data = grown;
        bytes->capacity = capacity;
    }
    if (length != 0) memcpy(bytes->data + bytes->length, data, length);
    bytes->length += length;
}

static void bytes_u64(Bytes *bytes, uint64_t value) {
    uint8_t encoded[8];
    for (size_t index = 0; index < 8; ++index) {
        encoded[index] = (uint8_t)(value >> (8 * index));
    }
    bytes_put(bytes, encoded, sizeof(encoded));
}

static void bytes_text(Bytes *bytes, const char *text, size_t length) {
    bytes_u64(bytes, length);
    bytes_put(bytes, text, length);
}

/* Unsigned LEB128, as the Wasm binary format writes sizes. */
static void bytes_leb(Bytes *bytes, size_t value) {
    do {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        if (value != 0) byte = (uint8_t)(byte | 0x80);
        bytes_put(bytes, &byte, 1);
    } while (value != 0);
}

/* The module's bytes followed by the "sol" custom section. */
static bool built_module_bytes(const SolWasmCliProgram *program,
    const SolWasmCliSource *source, Bytes *out) {
    Bytes payload = {0};
    uint8_t version = FORMAT_VERSION;
    bytes_put(&payload, &version, 1);
    bytes_text(&payload, sol_build_id, strlen(sol_build_id));
    bytes_u64(&payload, program->call_depth_limit);
    bytes_u64(&payload, program->module.frame_bytes);
    const char *entry = program->module.export_count == 1 ? program->module.exports[0] : "";
    bytes_text(&payload, entry, strlen(entry));
    bytes_u64(&payload, program->module.import_count);
    for (size_t index = 0; index < program->module.import_count; ++index) {
        const SolWasmImport *import = &program->module.imports[index];
        bytes_u64(&payload, import->operation == SOL_IR_NONE ? UINT64_MAX : import->operation);
        bytes_u64(&payload, import->parameter_count);
        bytes_text(&payload, import->name, strlen(import->name));
    }
    bytes_text(&payload, source->root, strlen(source->root));
    uint8_t directory = source->is_directory ? 1u : 0u;
    bytes_put(&payload, &directory, 1);
    bytes_u64(&payload, source->count);
    for (size_t index = 0; index < source->count; ++index) {
        bytes_text(&payload, source->paths[index], strlen(source->paths[index]));
        bytes_text(&payload, source->texts[index], strlen(source->texts[index]));
    }
    bytes_put(out, program->module.bytes, program->module.length);
    uint8_t custom = 0;
    bytes_put(out, &custom, 1);
    size_t name_length = strlen(SECTION_NAME);
    Bytes size = {0};
    bytes_leb(&size, name_length);
    bytes_leb(out, size.length + name_length + payload.length);
    bytes_put(out, size.data, size.length);
    bytes_put(out, SECTION_NAME, name_length);
    bytes_put(out, payload.data, payload.length);
    bool written = !payload.failed && !size.failed && !out->failed;
    free(payload.data);
    free(size.data);
    return written;
}

typedef struct {
    const uint8_t *data;
    size_t length;
    size_t offset;
    bool failed;
} Reader;

static bool reader_take(Reader *reader, size_t length, const uint8_t **data) {
    if (reader->failed || length > reader->length - reader->offset) {
        reader->failed = true;
        return false;
    }
    *data = reader->data + reader->offset;
    reader->offset += length;
    return true;
}

static uint64_t reader_u64(Reader *reader) {
    const uint8_t *data;
    if (!reader_take(reader, 8, &data)) return 0;
    uint64_t value = 0;
    for (size_t index = 0; index < 8; ++index) value |= (uint64_t)data[index] << (8 * index);
    return value;
}

static size_t reader_leb(Reader *reader) {
    size_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 7) {
        const uint8_t *byte;
        if (!reader_take(reader, 1, &byte)) return 0;
        value |= (size_t)(*byte & 0x7f) << shift;
        if ((*byte & 0x80) == 0) return value;
    }
    reader->failed = true;
    return 0;
}

/* An owned, NUL-terminated copy of the next text. */
static char *reader_text(Reader *reader) {
    uint64_t length = reader_u64(reader);
    const uint8_t *data;
    if (length >= SIZE_MAX || !reader_take(reader, (size_t)length, &data)) return NULL;
    char *text = malloc((size_t)length + 1);
    if (text == NULL) {
        reader->failed = true;
        return NULL;
    }
    memcpy(text, data, (size_t)length);
    text[length] = '\0';
    return text;
}

static bool read_file(const char *path, uint8_t **bytes, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    Bytes read = {0};
    uint8_t chunk[65536];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), file)) != 0) bytes_put(&read, chunk, got);
    bool complete = !ferror(file) && !read.failed;
    fclose(file);
    if (!complete) {
        free(read.data);
        return false;
    }
    *bytes = read.data;
    *length = read.length;
    return true;
}

bool sol_wasm_cli_is_module(const char *path) {
    size_t length = strlen(path);
    return length > 5 && strcmp(path + length - 5, ".wasm") == 0;
}

static char *copy_text(const char *text, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

/* Copies the package a compiled session loaded; false when memory runs out. */
static bool copy_package(const SolCompilationSession *session, SolWasmCliSource *source) {
    const char *root;
    size_t count;
    if (!sol_compilation_package(session, &root, &source->is_directory, &count)) return false;
    source->root = copy_text(root, strlen(root));
    source->paths = calloc(count == 0 ? 1 : count, sizeof(*source->paths));
    source->texts = calloc(count == 0 ? 1 : count, sizeof(*source->texts));
    if (source->root == NULL || source->paths == NULL || source->texts == NULL) return false;
    source->count = count;
    for (size_t index = 0; index < count; ++index) {
        const char *path;
        const char *text;
        size_t length;
        if (!sol_compilation_package_file(session, index, &path, &text, &length)) return false;
        source->paths[index] = copy_text(path, strlen(path));
        source->texts[index] = copy_text(text, length);
        if (source->paths[index] == NULL || source->texts[index] == NULL) return false;
    }
    return true;
}

void sol_wasm_cli_source_free(SolWasmCliSource *source) {
    if (source == NULL) return;
    for (size_t index = 0; index < source->count; ++index) {
        if (source->paths != NULL) free(source->paths[index]);
        if (source->texts != NULL) free(source->texts[index]);
    }
    free(source->paths);
    free(source->texts);
    free(source->root);
    memset(source, 0, sizeof(*source));
}

/* Reads the "sol" section's payload into program and source. */
static const char *read_section(Reader *reader, SolWasmCliProgram *program,
    SolWasmCliSource *source) {
    const uint8_t *version;
    if (!reader_take(reader, 1, &version) || *version != FORMAT_VERSION) {
        return "the module was written by a different version of sol build";
    }
    char *build = reader_text(reader);
    bool same = build != NULL && strcmp(build, sol_build_id) == 0;
    free(build);
    if (!same) return "the module was built by a different sol; build it again";
    uint64_t depth = reader_u64(reader);
    uint64_t frame = reader_u64(reader);
    program->call_depth_limit = depth > SIZE_MAX ? SIZE_MAX : (size_t)depth;
    program->module.frame_bytes = frame == 0 || frame > SIZE_MAX ? 1 : (size_t)frame;
    program->module.exports = calloc(1, sizeof(*program->module.exports));
    if (program->module.exports == NULL) return "out of memory";
    program->module.exports[0] = reader_text(reader);
    program->module.export_count = program->module.exports[0] != NULL ? 1 : 0;
    uint64_t imports = reader_u64(reader);
    if (reader->failed || imports > reader->length) return "the module's sol section is malformed";
    program->module.imports = imports == 0 ? NULL
        : calloc((size_t)imports, sizeof(*program->module.imports));
    if (imports != 0 && program->module.imports == NULL) return "out of memory";
    for (size_t index = 0; index < imports && !reader->failed; ++index) {
        SolWasmImport *import = &program->module.imports[index];
        uint64_t operation = reader_u64(reader);
        import->operation = operation == UINT64_MAX || operation > SIZE_MAX
            ? SOL_IR_NONE : (size_t)operation;
        uint64_t parameters = reader_u64(reader);
        import->parameter_count = parameters > SIZE_MAX ? SIZE_MAX : (size_t)parameters;
        import->name = reader_text(reader);
        program->module.import_count = index + 1;
    }
    source->root = reader_text(reader);
    const uint8_t *directory;
    if (reader_take(reader, 1, &directory)) source->is_directory = *directory != 0;
    uint64_t files = reader_u64(reader);
    if (reader->failed || files == 0 || files > reader->length) {
        return "the module's sol section is malformed";
    }
    source->paths = calloc((size_t)files, sizeof(*source->paths));
    source->texts = calloc((size_t)files, sizeof(*source->texts));
    if (source->paths == NULL || source->texts == NULL) return "out of memory";
    source->count = (size_t)files;
    for (size_t index = 0; index < source->count && !reader->failed; ++index) {
        source->paths[index] = reader_text(reader);
        source->texts[index] = reader_text(reader);
    }
    if (reader->failed || reader->offset != reader->length) {
        return "the module's sol section is malformed";
    }
    return NULL;
}

bool sol_wasm_cli_open_module(const char *path, SolWasmCliProgram **program,
    SolWasmCliSource *source, const char **reason) {
    *program = NULL;
    memset(source, 0, sizeof(*source));
    uint8_t *bytes = NULL;
    size_t length = 0;
    if (!read_file(path, &bytes, &length)) {
        *reason = "cannot read the module";
        return false;
    }
    /* Walk the sections for the last "sol" custom section. */
    static const uint8_t header[8] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    Reader walker = {.data = bytes, .length = length, .offset = sizeof(header)};
    const uint8_t *section = NULL;
    size_t section_length = 0;
    if (length < sizeof(header) || memcmp(bytes, header, sizeof(header)) != 0) {
        walker.failed = true;
    }
    while (!walker.failed && walker.offset < walker.length) {
        const uint8_t *id;
        if (!reader_take(&walker, 1, &id)) break;
        size_t size = reader_leb(&walker);
        const uint8_t *contents;
        if (!reader_take(&walker, size, &contents)) break;
        if (*id != 0) continue;
        Reader named = {.data = contents, .length = size};
        size_t name_length = reader_leb(&named);
        const uint8_t *name;
        if (reader_take(&named, name_length, &name) && name_length == strlen(SECTION_NAME)
            && memcmp(name, SECTION_NAME, name_length) == 0) {
            section = contents + named.offset;
            section_length = size - named.offset;
        }
    }
    if (walker.failed) {
        free(bytes);
        *reason = "the file is not a WebAssembly module";
        return false;
    }
    if (section == NULL) {
        free(bytes);
        *reason = "the module was not built by sol build";
        return false;
    }
    SolWasmCliProgram *loaded = calloc(1, sizeof(*loaded));
    if (loaded == NULL) {
        free(bytes);
        *reason = "out of memory";
        return false;
    }
    Reader reader = {.data = section, .length = section_length};
    const char *failure = read_section(&reader, loaded, source);
    loaded->module.bytes = bytes;
    loaded->module.length = length;
    if (failure != NULL) {
        sol_wasm_cli_program_free(loaded);
        sol_wasm_cli_source_free(source);
        *reason = failure;
        return false;
    }
    *program = loaded;
    return true;
}

bool sol_wasm_cli_bind_module(SolWasmCliProgram *program, const SolValidatedIr *validated) {
    if (program == NULL || validated == NULL || program->module.export_count != 1
        || !sol_validated_ir_entrypoint(validated, &program->entry)
        || strcmp(program->entry.name, program->module.exports[0]) != 0) return false;
    program->entries = malloc(sizeof(*program->entries));
    if (program->entries == NULL) return false;
    program->entries[0] = program->entry.callable;
    program->entry_count = 1;
    return true;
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
    /* `-O` may appear anywhere; the rest is `<path> -o <out.wasm>`. */
    bool optimize = false;
    const char *operands[3] = {NULL, NULL, NULL};
    int operand_count = 0;
    bool usable = true;
    for (int index = 2; index < argc && usable; ++index) {
        if (strcmp(argv[index], "-O") == 0 && !optimize) optimize = true;
        else if (operand_count < 3) operands[operand_count++] = argv[index];
        else usable = false;
    }
    if (!usable || operand_count != 3 || operands[0][0] == '\0' || operands[0][0] == '-'
        || strcmp(operands[1], "-o") != 0 || operands[2][0] == '\0') {
        fputs("usage: sol build [-O] <file.sol|package-directory> -o <out.wasm>\n", stderr);
        return 2;
    }
    const char *path = operands[0];
    const char *output = operands[2];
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
    SolWasmCliSource source = {0};
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        /* Reported above. */
    } else if (!copy_package(session, &source)) {
        fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
    } else if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED
        || validated == NULL) {
        fputs("sol: validated compilation result is unavailable\n", stderr);
    } else if (!sol_validated_ir_entrypoint(validated, &entry)) {
        fprintf(stderr, "sol: build: %s: package declares no @entry function\n", path);
    } else if (!sol_wasm_cli_compile(validated, false, call_depth_limit, optimize, &program)) {
        /* Reported by the compile step. */
    } else {
        Bytes built = {0};
        if (!built_module_bytes(program, &source, &built)) {
            fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        } else if (!write_file(output, built.data, built.length)) {
            fprintf(stderr, "sol: build: cannot write '%s': %s\n", output, strerror(errno));
        } else {
            status = 0;
        }
        free(built.data);
    }
    sol_wasm_cli_program_free(program);
    sol_wasm_cli_source_free(&source);
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    return status;
}

#endif
