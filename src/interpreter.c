#include "bone/interpreter.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

#include "validated_ir_internal.h"
#include "host_internal.h"
#include "interpreter_internal.h"
#include "program_description.h"

/* Approximate native stack position; real frame addresses stay comparable
   even when a sanitizer relocates addressable locals. */
static uintptr_t stack_position(void) {
#if defined(__GNUC__) || defined(__clang__)
    return (uintptr_t)__builtin_frame_address(0);
#else
    volatile char marker = 0;
    return (uintptr_t)&marker;
#endif
}

static void value_clear(BoneInterpreterValue *value) {
    memset(value, 0, sizeof(*value));
}

bool bone_value_walk_push(BoneValueWalk *walk, const void *item) {
    if (walk->count == walk->capacity) {
        size_t capacity = walk->capacity == 0 ? 64 : walk->capacity * 2;
        if (capacity < walk->capacity || capacity > SIZE_MAX / walk->size) return false;
        unsigned char *items = realloc(walk->items, capacity * walk->size);
        if (items == NULL) return false;
        walk->items = items;
        walk->capacity = capacity;
    }
    memcpy(walk->items + walk->count++ * walk->size, item, walk->size);
    return true;
}

bool bone_value_walk_pop(BoneValueWalk *walk, void *item) {
    if (walk->count == 0) return false;
    memcpy(item, walk->items + --walk->count * walk->size, walk->size);
    return true;
}

void bone_value_walk_free(BoneValueWalk *walk) {
    free(walk->items);
    walk->items = NULL;
    walk->count = 0;
    walk->capacity = 0;
}

/* The nodes of a value a walk has reached. */
typedef struct {
    const void **slots;
    size_t count;
    size_t capacity;
} PointerSet;

static size_t pointer_hash(const void *pointer, size_t capacity) {
    uint64_t bits = (uint64_t)(uintptr_t)pointer;
    bits ^= bits >> 33;
    bits *= UINT64_C(0xff51afd7ed558ccd);
    bits ^= bits >> 33;
    return (size_t)bits & (capacity - 1);
}

static bool pointer_set_has(const PointerSet *set, const void *pointer) {
    if (set->capacity == 0) return false;
    size_t at = pointer_hash(pointer, set->capacity);
    while (set->slots[at] != NULL) {
        if (set->slots[at] == pointer) return true;
        at = (at + 1) & (set->capacity - 1);
    }
    return false;
}

/* False when the pointer is there already or there is no room for it. */
static bool pointer_set_add(PointerSet *set, const void *pointer) {
    if (pointer == NULL) return true;
    if (2 * (set->count + 1) > set->capacity) {
        size_t capacity = set->capacity == 0 ? 64 : 2 * set->capacity;
        if (capacity < set->capacity || capacity > SIZE_MAX / sizeof(*set->slots)) return false;
        const void **slots = calloc(capacity, sizeof(*slots));
        if (slots == NULL) return false;
        for (size_t index = 0; index < set->capacity; ++index) {
            if (set->slots[index] == NULL) continue;
            size_t at = pointer_hash(set->slots[index], capacity);
            while (slots[at] != NULL) at = (at + 1) & (capacity - 1);
            slots[at] = set->slots[index];
        }
        free(set->slots);
        set->slots = slots;
        set->capacity = capacity;
    }
    size_t at = pointer_hash(pointer, set->capacity);
    while (set->slots[at] != NULL) {
        if (set->slots[at] == pointer) return false;
        at = (at + 1) & (set->capacity - 1);
    }
    set->slots[at] = pointer;
    ++set->count;
    return true;
}

/* A node of a value to check, or to leave once what it holds is checked. */
typedef struct {
    const BoneInterpreterValue *value;
    bool leaving;
} ShapeStep;

static bool shape_push(BoneValueWalk *walk, const BoneInterpreterValue *value) {
    ShapeStep step = {value, false};
    return bone_value_walk_push(walk, &step);
}

/* Whether one node is well formed; what it holds is pushed to be checked in
   turn. */
static bool shape_node_valid(const BoneInterpreterValue *value, BoneValueWalk *walk) {
    if ((int)value->kind < 0 || value->kind > BONE_INTERPRETER_VALUE_BYTES) return false;
    const BoneInterpreterValue *child = NULL;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_INVALID: return false;
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES: return value->as.text.bytes != NULL;
        case BONE_INTERPRETER_VALUE_TUPLE:
            if (value->as.aggregate.definition != BONE_IR_NONE
                || value->as.aggregate.variant != BONE_IR_NONE
                || value->as.aggregate.field_count < 2
                || value->as.aggregate.field_count > 16) return false;
            /* fall through */
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            if ((value->as.aggregate.field_count == 0)
                != (value->as.aggregate.fields == NULL)) return false;
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!shape_push(walk, &value->as.aggregate.fields[index])) return false;
            }
            return true;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            child = value->as.distinct.value;
            if (child == NULL) return false;
            break;
        case BONE_INTERPRETER_VALUE_CAPABILITY:
            child = value->as.capability.source;
            break;
        case BONE_INTERPRETER_VALUE_FUNCTION:
            return value->as.callable.receiver == NULL;
        case BONE_INTERPRETER_VALUE_BOUND_OPERATION:
            child = value->as.callable.receiver;
            if (child == NULL) return false;
            break;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP:
            /* Shared storage, built and kept well-formed by the interpreter. */
            return value->as.collection != NULL && value->as.collection->references != 0;
        default: return true;
    }
    return child == NULL || shape_push(walk, child);
}

/*
 * Whether a value given from outside the program (an entry argument or a
 * host operation's result) is well formed and contains no part of itself.
 * Its parts may be shared, as those of a value the interpreter built are.
 */
static bool value_shape_valid(const BoneInterpreterValue *value) {
    if (value == NULL) return false;
    /* Nodes being checked, and nodes checked with all they hold. */
    PointerSet open = {0};
    PointerSet done = {0};
    BoneValueWalk walk = {.size = sizeof(ShapeStep)};
    ShapeStep step = {value, false};
    bool valid = true;
    do {
        if (step.leaving) {
            valid = pointer_set_add(&done, step.value);
            continue;
        }
        if (pointer_set_has(&done, step.value)) continue;
        /* A node still open is one that contains itself. */
        ShapeStep leave = {step.value, true};
        valid = pointer_set_add(&open, step.value) && bone_value_walk_push(&walk, &leave)
            && shape_node_valid(step.value, &walk);
    } while (valid && bone_value_walk_pop(&walk, &step));
    bone_value_walk_free(&walk);
    free(open.slots);
    free(done.slots);
    return valid;
}

void bone_interpreter_value_init(BoneInterpreterValue *value) {
    if (value != NULL) value_clear(value);
}

/*
 * The blocks values share (see BoneInterpreterText): a header that counts
 * the values referring to the block, followed by its parts or bytes.
 */
typedef union {
    size_t references;
    max_align_t align;
} BlockHeader;

static BlockHeader *block_header(const void *payload) {
    return (BlockHeader *)(uintptr_t)((const unsigned char *)payload - sizeof(BlockHeader));
}

/* A block of `bytes` bytes, referred to once; NULL when memory runs out. */
static void *block_new(size_t bytes, bool zeroed) {
    if (bytes > SIZE_MAX - sizeof(BlockHeader)) return NULL;
    BlockHeader *header = zeroed ? calloc(1, sizeof(BlockHeader) + bytes)
        : malloc(sizeof(BlockHeader) + bytes);
    if (header == NULL) return NULL;
    header->references = 1;
    return header + 1;
}

static bool block_shared(const void *payload) {
    return payload != NULL && block_header(payload)->references > 1;
}

/* One more value refers to the block; false when the count would overflow. */
static bool block_retain(const void *payload) {
    if (payload == NULL) return true;
    BlockHeader *header = block_header(payload);
    if (header->references == SIZE_MAX) return false;
    ++header->references;
    return true;
}

/* One value fewer refers to the block: true when it was the last, and the
   block is to be freed with what it holds. */
static bool block_drop(const void *payload) {
    return payload != NULL && --block_header(payload)->references == 0;
}

BoneInterpreterValue *bone_interpreter_parts_new(size_t count) {
    if (count == 0 || count > SIZE_MAX / sizeof(BoneInterpreterValue)) return NULL;
    return block_new(count * sizeof(BoneInterpreterValue), true);
}

char *bone_interpreter_text_block(size_t bytes) {
    return block_new(bytes, false);
}

char *bone_interpreter_text_block_resize(char *bytes, size_t capacity) {
    if (capacity > SIZE_MAX - sizeof(BlockHeader)) return NULL;
    BlockHeader *header = realloc(block_header(bytes), sizeof(BlockHeader) + capacity);
    return header == NULL ? NULL : (char *)(header + 1);
}

bool bone_interpreter_text_shared(const BoneInterpreterText *text) {
    return block_shared(text->bytes);
}

void bone_interpreter_text_drop(BoneInterpreterText *text) {
    if (block_drop(text->bytes)) free(block_header(text->bytes));
    text->bytes = NULL;
}

/* A value whose parts are still to be released, and a block to free after it. */
typedef struct {
    BoneInterpreterValue *value;
    void *block;
} FreeItem;

/* Frees a block once the values pushed after it are released. When there is
   no room to defer the work, it is done at once. */
static void free_later(BoneValueWalk *walk, BoneInterpreterValue *value, void *block) {
    FreeItem item = {value, block};
    if (bone_value_walk_push(walk, &item)) return;
    bone_interpreter_value_free(value);
    free(block);
}

/* Frees an array of values once the walk has released each of them; the
   allocation to free is `block`. */
static void free_values_later(BoneValueWalk *walk, BoneInterpreterValue *values,
    size_t count, void *block) {
    if (values == NULL) return;
    FreeItem item = {NULL, block};
    if (!bone_value_walk_push(walk, &item)) {
        for (size_t index = 0; index < count; ++index) {
            bone_interpreter_value_free(&values[index]);
        }
        free(block);
        return;
    }
    for (size_t index = 0; index < count; ++index) free_later(walk, &values[index], NULL);
}

/* Drops a reference to a block of parts, releasing them at the last. */
static void parts_release(BoneValueWalk *walk, BoneInterpreterValue *parts, size_t count) {
    if (block_drop(parts)) free_values_later(walk, parts, count, block_header(parts));
}

/* Releases what a value owns directly and defers the values inside it. */
static void value_release(BoneInterpreterValue *value, BoneValueWalk *walk) {
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            bone_interpreter_text_drop(&value->as.text);
            break;
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            parts_release(walk, value->as.aggregate.fields, value->as.aggregate.field_count);
            break;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            parts_release(walk, value->as.distinct.value, 1);
            break;
        case BONE_INTERPRETER_VALUE_CAPABILITY:
            parts_release(walk, value->as.capability.source, 1);
            break;
        case BONE_INTERPRETER_VALUE_FUNCTION:
        case BONE_INTERPRETER_VALUE_BOUND_OPERATION:
            parts_release(walk, value->as.callable.receiver, 1);
            break;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            BoneInterpreterCollection *collection = value->as.collection;
            if (collection == NULL || collection->references == 0
                || --collection->references != 0) break;
            BoneInterpreterValue *items = collection->items;
            size_t count = value->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * collection->count : collection->count;
            free(collection->index);
            free(collection);
            free_values_later(walk, items, count, items);
            break;
        }
        default: break;
    }
    value_clear(value);
}

/* Values are trees of any depth; they are released without recursing. */
void bone_interpreter_value_free(BoneInterpreterValue *value) {
    if (value == NULL) return;
    BoneValueWalk walk = {.size = sizeof(FreeItem)};
    FreeItem item = {value, NULL};
    do {
        if (item.value != NULL) value_release(item.value, &walk);
        free(item.block);
    } while (bone_value_walk_pop(&walk, &item));
    bone_value_walk_free(&walk);
}

/* The block of parts a value holds, and how many; NULL when it holds none. */
static BoneInterpreterValue *value_parts(const BoneInterpreterValue *value, size_t *count) {
    *count = 1;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            *count = value->as.aggregate.field_count;
            return value->as.aggregate.fields;
        case BONE_INTERPRETER_VALUE_DISTINCT: return value->as.distinct.value;
        case BONE_INTERPRETER_VALUE_CAPABILITY: return value->as.capability.source;
        case BONE_INTERPRETER_VALUE_FUNCTION:
        case BONE_INTERPRETER_VALUE_BOUND_OPERATION: return value->as.callable.receiver;
        default:
            *count = 0;
            return NULL;
    }
}

static void value_set_parts(BoneInterpreterValue *value, BoneInterpreterValue *parts) {
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM: value->as.aggregate.fields = parts; break;
        case BONE_INTERPRETER_VALUE_DISTINCT: value->as.distinct.value = parts; break;
        case BONE_INTERPRETER_VALUE_CAPABILITY: value->as.capability.source = parts; break;
        default: value->as.callable.receiver = parts; break;
    }
}

bool bone_interpreter_value_clone(BoneInterpreterValue *destination,
    const BoneInterpreterValue *source) {
    if (destination == NULL || source == NULL || destination == source) return false;
    size_t count = 0;
    bool shared = true;
    if (source->kind == BONE_INTERPRETER_VALUE_TEXT
        || source->kind == BONE_INTERPRETER_VALUE_BYTES) {
        shared = block_retain(source->as.text.bytes);
    } else if (source->kind == BONE_INTERPRETER_VALUE_LIST
        || source->kind == BONE_INTERPRETER_VALUE_MAP) {
        shared = source->as.collection->references != SIZE_MAX;
        if (shared) ++source->as.collection->references;
    } else {
        shared = block_retain(value_parts(source, &count));
    }
    if (!shared) {
        bone_interpreter_value_init(destination);
        return false;
    }
    *destination = *source;
    return true;
}

bool bone_interpreter_value_own(BoneInterpreterValue *value) {
    if (value == NULL) return false;
    if (value->kind == BONE_INTERPRETER_VALUE_TEXT
        || value->kind == BONE_INTERPRETER_VALUE_BYTES) {
        BoneInterpreterText *text = &value->as.text;
        if (!block_shared(text->bytes)) return true;
        char *bytes = bone_interpreter_text_block(text->length + 1);
        if (bytes == NULL) return false;
        memcpy(bytes, text->bytes, text->length + 1);
        bone_interpreter_text_drop(text);
        text->bytes = bytes;
        text->capacity = 0;
        return true;
    }
    size_t count = 0;
    BoneInterpreterValue *parts = value_parts(value, &count);
    if (!block_shared(parts)) return true;
    BoneInterpreterValue *own = bone_interpreter_parts_new(count);
    if (own == NULL) return false;
    for (size_t index = 0; index < count; ++index) {
        if (!bone_interpreter_value_clone(&own[index], &parts[index])) {
            for (size_t made = 0; made < index; ++made) bone_interpreter_value_free(&own[made]);
            free(block_header(own));
            return false;
        }
    }
    (void)block_drop(parts);
    value_set_parts(value, own);
    return true;
}

typedef struct {
    BoneInterpreterValue *destination;
    const BoneInterpreterValue *source;
} ClonePair;

/* Copies one node of a borrowed value into blocks of its own; what it holds
   is pushed to be copied in turn. On failure the destination is still a
   value that can be freed. */
static bool import_node(BoneValueWalk *walk, BoneInterpreterValue *destination,
    const BoneInterpreterValue *source) {
    bone_interpreter_value_init(destination);
    switch (source->kind) {
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            if (!bone_interpreter_value_text(destination, source->as.text.bytes,
                    source->as.text.length)) return false;
            destination->kind = source->kind;
            return true;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP:
            /* The storage of a list or map is shared as it is. */
            return bone_interpreter_value_clone(destination, source);
        default: break;
    }
    size_t count = 0;
    const BoneInterpreterValue *parts = value_parts(source, &count);
    *destination = *source;
    if (parts == NULL) return true;
    BoneInterpreterValue *own = bone_interpreter_parts_new(count);
    value_set_parts(destination, own);
    if (own == NULL) {
        bone_interpreter_value_init(destination);
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        ClonePair pair = {&own[index], &parts[index]};
        if (!bone_value_walk_push(walk, &pair)) return false;
    }
    return true;
}

/* A value of shared blocks equal to a borrowed one, which may be made of any
   memory. Its parts are copied, and shared parts copied once for each place
   that refers to them. */
static bool value_import(BoneInterpreterValue *destination,
    const BoneInterpreterValue *source) {
    BoneValueWalk walk = {.size = sizeof(ClonePair)};
    ClonePair pair = {destination, source};
    bool copied = true;
    do {
        copied = import_node(&walk, pair.destination, pair.source);
    } while (copied && bone_value_walk_pop(&walk, &pair));
    if (!copied) {
        /* What was not reached yet is still zeroed, and frees as nothing. */
        bone_interpreter_value_free(destination);
    }
    bone_value_walk_free(&walk);
    return copied;
}
bool bone_interpreter_value_int64(BoneInterpreterValue *value, int64_t integer) {
    if (value == NULL) return false;
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_INT64;
    value->as.integer = integer;
    return true;
}

bool bone_interpreter_value_bool(BoneInterpreterValue *value, bool boolean) {
    if (value == NULL) return false;
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_BOOL;
    value->as.boolean = boolean;
    return true;
}

bool bone_interpreter_value_text(BoneInterpreterValue *value,
    const char *bytes, size_t length) {
    if (value == NULL || (length != 0 && bytes == NULL) || length == SIZE_MAX) return false;
    char *copy = bone_interpreter_text_block(length + 1);
    if (copy == NULL) return false;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_TEXT;
    value->as.text.bytes = copy;
    value->as.text.length = length;
    return true;
}

bool bone_interpreter_value_unit(BoneInterpreterValue *value) {
    if (value == NULL) return false;
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_UNIT;
    return true;
}

bool bone_interpreter_value_option(BoneInterpreterValue *value, const BoneIr *ir,
    const BoneInterpreterValue *payload) {
    BoneIrOption option;
    if (value == NULL || !bone_ir_prelude_option(ir, &option)) return false;
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_ENUM;
    value->as.aggregate.definition = option.definition;
    value->as.aggregate.variant = payload == NULL ? option.none : option.some;
    if (payload == NULL) return true;
    value->as.aggregate.fields = bone_interpreter_parts_new(1);
    if (value->as.aggregate.fields == NULL) {
        bone_interpreter_value_init(value);
        return false;
    }
    value->as.aggregate.field_count = 1;
    if (!bone_interpreter_value_clone(&value->as.aggregate.fields[0], payload)) {
        bone_interpreter_value_free(value);
        return false;
    }
    return true;
}

bool bone_interpreter_value_capability(BoneInterpreterValue *value,
    BoneIrDefinitionId definition, void *root,
    const BoneInterpreterValue *private_source) {
    if (value == NULL || root == NULL) return false;
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_CAPABILITY;
    value->as.capability.definition = definition;
    value->as.capability.root = root;
    if (private_source == NULL) return true;
    value->as.capability.source = bone_interpreter_parts_new(1);
    if (value->as.capability.source == NULL
        || !bone_interpreter_value_clone(value->as.capability.source, private_source)) {
        bone_interpreter_value_free(value);
        return false;
    }
    return true;
}

/* The messages a diagnostic holds without owning them. */
static const char no_message[] = "";
static const char no_memory_message[] = "out of memory while recording a failure message";

static void diagnostic_message_release(BoneInterpreterDiagnostic *diagnostic) {
    if (diagnostic->message != no_message && diagnostic->message != no_memory_message) {
        free((char *)diagnostic->message);
    }
    diagnostic->message = no_message;
}

static void diagnostic_message_vformat(BoneInterpreterDiagnostic *diagnostic,
    const char *format, va_list arguments) {
    diagnostic_message_release(diagnostic);
    va_list copy;
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    char *message = length < 0 ? NULL : malloc((size_t)length + 1);
    if (message == NULL) {
        diagnostic->message = no_memory_message;
        return;
    }
    (void)vsnprintf(message, (size_t)length + 1, format, arguments);
    diagnostic->message = message;
}

void bone_interpreter_diagnostic_message(BoneInterpreterDiagnostic *diagnostic,
    const char *format, ...) {
    if (diagnostic == NULL) return;
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(diagnostic, format, arguments);
    va_end(arguments);
}

void bone_interpreter_result_init(BoneInterpreterResult *result) {
    if (result == NULL) return;
    memset(result, 0, sizeof(*result));
    result->diagnostic.message = no_message;
}

void bone_interpreter_result_free(BoneInterpreterResult *result) {
    if (result == NULL) return;
    bone_interpreter_value_free(&result->value);
    diagnostic_message_release(&result->diagnostic);
    bone_interpreter_result_init(result);
}

static Flow flow_new(FlowKind kind) {
    Flow flow;
    flow.kind = kind;
    bone_interpreter_value_init(&flow.value);
    flow.error_type = BONE_IR_NONE;
    flow.fail_span = (BoneSpan){0};
    flow.failed_call = NULL;
    return flow;
}

/* Index of the line holding offset: the last line start at or before it. */
static size_t bone_interpreter_line_of(const BoneIr *ir, size_t offset) {
    size_t low = 0;
    size_t high = ir->line_count;
    while (low + 1 < high) {
        size_t middle = low + (high - low) / 2;
        if (ir->line_starts[middle] <= offset) low = middle;
        else high = middle;
    }
    return low;
}

void bone_interpreter_diagnostic_locate(const BoneIr *ir, BoneSpan span,
    BoneInterpreterDiagnostic *diagnostic) {
    const char *file = ir != NULL ? ir->source_path : NULL;
    diagnostic->span = span;
    diagnostic->file_offset = span.start;
    if (ir != NULL) {
        size_t file_start = 0;
        for (size_t index = 0; index < ir->file_count; ++index) {
            if (span.start >= ir->files[index].aggregate_start
                && span.start <= ir->files[index].aggregate_end) {
                file = ir->files[index].path;
                file_start = ir->files[index].aggregate_start;
                diagnostic->file_offset = span.start - file_start;
                break;
            }
        }
        if (ir->line_starts != NULL && span.start <= ir->source_length) {
            size_t line = bone_interpreter_line_of(ir, span.start);
            size_t first = bone_interpreter_line_of(ir, file_start);
            size_t line_start = ir->line_starts[line];
            diagnostic->line = line - first + 1;
            diagnostic->column = span.start - (line_start > file_start ? line_start : file_start) + 1;
        } else if (ir->source_bytes != NULL && span.start <= ir->source_length) {
            /* Same line rules as bone_source_position: LF, CR, or CRLF. */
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
    }
    if (file != NULL) {
        (void)snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", file);
    }
}

const char *bone_interpreter_host_failure_message(const BoneInterpreterHostFailure *failure,
    size_t *length) {
    const char *message;
    if (failure->length == 0) {
        message = "host operation failed";
    } else if (failure->bytes == NULL
        || memchr(failure->bytes, '\0', failure->length) != NULL) {
        message = "host operation returned invalid failure text";
    } else {
        *length = failure->length;
        return failure->bytes;
    }
    *length = strlen(message);
    return message;
}

/*
 * Where a runtime error at span is reported: span itself in the program's
 * code, and in the prelude's the innermost call the program made that is
 * still running, the call that entered the prelude (specification, Runtime
 * errors).
 */
static BoneSpan program_span(const Interpreter *interpreter, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    if (!bone_ir_offset_in_prelude(ir, span.start)) return span;
    for (const Frame *frame = interpreter->frame; frame != NULL; frame = frame->parent) {
        if (frame->called && !bone_ir_offset_in_prelude(ir, frame->call.start)) {
            return frame->call;
        }
    }
    return span;
}

void bone_interpreter_fail(Interpreter *interpreter, BoneInterpreterCode code,
    BoneSpan span, const char *format, ...) {
    BoneInterpreterDiagnostic *output = &interpreter->result->diagnostic;
    if (output->code != BONE_INTERPRETER_OK) return;
    span = program_span(interpreter, span);
    output->code = code;
    output->call_depth = interpreter->depth;
    bone_interpreter_diagnostic_locate(interpreter->request->ir, span, output);
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(output, format, arguments);
    va_end(arguments);
}

static bool consume(Interpreter *interpreter, size_t *used, size_t limit,
    BoneInterpreterCode code, BoneSpan span, const char *name) {
    if (*used == SIZE_MAX || *used >= limit) {
        bone_interpreter_fail(interpreter, code, span, "%s limit exceeded", name);
        return false;
    }
    ++*used;
    return true;
}

/*
 * The memory limit caps what the value and text budgets count, a value as
 * 8 bytes, the size of one in WebAssembly, and a text or bytes byte as one.
 * Those budgets count what a run builds, while WebAssembly's memory limit
 * bounds what it holds, so the two stop at different points; as the step
 * limit with engine fuel, the failure is reported at the entry (specification,
 * Execution).
 */
bool bone_interpreter_within_memory(Interpreter *interpreter) {
    size_t limit = interpreter->request->limits.memory_bytes;
    const BoneInterpreterLimits *used = &interpreter->result->used;
    if (limit == 0 || (used->text_bytes <= limit
            && used->value_nodes <= (limit - used->text_bytes) / 8)) return true;
    BoneSpan entry = interpreter->request->ir->callables[interpreter->request->callable].span;
    bone_interpreter_fail(interpreter, BONE_INTERPRETER_VALUE_LIMIT,
        (BoneSpan){entry.start, entry.start}, "memory limit exceeded");
    return false;
}

static bool new_value(Interpreter *interpreter, BoneSpan span) {
    return consume(interpreter, &interpreter->result->used.value_nodes,
        interpreter->request->limits.value_nodes, BONE_INTERPRETER_VALUE_LIMIT,
        span, "value node") && bone_interpreter_within_memory(interpreter);
}

/*
 * Whether copying a borrowed value takes at most `nodes` value nodes and
 * `text_bytes` bytes of text, counted as a tree: a part it refers to from two
 * places is copied twice. Each is reduced by what the copy takes; the count
 * stops at the first bound it would exceed, and `*text` tells which one.
 */
static bool value_fits(const BoneInterpreterValue *value, size_t *nodes,
    size_t *text_bytes, bool *text) {
    BoneValueWalk walk = {.size = sizeof(value)};
    bool fits = true;
    *text = false;
    do {
        if (*nodes == 0) {
            fits = false;
            break;
        }
        --*nodes;
        if (value->kind == BONE_INTERPRETER_VALUE_TEXT
            || value->kind == BONE_INTERPRETER_VALUE_BYTES) {
            if (value->as.text.length > *text_bytes) {
                *text = true;
                fits = false;
                break;
            }
            *text_bytes -= value->as.text.length;
            continue;
        }
        size_t count = 0;
        const BoneInterpreterValue *parts = value->kind == BONE_INTERPRETER_VALUE_LIST
            || value->kind == BONE_INTERPRETER_VALUE_MAP ? NULL : value_parts(value, &count);
        for (size_t index = 0; fits && parts != NULL && index < count; ++index) {
            const BoneInterpreterValue *part = &parts[index];
            fits = bone_value_walk_push(&walk, &part);
        }
    } while (fits && bone_value_walk_pop(&walk, &value));
    bone_value_walk_free(&walk);
    return fits;
}

/* Copies a borrowed value for the program to hold, charging every node and
   text byte the copy takes. */
static bool import_runtime(Interpreter *interpreter, BoneSpan span,
    BoneInterpreterValue *destination, const BoneInterpreterValue *source) {
    size_t nodes = interpreter->request->limits.value_nodes
        - interpreter->result->used.value_nodes;
    size_t bytes = interpreter->request->limits.text_bytes
        - interpreter->result->used.text_bytes;
    bool text = false;
    if (!value_fits(source, &nodes, &bytes, &text)) {
        bone_interpreter_fail(interpreter,
            text ? BONE_INTERPRETER_TEXT_LIMIT : BONE_INTERPRETER_VALUE_LIMIT, span,
            text ? "text byte limit exceeded" : "value node limit exceeded");
        return false;
    }
    interpreter->result->used.value_nodes = interpreter->request->limits.value_nodes - nodes;
    interpreter->result->used.text_bytes = interpreter->request->limits.text_bytes - bytes;
    if (!bone_interpreter_within_memory(interpreter)) return false;
    if (!value_import(destination, source)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
            "runtime value allocation failed");
        return false;
    }
    return true;
}

