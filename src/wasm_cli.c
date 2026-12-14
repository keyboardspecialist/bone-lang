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
    const char **reason) {
    (void)path;
    (void)program;
    *reason = "running a built module needs the Wasm backend (SOL_ENABLE_WASM_BACKEND=OFF)";
    return false;
}

const char *sol_wasm_cli_program_path(const SolWasmCliProgram *program) {
    (void)program;
    return "";
}

bool sol_wasm_cli_returns_status(const SolWasmCliProgram *program) {
    (void)program;
    return false;
}

SolArgumentsOutcome sol_wasm_cli_run_entrypoint(const SolWasmCliProgram *program,
    const SolWasmCliHost *host, const char *const *arguments, size_t argument_count,
    const SolInterpreterLimits *limits, SolInterpreterResult *result, bool *returned,
    char *error, size_t capacity) {
    (void)program;
    (void)host;
    (void)arguments;
    (void)argument_count;
    (void)limits;
    (void)result;
    (void)returned;
    (void)error;
    (void)capacity;
    return SOL_ARGUMENTS_EXHAUSTED;
}

#else

#include "sol/package.h"
#include "sol/wasm_emit.h"
#include "sol/wasm_host.h"

#include "wasm_emit_loader.h"

#include "program_description.h"
#include "validated_ir_internal.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#define SECTION_NAME "sol"

struct SolWasmCliProgram {
    uint8_t *bytes;
    size_t length;
    SolProgramDescription description;
    /* A module of tests: the callables it exports and their export names. */
    SolIrCallableId *entries;
    char **exports;
    size_t entry_count;
    /* The limit compiled into a module of tests, used when a request sets none. */
    size_t call_depth_limit;
    /* Opened by the first test run and reused by the others. */
    SolWasmHostInstance *instance;
};

bool sol_wasm_cli_enabled(const char *command) {
    (void)command;
    return true;
}

