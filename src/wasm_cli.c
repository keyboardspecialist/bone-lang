#define _POSIX_C_SOURCE 200809L

#include "wasm_cli.h"

#include <stdio.h>
#include <string.h>

/* `-O` names an optimizer, and there is none yet. */
static bool refuse_optimize(int argc, char **argv) {
    for (int index = 2; index < argc; ++index) {
        if (strcmp(argv[index], "-O") == 0) {
            fputs("bone: -O: there is no optimizer yet\n", stderr);
            return true;
        }
    }
    return false;
}

#ifndef BONE_CLI_HAS_WASM

bool bone_wasm_cli_enabled(const char *command) {
    fprintf(stderr, "bone: %s: Wasm backend is disabled (BONE_ENABLE_WASM_BACKEND=OFF)\n",
        command);
    return false;
}

int bone_wasm_cli_build(int argc, char **argv) {
    if (refuse_optimize(argc, argv)) return 2;
    (void)bone_wasm_cli_enabled("build");
    return 1;
}

bool bone_wasm_cli_compile(const char *path, BoneWasmCliProgram **program) {
    (void)path;
    (void)program;
    return false;
}

bool bone_wasm_cli_compile_tests(const char *path, size_t call_depth_limit,
    BoneWasmCliProgram **program) {
    (void)path;
    (void)call_depth_limit;
    (void)program;
    return false;
}

size_t bone_wasm_cli_test_count(const BoneWasmCliProgram *program) {
    (void)program;
    return 0;
}

void bone_wasm_cli_program_free(BoneWasmCliProgram *program) {
    (void)program;
}