/* Another holder of a value the program has: it shares the value's parts and
   counts as one value node. */
static bool clone_runtime(Interpreter *interpreter, BoneSpan span,
    BoneInterpreterValue *destination, const BoneInterpreterValue *source) {
    if (!new_value(interpreter, span)) return false;
    if (!bone_interpreter_value_clone(destination, source)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
            "runtime value allocation failed");
        return false;
    }
    return true;
}

static BoneInterpreterValue *lookup_local(Interpreter *interpreter,
    BoneIrLocalId local, Frame **owner) {
    Frame *frame = interpreter->frame;
    while (!frame->bound[local]) frame = frame->parent;
    if (owner != NULL) *owner = frame;
    return &frame->locals[local];
}

static bool bind_local(Interpreter *interpreter, Frame *frame,
    BoneIrLocalId local, const BoneInterpreterValue *value, BoneSpan span) {
    if (!clone_runtime(interpreter, span, &frame->locals[local], value)) return false;
    frame->bound[local] = true;
    frame->registered[local] = true;
    frame->binding_order[frame->binding_count++] = local;
    if (value->kind == BONE_INTERPRETER_VALUE_CAPABILITY) {
        frame->authority_roots[local] = value->as.capability.root;
        frame->authority_known[local] = true;
    }
    return true;
}

static int match_pattern(Interpreter *interpreter, BoneIrPatternId id,
    const BoneInterpreterValue *value, const BoneInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity, size_t depth) {
    const BoneIr *ir = interpreter->request->ir;
    if (id >= ir->pattern_count || depth >= 64
        || !consume(interpreter, &interpreter->result->used.steps,
            interpreter->request->limits.steps, BONE_INTERPRETER_STEP_LIMIT,
            id < ir->pattern_count ? ir->patterns[id].span : (BoneSpan){0},
            "interpreter step")) return -1;
    const BoneIrPattern *pattern = &ir->patterns[id];
    if (pattern->kind == BONE_IR_PATTERN_BOOL) {
        return value->kind == BONE_INTERPRETER_VALUE_BOOL
            && value->as.boolean == pattern->boolean;
    }
    if (pattern->kind == BONE_IR_PATTERN_INTEGER) {
        return value->kind == BONE_INTERPRETER_VALUE_INT64
            && value->as.integer == pattern->integer;
    }
    if (pattern->kind == BONE_IR_PATTERN_TEXT) {
        size_t length = pattern->text.length;
        return value->kind == BONE_INTERPRETER_VALUE_TEXT
            && value->as.text.length == length
            && (length == 0
                || memcmp(value->as.text.bytes, pattern->text.bytes, length) == 0);
    }
    if (pattern->kind == BONE_IR_PATTERN_BINDING) {
        if (pattern->slot >= leaf_capacity) return -1;
        leaves[pattern->slot] = value;
        ++*leaf_count;
        return 1;
    }
    if (pattern->kind == BONE_IR_PATTERN_WILDCARD) return 1;
    if (pattern->kind == BONE_IR_PATTERN_RANGE) {
        const BoneIrPatternChild *bounds = &ir->pattern_children[pattern->children.offset];
        return pattern->children.count == 2 && value->kind == BONE_INTERPRETER_VALUE_INT64
            && value->as.integer >= ir->patterns[bounds[0].pattern].integer
            && value->as.integer <= ir->patterns[bounds[1].pattern].integer;
    }
    if (pattern->kind == BONE_IR_PATTERN_OR) {
        /* The first alternative that matches binds; the rest are not tried. */
        for (size_t index = 0; index < pattern->children.count; ++index) {
            int matched = match_pattern(interpreter,
                ir->pattern_children[pattern->children.offset + index].pattern,
                value, leaves, leaf_count, leaf_capacity, depth + 1);
            if (matched != 0) return matched;
        }
        return 0;
    }
    const BoneInterpreterValue *fields = NULL;
    size_t field_count = 0;
    if (pattern->kind == BONE_IR_PATTERN_VARIANT) {
        if (value->kind != BONE_INTERPRETER_VALUE_ENUM
            || value->as.aggregate.variant != pattern->variant) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else if (pattern->kind == BONE_IR_PATTERN_RECORD) {
        if (value->kind != BONE_INTERPRETER_VALUE_RECORD
            || value->as.aggregate.definition != pattern->definition) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else if (pattern->kind == BONE_IR_PATTERN_TUPLE) {
        if (value->kind != BONE_INTERPRETER_VALUE_TUPLE) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else {
        return -1;
    }
    size_t saved_count = *leaf_count;
    for (size_t index = 0; index < pattern->children.count; ++index) {
        const BoneIrPatternChild *edge
            = &ir->pattern_children[pattern->children.offset + index];
        size_t ordinal = edge->field != BONE_IR_NONE
            ? edge->field - ir->definitions[pattern->definition].fields.offset
            : edge->ordinal;
        if (ordinal >= field_count) {
            *leaf_count = saved_count;
            return 0;
        }
        int matched = match_pattern(interpreter, edge->pattern, &fields[ordinal],
            leaves, leaf_count, leaf_capacity, depth + 1);
        if (matched != 1) {
            *leaf_count = saved_count;
            return matched;
        }
    }
    return 1;
}

static void cleanup_local(Interpreter *interpreter, Frame *frame,
    BoneIrLocalId local) {
    if (local >= interpreter->request->ir->local_count) return;
    if (frame->bound[local]) bone_interpreter_value_free(&frame->locals[local]);
    frame->bound[local] = false;
    frame->authority_roots[local] = NULL;
    frame->authority_known[local] = false;
}

static void cleanup_binding(Interpreter *interpreter, Frame *frame,
    BoneIrLocalId local) {
    cleanup_local(interpreter, frame, local);
    if (local >= interpreter->request->ir->local_count
        || !frame->registered[local]) return;
    frame->registered[local] = false;
    if (frame->binding_count != 0
        && frame->binding_order[frame->binding_count - 1] == local) {
        --frame->binding_count;
    }
}

static void cleanup_slice(Interpreter *interpreter, BoneIrSlice cleanup) {
    while (cleanup.count != 0) {
        --cleanup.count;
        cleanup_binding(interpreter, interpreter->frame,
            interpreter->request->ir->cleanup_locals[
                cleanup.offset + cleanup.count]);
    }
}

static void cleanup_arm_slice(Interpreter *interpreter, BoneIrSlice cleanup) {
    for (size_t index = 0; index < cleanup.count; ++index) {
        cleanup_binding(interpreter, interpreter->frame,
            interpreter->request->ir->cleanup_locals[cleanup.offset + index]);
    }
}

static void update_local(Interpreter *interpreter, BoneIrLocalId local,
    BoneInterpreterValue *value) {
    Frame *frame = interpreter->frame;
    if (frame->bound[local]) cleanup_local(interpreter, frame, local);
    frame->locals[local] = *value;
    bone_interpreter_value_init(value);
    frame->bound[local] = true;
    frame->authority_roots[local] = NULL;
    frame->authority_known[local] = false;
    if (frame->locals[local].kind == BONE_INTERPRETER_VALUE_CAPABILITY) {
        frame->authority_roots[local] = frame->locals[local].as.capability.root;
        frame->authority_known[local] = true;
    }
}

static BoneInterpreterValue *place_field(Interpreter *interpreter,
    BoneInterpreterValue *base, const BoneIrProjection *projection) {
    if (projection->kind == BONE_IR_PROJECTION_VALUE) return base->as.distinct.value;
    if (projection->kind == BONE_IR_PROJECTION_TUPLE_FIELD) {
        return &base->as.aggregate.fields[projection->ordinal];
    }
    BoneIrSlice fields
        = interpreter->request->ir->definitions[base->as.aggregate.definition].fields;
    return &base->as.aggregate.fields[projection->field - fields.offset];
}

/*
 * The slot a place reached through fields alone selects in a local, about to
 * be written or moved from: each value on the way is made the only holder of
 * its parts first. NULL, with the failure recorded, when memory runs out.
 */
static BoneInterpreterValue *local_place_slot(Interpreter *interpreter,
    const BoneIrPlace *place, Frame **owner) {
    BoneInterpreterValue *slot = lookup_local(interpreter, place->local, owner);
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (!bone_interpreter_value_own(slot)) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT,
                place->root_span, "runtime value allocation failed");
            return NULL;
        }
        slot = place_field(interpreter, slot,
            &ir->projections[place->projections.offset + index]);
    }
    return slot;
}

static const BoneIrPlace *runtime_expression_place(const BoneIr *ir,
    BoneIrExpressionId expression) {
    return &ir->places[ir->expressions[expression].as.place];
}

/* Stores a value, which is taken, in a local or a part of one; false when
   memory ran out on the way. */
static bool update_place(Interpreter *interpreter, const BoneIrPlace *place,
    BoneInterpreterValue *value) {
    if (place->projections.count == 0) {
        update_local(interpreter, place->local, value);
        return true;
    }
    BoneInterpreterValue *slot = local_place_slot(interpreter, place, NULL);
    if (slot == NULL) {
        bone_interpreter_value_free(value);
        return false;
    }
    bone_interpreter_value_free(slot);
    *slot = *value;
    bone_interpreter_value_init(value);
    return true;
}

static bool charge_place_update(Interpreter *interpreter, const BoneIrPlace *place,
    BoneSpan fallback_span) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < place->projections.count; ++index) {
        BoneSpan span = ir->projections[place->projections.offset + index].span;
        if (!consume(interpreter, &interpreter->result->used.steps,
            interpreter->request->limits.steps, BONE_INTERPRETER_STEP_LIMIT,
            span.end <= span.start ? fallback_span : span, "step")) return false;
    }
    return true;
}

/* Mixes one more word into a hash. */
static uint64_t hash_mix(uint64_t hash, uint64_t word) {
    hash = (hash ^ word) * UINT64_C(0x9E3779B97F4A7C15);
    return hash ^ (hash >> 32);
}

bool bone_interpreter_value_hash(const BoneInterpreterValue *value, uint64_t *hash) {
    BoneValueWalk walk = {.size = sizeof(const BoneInterpreterValue *)};
    uint64_t result = 0;
    bool hashed = true;
    const BoneInterpreterValue *node = value;
    do {
        result = hash_mix(result, (uint64_t)node->kind);
        switch (node->kind) {
            case BONE_INTERPRETER_VALUE_INT64:
                result = hash_mix(result, (uint64_t)node->as.integer);
                break;
            case BONE_INTERPRETER_VALUE_BOOL:
                result = hash_mix(result, node->as.boolean);
                break;
            case BONE_INTERPRETER_VALUE_TEXT:
            case BONE_INTERPRETER_VALUE_BYTES: {
                /* FNV-1a over the bytes. */
                uint64_t bytes = UINT64_C(0xCBF29CE484222325);
                for (size_t index = 0; index < node->as.text.length; ++index) {
                    bytes = (bytes ^ (unsigned char)node->as.text.bytes[index])
                        * UINT64_C(0x100000001B3);
                }
                result = hash_mix(result, bytes);
                break;
            }
            case BONE_INTERPRETER_VALUE_TUPLE:
            case BONE_INTERPRETER_VALUE_RECORD:
            case BONE_INTERPRETER_VALUE_ENUM:
                result = hash_mix(result, node->as.aggregate.variant);
                for (size_t index = 0; hashed && index < node->as.aggregate.field_count;
                    ++index) {
                    const BoneInterpreterValue *part = &node->as.aggregate.fields[index];
                    hashed = bone_value_walk_push(&walk, &part);
                }
                break;
            case BONE_INTERPRETER_VALUE_DISTINCT:
                if (node->as.distinct.value != NULL) {
                    hashed = bone_value_walk_push(&walk, &node->as.distinct.value);
                }
                break;
            case BONE_INTERPRETER_VALUE_LIST: {
                const BoneInterpreterCollection *list = node->as.collection;
                result = hash_mix(result, list->count);
                for (size_t index = 0; hashed && index < list->count; ++index) {
                    const BoneInterpreterValue *part = &list->items[index];
                    hashed = bone_value_walk_push(&walk, &part);
                }
                break;
            }
            case BONE_INTERPRETER_VALUE_MAP: {
                /* Equal maps hold the same keys in whatever order: the sum
                   of the keys' hashes does not depend on the order. */
                const BoneInterpreterCollection *map = node->as.collection;
                uint64_t keys = 0;
                for (size_t index = 0; hashed && index < map->count; ++index) {
                    uint64_t key = 0;
                    hashed = bone_interpreter_value_hash(&map->items[2 * index], &key);
                    keys += key;
                }
                result = hash_mix(hash_mix(result, map->count), keys);
                break;
            }
            default:
                break;
        }
    } while (hashed && bone_value_walk_pop(&walk, &node));
    bone_value_walk_free(&walk);
    *hash = result;
    return hashed;
}

/*
 * One step of structural equality: two values to compare, or a search of the
 * map `right` for the key of entry `index` of the map `left`, whose hash is
 * `hash`, at the slot of the right map's index `probe` places after the first
 * the hash points at. A searching step is `trying` while the comparison of
 * the two keys runs above it on the stack.
 */
typedef struct {
    const BoneInterpreterValue *left;
    const BoneInterpreterValue *right;
    size_t index;
    size_t probe;
    uint64_t hash;
    bool search;
    bool trying;
} EqualStep;

static bool equal_push(BoneValueWalk *walk, EqualStep step, bool *supported) {
    if (bone_value_walk_push(walk, &step)) return true;
    *supported = false;
    return false;
}

/* Whether two values agree at the top; what they hold is pushed to compare. */
static bool equal_node(BoneValueWalk *walk, const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, bool *supported) {
    if (left->kind != right->kind) return false;
    switch (left->kind) {
        case BONE_INTERPRETER_VALUE_INT64: return left->as.integer == right->as.integer;
        case BONE_INTERPRETER_VALUE_BOOL: return left->as.boolean == right->as.boolean;
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            return left->as.text.length == right->as.text.length
                && (left->as.text.bytes == right->as.text.bytes
                    || memcmp(left->as.text.bytes, right->as.text.bytes,
                        left->as.text.length) == 0);
        case BONE_INTERPRETER_VALUE_UNIT: return true;
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            if (left->as.aggregate.definition != right->as.aggregate.definition
                || left->as.aggregate.variant != right->as.aggregate.variant
                || left->as.aggregate.field_count != right->as.aggregate.field_count) {
                return false;
            }
            /* Shared parts are equal to themselves. */
            if (left->as.aggregate.fields == right->as.aggregate.fields) return true;
            /* Pushed last to first, so they are compared first to last. */
            for (size_t index = left->as.aggregate.field_count; index-- > 0;) {
                if (!equal_push(walk, (EqualStep){&left->as.aggregate.fields[index],
                    &right->as.aggregate.fields[index], 0, 0, 0, false, false},
                    supported)) return false;
            }
            return true;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            if (left->as.distinct.definition != right->as.distinct.definition) return false;
            return left->as.distinct.value == right->as.distinct.value
                || equal_push(walk, (EqualStep){left->as.distinct.value,
                    right->as.distinct.value, 0, 0, 0, false, false}, supported);
        case BONE_INTERPRETER_VALUE_LIST: {
            const BoneInterpreterCollection *a = left->as.collection;
            const BoneInterpreterCollection *b = right->as.collection;
            if (a == b) return true;
            if (a->count != b->count) return false;
            for (size_t index = a->count; index-- > 0;) {
                if (!equal_push(walk, (EqualStep){&a->items[index], &b->items[index],
                    0, 0, 0, false, false}, supported)) return false;
            }
            return true;
        }
        case BONE_INTERPRETER_VALUE_MAP:
            /* Keys are distinct, so equal sizes and every entry of one found
               in the other mean the same associations. */
            if (left->as.collection == right->as.collection) return true;
            if (left->as.collection->count != right->as.collection->count) return false;
            return equal_push(walk, (EqualStep){left, right, 0, 0, 0, true, false}, supported);
        default:
            *supported = false;
            return false;
    }
}

/* Structural equality of values of any depth, without recursing. Two maps are
   equal when they hold the same keys with equal values, in whatever order;
   each key of the left map is looked up in the right one's index. */
static bool value_equal(const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, bool *supported, size_t *compared, size_t bound) {
    BoneValueWalk walk = {.size = sizeof(EqualStep)};
    EqualStep step = {left, right, 0, 0, 0, false, false};
    bool result = equal_push(&walk, step, supported);
    *compared = 0;
    while (result && bone_value_walk_pop(&walk, &step)) {
        bool equal = true;
        if (!step.search && *compared == bound) {
            /* Comparing further would exceed the budget the caller has. */
            ++*compared;
            result = false;
            break;
        }
        if (!step.search) {
            ++*compared;
            equal = equal_node(&walk, step.left, step.right, supported);
        } else {
            const BoneInterpreterCollection *a = step.left->as.collection;
            BoneInterpreterCollection *b = step.right->as.collection;
            if (step.index == a->count) continue;
            if (!step.trying && step.probe == 0
                && (!bone_interpreter_map_index(b)
                    || !bone_interpreter_value_hash(&a->items[2 * step.index], &step.hash))) {
                *supported = false;
            }
            size_t other = *supported
                ? b->index[(step.hash + step.probe) & (b->index_size - 1)] : 0;
            if (!*supported) {
                equal = false;
            } else if (step.trying) {
                /* The keys are equal: the values must be too. */
                equal = equal_push(&walk, (EqualStep){step.left, step.right,
                        step.index + 1, 0, 0, true, false}, supported)
                    && equal_push(&walk, (EqualStep){&a->items[2 * step.index + 1],
                        &b->items[2 * (other - 1) + 1], 0, 0, 0, false, false}, supported);
            } else if (other == 0) {
                equal = false;
            } else {
                step.trying = true;
                equal = equal_push(&walk, step, supported)
                    && equal_push(&walk, (EqualStep){&a->items[2 * step.index],
                        &b->items[2 * (other - 1)], 0, 0, 0, false, false}, supported);
            }
        }
        if (!*supported) {
            result = false;
        } else if (!equal) {
            /* A difference decides the innermost key being tried, if any:
               that key is not the one, and the next is tried. */
            bool tried = false;
            while (!tried && bone_value_walk_pop(&walk, &step)) {
                tried = step.search && step.trying;
            }
            step.trying = false;
            ++step.probe;
            result = tried && equal_push(&walk, step, supported);
        }
    }
    bone_value_walk_free(&walk);
    return result;
}

bool bone_interpreter_values_equal(const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, bool *supported) {
    size_t compared = 0;
    return value_equal(left, right, supported, &compared, SIZE_MAX);
}

/*
 * The type arguments of a generic definition whose fields a value is checked
 * against: they stand for its parameters inside it. `parent` is the index of
 * the enclosing scope, or NO_SCOPE when the enclosing ones are the frames of
 * the calls being run.
 */
#define NO_SCOPE SIZE_MAX

typedef struct {
    size_t parent;
    BoneIrGenericParameterId offset;
    size_t count;
    const BoneIrTypeId *arguments;
} TypeScope;

/* The type a type parameter stands for in a scope, or BONE_IR_NONE. */
static BoneIrTypeId scope_argument(Interpreter *interpreter, const BoneValueWalk *scopes,
    size_t scope, BoneIrGenericParameterId parameter) {
    for (; scope != NO_SCOPE; scope = ((const TypeScope *)scopes->items)[scope].parent) {
        const TypeScope *found = &((const TypeScope *)scopes->items)[scope];
        if (parameter >= found->offset && parameter - found->offset < found->count) {
            return found->arguments[parameter - found->offset];
        }
    }
    for (Frame *frame = interpreter->frame; frame != NULL; frame = frame->parent) {
        if (parameter >= frame->type_parameter_offset
            && parameter - frame->type_parameter_offset < frame->type_argument_count) {
            return frame->type_arguments[parameter - frame->type_parameter_offset];
        }
    }
    return BONE_IR_NONE;
}

/* A type with its parameters replaced by what they stand for, or BONE_IR_NONE.
   The hop count bounds a parameter that never reaches a type. */
static BoneIrTypeId substituted_type(Interpreter *interpreter, const BoneValueWalk *scopes,
    size_t scope, BoneIrTypeId type_id) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t hops = 0; hops < 256 && type_id < ir->type_count; ++hops) {
        const BoneIrType *type = &ir->types[type_id];
        if (type->kind != BONE_IR_TYPE_PARAMETER) return type_id;
        type_id = scope_argument(interpreter, scopes, scope, type->definition);
    }
    return BONE_IR_NONE;
}

static bool capability_value_valid(
    const BoneIr *ir, const BoneInterpreterValue *value, size_t depth
) {
    if (value == NULL || value->kind != BONE_INTERPRETER_VALUE_CAPABILITY
        || value->as.capability.definition >= ir->definition_count
        || depth > ir->definition_count) return false;
    const BoneIrDefinition *definition
        = &ir->definitions[value->as.capability.definition];
    if (definition->kind != BONE_IR_DEFINITION_CAPABILITY) return false;
    if (definition->capability_source == BONE_IR_NONE) {
        return value->as.capability.source == NULL;
    }
    if (definition->capability_source >= ir->local_count) return false;
    BoneIrTypeId source_type = ir->locals[definition->capability_source].type;
    if (source_type >= ir->type_count
        || ir->types[source_type].kind != BONE_IR_TYPE_NOMINAL
        || value->as.capability.source == NULL
        || value->as.capability.source->kind != BONE_INTERPRETER_VALUE_CAPABILITY
        || !bone_ir_capability_accepts(ir, ir->types[source_type].definition,
            value->as.capability.source->as.capability.definition)
        || value->as.capability.source->as.capability.root
            != value->as.capability.root) return false;
    return capability_value_valid(ir, value->as.capability.source, depth + 1);
}

static bool bound_operation_value_valid(
    const BoneIr *ir, const BoneInterpreterValue *value
) {
    if (value == NULL || value->kind != BONE_INTERPRETER_VALUE_BOUND_OPERATION
        || value->as.callable.callable >= ir->callable_count
        || value->as.callable.receiver == NULL
        || !capability_value_valid(ir, value->as.callable.receiver, 0)) return false;
    return bone_ir_capability_operation(ir,
        value->as.callable.receiver->as.capability.definition,
        value->as.callable.callable) != BONE_IR_NONE;
}

/* A part of a value still to be checked against its type. */
typedef struct {
    const BoneInterpreterValue *value;
    BoneIrTypeId type;
    size_t scope;
} TypeCheck;

static bool type_check_later(BoneValueWalk *checks, const BoneInterpreterValue *value,
    BoneIrTypeId type, size_t scope) {
    TypeCheck check = {value, type, scope};
    return bone_value_walk_push(checks, &check);
}

/* Whether a value agrees with a function type: same signature and effects. */
static bool function_matches_type(Interpreter *interpreter, const BoneValueWalk *scopes,
    size_t scope, const BoneInterpreterValue *value, const BoneIrType *type) {
    const BoneIr *ir = interpreter->request->ir;
    if (value->kind != BONE_INTERPRETER_VALUE_FUNCTION
        && value->kind != BONE_INTERPRETER_VALUE_BOUND_OPERATION) return false;
    BoneIrCallableId callable_id = value->as.callable.callable;
    if (callable_id >= ir->callable_count) return false;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    if (value->kind == BONE_INTERPRETER_VALUE_FUNCTION
        && callable->kind != BONE_IR_CALLABLE_FUNCTION) return false;
    if (value->kind == BONE_INTERPRETER_VALUE_BOUND_OPERATION
        && !bound_operation_value_valid(ir, value)) return false;
    if (callable->generic_parameters.count != 0
        || callable->effect_parameters.count != 0) return false;
    if (type->definition != BONE_IR_NONE) {
        return callable->owner == type->definition;
    }
    /* A type with an open effect row admits any further effects. */
    bool open_row = type->effect_parameter != BONE_IR_NONE;
    if (callable->parameters.count != type->parameter_count
        || callable->result != substituted_type(interpreter, scopes, scope, type->result)
        || (open_row ? callable->effects.count < type->effects.count
            : callable->effects.count != type->effects.count)) return false;
    for (size_t index = 0; index < type->parameter_count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (local >= ir->local_count
            || ir->locals[local].access
                != ir->accesses[type->parameter_access_offset + index]
            || ir->locals[local].type != substituted_type(interpreter, scopes, scope,
                ir->type_ids[type->parameter_offset + index])) return false;
    }
    for (size_t index = 0; index < type->effects.count; ++index) {
        const BoneIrEffect *right = &ir->effects[type->effects.offset + index];
        bool found = false;
        for (size_t other = open_row ? 0 : index;
            !found && other < (open_row ? callable->effects.count : index + 1);
            ++other) {
            const BoneIrEffect *left = &ir->effects[callable->effects.offset + other];
            found = left->authority_kind == right->authority_kind
                && left->authority == right->authority
                && left->error_type == right->error_type
                && strcmp(left->name, right->name) == 0;
        }
        if (!found) return false;
    }
    return true;
}

