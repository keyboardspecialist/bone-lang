#define _POSIX_C_SOURCE 200809L

#include "wasm_cli.h"

#include <stdio.h>
#include <string.h>

#ifndef BONE_CLI_HAS_WASM

bool bone_wasm_cli_enabled(const char *command) {
    fprintf(stderr, "bone: %s: Wasm backend is disabled (BONE_ENABLE_WASM_BACKEND=OFF)\n",
        command);
    return false;
}

int bone_wasm_cli_build(int argc, char **argv, size_t call_depth_limit) {
    (void)argc;
    (void)argv;
    (void)call_depth_limit;
    (void)bone_wasm_cli_enabled("build");
    return 1;
}

bool bone_wasm_cli_compile(const BoneValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, BoneWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)optimize;
    (void)program;
    return false;
}

bool bone_wasm_cli_compile_tests(const BoneValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, BoneWasmCliProgram **program) {
    (void)validated;
    (void)json;
    (void)call_depth_limit;
    (void)optimize;
    (void)program;
    return false;
}

void bone_wasm_cli_program_free(BoneWasmCliProgram *program) {
    (void)program;
}

bool bone_wasm_cli_run_test(BoneWasmCliProgram *program,
    const BoneValidatedIr *validated, size_t callable,
    const BoneInterpreterRequest *request, BoneInterpreterResult *result) {
    (void)program;
    (void)validated;
    (void)callable;
    (void)request;
    (void)result;
    return false;
}

bool bone_wasm_cli_is_module(const char *path) {
    size_t length = strlen(path);
    return length > 5 && strcmp(path + length - 5, ".wasm") == 0;
}

bool bone_wasm_cli_open_module(const char *path, BoneWasmCliProgram **program,
    const char **reason) {
    (void)path;
    (void)program;
    *reason = "running a built module needs the Wasm backend (BONE_ENABLE_WASM_BACKEND=OFF)";
    return false;
}

const char *bone_wasm_cli_program_path(const BoneWasmCliProgram *program) {
    (void)program;
    return "";
}

bool bone_wasm_cli_returns_status(const BoneWasmCliProgram *program) {
    (void)program;
    return false;
}

const char *bone_wasm_cli_entry(const BoneWasmCliProgram *program) {
    (void)program;
    return "";
}

size_t bone_wasm_cli_parameter_count(const BoneWasmCliProgram *program) {
    (void)program;
    return 0;
}

void bone_wasm_cli_parameter(const BoneWasmCliProgram *program, size_t index,
    const char **name, const char **capability) {
    (void)program;
    (void)index;
    *name = "";
    *capability = NULL;
}

BoneArgumentsOutcome bone_wasm_cli_run_entrypoint(const BoneWasmCliProgram *program,
    const BoneWasmCliHost *host, const char *const *arguments, size_t argument_count,
    const BoneInterpreterLimits *limits, BoneInterpreterResult *result, bool *returned,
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
    return BONE_ARGUMENTS_EXHAUSTED;
}

#else

#include "bone/package.h"
#include "bone/wasm_emit.h"
#include "bone/wasm_host.h"

#include "wasm_emit_loader.h"

#include "host_files.h"
#include "program_description.h"
#include "validated_ir_internal.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#define SECTION_NAME "bone"

struct BoneWasmCliProgram {
    uint8_t *bytes;
    size_t length;
    BoneProgramDescription description;
    /* A module of tests: the callables it exports and their export names. */
    BoneIrCallableId *entries;
    char **exports;
    size_t entry_count;
    /* The limit compiled into a module of tests, used when a request sets none. */
    size_t call_depth_limit;
    /* Opened by the first test run and reused by the others. */
    BoneWasmHostInstance *instance;
};

bool bone_wasm_cli_enabled(const char *command) {
    (void)command;
    return true;
}

void bone_wasm_cli_program_free(BoneWasmCliProgram *program) {
    if (program == NULL) return;
    bone_wasm_host_close(program->instance);
    for (size_t index = 0; index < program->entry_count; ++index) {
        free(program->exports[index]);
    }
    free(program->exports);
    free(program->entries);
    bone_program_description_free(&program->description);
    free(program->bytes);
    free(program);
}

/* Diagnostics */

/*
 * Renders backend diagnostics exactly like front-end ones. The compilation
 * session (and its package) is gone by the time the backend runs, so a
 * package view is rebuilt over the source text the IR retains.
 */