void sol_wasm_cli_program_free(SolWasmCliProgram *program) {
    if (program == NULL) return;
    sol_wasm_host_close(program->instance);
    for (size_t index = 0; index < program->entry_count; ++index) {
        free(program->exports[index]);
    }
    free(program->exports);
    free(program->entries);
    sol_program_description_free(&program->description);
    free(program->bytes);
    free(program);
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

/* An emitted module is plain allocated memory. */
static void module_free(SolWasmModule *module) {
    for (size_t index = 0; index < module->export_count; ++index) {
        free(module->exports[index]);
    }
    free(module->exports);
    free(module->bytes);
    memset(module, 0, sizeof(*module));
}

static bool emit(const SolValidatedIr *validated, bool json, const SolWasmEmitRequest *request,
    SolWasmModule *module) {
    if (!sol_wasm_emitter_load()) return false;
    SolDiagnostics diagnostics;
    sol_diagnostics_init(&diagnostics);
    bool emitted = sol_wasm_emitter_emit(request, module, &diagnostics);
    if (!emitted) {
        if (diagnostics.count != 0) render_diagnostics(&validated->ir, &diagnostics, json);
        else fputs("sol: the Wasm backend ran out of memory\n", stderr);
    }
    sol_diagnostics_free(&diagnostics);
    return emitted;
}

/* Unsigned LEB128, as the Wasm binary format writes sizes. */
static size_t put_leb(uint8_t *out, size_t value) {
    size_t length = 0;
    do {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        out[length++] = value != 0 ? (uint8_t)(byte | 0x80) : byte;
    } while (value != 0);
    return length;
}

/* The module's code followed by the custom section "sol" holding the description. */
static uint8_t *module_with_description(const SolWasmModule *module,
    const SolProgramDescription *description, size_t *length) {
    size_t payload_length = 0;
    uint8_t *payload = sol_program_description_encode(description, &payload_length);
    if (payload == NULL) return NULL;
    size_t name_length = strlen(SECTION_NAME);
    uint8_t name_size[10];
    size_t name_size_length = put_leb(name_size, name_length);
    size_t contents = name_size_length + name_length + payload_length;
    uint8_t section_size[10];
    size_t section_size_length = put_leb(section_size, contents);
    size_t total = module->length + 1 + section_size_length + contents;
    uint8_t *bytes = malloc(total);
    if (bytes != NULL) {
        uint8_t *at = bytes;
        memcpy(at, module->bytes, module->length);
        at += module->length;
        *at++ = 0;
        memcpy(at, section_size, section_size_length);
        at += section_size_length;
        memcpy(at, name_size, name_size_length);
        at += name_size_length;
        memcpy(at, SECTION_NAME, name_length);
        at += name_length;
        memcpy(at, payload, payload_length);
        *length = total;
    }
    free(payload);
    return bytes;
}

/* Whether every capability the entry takes is one the host supplies. */
static bool host_supplies(const SolIr *ir, const SolProgramDescription *description) {
    SolIrDefinitionId console = sol_ir_prelude_definition(ir, "Console");
    SolIrDefinitionId configuration = sol_ir_prelude_definition(ir, "Configuration");
    for (size_t index = 0; index < description->parameter_count; ++index) {
        const SolDescribedType *type = &description->types[description->parameters[index].type];
        if (type->kind == SOL_DESCRIBED_CAPABILITY && type->definition != console
            && type->definition != configuration) return false;
    }
    return true;
}

/*
 * The module `sol build` writes for the program's entry point. A failure has
 * been reported; *reported is false when the reason is still to be said.
 */
static uint8_t *build_module(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, size_t *length, const char **reason) {
    const SolIr *ir = &validated->ir;
    SolEntrypointView entry;
    *reason = NULL;
    if (!sol_validated_ir_entrypoint(validated, &entry)) {
        *reason = "package declares no @entry function";
        return NULL;
    }
    SolProgramDescription description;
    if (!sol_program_description_build(ir, entry.callable, &description, reason)) return NULL;
    if (!host_supplies(ir, &description)) {
        sol_program_description_free(&description);
        *reason = "the host supplies only the capabilities Console and Configuration";
        return NULL;
    }
    /* The module checks the predicate of each refined type an argument can hold. */
    SolIrDefinitionId *checks = calloc(description.type_count + 1, sizeof(*checks));
    size_t check_count = 0;
    for (size_t index = 0; checks != NULL && index < description.type_count; ++index) {
        if (description.types[index].checker != NULL) {
            checks[check_count++] = description.types[index].definition;
        }
    }
    SolIrCallableId entries[1] = {entry.callable};
    SolWasmEmitRequest request = {
        .ir = ir,
        .entries = entries,
        .entry_count = 1,
        .checks = checks,
        .check_count = check_count,
        .call_depth_limit = call_depth_limit,
        .optimize = optimize,
    };
    SolWasmModule module = {0};
    uint8_t *bytes = NULL;
    if (checks == NULL) {
        *reason = "out of memory";
    } else if (emit(validated, json, &request, &module)) {
        description.frame_bytes = module.frame_bytes;
        bytes = module_with_description(&module, &description, length);
        if (bytes == NULL) *reason = "out of memory";
    }
    module_free(&module);
    free(checks);
    sol_program_description_free(&description);
    return bytes;
}

/* Walks the module's sections for the last "sol" custom section and reads it. */
static const char *open_bytes(uint8_t *bytes, size_t length, SolWasmCliProgram **program) {
    static const uint8_t header[8] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    if (length < sizeof(header) || memcmp(bytes, header, sizeof(header)) != 0) {
        return "the file is not a WebAssembly module";
    }
    const uint8_t *section = NULL;
    size_t section_length = 0;
    size_t offset = sizeof(header);
    while (offset < length) {
        uint8_t id = bytes[offset++];
        size_t size = 0;
        unsigned shift = 0;
        bool ended = false;
        while (!ended && offset < length && shift < 35) {
            uint8_t byte = bytes[offset++];
            size |= (size_t)(byte & 0x7f) << shift;
            shift += 7;
            ended = (byte & 0x80) == 0;
        }
        if (!ended || size > length - offset) return "the file is not a WebAssembly module";
        const uint8_t *contents = bytes + offset;
        offset += size;
        if (id != 0) continue;
        size_t name_length = 0;
        size_t at = 0;
        shift = 0;
        ended = false;
        while (!ended && at < size && shift < 35) {
            uint8_t byte = contents[at++];
            name_length |= (size_t)(byte & 0x7f) << shift;
            shift += 7;
            ended = (byte & 0x80) == 0;
        }
        if (ended && name_length <= size - at && name_length == strlen(SECTION_NAME)
            && memcmp(contents + at, SECTION_NAME, name_length) == 0) {
            section = contents + at + name_length;
            section_length = size - at - name_length;
        }
    }
    if (section == NULL) return "the module was not built by sol build";
    SolWasmCliProgram *opened = calloc(1, sizeof(*opened));
    if (opened == NULL) return "out of memory";
    const char *failure = sol_program_description_decode(section, section_length,
        &opened->description);
    if (failure == NULL && opened->description.entry == NULL) {
        failure = "the module was not built by sol build";
    }
    if (failure != NULL) {
        sol_wasm_cli_program_free(opened);
        return failure;
    }
    opened->bytes = bytes;
    opened->length = length;
    *program = opened;
    return NULL;
}

bool sol_wasm_cli_compile(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    *program = NULL;
    size_t length = 0;
    const char *reason = NULL;
    uint8_t *bytes = build_module(validated, json, call_depth_limit, optimize, &length,
        &reason);
    if (bytes != NULL) reason = open_bytes(bytes, length, program);
    if (reason != NULL) {
        free(bytes);
        fprintf(stderr, "sol: the Wasm backend cannot run the program: %s\n", reason);
    }
    return *program != NULL;
}

bool sol_wasm_cli_compile_tests(const SolValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, SolWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    *program = NULL;
    const SolIr *ir = &validated->ir;
    SolWasmCliProgram *tests = calloc(1, sizeof(*tests));
    size_t count = 0;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) ++count;
    }
    /* One spare slot so a program without tests still has an array. */
    SolIrCallableId *entries = malloc((count + 1) * sizeof(*entries));
    const char *reason = NULL;
    if (tests == NULL || entries == NULL
        || !sol_program_description_build(ir, SOL_IR_NONE, &tests->description, &reason)) {
        fputs("sol: cannot prepare the Wasm backend\n", stderr);
        free(entries);
        sol_wasm_cli_program_free(tests);
        return false;
    }
    for (size_t index = 0, used = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) {
            entries[used++] = ir->definitions[index].callable;
        }
    }
    tests->entries = entries;
    tests->entry_count = 0;
    tests->call_depth_limit = call_depth_limit;
    SolWasmEmitRequest request = {
        .ir = ir,
        .entries = entries,
        .entry_count = count,
        .call_depth_limit = call_depth_limit,
        .optimize = optimize,
    };
    SolWasmModule module = {0};
    if (!emit(validated, json, &request, &module)) {
        sol_wasm_cli_program_free(tests);
        return false;
    }
    tests->bytes = module.bytes;
    tests->length = module.length;
    tests->exports = module.exports;
    tests->entry_count = module.export_count;
    tests->description.frame_bytes = module.frame_bytes;
    module.bytes = NULL;
    module.exports = NULL;
    module.export_count = 0;
    module_free(&module);
    *program = tests;
    return true;
}