/* Checks the top of a value against its type; its parts are pushed to check. */
static bool type_check_node(Interpreter *interpreter, BoneValueWalk *checks,
    BoneValueWalk *scopes, TypeCheck check, const BoneInterpreterValue *self) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneInterpreterValue *value = check.value;
    BoneIrTypeId type_id = check.type;
    if (type_id >= ir->type_count) return false;
    if (ir->types[type_id].kind == BONE_IR_TYPE_PARAMETER) {
        type_id = substituted_type(interpreter, scopes, check.scope, type_id);
        if (type_id == BONE_IR_NONE) return false;
    }
    const BoneIrType *type = &ir->types[type_id];
    if (type->kind == BONE_IR_TYPE_SELF) {
        if (self == NULL || value->kind != self->kind) return false;
        if (value->kind == BONE_INTERPRETER_VALUE_RECORD
            || value->kind == BONE_INTERPRETER_VALUE_ENUM) {
            return value->as.aggregate.definition == self->as.aggregate.definition;
        }
        if (value->kind == BONE_INTERPRETER_VALUE_DISTINCT) {
            return value->as.distinct.definition == self->as.distinct.definition;
        }
        if (value->kind == BONE_INTERPRETER_VALUE_CAPABILITY) {
            return value->as.capability.definition == self->as.capability.definition;
        }
        return value->kind != BONE_INTERPRETER_VALUE_INVALID;
    }
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
            return value->kind == BONE_INTERPRETER_VALUE_INT64;
        case BONE_IR_TYPE_BOOL:
            return value->kind == BONE_INTERPRETER_VALUE_BOOL;
        case BONE_IR_TYPE_TEXT:
            return value->kind == BONE_INTERPRETER_VALUE_TEXT && value->as.text.bytes != NULL;
        case BONE_IR_TYPE_UNIT:
            return value->kind == BONE_INTERPRETER_VALUE_UNIT;
        case BONE_IR_TYPE_NEVER:
            return false;
        case BONE_IR_TYPE_FUNCTION:
            return function_matches_type(interpreter, scopes, check.scope, value, type);
        case BONE_IR_TYPE_TUPLE:
            if (value->kind != BONE_INTERPRETER_VALUE_TUPLE
                || value->as.aggregate.definition != BONE_IR_NONE
                || value->as.aggregate.variant != BONE_IR_NONE
                || value->as.aggregate.field_count != type->argument_count
                || value->as.aggregate.fields == NULL) return false;
            for (size_t index = 0; index < type->argument_count; ++index) {
                if (!type_check_later(checks, &value->as.aggregate.fields[index],
                    ir->type_ids[type->argument_offset + index], check.scope)) return false;
            }
            return true;
        case BONE_IR_TYPE_NOMINAL: {
            if (type->definition >= ir->definition_count) return false;
            const BoneIrDefinition *definition = &ir->definitions[type->definition];
            if (definition->generic_parameters.count != type->argument_count) return false;
            /* Inside the definition its parameters stand for the type's arguments. */
            size_t scope = check.scope;
            if (type->argument_count != 0) {
                TypeScope inner = {
                    .parent = check.scope,
                    .offset = definition->generic_parameters.offset,
                    .count = type->argument_count,
                    .arguments = ir->type_ids + type->argument_offset,
                };
                scope = scopes->count;
                if (!bone_value_walk_push(scopes, &inner)) return false;
            }
            if (definition->kind == BONE_IR_DEFINITION_CAPABILITY) {
                return value->kind == BONE_INTERPRETER_VALUE_CAPABILITY
                    && bone_ir_capability_accepts(ir, type->definition,
                        value->as.capability.definition)
                    && capability_value_valid(ir, value, 0);
            }
            if (definition->intrinsic == BONE_INTRINSIC_BYTES) {
                return value->kind == BONE_INTERPRETER_VALUE_BYTES
                    && value->as.text.bytes != NULL;
            }
            if (definition->intrinsic == BONE_INTRINSIC_LIST
                || definition->intrinsic == BONE_INTRINSIC_MAP) {
                /* The elements were checked when the collection was built. */
                return value->kind == (definition->intrinsic == BONE_INTRINSIC_LIST
                    ? BONE_INTERPRETER_VALUE_LIST : BONE_INTERPRETER_VALUE_MAP);
            }
            BoneIrSlice fields = {0};
            if (definition->kind == BONE_IR_DEFINITION_RECORD) {
                if (value->kind != BONE_INTERPRETER_VALUE_RECORD
                    || value->as.aggregate.definition != type->definition) return false;
                fields = definition->fields;
            } else if (definition->kind == BONE_IR_DEFINITION_ENUM) {
                if (value->kind != BONE_INTERPRETER_VALUE_ENUM
                    || value->as.aggregate.definition != type->definition
                    || value->as.aggregate.variant >= ir->variant_count
                    || ir->variants[value->as.aggregate.variant].owner
                        != type->definition) return false;
                fields = ir->variants[value->as.aggregate.variant].fields;
            } else if (definition->kind == BONE_IR_DEFINITION_DISTINCT
                || definition->kind == BONE_IR_DEFINITION_REFINED) {
                return value->kind == BONE_INTERPRETER_VALUE_DISTINCT
                    && value->as.distinct.definition == type->definition
                    && value->as.distinct.value != NULL
                    && type_check_later(checks, value->as.distinct.value,
                        definition->representation, scope);
            } else {
                return false;
            }
            if (fields.count != value->as.aggregate.field_count
                || (fields.count != 0 && value->as.aggregate.fields == NULL)) return false;
            for (size_t index = 0; index < fields.count; ++index) {
                if (!type_check_later(checks, &value->as.aggregate.fields[index],
                    ir->fields[fields.offset + index].type, scope)) return false;
            }
            return true;
        }
        default: return false;
    }
}

/* Whether a value of any depth has the type, checked without recursing. */
static bool value_matches_type(Interpreter *interpreter,
    const BoneInterpreterValue *value, BoneIrTypeId type_id,
    const BoneInterpreterValue *self) {
    BoneValueWalk checks = {.size = sizeof(TypeCheck)};
    BoneValueWalk scopes = {.size = sizeof(TypeScope)};
    TypeCheck check = {value, type_id, NO_SCOPE};
    bool matches = true;
    do {
        matches = type_check_node(interpreter, &checks, &scopes, check, self);
    } while (matches && bone_value_walk_pop(&checks, &check));
    bone_value_walk_free(&checks);
    bone_value_walk_free(&scopes);
    return matches;
}

static Flow evaluate(Interpreter *interpreter, BoneIrExpressionId expression_id);

static Flow invoke(Interpreter *interpreter, BoneIrCallableId callable,
    const BoneInterpreterValue *receiver, BoneInterpreterValue *arguments,
    size_t argument_count, const BoneIrTypeId *type_arguments,
    size_t type_argument_count, const BoneIrDispatchEvidence *evidence,
    size_t evidence_count, BoneInterpreterValue *receiver_writeback,
    BoneInterpreterValue *argument_writebacks, BoneSpan span);
static bool validate_authority(Interpreter *interpreter,
    const BoneIrCallable *callable, const BoneInterpreterValue *receiver,
    const BoneInterpreterValue *result, BoneSpan span);
static void free_values(BoneInterpreterValue *values, size_t count);

/*
 * The per-local arrays of a frame, indexed by local. Every frame has room for
 * every local of the program, so they are not cleared when they are made: a
 * local's value and authority root are read only while it is bound. The
 * arrays of frames that have ended are kept for the next frame of the run:
 * frame_release leaves `bound`, `registered` and `authority_known` false
 * again, since every local a frame binds is registered and cleaned up.
 */
struct FrameStorage {
    FrameStorage *next;
    BoneInterpreterValue *locals;
    bool *bound;
    bool *registered;
    void **authority_roots;
    bool *authority_known;
    BoneIrLocalId *binding_order;
};

static void frame_storage_free(FrameStorage *storage) {
    if (storage == NULL) return;
    free(storage->locals);
    free(storage->bound);
    free(storage->registered);
    free(storage->authority_roots);
    free(storage->authority_known);
    free(storage->binding_order);
    free(storage);
}

static FrameStorage *frame_storage_new(size_t locals) {
    FrameStorage *storage = calloc(1, sizeof(*storage));
    if (storage == NULL) return NULL;
    storage->locals = malloc(locals * sizeof(*storage->locals));
    storage->bound = calloc(locals, sizeof(*storage->bound));
    storage->registered = calloc(locals, sizeof(*storage->registered));
    storage->authority_roots = malloc(locals * sizeof(*storage->authority_roots));
    storage->authority_known = calloc(locals, sizeof(*storage->authority_known));
    storage->binding_order = malloc(locals * sizeof(*storage->binding_order));
    if (storage->locals != NULL && storage->bound != NULL && storage->registered != NULL
        && storage->authority_roots != NULL && storage->authority_known != NULL
        && storage->binding_order != NULL) return storage;
    frame_storage_free(storage);
    return NULL;
}

/* Frees the arrays kept for frames to come, at the end of a run. */
static void frame_storage_release_spare(Interpreter *interpreter) {
    while (interpreter->spare != NULL) {
        FrameStorage *next = interpreter->spare->next;
        frame_storage_free(interpreter->spare);
        interpreter->spare = next;
    }
}

static bool frame_allocate(Interpreter *interpreter, Frame *frame, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    if (ir->local_count == 0) return true;
    FrameStorage *storage = interpreter->spare;
    if (storage != NULL) interpreter->spare = storage->next;
    else storage = frame_storage_new(ir->local_count);
    if (storage == NULL) {
        memset(frame, 0, sizeof(*frame));
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
            "frame allocation failed");
        return false;
    }
    storage->next = NULL;
    frame->storage = storage;
    frame->locals = storage->locals;
    frame->bound = storage->bound;
    frame->registered = storage->registered;
    frame->authority_roots = storage->authority_roots;
    frame->authority_known = storage->authority_known;
    frame->binding_order = storage->binding_order;
    return true;
}

static void frame_release(Interpreter *interpreter, Frame *frame) {
    while (frame->binding_count != 0) {
        cleanup_binding(interpreter, frame,
            frame->binding_order[frame->binding_count - 1]);
    }
    free_values(frame->contract_snapshots,
        interpreter->request->ir->snapshot_count);
    if (frame->storage != NULL) {
        frame->storage->next = interpreter->spare;
        interpreter->spare = frame->storage;
    }
}

/* The index-th obligation a call to the callable checks, in checking order. */
static const BoneIrObligation *callable_contract(const BoneIr *ir,
    BoneIrCallableId callable_id, size_t index) {
    return &ir->obligations[ir->obligation_ids[
        ir->callables[callable_id].contracts.offset + index]];
}

/*
 * A trait method's clauses read the trait method's own parameters: when they
 * are checked for an implementation method, those are bound to the method's
 * receiver and parameters by position.
 */
static bool bind_requirement_inputs(Interpreter *interpreter, Frame *contract,
    BoneIrCallableId callable_id, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    if (callable->requirement == BONE_IR_NONE) return true;
    const BoneIrCallable *requirement = &ir->callables[callable->requirement];
    for (size_t index = 0; index <= callable->parameters.count; ++index) {
        BoneIrLocalId from = index == 0 ? callable->receiver
            : ir->roots[callable->parameters.offset + index - 1];
        BoneIrLocalId to = index == 0 ? requirement->receiver
            : ir->roots[requirement->parameters.offset + index - 1];
        if (from >= ir->local_count || to >= ir->local_count || !contract->bound[from]) {
            continue;
        }
        if (contract->bound[to]) bone_interpreter_value_free(&contract->locals[to]);
        contract->bound[to] = false;
        if (!clone_runtime(interpreter, span, &contract->locals[to],
            &contract->locals[from])) return false;
        contract->bound[to] = true;
        if (!contract->registered[to]) {
            contract->registered[to] = true;
            contract->binding_order[contract->binding_count++] = to;
        }
        contract->authority_roots[to] = contract->authority_roots[from];
        contract->authority_known[to] = contract->authority_known[from];
    }
    return true;
}

static bool contract_frame_init(Interpreter *interpreter, Frame *contract,
    const Frame *source, BoneIrCallableId callable_id, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    memset(contract, 0, sizeof(*contract));
    contract->contract_callable = callable_id;
    contract->parent = source->parent;
    contract->call = source->call;
    contract->called = source->called;
    contract->type_arguments = source->type_arguments;
    contract->type_argument_count = source->type_argument_count;
    contract->type_parameter_offset = source->type_parameter_offset;
    contract->evidence = source->evidence;
    contract->evidence_count = source->evidence_count;
    if (!frame_allocate(interpreter, contract, span)) return false;
    /* Every bound local is registered, and found in the binding order. */
    for (size_t index = 0; index < source->binding_count; ++index) {
        BoneIrLocalId local = source->binding_order[index];
        if (!source->bound[local] || contract->bound[local]) continue;
        if (!clone_runtime(interpreter, span, &contract->locals[local],
            &source->locals[local])) {
            frame_release(interpreter, contract);
            return false;
        }
        contract->bound[local] = true;
        contract->registered[local] = true;
        contract->binding_order[contract->binding_count++] = local;
        contract->authority_roots[local] = source->authority_roots[local];
        contract->authority_known[local] = source->authority_known[local];
    }
    if (ir->snapshot_count != 0) {
        contract->contract_snapshots = calloc(ir->snapshot_count,
            sizeof(*contract->contract_snapshots));
        if (contract->contract_snapshots == NULL) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
                "contract snapshot allocation failed");
            frame_release(interpreter, contract);
            return false;
        }
    }
    if (!bind_requirement_inputs(interpreter, contract, callable_id, span)) {
        frame_release(interpreter, contract);
        return false;
    }
    return true;
}

/* Evaluates an obligation's predicate in the contract frame; false when the
   evaluation itself failed. */
static bool evaluate_predicate(Interpreter *interpreter, Frame *contract,
    const BoneIrObligation *obligation, const BoneInterpreterValue *result,
    bool *satisfied) {
    Frame *saved = interpreter->frame;
    contract->contract_obligation = obligation;
    contract->contract_result = result;
    interpreter->frame = contract;
    Flow predicate = evaluate(interpreter, obligation->predicate);
    interpreter->frame = saved;
    contract->contract_obligation = NULL;
    contract->contract_result = NULL;
    if (predicate.kind == FLOW_ERROR) return false;
    *satisfied = predicate.value.as.boolean;
    bone_interpreter_value_free(&predicate.value);
    return true;
}

/*
 * The `decreases` measure of a recursive callable, on entry, after its
 * requires and guards: called from the body of a function on the same cycle
 * whose measure was m, the measure was m >= 0 and is now smaller than m.
 */
static bool check_recursion_measure(Interpreter *interpreter, Frame *contract,
    BoneIrCallableId callable_id, size_t caller_cycle, int64_t caller_measure,
    int64_t *measure) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrObligation *obligation = bone_ir_callable_measure(ir, callable_id);
    if (obligation == NULL) return true;
    Frame *saved = interpreter->frame;
    contract->contract_obligation = obligation;
    interpreter->frame = contract;
    Flow value = evaluate(interpreter, obligation->predicate);
    interpreter->frame = saved;
    contract->contract_obligation = NULL;
    if (value.kind == FLOW_ERROR) return false;
    *measure = value.value.as.integer;
    if (caller_cycle == 0 || caller_cycle != ir->callables[callable_id].cycle) return true;
    if (caller_measure < 0) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION,
            ir->expressions[obligation->predicate].span, "decreases measure was negative");
        return false;
    }
    if (*measure >= caller_measure) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION,
            ir->expressions[obligation->predicate].span,
            "decreases measure did not get smaller");
        return false;
    }
    return true;
}

/* Whether the lambda `upper` may be entered on top of the lambda `lower`
   of its cycle: the graph has a path from `lower` to it through lambdas
   alone (specification, Recursion). */
static bool lambda_follows(const BoneIr *ir, BoneIrCallableId lower, BoneIrCallableId upper) {
    BoneIrSlice predecessors = ir->callables[upper].lambda_predecessors;
    size_t low = 0;
    size_t high = predecessors.count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        BoneIrCallableId candidate = ir->lambda_predecessors[predecessors.offset + middle];
        if (candidate == lower) return true;
        if (candidate < lower) low = middle + 1;
        else high = middle;
    }
    return false;
}

/* The entry for `cycle` in the table of each cycle's most recent measure,
   which is allocated on first use; NULL when memory runs out. */
static CycleMeasure *cycle_measure(Interpreter *interpreter, size_t cycle, BoneSpan span) {
    if (interpreter->cycle_measures == NULL) {
        const BoneIr *ir = interpreter->request->ir;
        size_t count = 0;
        for (size_t index = 0; index < ir->callable_count; ++index) {
            if (ir->callables[index].cycle > count) count = ir->callables[index].cycle;
        }
        interpreter->cycle_measures = calloc(count + 1, sizeof(CycleMeasure));
        interpreter->lambda_marks = calloc(ir->callable_count + 1, sizeof(size_t));
        if (interpreter->cycle_measures == NULL || interpreter->lambda_marks == NULL) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
                "runtime value allocation failed");
            return NULL;
        }
        interpreter->cycle_count = count + 1;
    }
    return cycle < interpreter->cycle_count ? &interpreter->cycle_measures[cycle] : NULL;
}

/* A violated clause is reported at the clause. */
static bool evaluate_contract(Interpreter *interpreter, Frame *contract,
    const BoneIrObligation *obligation, const BoneInterpreterValue *result) {
    const BoneIr *ir = interpreter->request->ir;
    bool satisfied = false;
    if (!evaluate_predicate(interpreter, contract, obligation, result, &satisfied)) {
        return false;
    }
    if (!satisfied) {
        bone_interpreter_fail(interpreter, obligation->kind == BONE_CONTRACT_REQUIRES
            ? BONE_INTERPRETER_REQUIRE_VIOLATION
            : BONE_INTERPRETER_ENSURE_VIOLATION,
            ir->expressions[obligation->predicate].span,
            obligation->kind == BONE_CONTRACT_REQUIRES
                ? "requires contract was not satisfied"
                : "ensures contract was not satisfied");
    }
    return satisfied;
}

static bool capture_contract_snapshots(Interpreter *interpreter, Frame *contract,
    BoneIrCallableId callable_id) {
    const BoneIr *ir = interpreter->request->ir;
    Frame *saved = interpreter->frame;
    interpreter->frame = contract;
    for (size_t clause = 0; clause < ir->callables[callable_id].contracts.count; ++clause) {
        const BoneIrObligation *obligation = callable_contract(ir, callable_id, clause);
        if (obligation->kind != BONE_CONTRACT_ENSURES) continue;
        for (size_t entry = 0; entry < obligation->snapshots.count; ++entry) {
            size_t index = obligation->snapshots.offset + entry;
            contract->contract_obligation = obligation;
            Flow value = evaluate(interpreter, ir->snapshots[index].operand);
            contract->contract_obligation = NULL;
            if (value.kind != FLOW_VALUE) {
                bone_interpreter_value_free(&value.value);
                interpreter->frame = saved;
                return false;
            }
            contract->contract_snapshots[index] = value.value;
        }
    }
    interpreter->frame = saved;
    return true;
}

/*
 * `fails` clauses have two kinds of line. A guard, `<error> when
 * <condition>`, is tried on entry, after `requires` and in the state it
 * sees: the guards are taken in written order and the first whose condition
 * holds makes the callable fail with its error before the body runs, so no
 * later condition is evaluated. A line without `when` is an error pattern:
 * with a `fails` clause present, every error the body fails with must match
 * one of them.
 *
 * Returns false when an evaluation went wrong. Otherwise `*held` tells
 * whether a guard held, and `*failure` is then the failure it raised.
 */
static bool evaluate_guards(Interpreter *interpreter, Frame *contract,
    BoneIrCallableId callable_id, Flow *failure, bool *held) {
    const BoneIr *ir = interpreter->request->ir;
    *held = false;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const BoneIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != BONE_CONTRACT_FAILS || obligation->error == BONE_IR_NONE) continue;
        bool satisfied = false;
        if (!evaluate_predicate(interpreter, contract, obligation, NULL, &satisfied)) {
            return false;
        }
        if (!satisfied) continue;
        Frame *saved = interpreter->frame;
        contract->contract_obligation = obligation;
        interpreter->frame = contract;
        Flow error = evaluate(interpreter, obligation->error);
        interpreter->frame = saved;
        contract->contract_obligation = NULL;
        if (error.kind == FLOW_ERROR) return false;
        error.kind = FLOW_FAIL;
        error.error_type = ir->expressions[obligation->error].type;
        error.fail_span = obligation->span;
        error.failed_call = NULL;
        *failure = error;
        *held = true;
        return true;
    }
    return true;
}

/* The body of the callable failed with the error carried by `failure`. */
static bool check_fails_failed(Interpreter *interpreter,
    BoneIrCallableId callable_id, const Flow *failure) {
    const BoneIr *ir = interpreter->request->ir;
    bool described = false;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const BoneIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != BONE_CONTRACT_FAILS) continue;
        described = true;
        if (obligation->pattern >= ir->pattern_count
            || ir->patterns[obligation->pattern].type != failure->error_type) continue;
        /* The names a `fails` pattern binds are never read. */
        const BoneInterpreterValue **leaves = ir->local_count == 0 ? NULL
            : malloc(ir->local_count * sizeof(*leaves));
        size_t leaf_count = 0;
        int selected = ir->local_count != 0 && leaves == NULL ? -1
            : match_pattern(interpreter, obligation->pattern,
                &failure->value, leaves, &leaf_count, ir->local_count, 0);
        free(leaves);
        if (selected < 0) return false;
        if (selected != 0) return true;
    }
    if (described) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_FAILS_VIOLATION, failure->fail_span,
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows");
        return false;
    }
    return true;
}

static bool check_postconditions(Interpreter *interpreter, Frame *contract,
    BoneIrCallableId callable_id, const BoneInterpreterValue *result) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const BoneIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != BONE_CONTRACT_ENSURES) continue;
        if (!evaluate_contract(interpreter, contract, obligation,
            obligation->result_available ? result : NULL)) return false;
    }
    return true;
}

static bool refresh_contract_local(Interpreter *interpreter, Frame *contract,
    const Frame *body, BoneIrLocalId local, BoneSpan span) {
    if (contract->bound[local]) bone_interpreter_value_free(&contract->locals[local]);
    contract->bound[local] = false;
    if (!clone_runtime(interpreter, span, &contract->locals[local],
        &body->locals[local])) return false;
    contract->bound[local] = true;
    contract->authority_roots[local] = body->authority_roots[local];
    contract->authority_known[local] = body->authority_known[local];
    return true;
}

static bool refresh_contract_writebacks(Interpreter *interpreter, Frame *contract,
    const Frame *body, const BoneIrCallable *callable, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    if (callable->receiver != BONE_IR_NONE
        && callable->receiver_access == BONE_ACCESS_EXCLUSIVE
        && !refresh_contract_local(interpreter, contract, body,
            callable->receiver, span)) return false;
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (ir->locals[local].access == BONE_ACCESS_EXCLUSIVE
            && !refresh_contract_local(interpreter, contract, body, local, span)) {
            return false;
        }
    }
    return bind_requirement_inputs(interpreter, contract, contract->contract_callable, span);
}

/*
 * Checks the predicate of the refined type a construction builds. A predicate
 * that does not hold is a defect, unless the construction is marked with
 * `try` and the type names an error: then `*failure` is that failure and
 * `*failed` is set; or unless `violated` is given, which is then set instead.
 * False when the construction cannot produce a value.
 */
static bool check_refinement(Interpreter *interpreter,
    BoneIrDefinitionId definition_id, BoneIrTypeId type, BoneSpan span,
    const BoneInterpreterValue *value, bool tried, Flow *failure, bool *failed,
    bool *violated) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrDefinition *definition = &ir->definitions[definition_id];
    if (definition->kind != BONE_IR_DEFINITION_REFINED) return true;
    const BoneIrType *nominal = &ir->types[type];
    Frame refinement;
    memset(&refinement, 0, sizeof(refinement));
    refinement.parent = interpreter->frame;
    refinement.type_arguments = nominal->argument_count == 0 ? NULL
        : &ir->type_ids[nominal->argument_offset];
    refinement.type_argument_count = nominal->argument_count;
    refinement.type_parameter_offset = definition->generic_parameters.offset;
    refinement.contract_self = value;
    if (!frame_allocate(interpreter, &refinement, span)) return false;
    Frame *saved = interpreter->frame;
    interpreter->frame = &refinement;
    bool satisfied = true;
    for (size_t index = 0; satisfied && index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (obligation->owner_kind != BONE_CONTRACT_OWNER_TYPE
            || obligation->owner != definition_id) continue;
        refinement.contract_obligation = obligation;
        Flow predicate = evaluate(interpreter, obligation->predicate);
        refinement.contract_obligation = NULL;
        if (predicate.kind == FLOW_ERROR) {
            satisfied = false;
        } else {
            satisfied = predicate.value.as.boolean;
            bone_interpreter_value_free(&predicate.value);
            if (!satisfied && tried && obligation->error != BONE_IR_NONE) {
                refinement.contract_obligation = obligation;
                Flow error = evaluate(interpreter, obligation->error);
                refinement.contract_obligation = NULL;
                if (error.kind == FLOW_VALUE) {
                    error.kind = FLOW_FAIL;
                    error.error_type = ir->expressions[obligation->error].type;
                    error.fail_span = obligation->span;
                    error.failed_call = NULL;
                    *failure = error;
                    *failed = true;
                }
            } else if (!satisfied && violated != NULL) {
                *violated = true;
            } else if (!satisfied) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_REFINEMENT_VIOLATION,
                    ir->expressions[obligation->predicate].span,
                    "refined type predicate was not satisfied");
            }
        }
    }
    interpreter->frame = saved;
    frame_release(interpreter, &refinement);
    return satisfied;
}