static void render_diagnostics(const BoneIr *ir, const BoneDiagnostics *diagnostics,
    bool json) {
    BonePackage package;
    memset(&package, 0, sizeof(package));
    char *text = malloc(ir->source_length + 1);
    BonePackageFile *files = ir->file_count == 0 ? NULL
        : calloc(ir->file_count, sizeof(*files));
    bool ready = text != NULL && (ir->file_count == 0 || files != NULL);
    if (ready) {
        memcpy(text, ir->source_bytes, ir->source_length);
        text[ir->source_length] = '\0';
        ready = bone_source_from_text(&package.source, ir->source_path, text);
    }
    size_t loaded = 0;
    for (; ready && loaded < ir->file_count; ++loaded) {
        const BoneIrSourceFile *file = &ir->files[loaded];
        size_t length = file->aggregate_end - file->aggregate_start;
        memcpy(text, ir->source_bytes + file->aggregate_start, length);
        text[length] = '\0';
        files[loaded].path = file->path;
        files[loaded].aggregate_start = file->aggregate_start;
        files[loaded].aggregate_end = file->aggregate_end;
        ready = bone_source_from_text(&files[loaded].source, file->path, text);
    }
    if (ready) {
        package.files = files;
        package.file_count = ir->file_count;
        if (json) bone_package_diagnostics_render_json(stdout, &package, diagnostics);
        else bone_package_diagnostics_render_human(stderr, &package, diagnostics);
    } else {
        fputs("bone: out of memory while rendering Wasm backend diagnostics\n", stderr);
    }
    for (size_t index = 0; index < loaded; ++index) bone_source_free(&files[index].source);
    bone_source_free(&package.source);
    free(files);
    free(text);
}

/* Compilation */

/* An emitted module is plain allocated memory. */
static void module_free(BoneWasmModule *module) {
    for (size_t index = 0; index < module->export_count; ++index) {
        free(module->exports[index]);
    }
    free(module->exports);
    free(module->bytes);
    memset(module, 0, sizeof(*module));
}