/* Host operations */

/*
 * The module's imports. A capability operation is served by the callback
 * `sol run` gives the interpreter for it; values cross in the module's
 * representation (docs/wasm-backend.md). The program arguments, read before
 * the call, are served through `sol:argument`.
 */
typedef struct {
    const SolProgramDescription *description;
    const SolWasmCliHost *host;
    const SolInterpreterValue *arguments;
    /* Shared by all imports of one run; mirrors SolInterpreterLimits.host_calls. */
    size_t host_calls;
    size_t host_call_limit;
} HostState;

static bool host_fail(SolWasmHostCall *call, SolInterpreterCode code, const char *message) {
    sol_wasm_host_fail(call, (int32_t)code, message, strlen(message));
    return false;
}

static bool host_invalid_value(SolWasmHostCall *call) {
    return host_fail(call, SOL_INTERPRETER_INTERNAL_INVARIANT,
        "the Wasm module passed an invalid value to a host operation");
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

static bool guest_text(const char *bytes, size_t length, SolWasmHostCall *call,
    int64_t *output) {
    /* The bytes may live in guest memory, which allocation can move. */
    char *copy = malloc(length == 0 ? 1 : length);
    if (copy == NULL) return false;
    if (length != 0) memcpy(copy, bytes, length);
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

/* A borrowed view of the guest Text at value; false when it is not one. */
static bool host_text(SolWasmHostCall *call, int64_t value, SolHostValue *output) {
    uint8_t *memory;
    size_t size;
    int64_t length;
    if (!sol_wasm_host_memory(call, &memory, &size)
        || !guest_slot(memory, size, value, 0, &length)
        || (uint64_t)length > size - (uint64_t)value - 8) return false;
    memset(output, 0, sizeof(*output));
    output->kind = SOL_HOST_VALUE_TEXT;
    output->as.text.bytes = (const char *)memory + value + 8;
    output->as.text.length = (size_t)length;
    return true;
}

/*
 * The capability handle a host operation was called on must be the entry's
 * parameter of that capability: handles are parameter positions, from 1.
 */
static bool host_operation(HostState *state, SolWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, bool console, SolHostValue *result) {
    const SolProgramDescription *description = state->description;
    const char *capability = console ? "Console" : "Configuration";
    const char *operation = console ? "write" : "read";
    SolHostOperation callback = state->host == NULL ? NULL
        : console ? state->host->console_write : state->host->configuration_read;
    int64_t handle = argument_count == 2 ? arguments[0] : 0;
    const SolDescribedType *type = handle < 1 || (uint64_t)handle > description->parameter_count
        ? NULL : &description->types[description->parameters[handle - 1].type];
    if (type == NULL || type->kind != SOL_DESCRIBED_CAPABILITY
        || strcmp(type->name, capability) != 0 || callback == NULL) {
        char message[160];
        (void)snprintf(message, sizeof(message),
            "capability operation '%s' is not allowed for this root", operation);
        return host_fail(call, SOL_INTERPRETER_UNBOUND_OPERATION, message);
    }
    if (state->host_calls >= state->host_call_limit) {
        return host_fail(call, SOL_INTERPRETER_HOST_CALL_LIMIT, "host call limit exceeded");
    }
    ++state->host_calls;
    SolHostValue text;
    if (!host_text(call, arguments[1], &text)) return host_invalid_value(call);
    SolInterpreterHostFailure failure = {0};
    memset(result, 0, sizeof(*result));
    if (!callback(state->host->context, &text, 1, result, &failure)) {
        size_t length = 0;
        const char *message = sol_interpreter_host_failure_message(&failure, &length);
        sol_wasm_host_fail(call, (int32_t)SOL_INTERPRETER_HOST_ERROR, message, length);
        return false;
    }
    return true;
}

static bool host_result_mismatch(SolWasmHostCall *call) {
    return host_fail(call, SOL_INTERPRETER_TYPE_INVARIANT,
        "host operation result does not match its IR type");
}

/* Console.write(console, text) -> () */
static bool console_write(void *context, SolWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    HostState *state = context;
    SolHostValue written;
    if (!host_operation(state, call, arguments, argument_count, true, &written)) return false;
    *result = 0;
    return written.kind == SOL_HOST_VALUE_UNIT || host_result_mismatch(call);
}

/* Configuration.read(configuration, key) -> Option<Text> */
static bool configuration_read(void *context, SolWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    HostState *state = context;
    SolHostValue read;
    if (!host_operation(state, call, arguments, argument_count, false, &read)) return false;
    const SolHostValue *value = read.as.option.value;
    if (read.kind != SOL_HOST_VALUE_OPTION
        || (value != NULL && (value->kind != SOL_HOST_VALUE_TEXT
            || (value->as.text.length != 0 && value->as.text.bytes == NULL)))) {
        return host_result_mismatch(call);
    }
    /* Option is `[tag][payload]`: none is 0, some is 1. */
    int64_t slots[2] = {value == NULL ? 0 : 1, 0};
    if ((value != NULL && !guest_text(value->as.text.bytes, value->as.text.length, call,
            &slots[1])) || !guest_object(call, slots, value == NULL ? 1 : 2, result)) {
        return host_fail(call, SOL_INTERPRETER_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
    }
    return true;
}

/*
 * Builds the guest value of a value read from the arguments, as the module
 * lays values out: a fresh list or map has no owner.
 */
static bool value_to_guest(const SolProgramDescription *description, size_t type_index,
    const SolInterpreterValue *value, SolWasmHostCall *call, int64_t *output) {
    const SolDescribedType *type = &description->types[type_index];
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
        case SOL_INTERPRETER_VALUE_TEXT:
            return guest_text(value->as.text.bytes, value->as.text.length, call, output);
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return value_to_guest(description, description->members[type->first].type,
                value->as.distinct.value, call, output);
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            bool enumeration = value->kind == SOL_INTERPRETER_VALUE_ENUM;
            bool map = value->kind == SOL_INTERPRETER_VALUE_MAP;
            bool collection = map || value->kind == SOL_INTERPRETER_VALUE_LIST;
            size_t items = !collection ? value->as.aggregate.field_count
                : map ? 2 * value->as.collection->count : value->as.collection->count;
            size_t header = enumeration ? 1 : collection ? 3 : 0;
            if (items > (SIZE_MAX / 8) - header - 1) return false;
            int64_t *slots = malloc((header + items + 1) * sizeof(*slots));
            if (slots == NULL) return false;
            /* The members whose types the items have. */
            size_t first = type->first;
            if (enumeration) {
                size_t ordinal = value->as.aggregate.variant - type->variant_base;
                slots[0] = (int64_t)ordinal;
                first = description->variants[type->first + ordinal].first;
            } else if (collection) {
                slots[0] = 0;
                slots[1] = (int64_t)value->as.collection->count;
                slots[2] = (int64_t)value->as.collection->count;
            }
            const SolInterpreterValue *children = collection ? value->as.collection->items
                : value->as.aggregate.fields;
            bool built = true;
            for (size_t index = 0; built && index < items; ++index) {
                size_t member = !collection ? first + index
                    : map ? type->first + index % 2 : type->first;
                built = value_to_guest(description, description->members[member].type,
                    &children[index], call, &slots[header + index]);
            }
            built = built && guest_object(call, slots, header + items, output);
            free(slots);
            return built;
        }
        default:
            return false;
    }
}

/* sol:argument(position): the value of the entry's data parameter there. */
static bool argument_import(void *context, SolWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const HostState *state = context;
    const SolProgramDescription *description = state->description;
    if (argument_count != 1 || state->arguments == NULL || arguments[0] < 0
        || (uint64_t)arguments[0] >= description->parameter_count
        || state->arguments[arguments[0]].kind == SOL_INTERPRETER_VALUE_INVALID) {
        return host_invalid_value(call);
    }
    if (!value_to_guest(description, description->parameters[arguments[0]].type,
            &state->arguments[arguments[0]], call, result)) {
        return host_fail(call, SOL_INTERPRETER_VALUE_LIMIT,
            "cannot place the entry point's argument in the module's memory");
    }
    return true;
}

/* Execution */

/*
 * Engine fuel granted per interpreter step. Fuel counts Wasm instructions, and
 * compiled Sol runs about five to eleven of them per interpreter step, so this
 * rate lets a program that fits a step budget in the interpreter fit it here
 * too while still stopping a runaway loop.
 */
#define FUEL_PER_STEP 16u

/* The three imports a module can have; a module imports only those it uses. */
#define IMPORT_COUNT 3

static void host_imports(HostState *state, SolWasmHostImport imports[IMPORT_COUNT]) {
    imports[0] = (SolWasmHostImport){
        .name = SOL_WASM_IMPORT_ARGUMENT, .parameter_count = 1,
        .function = argument_import, .context = state,
    };
    imports[1] = (SolWasmHostImport){
        .name = SOL_WASM_IMPORT_CONSOLE_WRITE, .parameter_count = 2,
        .function = console_write, .context = state,
    };
    imports[2] = (SolWasmHostImport){
        .name = SOL_WASM_IMPORT_CONFIGURATION_READ, .parameter_count = 2,
        .function = configuration_read, .context = state,
    };
}

/*
 * The engine request for a call: of the limits, the call depth is enforced by
 * the module and the step count by engine fuel; all-zero limits leave both to
 * the module's own limit.
 */
static SolWasmHostRequest host_request(const SolWasmCliProgram *program,
    const SolInterpreterLimits *limits, const SolWasmHostImport *imports) {
    static const SolInterpreterLimits unset;
    bool limited = limits != NULL && memcmp(limits, &unset, sizeof(unset)) != 0;
    size_t call_depth = limited ? limits->call_depth : program->call_depth_limit;
    /* One frame per level of Sol call depth, plus the entry wrapper and the
       runtime routines the innermost function may be inside. */
    size_t frames = call_depth > SIZE_MAX - 8 ? SIZE_MAX : call_depth + 8;
    size_t frame_bytes = program->description.frame_bytes == 0
        ? 1 : program->description.frame_bytes;
    return (SolWasmHostRequest){
        .bytes = program->bytes,
        .length = program->length,
        .imports = imports,
        .import_count = IMPORT_COUNT,
        .call_depth_limit = call_depth,
        .fuel = !limited ? 0 : limits->steps > UINT64_MAX / FUEL_PER_STEP
            ? UINT64_MAX : (uint64_t)limits->steps * FUEL_PER_STEP,
        .stack_bytes = frames > (SIZE_MAX - 65536) / frame_bytes
            ? SIZE_MAX : frames * frame_bytes + 65536,
    };
}

/*
 * Translates the outcome of a call into the interpreter's result shape: a
 * value, or a diagnostic with the failure's code, location and message. A
 * failure without a location of its own is reported at the entry.
 */
static bool translate(const SolProgramDescription *description, SolWasmHostOutcome *outcome,
    SolIrTypeKind result_kind, size_t entry_offset, SolInterpreterResult *result) {
    bool returned = outcome->status == SOL_WASM_HOST_RETURNED;
    if (returned && result_kind == SOL_IR_TYPE_UNIT) {
        (void)sol_interpreter_value_unit(&result->value);
    } else if (returned && result_kind == SOL_IR_TYPE_BOOL) {
        (void)sol_interpreter_value_bool(&result->value, outcome->value != 0);
    } else if (returned) {
        (void)sol_interpreter_value_int64(&result->value, outcome->value);
    } else if (outcome->status == SOL_WASM_HOST_FAILED) {
        result->diagnostic.code = (SolInterpreterCode)outcome->failure_code;
        sol_program_description_locate(description, outcome->failure_span_start,
            &result->diagnostic);
        result->diagnostic.span.end = outcome->failure_span_end;
        sol_interpreter_diagnostic_message(&result->diagnostic, "%.*s",
            outcome->failure_message_length > INT_MAX
                ? INT_MAX : (int)outcome->failure_message_length,
            outcome->failure_message == NULL ? "" : outcome->failure_message);
    } else if (outcome->status == SOL_WASM_HOST_OUT_OF_FUEL) {
        /* Fuel counts Wasm instructions, not interpreter steps, and the engine
           does not say where it ran out; the entry stands in for the location. */
        result->diagnostic.code = SOL_INTERPRETER_STEP_LIMIT;
        sol_program_description_locate(description, entry_offset, &result->diagnostic);
        sol_interpreter_diagnostic_message(&result->diagnostic, "step limit exceeded");
    } else {
        result->diagnostic.code = SOL_INTERPRETER_INTERNAL_INVARIANT;
        sol_program_description_locate(description, entry_offset, &result->diagnostic);
        sol_interpreter_diagnostic_message(&result->diagnostic, "Wasm backend: %s",
            outcome->error);
    }
    sol_wasm_host_outcome_free(outcome);
    return returned;
}

/* A refined value is checked by calling the module's check of its type. */
typedef struct {
    const SolWasmCliProgram *program;
    SolWasmHostInstance *instance;
    const SolWasmHostRequest *request;
    size_t type;
    const SolInterpreterValue *value;
} Check;

static bool place_checked_value(void *context, SolWasmHostCall *call, int64_t *arguments) {
    const Check *check = context;
    const SolProgramDescription *description = &check->program->description;
    return value_to_guest(description,
        description->members[description->types[check->type].first].type, check->value,
        call, &arguments[0]);
}

static SolRefinementOutcome module_check(void *context,
    const SolProgramDescription *description, size_t type,
    const SolInterpreterValue *value, char *message, size_t capacity) {
    Check *check = context;
    check->type = type;
    check->value = value;
    SolWasmHostRequest request = *check->request;
    request.entry = description->types[type].checker;
    request.argument_count = 1;
    request.prepare = place_checked_value;
    request.prepare_context = check;
    SolWasmHostOutcome outcome;
    (void)sol_wasm_host_call(check->instance, &request, &outcome);
    SolRefinementOutcome checked = outcome.status == SOL_WASM_HOST_RETURNED
        ? SOL_REFINEMENT_HOLDS
        : outcome.status == SOL_WASM_HOST_FAILED
            && outcome.failure_code == (int32_t)SOL_INTERPRETER_REFINEMENT_VIOLATION
            ? SOL_REFINEMENT_VIOLATED : SOL_REFINEMENT_FAILED;
    if (checked == SOL_REFINEMENT_FAILED) {
        SolInterpreterResult result;
        sol_interpreter_result_init(&result);
        (void)translate(description, &outcome, SOL_IR_TYPE_UNIT,
            description->entry_offset, &result);
        (void)snprintf(message, capacity, "%s", result.diagnostic.message);
        sol_interpreter_result_free(&result);
    } else {
        sol_wasm_host_outcome_free(&outcome);
    }
    return checked;
}

SolArgumentsOutcome sol_wasm_cli_run_entrypoint(const SolWasmCliProgram *program,
    const SolWasmCliHost *host, const char *const *arguments, size_t argument_count,
    const SolInterpreterLimits *limits, SolInterpreterResult *result, bool *returned,
    char *error, size_t capacity) {
    if (program == NULL || host == NULL || result == NULL || returned == NULL) {
        return SOL_ARGUMENTS_EXHAUSTED;
    }
    sol_interpreter_result_init(result);
    *returned = false;
    const SolProgramDescription *description = &program->description;
    size_t count = description->parameter_count;
    SolInterpreterValue *values = calloc(count + 1, sizeof(*values));
    if (values == NULL) return SOL_ARGUMENTS_EXHAUSTED;
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_init(&values[index]);
    HostState state = {
        .description = description,
        .host = host,
        .arguments = values,
        .host_call_limit = limits == NULL ? SIZE_MAX : limits->host_calls,
    };
    SolWasmHostImport imports[IMPORT_COUNT];
    host_imports(&state, imports);
    SolWasmHostRequest request = host_request(program, limits, imports);
    request.entry = description->entry;

    /* Each capability parameter receives its handle: its position, from 1. */
    int64_t *handles = calloc(count + 1, sizeof(*handles));
    size_t handle_count = 0;
    for (size_t index = 0; handles != NULL && index < count; ++index) {
        if (description->types[description->parameters[index].type].kind
            == SOL_DESCRIBED_CAPABILITY) handles[handle_count++] = (int64_t)index + 1;
    }
    request.arguments = handles;
    request.argument_count = handle_count;

    SolArgumentsOutcome outcome = handles == NULL ? SOL_ARGUMENTS_EXHAUSTED
        : SOL_ARGUMENTS_BOUND;
    SolWasmHostInstance *instance = NULL;
    SolWasmHostOutcome ran;
    if (outcome == SOL_ARGUMENTS_BOUND && !sol_wasm_host_open(&request, &instance, &ran)) {
        (void)translate(description, &ran, SOL_IR_TYPE_UNIT, description->entry_offset,
            result);
    } else if (outcome == SOL_ARGUMENTS_BOUND) {
        Check check = {.program = program, .instance = instance, .request = &request};
        outcome = sol_program_read_arguments(description, arguments, argument_count,
            module_check, &check, values, error, capacity);
        if (outcome == SOL_ARGUMENTS_BOUND) {
            (void)sol_wasm_host_call(instance, &request, &ran);
            *returned = translate(description, &ran,
                description->result == SOL_ENTRYPOINT_RESULT_UNIT
                    ? SOL_IR_TYPE_UNIT : SOL_IR_TYPE_INT64,
                description->entry_offset, result);
        }
    }
    sol_wasm_host_close(instance);
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_free(&values[index]);
    free(values);
    free(handles);
    return outcome;
}

bool sol_wasm_cli_run_test(SolWasmCliProgram *program,
    const SolValidatedIr *validated, size_t callable,
    const SolInterpreterRequest *request, SolInterpreterResult *result) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    for (size_t index = 0; program != NULL && validated != NULL && request != NULL
        && index < program->entry_count; ++index) {
        if (program->entries[index] != callable) continue;
        const SolIrCallable *test = &validated->ir.callables[callable];
        HostState state = {.description = &program->description, .host_call_limit = 0};
        SolWasmHostImport imports[IMPORT_COUNT];
        host_imports(&state, imports);
        SolWasmHostRequest call = host_request(program, &request->limits, imports);
        call.entry = program->exports[index];
        SolWasmHostOutcome outcome;
        if (program->instance != NULL
            || sol_wasm_host_open(&call, &program->instance, &outcome)) {
            (void)sol_wasm_host_call(program->instance, &call, &outcome);
        }
        return translate(&program->description, &outcome,
            validated->ir.types[test->result].kind, test->span.start, result);
    }
    result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
    sol_interpreter_diagnostic_message(&result->diagnostic, "%s",
        "test request must select a test callable");
    return false;
}