/*
 * Checks the refined values inside an entry argument, depth first in the order
 * the value holds them (fields in declaration order, items and entries in
 * order, a map entry's key before its value) and each one's representation
 * before the value itself. False when the walk stopped: a predicate failed,
 * which is the run's failure, or one did not hold, and `*violated` is its type.
 * A generic refined type is not checked: no argument can give one.
 */
static bool argument_refinements_hold(Interpreter *interpreter, BoneValueWalk *scopes,
    size_t scope, const BoneInterpreterValue *value, BoneIrTypeId type_id, BoneSpan span,
    BoneIrDefinitionId *violated) {
    const BoneIr *ir = interpreter->request->ir;
    type_id = substituted_type(interpreter, scopes, scope, type_id);
    if (type_id == BONE_IR_NONE) return true;
    const BoneIrType *type = &ir->types[type_id];
    if (type->kind == BONE_IR_TYPE_TUPLE) {
        for (size_t index = 0; index < type->argument_count; ++index) {
            if (!argument_refinements_hold(interpreter, scopes, scope,
                &value->as.aggregate.fields[index],
                ir->type_ids[type->argument_offset + index], span, violated)) return false;
        }
        return true;
    }
    if (type->kind != BONE_IR_TYPE_NOMINAL || type->definition >= ir->definition_count) {
        return true;
    }
    BoneIrTypeId key = BONE_IR_NONE;
    BoneIrTypeId element = BONE_IR_NONE;
    if (bone_ir_type_list_element(ir, type_id, &element)
        || bone_ir_type_map_entry(ir, type_id, &key, &element)) {
        const BoneInterpreterCollection *collection = value->as.collection;
        size_t width = key == BONE_IR_NONE ? 1 : 2;
        for (size_t index = 0; index < width * collection->count; ++index) {
            if (!argument_refinements_hold(interpreter, scopes, scope,
                &collection->items[index], width == 2 && index % 2 == 0 ? key : element,
                span, violated)) return false;
        }
        return true;
    }
    const BoneIrDefinition *definition = &ir->definitions[type->definition];
    /* Inside the definition its parameters stand for the type's arguments. */
    size_t outer = scopes->count;
    size_t inner = scope;
    if (type->argument_count != 0) {
        TypeScope arguments = {
            .parent = scope,
            .offset = definition->generic_parameters.offset,
            .count = type->argument_count,
            .arguments = ir->type_ids + type->argument_offset,
        };
        inner = scopes->count;
        if (!bone_value_walk_push(scopes, &arguments)) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
                "argument check allocation failed");
            return false;
        }
    }
    bool held = true;
    if (definition->kind == BONE_IR_DEFINITION_RECORD
        || definition->kind == BONE_IR_DEFINITION_ENUM) {
        BoneIrSlice fields = definition->kind == BONE_IR_DEFINITION_RECORD
            ? definition->fields : ir->variants[value->as.aggregate.variant].fields;
        for (size_t index = 0; held && index < fields.count; ++index) {
            held = argument_refinements_hold(interpreter, scopes, inner,
                &value->as.aggregate.fields[index], ir->fields[fields.offset + index].type,
                span, violated);
        }
    } else if (definition->kind == BONE_IR_DEFINITION_DISTINCT
        || definition->kind == BONE_IR_DEFINITION_REFINED) {
        held = argument_refinements_hold(interpreter, scopes, inner,
            value->as.distinct.value, definition->representation, span, violated);
        if (held && definition->kind == BONE_IR_DEFINITION_REFINED
            && type->argument_count == 0) {
            Flow failure = flow_new(FLOW_ERROR);
            bool failed = false;
            bool unsatisfied = false;
            held = check_refinement(interpreter, type->definition, type_id, span,
                value->as.distinct.value, false, &failure, &failed, &unsatisfied);
            if (unsatisfied) *violated = type->definition;
        }
    }
    scopes->count = outer;
    return held;
}

/*
 * Before the entry point runs, the refined values among its arguments are
 * checked, in parameter order; one whose predicate does not hold stops the
 * run with BONE-RUNTIME-REFINEMENT-VIOLATION at the entry's declaration, as a
 * built module does (docs/wasm-backend.md, "Arguments").
 */
static bool entry_arguments_hold(Interpreter *interpreter, BoneIrCallableId callable,
    const BoneInterpreterValue *arguments) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrCallable *entry = &ir->callables[callable];
    BoneValueWalk scopes = {.size = sizeof(TypeScope)};
    BoneIrDefinitionId violated = BONE_IR_NONE;
    size_t parameter = 0;
    bool held = true;
    for (; held && parameter < entry->parameters.count; ++parameter) {
        held = argument_refinements_hold(interpreter, &scopes, NO_SCOPE,
            &arguments[parameter], ir->locals[ir->roots[entry->parameters.offset + parameter]].type,
            entry->span, &violated);
    }
    bone_value_walk_free(&scopes);
    if (violated == BONE_IR_NONE) return held;
    BoneProgramDescription description;
    const char *reason = NULL;
    char *prefix = NULL;
    if (bone_program_description_build(ir, callable, &description, &reason)) {
        prefix = bone_program_argument_violation_prefix(&description, parameter - 1);
        bone_program_description_free(&description);
    }
    bone_interpreter_fail(interpreter, BONE_INTERPRETER_REFINEMENT_VIOLATION, entry->span,
        "%s" BONE_ARGUMENT_VIOLATION_FORMAT, prefix == NULL ? "" : prefix,
        ir->definitions[violated].name);
    free(prefix);
    return false;
}

static void free_values(BoneInterpreterValue *values, size_t count) {
    if (values == NULL) return;
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_free(&values[index]);
    free(values);
}

static bool prepare_operation_contracts(Interpreter *interpreter,
    BoneIrCallableId callable, const BoneInterpreterValue *receiver,
    const BoneInterpreterValue *arguments, size_t argument_count, BoneSpan span,
    Frame *operation_frame, Frame *contract, Flow *guard, bool *guarded) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrCallable *operation = &ir->callables[callable];
    memset(operation_frame, 0, sizeof(*operation_frame));
    operation_frame->parent = interpreter->frame;
    operation_frame->call = span;
    operation_frame->called = true;
    if (!frame_allocate(interpreter, operation_frame, span)) return false;
    interpreter->frame = operation_frame;
    bool bound = operation->receiver == BONE_IR_NONE
        || bind_local(interpreter, operation_frame, operation->receiver,
            receiver, span);
    if (bound && operation->capability_source != BONE_IR_NONE) {
        bound = bind_local(interpreter, operation_frame, operation->capability_source,
            receiver->as.capability.source, span);
    }
    for (size_t index = 0; bound && index < argument_count; ++index) {
        bound = bind_local(interpreter, operation_frame,
            ir->roots[operation->parameters.offset + index],
            &arguments[index], span);
    }
    bool contract_ready = false;
    if (bound) {
        contract_ready = contract_frame_init(interpreter, contract,
            operation_frame, callable, span);
        bound = contract_ready;
    }
    for (size_t index = 0; bound && index < operation->contracts.count; ++index) {
        const BoneIrObligation *obligation = callable_contract(ir, callable, index);
        if (obligation->kind == BONE_CONTRACT_REQUIRES) {
            bound = evaluate_contract(interpreter, contract, obligation, NULL);
        }
    }
    *guarded = false;
    if (bound) bound = evaluate_guards(interpreter, contract, callable, guard, guarded);
    if (bound && !*guarded) {
        bound = capture_contract_snapshots(interpreter, contract, callable);
    }
    if (bound) return true;
    if (contract_ready) frame_release(interpreter, contract);
    interpreter->frame = operation_frame->parent;
    frame_release(interpreter, operation_frame);
    return false;
}

static void release_operation_contracts(Interpreter *interpreter,
    Frame *operation_frame, Frame *contract) {
    frame_release(interpreter, contract);
    interpreter->frame = operation_frame->parent;
    frame_release(interpreter, operation_frame);
}

/* The type of the index-th `fails<E>` of the operation's row, from 1, or
   BONE_IR_NONE. */
static BoneIrTypeId host_error_type(const BoneIr *ir, const BoneIrCallable *operation,
    size_t index) {
    for (size_t effect = 0; effect < operation->effects.count; ++effect) {
        BoneIrTypeId error = ir->effects[operation->effects.offset + effect].error_type;
        if (error != BONE_IR_NONE && --index == 0) return error;
    }
    return BONE_IR_NONE;
}

/* A list a host operation returned counts one value and one step for each
   item, and the texts and bytes in it count against the text budget. */
static bool charge_host_list(Interpreter *interpreter, const BoneInterpreterValue *value,
    BoneSpan span) {
    if (value->kind != BONE_INTERPRETER_VALUE_LIST) return true;
    const BoneInterpreterLimits *limits = &interpreter->request->limits;
    BoneInterpreterLimits *used = &interpreter->result->used;
    for (size_t index = 0; index < value->as.collection->count; ++index) {
        size_t nodes = limits->value_nodes - used->value_nodes;
        size_t bytes = limits->text_bytes - used->text_bytes;
        bool text = false;
        if (!consume(interpreter, &used->steps, limits->steps, BONE_INTERPRETER_STEP_LIMIT,
                span, "step")) return false;
        if (!value_fits(&value->as.collection->items[index], &nodes, &bytes, &text)) {
            bone_interpreter_fail(interpreter,
                text ? BONE_INTERPRETER_TEXT_LIMIT : BONE_INTERPRETER_VALUE_LIMIT, span,
                text ? "text byte limit exceeded" : "value node limit exceeded");
            return false;
        }
        used->value_nodes = limits->value_nodes - nodes;
        used->text_bytes = limits->text_bytes - bytes;
        if (!bone_interpreter_within_memory(interpreter)) return false;
    }
    return true;
}

/* An operation with a body is called like a function: it may lie on a cycle
   of measured callables, through an interface. A host operation is not. */
static Flow invoke_operation(Interpreter *interpreter,
    const BoneInterpreterValue *receiver, BoneIrCallableId callable,
    BoneInterpreterValue *arguments, size_t argument_count,
    BoneInterpreterValue *argument_writebacks, BoneSpan span) {
    Flow error = flow_new(FLOW_ERROR);
    const BoneIr *ir = interpreter->request->ir;
    /* A call through an interface runs the operation of the capability the
       receiver is. */
    callable = bone_ir_capability_operation(ir, receiver->as.capability.definition,
        callable);
    const BoneIrCallable *operation = &ir->callables[callable];
    if (operation->body != BONE_IR_NONE) {
        return invoke(interpreter, callable, receiver, arguments, argument_count,
            NULL, 0, NULL, 0, NULL, argument_writebacks, span);
    }
    for (size_t index = 0; index < operation->parameters.count; ++index) {
        BoneIrLocalId local = ir->roots[operation->parameters.offset + index];
        if (ir->locals[local].access == BONE_ACCESS_EXCLUSIVE) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_UNBOUND_OPERATION, span,
                "bodyless capability operations do not support inout writeback");
            return error;
        }
    }
    size_t caller_cycle = interpreter->measure_cycle;
    int64_t caller_measure = interpreter->measure;
    interpreter->measure_cycle = 0;
    Frame host_frame;
    Frame contract;
    Flow guard = error;
    bool guarded = false;
    if (!prepare_operation_contracts(interpreter, callable, receiver,
        arguments, argument_count, span, &host_frame, &contract, &guard, &guarded)) {
        interpreter->measure_cycle = caller_cycle;
        interpreter->measure = caller_measure;
        return error;
    }
    if (guarded) {
        release_operation_contracts(interpreter, &host_frame, &contract);
        interpreter->measure_cycle = caller_cycle;
        interpreter->measure = caller_measure;
        return guard;
    }
    if (interpreter->request->host_operation == NULL) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_UNBOUND_OPERATION, span,
            "capability operation '%s' is unbound", operation->name);
        goto host_done;
    }
    if (interpreter->request->host_allows != NULL
        && !interpreter->request->host_allows(interpreter->request->host_context,
            interpreter->request->ir, callable, &receiver->as.capability)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_UNBOUND_OPERATION, span,
            "capability operation '%s' is not allowed for this root", operation->name);
        goto host_done;
    }
    if (!consume(interpreter, &interpreter->result->used.host_calls,
        interpreter->request->limits.host_calls, BONE_INTERPRETER_HOST_CALL_LIMIT,
        span, "host call")) goto host_done;
    BoneInterpreterValue borrowed;
    bone_interpreter_value_init(&borrowed);
    BoneInterpreterHostFailure failure = {0};
    bool ok = interpreter->request->host_operation(interpreter->request->host_context,
        interpreter->request->ir, callable, &receiver->as.capability,
        arguments, argument_count, &borrowed, &failure);
    if (!ok) {
        size_t length = 0;
        const char *message = bone_interpreter_host_failure_message(&failure, &length);
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_HOST_ERROR, span, "%.*s",
            (int)length, message);
        goto host_done;
    }
    /* What the host returned, or the error it raised: the call then ends as
       if the operation's body had failed at the call. */
    BoneIrTypeId type = failure.error_index == 0 ? operation->result
        : host_error_type(ir, operation, failure.error_index);
    if (type == BONE_IR_NONE || !value_shape_valid(&borrowed)
        || !value_matches_type(interpreter, &borrowed, type, receiver)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_TYPE_INVARIANT, span,
            failure.error_index == 0 ? "host operation result does not match its IR type"
                : "host operation error is not of a type the operation fails with");
        goto host_done;
    }
    Flow flow = flow_new(failure.error_index == 0 ? FLOW_VALUE : FLOW_FAIL);
    if (!import_runtime(interpreter, span, &flow.value, &borrowed)
        || !charge_host_list(interpreter, &flow.value, span)) {
        bone_interpreter_value_free(&flow.value);
        goto host_done;
    }
    if (failure.error_index != 0) {
        flow.error_type = type;
        flow.fail_span = span;
        if (!check_fails_failed(interpreter, callable, &flow)) {
            bone_interpreter_value_free(&flow.value);
            goto host_done;
        }
        error = flow;
        goto host_done;
    }
    if (!validate_authority(interpreter, operation, receiver, &flow.value, span)) {
        bone_interpreter_value_free(&flow.value);
        goto host_done;
    }
    if (!check_postconditions(interpreter, &contract, callable, &flow.value)) {
        bone_interpreter_value_free(&flow.value);
        goto host_done;
    }
    error = flow;
host_done:
    release_operation_contracts(interpreter, &host_frame, &contract);
    interpreter->measure_cycle = caller_cycle;
    interpreter->measure = caller_measure;
    return error;
}

static const BoneIrDispatchEvidence *resolve_parameter_evidence(
    Frame *frame, BoneIrGenericParameterId parameter,
    BoneIrDefinitionId trait, BoneIrCallableId requirement
) {
    if (frame == NULL) return NULL;
    for (size_t index = 0; index < frame->evidence_count; ++index) {
        const BoneIrDispatchEvidence *entry = &frame->evidence[index];
        if (entry->binding != parameter || entry->trait != trait
            || entry->requirement != requirement) continue;
        if (!entry->forwarded) return entry;
        return resolve_parameter_evidence(frame->parent, entry->parameter,
            trait, requirement);
    }
    return NULL;
}

/* The implementation method a method call's evidence selects, or BONE_IR_NONE. */
static BoneIrCallableId resolve_evidence(Interpreter *interpreter,
    const BoneIrDispatchEvidence *candidate) {
    if (!candidate->forwarded) return candidate->method;
    /* `Self` in a trait's clauses: the implementation they are checked for. */
    if (candidate->parameter == BONE_IR_NONE) {
        return bone_ir_self_method(interpreter->request->ir,
            interpreter->frame->contract_callable, candidate->requirement);
    }
    const BoneIrDispatchEvidence *selected = resolve_parameter_evidence(interpreter->frame,
        candidate->parameter, candidate->trait, candidate->requirement);
    return selected == NULL ? BONE_IR_NONE : selected->method;
}

/* The type arguments and evidence a request supplies for a generic entry. */
static bool validate_invocation_evidence(Interpreter *interpreter,
    const BoneIrCallable *callable, const BoneIrTypeId *type_arguments,
    size_t type_argument_count, const BoneIrDispatchEvidence *evidence,
    size_t evidence_count, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneInterpreterCode code = BONE_INTERPRETER_INVALID_REQUEST;
    if ((type_argument_count != 0 && type_arguments == NULL)
        || (evidence_count != 0 && evidence == NULL)) {
        bone_interpreter_fail(interpreter, code, span,
            "generic invocation metadata is missing");
        return false;
    }
    for (size_t index = 0; index < type_argument_count; ++index) {
        if (type_arguments[index] >= ir->type_count) {
            bone_interpreter_fail(interpreter, code, span,
                "generic invocation type argument is out of range");
            return false;
        }
    }
    for (size_t index = 0; index < evidence_count; ++index) {
        const BoneIrDispatchEvidence *entry = &evidence[index];
        if (entry->binding < callable->generic_parameters.offset
            || entry->binding - callable->generic_parameters.offset
                >= callable->generic_parameters.count
            || ir->generic_parameters[entry->binding].trait_bound != entry->trait) {
            bone_interpreter_fail(interpreter, code, span,
                "generic invocation evidence domain is invalid");
            return false;
        }
        size_t ordinal = entry->binding - callable->generic_parameters.offset;
        BoneIrTypeId argument = type_arguments[ordinal];
        if (entry->forwarded) {
            Frame *caller = interpreter->frame;
            if (caller == NULL
                || entry->parameter < caller->type_parameter_offset
                || entry->parameter - caller->type_parameter_offset
                    >= caller->type_argument_count
                || ir->types[argument].kind != BONE_IR_TYPE_PARAMETER
                || ir->types[argument].definition != entry->parameter) {
                bone_interpreter_fail(interpreter, code, span,
                    "forwarded invocation evidence has no matching caller parameter");
                return false;
            }
        } else if (entry->type != argument) {
            bone_interpreter_fail(interpreter, code, span,
                "concrete invocation evidence has the wrong type");
            return false;
        }
        for (size_t previous = 0; previous < index; ++previous) {
            if (evidence[previous].binding == entry->binding
                && evidence[previous].requirement == entry->requirement) {
                bone_interpreter_fail(interpreter, code, span,
                    "generic invocation evidence binding is duplicated");
                return false;
            }
        }
    }
    for (size_t ordinal = 0; ordinal < callable->generic_parameters.count; ++ordinal) {
        BoneIrGenericParameterId parameter
            = callable->generic_parameters.offset + ordinal;
        BoneIrDefinitionId trait = ir->generic_parameters[parameter].trait_bound;
        if (trait == BONE_IR_NONE) continue;
        BoneIrSlice requirements = ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            BoneIrCallableId requirement
                = ir->members[requirements.offset + member].callable;
            size_t found = 0;
            for (size_t index = 0; index < evidence_count; ++index) {
                if (evidence[index].binding == parameter
                    && evidence[index].requirement == requirement) ++found;
            }
            if (found != 1) {
                bone_interpreter_fail(interpreter, code, span,
                    "generic invocation evidence binding is incomplete");
                return false;
            }
        }
    }
    return true;
}

static bool validate_authority(Interpreter *interpreter,
    const BoneIrCallable *callable, const BoneInterpreterValue *receiver,
    const BoneInterpreterValue *result, BoneSpan span) {
    if (callable->result_authority_kind == BONE_IR_AUTHORITY_NONE) return true;
    if (result->kind != BONE_INTERPRETER_VALUE_CAPABILITY) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_TYPE_INVARIANT, span,
            "authority-returning callable returned a non-capability");
        return false;
    }
    void *authority_root = receiver != NULL
        && receiver->kind == BONE_INTERPRETER_VALUE_CAPABILITY
        ? receiver->as.capability.root : NULL;
    bool authority_known = receiver != NULL
        && receiver->kind == BONE_INTERPRETER_VALUE_CAPABILITY;
    if (callable->result_authority_kind == BONE_IR_AUTHORITY_LOCAL) {
        BoneIrLocalId local = callable->result_authority;
        authority_known = interpreter->frame != NULL
            && local < interpreter->request->ir->local_count
            && interpreter->frame->authority_known[local];
        authority_root = authority_known
            ? interpreter->frame->authority_roots[local] : NULL;
    }
    if (!authority_known || authority_root != result->as.capability.root) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_TYPE_INVARIANT, span,
            "returned capability has the wrong authority root");
        return false;
    }
    return true;
}

/*
 * The body of an intrinsic function: the compiler's implementation, applied
 * to the parameters the frame binds. Everything around it — contracts, the
 * call depth, the result check — is what invoke() does for any callable.
 */
static Flow invoke_intrinsic(Interpreter *interpreter, const BoneIrCallable *callable,
    Frame *frame, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    /* Views of the parameters, which stay owned by the frame. */
    BoneInterpreterValue arguments[4];
    size_t count = callable->parameters.count;
    Flow output = flow_new(FLOW_ERROR);
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = frame->locals[ir->roots[callable->parameters.offset + index]];
    }
    if (bone_interpreter_intrinsic(interpreter, ir->definitions[callable->owner].intrinsic,
            arguments, span, &output.value)) {
        output.kind = FLOW_VALUE;
    }
    return output;
}