bool bone_wasm_cli_run_test(BoneWasmCliProgram *program, size_t test, size_t offset,
    const BoneInterpreterRequest *request, BoneInterpreterResult *result,
    BoneInterpreterExplanation *explanation) {
    (void)program;
    (void)test;
    (void)offset;
    (void)request;
    (void)result;
    (void)explanation;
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

#include "bone/prelude.h"
#include "bone/wasm_host.h"

#include "embedded_compiler.h"
#include "host_files.h"
#include "program_description.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#define SECTION_NAME "bone"

struct BoneWasmCliProgram {
    uint8_t *bytes;
    size_t length;
    /* Wasmtime's compilation of bytes, when there is one: the embedded
       compiler's. Not owned. */
    const uint8_t *serialized;
    size_t serialized_length;
    BoneProgramDescription description;
    /* A module of tests: the export of each test, in the order of the tests. */
    char **exports;
    size_t entry_count;
    /* The limit a run gets when its request sets none. */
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
    bone_program_description_free(&program->description);
    free(program->bytes);
    free(program);
}

/* Modules */

/* An unsigned LEB128 number of at most 35 bits at *at, below end. */
static bool read_leb(const uint8_t *bytes, size_t end, size_t *at, size_t *value) {
    *value = 0;
    for (unsigned shift = 0; *at < end && shift < 35; shift += 7) {
        uint8_t byte = bytes[(*at)++];
        *value |= (size_t)(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0) return true;
    }
    return false;
}

/* The exports of a module of tests named `test:N`, in order, from the
   export section at contents. */
static bool test_exports(const uint8_t *contents, size_t size, BoneWasmCliProgram *program) {
    size_t at = 0;
    size_t count = 0;
    if (!read_leb(contents, size, &at, &count) || count > size) return false;
    program->exports = calloc(count + 1, sizeof(*program->exports));
    if (program->exports == NULL) return false;
    for (size_t index = 0; index < count; ++index) {
        size_t name_length = 0;
        size_t item = 0;
        if (!read_leb(contents, size, &at, &name_length) || name_length > size - at
            || size - at - name_length < 1) return false;
        const uint8_t *name = contents + at;
        at += name_length;
        uint8_t kind = contents[at++];
        if (!read_leb(contents, size, &at, &item)) return false;
        if (kind != 0 || name_length < 5 || memcmp(name, "test:", 5) != 0) continue;
        char *copy = malloc(name_length + 1);
        if (copy == NULL) return false;
        memcpy(copy, name, name_length);
        copy[name_length] = '\0';
        program->exports[program->entry_count++] = copy;
    }
    return true;
}

/*
 * Reads a module's last "bone" custom section, the description of its
 * program, and for a module of tests its tests' exports. A module that is
 * not one of tests must describe an entry point.
 */
static const char *open_bytes(uint8_t *bytes, size_t length, bool tests,
    BoneWasmCliProgram **program) {
    static const uint8_t header[8] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    if (length < sizeof(header) || memcmp(bytes, header, sizeof(header)) != 0) {
        return "the file is not a WebAssembly module";
    }
    BoneWasmCliProgram *opened = calloc(1, sizeof(*opened));
    if (opened == NULL) return "out of memory";
    const uint8_t *section = NULL;
    size_t section_length = 0;
    size_t offset = sizeof(header);
    const char *failure = NULL;
    while (failure == NULL && offset < length) {
        uint8_t id = bytes[offset++];
        size_t size = 0;
        if (!read_leb(bytes, length, &offset, &size) || size > length - offset) {
            failure = "the file is not a WebAssembly module";
            break;
        }
        const uint8_t *contents = bytes + offset;
        offset += size;
        if (id == 7 && tests && !test_exports(contents, size, opened)) {
            failure = "the module's exports cannot be read";
        }
        if (id != 0) continue;
        size_t name_length = 0;
        size_t at = 0;
        if (read_leb(contents, size, &at, &name_length) && name_length <= size - at
            && name_length == strlen(SECTION_NAME)
            && memcmp(contents + at, SECTION_NAME, name_length) == 0) {
            section = contents + at + name_length;
            section_length = size - at - name_length;
        }
    }
    if (failure == NULL && section == NULL) failure = "the module was not built by bone build";
    if (failure == NULL) {
        failure = bone_program_description_decode(section, section_length,
            &opened->description);
    }
    if (failure == NULL && !tests && opened->description.entry == NULL) {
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
        .serialized = program->serialized,
        .serialized_length = program->serialized_length,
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

size_t bone_wasm_cli_test_count(const BoneWasmCliProgram *program) {
    return program == NULL ? 0 : program->entry_count;
}

/* The operators a comparison that explains a test can have. */
static const char *const comparisons[] = {"==", "!=", "<", "<=", ">", ">="};

/*
 * The explanation of the false test just run, which the module left in
 * bone_test_explanation (compiler/wasm_emit_tests.bone): lines of the
 * conjunct's offset, line and column, its source, and for a comparison its
 * operator and operands. False when there is none.
 */
static bool read_explanation(BoneWasmCliProgram *program,
    BoneInterpreterExplanation *explanation) {
    int64_t address = 0;
    const uint8_t *memory = NULL;
    size_t size = 0;
    int64_t length = 0;
    if (!bone_wasm_host_global(program->instance, BONE_WASM_EXPORT_TEST_EXPLANATION, &address)
        || address <= 0 || !bone_wasm_host_instance_memory(program->instance, &memory, &size)
        || (uint64_t)address > size || size - (uint64_t)address < 8) return false;
    for (size_t byte = 0; byte < 8; ++byte) {
        length |= (int64_t)((uint64_t)memory[(uint64_t)address + byte] << (8 * byte));
    }
    if (length < 0 || (uint64_t)length > size - (uint64_t)address - 8) return false;
    const char *text = (const char *)memory + address + 8;
    const char *end = text + length;
    char *parts[5] = {NULL, NULL, NULL, NULL, NULL};
    size_t count = 0;
    bool built = true;
    for (const char *at = text; built && count < 5 && at <= end;) {
        const char *stop = memchr(at, '\n', (size_t)(end - at));
        if (stop == NULL) stop = end;
        parts[count] = malloc((size_t)(stop - at) + 1);
        built = parts[count] != NULL;
        if (built) {
            memcpy(parts[count], at, (size_t)(stop - at));
            parts[count][stop - at] = '\0';
            ++count;
        }
        at = stop + 1;
    }
    size_t offset = 0;
    size_t line = 0;
    size_t column = 0;
    built = built && (count == 2 || count == 5)
        && sscanf(parts[0], "%zu %zu %zu", &offset, &line, &column) == 3;
    const char *operator_text = NULL;
    for (size_t index = 0; built && count == 5 && index < 6; ++index) {
        if (strcmp(parts[2], comparisons[index]) == 0) operator_text = comparisons[index];
    }
    built = built && (count == 2 || operator_text != NULL);
    if (built) {
        explanation->conjunct = 0;
        explanation->location.file_offset = offset;
        explanation->location.line = line;
        explanation->location.column = column;
        explanation->source = parts[1];
        parts[1] = NULL;
        if (count == 5) {
            explanation->operator_text = operator_text;
            explanation->left = parts[3];
            explanation->right = parts[4];
            parts[3] = NULL;
            parts[4] = NULL;
        }
    }
    for (size_t index = 0; index < 5; ++index) free(parts[index]);
    return built;
}

bool bone_wasm_cli_run_test(BoneWasmCliProgram *program, size_t test, size_t offset,
    const BoneInterpreterRequest *request, BoneInterpreterResult *result,
    BoneInterpreterExplanation *explanation) {
    if (result == NULL) return false;
    bone_interpreter_result_init(result);
    if (program == NULL || request == NULL || test >= program->entry_count) {
        result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
        bone_interpreter_diagnostic_message(&result->diagnostic, "%s",
            "test request must select a test of the module");
        return false;
    }
    HostState state = {.description = &program->description, .host_call_limit = 0};
    BoneWasmHostImport imports[IMPORT_COUNT];
    FileImport files[FILE_IMPORT_LIMIT];
    size_t import_count = host_imports(&state, imports, files);
    BoneWasmHostRequest call = host_request(program, &request->limits, imports, import_count);
    call.entry = program->exports[test];
    BoneWasmHostOutcome outcome;
    if (program->instance != NULL
        || bone_wasm_host_open(&call, &program->instance, &outcome)) {
        (void)bone_wasm_host_call(program->instance, &call, &outcome);
    }
    bool returned = translate(&program->description, &outcome, BONE_IR_TYPE_BOOL, offset,
        result);
    if (returned && explanation != NULL && result->value.kind == BONE_INTERPRETER_VALUE_BOOL
        && !result->value.as.boolean) {
        (void)read_explanation(program, explanation);
    }
    return returned;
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
    *reason = open_bytes(bytes, length, false, program);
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

/* Files */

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

/* The embedded compiler */

/* The call-depth limit the compiler runs with, as `bone run` gives a program. */
#define COMPILER_CALL_DEPTH 10000u

/* What the compiler wrote on its console, and the program it builds. */
typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
} Report;

static bool report_write(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    (void)receiver;
    Report *report = context;
    if (argument_count != 1 || arguments[0].kind != BONE_HOST_VALUE_TEXT) {
        failure->bytes = "Console.write received an invalid argument";
        failure->length = strlen(failure->bytes);
        return false;
    }
    size_t length = arguments[0].as.text.length;
    if (report->capacity - report->length <= length) {
        size_t capacity = (report->length + length + 1) * 2;
        char *grown = realloc(report->bytes, capacity);
        if (grown == NULL) {
            failure->bytes = "the host ran out of memory";
            failure->length = strlen(failure->bytes);
            return false;
        }
        report->bytes = grown;
        report->capacity = capacity;
    }
    if (length != 0) memcpy(report->bytes + report->length, arguments[0].as.text.bytes, length);
    report->length += length;
    report->bytes[report->length] = '\0';
    memset(result, 0, sizeof(*result));
    result->kind = BONE_HOST_VALUE_UNIT;
    return true;
}

static bool error_write(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    (void)context;
    (void)receiver;
    (void)failure;
    if (argument_count == 1 && arguments[0].as.text.length != 0) {
        (void)fwrite(arguments[0].as.text.bytes, 1, arguments[0].as.text.length, stderr);
    }
    memset(result, 0, sizeof(*result));
    result->kind = BONE_HOST_VALUE_UNIT;
    return true;
}

/*
 * The compiler module bone embeds (B), opened to run with the call-depth
 * limit `bone run` gives a program and Wasmtime's compilation of it. NULL
 * when there is none, as in the bone that builds it.
 */
static BoneWasmCliProgram *open_compiler(const char **reason) {
    const uint8_t *module = NULL;
    size_t length = 0;
    const uint8_t *serialized = NULL;
    size_t serialized_length = 0;
    *reason = "this bone embeds no compiler";
    if (!bone_embedded_compiler(&module, &length, &serialized, &serialized_length)) {
        return NULL;
    }
    uint8_t *copy = malloc(length);
    if (copy == NULL) {
        *reason = "out of memory";
        return NULL;
    }
    memcpy(copy, module, length);
    BoneWasmCliProgram *compiler = NULL;
    *reason = open_bytes(copy, length, false, &compiler);
    if (*reason != NULL) {
        free(copy);
        return NULL;
    }
    compiler->serialized = serialized;
    compiler->serialized_length = serialized_length;
    compiler->call_depth_limit = COMPILER_CALL_DEPTH;
    return compiler;
}

/* Appends count copies of piece to text, which has room. */
static void append(char *text, const char *piece, size_t count) {
    for (size_t index = 0; index < count; ++index) strcat(text, piece);
}

/*
 * Where the compiler reads path from, as valid_path requires: a directory to
 * grant as its source, path below it, and the prefix that names that
 * directory in the module, so it names files as path does. A path from the
 * working directory is read there, one that leads up out of it from as far
 * up, and an absolute path from `/`. False when memory runs out.
 */
static bool place_source(const char *path, char **root, char **relative, char **prefix) {
    char *absolute = NULL;
    size_t length = strlen(path);
    *root = NULL;
    *relative = NULL;
    *prefix = NULL;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const char *from = absolute != NULL ? absolute : path;
        bool rooted = from[0] == '/';
        char *components = strdup(from);
        char **kept = calloc(strlen(from) / 2 + 2, sizeof(*kept));
        if (components == NULL || kept == NULL) {
            free(components);
            free(kept);
            free(absolute);
            return false;
        }
        size_t count = 0;
        size_t up = 0;
        char *rest = NULL;
        for (char *component = strtok_r(components, "/", &rest); component != NULL;
            component = strtok_r(NULL, "/", &rest)) {
            if (strcmp(component, ".") == 0) continue;
            if (strcmp(component, "..") != 0) kept[count++] = component;
            else if (count != 0) --count;
            else if (!rooted) ++up;
        }
        if (count != 0) {
            *relative = calloc(strlen(from) + 1, 1);
            *root = calloc(3 * up + 2, 1);
            *prefix = calloc(3 * up + 2, 1);
            if (*relative != NULL && *root != NULL && *prefix != NULL) {
                for (size_t index = 0; index < count; ++index) {
                    if (index != 0) strcat(*relative, "/");
                    strcat(*relative, kept[index]);
                }
                if (rooted) {
                    strcpy(*root, "/");
                    strcpy(*prefix, "/");
                } else if (up == 0) {
                    strcpy(*root, ".");
                } else {
                    append(*root, "../", up);
                    (*root)[strlen(*root) - 1] = '\0';
                    append(*prefix, "../", up);
                }
            }
            free(components);
            free(kept);
            free(absolute);
            return *relative != NULL && *root != NULL && *prefix != NULL;
        }
        free(components);
        free(kept);
        /* "." or "..": the directory it names, from `/`. */
        if (absolute != NULL || length == 0) break;
        absolute = realpath(path, NULL);
        if (absolute == NULL) break;
    }
    free(absolute);
    *relative = strdup(path);
    *root = strdup(".");
    *prefix = strdup("");
    return *relative != NULL && *root != NULL && *prefix != NULL;
}

/* The line of report after the first, and those after it up to count. */
static char *report_lines(const char *report, size_t count) {
    const char *start = strchr(report, '\n');
    start = start == NULL ? report + strlen(report) : start + 1;
    const char *end = start;
    for (size_t index = 0; index < count && *end != '\0'; ++index) {
        const char *stop = strchr(end, '\n');
        end = stop == NULL ? end + strlen(end) : stop + 1;
    }
    size_t length = (size_t)(end - start);
    while (length != 0 && start[length - 1] == '\n') --length;
    char *lines = malloc(length + 1);
    if (lines == NULL) return NULL;
    memcpy(lines, start, length);
    lines[length] = '\0';
    for (char *at = lines; (at = strchr(at, '\n')) != NULL;) *at = ';';
    return lines;
}

/*
 * Builds the program at path with the embedded compiler, as `--build`
 * (`--build-tests` with tests) in compiler/wasm_build.bone, in memory: the
 * sources are read from a directory (place_source), the prelude and the
 * module are in memory. On failure says why on stderr, after what, and
 * returns NULL.
 */
static uint8_t *build_in_compiler(const char *path, bool tests, const char *what,
    size_t *length) {
    const char *reason = NULL;
    BoneWasmCliProgram *compiler = open_compiler(&reason);
    if (compiler == NULL) {
        fprintf(stderr, "bone: %s: %s\n", what, reason);
        return NULL;
    }
    char *root = NULL;
    char *relative = NULL;
    char *prefix = NULL;
    char *argument = NULL;
    char *module_name = NULL;
    Report report = {0};
    BoneHostFiles *files = bone_host_files_create();
    bool ready = files != NULL && place_source(path, &root, &relative, &prefix);
    if (ready) {
        argument = malloc(strlen(prefix) + sizeof("--prefix="));
        module_name = malloc(strlen(relative) + sizeof(".wasm"));
        ready = argument != NULL && module_name != NULL;
    }
    if (ready) {
        strcpy(argument, "--prefix=");
        strcat(argument, prefix);
        strcpy(module_name, relative);
        for (char *at = module_name; *at != '\0'; ++at) {
            if (*at == '/') *at = '_';
        }
        strcat(module_name, ".wasm");
    }
    reason = "out of memory";
    /* The compiler's entry: main(source, prelude, out, console, errors, paths). */
    const char *const prelude_path[] = {"prelude.bone"};
    const uint8_t *const prelude_bytes[] = {(const uint8_t *)bone_prelude_source};
    const size_t prelude_length[] = {bone_prelude_source_length};
    if (ready && (!bone_host_files_open_followed_root(files, 1, "ReadDirectory", root, &reason)
            || !bone_host_files_memory_root(files, 2, "ReadDirectory", prelude_path,
                prelude_bytes, prelude_length, 1, &reason)
            || !bone_host_files_memory_root(files, 3, "Directory", NULL, NULL, NULL, 0,
                &reason))) {
        ready = false;
    }
    uint8_t *bytes = NULL;
    if (!ready) {
        fprintf(stderr, "bone: %s: cannot grant the compiler its sources at '%s': %s\n", what,
            root == NULL ? path : root, reason);
    } else {
        BoneWasmCliHost host = {
            .console_write = report_write,
            .error_console_write = error_write,
            .context = &report,
            .files = files,
        };
        const char *arguments[3] = {tests ? "--build-tests" : "--build", argument, relative};
        BoneInterpreterResult result;
        bool returned = false;
        char error[512] = "";
        BoneArgumentsOutcome bound = bone_wasm_cli_run_entrypoint(compiler, &host,
            prefix[0] == '\0' ? (const char *const[]){arguments[0], relative} : arguments,
            prefix[0] == '\0' ? 2 : 3, NULL, &result, &returned, error, sizeof(error));
        const char *line = report.bytes == NULL ? "" : report.bytes;
        size_t heading = strlen("@@ ") + strlen(relative) + 1;
        size_t count = 0;
        if (bound != BONE_ARGUMENTS_BOUND) {
            fprintf(stderr, "bone: %s: the compiler cannot be run: %s\n", what, error);
        } else if (!returned) {
            fprintf(stderr, "bone: %s: the compiler failed: %s\n", what,
                result.diagnostic.message == NULL ? "" : result.diagnostic.message);
        } else if (result.value.as.integer != 0) {
            fprintf(stderr, "bone: %s: the compiler failed with exit status %lld\n", what,
                (long long)result.value.as.integer);
        } else if (strlen(line) < heading || strncmp(line + 3, relative, heading - 4) != 0) {
            fprintf(stderr, "bone: %s: the compiler reported nothing on '%s'\n", what, path);
        } else if (strncmp(line + heading, "built ", 6) == 0) {
            const uint8_t *built = NULL;
            if (!bone_host_files_memory_file(files, 3, module_name, &built, length)) {
                fprintf(stderr, "bone: %s: the compiler wrote no module\n", what);
            } else if ((bytes = malloc(*length == 0 ? 1 : *length)) == NULL) {
                fprintf(stderr, "bone: %s: out of memory\n", what);
            } else {
                memcpy(bytes, built, *length);
            }
        } else if (sscanf(line + heading, "rejected %zu", &count) == 1
            || sscanf(line + heading, "unsupported %zu", &count) == 1) {
            char *lines = report_lines(line, count);
            bool unsupported = line[heading] == 'u';
            fprintf(stderr, "bone: %s: %s%s\n", what,
                unsupported ? "the WebAssembly back end does not support this yet: " : "",
                lines == NULL ? "out of memory" : lines);
            free(lines);
        } else {
            fprintf(stderr, "bone: %s: the compiler reported: %s", what, line);
        }
        bone_interpreter_result_free(&result);
    }
    bone_host_files_free(files);
    free(report.bytes);
    free(module_name);
    free(argument);
    free(prefix);
    free(relative);
    free(root);
    bone_wasm_cli_program_free(compiler);
    return bytes;
}

bool bone_wasm_cli_compile(const char *path, BoneWasmCliProgram **program) {
    *program = NULL;
    size_t length = 0;
    uint8_t *bytes = build_in_compiler(path, false, "the Wasm backend cannot run the program",
        &length);
    if (bytes == NULL) return false;
    const char *reason = open_bytes(bytes, length, false, program);
    if (reason != NULL) {
        free(bytes);
        fprintf(stderr, "bone: the Wasm backend cannot run the program: %s\n", reason);
    }
    return *program != NULL;
}

bool bone_wasm_cli_compile_tests(const char *path, size_t call_depth_limit,
    BoneWasmCliProgram **program) {
    *program = NULL;
    size_t length = 0;
    uint8_t *bytes = build_in_compiler(path, true, "the Wasm backend cannot run the tests",
        &length);
    if (bytes == NULL) return false;
    const char *reason = open_bytes(bytes, length, true, program);
    if (reason != NULL) {
        free(bytes);
        fprintf(stderr, "bone: the Wasm backend cannot run the tests: %s\n", reason);
        return false;
    }
    (*program)->call_depth_limit = call_depth_limit;
    return true;
}

int bone_wasm_cli_serialize_compiler(const char *module, const char *output) {
    BoneWasmCliProgram *compiler = NULL;
    const char *reason = NULL;
    if (!bone_wasm_cli_open_module(module, &compiler, &reason)) {
        fprintf(stderr, "bone: %s: %s\n", module, reason);
        return 1;
    }
    compiler->call_depth_limit = COMPILER_CALL_DEPTH;
    BoneWasmHostRequest request = host_request(compiler, NULL, NULL, 0);
    request.entry = compiler->description.entry;
    uint8_t *bytes = NULL;
    size_t length = 0;
    BoneWasmHostOutcome outcome;
    int status = 0;
    if (!bone_wasm_host_serialize(&request, &bytes, &length, &outcome)) {
        fprintf(stderr, "bone: %s: %s\n", module, outcome.error);
        status = 1;
    } else if (!write_file(output, bytes, length)) {
        fprintf(stderr, "bone: cannot write '%s': %s\n", output, strerror(errno));
        status = 1;
    }
    free(bytes);
    bone_wasm_cli_program_free(compiler);
    return status;
}

/* bone build */

int bone_wasm_cli_build(int argc, char **argv) {
    if (refuse_optimize(argc, argv)) return 2;
    if (argc != 5 || argv[2][0] == '\0' || argv[2][0] == '-' || strcmp(argv[3], "-o") != 0
        || argv[4][0] == '\0') {
        fputs("usage: bone build <file.bone|package-directory> -o <out.wasm>\n", stderr);
        return 2;
    }
    const char *path = argv[2];
    const char *output = argv[4];
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    /* The checks and their diagnostics; the embedded compiler builds the module. */
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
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
    bone_compilation_free(session);
    if (outcome == BONE_COMPILATION_SUCCEEDED) {
        size_t what_length = strlen("build: ") + strlen(path) + 1;
        char *what = malloc(what_length);
        size_t length = 0;
        uint8_t *bytes = NULL;
        if (what == NULL) {
            fputs("bone: out of memory\n", stderr);
        } else {
            (void)snprintf(what, what_length, "build: %s", path);
            bytes = build_in_compiler(path, false, what, &length);
        }
        if (bytes != NULL && !write_file(output, bytes, length)) {
            fprintf(stderr, "bone: build: cannot write '%s': %s\n", output, strerror(errno));
        } else if (bytes != NULL) {
            status = 0;
        }
        free(bytes);
        free(what);
    }
    return status;
}

#endif