/* Built modules */

static bool read_file(const char *path, uint8_t **bytes, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    uint8_t *data = NULL;
    size_t used = 0;
    size_t capacity = 0;
    bool complete = true;
    for (;;) {
        if (used == capacity) {
            size_t next = capacity == 0 ? 65536 : capacity * 2;
            uint8_t *grown = next < capacity ? NULL : realloc(data, next);
            if (grown == NULL) {
                complete = false;
                break;
            }
            data = grown;
            capacity = next;
        }
        size_t got = fread(data + used, 1, capacity - used, file);
        used += got;
        if (got == 0) break;
    }
    complete = complete && !ferror(file);
    fclose(file);
    if (!complete) {
        free(data);
        return false;
    }
    *bytes = data;
    *length = used;
    return true;
}

bool sol_wasm_cli_is_module(const char *path) {
    size_t length = strlen(path);
    return length > 5 && strcmp(path + length - 5, ".wasm") == 0;
}

bool sol_wasm_cli_open_module(const char *path, SolWasmCliProgram **program,
    const char **reason) {
    *program = NULL;
    uint8_t *bytes = NULL;
    size_t length = 0;
    if (!read_file(path, &bytes, &length)) {
        *reason = "cannot read the module";
        return false;
    }
    *reason = open_bytes(bytes, length, program);
    if (*reason != NULL) free(bytes);
    return *reason == NULL;
}

const char *sol_wasm_cli_program_path(const SolWasmCliProgram *program) {
    return program->description.program;
}

bool sol_wasm_cli_returns_status(const SolWasmCliProgram *program) {
    return program->description.result == SOL_ENTRYPOINT_RESULT_INT64;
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
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        /* Reported above. */
    } else if (sol_compilation_take_ir(session, &validated) != SOL_COMPILATION_SUCCEEDED
        || validated == NULL) {
        fputs("sol: validated compilation result is unavailable\n", stderr);
    } else {
        size_t length = 0;
        const char *reason = NULL;
        uint8_t *bytes = build_module(validated, false, call_depth_limit, optimize, &length,
            &reason);
        if (bytes == NULL && reason != NULL) {
            fprintf(stderr, "sol: build: %s: %s\n", path, reason);
        } else if (bytes != NULL && !write_file(output, bytes, length)) {
            fprintf(stderr, "sol: build: cannot write '%s': %s\n", output, strerror(errno));
        } else if (bytes != NULL) {
            status = 0;
        }
        free(bytes);
    }
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    return status;
}

#endif