static Flow invoke(Interpreter *interpreter, BoneIrCallableId callable_id,
    const BoneInterpreterValue *receiver, BoneInterpreterValue *arguments,
    size_t argument_count, const BoneIrTypeId *type_arguments,
    size_t type_argument_count, const BoneIrDispatchEvidence *evidence,
    size_t evidence_count, BoneInterpreterValue *receiver_writeback,
    BoneInterpreterValue *argument_writebacks, BoneSpan span) {
    Flow error = flow_new(FLOW_ERROR);
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    if (interpreter->depth >= interpreter->request->limits.call_depth) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_CALL_DEPTH_LIMIT, span,
            "call depth limit exceeded");
        return error;
    }
    Frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.parent = interpreter->frame;
    frame.call = span;
    frame.called = true;
    frame.type_arguments = type_arguments;
    frame.type_argument_count = type_argument_count;
    frame.type_parameter_offset = callable->generic_parameters.offset;
    frame.evidence = evidence;
    frame.evidence_count = evidence_count;
    if (!frame_allocate(interpreter, &frame, span)) return error;
    interpreter->frame = &frame;
    ++interpreter->depth;
    /* What called this: a measured body on a cycle, or nothing to check. A
       callable on no cycle keeps it: a callback it calls may lie on the
       cycle of the body that called it (specification, Recursion). */
    size_t caller_cycle = interpreter->measure_cycle;
    int64_t caller_measure = interpreter->measure;
    bool lambda = callable->kind == BONE_IR_CALLABLE_LAMBDA;
    bool keeps_measure = callable->cycle == 0;
    if (!keeps_measure) interpreter->measure_cycle = 0;
    /* This activation is now its cycle's most recent. A function has no
       measure until its own has been checked; a lambda passes on the
       measure of the activation it was entered on, once it is let in. */
    CycleMeasure *latest = NULL;
    CycleMeasure enclosing = {0};
    if (callable->cycle != 0) {
        latest = cycle_measure(interpreter, callable->cycle, span);
        if (latest == NULL) {
            frame_release(interpreter, &frame);
            --interpreter->depth;
            interpreter->frame = frame.parent;
            interpreter->measure_cycle = caller_cycle;
            return error;
        }
        enclosing = *latest;
        if (!lambda) {
            latest->measured = false;
            latest->lambda = 0;
            latest->base = interpreter->depth;
        }
    }
    if (interpreter->depth > interpreter->result->used.call_depth) {
        interpreter->result->used.call_depth = interpreter->depth;
    }
    bool bound = true;
    /* The arguments of the entry call come from outside the program; the
       type checker has already made every other call's agree with its types. */
    for (size_t index = 0; bound && interpreter->depth == 1 && index < argument_count;
        ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (!value_matches_type(interpreter, &arguments[index],
                ir->locals[local].type, receiver)) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
                span, "call argument does not match its substituted IR type");
            bound = false;
        }
    }
    if (bound && callable->receiver != BONE_IR_NONE) {
        bound = bind_local(interpreter, &frame, callable->receiver, receiver, span);
    }
    if (bound && callable->capability_source != BONE_IR_NONE) {
        bound = bind_local(interpreter, &frame, callable->capability_source,
            receiver->as.capability.source, span);
    }
    /* A lambda's captured values, which were counted when it was created. */
    const BoneInterpreterValue *environment = callable->kind == BONE_IR_CALLABLE_LAMBDA
        && receiver != NULL && receiver->as.callable.receiver != NULL
        ? receiver->as.callable.receiver : NULL;
    for (size_t index = 0; bound && environment != NULL
        && index < callable->captures.count; ++index) {
        BoneIrLocalId local = ir->roots[callable->captures.offset + index];
        if (!bone_interpreter_value_clone(&frame.locals[local],
                &environment->as.aggregate.fields[index])) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
                "runtime value allocation failed");
            bound = false;
            break;
        }
        frame.bound[local] = true;
        frame.registered[local] = true;
        frame.binding_order[frame.binding_count++] = local;
    }
    for (size_t index = 0; bound && index < argument_count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        bound = bind_local(interpreter, &frame, local, &arguments[index], span);
    }
    Frame contract;
    bool contract_ready = false;
    if (bound) {
        contract_ready = contract_frame_init(interpreter, &contract, &frame,
            callable_id, span);
        bound = contract_ready;
        for (size_t index = 0; bound && index < callable->contracts.count; ++index) {
            const BoneIrObligation *obligation = callable_contract(ir, callable_id, index);
            if (obligation->kind == BONE_CONTRACT_REQUIRES) {
                bound = evaluate_contract(interpreter, &contract, obligation, NULL);
            }
        }
    }
    if (bound && interpreter->request->observe_call != NULL
        && callable->kind == BONE_IR_CALLABLE_FUNCTION && receiver == NULL
        && type_argument_count == 0) {
        interpreter->request->observe_call(interpreter->request->observe_context,
            callable_id, arguments, argument_count);
    }
    /* A guard that holds fails the call here: the body does not run and the
       `old(...)` snapshots, which only `ensures` reads, are not taken. */
    Flow guard = error;
    bool guarded = false;
    if (bound) {
        bound = evaluate_guards(interpreter, &contract, callable_id, &guard, &guarded);
    }
    if (bound && !guarded) {
        bound = capture_contract_snapshots(interpreter, &contract, callable_id);
    }
    int64_t measure = 0;
    if (bound && !guarded && callable->cycle != 0 && !lambda) {
        bound = check_recursion_measure(interpreter, &contract, callable_id,
            caller_cycle, caller_measure, &measure);
        if (bound && bone_ir_callable_measure(ir, callable_id) != NULL) {
            interpreter->measure_cycle = callable->cycle;
            interpreter->measure = measure;
            latest->measured = true;
            latest->measure = measure;
        }
    }
    /* A lambda on a cycle may be entered on top of a lambda of its cycle
       only when the graph has a path from that lambda to it through lambdas
       alone, and one on a cycle of lambdas alone only when it is not running
       since the cycle's most recent function activation; its calls into the
       cycle are then compared with the measure of the cycle's most recent
       activation. */
    size_t *mark = NULL;
    size_t enclosing_mark = 0;
    if (bound && lambda && latest != NULL) {
        if ((enclosing.lambda != 0 && !lambda_follows(ir, enclosing.lambda - 1, callable_id))
            || (callable->lambda_reenters
                && interpreter->lambda_marks[callable_id] == latest->base + 1)) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION,
                callable->span, "decreases measure did not get smaller");
            bound = false;
        } else {
            if (callable->lambda_reenters) {
                mark = &interpreter->lambda_marks[callable_id];
                enclosing_mark = *mark;
                *mark = latest->base + 1;
            }
            latest->lambda = callable_id + 1;
            if (latest->measured) {
                interpreter->measure_cycle = callable->cycle;
                interpreter->measure = latest->measure;
            }
        }
    }
    /* While the body runs it alone holds each `inout` parameter: the
       argument and the contract frame's copy, which requires, the guards,
       the snapshots and the measure have read, are let go, and
       refresh_contract_writebacks binds the final value for ensures. When
       the caller handed its local over (hand_over_inout_locals), the body
       holds the only reference and changes the value in place. */
    for (size_t index = 0; bound && !guarded && index < argument_count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (ir->locals[local].access != BONE_ACCESS_EXCLUSIVE) continue;
        bone_interpreter_value_free(&arguments[index]);
        (void)bone_interpreter_value_unit(&arguments[index]);
        if (contract_ready && contract.bound[local]) {
            bone_interpreter_value_free(&contract.locals[local]);
            (void)bone_interpreter_value_unit(&contract.locals[local]);
        }
    }
    Flow result = error;
    if (bound && guarded) result = guard;
    else if (bound && callable->body != BONE_IR_NONE) {
        result = evaluate(interpreter, callable->body);
    } else if (bound && callable->kind == BONE_IR_CALLABLE_FUNCTION
        && ir->definitions[callable->owner].intrinsic != BONE_INTRINSIC_NONE) {
        result = invoke_intrinsic(interpreter, callable, &frame, span);
    } else if (bound) bone_interpreter_fail(interpreter, BONE_INTERPRETER_UNBOUND_OPERATION, span,
        "bodyless callable '%s' cannot execute directly", callable->name);
    if (!keeps_measure) interpreter->measure_cycle = 0;
    if (latest != NULL && !lambda) latest->measured = false;
    /* A failed call returns no value, checks no postcondition and writes
       nothing back: its `inout` arguments stay as they were. What its body
       fails with must be an error its `fails` clause allows. */
    bool failed = result.kind == FLOW_FAIL;
    if (failed && !guarded && contract_ready
        && !check_fails_failed(interpreter, callable_id, &result)) {
        bone_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
        failed = false;
    }
    if (result.kind != FLOW_ERROR && !failed && contract_ready
        && !refresh_contract_writebacks(interpreter, &contract, &frame,
            callable, span)) {
        bone_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && contract_ready
        && !check_postconditions(interpreter, &contract, callable_id, &result.value)) {
        bone_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && callable->receiver != BONE_IR_NONE
        && callable->receiver_access == BONE_ACCESS_EXCLUSIVE) {
        BoneIrLocalId local = callable->receiver;
        *receiver_writeback = frame.locals[local];
        bone_interpreter_value_init(&frame.locals[local]);
        frame.bound[local] = false;
    }
    for (size_t index = 0;
        result.kind != FLOW_ERROR && !failed && index < argument_count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (ir->locals[local].access != BONE_ACCESS_EXCLUSIVE) continue;
        argument_writebacks[index] = frame.locals[local];
        bone_interpreter_value_init(&frame.locals[local]);
        frame.bound[local] = false;
    }
    if (contract_ready) frame_release(interpreter, &contract);
    frame_release(interpreter, &frame);
    --interpreter->depth;
    interpreter->frame = frame.parent;
    interpreter->measure_cycle = caller_cycle;
    interpreter->measure = caller_measure;
    if (latest != NULL) *latest = enclosing;
    if (mark != NULL) *mark = enclosing_mark;
    if (result.kind == FLOW_RETURN) result.kind = FLOW_VALUE;
    return result;
}

/* Every Int64 result outside the type's range, whatever the operator. */
static const char overflow_message[] = "checked Int64 arithmetic overflow";

static const char *comparison_text(BoneTokenKind operator_kind) {
    switch (operator_kind) {
        case BONE_TOKEN_EQUAL_EQUAL: return "==";
        case BONE_TOKEN_BANG_EQUAL: return "!=";
        case BONE_TOKEN_LESS: return "<";
        case BONE_TOKEN_LESS_EQUAL: return "<=";
        case BONE_TOKEN_GREATER: return ">";
        case BONE_TOKEN_GREATER_EQUAL: return ">=";
        default: return NULL;
    }
}

/* A comparison that is a conjunct of a test being explained and is the first
   to be false: keeps its operands, written as diagnostics write values. */
static void explain_comparison(Interpreter *interpreter, const BoneIrExpression *expression,
    const BoneInterpreterValue *left, const BoneInterpreterValue *right,
    const BoneInterpreterValue *output) {
    const BoneIr *ir = interpreter->request->ir;
    BoneInterpreterExplanation *explain = interpreter->request->explain;
    const char *text = comparison_text(expression->as.binary.operator_kind);
    if (!interpreter->conjuncts[expression - ir->expressions] || text == NULL
        || explain->conjunct != BONE_IR_NONE || output->kind != BONE_INTERPRETER_VALUE_BOOL
        || output->as.boolean) return;
    size_t length = 0;
    free(explain->left);
    free(explain->right);
    explain->operator_text = text;
    explain->left = bone_interpreter_value_render(ir, left, &length);
    explain->right = bone_interpreter_value_render(ir, right, &length);
}

static Flow evaluate_binary(Interpreter *interpreter,
    const BoneIrExpression *expression) {
    Flow left = evaluate(interpreter, expression->as.binary.left);
    if (left.kind != FLOW_VALUE) return left;
    BoneTokenKind operator_kind = expression->as.binary.operator_kind;
    if ((operator_kind == BONE_TOKEN_AMP_AMP || operator_kind == BONE_TOKEN_PIPE_PIPE)
        && left.value.kind == BONE_INTERPRETER_VALUE_BOOL
        && ((operator_kind == BONE_TOKEN_AMP_AMP && !left.value.as.boolean)
            || (operator_kind == BONE_TOKEN_PIPE_PIPE && left.value.as.boolean))) {
        return left;
    }
    Flow right = evaluate(interpreter, expression->as.binary.right);
    if (right.kind != FLOW_VALUE) {
        bone_interpreter_value_free(&left.value);
        return right;
    }
    Flow output = flow_new(FLOW_VALUE);
    bool valid = new_value(interpreter, expression->span);
    if (valid && (operator_kind == BONE_TOKEN_EQUAL_EQUAL
        || operator_kind == BONE_TOKEN_BANG_EQUAL)) {
        /* A step for each pair of parts compared below the values. */
        bool supported = true;
        size_t compared = 0;
        size_t room = interpreter->request->limits.steps - interpreter->result->used.steps;
        bool equal = value_equal(&left.value, &right.value, &supported, &compared,
            room == SIZE_MAX ? room : room + 1);
        valid = bone_interpreter_charge_steps(interpreter, expression->span,
            compared == 0 ? 0 : compared - 1);
        if (valid) {
            bone_interpreter_value_bool(&output.value,
                operator_kind == BONE_TOKEN_EQUAL_EQUAL ? equal : !equal);
        }
    } else if (valid && left.value.kind == BONE_INTERPRETER_VALUE_BOOL
        && right.value.kind == BONE_INTERPRETER_VALUE_BOOL
        && (operator_kind == BONE_TOKEN_AMP_AMP || operator_kind == BONE_TOKEN_PIPE_PIPE)) {
        bone_interpreter_value_bool(&output.value, operator_kind == BONE_TOKEN_AMP_AMP
            ? left.value.as.boolean && right.value.as.boolean
            : left.value.as.boolean || right.value.as.boolean);
    } else if (valid && left.value.kind == BONE_INTERPRETER_VALUE_INT64
        && right.value.kind == BONE_INTERPRETER_VALUE_INT64) {
        int64_t a = left.value.as.integer;
        int64_t b = right.value.as.integer;
        int64_t value = 0;
        bool boolean = false;
        bool comparison = false;
        switch (operator_kind) {
            case BONE_TOKEN_PLUS:
                valid = !((b > 0 && a > INT64_MAX - b)
                    || (b < 0 && a < INT64_MIN - b));
                if (valid) value = a + b;
                break;
            case BONE_TOKEN_MINUS:
                valid = !((b < 0 && a > INT64_MAX + b)
                    || (b > 0 && a < INT64_MIN + b));
                if (valid) value = a - b;
                break;
            case BONE_TOKEN_STAR:
                if (a == 0 || b == 0) value = 0;
                else if (a == -1) valid = b != INT64_MIN, value = valid ? -b : 0;
                else if (b == -1) valid = a != INT64_MIN, value = valid ? -a : 0;
                else valid = !((a > 0 && b > 0 && a > INT64_MAX / b)
                    || (a > 0 && b < 0 && b < INT64_MIN / a)
                    || (a < 0 && b > 0 && a < INT64_MIN / b)
                    || (a < 0 && b < 0 && a < INT64_MAX / b));
                if (valid && a != 0 && b != 0 && a != -1 && b != -1) value = a * b;
                break;
            case BONE_TOKEN_SLASH:
            case BONE_TOKEN_PERCENT:
                if (b == 0) {
                    bone_interpreter_fail(interpreter, BONE_INTERPRETER_DIVISION_BY_ZERO,
                        expression->span, "integer division by zero");
                    valid = false;
                } else if (a == INT64_MIN && b == -1) valid = false;
                else value = operator_kind == BONE_TOKEN_SLASH ? a / b : a % b;
                break;
            case BONE_TOKEN_LESS: comparison = true; boolean = a < b; break;
            case BONE_TOKEN_LESS_EQUAL: comparison = true; boolean = a <= b; break;
            case BONE_TOKEN_GREATER: comparison = true; boolean = a > b; break;
            case BONE_TOKEN_GREATER_EQUAL: comparison = true; boolean = a >= b; break;
            default: valid = false; break;
        }
        if (!valid && interpreter->result->diagnostic.code == BONE_INTERPRETER_OK) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTEGER_OVERFLOW,
                expression->span, overflow_message);
        }
        if (valid) {
            if (comparison) bone_interpreter_value_bool(&output.value, boolean);
            else bone_interpreter_value_int64(&output.value, value);
        }
    } else if (valid && left.value.kind == BONE_INTERPRETER_VALUE_LIST
        && right.value.kind == BONE_INTERPRETER_VALUE_LIST
        && operator_kind == BONE_TOKEN_PLUS) {
        valid = bone_interpreter_list_concat(interpreter, &left.value, &right.value,
            expression->span, &output.value);
    } else if (valid) {
        /* Text, or bytes, which are compared and joined as text is. */
        valid = bone_interpreter_text_binary(interpreter, operator_kind,
            &left.value.as.text, &right.value.as.text, expression->span, &output.value);
        if (valid && left.value.kind == BONE_INTERPRETER_VALUE_BYTES
            && operator_kind == BONE_TOKEN_PLUS) {
            output.value.kind = BONE_INTERPRETER_VALUE_BYTES;
        }
    }
    if (valid && interpreter->conjuncts != NULL) {
        explain_comparison(interpreter, expression, &left.value, &right.value, &output.value);
    }
    bone_interpreter_value_free(&left.value);
    bone_interpreter_value_free(&right.value);
    if (!valid) output.kind = FLOW_ERROR;
    return output;
}

static bool compound_integer(Interpreter *interpreter, BoneTokenKind operator_kind,
    int64_t left, int64_t right, BoneSpan span, int64_t *result) {
    bool valid = true;
    switch (operator_kind) {
        case BONE_TOKEN_PLUS_EQUAL:
            valid = !((right > 0 && left > INT64_MAX - right)
                || (right < 0 && left < INT64_MIN - right));
            if (valid) *result = left + right;
            break;
        case BONE_TOKEN_MINUS_EQUAL:
            valid = !((right < 0 && left > INT64_MAX + right)
                || (right > 0 && left < INT64_MIN + right));
            if (valid) *result = left - right;
            break;
        case BONE_TOKEN_STAR_EQUAL:
            if (left == 0 || right == 0) *result = 0;
            else if (left == -1) valid = right != INT64_MIN,
                *result = valid ? -right : 0;
            else if (right == -1) valid = left != INT64_MIN,
                *result = valid ? -left : 0;
            else {
                valid = !((left > 0 && right > 0 && left > INT64_MAX / right)
                    || (left > 0 && right < 0 && right < INT64_MIN / left)
                    || (left < 0 && right > 0 && left < INT64_MIN / right)
                    || (left < 0 && right < 0 && left < INT64_MAX / right));
                if (valid) *result = left * right;
            }
            break;
        case BONE_TOKEN_SLASH_EQUAL:
        case BONE_TOKEN_PERCENT_EQUAL:
            if (right == 0) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_DIVISION_BY_ZERO, span,
                    "integer division by zero");
                return false;
            }
            valid = left != INT64_MIN || right != -1;
            if (valid) *result = operator_kind == BONE_TOKEN_SLASH_EQUAL
                ? left / right : left % right;
            break;
        default: return false;
    }
    if (!valid) bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTEGER_OVERFLOW, span,
        overflow_message);
    return valid;
}

/*
 * A lambda's value (see BoneInterpreterCallableValue). In a generic function
 * the captured values are followed by the number of type arguments, the type
 * arguments, and per piece of evidence its fields, resolved to what the
 * calls below the creating function would resolve them to: the lambda may
 * run after that function has returned.
 */
enum { LAMBDA_EVIDENCE_FIELDS = 7 };

static Flow create_lambda(Interpreter *interpreter, const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrCallable *lambda = &ir->callables[expression->as.lambda.callable];
    Frame *frame = interpreter->frame;
    size_t captures = expression->as.lambda.captures.count;
    bool generic = lambda->generic_parameters.count != 0 && frame != NULL;
    size_t types = generic ? frame->type_argument_count : 0;
    size_t evidence = generic ? frame->evidence_count : 0;
    size_t total = captures + (generic ? 1 + types + LAMBDA_EVIDENCE_FIELDS * evidence : 0);
    Flow output = flow_new(FLOW_VALUE);
    output.value.kind = BONE_INTERPRETER_VALUE_FUNCTION;
    output.value.as.callable.callable = expression->as.lambda.callable;
    if (total != 0) {
        BoneInterpreterValue *environment = bone_interpreter_parts_new(1);
        BoneInterpreterValue *fields = bone_interpreter_parts_new(total);
        if (environment == NULL || fields == NULL) {
            if (environment != NULL) free(block_header(environment));
            if (fields != NULL) free(block_header(fields));
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT,
                expression->span, "runtime value allocation failed");
            return flow_new(FLOW_ERROR);
        }
        environment->kind = BONE_INTERPRETER_VALUE_TUPLE;
        environment->as.aggregate.definition = BONE_IR_NONE;
        environment->as.aggregate.variant = BONE_IR_NONE;
        environment->as.aggregate.fields = fields;
        environment->as.aggregate.field_count = total;
        output.value.as.callable.receiver = environment;
        /* Each captured value is copied as a tuple's element is. */
        for (size_t index = 0; index < captures; ++index) {
            BoneIrLocalId local = ir->roots[expression->as.lambda.captures.offset + index];
            if (!consume(interpreter, &interpreter->result->used.steps,
                    interpreter->request->limits.steps, BONE_INTERPRETER_STEP_LIMIT,
                    expression->span, "step")
                || !clone_runtime(interpreter, expression->span, &fields[index],
                    lookup_local(interpreter, local, NULL))) {
                bone_interpreter_value_free(&output.value);
                return flow_new(FLOW_ERROR);
            }
        }
        if (generic) {
            size_t at = captures;
            bone_interpreter_value_int64(&fields[at++], (int64_t)types);
            for (size_t index = 0; index < types; ++index) {
                BoneIrTypeId type = substituted_type(interpreter, NULL, NO_SCOPE,
                    frame->type_arguments[index]);
                bone_interpreter_value_int64(&fields[at++], type == BONE_IR_NONE
                    ? (int64_t)frame->type_arguments[index] : (int64_t)type);
            }
            for (size_t index = 0; index < evidence; ++index) {
                BoneIrDispatchEvidence entry = frame->evidence[index];
                if (entry.forwarded && entry.parameter != BONE_IR_NONE) {
                    const BoneIrDispatchEvidence *resolved = resolve_parameter_evidence(
                        frame->parent, entry.parameter, entry.trait, entry.requirement);
                    if (resolved != NULL) {
                        BoneIrGenericParameterId binding = entry.binding;
                        entry = *resolved;
                        entry.binding = binding;
                    }
                }
                const size_t values[LAMBDA_EVIDENCE_FIELDS] = {entry.trait, entry.requirement,
                    entry.implementation, entry.method, entry.type, entry.binding,
                    entry.forwarded ? entry.parameter : BONE_IR_NONE};
                for (size_t field = 0; field < LAMBDA_EVIDENCE_FIELDS; ++field) {
                    bone_interpreter_value_int64(&fields[at++], (int64_t)values[field]);
                }
            }
        }
    }
    if (!new_value(interpreter, expression->span)) {
        bone_interpreter_value_free(&output.value);
        return flow_new(FLOW_ERROR);
    }
    return output;
}

/* Calls a lambda's value with the type arguments and evidence it holds. */
static Flow invoke_lambda(Interpreter *interpreter, const BoneInterpreterValue *closure,
    BoneInterpreterValue *arguments, size_t argument_count,
    BoneInterpreterValue *writebacks, BoneSpan span) {
    const BoneIr *ir = interpreter->request->ir;
    BoneIrCallableId callable = closure->as.callable.callable;
    const BoneInterpreterValue *environment = closure->as.callable.receiver;
    size_t captures = ir->callables[callable].captures.count;
    size_t types = 0;
    size_t evidence = 0;
    const BoneInterpreterValue *fields = NULL;
    if (environment != NULL && environment->as.aggregate.field_count > captures) {
        fields = environment->as.aggregate.fields + captures;
        types = (size_t)fields[0].as.integer;
        evidence = (environment->as.aggregate.field_count - captures - 1 - types)
            / LAMBDA_EVIDENCE_FIELDS;
    }
    BoneIrTypeId *type_arguments = types == 0 ? NULL : malloc(types * sizeof(*type_arguments));
    BoneIrDispatchEvidence *entries = evidence == 0 ? NULL
        : malloc(evidence * sizeof(*entries));
    if ((types != 0 && type_arguments == NULL) || (evidence != 0 && entries == NULL)) {
        free(type_arguments);
        free(entries);
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
            "runtime value allocation failed");
        return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; index < types; ++index) {
        type_arguments[index] = (BoneIrTypeId)fields[1 + index].as.integer;
    }
    for (size_t index = 0; index < evidence; ++index) {
        const BoneInterpreterValue *entry = fields + 1 + types + index * LAMBDA_EVIDENCE_FIELDS;
        entries[index] = (BoneIrDispatchEvidence){
            .trait = (size_t)entry[0].as.integer,
            .requirement = (size_t)entry[1].as.integer,
            .implementation = (size_t)entry[2].as.integer,
            .method = (size_t)entry[3].as.integer,
            .type = (size_t)entry[4].as.integer,
            .binding = (size_t)entry[5].as.integer,
            .parameter = (size_t)entry[6].as.integer,
            .forwarded = (size_t)entry[6].as.integer != BONE_IR_NONE,
        };
    }
    Flow output = invoke(interpreter, callable, closure, arguments, argument_count,
        type_arguments, types, entries, evidence, NULL, writebacks, span);
    free(type_arguments);
    free(entries);
    return output;
}

/* Whether a call can fail: its effect row has a `fails<E>`, or is open. */
static bool call_may_fail(const BoneIr *ir, const BoneIrExpression *expression) {
    if (expression->as.call.effect_parameter != BONE_IR_NONE) return true;
    for (size_t index = 0; index < expression->as.call.effects.count; ++index) {
        if (ir->effects[expression->as.call.effects.offset + index].error_type
            != BONE_IR_NONE) return true;
    }
    return false;
}

/*
 * A call that cannot fail writes every `inout` argument back, so a whole
 * local passed `inout` gives its value to the call instead of sharing it:
 * the callee holds the only reference and changes it in place, and the
 * write-back stores it in the local again. A call that can fail must leave
 * its `inout` arguments as they were, so they stay shared. Done once every
 * argument has been evaluated, when nothing but the call can read the local.
 */
static void hand_over_inout_locals(Interpreter *interpreter, const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < expression->as.call.operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[expression->as.call.operands.offset + index];
        if (operand->access != BONE_ACCESS_EXCLUSIVE
            || ir->expressions[operand->value].kind != BONE_IR_EXPR_PLACE) continue;
        const BoneIrPlace *place = runtime_expression_place(ir, operand->value);
        if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) continue;
        BoneInterpreterValue *held = lookup_local(interpreter, place->local, NULL);
        if (held->kind == BONE_INTERPRETER_VALUE_CAPABILITY) continue;
        bone_interpreter_value_free(held);
        (void)bone_interpreter_value_unit(held);
    }
}

