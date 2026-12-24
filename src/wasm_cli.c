#define _XOPEN_SOURCE 700

#include "wasm_cli.h"

#include "embedded_compiler.h"
#include "host_files.h"
#include "prelude.h"
#include "program_description.h"
#include "wasm_host.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

#define SECTION_NAME "bone"

struct BoneWasmCliProgram {
    uint8_t *bytes;
    size_t length;
    /* Wasmtime's compilation of bytes, when there is one: the embedded
       compiler's. Not owned. */
    const uint8_t *serialized;
    size_t serialized_length;
    /* Whether this is the compiler `bone` embeds: only it is served
       PackagePaths and ProbeModules, and only open_compiler sets this. */
    bool embedded;
    BoneProgramDescription description;
    /* A module of tests: the export of each test, in the order of the tests. */
    char **exports;
    size_t entry_count;
    /* The limit a run gets when its request sets none. */
    size_t call_depth_limit;
    /* Opened by the first test run and reused by the others. */
    BoneWasmHostInstance *instance;
};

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

/* A copy of the bytes from start to end. */
static char *copy_text(const char *start, const char *end) {
    char *copy = malloc((size_t)(end - start) + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, start, (size_t)(end - start));
    copy[end - start] = '\0';
    return copy;
}

/*
 * The module's imports. A capability operation is served by the callback
 * `bone run` gives for it; values cross in the module's representation
 * (docs/wasm-backend.md). The program arguments, read before the call, are
 * served through `bone:argument`.
 */
typedef struct {
    const BoneProgramDescription *description;
    const BoneWasmCliHost *host;
    const BoneHostValue *arguments;
    /* Whether the module is the compiler `bone` embeds. */
    bool embedded;
    /* The modules of probes it loaded, by handle from PROBE_HANDLE on. */
    BoneWasmCliProgram **probes;
    size_t probe_count;
} HostState;

static bool host_fail(BoneWasmHostCall *call, BoneRuntimeCode code, const char *message) {
    bone_wasm_host_fail(call, (int32_t)code, message, strlen(message));
    return false;
}