static bool emit(const BoneValidatedIr *validated, bool json, const BoneWasmEmitRequest *request,
    BoneWasmModule *module) {
    if (!bone_wasm_emitter_load()) return false;
    BoneDiagnostics diagnostics;
    bone_diagnostics_init(&diagnostics);
    bool emitted = bone_wasm_emitter_emit(request, module, &diagnostics);
    if (!emitted) {
        if (diagnostics.count != 0) render_diagnostics(&validated->ir, &diagnostics, json);
        else fputs("bone: the Wasm backend ran out of memory\n", stderr);
    }
    bone_diagnostics_free(&diagnostics);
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

/* The module's code followed by the custom section "bone" holding the description. */
static uint8_t *module_with_description(const BoneWasmModule *module,
    const BoneProgramDescription *description, size_t *length) {
    size_t payload_length = 0;
    uint8_t *payload = bone_program_description_encode(description, &payload_length);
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
static bool host_supplies(const BoneIr *ir, const BoneProgramDescription *description) {
    BoneIrDefinitionId console = bone_ir_prelude_definition(ir, "Console");
    BoneIrDefinitionId error_console = bone_ir_prelude_definition(ir, "ErrorConsole");
    BoneIrDefinitionId configuration = bone_ir_prelude_definition(ir, "Configuration");
    BoneIrDefinitionId read_directory = bone_ir_prelude_definition(ir, "ReadDirectory");
    BoneIrDefinitionId directory = bone_ir_prelude_definition(ir, "Directory");
    for (size_t index = 0; index < description->parameter_count; ++index) {
        const BoneDescribedType *type = &description->types[description->parameters[index].type];
        if (type->kind == BONE_DESCRIBED_CAPABILITY && type->definition != console
            && type->definition != error_console && type->definition != configuration
            && type->definition != read_directory && type->definition != directory) {
            return false;
        }
    }
    return true;
}

/*
 * The module `bone build` writes for the program's entry point. A failure has
 * been reported; *reported is false when the reason is still to be said.
 */
static uint8_t *build_module(const BoneValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, size_t *length, const char **reason) {
    const BoneIr *ir = &validated->ir;
    BoneEntrypointView entry;
    *reason = NULL;
    if (!bone_validated_ir_entrypoint(validated, &entry)) {
        *reason = "package declares no @entry function";
        return NULL;
    }
    BoneProgramDescription description;
    if (!bone_program_description_build(ir, entry.callable, &description, reason)) return NULL;
    if (!host_supplies(ir, &description)) {
        bone_program_description_free(&description);
        *reason = "the host supplies only the capabilities Console, ErrorConsole, "
            "Configuration, ReadDirectory and Directory";
        return NULL;
    }
    BoneIrCallableId entries[1] = {entry.callable};
    BoneWasmEmitRequest request = {
        .ir = ir,
        .entries = entries,
        .entry_count = 1,
        .call_depth_limit = call_depth_limit,
        .optimize = optimize,
    };
    BoneWasmModule module = {0};
    uint8_t *bytes = NULL;
    if (emit(validated, json, &request, &module)) {
        description.frame_bytes = module.frame_bytes;
        bytes = module_with_description(&module, &description, length);
        if (bytes == NULL) *reason = "out of memory";
    }
    module_free(&module);
    bone_program_description_free(&description);
    return bytes;
}

/* Walks the module's sections for the last "bone" custom section and reads it. */
static const char *open_bytes(uint8_t *bytes, size_t length, BoneWasmCliProgram **program) {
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
    if (section == NULL) return "the module was not built by bone build";
    BoneWasmCliProgram *opened = calloc(1, sizeof(*opened));
    if (opened == NULL) return "out of memory";
    const char *failure = bone_program_description_decode(section, section_length,
        &opened->description);
    if (failure == NULL && opened->description.entry == NULL) {
        failure = "the module was not built by bone build";
    }
    if (failure != NULL) {
        bone_wasm_cli_program_free(opened);
        return failure;
    }
    opened->bytes = bytes;
    opened->length = length;
    *program = opened;
    return NULL;
}

bool bone_wasm_cli_compile(const BoneValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, BoneWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    *program = NULL;
    size_t length = 0;
    const char *reason = NULL;
    uint8_t *bytes = build_module(validated, json, call_depth_limit, optimize, &length,
        &reason);
    if (bytes != NULL) reason = open_bytes(bytes, length, program);
    if (reason != NULL) {
        free(bytes);
        fprintf(stderr, "bone: the Wasm backend cannot run the program: %s\n", reason);
    }
    return *program != NULL;
}

bool bone_wasm_cli_compile_tests(const BoneValidatedIr *validated, bool json,
    size_t call_depth_limit, bool optimize, BoneWasmCliProgram **program) {
    if (validated == NULL || program == NULL) return false;
    *program = NULL;
    const BoneIr *ir = &validated->ir;
    BoneWasmCliProgram *tests = calloc(1, sizeof(*tests));
    size_t count = 0;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == BONE_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) ++count;
    }
    /* One spare slot so a program without tests still has an array. */
    BoneIrCallableId *entries = malloc((count + 1) * sizeof(*entries));
    const char *reason = NULL;
    if (tests == NULL || entries == NULL
        || !bone_program_description_build(ir, BONE_IR_NONE, &tests->description, &reason)) {
        fputs("bone: cannot prepare the Wasm backend\n", stderr);
        free(entries);
        bone_wasm_cli_program_free(tests);
        return false;
    }
    for (size_t index = 0, used = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == BONE_IR_DEFINITION_TEST
            && !ir->definitions[index].in_dependency) {
            entries[used++] = ir->definitions[index].callable;
        }
    }
    tests->entries = entries;
    tests->entry_count = 0;
    tests->call_depth_limit = call_depth_limit;
    BoneWasmEmitRequest request = {
        .ir = ir,
        .entries = entries,
        .entry_count = count,
        .call_depth_limit = call_depth_limit,
        .optimize = optimize,
    };
    BoneWasmModule module = {0};
    if (!emit(validated, json, &request, &module)) {
        bone_wasm_cli_program_free(tests);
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
 * `bone run` gives the interpreter for it; values cross in the module's
 * representation (docs/wasm-backend.md). The program arguments, read before
 * the call, are served through `bone:argument`.
 */
typedef struct {
    const BoneProgramDescription *description;
    const BoneWasmCliHost *host;
    const BoneInterpreterValue *arguments;
    /* Shared by all imports of one run; mirrors BoneInterpreterLimits.host_calls. */
    size_t host_calls;
    size_t host_call_limit;
} HostState;

static bool host_fail(BoneWasmHostCall *call, BoneInterpreterCode code, const char *message) {
    bone_wasm_host_fail(call, (int32_t)code, message, strlen(message));
    return false;
}

static bool host_invalid_value(BoneWasmHostCall *call) {
    return host_fail(call, BONE_INTERPRETER_INTERNAL_INVARIANT,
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

static bool guest_object(BoneWasmHostCall *call, const int64_t *slots, size_t count,
    int64_t *object) {
    uint8_t *memory;
    size_t size;
    if (!bone_wasm_host_alloc(call, 8 * count, object)
        || !bone_wasm_host_memory(call, &memory, &size)
        || (uint64_t)*object > size || size - (uint64_t)*object < 8 * count) return false;
    for (size_t slot = 0; slot < count; ++slot) {
        for (size_t byte = 0; byte < 8; ++byte) {
            memory[(uint64_t)*object + 8 * slot + byte]
                = (uint8_t)((uint64_t)slots[slot] >> (8 * byte));
        }
    }
    return true;
}

static bool guest_text(const char *bytes, size_t length, BoneWasmHostCall *call,
    int64_t *output) {
    /* The bytes may live in guest memory, which allocation can move. */
    char *copy = malloc(length == 0 ? 1 : length);
    if (copy == NULL) return false;
    if (length != 0) memcpy(copy, bytes, length);
    uint8_t *memory;
    size_t size;
    int64_t header = (int64_t)length;
    bool built = bone_wasm_host_alloc(call, 8 + length, output)
        && bone_wasm_host_memory(call, &memory, &size)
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
static bool host_text(BoneWasmHostCall *call, int64_t value, BoneHostValue *output) {
    uint8_t *memory;
    size_t size;
    int64_t length;
    if (!bone_wasm_host_memory(call, &memory, &size)
        || !guest_slot(memory, size, value, 0, &length)
        || (uint64_t)length > size - (uint64_t)value - 8) return false;
    memset(output, 0, sizeof(*output));
    output->kind = BONE_HOST_VALUE_TEXT;
    output->as.text.bytes = (const char *)memory + value + 8;
    output->as.text.length = (size_t)length;
    return true;
}

/*
 * The capability handle a host operation was called on must be the entry's
 * parameter of that capability: handles are parameter positions, from 1.
 */
static bool host_operation(HostState *state, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, const char *capability, const char *operation,
    BoneHostOperation callback, BoneHostValue *result) {
    const BoneProgramDescription *description = state->description;
    int64_t handle = argument_count == 2 ? arguments[0] : 0;
    const BoneDescribedType *type = handle < 1 || (uint64_t)handle > description->parameter_count
        ? NULL : &description->types[description->parameters[handle - 1].type];
    if (type == NULL || type->kind != BONE_DESCRIBED_CAPABILITY
        || strcmp(type->name, capability) != 0 || callback == NULL) {
        char message[160];
        (void)snprintf(message, sizeof(message),
            "capability operation '%s' is not allowed for this root", operation);
        return host_fail(call, BONE_INTERPRETER_UNBOUND_OPERATION, message);
    }
    if (state->host_calls >= state->host_call_limit) {
        return host_fail(call, BONE_INTERPRETER_HOST_CALL_LIMIT, "host call limit exceeded");
    }
    ++state->host_calls;
    BoneHostValue text;
    if (!host_text(call, arguments[1], &text)) return host_invalid_value(call);
    BoneInterpreterHostFailure failure = {0};
    memset(result, 0, sizeof(*result));
    if (!callback(state->host->context, (uint64_t)handle, &text, 1, result, &failure)) {
        size_t length = 0;
        const char *message = bone_interpreter_host_failure_message(&failure, &length);
        bone_wasm_host_fail(call, (int32_t)BONE_INTERPRETER_HOST_ERROR, message, length);
        return false;
    }
    return true;
}

static bool host_result_mismatch(BoneWasmHostCall *call) {
    return host_fail(call, BONE_INTERPRETER_TYPE_INVARIANT,
        "host operation result does not match its IR type");
}

/* Console.write(console, text) -> () */
static bool console_write(void *context, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    HostState *state = context;
    BoneHostValue written;
    if (!host_operation(state, call, arguments, argument_count, "Console", "write",
            state->host == NULL ? NULL : state->host->console_write, &written)) return false;
    *result = 0;
    return written.kind == BONE_HOST_VALUE_UNIT || host_result_mismatch(call);
}

/* ErrorConsole.write(error_console, text) -> () */
static bool error_console_write(void *context, BoneWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    HostState *state = context;
    BoneHostValue written;
    if (!host_operation(state, call, arguments, argument_count, "ErrorConsole", "write",
            state->host == NULL ? NULL : state->host->error_console_write, &written)) {
        return false;
    }
    *result = 0;
    return written.kind == BONE_HOST_VALUE_UNIT || host_result_mismatch(call);
}

/* Configuration.read(configuration, key) -> Option<Text> */
static bool configuration_read(void *context, BoneWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    HostState *state = context;
    BoneHostValue read;
    if (!host_operation(state, call, arguments, argument_count, "Configuration", "read",
            state->host == NULL ? NULL : state->host->configuration_read, &read)) return false;
    const BoneHostValue *value = read.as.option.value;
    if (read.kind != BONE_HOST_VALUE_OPTION
        || (value != NULL && (value->kind != BONE_HOST_VALUE_TEXT
            || (value->as.text.length != 0 && value->as.text.bytes == NULL)))) {
        return host_result_mismatch(call);
    }
    /* Option is `[tag][payload]`: none is 0, some is 1. */
    int64_t slots[2] = {value == NULL ? 0 : 1, 0};
    if ((value != NULL && !guest_text(value->as.text.bytes, value->as.text.length, call,
            &slots[1])) || !guest_object(call, slots, value == NULL ? 1 : 2, result)) {
        return host_fail(call, BONE_INTERPRETER_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
    }
    return true;
}

/*
 * The guest value of a host value, as the module lays values out: an Option
 * or other enum is `[tag][payload…]`, a tuple or record `[fields…]`, a list
 * `[owner 0][length][capacity][items…]`, and a capability its handle, which
 * the module boxes.
 */
static bool host_value_to_guest(BoneWasmHostCall *call, const BoneHostValue *value,
    int64_t *output, size_t depth) {
    if (depth > 256) return false;
    switch (value->kind) {
        case BONE_HOST_VALUE_INT64:
            *output = value->as.integer;
            return true;
        case BONE_HOST_VALUE_BOOL:
            *output = value->as.boolean ? 1 : 0;
            return true;
        case BONE_HOST_VALUE_UNIT:
            *output = 0;
            return true;
        case BONE_HOST_VALUE_TEXT:
        case BONE_HOST_VALUE_BYTES:
            return (value->as.text.length == 0 || value->as.text.bytes != NULL)
                && guest_text(value->as.text.bytes, value->as.text.length, call, output);
        case BONE_HOST_VALUE_CAPABILITY:
            *output = (int64_t)value->as.capability.handle;
            return value->as.capability.handle != 0;
        case BONE_HOST_VALUE_OPTION:
        case BONE_HOST_VALUE_ENUM:
        case BONE_HOST_VALUE_TUPLE:
        case BONE_HOST_VALUE_RECORD:
        case BONE_HOST_VALUE_LIST:
            break;
        default:
            return false;
    }
    bool option = value->kind == BONE_HOST_VALUE_OPTION;
    size_t items = option ? (value->as.option.value != NULL) : value->as.aggregate.count;
    size_t header = option || value->kind == BONE_HOST_VALUE_ENUM ? 1
        : value->kind == BONE_HOST_VALUE_LIST ? 3 : 0;
    if (items > SIZE_MAX / 8 - header - 1
        || (!option && items != 0 && value->as.aggregate.items == NULL)) return false;
    int64_t *slots = malloc((header + items + 1) * sizeof(*slots));
    if (slots == NULL) return false;
    if (option) slots[0] = (int64_t)items;
    else if (header == 1) slots[0] = (int64_t)value->as.aggregate.variant;
    else if (header == 3) {
        slots[0] = 0;
        slots[1] = (int64_t)items;
        slots[2] = (int64_t)items;
    }
    bool built = true;
    for (size_t index = 0; built && index < items; ++index) {
        built = host_value_to_guest(call,
            option ? value->as.option.value : &value->as.aggregate.items[index],
            &slots[header + index], depth + 1);
    }
    built = built && guest_object(call, slots, header + items, output);
    free(slots);
    return built;
}

/* One import of a directory operation (host_files.h). */
typedef struct {
    HostState *state;
    const BoneHostFileOperation *operation;
    char name[64];
} FileImport;

/*
 * Capability.operation(handle, arguments…) for ReadDirectory and Directory.
 * The handle must be one the host gave for that capability: a root, or a
 * capability an operation minted. An operation that can fail returns the outcome object
 * `[tag][value]`: tag 0 with its result, or k with an error of the k-th
 * error type of its row.
 */
static bool file_operation(void *context, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const FileImport *import = context;
    HostState *state = import->state;
    const BoneHostFileOperation *operation = import->operation;
    int64_t handle = argument_count == operation->parameter_count + 1 ? arguments[0] : 0;
    const char *given = state->host == NULL || state->host->files == NULL ? NULL
        : bone_host_files_capability(state->host->files, (uint64_t)handle);
    if (given == NULL || strcmp(given, operation->capability) != 0) {
        char message[160];
        (void)snprintf(message, sizeof(message),
            "capability operation '%s' is not allowed for this root", operation->operation);
        return host_fail(call, BONE_INTERPRETER_UNBOUND_OPERATION, message);
    }
    if (state->host_calls >= state->host_call_limit) {
        return host_fail(call, BONE_INTERPRETER_HOST_CALL_LIMIT, "host call limit exceeded");
    }
    ++state->host_calls;
    BoneHostValue values[4];
    for (size_t index = 0; index < operation->parameter_count; ++index) {
        if (!host_text(call, arguments[1 + index], &values[index])) {
            return host_invalid_value(call);
        }
    }
    BoneInterpreterHostFailure failure = {0};
    BoneHostValue value = {0};
    if (!operation->callback(state->host->files, (uint64_t)handle, values,
            operation->parameter_count, &value, &failure)) {
        size_t length = 0;
        const char *message = bone_interpreter_host_failure_message(&failure, &length);
        bone_wasm_host_fail(call, (int32_t)BONE_INTERPRETER_HOST_ERROR, message, length);
        return false;
    }
    bool failed = value.kind == BONE_HOST_VALUE_FAILED;
    if (failed && (!operation->fails || value.as.failed.index != 1)) {
        return host_fail(call, BONE_INTERPRETER_TYPE_INVARIANT,
            "host operation error is not of a type the operation fails with");
    }
    int64_t slots[2] = {failed ? (int64_t)value.as.failed.index : 0, 0};
    bool placed = host_value_to_guest(call, failed ? value.as.failed.error : &value,
        &slots[1], 0);
    if (placed && operation->fails) placed = guest_object(call, slots, 2, result);
    else if (placed) *result = slots[1];
    if (!placed) {
        return host_fail(call, BONE_INTERPRETER_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
    }
    return true;
}

/*
 * Builds the guest value of a value read from the arguments, as the module
 * lays values out: a fresh list or map has no owner.
 */
static bool value_to_guest(const BoneProgramDescription *description, size_t type_index,
    const BoneInterpreterValue *value, BoneWasmHostCall *call, int64_t *output) {
    const BoneDescribedType *type = &description->types[type_index];
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_INT64:
            *output = value->as.integer;
            return true;
        case BONE_INTERPRETER_VALUE_BOOL:
            *output = value->as.boolean ? 1 : 0;
            return true;
        case BONE_INTERPRETER_VALUE_UNIT:
            *output = 0;
            return true;
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            /* Bytes are laid out as text is. */
            return guest_text(value->as.text.bytes, value->as.text.length, call, output);
        case BONE_INTERPRETER_VALUE_DISTINCT:
            return value_to_guest(description, description->members[type->first].type,
                value->as.distinct.value, call, output);
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            bool enumeration = value->kind == BONE_INTERPRETER_VALUE_ENUM;
            bool map = value->kind == BONE_INTERPRETER_VALUE_MAP;
            bool collection = map || value->kind == BONE_INTERPRETER_VALUE_LIST;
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
            const BoneInterpreterValue *children = collection ? value->as.collection->items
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

/* bone:argument(position): the value of the entry's data parameter there. */
static bool argument_import(void *context, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const HostState *state = context;
    const BoneProgramDescription *description = state->description;
    if (argument_count != 1 || state->arguments == NULL || arguments[0] < 0
        || (uint64_t)arguments[0] >= description->parameter_count
        || state->arguments[arguments[0]].kind == BONE_INTERPRETER_VALUE_INVALID) {
        return host_invalid_value(call);
    }
    if (!value_to_guest(description, description->parameters[arguments[0]].type,
            &state->arguments[arguments[0]], call, result)) {
        return host_fail(call, BONE_INTERPRETER_VALUE_LIMIT,
            "cannot place the entry point's argument in the module's memory");
    }
    return true;
}

/* Execution */

/*
 * Engine fuel granted per interpreter step. Fuel counts Wasm instructions, and
 * compiled Bone runs about five to eleven of them per interpreter step, so this
 * rate lets a program that fits a step budget in the interpreter fit it here
 * too while still stopping a runaway loop.
 */
#define FUEL_PER_STEP 16u

/* The imports a module can have; a module imports only those it uses. */
#define FILE_IMPORT_LIMIT 32
#define IMPORT_COUNT (4 + FILE_IMPORT_LIMIT)

static size_t host_imports(HostState *state, BoneWasmHostImport imports[IMPORT_COUNT],
    FileImport files[FILE_IMPORT_LIMIT]) {
    imports[0] = (BoneWasmHostImport){
        .name = BONE_WASM_IMPORT_ARGUMENT, .parameter_count = 1,
        .function = argument_import, .context = state,
    };
    imports[1] = (BoneWasmHostImport){
        .name = BONE_WASM_IMPORT_CONSOLE_WRITE, .parameter_count = 2,
        .function = console_write, .context = state,
    };
    imports[2] = (BoneWasmHostImport){
        .name = BONE_WASM_IMPORT_CONFIGURATION_READ, .parameter_count = 2,
        .function = configuration_read, .context = state,
    };
    imports[3] = (BoneWasmHostImport){
        .name = BONE_WASM_IMPORT_ERROR_CONSOLE_WRITE, .parameter_count = 2,
        .function = error_console_write, .context = state,
    };
    size_t operation_count = 0;
    const BoneHostFileOperation *operations = bone_host_file_operations(&operation_count);
    size_t count = 4;
    for (size_t index = 0; index < operation_count && index < FILE_IMPORT_LIMIT; ++index) {
        files[index] = (FileImport){.state = state, .operation = &operations[index]};
        (void)snprintf(files[index].name, sizeof(files[index].name), "%s.%s",
            operations[index].capability, operations[index].operation);
        imports[count++] = (BoneWasmHostImport){
            .name = files[index].name,
            .parameter_count = operations[index].parameter_count + 1,
            .function = file_operation, .context = &files[index],
        };
    }
    return count;
}

/*
 * The engine request for a call: of the limits, the call depth is enforced by
 * the module and the step count by engine fuel; all-zero limits leave both to
 * the module's own limit.
 */
static BoneWasmHostRequest host_request(const BoneWasmCliProgram *program,
    const BoneInterpreterLimits *limits, const BoneWasmHostImport *imports,
    size_t import_count) {
    static const BoneInterpreterLimits unset;
    bool limited = limits != NULL && memcmp(limits, &unset, sizeof(unset)) != 0;
    size_t call_depth = limited ? limits->call_depth : program->call_depth_limit;
    /* One frame per level of Bone call depth, plus the entry wrapper and the
       runtime routines the innermost function may be inside. */
    size_t frames = call_depth > SIZE_MAX - 8 ? SIZE_MAX : call_depth + 8;
    size_t frame_bytes = program->description.frame_bytes == 0
        ? 1 : program->description.frame_bytes;
    return (BoneWasmHostRequest){
        .bytes = program->bytes,
        .length = program->length,
        .imports = imports,
        .import_count = import_count,
        .call_depth_limit = call_depth,
        .fuel = !limited ? 0 : limits->steps > UINT64_MAX / FUEL_PER_STEP
            ? UINT64_MAX : (uint64_t)limits->steps * FUEL_PER_STEP,
        .memory_bytes = limited ? (uint64_t)limits->memory_bytes : 0,
        .stack_bytes = frames > (SIZE_MAX - 65536) / frame_bytes
            ? SIZE_MAX : frames * frame_bytes + 65536,
    };
}

/*
 * Translates the outcome of a call into the interpreter's result shape: a
 * value, or a diagnostic with the failure's code, location and message. A
 * failure without a location of its own is reported at the entry.
 */
static bool translate(const BoneProgramDescription *description, BoneWasmHostOutcome *outcome,
    BoneIrTypeKind result_kind, size_t entry_offset, BoneInterpreterResult *result) {
    bool returned = outcome->status == BONE_WASM_HOST_RETURNED;
    if (returned && result_kind == BONE_IR_TYPE_UNIT) {
        (void)bone_interpreter_value_unit(&result->value);
    } else if (returned && result_kind == BONE_IR_TYPE_BOOL) {
        (void)bone_interpreter_value_bool(&result->value, outcome->value != 0);
    } else if (returned) {
        (void)bone_interpreter_value_int64(&result->value, outcome->value);
    } else if (outcome->status == BONE_WASM_HOST_FAILED) {
        /* A failure with an empty span at 0, such as the memory limit, has no
           location of its own. */
        bool located = outcome->failure_span_start != 0 || outcome->failure_span_end != 0;
        result->diagnostic.code = (BoneInterpreterCode)outcome->failure_code;
        bone_program_description_locate(description,
            located ? outcome->failure_span_start : entry_offset, &result->diagnostic);
        if (located) result->diagnostic.span.end = outcome->failure_span_end;
        bone_interpreter_diagnostic_message(&result->diagnostic, "%.*s",
            outcome->failure_message_length > INT_MAX
                ? INT_MAX : (int)outcome->failure_message_length,
            outcome->failure_message == NULL ? "" : outcome->failure_message);
    } else if (outcome->status == BONE_WASM_HOST_OUT_OF_FUEL) {
        /* Fuel counts Wasm instructions, not interpreter steps, and the engine
           does not say where it ran out; the entry stands in for the location. */
        result->diagnostic.code = BONE_INTERPRETER_STEP_LIMIT;
        bone_program_description_locate(description, entry_offset, &result->diagnostic);
        bone_interpreter_diagnostic_message(&result->diagnostic, "step limit exceeded");
    } else {
        result->diagnostic.code = BONE_INTERPRETER_INTERNAL_INVARIANT;
        bone_program_description_locate(description, entry_offset, &result->diagnostic);
        bone_interpreter_diagnostic_message(&result->diagnostic, "Wasm backend: %s",
            outcome->error);
    }
    bone_wasm_host_outcome_free(outcome);
    return returned;
}

BoneArgumentsOutcome bone_wasm_cli_run_entrypoint(const BoneWasmCliProgram *program,
    const BoneWasmCliHost *host, const char *const *arguments, size_t argument_count,
    const BoneInterpreterLimits *limits, BoneInterpreterResult *result, bool *returned,
    char *error, size_t capacity) {
    if (program == NULL || host == NULL || result == NULL || returned == NULL) {
        return BONE_ARGUMENTS_EXHAUSTED;
    }
    bone_interpreter_result_init(result);
    *returned = false;
    const BoneProgramDescription *description = &program->description;
    size_t count = description->parameter_count;
    BoneInterpreterValue *values = calloc(count + 1, sizeof(*values));
    if (values == NULL) return BONE_ARGUMENTS_EXHAUSTED;
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_init(&values[index]);
    HostState state = {
        .description = description,
        .host = host,
        .arguments = values,
        .host_call_limit = limits == NULL ? SIZE_MAX : limits->host_calls,
    };
    BoneWasmHostImport imports[IMPORT_COUNT];
    FileImport files[FILE_IMPORT_LIMIT];
    size_t import_count = host_imports(&state, imports, files);
    BoneWasmHostRequest request = host_request(program, limits, imports, import_count);
    request.entry = description->entry;

    /* Each capability parameter receives its handle: its position, from 1. */
    int64_t *handles = calloc(count + 1, sizeof(*handles));
    size_t handle_count = 0;
    for (size_t index = 0; handles != NULL && index < count; ++index) {
        if (description->types[description->parameters[index].type].kind
            == BONE_DESCRIBED_CAPABILITY) handles[handle_count++] = (int64_t)index + 1;
    }
    request.arguments = handles;
    request.argument_count = handle_count;

    BoneArgumentsOutcome outcome = handles == NULL ? BONE_ARGUMENTS_EXHAUSTED
        : BONE_ARGUMENTS_BOUND;
    BoneWasmHostInstance *instance = NULL;
    BoneWasmHostOutcome ran;
    if (outcome == BONE_ARGUMENTS_BOUND && !bone_wasm_host_open(&request, &instance, &ran)) {
        (void)translate(description, &ran, BONE_IR_TYPE_UNIT, description->entry_offset,
            result);
    } else if (outcome == BONE_ARGUMENTS_BOUND) {
        outcome = bone_program_read_arguments(description, arguments, argument_count,
            values, error, capacity);
        if (outcome == BONE_ARGUMENTS_BOUND) {
            (void)bone_wasm_host_call(instance, &request, &ran);
            *returned = translate(description, &ran,
                description->result == BONE_ENTRYPOINT_RESULT_UNIT
                    ? BONE_IR_TYPE_UNIT : BONE_IR_TYPE_INT64,
                description->entry_offset, result);
        }
    }
    bone_wasm_host_close(instance);
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_free(&values[index]);
    free(values);
    free(handles);
    return outcome;
}

bool bone_wasm_cli_run_test(BoneWasmCliProgram *program,
    const BoneValidatedIr *validated, size_t callable,
    const BoneInterpreterRequest *request, BoneInterpreterResult *result) {
    if (result == NULL) return false;
    bone_interpreter_result_init(result);
    for (size_t index = 0; program != NULL && validated != NULL && request != NULL
        && index < program->entry_count; ++index) {
        if (program->entries[index] != callable) continue;
        const BoneIrCallable *test = &validated->ir.callables[callable];
        HostState state = {.description = &program->description, .host_call_limit = 0};
        BoneWasmHostImport imports[IMPORT_COUNT];
        FileImport files[FILE_IMPORT_LIMIT];
        size_t import_count = host_imports(&state, imports, files);
        BoneWasmHostRequest call = host_request(program, &request->limits, imports,
            import_count);
        call.entry = program->exports[index];
        BoneWasmHostOutcome outcome;
        if (program->instance != NULL
            || bone_wasm_host_open(&call, &program->instance, &outcome)) {
            (void)bone_wasm_host_call(program->instance, &call, &outcome);
        }
        return translate(&program->description, &outcome,
            validated->ir.types[test->result].kind, test->span.start, result);
    }
    result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
    bone_interpreter_diagnostic_message(&result->diagnostic, "%s",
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

bool bone_wasm_cli_is_module(const char *path) {
    size_t length = strlen(path);
    return length > 5 && strcmp(path + length - 5, ".wasm") == 0;
}

bool bone_wasm_cli_open_module(const char *path, BoneWasmCliProgram **program,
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

const char *bone_wasm_cli_program_path(const BoneWasmCliProgram *program) {
    return program->description.program;
}

bool bone_wasm_cli_returns_status(const BoneWasmCliProgram *program) {
    return program->description.result == BONE_ENTRYPOINT_RESULT_INT64;
}

const char *bone_wasm_cli_entry(const BoneWasmCliProgram *program) {
    return program->description.entry;
}

size_t bone_wasm_cli_parameter_count(const BoneWasmCliProgram *program) {
    return program->description.parameter_count;
}

void bone_wasm_cli_parameter(const BoneWasmCliProgram *program, size_t index,
    const char **name, const char **capability) {
    const BoneProgramDescription *description = &program->description;
    const BoneDescribedType *type = &description->types[description->parameters[index].type];
    *name = description->parameters[index].name;
    *capability = type->kind == BONE_DESCRIBED_CAPABILITY ? type->name : NULL;
}

/* bone build */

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

int bone_wasm_cli_build(int argc, char **argv, size_t call_depth_limit) {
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
        fputs("usage: bone build [-O] <file.bone|package-directory> -o <out.wasm>\n", stderr);
        return 2;
    }
    const char *path = operands[0];
    const char *output = operands[2];
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneValidatedIr *validated = NULL;
    int status = 1;
    if (outcome == BONE_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "bone: %s\n", bone_compilation_error(session));
    } else if (outcome != BONE_COMPILATION_SUCCEEDED
        || bone_compilation_diagnostic_count(session) != 0) {
        (void)bone_compilation_diagnostics_render_human(stderr, session);
        const char *limit = bone_compilation_resource_limit(session);
        if (limit != NULL) {
            fprintf(stderr, "bone: compilation stopped at a compiler resource limit: %s\n",
                limit);
        } else if (outcome != BONE_COMPILATION_SUCCEEDED
            && bone_compilation_diagnostic_count(session) == 0) {
            fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        }
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        /* Reported above. */
    } else if (bone_compilation_take_ir(session, &validated) != BONE_COMPILATION_SUCCEEDED
        || validated == NULL) {
        fputs("bone: validated compilation result is unavailable\n", stderr);
    } else {
        size_t length = 0;
        const char *reason = NULL;
        uint8_t *bytes = build_module(validated, false, call_depth_limit, optimize, &length,
            &reason);
        if (bytes == NULL && reason != NULL) {
            fprintf(stderr, "bone: build: %s: %s\n", path, reason);
        } else if (bytes != NULL && !write_file(output, bytes, length)) {
            fprintf(stderr, "bone: build: cannot write '%s': %s\n", output, strerror(errno));
        } else if (bytes != NULL) {
            status = 0;
        }
        free(bytes);
    }
    bone_validated_ir_free(validated);
    bone_compilation_free(session);
    return status;
}

#endif