static Flow evaluate_call(Interpreter *interpreter,
    const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    bool tried = interpreter->tried_call == expression;
    interpreter->tried_call = NULL;
    Flow callee = flow_new(FLOW_VALUE);
    bool evaluate_callee = expression->as.call.kind == BONE_IR_CALL_CALLBACK
        || expression->as.call.kind == BONE_IR_CALL_CAPABILITY;
    if (evaluate_callee) {
        callee = evaluate(interpreter, expression->as.call.callee);
        if (callee.kind != FLOW_VALUE) return callee;
    }
    Flow receiver = flow_new(FLOW_VALUE);
    if (expression->as.call.kind == BONE_IR_CALL_METHOD) {
        receiver = evaluate(interpreter, expression->as.call.receiver);
        if (receiver.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&callee.value);
            return receiver;
        }
    }
    size_t count = expression->as.call.operands.count;
    BoneInterpreterValue *arguments = count == 0 ? NULL : calloc(count, sizeof(*arguments));
    BoneInterpreterValue *writebacks = count == 0 ? NULL : calloc(count, sizeof(*writebacks));
    BoneInterpreterValue receiver_writeback;
    bone_interpreter_value_init(&receiver_writeback);
    if (count != 0 && (arguments == NULL || writebacks == NULL)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, expression->span,
            "argument allocation failed");
        bone_interpreter_value_free(&callee.value);
        bone_interpreter_value_free(&receiver.value);
        free(arguments);
        free(writebacks);
        return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; index < count; ++index) {
        BoneIrExpressionId value = ir->operands[
            expression->as.call.operands.offset + index
        ].value;
        Flow argument = evaluate(interpreter, value);
        if (argument.kind != FLOW_VALUE) {
            free_values(arguments, index);
            free_values(writebacks, count);
            bone_interpreter_value_free(&callee.value);
            bone_interpreter_value_free(&receiver.value);
            return argument;
        }
        arguments[index] = argument.value;
    }
    if (!call_may_fail(ir, expression)) hand_over_inout_locals(interpreter, expression);
    Flow output = flow_new(FLOW_ERROR);
    switch (expression->as.call.kind) {
        case BONE_IR_CALL_ENUM_CONSTRUCTOR:
            if (new_value(interpreter, expression->span)) {
                BoneInterpreterValue *fields = count == 0 ? NULL
                    : bone_interpreter_parts_new(count);
                if (count != 0 && fields == NULL) break;
                if (count != 0) memcpy(fields, arguments, count * sizeof(*fields));
                memset(arguments, 0, count * sizeof(*arguments));
                output.kind = FLOW_VALUE;
                output.value.kind = BONE_INTERPRETER_VALUE_ENUM;
                output.value.as.aggregate.definition = expression->as.call.definition;
                output.value.as.aggregate.variant = expression->as.call.variant;
                output.value.as.aggregate.fields = fields;
                output.value.as.aggregate.field_count = count;
            }
            break;
        case BONE_IR_CALL_DISTINCT_CONSTRUCTOR: {
            bool failed = false;
            if (!check_refinement(interpreter, expression->as.call.definition,
                    expression->type, expression->span, &arguments[0], tried,
                    &output, &failed, NULL)) {
                /* A defect, or a failure under `try`, which `output` holds. */
            } else if (new_value(interpreter, expression->span)) {
                output.kind = FLOW_VALUE;
                output.value.kind = BONE_INTERPRETER_VALUE_DISTINCT;
                output.value.as.distinct.definition = expression->as.call.definition;
                output.value.as.distinct.value = bone_interpreter_parts_new(1);
                if (output.value.as.distinct.value == NULL) output.kind = FLOW_ERROR;
                else {
                    *output.value.as.distinct.value = arguments[0];
                    bone_interpreter_value_init(&arguments[0]);
                }
            }
            break;
        }
        case BONE_IR_CALL_CALLBACK:
            if (callee.value.kind == BONE_INTERPRETER_VALUE_FUNCTION
                && ir->callables[callee.value.as.callable.callable].kind
                    == BONE_IR_CALLABLE_LAMBDA) {
                output = invoke_lambda(interpreter, &callee.value, arguments, count,
                    writebacks, expression->span);
                break;
            }
            if (callee.value.kind == BONE_INTERPRETER_VALUE_FUNCTION) {
                output = invoke(interpreter, callee.value.as.callable.callable, NULL,
                    arguments, count, NULL, 0, NULL, 0, NULL, writebacks,
                    expression->span);
                break;
            }
            /* A bound capability operation, called as a callback. */
            output = invoke_operation(interpreter, callee.value.as.callable.receiver,
                callee.value.as.callable.callable, arguments, count, writebacks,
                expression->span);
            break;
        case BONE_IR_CALL_CAPABILITY:
            output = invoke_operation(interpreter, callee.value.as.callable.receiver,
                callee.value.as.callable.callable, arguments, count, writebacks,
                expression->span);
            break;
        case BONE_IR_CALL_METHOD: {
            BoneIrCallableId selected = BONE_IR_NONE;
            for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
                const BoneIrDispatchEvidence *candidate = &ir->evidence[
                    expression->as.call.evidence.offset + index
                ];
                if (candidate->requirement == expression->as.call.callable) {
                    selected = resolve_evidence(interpreter, candidate);
                    break;
                }
            }
            output = invoke(interpreter, selected, &receiver.value,
                arguments, count, NULL, 0, NULL, 0,
                expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE
                    ? &receiver_writeback : NULL,
                writebacks, expression->span);
            break;
        }
        case BONE_IR_CALL_FUNCTION:
            output = invoke(interpreter, expression->as.call.callable, NULL,
                arguments, count,
                expression->as.call.type_arguments.count == 0 ? NULL
                    : ir->type_ids + expression->as.call.type_arguments.offset,
                expression->as.call.type_arguments.count,
                expression->as.call.evidence.count == 0 ? NULL
                    : ir->evidence + expression->as.call.evidence.offset,
                expression->as.call.evidence.count, NULL, writebacks,
                expression->span);
            break;
    }
    if (output.kind == FLOW_FAIL) output.failed_call = expression;
    if (output.kind != FLOW_ERROR) {
        if (receiver_writeback.kind != BONE_INTERPRETER_VALUE_INVALID) {
            const BoneIrPlace *place = runtime_expression_place(ir,
                expression->as.call.receiver);
            if (!charge_place_update(interpreter, place, expression->span)) {
                bone_interpreter_value_free(&output.value);
                output = flow_new(FLOW_ERROR);
            }
        }
        for (size_t index = 0; output.kind != FLOW_ERROR && index < count; ++index) {
            if (writebacks[index].kind == BONE_INTERPRETER_VALUE_INVALID) continue;
            BoneIrExpressionId actual = ir->operands[
                expression->as.call.operands.offset + index].value;
            if (!charge_place_update(interpreter, runtime_expression_place(ir, actual),
                    expression->span)) {
                bone_interpreter_value_free(&output.value);
                output = flow_new(FLOW_ERROR);
            }
        }
    }
    if (output.kind != FLOW_ERROR
        && receiver_writeback.kind != BONE_INTERPRETER_VALUE_INVALID
        && !update_place(interpreter, runtime_expression_place(ir,
            expression->as.call.receiver), &receiver_writeback)) {
        bone_interpreter_value_free(&output.value);
        output = flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; output.kind != FLOW_ERROR && index < count; ++index) {
        if (writebacks[index].kind == BONE_INTERPRETER_VALUE_INVALID) continue;
        BoneIrExpressionId actual = ir->operands[
            expression->as.call.operands.offset + index].value;
        if (!update_place(interpreter, runtime_expression_place(ir, actual),
                &writebacks[index])) {
            bone_interpreter_value_free(&output.value);
            output = flow_new(FLOW_ERROR);
        }
    }
    free_values(arguments, count);
    free_values(writebacks, count);
    bone_interpreter_value_free(&receiver_writeback);
    bone_interpreter_value_free(&callee.value);
    bone_interpreter_value_free(&receiver.value);
    return output;
}

/*
 * Runs the first of the arms whose pattern matches `subject` and whose guard,
 * if any, holds, and returns what its body produced. With `subject_type` set
 * only arms whose pattern has exactly that type are considered. `success` is
 * the arm of a `recover` block that takes the result of its call, if it has
 * one: only that arm is considered when the call `returned`, and it is never
 * considered for an error. `*selected` tells whether an arm ran or the
 * selection itself went wrong; the subject is then released, and otherwise
 * still belongs to the caller.
 */
static Flow evaluate_arms(Interpreter *interpreter, BoneIrSlice arms,
    BoneInterpreterValue *subject, BoneIrTypeId subject_type, BoneIrArmId success,
    bool returned, bool *selected) {
    const BoneIr *ir = interpreter->request->ir;
    *selected = true;
    for (size_t index = 0; index < arms.count; ++index) {
        BoneIrArmId arm_id = ir->arm_ids[arms.offset + index];
        const BoneIrArm *arm = &ir->arms[arm_id];
        if ((arm_id == success) != returned) continue;
        if (subject_type != BONE_IR_NONE
            && ir->patterns[arm->pattern].type != subject_type) continue;
        const BoneInterpreterValue **leaves = arm->bindings.count == 0 ? NULL
            : calloc(arm->bindings.count, sizeof(*leaves));
        if (arm->bindings.count != 0 && leaves == NULL) {
            bone_interpreter_value_free(subject);
            return flow_new(FLOW_ERROR);
        }
        size_t leaf_count = 0;
        int matched = match_pattern(interpreter, arm->pattern,
            subject, leaves, &leaf_count, arm->bindings.count, 0);
        if (matched < 0) {
            free(leaves);
            bone_interpreter_value_free(subject);
            return flow_new(FLOW_ERROR);
        }
        if (matched == 0) {
            free(leaves);
            continue;
        }
        for (size_t binding = 0; binding < arm->bindings.count; ++binding) {
            if (!bind_local(interpreter, interpreter->frame,
                ir->roots[arm->bindings.offset + binding],
                leaves[binding], arm->span)) {
                free(leaves);
                bone_interpreter_value_free(subject);
                cleanup_arm_slice(interpreter, arm->cleanup);
                return flow_new(FLOW_ERROR);
            }
        }
        free(leaves);
        if (arm->guard != BONE_IR_NONE) {
            Flow guard = evaluate(interpreter, arm->guard);
            if (guard.kind != FLOW_VALUE) {
                cleanup_arm_slice(interpreter, arm->cleanup);
                bone_interpreter_value_free(subject);
                return guard;
            }
            bool holds = guard.value.as.boolean;
            bone_interpreter_value_free(&guard.value);
            if (!holds) {
                cleanup_arm_slice(interpreter, arm->cleanup);
                continue;
            }
        }
        bone_interpreter_value_free(subject);
        Flow value = evaluate(interpreter, arm->body);
        cleanup_arm_slice(interpreter, arm->cleanup);
        return value;
    }
    *selected = false;
    return flow_new(FLOW_ERROR);
}

/*
 * A block's value is that of its final statement when that statement is an
 * expression statement, else unit: every other statement resets it.
 */
/*
 * The clauses of a `while` or `loop`. Its invariants are checked at the head
 * of the loop: on entry and after every iteration that goes round again.
 * Its measure is evaluated each time the body begins. When the body begins
 * again, the measure must have been non-negative the last time it began and
 * be smaller now. A run of the body that ends the loop is not held to the
 * bound, so `loop { if done { break } … }` may begin its last run with a
 * negative measure.
 */
static bool loop_value(Interpreter *interpreter, const BoneIrLoopObligation *obligation,
    BoneInterpreterValue *value) {
    Flow flow = evaluate(interpreter, obligation->expression);
    if (flow.kind == FLOW_ERROR) return false;
    *value = flow.value;
    return true;
}

static bool loop_invariants_hold(Interpreter *interpreter, const BoneIrStatement *loop) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < loop->loop_obligations.count; ++index) {
        const BoneIrLoopObligation *obligation
            = &ir->loop_obligations[loop->loop_obligations.offset + index];
        if (obligation->kind != BONE_LOOP_OBLIGATION_INVARIANT_ENTRY) continue;
        BoneInterpreterValue value;
        if (!loop_value(interpreter, obligation, &value)) {
            return false;
        }
        bool holds = value.as.boolean;
        bone_interpreter_value_free(&value);
        if (!holds) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_INVARIANT_VIOLATION,
                obligation->span, "loop invariant was not satisfied");
            return false;
        }
    }
    return true;
}

/* `previous` is the measure when the body last began; `begun` says whether it has. */
static bool loop_measure_decreases(Interpreter *interpreter, const BoneIrStatement *loop,
    int64_t *previous, bool *begun) {
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < loop->loop_obligations.count; ++index) {
        const BoneIrLoopObligation *obligation
            = &ir->loop_obligations[loop->loop_obligations.offset + index];
        if (obligation->kind != BONE_LOOP_OBLIGATION_DECREASES_NONNEGATIVE) continue;
        BoneInterpreterValue value;
        if (!loop_value(interpreter, obligation, &value)) {
            return false;
        }
        int64_t measure = value.as.integer;
        bone_interpreter_value_free(&value);
        if (*begun && *previous < 0) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION,
                obligation->span, "decreases measure was negative");
            return false;
        }
        if (*begun && measure >= *previous) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION,
                obligation->span, "decreases measure did not get smaller");
            return false;
        }
        *previous = measure;
        *begun = true;
    }
    return true;
}

/* `base with { ... }`: the record `base` evaluates to, then each new field
   value in declaration order, each replacing the field it names. A distinct
   or refined base has its record updated, and a refined one its predicate
   checked again, as its construction does, failing under `try` as it does. */
static Flow evaluate_record_update(Interpreter *interpreter,
    const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    bool tried = interpreter->tried_call == expression;
    interpreter->tried_call = NULL;
    Flow output = evaluate(interpreter, expression->as.record.base);
    if (output.kind != FLOW_VALUE) return output;
    BoneIrSlice fields = ir->definitions[expression->as.record.definition].fields;
    /* The base may share its parts with other values; the update changes
       a copy of them that it alone holds. */
    BoneInterpreterValue *record = &output.value;
    bool owned = bone_interpreter_value_own(record);
    if (owned && expression->as.record.wrapper != BONE_IR_NONE) {
        record = output.value.as.distinct.value;
        owned = bone_interpreter_value_own(record);
    }
    if (!owned) {
        bone_interpreter_value_free(&output.value);
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT,
            expression->span, "runtime value allocation failed");
        return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; index < expression->as.record.fields.count; ++index) {
        const BoneIrOperand *operand
            = &ir->operands[expression->as.record.fields.offset + index];
        Flow field = evaluate(interpreter, operand->value);
        if (field.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&output.value);
            return field;
        }
        BoneInterpreterValue *slot
            = &record->as.aggregate.fields[operand->formal - fields.offset];
        bone_interpreter_value_free(slot);
        *slot = field.value;
    }
    Flow failure = flow_new(FLOW_ERROR);
    bool failed = false;
    if ((expression->as.record.wrapper != BONE_IR_NONE
            && !check_refinement(interpreter, expression->as.record.wrapper,
                expression->type, expression->span, record, tried, &failure, &failed, NULL))
        || !new_value(interpreter, expression->span)) {
        bone_interpreter_value_free(&output.value);
        if (!failed) return flow_new(FLOW_ERROR);
        /* Under `try`, a refined type that names an error fails with it. */
        failure.failed_call = expression;
        return failure;
    }
    return output;
}

/*
 * A destructuring `let`: matches the value against the statement's pattern
 * and binds what it names. Unit when it matched.
 */
static Flow bind_pattern(Interpreter *interpreter, const BoneIrStatement *statement,
    const BoneInterpreterValue *value) {
    const BoneIr *ir = interpreter->request->ir;
    size_t count = statement->bindings.count;
    const BoneInterpreterValue **leaves = count == 0 ? NULL
        : calloc(count, sizeof(*leaves));
    if (count != 0 && leaves == NULL) return flow_new(FLOW_ERROR);
    size_t leaf_count = 0;
    int matched = match_pattern(interpreter, statement->pattern, value,
        leaves, &leaf_count, count, 0);
    if (matched == 0 && statement->else_block != BONE_IR_NONE) {
        /* The else block leaves; it has the never type. */
        free(leaves);
        Flow left = evaluate(interpreter, statement->else_block);
        if (left.kind != FLOW_VALUE) return left;
        bone_interpreter_value_free(&left.value);
    }
    if (matched == 0) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_NO_MATCH, statement->span,
            "let pattern did not match");
        if (statement->else_block != BONE_IR_NONE) return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; matched == 1 && index < count; ++index) {
        if (!bind_local(interpreter, interpreter->frame,
                ir->roots[statement->bindings.offset + index], leaves[index],
                statement->span)) matched = -1;
    }
    free(leaves);
    if (matched != 1) return flow_new(FLOW_ERROR);
    Flow done = flow_new(FLOW_VALUE);
    bone_interpreter_value_unit(&done.value);
    return done;
}

static Flow evaluate_block(Interpreter *interpreter,
    const BoneIrExpression *expression) {
    Flow last = flow_new(FLOW_VALUE);
    bone_interpreter_value_unit(&last.value);
    const BoneIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
        const BoneIrStatement *statement = &ir->statements[ir->statement_ids[
            expression->as.block.statements.offset + index
        ]];
        if (statement->kind == BONE_IR_STATEMENT_PANIC) {
            Flow message = evaluate(interpreter, statement->expression);
            if (message.kind != FLOW_VALUE) {
                bone_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return message;
            }
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_PANIC, statement->span,
                "%s", message.value.as.text.bytes);
            bone_interpreter_value_free(&message.value);
            bone_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(FLOW_ERROR);
        }
        if (statement->kind == BONE_IR_STATEMENT_FAIL) {
            Flow error = evaluate(interpreter, statement->expression);
            bone_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            if (error.kind != FLOW_VALUE) return error;
            error.kind = FLOW_FAIL;
            error.error_type = ir->expressions[statement->expression].type;
            error.fail_span = statement->span;
            error.failed_call = NULL;
            return error;
        }
        if (statement->kind == BONE_IR_STATEMENT_UNREACHABLE) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_REACHED_UNREACHABLE,
                statement->span, "execution reached an unreachable statement");
            bone_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(FLOW_ERROR);
        }
        if (statement->kind == BONE_IR_STATEMENT_REQUIRE) {
            Flow condition = evaluate(interpreter, statement->condition);
            if (condition.kind != FLOW_VALUE) {
                bone_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return condition;
            }
            bool required = condition.value.as.boolean;
            bone_interpreter_value_free(&condition.value);
            if (!required) {
                Flow fallback = evaluate(interpreter, statement->expression);
                if (fallback.kind == FLOW_VALUE) {
                    bone_interpreter_value_free(&fallback.value);
                    bone_interpreter_fail(interpreter,
                        BONE_INTERPRETER_REQUIRE_FALLBACK_RETURNED,
                        statement->span,
                        "require fallback returned a value instead of terminating");
                    fallback = flow_new(FLOW_ERROR);
                }
                bone_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return fallback;
            }
            bone_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            bone_interpreter_value_unit(&last.value);
            continue;
        }
        if (statement->kind == BONE_IR_STATEMENT_BREAK
            || statement->kind == BONE_IR_STATEMENT_CONTINUE) {
            bone_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(statement->kind == BONE_IR_STATEMENT_BREAK
                ? FLOW_BREAK : FLOW_CONTINUE);
        }
        if (statement->kind == BONE_IR_STATEMENT_LOOP
            || statement->kind == BONE_IR_STATEMENT_WHILE) {
            Flow loop = flow_new(FLOW_VALUE);
            bone_interpreter_value_unit(&loop.value);
            int64_t measure = 0;
            bool begun = false;
            for (;;) {
                if (!loop_invariants_hold(interpreter, statement)) {
                    bone_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_ERROR);
                    break;
                }
                if (statement->kind == BONE_IR_STATEMENT_WHILE) {
                    bone_interpreter_value_free(&loop.value);
                    loop = evaluate(interpreter, statement->condition);
                    /* What the condition's binding tests bound lives until
                       the body is done. */
                    if (loop.kind != FLOW_VALUE || !loop.value.as.boolean) {
                        cleanup_arm_slice(interpreter, statement->cleanup);
                    }
                    if (loop.kind == FLOW_BREAK) {
                        bone_interpreter_value_free(&loop.value);
                        loop = flow_new(FLOW_VALUE);
                        bone_interpreter_value_unit(&loop.value);
                        break;
                    }
                    if (loop.kind == FLOW_CONTINUE) {
                        bone_interpreter_value_free(&loop.value);
                        loop = flow_new(FLOW_VALUE);
                        bone_interpreter_value_unit(&loop.value);
                        continue;
                    }
                    if (loop.kind != FLOW_VALUE) break;
                    bool condition = loop.value.as.boolean;
                    bone_interpreter_value_free(&loop.value);
                    if (!condition) {
                        loop = flow_new(FLOW_VALUE);
                        bone_interpreter_value_unit(&loop.value);
                        break;
                    }
                } else {
                    bone_interpreter_value_free(&loop.value);
                }
                if (!loop_measure_decreases(interpreter, statement, &measure, &begun)) {
                    cleanup_arm_slice(interpreter, statement->cleanup);
                    loop = flow_new(FLOW_ERROR);
                    break;
                }
                loop = evaluate(interpreter, statement->expression);
                cleanup_arm_slice(interpreter, statement->cleanup);
                if (loop.kind == FLOW_BREAK) {
                    bone_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_VALUE);
                    bone_interpreter_value_unit(&loop.value);
                    break;
                }
                if (loop.kind == FLOW_CONTINUE || loop.kind == FLOW_VALUE) {
                    bone_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_VALUE);
                    bone_interpreter_value_unit(&loop.value);
                    continue;
                }
                break;
            }
            if (loop.kind != FLOW_VALUE) {
                bone_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return loop;
            }
            bone_interpreter_value_free(&loop.value);
            bone_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            bone_interpreter_value_unit(&last.value);
            continue;
        }
        /* An assignment stores its value itself and yields unit. */
        Flow value = statement->kind == BONE_IR_STATEMENT_ASSIGNMENT
            ? bone_interpreter_assign(interpreter, statement)
            : evaluate(interpreter, statement->expression);
        if (value.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return value;
        }
        if (statement->kind == BONE_IR_STATEMENT_RETURN) {
            bone_interpreter_value_free(&last.value);
            value.kind = FLOW_RETURN;
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return value;
        }
        if (statement->kind == BONE_IR_STATEMENT_LET
            && statement->pattern != BONE_IR_NONE) {
            Flow bound = bind_pattern(interpreter, statement, &value.value);
            bone_interpreter_value_free(&value.value);
            bone_interpreter_value_free(&last.value);
            if (bound.kind != FLOW_VALUE) {
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return bound;
            }
            last = bound;
        } else if (statement->kind == BONE_IR_STATEMENT_LET) {
            if (!bind_local(interpreter, interpreter->frame, statement->local,
                &value.value, statement->span)) {
                bone_interpreter_value_free(&value.value);
                bone_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            bone_interpreter_value_free(&value.value);
            bone_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            bone_interpreter_value_unit(&last.value);
        } else {
            bone_interpreter_value_free(&last.value);
            last = value;
        }
    }
    cleanup_slice(interpreter, expression->as.block.cleanup);
    return last;
}

/* A block, `if`, `match` or `try` in statement position has type () and
   drops the value of the branch that ran (bone_ir_drops_value). */
static Flow dropped(const BoneIr *ir, const BoneIrExpression *construct, Flow flow) {
    if (flow.kind == FLOW_VALUE && ir->types[construct->type].kind == BONE_IR_TYPE_UNIT
        && flow.value.kind != BONE_INTERPRETER_VALUE_UNIT) {
        bone_interpreter_value_free(&flow.value);
        bone_interpreter_value_unit(&flow.value);
    }
    return flow;
}