static bool host_invalid_value(BoneWasmHostCall *call) {
    return host_fail(call, BONE_RUNTIME_INTERNAL_INVARIANT,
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
static bool host_receiver(const HostState *state, int64_t handle, const char *capability) {
    const BoneProgramDescription *description = state->description;
    if (handle < 1 || (uint64_t)handle > description->parameter_count) return false;
    const BoneDescribedType *type =
        &description->types[description->parameters[handle - 1].type];
    return type->kind == BONE_DESCRIBED_CAPABILITY && strcmp(type->name, capability) == 0;
}

static bool host_unbound(BoneWasmHostCall *call, const char *operation) {
    char message[160];
    (void)snprintf(message, sizeof(message),
        "capability operation '%s' is not allowed for this root", operation);
    return host_fail(call, BONE_RUNTIME_UNBOUND_OPERATION, message);
}

/* Calls the callback of an operation whose one argument is a Text. */
static bool host_operation(HostState *state, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, const char *capability, const char *operation,
    BoneHostOperation callback, BoneHostValue *result) {
    int64_t handle = argument_count == 2 ? arguments[0] : 0;
    if (!host_receiver(state, handle, capability) || callback == NULL) {
        return host_unbound(call, operation);
    }
    BoneHostValue text;
    if (!host_text(call, arguments[1], &text)) return host_invalid_value(call);
    BoneHostFailure failure = {0};
    memset(result, 0, sizeof(*result));
    if (!callback(state->host->context, (uint64_t)handle, &text, 1, result, &failure)) {
        size_t length = 0;
        const char *message = bone_host_failure_message(&failure, &length);
        bone_wasm_host_fail(call, (int32_t)BONE_RUNTIME_HOST_ERROR, message, length);
        return false;
    }
    return true;
}

static bool host_result_mismatch(BoneWasmHostCall *call) {
    return host_fail(call, BONE_RUNTIME_TYPE_INVARIANT,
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
        return host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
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
        return host_unbound(call, operation->operation);
    }
    BoneHostValue values[4];
    for (size_t index = 0; index < operation->parameter_count; ++index) {
        if (!host_text(call, arguments[1 + index], &values[index])) {
            return host_invalid_value(call);
        }
    }
    BoneHostFailure failure = {0};
    BoneHostValue value = {0};
    if (!operation->callback(state->host->files, (uint64_t)handle, values,
            operation->parameter_count, &value, &failure)) {
        size_t length = 0;
        const char *message = bone_host_failure_message(&failure, &length);
        bone_wasm_host_fail(call, (int32_t)BONE_RUNTIME_HOST_ERROR, message, length);
        return false;
    }
    bool failed = value.kind == BONE_HOST_VALUE_FAILED;
    if (failed && (!operation->fails || value.as.failed.index != 1)) {
        return host_fail(call, BONE_RUNTIME_TYPE_INVARIANT,
            "host operation error is not of a type the operation fails with");
    }
    int64_t slots[2] = {failed ? (int64_t)value.as.failed.index : 0, 0};
    bool placed = host_value_to_guest(call, failed ? value.as.failed.error : &value,
        &slots[1], 0);
    if (placed && operation->fails) placed = guest_object(call, slots, 2, result);
    else if (placed) *result = slots[1];
    if (!placed) {
        return host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
    }
    return true;
}

/*
 * Builds the guest value of a value read from the arguments, as the module
 * lays values out: a fresh list or map has no owner.
 */
static bool value_to_guest(const BoneProgramDescription *description, size_t type_index,
    const BoneHostValue *value, BoneWasmHostCall *call, int64_t *output) {
    const BoneDescribedType *type = &description->types[type_index];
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
            /* Bytes are laid out as text is. */
            return guest_text(value->as.text.bytes, value->as.text.length, call, output);
        case BONE_HOST_VALUE_DISTINCT:
            return value_to_guest(description, description->members[type->first].type,
                &value->as.aggregate.items[0], call, output);
        case BONE_HOST_VALUE_TUPLE:
        case BONE_HOST_VALUE_RECORD:
        case BONE_HOST_VALUE_ENUM:
        case BONE_HOST_VALUE_LIST:
        case BONE_HOST_VALUE_MAP: {
            bool enumeration = value->kind == BONE_HOST_VALUE_ENUM;
            bool map = value->kind == BONE_HOST_VALUE_MAP;
            bool collection = map || value->kind == BONE_HOST_VALUE_LIST;
            size_t items = value->as.aggregate.count;
            size_t length = map ? items / 2 : items;
            size_t header = enumeration ? 1 : collection ? 3 : 0;
            if (items > (SIZE_MAX / 8) - header - 1) return false;
            int64_t *slots = malloc((header + items + 1) * sizeof(*slots));
            if (slots == NULL) return false;
            /* The members whose types the items have. */
            size_t first = type->first;
            if (enumeration) {
                slots[0] = (int64_t)value->as.aggregate.variant;
                first = description->variants[type->first + value->as.aggregate.variant].first;
            } else if (collection) {
                slots[0] = 0;
                slots[1] = (int64_t)length;
                slots[2] = (int64_t)length;
            }
            bool built = true;
            for (size_t index = 0; built && index < items; ++index) {
                size_t member = !collection ? first + index
                    : map ? type->first + index % 2 : type->first;
                built = value_to_guest(description, description->members[member].type,
                    &value->as.aggregate.items[index], call, &slots[header + index]);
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
        || state->arguments[arguments[0]].kind == BONE_HOST_VALUE_INVALID) {
        return host_invalid_value(call);
    }
    if (!value_to_guest(description, description->parameters[arguments[0]].type,
            &state->arguments[arguments[0]], call, result)) {
        return host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
            "cannot place the entry point's argument in the module's memory");
    }
    return true;
}

/* The outcome `[0][value]` of a host operation that can fail, or, when
   refused is not NULL, `[1][error]` with the record Refused, whose one field
   is the reason. */
static bool host_outcome(BoneWasmHostCall *call, const char *refused, int64_t value,
    int64_t *result) {
    int64_t reason = 0;
    int64_t slots[2] = {refused == NULL ? 0 : 1, value};
    bool placed = refused == NULL || (guest_text(refused, strlen(refused), call, &reason)
        && guest_object(call, &reason, 1, &slots[1]));
    return (placed && guest_object(call, slots, 2, result))
        || host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
}

/*
 * PackagePaths.resolve(package_paths, path) -> Text, fails<Refused>
 * (compiler/host.bone): the path that path, which is absolute, resolves to,
 * after symbolic links and with each `..` taken as the operating system takes
 * it (realpath), or, when it cannot be resolved, why not, as the C library
 * says it. The compiler compares packages by these paths, so a package
 * reached by two paths is loaded once. host_imports gives it to the embedded
 * compiler alone.
 */
static bool package_paths_resolve(void *context, BoneWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    const HostState *state = context;
    if (!host_receiver(state, argument_count == 2 ? arguments[0] : 0, "PackagePaths")) {
        return host_unbound(call, "resolve");
    }
    BoneHostValue path;
    if (!host_text(call, arguments[1], &path) || path.as.text.length == 0
        || path.as.text.bytes[0] != '/'
        || memchr(path.as.text.bytes, '\0', path.as.text.length) != NULL) {
        return host_invalid_value(call);
    }
    char *written = copy_text(path.as.text.bytes, path.as.text.bytes + path.as.text.length);
    char *resolved = written == NULL ? NULL : realpath(written, NULL);
    int error = written == NULL ? ENOMEM : errno;
    free(written);
    if (resolved == NULL && error == ENOMEM) {
        return host_fail(call, BONE_RUNTIME_HOST_ERROR, "the host ran out of memory");
    }
    int64_t value = 0;
    bool placed = resolved == NULL || guest_text(resolved, strlen(resolved), call, &value);
    free(resolved);
    return placed ? host_outcome(call, resolved == NULL ? strerror(error) : NULL, value, result)
        : host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
}

/*
 * The engine request for a call: of the limits, the call depth is enforced by
 * the module, the step count by engine fuel, a step being a unit of fuel, and
 * the memory limit by the engine. Without limits the call has the program's
 * own call-depth limit and no other.
 */
static BoneWasmHostRequest host_request(const BoneWasmCliProgram *program,
    const BoneWasmCliLimits *limits, const BoneWasmHostImport *imports,
    size_t import_count) {
    bool limited = limits != NULL;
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
        .fuel = limited ? limits->steps : 0,
        .memory_bytes = limited ? limits->memory_bytes : 0,
        .stack_bytes = frames > (SIZE_MAX - 65536) / frame_bytes
            ? SIZE_MAX : frames * frame_bytes + 65536,
    };
}

/*
 * Modules of probes (docs/design/compiler-host.md): ProbeModules.load and
 * ProbeModule.call, which host_imports gives to the embedded compiler alone.
 * A module of probes runs a program's code on inputs, so it gets no operation
 * of a capability, only the two imports below, and every call is bounded by
 * steps, call depth and memory. It runs in an engine, on a thread and in a
 * memory of its own.
 */

/* A loaded module's handle is this plus its position: no parameter position,
   and no handle of host_files.h, which count from 2^32. */
#define PROBE_HANDLE ((uint64_t)1 << 33)
/* The greatest call depth a call may ask for (compiler/host.bone), which the
   stack of a module's thread is sized for. */
#define PROBE_CALL_DEPTH 10000

enum { PHASE_READING, PHASE_CHECKING, PHASE_RUNNING, PHASE_RENDERING };

typedef struct {
    /* In the compiler's memory, which nothing changes during the call. */
    BoneHostValue input;
    uint64_t steps;
    uint64_t other_steps;
    int64_t phase;
    /* The steps the running phase took, once it has ended. */
    uint64_t taken;
} ProbeCall;

/* `bone:argument(0)`: the input. */
static bool probe_input(void *context, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    const ProbeCall *probe = context;
    if (argument_count != 1 || arguments[0] != 0) return host_invalid_value(call);
    return guest_text(probe->input.as.text.bytes, probe->input.as.text.length, call, result)
        || host_fail(call, BONE_RUNTIME_VALUE_LIMIT, "memory limit exceeded");
}

/* `bone:phase(phase)`: a phase begins, with steps of its own. Phases only go
   forward, so a call has at most one budget for each. */
static bool probe_phase(void *context, BoneWasmHostCall *call, const int64_t *arguments,
    size_t argument_count, int64_t *result) {
    ProbeCall *probe = context;
    uint64_t left = 0;
    if (argument_count != 1 || arguments[0] <= probe->phase || arguments[0] > PHASE_RENDERING
        || !bone_wasm_host_set_fuel(call,
            arguments[0] == PHASE_RUNNING ? probe->steps : probe->other_steps, &left)) {
        return host_invalid_value(call);
    }
    if (probe->phase == PHASE_RUNNING) probe->taken = probe->steps - left;
    probe->phase = arguments[0];
    *result = 0;
    return true;
}

/* The request for a call of a module of probes, its limits and input to be
   filled in. */
static BoneWasmHostRequest probe_request(const BoneWasmCliProgram *program, ProbeCall *probe,
    BoneWasmHostImport imports[2]) {
    imports[0] = (BoneWasmHostImport){.name = BONE_WASM_IMPORT_ARGUMENT, .parameter_count = 1,
        .function = probe_input, .context = probe};
    imports[1] = (BoneWasmHostImport){.name = BONE_WASM_IMPORT_PHASE, .parameter_count = 1,
        .function = probe_phase, .context = probe};
    const BoneWasmCliLimits limits = {.steps = probe->other_steps,
        .call_depth = PROBE_CALL_DEPTH};
    return host_request(program, &limits, imports, 2);
}

/* ProbeModules.load(probe_modules, contents) -> capability ProbeModule. */
static bool probe_modules_load(void *context, BoneWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    HostState *state = context;
    if (!host_receiver(state, argument_count == 2 ? arguments[0] : 0, "ProbeModules")) {
        return host_unbound(call, "load");
    }
    /* Bytes lie in memory as a Text does. */
    BoneHostValue contents;
    if (!host_text(call, arguments[1], &contents)) return host_invalid_value(call);
    size_t length = contents.as.text.length;
    uint8_t *bytes = malloc(length == 0 ? 1 : length);
    BoneWasmCliProgram **probes = realloc(state->probes,
        (state->probe_count + 1) * sizeof(*probes));
    if (probes != NULL) state->probes = probes;
    if (bytes == NULL || probes == NULL) {
        free(bytes);
        return host_outcome(call, "out of memory", 0, result);
    }
    memcpy(bytes, contents.as.text.bytes, length);
    BoneWasmCliProgram *program = NULL;
    const char *failure = open_bytes(bytes, length, true, &program);
    if (failure != NULL) {
        free(bytes);
        return host_outcome(call, failure, 0, result);
    }
    ProbeCall probe = {.other_steps = 1};
    BoneWasmHostImport imports[2];
    BoneWasmHostRequest request = probe_request(program, &probe, imports);
    request.entry = "";
    BoneWasmHostOutcome ran;
    if (!bone_wasm_host_open(&request, &program->instance, &ran)) {
        bone_wasm_cli_program_free(program);
        return host_outcome(call, ran.error, 0, result);
    }
    probes[state->probe_count] = program;
    return host_outcome(call, NULL, (int64_t)(PROBE_HANDLE + state->probe_count++), result);
}

/* The Text an exported global of the module holds, or an empty one. */
static bool probe_text(const BoneWasmCliProgram *program, BoneHostValue *text) {
    const uint8_t *memory;
    size_t size;
    int64_t address = 0;
    int64_t length = 0;
    text->as.text.bytes = "";
    text->as.text.length = 0;
    if (!bone_wasm_host_global(program->instance, BONE_WASM_EXPORT_PROBE_TEXT, &address)
        || !bone_wasm_host_instance_memory(program->instance, &memory, &size)) return false;
    if (address == 0) return true;
    if (!guest_slot(memory, size, address, 0, &length)
        || (uint64_t)length > size - (uint64_t)address - 8) return false;
    text->as.text.bytes = (const char *)memory + address + 8;
    text->as.text.length = (size_t)length;
    return true;
}

/* The Called of a call that ended as ran says (compiler/host.bone):
   `[phase][ending][text][steps]`, with an enum's value `[tag][payload...]`. */
static bool probe_called(BoneWasmHostCall *call, const ProbeCall *probe,
    const BoneWasmHostOutcome *ran, int64_t call_depth, const BoneHostValue *text,
    int64_t *result) {
    int64_t ending[6] = {ran->status == BONE_WASM_HOST_RETURNED ? 0
        : ran->status == BONE_WASM_HOST_FAILED ? 1 : 2};
    int64_t slots[4] = {0};
    slots[3] = (int64_t)(probe->phase == PHASE_RUNNING ? probe->steps - ran->fuel_left
        : probe->taken);
    if (ran->status == BONE_WASM_HOST_FAILED) {
        ending[1] = ran->failure_code;
        ending[2] = (int64_t)ran->failure_span_start;
        ending[3] = (int64_t)ran->failure_span_end;
        ending[4] = call_depth;
        if (!guest_text(ran->failure_message == NULL ? "" : ran->failure_message,
                ran->failure_message_length, call, &ending[5])) return false;
    }
    return guest_object(call, &probe->phase, 1, &slots[0])
        && guest_object(call, ending, ran->status == BONE_WASM_HOST_FAILED ? 6 : 1, &slots[1])
        && guest_text(text->as.text.bytes, text->as.text.length, call, &slots[2])
        && guest_object(call, slots, 4, result);
}

/* ProbeModule.call(probe_module, name, input, limits) -> Called. */
static bool probe_module_call(void *context, BoneWasmHostCall *call,
    const int64_t *arguments, size_t argument_count, int64_t *result) {
    HostState *state = context;
    uint64_t handle = argument_count == 4 ? (uint64_t)arguments[0] : 0;
    if (handle < PROBE_HANDLE || handle - PROBE_HANDLE >= state->probe_count) {
        return host_unbound(call, "call");
    }
    BoneWasmCliProgram *program = state->probes[handle - PROBE_HANDLE];
    BoneHostValue name;
    ProbeCall probe = {.phase = PHASE_READING};
    uint8_t *memory;
    size_t size;
    /* A CallLimits: steps, other_steps, call_depth and memory. */
    int64_t limits[4];
    bool valid = host_text(call, arguments[1], &name)
        && memchr(name.as.text.bytes, '\0', name.as.text.length) == NULL
        && host_text(call, arguments[2], &probe.input)
        && bone_wasm_host_memory(call, &memory, &size);
    for (size_t slot = 0; valid && slot < 4; ++slot) {
        valid = guest_slot(memory, size, arguments[3], slot, &limits[slot]) && limits[slot] > 0;
    }
    if (!valid || limits[2] > PROBE_CALL_DEPTH) return host_invalid_value(call);
    probe.steps = (uint64_t)limits[0];
    probe.other_steps = (uint64_t)limits[1];
    char *entry = copy_text(name.as.text.bytes, name.as.text.bytes + name.as.text.length);
    if (entry == NULL) return host_outcome(call, "out of memory", 0, result);
    BoneWasmHostImport imports[2];
    BoneWasmHostRequest request = probe_request(program, &probe, imports);
    request.entry = entry;
    request.call_depth_limit = (size_t)limits[2];
    request.memory_bytes = (uint64_t)limits[3];
    BoneWasmHostOutcome ran;
    BoneHostValue text;
    int64_t call_depth = 0;
    const char *refused = NULL;
    if (!bone_wasm_host_set_memory(program->instance, &request, &ran)
        || !bone_wasm_host_call(program->instance, &request, &ran)) {
        refused = ran.error;
    } else if (!bone_wasm_host_global(program->instance, BONE_WASM_EXPORT_CALL_DEPTH,
            &call_depth) || !probe_text(program, &text)) {
        refused = "the module is not one of probes";
    }
    free(entry);
    int64_t called = 0;
    bool placed = refused != NULL || probe_called(call, &probe, &ran, call_depth, &text, &called);
    bool given = placed ? host_outcome(call, refused, called, result)
        : host_fail(call, BONE_RUNTIME_VALUE_LIMIT,
            "cannot place the host operation's result in the module's memory");
    bone_wasm_host_outcome_free(&ran);
    return given;
}

/* Execution */

/* The imports a module can have; a module imports only those it uses. */
#define FILE_IMPORT_LIMIT 32
#define IMPORT_COUNT (7 + FILE_IMPORT_LIMIT)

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
    size_t count = 4;
    if (state->embedded) {
        imports[count++] = (BoneWasmHostImport){
            .name = BONE_WASM_IMPORT_PACKAGE_PATHS_RESOLVE, .parameter_count = 2,
            .function = package_paths_resolve, .context = state,
        };
        imports[count++] = (BoneWasmHostImport){
            .name = BONE_WASM_IMPORT_PROBE_MODULES_LOAD, .parameter_count = 2,
            .function = probe_modules_load, .context = state,
        };
        imports[count++] = (BoneWasmHostImport){
            .name = BONE_WASM_IMPORT_PROBE_MODULE_CALL, .parameter_count = 4,
            .function = probe_module_call, .context = state,
        };
    }
    size_t operation_count = 0;
    const BoneHostFileOperation *operations = bone_host_file_operations(&operation_count);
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
 * Translates the outcome of a call: what it returned, or a runtime error
 * with the failure's code, location and message. A failure without a
 * location of its own is reported at the entry or the test.
 */
static void translate(const BoneProgramDescription *description, BoneWasmHostOutcome *ran,
    size_t entry_offset, BoneRunOutcome *outcome) {
    BoneRuntimeError *error = &outcome->error;
    outcome->returned = ran->status == BONE_WASM_HOST_RETURNED;
    if (outcome->returned) {
        outcome->value = ran->value;
    } else if (ran->status == BONE_WASM_HOST_FAILED) {
        /* A failure with an empty span at 0, such as the memory limit, has no
           location of its own. */
        bool located = ran->failure_span_start != 0 || ran->failure_span_end != 0;
        error->code = (BoneRuntimeCode)ran->failure_code;
        bone_program_description_locate(description,
            located ? ran->failure_span_start : entry_offset, error);
        bone_runtime_error_message(error, "%.*s",
            ran->failure_message_length > INT_MAX ? INT_MAX : (int)ran->failure_message_length,
            ran->failure_message == NULL ? "" : ran->failure_message);
    } else if (ran->status == BONE_WASM_HOST_OUT_OF_FUEL) {
        /* The engine does not say where the fuel ran out. */
        error->code = BONE_RUNTIME_STEP_LIMIT;
        bone_program_description_locate(description, entry_offset, error);
        bone_runtime_error_message(error, "step limit exceeded");
    } else {
        error->code = BONE_RUNTIME_INTERNAL_INVARIANT;
        bone_program_description_locate(description, entry_offset, error);
        bone_runtime_error_message(error, "Wasm backend: %s", ran->error);
    }
    bone_wasm_host_outcome_free(ran);
}

BoneArgumentsOutcome bone_wasm_cli_run_entrypoint(const BoneWasmCliProgram *program,
    const BoneWasmCliHost *host, const char *const *arguments, size_t argument_count,
    const BoneWasmCliLimits *limits, BoneRunOutcome *outcome, char *error, size_t capacity) {
    if (program == NULL || host == NULL || outcome == NULL) return BONE_ARGUMENTS_EXHAUSTED;
    bone_run_outcome_init(outcome);
    const BoneProgramDescription *description = &program->description;
    size_t count = description->parameter_count;
    HostState state = {.description = description, .host = host,
        .embedded = program->embedded};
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

    BoneArgumentsOutcome bound = handles == NULL ? BONE_ARGUMENTS_EXHAUSTED
        : BONE_ARGUMENTS_BOUND;
    BoneProgramArguments *values = NULL;
    BoneWasmHostInstance *instance = NULL;
    BoneWasmHostOutcome ran;
    if (bound == BONE_ARGUMENTS_BOUND && !bone_wasm_host_open(&request, &instance, &ran)) {
        translate(description, &ran, description->entry_offset, outcome);
    } else if (bound == BONE_ARGUMENTS_BOUND) {
        bound = bone_program_read_arguments(description, arguments, argument_count, &values,
            error, capacity);
        if (bound == BONE_ARGUMENTS_BOUND) {
            state.arguments = bone_program_arguments_values(values);
            (void)bone_wasm_host_call(instance, &request, &ran);
            translate(description, &ran, description->entry_offset, outcome);
        }
    }
    bone_wasm_host_close(instance);
    for (size_t index = 0; index < state.probe_count; ++index) {
        bone_wasm_cli_program_free(state.probes[index]);
    }
    free(state.probes);
    bone_program_arguments_free(values);
    free(handles);
    return bound;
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
    BoneTestExplanation *explanation) {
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
        explanation->found = true;
        explanation->file_offset = offset;
        explanation->line = line;
        explanation->column = column;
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

void bone_wasm_cli_run_test(BoneWasmCliProgram *program, size_t test, size_t offset,
    const BoneWasmCliLimits *limits, BoneRunOutcome *outcome,
    BoneTestExplanation *explanation) {
    bone_run_outcome_init(outcome);
    if (program == NULL || test >= program->entry_count) {
        outcome->error.code = BONE_RUNTIME_INVALID_REQUEST;
        bone_runtime_error_message(&outcome->error, "%s",
            "test request must select a test of the module");
        return;
    }
    HostState state = {.description = &program->description};
    BoneWasmHostImport imports[IMPORT_COUNT];
    FileImport files[FILE_IMPORT_LIMIT];
    size_t import_count = host_imports(&state, imports, files);
    BoneWasmHostRequest call = host_request(program, limits, imports, import_count);
    call.entry = program->exports[test];
    BoneWasmHostOutcome ran;
    if (program->instance != NULL || bone_wasm_host_open(&call, &program->instance, &ran)) {
        (void)bone_wasm_host_call(program->instance, &call, &ran);
    }
    translate(&program->description, &ran, offset, outcome);
    if (outcome->returned && outcome->value == 0 && explanation != NULL) {
        (void)read_explanation(program, explanation);
    }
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
    return program->description.returns_status;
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

/* What the compiler wrote on its console. */
typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
} Report;

static bool report_write(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneHostFailure *failure) {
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
    size_t argument_count, BoneHostValue *result, BoneHostFailure *failure) {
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
 * The compiler module bone embeds (E), opened to run with the call-depth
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
    compiler->embedded = true;
    compiler->serialized = serialized;
    compiler->serialized_length = serialized_length;
    compiler->call_depth_limit = COMPILER_CALL_DEPTH;
    return compiler;
}

/*
 * The path below `/` that path resolves to, after symbolic links and with
 * each `..` taken as the operating system takes it, without its leading
 * `/`, as the embedded compiler reads it with `/` granted as its source: the
 * compiler knows a package by one path however it is reached (the Packages
 * section of the specification). NULL with errno set when it cannot be
 * resolved.
 */
static char *rooted_path(const char *path) {
    char *resolved = realpath(path, NULL);
    if (resolved != NULL) memmove(resolved, resolved + 1, strlen(resolved));
    return resolved;
}

/* text with the escapes of a line of tests (`\\`, `\t`, `\n`) undone, in place. */
static void unescape_field(char *text) {
    char *to = text;
    for (const char *from = text; *from != '\0'; ++from) {
        if (*from == '\\' && from[1] != '\0') {
            ++from;
            *to++ = *from == 't' ? '\t' : *from == 'n' ? '\n' : *from;
        } else {
            *to++ = *from;
        }
    }
    *to = '\0';
}

/* Reads the lines `OFFSET\tPATH\tLABEL` of the tests section from at; false
   when they are malformed or memory runs out. */
static bool read_tests(const char *at, size_t count, BoneWasmCliCompiled *compiled) {
    compiled->tests = calloc(count + 1, sizeof(*compiled->tests));
    if (compiled->tests == NULL) return false;
    for (size_t index = 0; index < count; ++index) {
        const char *end = strchr(at, '\n');
        if (end == NULL) return false;
        char *line = copy_text(at, end);
        if (line == NULL) return false;
        at = end + 1;
        char *path = strchr(line, '\t');
        char *label = path == NULL ? NULL : strchr(path + 1, '\t');
        char *digits_end = NULL;
        unsigned long long offset = strtoull(line, &digits_end, 10);
        if (label == NULL || digits_end != path) {
            free(line);
            return false;
        }
        *path++ = '\0';
        *label++ = '\0';
        unescape_field(path);
        unescape_field(label);
        BoneWasmCliTest *test = &compiled->tests[compiled->test_count];
        test->offset = (size_t)offset;
        test->path = strdup(path);
        test->label = strdup(label);
        free(line);
        if (test->path == NULL || test->label == NULL) {
            free(test->path);
            free(test->label);
            return false;
        }
        ++compiled->test_count;
    }
    return true;
}

/* A copy of the length bytes at *at, which must end before end; advances *at. */
static char *take_bytes(const char **at, const char *end, size_t length) {
    if ((size_t)(end - *at) < length) return NULL;
    char *copy = copy_text(*at, *at + length);
    if (copy != NULL) *at += length;
    return copy;
}

/* Reads the count entries of a formatted section from at to end (see
   format_main in compiler/report.bone); false when they are malformed or
   memory runs out. */
static bool read_formatted(const char *at, const char *end, size_t count,
    BoneWasmCliCompiled *compiled) {
    compiled->files = calloc(count + 1, sizeof(*compiled->files));
    if (compiled->files == NULL) return false;
    for (size_t index = 0; index < count; ++index) {
        const char *stop = memchr(at, '\n', (size_t)(end - at));
        if (stop == NULL) return false;
        char *line = copy_text(at, stop);
        if (line == NULL) return false;
        at = stop + 1;
        size_t first = 0;
        size_t second = 0;
        int name = -1;
        BoneWasmCliFormatted *file = &compiled->files[compiled->file_count++];
        bool read = false;
        if (sscanf(line, "same %zu %n", &first, &name) == 1 && name > 0) {
            file->original_length = first;
            read = (file->original = take_bytes(&at, end, first)) != NULL;
        } else if (sscanf(line, "changed %zu %zu %n", &first, &second, &name) == 2 && name > 0) {
            file->original_length = first;
            file->formatted_length = second;
            read = (file->original = take_bytes(&at, end, first)) != NULL
                && (file->formatted = take_bytes(&at, end, second)) != NULL;
        } else if (sscanf(line, "error %zu %n", &first, &name) == 1 && name > 0
            && index + 1 == count) {
            /* The errors' lines, to the end of the report. */
            const char *lines_end = at;
            for (size_t line_index = 0; line_index < first; ++line_index) {
                const char *next = memchr(lines_end, '\n', (size_t)(end - lines_end));
                if (next == NULL) break;
                lines_end = next + 1;
            }
            read = (compiled->text = copy_text(at, lines_end)) != NULL;
        }
        if (read) {
            unescape_field(line + name);
            file->path = strdup(line + name);
            read = file->path != NULL;
        }
        free(line);
        if (!read) return false;
    }
    return true;
}

void bone_wasm_cli_compiled_free(BoneWasmCliCompiled *compiled) {
    free(compiled->text);
    free(compiled->code);
    free(compiled->module);
    bone_wasm_cli_program_free(compiled->program);
    for (size_t index = 0; index < compiled->test_count; ++index) {
        free(compiled->tests[index].path);
        free(compiled->tests[index].label);
    }
    free(compiled->tests);
    for (size_t index = 0; index < compiled->file_count; ++index) {
        free(compiled->files[index].path);
        free(compiled->files[index].original);
        free(compiled->files[index].formatted);
    }
    free(compiled->files);
    memset(compiled, 0, sizeof(*compiled));
}

/* Says why the compiler did not compile the program: failure is a static
   string, detail an optional one. */
static void compile_failed(BoneWasmCliCompiled *compiled, const char *failure, const char *detail) {
    compiled->verdict = BONE_WASM_CLI_FAILED;
    size_t length = strlen(failure) + (detail == NULL ? 0 : strlen(detail) + 2) + 1;
    compiled->text = malloc(length);
    if (compiled->text == NULL) return;
    (void)snprintf(compiled->text, length, "%s%s%s", failure, detail == NULL ? "" : ": ",
        detail == NULL ? "" : detail);
}

/*
 * Runs the embedded compiler on the program at path, in memory: `/` is
 * granted as its source and the program is given by the path it resolves
 * to (rooted_path), the host resolves the paths of its dependencies too
 * (package_paths_resolve), the prelude and the module are in memory, and the
 * compiler names the files as path does (`--shown`). See
 * compiler/report.bone and compiler/wasm_build.bone for what it prints.
 */
void bone_wasm_cli_compile_path(BoneWasmCliMode mode, const char *path, bool json,
    BoneWasmCliCompiled *compiled) {
    memset(compiled, 0, sizeof(*compiled));
    const char *reason = NULL;
    BoneWasmCliProgram *compiler = open_compiler(&reason);
    if (compiler == NULL) {
        compile_failed(compiled, "the compiler cannot be opened", reason);
        return;
    }
    char *relative = rooted_path(path);
    if (relative == NULL && errno != ENOMEM) {
        /* As the compiler says it of a path it cannot inspect. */
        const char *why = strerror(errno);
        size_t length = strlen("cannot inspect '': ") + strlen(path) + strlen(why) + 1;
        compiled->verdict = BONE_WASM_CLI_LOAD;
        compiled->text = malloc(length);
        if (compiled->text != NULL) {
            (void)snprintf(compiled->text, length, "cannot inspect '%s': %s", path, why);
        } else {
            compile_failed(compiled, "out of memory", NULL);
        }
        bone_wasm_cli_program_free(compiler);
        return;
    }
    char *shown = malloc(strlen(path) + sizeof("--shown="));
    char *module_name = relative == NULL ? NULL : malloc(strlen(relative) + sizeof(".wasm"));
    Report report = {0};
    BoneHostFiles *files = bone_host_files_create();
    reason = "out of memory";
    bool ready = relative != NULL && shown != NULL && module_name != NULL && files != NULL;
    if (ready) {
        strcpy(shown, "--shown=");
        strcat(shown, path);
        strcpy(module_name, relative);
        for (char *at = module_name; *at != '\0'; ++at) {
            if (*at == '/') *at = '_';
        }
        strcat(module_name, ".wasm");
    }
    /* The compiler's entry: main(source, prelude, out, console, errors,
       package_paths, probe_modules, root, paths) (compiler/embedded/main.bone);
       root, an Authority, needs no grant, since the module implements share. */
    const char *const prelude_path[] = {"prelude.bone"};
    const uint8_t *const prelude_bytes[] = {(const uint8_t *)bone_prelude_source};
    const size_t prelude_length[] = {bone_prelude_source_length};
    if (ready && (!bone_host_files_open_followed_root(files, 1, "ReadDirectory", "/", &reason)
            || !bone_host_files_memory_root(files, 2, "ReadDirectory", prelude_path,
                prelude_bytes, prelude_length, 1, &reason)
            || !bone_host_files_memory_root(files, 3, "Directory", NULL, NULL, NULL, 0,
                &reason))) {
        ready = false;
    }
    if (!ready) {
        compile_failed(compiled, "the compiler cannot be granted its sources", reason);
    } else {
        BoneWasmCliHost host = {
            .console_write = report_write,
            .error_console_write = error_write,
            .context = &report,
            .files = files,
        };
        const char *arguments[4] = {
            mode == BONE_WASM_CLI_CHECK ? "--check"
                : mode == BONE_WASM_CLI_INSPECT ? "--inspect"
                : mode == BONE_WASM_CLI_FORMAT ? "--format"
                : mode == BONE_WASM_CLI_TESTS ? "--build-tests" : "--build",
            shown,
        };
        size_t count = 2;
        if (json) arguments[count++] = "--json";
        arguments[count++] = relative;
        BoneRunOutcome result;
        char error[512] = "";
        BoneArgumentsOutcome bound = bone_wasm_cli_run_entrypoint(compiler, &host, arguments,
            count, NULL, &result, error, sizeof(error));
        const char *line = report.bytes == NULL ? "" : report.bytes;
        size_t heading = strlen("@@ ") + strlen(relative) + 1;
        const char *after = strchr(line, '\n');
        char kind[16] = "";
        size_t lines = 0;
        if (bound != BONE_ARGUMENTS_BOUND) {
            compile_failed(compiled, "the compiler cannot be run", error);
        } else if (!result.returned) {
            compile_failed(compiled, "the compiler failed", result.error.message);
        } else if (result.value != 0) {
            compile_failed(compiled, "the compiler failed with an exit status", NULL);
        } else if (strlen(line) < heading || strncmp(line, "@@ ", 3) != 0
            || strncmp(line + 3, relative, heading - 4) != 0 || line[heading - 1] != ' '
            || after == NULL || sscanf(line + heading, "%15s %zu", kind, &lines) != 2) {
            compile_failed(compiled, "the compiler reported nothing on the program", NULL);
        } else {
            const char *body = after + 1;
            /* The lines of the section, to the next section or the end. */
            const char *body_end = body;
            for (size_t index = 0; index < lines && *body_end != '\0'; ++index) {
                const char *stop = strchr(body_end, '\n');
                body_end = stop == NULL ? body_end + strlen(body_end) : stop + 1;
            }
            if (strcmp(kind, "formatted") == 0) {
                compiled->verdict = BONE_WASM_CLI_FORMATTED;
                if (!read_formatted(body, report.bytes + report.length, lines, compiled)) {
                    free(compiled->text);
                    compiled->text = NULL;
                    compile_failed(compiled, "the compiler did not report the files formatted", NULL);
                }
            } else if (strcmp(kind, "built") == 0) {
                compiled->verdict = BONE_WASM_CLI_BUILT;
                const uint8_t *built = NULL;
                size_t built_length = 0;
                size_t tests = 0;
                if (!bone_host_files_memory_file(files, 3, module_name, &built, &built_length)) {
                    compile_failed(compiled, "the compiler wrote no module", NULL);
                } else if ((compiled->module = malloc(built_length == 0 ? 1 : built_length))
                    == NULL) {
                    compile_failed(compiled, "out of memory", NULL);
                } else {
                    memcpy(compiled->module, built, built_length);
                    compiled->module_length = built_length;
                }
                if (compiled->verdict == BONE_WASM_CLI_BUILT && mode == BONE_WASM_CLI_TESTS) {
                    const char *section = strchr(body, '\n');
                    if (strncmp(body, line, heading) != 0 || section == NULL
                        || sscanf(body + heading, "tests %zu", &tests) != 1
                        || !read_tests(section + 1, tests, compiled)) {
                        compile_failed(compiled, "the compiler did not list the tests", NULL);
                    }
                }
                if (compiled->verdict == BONE_WASM_CLI_BUILT && mode != BONE_WASM_CLI_BUILD) {
                    reason = open_bytes(compiled->module, compiled->module_length,
                        mode == BONE_WASM_CLI_TESTS, &compiled->program);
                    if (reason != NULL) {
                        compile_failed(compiled, "the module cannot be opened", reason);
                    } else {
                        /* The program owns the bytes now. */
                        compiled->module = NULL;
                    }
                }
            } else {
                /* The rest of the report: a message may hold a line feed. */
                const char *end = body + strlen(body);
                if (strcmp(kind, "application") == 0) {
                    const char *stop = strchr(body, '\n');
                    compiled->verdict = BONE_WASM_CLI_APPLICATION;
                    compiled->code = stop == NULL ? NULL : copy_text(body, stop);
                    body = stop == NULL ? end : stop + 1;
                } else {
                    compiled->verdict = strcmp(kind, "load") == 0 ? BONE_WASM_CLI_LOAD
                        : strcmp(kind, "errors") == 0 ? BONE_WASM_CLI_ERRORS
                        : strcmp(kind, "checked") == 0 ? BONE_WASM_CLI_CHECKED
                        : strcmp(kind, "rejected") == 0 ? BONE_WASM_CLI_REJECTED
                        : strcmp(kind, "unsupported") == 0 ? BONE_WASM_CLI_UNSUPPORTED
                        : BONE_WASM_CLI_FAILED;
                }
                /* A message is a line without its line feed; lines keep theirs. */
                if (compiled->verdict == BONE_WASM_CLI_LOAD
                    || compiled->verdict == BONE_WASM_CLI_APPLICATION
                    || compiled->verdict == BONE_WASM_CLI_REJECTED) {
                    while (end != body && end[-1] == '\n') --end;
                }
                compiled->text = copy_text(body, end);
                if (compiled->verdict == BONE_WASM_CLI_FAILED) {
                    free(compiled->text);
                    compiled->text = NULL;
                    compile_failed(compiled, "the compiler reported", line);
                } else if (compiled->text == NULL || (compiled->verdict
                        == BONE_WASM_CLI_APPLICATION && compiled->code == NULL)) {
                    free(compiled->text);
                    compiled->text = NULL;
                    compile_failed(compiled, "out of memory", NULL);
                }
            }
        }
        if (bound == BONE_ARGUMENTS_BOUND) bone_run_outcome_free(&result);
    }
    bone_host_files_free(files);
    free(report.bytes);
    free(module_name);
    free(shown);
    free(relative);
    bone_wasm_cli_program_free(compiler);
}

/* contract tools */

/* The second argument the compiler is given for an operand (operand_at in
   compiler/tools.bone): `/` and the path it resolves to, or why it cannot
   be resolved, which never begins with `/`. NULL when memory runs out. */
static char *operand_resolution(const char *path) {
    char *resolved = realpath(path, NULL);
    if (resolved != NULL) return resolved;
    if (errno == ENOMEM) return NULL;
    return strdup(strerror(errno));
}

static void writes_free(BoneWasmCliWrite *writes, size_t count) {
    for (size_t index = 0; index < count; ++index) {
        free(writes[index].path);
        free(writes[index].original);
        free(writes[index].rewritten);
    }
    free(writes);
}

/* Adds the file named (escaped) by a `@@ write`, `@@ create` or `@@ remove`
   record to writes, with the bytes that follow it from at: original_length
   bytes when it has an original, then rewritten_length bytes when it has
   new bytes. False when they are missing or memory runs out. */
static bool add_write(BoneWasmCliWrite **writes, size_t *count, char *name, const char **at,
    const char *end, size_t original_length, size_t rewritten_length, bool has_original,
    bool has_rewritten) {
    BoneWasmCliWrite *grown = realloc(*writes, (*count + 1) * sizeof(**writes));
    if (grown == NULL) return false;
    *writes = grown;
    BoneWasmCliWrite *write = &grown[(*count)++];
    memset(write, 0, sizeof(*write));
    unescape_field(name);
    write->path = strdup(name);
    write->original_length = original_length;
    write->rewritten_length = rewritten_length;
    return write->path != NULL
        && (!has_original || (write->original = take_bytes(at, end, original_length)) != NULL)
        && (!has_rewritten || (write->rewritten = take_bytes(at, end, rewritten_length)) != NULL);
}

/* Reads the records the tool printed (tool_main in compiler/tools.bone)
   from at to end and does what they say; the exit status, or -1 when they
   are malformed. */
static int tool_records(const char *at, const char *end, BoneWasmCliCommit commit,
    void *context) {
    BoneWasmCliWrite *writes = NULL;
    size_t write_count = 0;
    int status = -1;
    while (at < end) {
        const char *stop = memchr(at, '\n', (size_t)(end - at));
        if (stop == NULL) break;
        char *line = copy_text(at, stop);
        if (line == NULL) break;
        at = stop + 1;
        size_t first = 0;
        size_t second = 0;
        int name = -1;
        int exit_status = 0;
        bool read = true;
        if (sscanf(line, "@@ out %zu", &first) == 1 || sscanf(line, "@@ err %zu", &first) == 1) {
            if ((size_t)(end - at) < first) {
                read = false;
            } else {
                /* Standard output first, so that what is printed reads in the
                   order of the records where both go to one terminal. */
                if (line[3] == 'e') (void)fflush(stdout);
                (void)fwrite(at, 1, first, line[3] == 'o' ? stdout : stderr);
                at += first;
            }
        } else if (sscanf(line, "@@ write %zu %zu %n", &first, &second, &name) == 2 && name > 0) {
            read = add_write(&writes, &write_count, line + name, &at, end, first, second, true, true);
        } else if (sscanf(line, "@@ create %zu %n", &second, &name) == 1 && name > 0) {
            read = add_write(&writes, &write_count, line + name, &at, end, 0, second, false, true);
        } else if (sscanf(line, "@@ remove %zu %n", &first, &name) == 1 && name > 0) {
            read = add_write(&writes, &write_count, line + name, &at, end, first, 0, true, false);
        } else if (strcmp(line, "@@ commit") == 0 || sscanf(line, "@@ commit %d", &exit_status) == 1) {
            if (!commit(context, writes, write_count)) {
                free(line);
                status = exit_status != 0 ? exit_status : 1;
                break;
            }
        } else if (sscanf(line, "@@ exit %d", &exit_status) == 1) {
            status = exit_status;
            free(line);
            break;
        } else {
            read = false;
        }
        free(line);
        if (!read) break;
    }
    writes_free(writes, write_count);
    return status;
}

int bone_wasm_cli_tool(const char *const *arguments, const bool *operands, size_t count,
    const BoneWasmCliInput *inputs, size_t input_count, BoneWasmCliCommit commit, void *context) {
    const char *reason = NULL;
    BoneWasmCliProgram *compiler = open_compiler(&reason);
    if (compiler == NULL) {
        fprintf(stderr, "bone: the compiler cannot be opened: %s\n", reason);
        return 1;
    }
    size_t operand_count = 0;
    for (size_t index = 0; index < count; ++index) {
        if (operands[index]) ++operand_count;
    }
    const char **given = calloc(count + operand_count + 1, sizeof(*given));
    char **resolutions = calloc(operand_count + 1, sizeof(*resolutions));
    const char **memory_paths = calloc(input_count + 1, sizeof(*memory_paths));
    const uint8_t **memory_bytes = calloc(input_count + 1, sizeof(*memory_bytes));
    size_t *memory_lengths = calloc(input_count + 1, sizeof(*memory_lengths));
    BoneHostFiles *files = bone_host_files_create();
    Report report = {0};
    int status = 1;
    reason = "out of memory";
    bool ready = given != NULL && resolutions != NULL && memory_paths != NULL
        && memory_bytes != NULL && memory_lengths != NULL && files != NULL;
    size_t given_count = 0;
    size_t resolved_count = 0;
    for (size_t index = 0; ready && index < count; ++index) {
        given[given_count++] = arguments[index];
        if (!operands[index]) continue;
        char *resolved = operand_resolution(arguments[index]);
        if (resolved == NULL) {
            ready = false;
            break;
        }
        resolutions[resolved_count++] = resolved;
        given[given_count++] = resolved;
    }
    if (ready) {
        memory_paths[0] = "prelude.bone";
        memory_bytes[0] = (const uint8_t *)bone_prelude_source;
        memory_lengths[0] = bone_prelude_source_length;
        for (size_t index = 0; index < input_count; ++index) {
            memory_paths[index + 1] = inputs[index].path;
            memory_bytes[index + 1] = inputs[index].bytes;
            memory_lengths[index + 1] = inputs[index].length;
        }
    }
    if (ready && (!bone_host_files_open_followed_root(files, 1, "ReadDirectory", "/", &reason)
            || !bone_host_files_memory_root(files, 2, "ReadDirectory", memory_paths,
                memory_bytes, memory_lengths, input_count + 1, &reason)
            || !bone_host_files_memory_root(files, 3, "Directory", NULL, NULL, NULL, 0,
                &reason))) {
        ready = false;
    }
    if (!ready) {
        fprintf(stderr, "bone: the compiler cannot be granted its sources: %s\n", reason);
    } else {
        BoneWasmCliHost host = {
            .console_write = report_write,
            .error_console_write = error_write,
            .context = &report,
            .files = files,
        };
        BoneRunOutcome result;
        char error[512] = "";
        BoneArgumentsOutcome bound = bone_wasm_cli_run_entrypoint(compiler, &host, given,
            given_count, NULL, &result, error, sizeof(error));
        if (bound != BONE_ARGUMENTS_BOUND) {
            fprintf(stderr, "bone: the compiler cannot be run: %s\n", error);
        } else if (!result.returned) {
            fprintf(stderr, "bone: the compiler failed: %s\n", result.error.message);
        } else if (result.value != 0) {
            fputs("bone: the compiler failed with an exit status\n", stderr);
        } else {
            const char *start = report.bytes == NULL ? "" : report.bytes;
            status = tool_records(start, start + report.length, commit, context);
            if (status < 0) {
                fputs("bone: the compiler reported nothing on the program\n", stderr);
                status = 1;
            }
        }
        if (bound == BONE_ARGUMENTS_BOUND) bone_run_outcome_free(&result);
    }
    for (size_t index = 0; index < resolved_count; ++index) free(resolutions[index]);
    free(resolutions);
    free(given);
    free(memory_paths);
    free(memory_bytes);
    free(memory_lengths);
    bone_host_files_free(files);
    free(report.bytes);
    bone_wasm_cli_program_free(compiler);
    return status;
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
    BoneWasmCliCompiled compiled;
    bone_wasm_cli_compile_path(BONE_WASM_CLI_BUILD, path, false, &compiled);
    int status = 1;
    switch (compiled.verdict) {
        case BONE_WASM_CLI_BUILT:
            if (!write_file(output, compiled.module, compiled.module_length)) {
                fprintf(stderr, "bone: build: cannot write '%s': %s\n", output, strerror(errno));
            } else {
                status = 0;
            }
            break;
        case BONE_WASM_CLI_LOAD:
            fprintf(stderr, "bone: %s\n", compiled.text);
            break;
        case BONE_WASM_CLI_ERRORS:
            fputs(compiled.text, stderr);
            break;
        case BONE_WASM_CLI_UNSUPPORTED:
            fprintf(stderr, "bone: build: %s: the WebAssembly back end does not support this yet: %s",
                path, compiled.text);
            break;
        case BONE_WASM_CLI_APPLICATION:
        case BONE_WASM_CLI_REJECTED:
            fprintf(stderr, "bone: build: %s: %s\n", path, compiled.text);
            break;
        default:
            fprintf(stderr, "bone: build: %s: %s\n", path,
                compiled.text == NULL ? "out of memory" : compiled.text);
            break;
    }
    bone_wasm_cli_compiled_free(&compiled);
    return status;
}