static Flow evaluate_expression(Interpreter *interpreter, BoneIrExpressionId expression_id) {
    const BoneIr *ir = interpreter->request->ir;
    const BoneIrExpression *expression = &ir->expressions[expression_id];
    if (!consume(interpreter, &interpreter->result->used.steps,
        interpreter->request->limits.steps, BONE_INTERPRETER_STEP_LIMIT,
        expression->span, "step")) return flow_new(FLOW_ERROR);
    if (interpreter->request->stack_bytes != 0) {
        uintptr_t position = stack_position();
        uintptr_t used = position < interpreter->stack_base
            ? interpreter->stack_base - position : position - interpreter->stack_base;
        if (used > interpreter->request->stack_bytes) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_CALL_DEPTH_LIMIT, expression->span,
                "call stack budget exceeded");
            return flow_new(FLOW_ERROR);
        }
    }
    Flow output = flow_new(FLOW_VALUE);
    switch (expression->kind) {
        case BONE_IR_EXPR_INTEGER:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            bone_interpreter_value_int64(&output.value, expression->as.integer);
            return output;
        case BONE_IR_EXPR_BOOL:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            bone_interpreter_value_bool(&output.value, expression->as.boolean);
            return output;
        case BONE_IR_EXPR_STRING:
            if (expression->as.string.length > interpreter->request->limits.text_bytes
                    - interpreter->result->used.text_bytes) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_TEXT_LIMIT, expression->span,
                    "text byte limit exceeded");
                return flow_new(FLOW_ERROR);
            }
            if (!new_value(interpreter, expression->span)
                || !bone_interpreter_value_text(&output.value, expression->as.string.bytes,
                    expression->as.string.length)) return flow_new(FLOW_ERROR);
            interpreter->result->used.text_bytes += expression->as.string.length;
            if (!bone_interpreter_within_memory(interpreter)) {
                bone_interpreter_value_free(&output.value);
                return flow_new(FLOW_ERROR);
            }
            return output;
        case BONE_IR_EXPR_UNIT:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            bone_interpreter_value_unit(&output.value);
            return output;
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = &ir->places[expression->as.place];
            if (bone_interpreter_place_indexed(ir, place)) {
                return bone_interpreter_read_indexed(interpreter, expression, place);
            }
            size_t projection_steps = place->projections.count;
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                --projection_steps;
            }
            for (size_t index = 0; index < projection_steps; ++index) {
                BoneSpan step_span = index + 1 < place->projections.count
                    ? ir->projections[place->projections.offset
                        + place->projections.count - index - 2].span
                    : place->root_span;
                if (!consume(interpreter, &interpreter->result->used.steps,
                    interpreter->request->limits.steps, BONE_INTERPRETER_STEP_LIMIT,
                    step_span, "step")) return flow_new(FLOW_ERROR);
            }
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
                output = evaluate(interpreter, place->temporary);
                if (output.kind != FLOW_VALUE) return output;
                for (size_t index = 0; index < place->projections.count; ++index) {
                    const BoneIrProjection *projection
                        = &ir->projections[place->projections.offset + index];
                    /* The part is shared with whatever else holds the
                       value, which is then released. */
                    BoneInterpreterValue selected;
                    bool shared = bone_interpreter_value_clone(&selected,
                        place_field(interpreter, &output.value, projection));
                    bone_interpreter_value_free(&output.value);
                    if (!shared) {
                        bone_interpreter_fail(interpreter,
                            BONE_INTERPRETER_INTERNAL_INVARIANT, projection->span,
                            "runtime value allocation failed");
                        return flow_new(FLOW_ERROR);
                    }
                    output.value = selected;
                }
                return output;
            } else {
                Frame *owner = NULL;
                bool move = expression->local_use == BONE_IR_LOCAL_USE_MOVE;
                BoneInterpreterValue *value = lookup_local(interpreter, place->local, &owner);
                if (move && place->projections.count != 0) {
                    value = local_place_slot(interpreter, place, &owner);
                    if (value == NULL) return flow_new(FLOW_ERROR);
                }
                for (size_t index = 0; !move && index < place->projections.count; ++index) {
                    value = place_field(interpreter, value,
                        &ir->projections[place->projections.offset + index]);
                }
                if (move) {
                    output.value = *value;
                    bone_interpreter_value_init(value);
                    if (place->projections.count == 0) owner->bound[place->local] = false;
                } else if (!clone_runtime(interpreter, place->root_span, &output.value,
                        value)) {
                    return flow_new(FLOW_ERROR);
                }
                return output;
            }
        }
        case BONE_IR_EXPR_LAMBDA:
            return create_lambda(interpreter, expression);
        case BONE_IR_EXPR_DEFINITION: {
            BoneIrCallableId callable = ir->definitions[expression->as.definition].callable;
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            output.value.kind = BONE_INTERPRETER_VALUE_FUNCTION;
            output.value.as.callable.callable = callable;
            return output;
        }
        case BONE_IR_EXPR_BOUND_OPERATION: {
            Flow receiver = evaluate(interpreter, expression->as.operation.receiver);
            if (receiver.kind != FLOW_VALUE) return receiver;
            if (!new_value(interpreter, expression->span)) {
                bone_interpreter_value_free(&receiver.value);
                return flow_new(FLOW_ERROR);
            }
            output.value.kind = BONE_INTERPRETER_VALUE_BOUND_OPERATION;
            output.value.as.callable.callable = expression->as.operation.callable;
            output.value.as.callable.receiver = bone_interpreter_parts_new(1);
            if (output.value.as.callable.receiver == NULL) {
                bone_interpreter_value_free(&receiver.value);
                return flow_new(FLOW_ERROR);
            }
            *output.value.as.callable.receiver = receiver.value;
            return output;
        }
        case BONE_IR_EXPR_UNARY: {
            Flow operand = evaluate(interpreter, expression->as.unary.operand);
            if (operand.kind != FLOW_VALUE) return operand;
            if (!new_value(interpreter, expression->span)) {
                bone_interpreter_value_free(&operand.value);
                return flow_new(FLOW_ERROR);
            }
            if (expression->as.unary.operator_kind == BONE_TOKEN_BANG) {
                bone_interpreter_value_bool(&output.value, !operand.value.as.boolean);
            } else if (operand.value.as.integer == INT64_MIN) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTEGER_OVERFLOW,
                    expression->span, overflow_message);
                output.kind = FLOW_ERROR;
            } else {
                bone_interpreter_value_int64(&output.value, -operand.value.as.integer);
            }
            bone_interpreter_value_free(&operand.value);
            return output;
        }
        case BONE_IR_EXPR_BINARY: return evaluate_binary(interpreter, expression);
        case BONE_IR_EXPR_CALL: return evaluate_call(interpreter, expression);
        case BONE_IR_EXPR_RECORD: {
            if (expression->as.record.base != BONE_IR_NONE) {
                return evaluate_record_update(interpreter, expression);
            }
            size_t count = expression->as.record.fields.count;
            BoneInterpreterValue *fields = count == 0 ? NULL : bone_interpreter_parts_new(count);
            if (count != 0 && fields == NULL) return flow_new(FLOW_ERROR);
            output.value.kind = BONE_INTERPRETER_VALUE_RECORD;
            output.value.as.aggregate.definition = expression->as.record.definition;
            output.value.as.aggregate.variant = BONE_IR_NONE;
            output.value.as.aggregate.fields = fields;
            output.value.as.aggregate.field_count = count;
            for (size_t index = 0; index < count; ++index) {
                Flow field = evaluate(interpreter, ir->operands[
                    expression->as.record.fields.offset + index
                ].value);
                if (field.kind != FLOW_VALUE) {
                    bone_interpreter_value_free(&output.value);
                    return field;
                }
                fields[index] = field.value;
            }
            if (!new_value(interpreter, expression->span)) {
                bone_interpreter_value_free(&output.value);
                return flow_new(FLOW_ERROR);
            }
            if (ir->definitions[expression->as.record.definition].kind
                == BONE_IR_DEFINITION_CAPABILITY) {
                /* A capability built on no source holds no authority root. */
                BoneInterpreterValue record = output.value;
                bone_interpreter_value_init(&output.value);
                output.value.kind = BONE_INTERPRETER_VALUE_CAPABILITY;
                output.value.as.capability.definition = expression->as.record.definition;
                if (count == 0) return output;
                output.value.as.capability.root = fields[0].as.capability.root;
                output.value.as.capability.source = bone_interpreter_parts_new(1);
                if (output.value.as.capability.source == NULL) {
                    bone_interpreter_value_free(&record);
                    return flow_new(FLOW_ERROR);
                }
                *output.value.as.capability.source = fields[0];
                bone_interpreter_value_init(&fields[0]);
                bone_interpreter_value_free(&record);
            }
            return output;
        }
        case BONE_IR_EXPR_TUPLE: {
            size_t count = expression->as.tuple.operands.count;
            BoneInterpreterValue *elements = bone_interpreter_parts_new(count);
            if (elements == NULL) return flow_new(FLOW_ERROR);
            output.value.kind = BONE_INTERPRETER_VALUE_TUPLE;
            output.value.as.aggregate.definition = BONE_IR_NONE;
            output.value.as.aggregate.variant = BONE_IR_NONE;
            output.value.as.aggregate.fields = elements;
            output.value.as.aggregate.field_count = count;
            for (size_t index = 0; index < count; ++index) {
                Flow element = evaluate(interpreter, ir->operands[
                    expression->as.tuple.operands.offset + index].value);
                if (element.kind != FLOW_VALUE) {
                    bone_interpreter_value_free(&output.value);
                    return element;
                }
                elements[index] = element.value;
            }
            if (!new_value(interpreter, expression->span)) {
                bone_interpreter_value_free(&output.value);
                return flow_new(FLOW_ERROR);
            }
            return output;
        }
        case BONE_IR_EXPR_VARIANT:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            output.value.kind = BONE_INTERPRETER_VALUE_ENUM;
            output.value.as.aggregate.definition
                = ir->variants[expression->as.variant.variant].owner;
            output.value.as.aggregate.variant = expression->as.variant.variant;
            return output;
        case BONE_IR_EXPR_IF: {
            /* What the condition's binding tests bound lives until the
               then-branch is done. */
            Flow condition = evaluate(interpreter, expression->as.if_expr.condition);
            if (condition.kind != FLOW_VALUE) {
                cleanup_arm_slice(interpreter, expression->as.if_expr.cleanup);
                return condition;
            }
            bool choice = condition.value.as.boolean;
            bone_interpreter_value_free(&condition.value);
            if (!choice) {
                cleanup_arm_slice(interpreter, expression->as.if_expr.cleanup);
                return dropped(ir, expression,
                    evaluate(interpreter, expression->as.if_expr.else_branch));
            }
            Flow value = evaluate(interpreter, expression->as.if_expr.then_branch);
            cleanup_arm_slice(interpreter, expression->as.if_expr.cleanup);
            return dropped(ir, expression, value);
        }
        case BONE_IR_EXPR_MATCH: {
            Flow scrutinee = evaluate(interpreter, expression->as.match_expr.scrutinee);
            if (scrutinee.kind != FLOW_VALUE) return scrutinee;
            bool selected = false;
            Flow value = evaluate_arms(interpreter, expression->as.match_expr.arms,
                &scrutinee.value, BONE_IR_NONE, BONE_IR_NONE, false, &selected);
            if (selected) return dropped(ir, expression, value);
            bone_interpreter_value_free(&scrutinee.value);
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_NO_MATCH, expression->span,
                "match has no runtime arm");
            return flow_new(FLOW_ERROR);
        }
        case BONE_IR_EXPR_TRY: {
            /* A call that does not fail is the value of the `try`, unless
               an arm takes its result: then that arm produces the value. A
               failure of the call itself, not of evaluating its operands,
               goes to the first arm for its error type that matches it, and
               propagates when there is none. */
            interpreter->tried_call = &ir->expressions[expression->as.try_expr.call];
            Flow call = evaluate(interpreter, expression->as.try_expr.call);
            interpreter->tried_call = NULL;
            BoneIrArmId success = expression->as.try_expr.success;
            bool selected = false;
            if (call.kind == FLOW_VALUE && success != BONE_IR_NONE) {
                return dropped(ir, expression, evaluate_arms(interpreter,
                    expression->as.try_expr.arms, &call.value, BONE_IR_NONE, success, true,
                    &selected));
            }
            if (call.kind != FLOW_FAIL || expression->as.try_expr.arms.count == 0
                || call.failed_call != &ir->expressions[expression->as.try_expr.call]) {
                return dropped(ir, expression, call);
            }
            Flow value = evaluate_arms(interpreter, expression->as.try_expr.arms,
                &call.value, call.error_type, success, false, &selected);
            return selected ? dropped(ir, expression, value) : call;
        }
        case BONE_IR_EXPR_BLOCK:
            return dropped(ir, expression, evaluate_block(interpreter, expression));
        case BONE_IR_EXPR_RESULT:
            if (!clone_runtime(interpreter, expression->span, &output.value,
                    interpreter->frame->contract_result)) return flow_new(FLOW_ERROR);
            return output;
        case BONE_IR_EXPR_SNAPSHOT_READ:
            if (!clone_runtime(interpreter, expression->span, &output.value,
                    &interpreter->frame->contract_snapshots[expression->as.snapshot])) {
                return flow_new(FLOW_ERROR);
            }
            return output;
        case BONE_IR_EXPR_REFINEMENT_SELF:
            if (!clone_runtime(interpreter, expression->span, &output.value,
                    interpreter->frame->contract_self)) return flow_new(FLOW_ERROR);
            return output;
        case BONE_IR_EXPR_COLLECTION:
            return bone_interpreter_collection(interpreter, expression);
        case BONE_IR_EXPR_ITERATION:
            return bone_interpreter_iteration(interpreter, expression);
        case BONE_IR_EXPR_COMPILE_TIME_HEAD:
            break;
    }
    /* A compile-time head names a type or a module; it is never evaluated. */
    return flow_new(FLOW_ERROR);
}

/*
 * The text of an error value, as shown when a failure reaches the entry
 * point: an integer in decimal, `true`/`false`, `()`, text in double quotes
 * with `\"`, `\\`, `\n`, `\r` and `\t` escaped, a tuple as `(a, b)`, a record
 * as `Name { field = value, ... }`, an enum value as `Name.variant` or
 * `Name.variant(a, b)`, and a distinct or refined value as `Name(value)`.
 * Type arguments are not shown.
 */
typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
    bool failed;
} Rendering;

static void render_bytes(Rendering *out, const char *bytes, size_t count) {
    if (out->failed) return;
    if (count >= out->capacity - out->length) {
        size_t capacity = out->capacity == 0 ? 64 : out->capacity;
        while (count >= capacity - out->length) {
            if (capacity > SIZE_MAX / 2) {
                out->failed = true;
                return;
            }
            capacity *= 2;
        }
        char *grown = realloc(out->bytes, capacity);
        if (grown == NULL) {
            out->failed = true;
            return;
        }
        out->bytes = grown;
        out->capacity = capacity;
    }
    memcpy(out->bytes + out->length, bytes, count);
    out->length += count;
    out->bytes[out->length] = '\0';
}

static void render_text(Rendering *out, const char *text) {
    render_bytes(out, text, strlen(text));
}

/* What is left to render: a value, or a piece of punctuation or a name. */
typedef struct {
    const BoneInterpreterValue *value;
    const char *text;
} RenderItem;

static void render_later(Rendering *out, BoneValueWalk *walk,
    const BoneInterpreterValue *value, const char *text) {
    RenderItem item = {value, text};
    if (!bone_value_walk_push(walk, &item)) out->failed = true;
}

/* Pushes the items of a sequence last to first, so they come out in order,
   each but the first after `separator`; with a `between`, an item is a pair. */
static void render_items_later(Rendering *out, BoneValueWalk *walk,
    const BoneInterpreterValue *values, size_t count, size_t stride,
    const char *between, const char *separator) {
    for (size_t index = count; index-- > 0;) {
        if (between != NULL) {
            render_later(out, walk, &values[stride * index + 1], NULL);
            render_later(out, walk, NULL, between);
        }
        render_later(out, walk, &values[stride * index], NULL);
        if (index != 0) render_later(out, walk, NULL, separator);
    }
}

/* Renders one value; what it holds is pushed to be rendered after it. */
static void render_node(const BoneIr *ir, const BoneInterpreterValue *value,
    Rendering *out, BoneValueWalk *walk) {
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_INT64: {
            char digits[32];
            snprintf(digits, sizeof(digits), "%lld", (long long)value->as.integer);
            render_text(out, digits);
            return;
        }
        case BONE_INTERPRETER_VALUE_BOOL:
            render_text(out, value->as.boolean ? "true" : "false");
            return;
        case BONE_INTERPRETER_VALUE_UNIT:
            render_text(out, "()");
            return;
        case BONE_INTERPRETER_VALUE_TEXT:
            render_text(out, "\"");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte = value->as.text.bytes[index];
                const char *escape = byte == '"' ? "\\\"" : byte == '\\' ? "\\\\"
                    : byte == '\n' ? "\\n" : byte == '\r' ? "\\r"
                    : byte == '\t' ? "\\t" : NULL;
                if (escape != NULL) {
                    render_text(out, escape);
                } else if ((unsigned char)byte < 32 || byte == 127) {
                    /* Another control character, as the escape that reads
                       back as it: "\u{1B}". */
                    char code[8];
                    (void)snprintf(code, sizeof(code), "\\u{%X}", (unsigned int)byte);
                    render_text(out, code);
                } else {
                    render_bytes(out, &byte, 1);
                }
            }
            render_text(out, "\"");
            return;
        case BONE_INTERPRETER_VALUE_BYTES:
            render_text(out, "[");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte[8];
                (void)snprintf(byte, sizeof(byte), "%s0x%02x", index == 0 ? "" : ", ",
                    (unsigned int)(unsigned char)value->as.text.bytes[index]);
                render_text(out, byte);
            }
            render_text(out, "]");
            return;
        case BONE_INTERPRETER_VALUE_TUPLE:
            render_text(out, "(");
            render_later(out, walk, NULL, ")");
            render_items_later(out, walk, value->as.aggregate.fields,
                value->as.aggregate.field_count, 1, NULL, ", ");
            return;
        case BONE_INTERPRETER_VALUE_RECORD: {
            if (value->as.aggregate.definition >= ir->definition_count) return;
            const BoneIrDefinition *definition
                = &ir->definitions[value->as.aggregate.definition];
            bool empty = value->as.aggregate.field_count == 0;
            size_t count = value->as.aggregate.field_count < definition->fields.count
                ? value->as.aggregate.field_count : definition->fields.count;
            render_text(out, definition->name);
            render_text(out, empty ? " {" : " { ");
            render_later(out, walk, NULL, empty ? "}" : " }");
            for (size_t index = count; index-- > 0;) {
                render_later(out, walk, &value->as.aggregate.fields[index], NULL);
                render_later(out, walk, NULL, " = ");
                render_later(out, walk, NULL,
                    ir->fields[definition->fields.offset + index].name);
                if (index != 0) render_later(out, walk, NULL, ", ");
            }
            return;
        }
        case BONE_INTERPRETER_VALUE_ENUM:
            if (value->as.aggregate.definition >= ir->definition_count
                || value->as.aggregate.variant >= ir->variant_count) return;
            render_text(out, ir->definitions[value->as.aggregate.definition].name);
            render_text(out, ".");
            render_text(out, ir->variants[value->as.aggregate.variant].name);
            if (value->as.aggregate.field_count == 0) return;
            render_text(out, "(");
            render_later(out, walk, NULL, ")");
            render_items_later(out, walk, value->as.aggregate.fields,
                value->as.aggregate.field_count, 1, NULL, ", ");
            return;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.definition >= ir->definition_count) return;
            render_text(out, ir->definitions[value->as.distinct.definition].name);
            render_text(out, "(");
            render_later(out, walk, NULL, ")");
            if (value->as.distinct.value != NULL) {
                render_later(out, walk, value->as.distinct.value, NULL);
            }
            return;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            /* As written in source: `[a, b]`, `[k: v]`, `[]` and `[:]`. */
            bool map = value->kind == BONE_INTERPRETER_VALUE_MAP;
            const BoneInterpreterCollection *collection = value->as.collection;
            render_text(out, "[");
            if (map && collection->count == 0) render_text(out, ":");
            render_later(out, walk, NULL, "]");
            render_items_later(out, walk, collection->items, collection->count,
                map ? 2 : 1, map ? ": " : NULL, ", ");
            return;
        }
        default:
            return;
    }
}

/* Renders a value of any depth without recursing. */
static void render_error(const BoneIr *ir, const BoneInterpreterValue *value,
    Rendering *out) {
    BoneValueWalk walk = {.size = sizeof(RenderItem)};
    RenderItem item = {value, NULL};
    do {
        if (item.text != NULL) render_text(out, item.text);
        else if (item.value != NULL) render_node(ir, item.value, out, &walk);
    } while (!out->failed && bone_value_walk_pop(&walk, &item));
    bone_value_walk_free(&walk);
}

char *bone_interpreter_value_render(const BoneIr *ir, const BoneInterpreterValue *value,
    size_t *length) {
    Rendering out = {0};
    render_bytes(&out, "", 0);
    if (ir != NULL) render_error(ir, value, &out);
    if (out.failed) {
        free(out.bytes);
        return NULL;
    }
    if (length != NULL) *length = out.length;
    return out.bytes;
}

/* What interpreter_data.c uses of the evaluator. */

Flow bone_interpreter_evaluate(Interpreter *interpreter, BoneIrExpressionId expression) {
    return evaluate(interpreter, expression);
}

Flow bone_interpreter_flow(FlowKind kind) {
    return flow_new(kind);
}

bool bone_interpreter_clone(Interpreter *interpreter, BoneSpan span,
    BoneInterpreterValue *destination, const BoneInterpreterValue *source) {
    return clone_runtime(interpreter, span, destination, source);
}

BoneInterpreterValue *bone_interpreter_local(Interpreter *interpreter, BoneIrLocalId local) {
    return lookup_local(interpreter, local, NULL);
}

BoneInterpreterValue *bone_interpreter_place_part(Interpreter *interpreter,
    BoneInterpreterValue *base, const BoneIrProjection *projection) {
    return place_field(interpreter, base, projection);
}

bool bone_interpreter_update_place(Interpreter *interpreter, const BoneIrPlace *place,
    BoneInterpreterValue *value) {
    return update_place(interpreter, place, value);
}

bool bone_interpreter_charge_place(Interpreter *interpreter, const BoneIrPlace *place,
    BoneSpan span) {
    return charge_place_update(interpreter, place, span);
}

bool bone_interpreter_compound_integer(Interpreter *interpreter, BoneTokenKind operator_kind,
    int64_t left, int64_t right, BoneSpan span, int64_t *result) {
    return compound_integer(interpreter, operator_kind, left, right, span, result);
}

int bone_interpreter_match(Interpreter *interpreter, BoneIrPatternId pattern,
    const BoneInterpreterValue *value, const BoneInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity) {
    return match_pattern(interpreter, pattern, value, leaves, leaf_count, leaf_capacity, 0);
}

bool bone_interpreter_bind(Interpreter *interpreter, BoneIrLocalId local,
    const BoneInterpreterValue *value, BoneSpan span) {
    return bind_local(interpreter, interpreter->frame, local, value, span);
}

void bone_interpreter_unbind(Interpreter *interpreter, BoneIrSlice cleanup) {
    cleanup_arm_slice(interpreter, cleanup);
}

static BoneInterpreterLimits default_limits(void) {
    return (BoneInterpreterLimits){
        .steps = 100000,
        .call_depth = 128,
        .value_nodes = 100000,
        .text_bytes = 1024 * 1024,
        .host_calls = 10000,
    };
}

/* Runs the request; `entry_point` checks the refined values among its arguments first. */
static bool interpret_run(Interpreter *interpreter, const BoneInterpreterRequest *request,
    BoneInterpreterResult *result, bool entry_point);

static Flow evaluate(Interpreter *interpreter, BoneIrExpressionId expression_id) {
    Flow flow = evaluate_expression(interpreter, expression_id);
    if (interpreter->conjuncts != NULL && interpreter->conjuncts[expression_id]
        && flow.kind == FLOW_VALUE && flow.value.kind == BONE_INTERPRETER_VALUE_BOOL
        && !flow.value.as.boolean
        && interpreter->request->explain->conjunct == BONE_IR_NONE) {
        interpreter->request->explain->conjunct = expression_id;
    }
    return flow;
}

void bone_interpreter_explanation_free(BoneInterpreterExplanation *explanation) {
    if (explanation == NULL) return;
    free(explanation->source);
    free(explanation->left);
    free(explanation->right);
    memset(explanation, 0, sizeof(*explanation));
    explanation->conjunct = BONE_IR_NONE;
}

/* Marks the conjuncts of the final expression `id` (see
   BoneInterpreterExplanation), and the blocks, `&&` and tests that hold them:
   those are false only after a conjunct in them is. */
static void mark_conjuncts(const BoneIr *ir, BoneIrExpressionId id, bool *marks,
    size_t depth) {
    while (id != BONE_IR_NONE && id < ir->expression_count && depth < 4096) {
        marks[id] = true;
        const BoneIrExpression *expression = &ir->expressions[id];
        if (expression->kind == BONE_IR_EXPR_BLOCK) {
            BoneIrSlice statements = expression->as.block.statements;
            if (statements.count == 0) return;
            const BoneIrStatement *last = &ir->statements[
                ir->statement_ids[statements.offset + statements.count - 1]];
            if (last->kind != BONE_IR_STATEMENT_EXPRESSION) return;
            id = last->expression;
        } else if (expression->kind == BONE_IR_EXPR_BINARY
            && expression->as.binary.operator_kind == BONE_TOKEN_AMP_AMP) {
            mark_conjuncts(ir, expression->as.binary.left, marks, depth + 1);
            id = expression->as.binary.right;
        } else if (expression->kind == BONE_IR_EXPR_MATCH && expression->as.match_expr.test
            && expression->as.match_expr.arms.count != 0) {
            id = ir->arms[ir->arm_ids[expression->as.match_expr.arms.offset]].body;
        } else {
            return;
        }
        ++depth;
    }
}

/* Writes where the false conjunct is, and its source on one line. */
static void explain_locate(const BoneIr *ir, BoneInterpreterExplanation *explain) {
    if (explain->conjunct == BONE_IR_NONE) return;
    const BoneIrExpression *conjunct = &ir->expressions[explain->conjunct];
    BoneSpan span = conjunct->span;
    if (conjunct->kind == BONE_IR_EXPR_MATCH && conjunct->as.match_expr.test
        && conjunct->as.match_expr.arms.count != 0) {
        /* A binding test's span takes in the conjuncts after it. */
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[conjunct->as.match_expr.arms.offset]];
        if (arm->pattern != BONE_IR_NONE) span.end = ir->patterns[arm->pattern].span.end;
    }
    bone_interpreter_diagnostic_locate(ir, span, &explain->location);
    if (ir->source_bytes == NULL || span.end > ir->source_length || span.end < span.start) return;
    char *source = malloc(span.end - span.start + 1);
    if (source == NULL) return;
    size_t length = 0;
    for (size_t index = span.start; index < span.end; ++index) {
        char byte = ir->source_bytes[index];
        if (byte == '\n' || byte == '\r') {
            while (length != 0 && (source[length - 1] == ' ' || source[length - 1] == '\t')) {
                --length;
            }
            while (index + 1 < span.end && (ir->source_bytes[index + 1] == ' '
                || ir->source_bytes[index + 1] == '\t' || ir->source_bytes[index + 1] == '\n'
                || ir->source_bytes[index + 1] == '\r')) ++index;
            byte = ' ';
        }
        source[length++] = byte;
    }
    source[length] = '\0';
    explain->source = source;
}

static bool interpret(const BoneInterpreterRequest *request, BoneInterpreterResult *result,
    bool entry_point) {
    if (result == NULL) return false;
    bone_interpreter_result_init(result);
    if (request == NULL || request->ir == NULL) {
        result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
        bone_interpreter_diagnostic_message(&result->diagnostic,
            "interpreter request and owning IR are required");
        return false;
    }
    BoneInterpreterRequest normalized = *request;
    BoneInterpreterLimits zero = {0};
    if (memcmp(&normalized.limits, &zero, sizeof(zero)) == 0) {
        normalized.limits = default_limits();
    }
    Interpreter interpreter = {
        .request = &normalized, .result = result, .stack_base = stack_position(),
    };
    BoneInterpreterExplanation *explain = request->test_entry ? request->explain : NULL;
    if (explain != NULL) {
        memset(explain, 0, sizeof(*explain));
        explain->conjunct = BONE_IR_NONE;
    }
    bool done = interpret_run(&interpreter, request, result, entry_point);
    if (explain != NULL) explain_locate(request->ir, explain);
    free(interpreter.conjuncts);
    free(interpreter.cycle_measures);
    free(interpreter.lambda_marks);
    frame_storage_release_spare(&interpreter);
    return done;
}

static bool interpret_run(Interpreter *interpreter, const BoneInterpreterRequest *request,
    BoneInterpreterResult *result, bool entry_point) {
    BoneIrCallableId callable = request->callable;
    bool selected_definition = callable == BONE_IR_NONE;
    if (callable == BONE_IR_NONE) {
        if (request->definition >= request->ir->definition_count) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
                (BoneSpan){0}, "request selects no valid callable or definition");
            return false;
        }
        callable = request->ir->definitions[request->definition].callable;
    }
    if (callable >= request->ir->callable_count
        || (request->argument_count != 0 && request->arguments == NULL)
        || (request->type_argument_count != 0 && request->type_arguments == NULL)
        || (request->evidence.count != 0 && request->evidence.items == NULL)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
            (BoneSpan){0}, "request argument or callable domain is malformed");
        return false;
    }
    BoneIrCallableKind kind = request->ir->callables[callable].kind;
    if (selected_definition) {
        const BoneIrDefinition *definition
            = &request->ir->definitions[request->definition];
        BoneIrDefinitionKind expected = request->test_entry
            ? BONE_IR_DEFINITION_TEST : BONE_IR_DEFINITION_FUNCTION;
        if (definition->kind != expected
            || request->ir->callables[callable].owner != request->definition) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
                (BoneSpan){0}, "definition does not own the requested entry kind");
            return false;
        }
    }
    if ((!request->test_entry && kind != BONE_IR_CALLABLE_FUNCTION)
        || (request->test_entry && kind != BONE_IR_CALLABLE_TEST)) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
            (BoneSpan){0}, request->test_entry
                ? "test request must select a test callable"
                : "request must select a free-function callable");
        return false;
    }
    const BoneIrCallable *entry = &request->ir->callables[callable];
    if (request->argument_count != entry->parameters.count
        || request->type_argument_count != entry->generic_parameters.count) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST, entry->span,
            "request argument count does not match the callable");
        return false;
    }
    if (!validate_invocation_evidence(interpreter, entry, request->type_arguments,
            request->type_argument_count, request->evidence.items, request->evidence.count,
            entry->span)) return false;
    for (size_t index = 0; index < entry->parameters.count; ++index) {
        BoneIrLocalId local = request->ir->roots[entry->parameters.offset + index];
        if (request->ir->locals[local].access == BONE_ACCESS_EXCLUSIVE
            && request->argument_writebacks == NULL) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST,
                entry->span,
                "top-level exclusive parameters require a mutable argument ABI");
            return false;
        }
    }
    /* The arguments are borrowed: the run holds copies of its own. */
    BoneInterpreterValue *arguments = entry->parameters.count == 0 ? NULL
        : calloc(entry->parameters.count, sizeof(*arguments));
    if (entry->parameters.count != 0 && arguments == NULL) {
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, entry->span,
            "argument allocation failed");
        return false;
    }
    bool imported = true;
    for (size_t index = 0; imported && index < entry->parameters.count; ++index) {
        imported = value_shape_valid(&request->arguments[index]);
        if (!imported) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INVALID_REQUEST, entry->span,
                "call argument does not match its substituted IR type");
        } else {
            imported = import_runtime(interpreter, entry->span, &arguments[index],
                &request->arguments[index]);
        }
    }
    if (!imported || (entry_point
            && !entry_arguments_hold(interpreter, callable, arguments))) {
        free_values(arguments, entry->parameters.count);
        return false;
    }
    if (request->test_entry && request->explain != NULL) {
        interpreter->conjuncts = calloc(request->ir->expression_count, sizeof(bool));
        if (interpreter->conjuncts != NULL) {
            mark_conjuncts(request->ir, request->ir->callables[callable].body,
                interpreter->conjuncts, 0);
        }
    }
    Flow flow = invoke(interpreter, callable, NULL, arguments,
        request->argument_count, request->type_arguments, request->type_argument_count,
        request->evidence.items, request->evidence.count, NULL,
        request->argument_writebacks, request->ir->callables[callable].span);
    free_values(arguments, entry->parameters.count);
    if (flow.kind == FLOW_ERROR) {
        if (result->diagnostic.code == BONE_INTERPRETER_OK) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT,
                request->ir->callables[callable].span,
                "execution failed without a more specific diagnostic");
        }
        return false;
    }
    if (flow.kind == FLOW_FAIL) {
        /* Nothing recovered the failure: the run ends with it. */
        size_t length = 0;
        char *rendered = bone_interpreter_value_render(request->ir, &flow.value, &length);
        bone_interpreter_fail(interpreter, BONE_INTERPRETER_UNHANDLED_FAILURE, flow.fail_span,
            "unhandled failure: %s", rendered == NULL ? no_memory_message : rendered);
        free(rendered);
        result->value = flow.value;
        return false;
    }
    result->value = flow.value;
    return true;
}

bool bone_interpret(
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
) {
    return interpret(request, result, false);
}

bool bone_validated_ir_interpret(
    const BoneValidatedIr *validated,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
) {
    if (validated == NULL || request == NULL) {
        return bone_interpret(NULL, result);
    }
    if (result == NULL) return false;
    if (request->host_operation != NULL || request->host_allows != NULL) {
        bone_interpreter_result_init(result);
        result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
        bone_interpreter_diagnostic_message(&result->diagnostic,
            "validated IR handles do not expose raw IR host callbacks; use a host registry");
        return false;
    }
    BoneInterpreterRequest private_request = *request;
    private_request.ir = &validated->ir;
    return bone_interpret(&private_request, result);
}

bool bone_validated_ir_interpret_function(
    const BoneValidatedIr *validated,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
) {
    if (validated == NULL || request == NULL || result == NULL
        || request->host_operation != NULL || request->host_allows != NULL) return false;
    BoneInterpreterRequest private_request = *request;
    private_request.ir = &validated->ir;
    return bone_interpret(&private_request, result);
}

bool bone_validated_ir_refinement_holds(
    const BoneValidatedIr *validated,
    BoneIrDefinitionId definition,
    const BoneInterpreterValue *value,
    const BoneInterpreterRequest *budget,
    BoneInterpreterResult *result
) {
    if (result == NULL) return false;
    bone_interpreter_result_init(result);
    if (validated == NULL || value == NULL
        || definition >= validated->ir.definition_count
        || validated->ir.definitions[definition].kind != BONE_IR_DEFINITION_REFINED
        || validated->ir.definitions[definition].generic_parameters.count != 0
        || validated->ir.definitions[definition].declared_type
            >= validated->ir.type_count) {
        result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
        return false;
    }
    BoneInterpreterRequest request = {.ir = &validated->ir, .limits = default_limits()};
    if (budget != NULL) {
        request.limits = budget->limits;
        request.stack_bytes = budget->stack_bytes;
    }
    Interpreter interpreter = {
        .request = &request, .result = result, .stack_base = stack_position(),
    };
    const BoneIrDefinition *refined = &validated->ir.definitions[definition];
    Flow failure = flow_new(FLOW_ERROR);
    bool failed = false;
    bool holds = check_refinement(&interpreter, definition, refined->declared_type,
        refined->span, value, false, &failure, &failed, NULL);
    free(interpreter.cycle_measures);
    free(interpreter.lambda_marks);
    frame_storage_release_spare(&interpreter);
    return holds;
}

/*
 * The grant for an operation on a host capability: the root's own, for the
 * capability the entrypoint received (whose handle is its position plus 1),
 * or the one for capabilities of its definition that the host mints.
 */
static const BoneHostGrant *host_registry_grant(
    const BoneHostRegistry *registry,
    const BoneInterpreterCapability *receiver,
    BoneIrCallableId callable
) {
    size_t parameter = SIZE_MAX;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (receiver->root == &registry->roots[index]) {
            parameter = index;
            break;
        }
    }
    if (parameter == SIZE_MAX || receiver->source != NULL || receiver->handle == 0) return NULL;
    if (receiver->handle != (uint64_t)parameter + 1) parameter = BONE_HOST_MINTED;
    for (size_t index = 0; index < registry->grant_count; ++index) {
        if (registry->grants[index].parameter == parameter
            && registry->grants[index].callable == callable) return &registry->grants[index];
    }
    return NULL;
}

typedef struct {
    const BoneHostRegistry *registry;
    BoneInterpreterValue pending_result;
} BoneHostExecution;

static void host_value_view_free(BoneHostValue *value) {
    if (value == NULL) return;
    if (value->kind == BONE_HOST_VALUE_OPTION && value->as.option.value != NULL) {
        host_value_view_free((BoneHostValue *)value->as.option.value);
        free((BoneHostValue *)value->as.option.value);
    }
    if (value->kind == BONE_HOST_VALUE_TUPLE || value->kind == BONE_HOST_VALUE_RECORD
        || value->kind == BONE_HOST_VALUE_LIST || value->kind == BONE_HOST_VALUE_ENUM) {
        BoneHostValue *items = (BoneHostValue *)value->as.aggregate.items;
        for (size_t index = 0; index < value->as.aggregate.count; ++index) {
            host_value_view_free(&items[index]);
        }
        free(items);
    }
    memset(value, 0, sizeof(*value));
}

static bool host_value_view(
    const BoneIr *ir,
    const BoneInterpreterValue *source,
    BoneHostValue *output,
    size_t depth
);

/* Views of count values as the items of an aggregate view. */
static bool host_value_view_items(const BoneIr *ir, const BoneInterpreterValue *values,
    size_t count, BoneHostValue *output, size_t depth) {
    BoneHostValue *items = count == 0 ? NULL : calloc(count, sizeof(*items));
    if (count != 0 && items == NULL) return false;
    output->as.aggregate.items = items;
    for (size_t index = 0; index < count; ++index) {
        output->as.aggregate.count = index + 1;
        if (!host_value_view(ir, &values[index], &items[index], depth + 1)) return false;
    }
    return true;
}

/* A host sees the prelude's Option<T> as BONE_HOST_VALUE_OPTION. On failure
   output holds what was made so far, for host_value_view_free. */
static bool host_value_view(
    const BoneIr *ir,
    const BoneInterpreterValue *source,
    BoneHostValue *output,
    size_t depth
) {
    if (source == NULL || output == NULL || depth >= 256) return false;
    memset(output, 0, sizeof(*output));
    switch (source->kind) {
        case BONE_INTERPRETER_VALUE_INT64:
            output->kind = BONE_HOST_VALUE_INT64;
            output->as.integer = source->as.integer;
            return true;
        case BONE_INTERPRETER_VALUE_BOOL:
            output->kind = BONE_HOST_VALUE_BOOL;
            output->as.boolean = source->as.boolean;
            return true;
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            output->kind = source->kind == BONE_INTERPRETER_VALUE_TEXT
                ? BONE_HOST_VALUE_TEXT : BONE_HOST_VALUE_BYTES;
            output->as.text.bytes = source->as.text.bytes;
            output->as.text.length = source->as.text.length;
            return true;
        case BONE_INTERPRETER_VALUE_UNIT:
            output->kind = BONE_HOST_VALUE_UNIT;
            return true;
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
            output->kind = source->kind == BONE_INTERPRETER_VALUE_TUPLE
                ? BONE_HOST_VALUE_TUPLE : BONE_HOST_VALUE_RECORD;
            return host_value_view_items(ir, source->as.aggregate.fields,
                source->as.aggregate.field_count, output, depth);
        case BONE_INTERPRETER_VALUE_LIST:
            output->kind = BONE_HOST_VALUE_LIST;
            return host_value_view_items(ir, source->as.collection->items,
                source->as.collection->count, output, depth);
        case BONE_INTERPRETER_VALUE_ENUM: {
            BoneIrOption option;
            if (bone_ir_prelude_option(ir, &option)
                && source->as.aggregate.definition == option.definition) {
                output->kind = BONE_HOST_VALUE_OPTION;
                if (source->as.aggregate.variant == option.none) return true;
                BoneHostValue *payload = calloc(1, sizeof(*payload));
                output->as.option.value = payload;
                return payload != NULL && source->as.aggregate.field_count == 1
                    && host_value_view(ir, &source->as.aggregate.fields[0], payload, depth + 1);
            }
            const BoneIrDefinition *definition
                = &ir->definitions[source->as.aggregate.definition];
            output->kind = BONE_HOST_VALUE_ENUM;
            output->as.aggregate.variant
                = source->as.aggregate.variant - definition->variants.offset;
            return host_value_view_items(ir, source->as.aggregate.fields,
                source->as.aggregate.field_count, output, depth);
        }
        default:
            return false;
    }
}

static bool host_value_result(
    const BoneIr *ir,
    BoneIrTypeId type_id,
    const BoneHostValue *source,
    const BoneInterpreterCapability *receiver,
    BoneInterpreterValue *output,
    size_t depth
);

/* The values of count items of the given types, in fresh parts of output. */
static bool host_value_result_items(const BoneIr *ir, const BoneIrTypeId *types,
    const BoneIrField *fields, size_t count, const BoneHostValue *source,
    BoneInterpreterValue *output, size_t depth) {
    if (source->as.aggregate.count != count
        || (count != 0 && source->as.aggregate.items == NULL)) return false;
    if (count == 0) return true;
    BoneInterpreterValue *parts = bone_interpreter_parts_new(count);
    if (parts == NULL) return false;
    output->as.aggregate.fields = parts;
    output->as.aggregate.field_count = count;
    for (size_t index = 0; index < count; ++index) {
        if (!host_value_result(ir, types != NULL ? types[index] : fields[index].type,
                &source->as.aggregate.items[index], NULL, &parts[index], depth + 1)) {
            return false;
        }
    }
    return true;
}

/*
 * The value of a host result of the given type, built of shared blocks;
 * false when it is not one. On failure output holds what was made so far,
 * which bone_interpreter_value_free releases. A capability is one the host
 * mints from receiver.
 */
static bool host_value_result(
    const BoneIr *ir,
    BoneIrTypeId type_id,
    const BoneHostValue *source,
    const BoneInterpreterCapability *receiver,
    BoneInterpreterValue *output,
    size_t depth
) {
    bone_interpreter_value_init(output);
    if (type_id >= ir->type_count || source == NULL || depth > 256) return false;
    const BoneIrType *type = &ir->types[type_id];
    BoneIrTypeId element = BONE_IR_NONE;
    BoneIrOption option;
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
            return source->kind == BONE_HOST_VALUE_INT64
                && bone_interpreter_value_int64(output, source->as.integer);
        case BONE_IR_TYPE_BOOL:
            return source->kind == BONE_HOST_VALUE_BOOL
                && bone_interpreter_value_bool(output, source->as.boolean);
        case BONE_IR_TYPE_TEXT:
            return source->kind == BONE_HOST_VALUE_TEXT
                && bone_interpreter_value_text(output, source->as.text.bytes,
                    source->as.text.length);
        case BONE_IR_TYPE_UNIT:
            return source->kind == BONE_HOST_VALUE_UNIT && bone_interpreter_value_unit(output);
        case BONE_IR_TYPE_TUPLE:
            if (source->kind != BONE_HOST_VALUE_TUPLE) return false;
            output->kind = BONE_INTERPRETER_VALUE_TUPLE;
            output->as.aggregate.definition = BONE_IR_NONE;
            output->as.aggregate.variant = BONE_IR_NONE;
            return host_value_result_items(ir, ir->type_ids + type->argument_offset, NULL,
                type->argument_count, source, output, depth);
        case BONE_IR_TYPE_NOMINAL:
            break;
        default:
            return false;
    }
    if (bone_ir_type_is_bytes(ir, type_id)) {
        if (source->kind != BONE_HOST_VALUE_BYTES
            || !bone_interpreter_value_text(output, source->as.text.bytes,
                source->as.text.length)) return false;
        output->kind = BONE_INTERPRETER_VALUE_BYTES;
        return true;
    }
    if (bone_ir_type_option_payload(ir, type_id, &element)) {
        if (source->kind != BONE_HOST_VALUE_OPTION || !bone_ir_prelude_option(ir, &option)) {
            return false;
        }
        output->kind = BONE_INTERPRETER_VALUE_ENUM;
        output->as.aggregate.definition = option.definition;
        output->as.aggregate.variant = source->as.option.value == NULL
            ? option.none : option.some;
        if (source->as.option.value == NULL) return true;
        output->as.aggregate.fields = bone_interpreter_parts_new(1);
        if (output->as.aggregate.fields == NULL) return false;
        output->as.aggregate.field_count = 1;
        return host_value_result(ir, element, source->as.option.value, NULL,
            &output->as.aggregate.fields[0], depth + 1);
    }
    if (bone_ir_type_list_element(ir, type_id, &element)) {
        size_t count = source->as.aggregate.count;
        if (source->kind != BONE_HOST_VALUE_LIST
            || (count != 0 && source->as.aggregate.items == NULL)
            || count > SIZE_MAX / sizeof(BoneInterpreterValue)) return false;
        BoneInterpreterCollection *collection = calloc(1, sizeof(*collection));
        BoneInterpreterValue *items = count == 0 ? NULL : calloc(count, sizeof(*items));
        if (collection == NULL || (count != 0 && items == NULL)) {
            free(collection);
            free(items);
            return false;
        }
        *collection = (BoneInterpreterCollection){
            .references = 1, .count = count, .capacity = count, .items = items,
        };
        output->kind = BONE_INTERPRETER_VALUE_LIST;
        output->as.collection = collection;
        for (size_t index = 0; index < count; ++index) {
            if (!host_value_result(ir, element, &source->as.aggregate.items[index], NULL,
                    &items[index], depth + 1)) return false;
        }
        return true;
    }
    if (type->definition >= ir->definition_count || type->argument_count != 0) return false;
    const BoneIrDefinition *definition = &ir->definitions[type->definition];
    if (definition->kind == BONE_IR_DEFINITION_CAPABILITY) {
        if (source->kind != BONE_HOST_VALUE_CAPABILITY || receiver == NULL
            || source->as.capability.handle == 0) return false;
        output->kind = BONE_INTERPRETER_VALUE_CAPABILITY;
        output->as.capability.definition = type->definition;
        output->as.capability.root = receiver->root;
        output->as.capability.handle = source->as.capability.handle;
        return true;
    }
    if (definition->kind == BONE_IR_DEFINITION_RECORD) {
        if (source->kind != BONE_HOST_VALUE_RECORD) return false;
        output->kind = BONE_INTERPRETER_VALUE_RECORD;
        output->as.aggregate.definition = type->definition;
        output->as.aggregate.variant = BONE_IR_NONE;
        return host_value_result_items(ir, NULL, ir->fields + definition->fields.offset,
            definition->fields.count, source, output, depth);
    }
    if (definition->kind == BONE_IR_DEFINITION_ENUM) {
        if (source->kind != BONE_HOST_VALUE_ENUM
            || source->as.aggregate.variant >= definition->variants.count) return false;
        BoneIrVariantId variant = definition->variants.offset + source->as.aggregate.variant;
        output->kind = BONE_INTERPRETER_VALUE_ENUM;
        output->as.aggregate.definition = type->definition;
        output->as.aggregate.variant = variant;
        return host_value_result_items(ir, NULL, ir->fields + ir->variants[variant].fields.offset,
            ir->variants[variant].fields.count, source, output, depth);
    }
    return false;
}

static bool host_registry_allows(
    void *context,
    const BoneIr *ir,
    BoneIrCallableId operation,
    const BoneInterpreterCapability *receiver
) {
    const BoneHostExecution *execution = context;
    const BoneHostRegistry *registry = execution == NULL ? NULL : execution->registry;
    return registry != NULL && ir == &registry->validated->ir
        && host_registry_grant(registry, receiver, operation) != NULL;
}

static bool host_registry_dispatch(
    void *context,
    const BoneIr *ir,
    BoneIrCallableId operation,
    const BoneInterpreterCapability *receiver,
    const BoneInterpreterValue *arguments,
    size_t argument_count,
    BoneInterpreterValue *result,
    BoneInterpreterHostFailure *failure
) {
    BoneHostExecution *execution = context;
    const BoneHostRegistry *registry = execution == NULL ? NULL : execution->registry;
    const BoneHostGrant *grant = registry == NULL || ir != &registry->validated->ir
        ? NULL : host_registry_grant(registry, receiver, operation);
    if (grant == NULL) return false;
    bone_interpreter_value_free(&execution->pending_result);
    BoneHostValue *views = argument_count == 0
        ? NULL : calloc(argument_count, sizeof(*views));
    if (views == NULL && argument_count != 0) return false;
    bool valid = true;
    for (size_t index = 0; valid && index < argument_count; ++index) {
        valid = host_value_view(ir, &arguments[index], &views[index], 0);
    }
    BoneHostValue host_result = {0};
    bool succeeded = valid && grant->callback(
        grant->context, receiver->handle, views, argument_count, &host_result, failure);
    bool converted = false;
    if (succeeded && host_result.kind == BONE_HOST_VALUE_FAILED) {
        const BoneIrCallable *callable = &ir->callables[operation];
        BoneIrTypeId error = host_result.as.failed.index == 0 ? BONE_IR_NONE
            : host_error_type(ir, callable, host_result.as.failed.index);
        failure->error_index = host_result.as.failed.index;
        converted = error != BONE_IR_NONE && host_value_result(ir, error,
            host_result.as.failed.error, NULL, &execution->pending_result, 0);
    } else if (succeeded) {
        converted = host_value_result(ir, ir->callables[operation].result,
            &host_result, receiver, &execution->pending_result, 0);
    }
    for (size_t index = 0; index < argument_count; ++index) {
        host_value_view_free(&views[index]);
    }
    free(views);
    if (!succeeded) return false;
    if (!converted) {
        /* Reported as a result or error that does not match its type. */
        bone_interpreter_value_free(&execution->pending_result);
        *result = (BoneInterpreterValue){.kind = BONE_INTERPRETER_VALUE_INVALID};
        return true;
    }
    *result = execution->pending_result;
    return true;
}

static bool host_invalid_result(BoneInterpreterResult *result, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

/*
 * Every root is bound, and every host operation that performs an effect the
 * entrypoint declares on a root is a host operation and allowed on it.
 */
static bool host_registry_preflight(
    const BoneHostRegistry *registry,
    const BoneIrCallable *entry,
    BoneInterpreterResult *result
) {
    const BoneIr *ir = &registry->validated->ir;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (registry->roots[index].capability != BONE_IR_NONE && !registry->roots[index].bound) {
            return host_invalid_result(result,
                "entrypoint capability parameter %zu has no bound host root", index);
        }
    }
    for (size_t effect_index = 0; effect_index < entry->effects.count; ++effect_index) {
        const BoneIrEffect *effect = &ir->effects[entry->effects.offset + effect_index];
        if (effect->authority_kind == BONE_IR_AUTHORITY_NONE) continue;
        if (effect->authority_kind != BONE_IR_AUTHORITY_LOCAL) {
            return host_invalid_result(result,
                "entrypoint effect authority is not a registered root");
        }
        size_t parameter = SIZE_MAX;
        for (size_t index = 0; index < entry->parameters.count; ++index) {
            if (ir->roots[entry->parameters.offset + index] == effect->authority) {
                parameter = index;
                break;
            }
        }
        if (parameter == SIZE_MAX || registry->roots[parameter].capability == BONE_IR_NONE) {
            return host_invalid_result(result,
                "entrypoint effect refers to undeclared authority");
        }
        const BoneIrDefinition *capability
            = &ir->definitions[registry->roots[parameter].capability];
        BoneInterpreterCapability root = {
            .definition = registry->roots[parameter].capability,
            .root = (void *)&registry->roots[parameter],
            .handle = (uint64_t)parameter + 1,
        };
        bool named = false;
        for (size_t member = 0; member < capability->members.count; ++member) {
            BoneIrCallableId callable
                = ir->members[capability->members.offset + member].callable;
            const BoneIrCallable *operation = &ir->callables[callable];
            bool performs = false;
            for (size_t index = 0; index < operation->effects.count; ++index) {
                performs = performs || strcmp(effect->name,
                    ir->effects[operation->effects.offset + index].name) == 0;
            }
            if (operation->body != BONE_IR_NONE || !performs) continue;
            named = true;
            if (!bone_host_operation_supported_internal(ir, callable)) {
                return host_invalid_result(result,
                    "entrypoint effect '%s' names an unsupported host operation",
                    effect->name);
            }
            if (host_registry_grant(registry, &root, callable) == NULL) {
                return host_invalid_result(result,
                    "entrypoint host operation '%s' is not allowed", operation->name);
            }
        }
        if (!named) {
            return host_invalid_result(result,
                "entrypoint effect '%s' names no host operation", effect->name);
        }
    }
    return true;
}

static bool host_invalid_result(BoneInterpreterResult *result, const char *format, ...) {
    if (result == NULL) return false;
    bone_interpreter_result_init(result);
    result->diagnostic.code = BONE_INTERPRETER_INVALID_REQUEST;
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(&result->diagnostic, format, arguments);
    va_end(arguments);
    return false;
}

bool bone_validated_ir_entrypoint_admit(
    const BoneValidatedIr *validated,
    const BoneHostRegistry *registry,
    BoneInterpreterResult *result
) {
    BoneEntrypointView entrypoint;
    if (validated == NULL || registry == NULL || registry->validated != validated) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!bone_validated_ir_entrypoint(validated, &entrypoint)) {
        return host_invalid_result(result,
                "application declares no entrypoint");
    }
    if (registry->root_count != entrypoint.parameter_count)
        return host_invalid_result(result,
                "entrypoint host registry root count mismatch");
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        BoneEntrypointParameterView parameter;
        if (!bone_validated_ir_entrypoint_parameter_at(validated, index, &parameter)
            || registry->roots == NULL
            || registry->roots[index].capability != (parameter.capability == NULL
                ? BONE_IR_NONE : parameter.capability_definition))
            return host_invalid_result(result,
                "entrypoint host registry root mismatch");
        if (parameter.capability == NULL
            && registry->roots[index].input.kind == BONE_INTERPRETER_VALUE_INVALID)
            return host_invalid_result(result,
                "entrypoint data parameter has no argument");
    }
    if (!host_registry_preflight(registry, &validated->ir.callables[entrypoint.callable],
            result)) {
        return false;
    }
    if (result != NULL) bone_interpreter_result_init(result);
    return true;
}

bool bone_validated_ir_interpret_entrypoint(
    const BoneValidatedIr *validated,
    const BoneHostRegistry *registry,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
) {
    BoneEntrypointView entrypoint;
    if (request == NULL) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!bone_validated_ir_entrypoint_admit(validated, registry, result)) return false;
    (void)bone_validated_ir_entrypoint(validated, &entrypoint);
    const BoneIr *ir = &validated->ir;
    BoneInterpreterValue *arguments = entrypoint.parameter_count == 0
        ? NULL : calloc(entrypoint.parameter_count, sizeof(*arguments));
    if (arguments == NULL && entrypoint.parameter_count != 0) {
        return host_invalid_result(result,
                "entrypoint argument allocation failed");
    }
    bool initialized = true;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        bone_interpreter_value_init(&arguments[index]);
        const BoneHostRoot *root = &registry->roots[index];
        if (root->capability == BONE_IR_NONE
            ? !bone_interpreter_value_clone(&arguments[index], &root->input)
            : !bone_interpreter_value_capability(&arguments[index], root->capability,
                (void *)root, NULL)) {
            initialized = false;
            break;
        }
        /* A root's handle is its position, counted from 1. */
        if (root->capability != BONE_IR_NONE) {
            arguments[index].as.capability.handle = (uint64_t)index + 1;
        }
    }
    if (!initialized) {
        free_values(arguments, entrypoint.parameter_count);
        return host_invalid_result(result,
                "entrypoint argument construction failed");
    }
    BoneInterpreterRequest hosted = {
        .ir = ir,
        .callable = entrypoint.callable,
        .definition = BONE_IR_NONE,
        .arguments = arguments,
        .argument_count = entrypoint.parameter_count,
        .limits = request->limits,
        .stack_bytes = request->stack_bytes,
        .host_operation = host_registry_dispatch,
        .host_allows = host_registry_allows,
        .host_context = NULL,
    };
    BoneHostExecution execution = {.registry = registry};
    bone_interpreter_value_init(&execution.pending_result);
    hosted.host_context = &execution;
    bool executed = interpret(&hosted, result, true);
    bone_interpreter_value_free(&execution.pending_result);
    free_values(arguments, entrypoint.parameter_count);
    return executed;
}
