#include "sol/interpreter.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

#include "validated_ir_internal.h"
#include "host_internal.h"
#include "interpreter_internal.h"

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

static void value_clear(SolInterpreterValue *value) {
    memset(value, 0, sizeof(*value));
}

bool sol_value_walk_push(SolValueWalk *walk, const void *item) {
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

bool sol_value_walk_pop(SolValueWalk *walk, void *item) {
    if (walk->count == 0) return false;
    memcpy(item, walk->items + --walk->count * walk->size, walk->size);
    return true;
}

void sol_value_walk_free(SolValueWalk *walk) {
    free(walk->items);
    walk->items = NULL;
    walk->count = 0;
    walk->capacity = 0;
}

/* The pointers a value is made of, to tell that none is reached twice. */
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

/* Whether one node is well formed and reached for the first time; what it
   holds is pushed to be checked in turn. */
static bool shape_node_valid(const SolInterpreterValue *value, PointerSet *seen,
    SolValueWalk *walk) {
    if (!pointer_set_add(seen, value)
        || (int)value->kind < 0 || value->kind > SOL_INTERPRETER_VALUE_MAP) return false;
    const SolInterpreterValue *child = NULL;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INVALID: return false;
        case SOL_INTERPRETER_VALUE_TEXT:
            return value->as.text.bytes != NULL
                && pointer_set_add(seen, value->as.text.bytes);
        case SOL_INTERPRETER_VALUE_TUPLE:
            if (value->as.aggregate.definition != SOL_IR_NONE
                || value->as.aggregate.variant != SOL_IR_NONE
                || value->as.aggregate.field_count < 2
                || value->as.aggregate.field_count > 16) return false;
            /* fall through */
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            if ((value->as.aggregate.field_count == 0)
                != (value->as.aggregate.fields == NULL)) return false;
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                const SolInterpreterValue *field = &value->as.aggregate.fields[index];
                if (!sol_value_walk_push(walk, &field)) return false;
            }
            return true;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            child = value->as.distinct.value;
            if (child == NULL) return false;
            break;
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            child = value->as.capability.source;
            break;
        case SOL_INTERPRETER_VALUE_FUNCTION:
            return value->as.callable.receiver == NULL;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            child = value->as.callable.receiver;
            if (child == NULL) return false;
            break;
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP:
            /* Shared storage, built and kept well-formed by the interpreter. */
            return value->as.collection != NULL && value->as.collection->references != 0;
        default: return true;
    }
    return child == NULL || sol_value_walk_push(walk, &child);
}

/*
 * Whether a value given from outside the program (an entry argument or a
 * host operation's result) is a tree: well-formed nodes, none reached twice,
 * so that no part is shared or contains itself. The program's own values
 * are trees by construction.
 */
static bool value_shape_valid(const SolInterpreterValue *value) {
    PointerSet seen = {0};
    SolValueWalk walk = {.size = sizeof(value)};
    bool valid = value != NULL;
    while (valid) {
        valid = shape_node_valid(value, &seen, &walk);
        if (!sol_value_walk_pop(&walk, &value)) break;
    }
    sol_value_walk_free(&walk);
    free(seen.slots);
    return valid;
}

void sol_interpreter_value_init(SolInterpreterValue *value) {
    if (value != NULL) value_clear(value);
}

/* A value whose storage is still to be released, and a block to free after it. */
typedef struct {
    SolInterpreterValue *value;
    void *block;
} FreeItem;

/* Frees a block once the values pushed after it are released. When there is
   no room to defer the work, it is done at once. */
static void free_later(SolValueWalk *walk, SolInterpreterValue *value, void *block) {
    FreeItem item = {value, block};
    if (sol_value_walk_push(walk, &item)) return;
    sol_interpreter_value_free(value);
    free(block);
}

/* Frees an array of values once the walk has released each of them. */
static void free_values_later(SolValueWalk *walk, SolInterpreterValue *values,
    size_t count) {
    if (values == NULL) return;
    FreeItem block = {NULL, values};
    if (!sol_value_walk_push(walk, &block)) {
        for (size_t index = 0; index < count; ++index) {
            sol_interpreter_value_free(&values[index]);
        }
        free(values);
        return;
    }
    for (size_t index = 0; index < count; ++index) free_later(walk, &values[index], NULL);
}

/* Releases what a value owns directly and defers the values inside it. */
static void value_release(SolInterpreterValue *value, SolValueWalk *walk) {
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_TEXT:
            free(value->as.text.bytes);
            break;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            free_values_later(walk, value->as.aggregate.fields,
                value->as.aggregate.field_count);
            break;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.value != NULL) {
                free_later(walk, value->as.distinct.value, value->as.distinct.value);
            }
            break;
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            if (value->as.capability.source != NULL) {
                free_later(walk, value->as.capability.source, value->as.capability.source);
            }
            break;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            if (value->as.callable.receiver != NULL) {
                free_later(walk, value->as.callable.receiver, value->as.callable.receiver);
            }
            break;
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            SolInterpreterCollection *collection = value->as.collection;
            if (collection == NULL || collection->references == 0
                || --collection->references != 0) break;
            SolInterpreterValue *items = collection->items;
            size_t count = value->kind == SOL_INTERPRETER_VALUE_MAP
                ? 2 * collection->count : collection->count;
            free(collection);
            free_values_later(walk, items, count);
            break;
        }
        default: break;
    }
    value_clear(value);
}

/* Values are trees of any depth; they are released without recursing. */
void sol_interpreter_value_free(SolInterpreterValue *value) {
    if (value == NULL) return;
    SolValueWalk walk = {.size = sizeof(FreeItem)};
    FreeItem item = {value, NULL};
    do {
        if (item.value != NULL) value_release(item.value, &walk);
        free(item.block);
    } while (sol_value_walk_pop(&walk, &item));
    sol_value_walk_free(&walk);
}

typedef struct {
    SolInterpreterValue *destination;
    const SolInterpreterValue *source;
} ClonePair;

/* Room for one value to be copied into, deferred until the walk reaches it. */
static bool clone_into(SolValueWalk *walk, SolInterpreterValue **destination,
    const SolInterpreterValue *source) {
    *destination = NULL;
    if (source == NULL) return true;
    *destination = calloc(1, sizeof(**destination));
    ClonePair pair = {*destination, source};
    return *destination != NULL && sol_value_walk_push(walk, &pair);
}

/* Copies one node; what it holds is pushed to be copied in turn. On failure
   the destination is still a value that can be freed. */
static bool clone_node(SolValueWalk *walk, SolInterpreterValue *destination,
    const SolInterpreterValue *source) {
    sol_interpreter_value_init(destination);
    switch (source->kind) {
        case SOL_INTERPRETER_VALUE_TEXT:
            return sol_interpreter_value_text(destination, source->as.text.bytes,
                source->as.text.length);
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM: {
            size_t count = source->as.aggregate.field_count;
            SolInterpreterValue *fields = count == 0 ? NULL : calloc(count, sizeof(*fields));
            if (count != 0 && fields == NULL) return false;
            destination->kind = source->kind;
            destination->as.aggregate = source->as.aggregate;
            destination->as.aggregate.fields = fields;
            for (size_t index = 0; index < count; ++index) {
                ClonePair pair = {&fields[index], &source->as.aggregate.fields[index]};
                if (!sol_value_walk_push(walk, &pair)) return false;
            }
            return true;
        }
        case SOL_INTERPRETER_VALUE_DISTINCT:
            destination->kind = source->kind;
            destination->as.distinct.definition = source->as.distinct.definition;
            return clone_into(walk, &destination->as.distinct.value,
                source->as.distinct.value);
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            destination->kind = source->kind;
            destination->as.capability = source->as.capability;
            return clone_into(walk, &destination->as.capability.source,
                source->as.capability.source);
        case SOL_INTERPRETER_VALUE_FUNCTION:
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            destination->kind = source->kind;
            destination->as.callable.callable = source->as.callable.callable;
            return clone_into(walk, &destination->as.callable.receiver,
                source->as.callable.receiver);
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP:
            /* A list or map is shared, not copied; see SolInterpreterCollection. */
            if (source->as.collection->references == SIZE_MAX) return false;
            *destination = *source;
            ++destination->as.collection->references;
            return true;
        default:
            *destination = *source;
            return true;
    }
}

bool sol_interpreter_value_clone(SolInterpreterValue *destination,
    const SolInterpreterValue *source) {
    if (destination == NULL || source == NULL || destination == source) return false;
    SolValueWalk walk = {.size = sizeof(ClonePair)};
    ClonePair pair = {destination, source};
    bool copied = true;
    do {
        copied = clone_node(&walk, pair.destination, pair.source);
    } while (copied && sol_value_walk_pop(&walk, &pair));
    if (!copied) {
        /* What was not reached yet is still zeroed, and frees as nothing. */
        sol_interpreter_value_free(destination);
    }
    sol_value_walk_free(&walk);
    return copied;
}

bool sol_interpreter_value_int64(SolInterpreterValue *value, int64_t integer) {
    if (value == NULL) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_INT64;
    value->as.integer = integer;
    return true;
}

bool sol_interpreter_value_bool(SolInterpreterValue *value, bool boolean) {
    if (value == NULL) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_BOOL;
    value->as.boolean = boolean;
    return true;
}

bool sol_interpreter_value_text(SolInterpreterValue *value,
    const char *bytes, size_t length) {
    if (value == NULL || (length != 0 && bytes == NULL) || length == SIZE_MAX) return false;
    char *copy = malloc(length + 1);
    if (copy == NULL) return false;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_TEXT;
    value->as.text.bytes = copy;
    value->as.text.length = length;
    return true;
}

bool sol_interpreter_value_unit(SolInterpreterValue *value) {
    if (value == NULL) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_UNIT;
    return true;
}

bool sol_interpreter_value_option(SolInterpreterValue *value, const SolIr *ir,
    const SolInterpreterValue *payload) {
    SolIrOption option;
    if (value == NULL || !sol_ir_prelude_option(ir, &option)) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_ENUM;
    value->as.aggregate.definition = option.definition;
    value->as.aggregate.variant = payload == NULL ? option.none : option.some;
    if (payload == NULL) return true;
    value->as.aggregate.fields = calloc(1, sizeof(*value->as.aggregate.fields));
    if (value->as.aggregate.fields == NULL) {
        sol_interpreter_value_init(value);
        return false;
    }
    value->as.aggregate.field_count = 1;
    if (!sol_interpreter_value_clone(&value->as.aggregate.fields[0], payload)) {
        sol_interpreter_value_free(value);
        return false;
    }
    return true;
}

bool sol_interpreter_value_capability(SolInterpreterValue *value,
    SolIrDefinitionId definition, void *root,
    const SolInterpreterValue *private_source) {
    if (value == NULL || root == NULL) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_CAPABILITY;
    value->as.capability.definition = definition;
    value->as.capability.root = root;
    if (private_source == NULL) return true;
    value->as.capability.source = malloc(sizeof(*value->as.capability.source));
    if (value->as.capability.source == NULL
        || !sol_interpreter_value_clone(value->as.capability.source, private_source)) {
        free(value->as.capability.source);
        value->as.capability.source = NULL;
        sol_interpreter_value_free(value);
        return false;
    }
    return true;
}

/* The messages a diagnostic holds without owning them. */
static const char no_message[] = "";
static const char no_memory_message[] = "out of memory while recording a failure message";

static void diagnostic_message_release(SolInterpreterDiagnostic *diagnostic) {
    if (diagnostic->message != no_message && diagnostic->message != no_memory_message) {
        free((char *)diagnostic->message);
    }
    diagnostic->message = no_message;
}

static void diagnostic_message_vformat(SolInterpreterDiagnostic *diagnostic,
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

void sol_interpreter_diagnostic_message(SolInterpreterDiagnostic *diagnostic,
    const char *format, ...) {
    if (diagnostic == NULL) return;
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(diagnostic, format, arguments);
    va_end(arguments);
}

void sol_interpreter_result_init(SolInterpreterResult *result) {
    if (result == NULL) return;
    memset(result, 0, sizeof(*result));
    result->diagnostic.message = no_message;
}

void sol_interpreter_result_free(SolInterpreterResult *result) {
    if (result == NULL) return;
    sol_interpreter_value_free(&result->value);
    diagnostic_message_release(&result->diagnostic);
    sol_interpreter_result_init(result);
}

static Flow flow_new(FlowKind kind) {
    Flow flow;
    flow.kind = kind;
    sol_interpreter_value_init(&flow.value);
    flow.error_type = SOL_IR_NONE;
    flow.fail_span = (SolSpan){0};
    flow.failed_call = NULL;
    return flow;
}

void sol_interpreter_diagnostic_locate(const SolIr *ir, SolSpan span,
    SolInterpreterDiagnostic *diagnostic) {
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
    }
    if (file != NULL) {
        (void)snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", file);
    }
}

const char *sol_interpreter_host_failure_message(const SolInterpreterHostFailure *failure,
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

void sol_interpreter_fail(Interpreter *interpreter, SolInterpreterCode code,
    SolSpan span, const char *format, ...) {
    SolInterpreterDiagnostic *output = &interpreter->result->diagnostic;
    if (output->code != SOL_INTERPRETER_OK) return;
    output->code = code;
    output->call_depth = interpreter->depth;
    sol_interpreter_diagnostic_locate(interpreter->request->ir, span, output);
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(output, format, arguments);
    va_end(arguments);
}

static bool consume(Interpreter *interpreter, size_t *used, size_t limit,
    SolInterpreterCode code, SolSpan span, const char *name) {
    if (*used == SIZE_MAX || *used >= limit) {
        sol_interpreter_fail(interpreter, code, span, "%s limit exceeded", name);
        return false;
    }
    ++*used;
    return true;
}

static bool new_value(Interpreter *interpreter, SolSpan span) {
    return consume(interpreter, &interpreter->result->used.value_nodes,
        interpreter->request->limits.value_nodes, SOL_INTERPRETER_VALUE_LIMIT,
        span, "value node");
}

/* The nodes and text bytes of a value; false when they cannot be counted. */
static bool value_metrics(const SolInterpreterValue *value,
    size_t *nodes, size_t *text_bytes) {
    SolValueWalk walk = {.size = sizeof(value)};
    bool counted = true;
    do {
        if (*nodes == SIZE_MAX) {
            counted = false;
            break;
        }
        ++*nodes;
        const SolInterpreterValue *child = NULL;
        switch (value->kind) {
            case SOL_INTERPRETER_VALUE_TEXT:
                counted = value->as.text.length <= SIZE_MAX - *text_bytes;
                if (counted) *text_bytes += value->as.text.length;
                break;
            case SOL_INTERPRETER_VALUE_TUPLE:
            case SOL_INTERPRETER_VALUE_RECORD:
            case SOL_INTERPRETER_VALUE_ENUM:
                for (size_t index = 0; counted
                    && index < value->as.aggregate.field_count; ++index) {
                    const SolInterpreterValue *field = &value->as.aggregate.fields[index];
                    counted = sol_value_walk_push(&walk, &field);
                }
                break;
            case SOL_INTERPRETER_VALUE_DISTINCT: child = value->as.distinct.value; break;
            case SOL_INTERPRETER_VALUE_CAPABILITY: child = value->as.capability.source; break;
            case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
                child = value->as.callable.receiver;
                break;
            default: break;
        }
        if (counted && child != NULL) counted = sol_value_walk_push(&walk, &child);
    } while (counted && sol_value_walk_pop(&walk, &value));
    sol_value_walk_free(&walk);
    return counted;
}

static bool reserve_clone(Interpreter *interpreter, SolSpan span,
    const SolInterpreterValue *value) {
    size_t nodes = 0;
    size_t bytes = 0;
    if (!value_metrics(value, &nodes, &bytes)
        || nodes > interpreter->request->limits.value_nodes
            - interpreter->result->used.value_nodes) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_VALUE_LIMIT, span,
            "value node limit exceeded");
        return false;
    }
    if (bytes > interpreter->request->limits.text_bytes
            - interpreter->result->used.text_bytes) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TEXT_LIMIT, span,
            "text byte limit exceeded");
        return false;
    }
    interpreter->result->used.value_nodes += nodes;
    interpreter->result->used.text_bytes += bytes;
    return true;
}

static bool clone_runtime(Interpreter *interpreter, SolSpan span,
    SolInterpreterValue *destination, const SolInterpreterValue *source) {
    if (!reserve_clone(interpreter, span, source)) return false;
    if (!sol_interpreter_value_clone(destination, source)) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "runtime value allocation failed");
        return false;
    }
    return true;
}

static SolInterpreterValue *lookup_local(Interpreter *interpreter,
    SolIrLocalId local, Frame **owner) {
    for (Frame *frame = interpreter->frame; frame != NULL; frame = frame->parent) {
        if (local < interpreter->request->ir->local_count && frame->bound[local]) {
            if (owner != NULL) *owner = frame;
            return &frame->locals[local];
        }
    }
    return NULL;
}

static bool bind_local(Interpreter *interpreter, Frame *frame,
    SolIrLocalId local, const SolInterpreterValue *value, SolSpan span) {
    if (local >= interpreter->request->ir->local_count || frame->registered[local]) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "invalid or duplicate local binding");
        return false;
    }
    if (!clone_runtime(interpreter, span, &frame->locals[local], value)) return false;
    frame->bound[local] = true;
    frame->registered[local] = true;
    frame->binding_order[frame->binding_count++] = local;
    if (value->kind == SOL_INTERPRETER_VALUE_CAPABILITY) {
        frame->authority_roots[local] = value->as.capability.root;
        frame->authority_known[local] = true;
    }
    return true;
}

static int match_pattern(Interpreter *interpreter, SolIrPatternId id,
    const SolInterpreterValue *value, const SolInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity, size_t depth) {
    const SolIr *ir = interpreter->request->ir;
    if (id >= ir->pattern_count || depth >= 64
        || !consume(interpreter, &interpreter->result->used.steps,
            interpreter->request->limits.steps, SOL_INTERPRETER_STEP_LIMIT,
            id < ir->pattern_count ? ir->patterns[id].span : (SolSpan){0},
            "interpreter step")) return -1;
    const SolIrPattern *pattern = &ir->patterns[id];
    if (pattern->kind == SOL_IR_PATTERN_BOOL) {
        return value->kind == SOL_INTERPRETER_VALUE_BOOL
            && value->as.boolean == pattern->boolean;
    }
    if (pattern->kind == SOL_IR_PATTERN_INTEGER) {
        return value->kind == SOL_INTERPRETER_VALUE_INT64
            && value->as.integer == pattern->integer;
    }
    if (pattern->kind == SOL_IR_PATTERN_TEXT) {
        size_t length = strlen(pattern->text);
        return value->kind == SOL_INTERPRETER_VALUE_TEXT
            && value->as.text.length == length
            && (length == 0
                || memcmp(value->as.text.bytes, pattern->text, length) == 0);
    }
    if (pattern->kind == SOL_IR_PATTERN_BINDING) {
        if (*leaf_count >= leaf_capacity) return -1;
        leaves[(*leaf_count)++] = value;
        return 1;
    }
    if (pattern->kind == SOL_IR_PATTERN_WILDCARD) return 1;
    const SolInterpreterValue *fields = NULL;
    size_t field_count = 0;
    if (pattern->kind == SOL_IR_PATTERN_VARIANT) {
        if (value->kind != SOL_INTERPRETER_VALUE_ENUM
            || value->as.aggregate.variant != pattern->variant) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else if (pattern->kind == SOL_IR_PATTERN_RECORD) {
        if (value->kind != SOL_INTERPRETER_VALUE_RECORD
            || value->as.aggregate.definition != pattern->definition) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else if (pattern->kind == SOL_IR_PATTERN_TUPLE) {
        if (value->kind != SOL_INTERPRETER_VALUE_TUPLE) return 0;
        fields = value->as.aggregate.fields;
        field_count = value->as.aggregate.field_count;
    } else {
        return -1;
    }
    size_t saved_count = *leaf_count;
    for (size_t index = 0; index < pattern->children.count; ++index) {
        const SolIrPatternChild *edge
            = &ir->pattern_children[pattern->children.offset + index];
        size_t ordinal = edge->field != SOL_IR_NONE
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
    SolIrLocalId local) {
    if (local >= interpreter->request->ir->local_count || !frame->bound[local]) return;
    sol_interpreter_value_free(&frame->locals[local]);
    frame->bound[local] = false;
    frame->authority_roots[local] = NULL;
    frame->authority_known[local] = false;
}

static void cleanup_binding(Interpreter *interpreter, Frame *frame,
    SolIrLocalId local) {
    cleanup_local(interpreter, frame, local);
    if (local >= interpreter->request->ir->local_count
        || !frame->registered[local]) return;
    frame->registered[local] = false;
    if (frame->binding_count != 0
        && frame->binding_order[frame->binding_count - 1] == local) {
        --frame->binding_count;
    }
}

static void cleanup_slice(Interpreter *interpreter, SolIrSlice cleanup) {
    while (cleanup.count != 0) {
        --cleanup.count;
        cleanup_binding(interpreter, interpreter->frame,
            interpreter->request->ir->cleanup_locals[
                cleanup.offset + cleanup.count]);
    }
}

static void cleanup_arm_slice(Interpreter *interpreter, SolIrSlice cleanup) {
    for (size_t index = 0; index < cleanup.count; ++index) {
        cleanup_binding(interpreter, interpreter->frame,
            interpreter->request->ir->cleanup_locals[cleanup.offset + index]);
    }
}

static bool update_local(Interpreter *interpreter, SolIrLocalId local,
    SolInterpreterValue *value, SolSpan span) {
    Frame *frame = interpreter->frame;
    if (frame == NULL || local >= interpreter->request->ir->local_count
        || !frame->registered[local]) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "assignment local is unavailable in the current frame");
        return false;
    }
    if (frame->bound[local]) cleanup_local(interpreter, frame, local);
    frame->locals[local] = *value;
    sol_interpreter_value_init(value);
    frame->bound[local] = true;
    frame->authority_roots[local] = NULL;
    frame->authority_known[local] = false;
    if (frame->locals[local].kind == SOL_INTERPRETER_VALUE_CAPABILITY) {
        frame->authority_roots[local] = frame->locals[local].as.capability.root;
        frame->authority_known[local] = true;
    }
    return true;
}

static SolInterpreterValue *place_field(Interpreter *interpreter,
    SolInterpreterValue *base, const SolIrProjection *projection) {
    const SolIr *ir = interpreter->request->ir;
    if (base != NULL && projection->kind == SOL_IR_PROJECTION_VALUE) {
        return base->kind == SOL_INTERPRETER_VALUE_DISTINCT ? base->as.distinct.value : NULL;
    }
    if (base != NULL && projection->kind == SOL_IR_PROJECTION_TUPLE_FIELD) {
        if (base->kind != SOL_INTERPRETER_VALUE_TUPLE
            || projection->ordinal >= base->as.aggregate.field_count) return NULL;
        return &base->as.aggregate.fields[projection->ordinal];
    }
    if (base == NULL || base->kind != SOL_INTERPRETER_VALUE_RECORD
        || base->as.aggregate.definition >= ir->definition_count) return NULL;
    SolIrSlice fields = ir->definitions[base->as.aggregate.definition].fields;
    if (projection->field < fields.offset
        || projection->field - fields.offset >= fields.count) return NULL;
    size_t ordinal = projection->field - fields.offset;
    if (ordinal >= base->as.aggregate.field_count) return NULL;
    return &base->as.aggregate.fields[ordinal];
}

static SolInterpreterValue *local_place_slot(Interpreter *interpreter,
    const SolIrPlace *place, Frame **owner) {
    SolInterpreterValue *slot = lookup_local(interpreter, place->local, owner);
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; slot != NULL && index < place->projections.count; ++index) {
        if (slot->kind == SOL_INTERPRETER_VALUE_INVALID) return NULL;
        slot = place_field(interpreter, slot,
            &ir->projections[place->projections.offset + index]);
    }
    return slot != NULL && slot->kind != SOL_INTERPRETER_VALUE_INVALID ? slot : NULL;
}

static const SolIrPlace *runtime_expression_place(const SolIr *ir,
    SolIrExpressionId expression) {
    if (expression >= ir->expression_count
        || ir->expressions[expression].kind != SOL_IR_EXPR_PLACE
        || ir->expressions[expression].as.place >= ir->place_count) return NULL;
    return &ir->places[ir->expressions[expression].as.place];
}

static bool update_place(Interpreter *interpreter, const SolIrPlace *place,
    SolInterpreterValue *value, SolSpan span) {
    if (place->projections.count == 0) {
        return update_local(interpreter, place->local, value, span);
    }
    Frame *owner = NULL;
    SolInterpreterValue *root = lookup_local(interpreter, place->local, &owner);
    SolInterpreterValue *slot = root;
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; slot != NULL && index < place->projections.count; ++index) {
        if (slot->kind == SOL_INTERPRETER_VALUE_INVALID) slot = NULL;
        else slot = place_field(interpreter, slot,
            &ir->projections[place->projections.offset + index]);
    }
    if (owner == NULL || slot == NULL) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "assignment target has a missing strict ancestor");
        return false;
    }
    if (slot->kind != SOL_INTERPRETER_VALUE_INVALID) sol_interpreter_value_free(slot);
    *slot = *value;
    sol_interpreter_value_init(value);
    return true;
}

static bool charge_place_update(Interpreter *interpreter, const SolIrPlace *place,
    SolSpan fallback_span) {
    if (place == NULL) return false;
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < place->projections.count; ++index) {
        SolSpan span = ir->projections[place->projections.offset + index].span;
        if (!consume(interpreter, &interpreter->result->used.steps,
            interpreter->request->limits.steps, SOL_INTERPRETER_STEP_LIMIT,
            span.end <= span.start ? fallback_span : span, "step")) return false;
    }
    return true;
}

/*
 * One step of structural equality: two values to compare, or a search of the
 * map `right` for the key of entry `index` of the map `left`, at the entry
 * `probe` places after the same position. A searching step is `trying` while
 * the comparison of the two keys runs above it on the stack.
 */
typedef struct {
    const SolInterpreterValue *left;
    const SolInterpreterValue *right;
    size_t index;
    size_t probe;
    bool search;
    bool trying;
} EqualStep;

static bool equal_push(SolValueWalk *walk, EqualStep step, bool *supported) {
    if (sol_value_walk_push(walk, &step)) return true;
    *supported = false;
    return false;
}

/* Whether two values agree at the top; what they hold is pushed to compare. */
static bool equal_node(SolValueWalk *walk, const SolInterpreterValue *left,
    const SolInterpreterValue *right, bool *supported) {
    if (left->kind != right->kind) return false;
    switch (left->kind) {
        case SOL_INTERPRETER_VALUE_INT64: return left->as.integer == right->as.integer;
        case SOL_INTERPRETER_VALUE_BOOL: return left->as.boolean == right->as.boolean;
        case SOL_INTERPRETER_VALUE_TEXT:
            return left->as.text.length == right->as.text.length
                && memcmp(left->as.text.bytes, right->as.text.bytes,
                    left->as.text.length) == 0;
        case SOL_INTERPRETER_VALUE_UNIT: return true;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            if (left->as.aggregate.definition != right->as.aggregate.definition
                || left->as.aggregate.variant != right->as.aggregate.variant
                || left->as.aggregate.field_count != right->as.aggregate.field_count) {
                return false;
            }
            /* Pushed last to first, so they are compared first to last. */
            for (size_t index = left->as.aggregate.field_count; index-- > 0;) {
                if (!equal_push(walk, (EqualStep){&left->as.aggregate.fields[index],
                    &right->as.aggregate.fields[index], 0, 0, false, false},
                    supported)) return false;
            }
            return true;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return left->as.distinct.definition == right->as.distinct.definition
                && equal_push(walk, (EqualStep){left->as.distinct.value,
                    right->as.distinct.value, 0, 0, false, false}, supported);
        case SOL_INTERPRETER_VALUE_LIST: {
            const SolInterpreterCollection *a = left->as.collection;
            const SolInterpreterCollection *b = right->as.collection;
            if (a == b) return true;
            if (a->count != b->count) return false;
            for (size_t index = a->count; index-- > 0;) {
                if (!equal_push(walk, (EqualStep){&a->items[index], &b->items[index],
                    0, 0, false, false}, supported)) return false;
            }
            return true;
        }
        case SOL_INTERPRETER_VALUE_MAP:
            /* Keys are distinct, so equal sizes and every entry of one found
               in the other mean the same associations. */
            if (left->as.collection == right->as.collection) return true;
            if (left->as.collection->count != right->as.collection->count) return false;
            return equal_push(walk, (EqualStep){left, right, 0, 0, true, false}, supported);
        default:
            *supported = false;
            return false;
    }
}

/* Structural equality of values of any depth, without recursing. Two maps are
   equal when they hold the same keys with equal values, in whatever order;
   the entry at the same position is tried first, which makes maps built in
   the same order cheap to compare. */
static bool value_equal(const SolInterpreterValue *left,
    const SolInterpreterValue *right, bool *supported) {
    SolValueWalk walk = {.size = sizeof(EqualStep)};
    EqualStep step = {left, right, 0, 0, false, false};
    bool result = equal_push(&walk, step, supported);
    while (result && sol_value_walk_pop(&walk, &step)) {
        bool equal = true;
        if (!step.search) {
            equal = equal_node(&walk, step.left, step.right, supported);
        } else {
            const SolInterpreterCollection *a = step.left->as.collection;
            const SolInterpreterCollection *b = step.right->as.collection;
            size_t other = (step.index + step.probe) % (b->count == 0 ? 1 : b->count);
            if (step.trying) {
                /* The keys are equal: the values must be too. */
                equal = equal_push(&walk, (EqualStep){step.left, step.right,
                        step.index + 1, 0, true, false}, supported)
                    && equal_push(&walk, (EqualStep){&a->items[2 * step.index + 1],
                        &b->items[2 * other + 1], 0, 0, false, false}, supported);
            } else if (step.index == a->count) {
                continue;
            } else if (step.probe == b->count) {
                equal = false;
            } else {
                step.trying = true;
                equal = equal_push(&walk, step, supported)
                    && equal_push(&walk, (EqualStep){&a->items[2 * step.index],
                        &b->items[2 * other], 0, 0, false, false}, supported);
            }
        }
        if (!*supported) {
            result = false;
        } else if (!equal) {
            /* A difference decides the innermost key being tried, if any:
               that key is not the one, and the next is tried. */
            bool tried = false;
            while (!tried && sol_value_walk_pop(&walk, &step)) {
                tried = step.search && step.trying;
            }
            step.trying = false;
            ++step.probe;
            result = tried && equal_push(&walk, step, supported);
        }
    }
    sol_value_walk_free(&walk);
    return result;
}

bool sol_interpreter_values_equal(const SolInterpreterValue *left,
    const SolInterpreterValue *right, bool *supported) {
    return value_equal(left, right, supported);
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
    SolIrGenericParameterId offset;
    size_t count;
    const SolIrTypeId *arguments;
} TypeScope;

/* The type a type parameter stands for in a scope, or SOL_IR_NONE. */
static SolIrTypeId scope_argument(Interpreter *interpreter, const SolValueWalk *scopes,
    size_t scope, SolIrGenericParameterId parameter) {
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
    return SOL_IR_NONE;
}

/* A type with its parameters replaced by what they stand for, or SOL_IR_NONE.
   The hop count bounds a parameter that never reaches a type. */
static SolIrTypeId substituted_type(Interpreter *interpreter, const SolValueWalk *scopes,
    size_t scope, SolIrTypeId type_id) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t hops = 0; hops < 256 && type_id < ir->type_count; ++hops) {
        const SolIrType *type = &ir->types[type_id];
        if (type->kind != SOL_IR_TYPE_PARAMETER) return type_id;
        type_id = scope_argument(interpreter, scopes, scope, type->definition);
    }
    return SOL_IR_NONE;
}

static bool capability_value_valid(
    const SolIr *ir, const SolInterpreterValue *value, size_t depth
) {
    if (value == NULL || value->kind != SOL_INTERPRETER_VALUE_CAPABILITY
        || value->as.capability.root == NULL
        || value->as.capability.definition >= ir->definition_count
        || depth > ir->definition_count) return false;
    const SolIrDefinition *definition
        = &ir->definitions[value->as.capability.definition];
    if (definition->kind != SOL_IR_DEFINITION_CAPABILITY) return false;
    if (definition->capability_source == SOL_IR_NONE) {
        return value->as.capability.source == NULL;
    }
    if (definition->capability_source >= ir->local_count) return false;
    SolIrTypeId source_type = ir->locals[definition->capability_source].type;
    if (source_type >= ir->type_count
        || ir->types[source_type].kind != SOL_IR_TYPE_NOMINAL
        || value->as.capability.source == NULL
        || value->as.capability.source->kind != SOL_INTERPRETER_VALUE_CAPABILITY
        || value->as.capability.source->as.capability.definition
            != ir->types[source_type].definition
        || value->as.capability.source->as.capability.root
            != value->as.capability.root) return false;
    return capability_value_valid(ir, value->as.capability.source, depth + 1);
}

static bool bound_operation_value_valid(
    const SolIr *ir, const SolInterpreterValue *value
) {
    if (value == NULL || value->kind != SOL_INTERPRETER_VALUE_BOUND_OPERATION
        || value->as.callable.callable >= ir->callable_count
        || value->as.callable.receiver == NULL
        || !capability_value_valid(ir, value->as.callable.receiver, 0)) return false;
    const SolIrCallable *callable = &ir->callables[value->as.callable.callable];
    return callable->kind == SOL_IR_CALLABLE_CAPABILITY
        && callable->owner
            == value->as.callable.receiver->as.capability.definition;
}

/* A part of a value still to be checked against its type. */
typedef struct {
    const SolInterpreterValue *value;
    SolIrTypeId type;
    size_t scope;
} TypeCheck;

static bool type_check_later(SolValueWalk *checks, const SolInterpreterValue *value,
    SolIrTypeId type, size_t scope) {
    TypeCheck check = {value, type, scope};
    return sol_value_walk_push(checks, &check);
}

/* Whether a value agrees with a function type: same signature and effects. */
static bool function_matches_type(Interpreter *interpreter, const SolValueWalk *scopes,
    size_t scope, const SolInterpreterValue *value, const SolIrType *type) {
    const SolIr *ir = interpreter->request->ir;
    if (value->kind != SOL_INTERPRETER_VALUE_FUNCTION
        && value->kind != SOL_INTERPRETER_VALUE_BOUND_OPERATION) return false;
    SolIrCallableId callable_id = value->as.callable.callable;
    if (callable_id >= ir->callable_count) return false;
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (value->kind == SOL_INTERPRETER_VALUE_FUNCTION
        && callable->kind != SOL_IR_CALLABLE_FUNCTION) return false;
    if (value->kind == SOL_INTERPRETER_VALUE_BOUND_OPERATION
        && !bound_operation_value_valid(ir, value)) return false;
    if (callable->generic_parameters.count != 0
        || callable->effect_parameters.count != 0) return false;
    if (type->definition != SOL_IR_NONE) {
        return callable->owner == type->definition;
    }
    /* A type with an open effect row admits any further effects. */
    bool open_row = type->effect_parameter != SOL_IR_NONE;
    if (callable->parameters.count != type->parameter_count
        || callable->result != substituted_type(interpreter, scopes, scope, type->result)
        || (open_row ? callable->effects.count < type->effects.count
            : callable->effects.count != type->effects.count)) return false;
    for (size_t index = 0; index < type->parameter_count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (local >= ir->local_count
            || ir->locals[local].access
                != ir->accesses[type->parameter_access_offset + index]
            || ir->locals[local].type != substituted_type(interpreter, scopes, scope,
                ir->type_ids[type->parameter_offset + index])) return false;
    }
    for (size_t index = 0; index < type->effects.count; ++index) {
        const SolIrEffect *right = &ir->effects[type->effects.offset + index];
        bool found = false;
        for (size_t other = open_row ? 0 : index;
            !found && other < (open_row ? callable->effects.count : index + 1);
            ++other) {
            const SolIrEffect *left = &ir->effects[callable->effects.offset + other];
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
static bool type_check_node(Interpreter *interpreter, SolValueWalk *checks,
    SolValueWalk *scopes, TypeCheck check, const SolInterpreterValue *self) {
    const SolIr *ir = interpreter->request->ir;
    const SolInterpreterValue *value = check.value;
    SolIrTypeId type_id = check.type;
    if (type_id >= ir->type_count) return false;
    if (ir->types[type_id].kind == SOL_IR_TYPE_PARAMETER) {
        type_id = substituted_type(interpreter, scopes, check.scope, type_id);
        if (type_id == SOL_IR_NONE) return false;
    }
    const SolIrType *type = &ir->types[type_id];
    if (type->kind == SOL_IR_TYPE_SELF) {
        if (self == NULL || value->kind != self->kind) return false;
        if (value->kind == SOL_INTERPRETER_VALUE_RECORD
            || value->kind == SOL_INTERPRETER_VALUE_ENUM) {
            return value->as.aggregate.definition == self->as.aggregate.definition;
        }
        if (value->kind == SOL_INTERPRETER_VALUE_DISTINCT) {
            return value->as.distinct.definition == self->as.distinct.definition;
        }
        if (value->kind == SOL_INTERPRETER_VALUE_CAPABILITY) {
            return value->as.capability.definition == self->as.capability.definition;
        }
        return value->kind != SOL_INTERPRETER_VALUE_INVALID;
    }
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
            return value->kind == SOL_INTERPRETER_VALUE_INT64;
        case SOL_IR_TYPE_BOOL:
            return value->kind == SOL_INTERPRETER_VALUE_BOOL;
        case SOL_IR_TYPE_TEXT:
            return value->kind == SOL_INTERPRETER_VALUE_TEXT && value->as.text.bytes != NULL;
        case SOL_IR_TYPE_UNIT:
            return value->kind == SOL_INTERPRETER_VALUE_UNIT;
        case SOL_IR_TYPE_NEVER:
            return false;
        case SOL_IR_TYPE_FUNCTION:
            return function_matches_type(interpreter, scopes, check.scope, value, type);
        case SOL_IR_TYPE_TUPLE:
            if (value->kind != SOL_INTERPRETER_VALUE_TUPLE
                || value->as.aggregate.definition != SOL_IR_NONE
                || value->as.aggregate.variant != SOL_IR_NONE
                || value->as.aggregate.field_count != type->argument_count
                || value->as.aggregate.fields == NULL) return false;
            for (size_t index = 0; index < type->argument_count; ++index) {
                if (!type_check_later(checks, &value->as.aggregate.fields[index],
                    ir->type_ids[type->argument_offset + index], check.scope)) return false;
            }
            return true;
        case SOL_IR_TYPE_NOMINAL: {
            if (type->definition >= ir->definition_count) return false;
            const SolIrDefinition *definition = &ir->definitions[type->definition];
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
                if (!sol_value_walk_push(scopes, &inner)) return false;
            }
            if (definition->kind == SOL_IR_DEFINITION_CAPABILITY) {
                return value->kind == SOL_INTERPRETER_VALUE_CAPABILITY
                    && value->as.capability.definition == type->definition
                    && capability_value_valid(ir, value, 0);
            }
            if (definition->intrinsic == SOL_INTRINSIC_LIST
                || definition->intrinsic == SOL_INTRINSIC_MAP) {
                /* The elements were checked when the collection was built. */
                return value->kind == (definition->intrinsic == SOL_INTRINSIC_LIST
                    ? SOL_INTERPRETER_VALUE_LIST : SOL_INTERPRETER_VALUE_MAP);
            }
            SolIrSlice fields = {0};
            if (definition->kind == SOL_IR_DEFINITION_RECORD) {
                if (value->kind != SOL_INTERPRETER_VALUE_RECORD
                    || value->as.aggregate.definition != type->definition) return false;
                fields = definition->fields;
            } else if (definition->kind == SOL_IR_DEFINITION_ENUM) {
                if (value->kind != SOL_INTERPRETER_VALUE_ENUM
                    || value->as.aggregate.definition != type->definition
                    || value->as.aggregate.variant >= ir->variant_count
                    || ir->variants[value->as.aggregate.variant].owner
                        != type->definition) return false;
                fields = ir->variants[value->as.aggregate.variant].fields;
            } else if (definition->kind == SOL_IR_DEFINITION_DISTINCT
                || definition->kind == SOL_IR_DEFINITION_REFINED) {
                return value->kind == SOL_INTERPRETER_VALUE_DISTINCT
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
    const SolInterpreterValue *value, SolIrTypeId type_id,
    const SolInterpreterValue *self) {
    SolValueWalk checks = {.size = sizeof(TypeCheck)};
    SolValueWalk scopes = {.size = sizeof(TypeScope)};
    TypeCheck check = {value, type_id, NO_SCOPE};
    bool matches = true;
    do {
        matches = type_check_node(interpreter, &checks, &scopes, check, self);
    } while (matches && sol_value_walk_pop(&checks, &check));
    sol_value_walk_free(&checks);
    sol_value_walk_free(&scopes);
    return matches;
}

static Flow evaluate(Interpreter *interpreter, SolIrExpressionId expression_id);

static Flow invoke(Interpreter *interpreter, SolIrCallableId callable,
    const SolInterpreterValue *receiver, const SolInterpreterValue *arguments,
    size_t argument_count, const SolIrTypeId *type_arguments,
    size_t type_argument_count, const SolIrDispatchEvidence *evidence,
    size_t evidence_count, SolInterpreterValue *receiver_writeback,
    SolInterpreterValue *argument_writebacks, SolSpan span);
static bool validate_authority(Interpreter *interpreter,
    const SolIrCallable *callable, const SolInterpreterValue *receiver,
    const SolInterpreterValue *result, SolSpan span);
static void free_values(SolInterpreterValue *values, size_t count);

static bool frame_allocate(Interpreter *interpreter, Frame *frame, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    if (ir->local_count == 0) return true;
    frame->locals = calloc(ir->local_count, sizeof(*frame->locals));
    frame->bound = calloc(ir->local_count, sizeof(*frame->bound));
    frame->registered = calloc(ir->local_count, sizeof(*frame->registered));
    frame->authority_roots = calloc(ir->local_count,
        sizeof(*frame->authority_roots));
    frame->authority_known = calloc(ir->local_count,
        sizeof(*frame->authority_known));
    frame->binding_order = malloc(ir->local_count * sizeof(*frame->binding_order));
    if (frame->locals != NULL && frame->bound != NULL && frame->registered != NULL
        && frame->authority_roots != NULL && frame->authority_known != NULL
        && frame->binding_order != NULL) return true;
    free(frame->locals);
    free(frame->bound);
    free(frame->registered);
    free(frame->authority_roots);
    free(frame->authority_known);
    free(frame->binding_order);
    memset(frame, 0, sizeof(*frame));
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
        "frame allocation failed");
    return false;
}

static void frame_release(Interpreter *interpreter, Frame *frame) {
    while (frame->binding_count != 0) {
        cleanup_binding(interpreter, frame,
            frame->binding_order[frame->binding_count - 1]);
    }
    free_values(frame->contract_snapshots,
        interpreter->request->ir->snapshot_count);
    free(frame->contract_snapshot_bound);
    free(frame->locals);
    free(frame->bound);
    free(frame->registered);
    free(frame->authority_roots);
    free(frame->authority_known);
    free(frame->binding_order);
}

/* The index-th obligation a call to the callable checks, in checking order. */
static const SolIrObligation *callable_contract(const SolIr *ir,
    SolIrCallableId callable_id, size_t index) {
    return &ir->obligations[ir->obligation_ids[
        ir->callables[callable_id].contracts.offset + index]];
}

/*
 * A trait method's clauses read the trait method's own parameters: when they
 * are checked for an implementation method, those are bound to the method's
 * receiver and parameters by position.
 */
static bool bind_requirement_inputs(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (callable->requirement == SOL_IR_NONE) return true;
    const SolIrCallable *requirement = &ir->callables[callable->requirement];
    for (size_t index = 0; index <= callable->parameters.count; ++index) {
        SolIrLocalId from = index == 0 ? callable->receiver
            : ir->roots[callable->parameters.offset + index - 1];
        SolIrLocalId to = index == 0 ? requirement->receiver
            : ir->roots[requirement->parameters.offset + index - 1];
        if (from >= ir->local_count || to >= ir->local_count || !contract->bound[from]) {
            continue;
        }
        sol_interpreter_value_free(&contract->locals[to]);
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
    const Frame *source, SolIrCallableId callable_id, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    memset(contract, 0, sizeof(*contract));
    contract->contract_callable = callable_id;
    contract->parent = source->parent;
    contract->type_arguments = source->type_arguments;
    contract->type_argument_count = source->type_argument_count;
    contract->type_parameter_offset = source->type_parameter_offset;
    contract->evidence = source->evidence;
    contract->evidence_count = source->evidence_count;
    if (!frame_allocate(interpreter, contract, span)) return false;
    for (size_t local = 0; local < ir->local_count; ++local) {
        if (!source->bound[local]) continue;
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
        contract->contract_snapshot_bound = calloc(ir->snapshot_count,
            sizeof(*contract->contract_snapshot_bound));
        if (contract->contract_snapshots == NULL
            || contract->contract_snapshot_bound == NULL) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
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
    const SolIrObligation *obligation, const SolInterpreterValue *result,
    bool *satisfied) {
    const SolIr *ir = interpreter->request->ir;
    Frame *saved = interpreter->frame;
    contract->contract_obligation = obligation;
    contract->contract_result = result;
    interpreter->frame = contract;
    Flow predicate = evaluate(interpreter, obligation->predicate);
    interpreter->frame = saved;
    contract->contract_obligation = NULL;
    contract->contract_result = NULL;
    if (predicate.kind == FLOW_ERROR) return false;
    if (predicate.kind != FLOW_VALUE
        || predicate.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
        sol_interpreter_value_free(&predicate.value);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
            ir->expressions[obligation->predicate].span,
            "contract predicate did not produce Bool");
        return false;
    }
    *satisfied = predicate.value.as.boolean;
    sol_interpreter_value_free(&predicate.value);
    return true;
}

/*
 * The `decreases` measure of a recursive callable, on entry, after its
 * requires and guards: called from the body of a function on the same cycle
 * whose measure was m, the measure was m >= 0 and is now smaller than m.
 */
static bool check_recursion_measure(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id, size_t caller_cycle, int64_t caller_measure,
    int64_t *measure) {
    const SolIr *ir = interpreter->request->ir;
    const SolIrObligation *obligation = sol_ir_callable_measure(ir, callable_id);
    if (obligation == NULL) return true;
    Frame *saved = interpreter->frame;
    contract->contract_obligation = obligation;
    interpreter->frame = contract;
    Flow value = evaluate(interpreter, obligation->predicate);
    interpreter->frame = saved;
    contract->contract_obligation = NULL;
    if (value.kind == FLOW_ERROR) return false;
    if (value.kind != FLOW_VALUE || value.value.kind != SOL_INTERPRETER_VALUE_INT64) {
        sol_interpreter_value_free(&value.value);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
            ir->expressions[obligation->predicate].span,
            "decreases measure did not produce Int64");
        return false;
    }
    *measure = value.value.as.integer;
    if (caller_cycle == 0 || caller_cycle != ir->callables[callable_id].cycle) return true;
    if (caller_measure < 0) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION,
            ir->expressions[obligation->predicate].span, "decreases measure was negative");
        return false;
    }
    if (*measure >= caller_measure) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION,
            ir->expressions[obligation->predicate].span,
            "decreases measure did not get smaller");
        return false;
    }
    return true;
}

static bool evaluate_contract(Interpreter *interpreter, Frame *contract,
    const SolIrObligation *obligation, const SolInterpreterValue *result) {
    const SolIr *ir = interpreter->request->ir;
    bool satisfied = false;
    if (!evaluate_predicate(interpreter, contract, obligation, result, &satisfied)) {
        return false;
    }
    if (!satisfied) {
        sol_interpreter_fail(interpreter, obligation->kind == SOL_CONTRACT_REQUIRES
            ? SOL_INTERPRETER_REQUIRE_VIOLATION
            : SOL_INTERPRETER_ENSURE_VIOLATION,
            ir->expressions[obligation->predicate].span,
            obligation->kind == SOL_CONTRACT_REQUIRES
                ? "requires contract was not satisfied"
                : "ensures contract was not satisfied");
    }
    return satisfied;
}

static bool capture_contract_snapshots(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id) {
    const SolIr *ir = interpreter->request->ir;
    Frame *saved = interpreter->frame;
    interpreter->frame = contract;
    for (size_t clause = 0; clause < ir->callables[callable_id].contracts.count; ++clause) {
        const SolIrObligation *obligation = callable_contract(ir, callable_id, clause);
        if (obligation->kind != SOL_CONTRACT_ENSURES) continue;
        for (size_t entry = 0; entry < obligation->snapshots.count; ++entry) {
            size_t index = obligation->snapshots.offset + entry;
            contract->contract_obligation = obligation;
            Flow value = evaluate(interpreter, ir->snapshots[index].operand);
            contract->contract_obligation = NULL;
            if (value.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&value.value);
                interpreter->frame = saved;
                return false;
            }
            contract->contract_snapshots[index] = value.value;
            contract->contract_snapshot_bound[index] = true;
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
    SolIrCallableId callable_id, Flow *failure, bool *held) {
    const SolIr *ir = interpreter->request->ir;
    *held = false;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const SolIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != SOL_CONTRACT_FAILS || obligation->error == SOL_IR_NONE) continue;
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
        if (error.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&error.value);
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                ir->expressions[obligation->error].span,
                "the error of a fails line did not produce a value");
            return false;
        }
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
    SolIrCallableId callable_id, const Flow *failure) {
    const SolIr *ir = interpreter->request->ir;
    bool described = false;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const SolIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != SOL_CONTRACT_FAILS) continue;
        described = true;
        if (obligation->pattern >= ir->pattern_count
            || ir->patterns[obligation->pattern].type != failure->error_type) continue;
        /* The names a `fails` pattern binds are never read. */
        const SolInterpreterValue **leaves = ir->local_count == 0 ? NULL
            : malloc(ir->local_count * sizeof(*leaves));
        size_t leaf_count = 0;
        int selected = ir->local_count != 0 && leaves == NULL ? -1
            : match_pattern(interpreter, obligation->pattern,
                &failure->value, leaves, &leaf_count, ir->local_count, 0);
        free(leaves);
        if (selected < 0) {
            if (interpreter->result->diagnostic.code == SOL_INTERPRETER_OK) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    ir->patterns[obligation->pattern].span,
                    "fails pattern could not be matched");
            }
            return false;
        }
        if (selected != 0) return true;
    }
    if (described) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_FAILS_VIOLATION, failure->fail_span,
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows");
        return false;
    }
    return true;
}

static bool check_postconditions(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id, const SolInterpreterValue *result) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < ir->callables[callable_id].contracts.count; ++index) {
        const SolIrObligation *obligation = callable_contract(ir, callable_id, index);
        if (obligation->kind != SOL_CONTRACT_ENSURES) continue;
        if (!evaluate_contract(interpreter, contract, obligation,
            obligation->result_available ? result : NULL)) return false;
    }
    return true;
}

static bool refresh_contract_local(Interpreter *interpreter, Frame *contract,
    const Frame *body, SolIrLocalId local, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    if (local >= ir->local_count || !body->bound[local]) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "exclusive contract binding is unavailable after the callable body");
        return false;
    }
    sol_interpreter_value_free(&contract->locals[local]);
    contract->bound[local] = false;
    if (!clone_runtime(interpreter, span, &contract->locals[local],
        &body->locals[local])) return false;
    contract->bound[local] = true;
    contract->authority_roots[local] = body->authority_roots[local];
    contract->authority_known[local] = body->authority_known[local];
    return true;
}

static bool refresh_contract_writebacks(Interpreter *interpreter, Frame *contract,
    const Frame *body, const SolIrCallable *callable, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    if (callable->receiver != SOL_IR_NONE
        && callable->receiver_access == SOL_ACCESS_EXCLUSIVE
        && !refresh_contract_local(interpreter, contract, body,
            callable->receiver, span)) return false;
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (ir->locals[local].access == SOL_ACCESS_EXCLUSIVE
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
 * `*failed` is set. False when the construction cannot produce a value.
 */
static bool check_refinement(Interpreter *interpreter,
    SolIrDefinitionId definition_id, SolIrTypeId type, SolSpan span,
    const SolInterpreterValue *value, bool tried, Flow *failure, bool *failed) {
    const SolIr *ir = interpreter->request->ir;
    const SolIrDefinition *definition = &ir->definitions[definition_id];
    if (definition->kind != SOL_IR_DEFINITION_REFINED) return true;
    const SolIrType *nominal = &ir->types[type];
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
    size_t predicates = 0;
    for (size_t index = 0; satisfied && index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->owner_kind != SOL_CONTRACT_OWNER_TYPE
            || obligation->owner != definition_id) continue;
        ++predicates;
        refinement.contract_obligation = obligation;
        Flow predicate = evaluate(interpreter, obligation->predicate);
        refinement.contract_obligation = NULL;
        if (predicate.kind == FLOW_ERROR) {
            satisfied = false;
        } else if (predicate.kind != FLOW_VALUE
            || predicate.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
            sol_interpreter_value_free(&predicate.value);
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                ir->expressions[obligation->predicate].span,
                "refinement predicate did not produce Bool");
            satisfied = false;
        } else {
            satisfied = predicate.value.as.boolean;
            sol_interpreter_value_free(&predicate.value);
            if (!satisfied && tried && obligation->error != SOL_IR_NONE) {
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
                } else {
                    sol_interpreter_value_free(&error.value);
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                        ir->expressions[obligation->error].span,
                        "the error of a refined type did not produce a value");
                }
            } else if (!satisfied) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_REFINEMENT_VIOLATION,
                    ir->expressions[obligation->predicate].span,
                    "refined type predicate was not satisfied");
            }
        }
    }
    if (satisfied && predicates != 1) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, span,
            "refined type does not own exactly one runtime predicate");
        satisfied = false;
    }
    interpreter->frame = saved;
    frame_release(interpreter, &refinement);
    return satisfied;
}

static void free_values(SolInterpreterValue *values, size_t count) {
    if (values == NULL) return;
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_free(&values[index]);
    free(values);
}

static bool prepare_operation_contracts(Interpreter *interpreter,
    SolIrCallableId callable, const SolInterpreterValue *receiver,
    const SolInterpreterValue *arguments, size_t argument_count, SolSpan span,
    Frame *operation_frame, Frame *contract, Flow *guard, bool *guarded) {
    const SolIr *ir = interpreter->request->ir;
    const SolIrCallable *operation = &ir->callables[callable];
    memset(operation_frame, 0, sizeof(*operation_frame));
    operation_frame->parent = interpreter->frame;
    if (!frame_allocate(interpreter, operation_frame, span)) return false;
    interpreter->frame = operation_frame;
    bool bound = operation->receiver == SOL_IR_NONE
        || bind_local(interpreter, operation_frame, operation->receiver,
            receiver, span);
    if (bound && operation->capability_source != SOL_IR_NONE) {
        if (receiver->as.capability.source == NULL) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "derived capability source is missing");
            bound = false;
        } else {
            bound = bind_local(interpreter, operation_frame,
                operation->capability_source,
                receiver->as.capability.source, span);
        }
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
        const SolIrObligation *obligation = callable_contract(ir, callable, index);
        if (obligation->kind == SOL_CONTRACT_REQUIRES) {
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

static Flow run_operation(Interpreter *interpreter,
    const SolInterpreterValue *receiver, SolIrCallableId callable,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *argument_writebacks, SolSpan span);

/* A capability operation is not on a cycle of measured functions: what it
   calls is not called from the measured body that called it. */
static Flow invoke_operation(Interpreter *interpreter,
    const SolInterpreterValue *receiver, SolIrCallableId callable,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *argument_writebacks, SolSpan span) {
    size_t caller_cycle = interpreter->measure_cycle;
    int64_t caller_measure = interpreter->measure;
    interpreter->measure_cycle = 0;
    Flow result = run_operation(interpreter, receiver, callable, arguments, argument_count,
        argument_writebacks, span);
    interpreter->measure_cycle = caller_cycle;
    interpreter->measure = caller_measure;
    return result;
}

static Flow run_operation(Interpreter *interpreter,
    const SolInterpreterValue *receiver, SolIrCallableId callable,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *argument_writebacks, SolSpan span) {
    Flow error = flow_new(FLOW_ERROR);
    const SolIr *ir = interpreter->request->ir;
    if (callable >= ir->callable_count || !capability_value_valid(ir, receiver, 0)
        || ir->callables[callable].kind != SOL_IR_CALLABLE_CAPABILITY
        || ir->callables[callable].owner != receiver->as.capability.definition) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "capability operation receiver and callable domains do not match");
        return error;
    }
    const SolIrCallable *operation = &ir->callables[callable];
    for (Handler *handler = interpreter->handler; handler != NULL; handler = handler->parent) {
        bool effect = false;
        for (size_t index = 0; index < operation->effects.count; ++index) {
            const SolIrEffect *atom = &interpreter->request->ir->effects[
                operation->effects.offset + index
            ];
            if (strcmp(atom->name, handler->effect_name) == 0) effect = true;
        }
        if (handler->source == callable && handler->root == receiver->as.capability.root
            && effect) {
            Frame source_frame;
            Frame source_contract;
            Flow guard = error;
            bool guarded = false;
            if (!prepare_operation_contracts(interpreter, callable,
                receiver, arguments, argument_count, span,
                &source_frame, &source_contract, &guard, &guarded)) return error;
            if (guarded) {
                release_operation_contracts(interpreter,
                    &source_frame, &source_contract);
                return guard;
            }
            Handler *saved = interpreter->handler;
            interpreter->handler = handler->parent;
            Flow result = invoke_operation(interpreter, &handler->provider,
                handler->provider_callable, arguments, argument_count,
                argument_writebacks, span);
            interpreter->handler = saved;
            if (result.kind == FLOW_FAIL) {
                if (!check_fails_failed(interpreter, callable, &result)) {
                    sol_interpreter_value_free(&result.value);
                    result.kind = FLOW_ERROR;
                }
            } else if (result.kind != FLOW_ERROR
                && !check_postconditions(interpreter, &source_contract,
                    callable, &result.value)) {
                sol_interpreter_value_free(&result.value);
                result.kind = FLOW_ERROR;
            }
            release_operation_contracts(interpreter,
                &source_frame, &source_contract);
            return result;
        }
    }
    if (operation->body != SOL_IR_NONE) {
        return invoke(interpreter, callable, receiver, arguments, argument_count,
            NULL, 0, NULL, 0, NULL, argument_writebacks, span);
    }
    for (size_t index = 0; index < operation->parameters.count; ++index) {
        SolIrLocalId local = ir->roots[operation->parameters.offset + index];
        if (ir->locals[local].access == SOL_ACCESS_EXCLUSIVE) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
                "bodyless capability operations do not support inout writeback");
            return error;
        }
    }
    Frame host_frame;
    Frame contract;
    Flow guard = error;
    bool guarded = false;
    if (!prepare_operation_contracts(interpreter, callable, receiver,
        arguments, argument_count, span, &host_frame, &contract, &guard, &guarded)) {
        return error;
    }
    if (guarded) {
        release_operation_contracts(interpreter, &host_frame, &contract);
        return guard;
    }
    if (interpreter->request->host_operation == NULL) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
            "capability operation '%s' is unbound", operation->name);
        goto host_done;
    }
    if (interpreter->request->host_allows != NULL
        && !interpreter->request->host_allows(interpreter->request->host_context,
            interpreter->request->ir, callable, receiver->as.capability.root)) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
            "capability operation '%s' is not allowed for this root", operation->name);
        goto host_done;
    }
    if (!consume(interpreter, &interpreter->result->used.host_calls,
        interpreter->request->limits.host_calls, SOL_INTERPRETER_HOST_CALL_LIMIT,
        span, "host call")) goto host_done;
    SolInterpreterValue borrowed;
    sol_interpreter_value_init(&borrowed);
    SolInterpreterHostFailure failure = {0};
    bool ok = interpreter->request->host_operation(interpreter->request->host_context,
        interpreter->request->ir, callable, receiver->as.capability.root,
        receiver->as.capability.source, arguments, argument_count, &borrowed, &failure);
    if (!ok) {
        size_t length = 0;
        const char *message = sol_interpreter_host_failure_message(&failure, &length);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_HOST_ERROR, span, "%.*s",
            (int)length, message);
        goto host_done;
    }
    if (!value_shape_valid(&borrowed)
        || !value_matches_type(interpreter, &borrowed, operation->result, receiver)) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "host operation result does not match its IR type");
        goto host_done;
    }
    Flow flow = flow_new(FLOW_VALUE);
    if (!clone_runtime(interpreter, span, &flow.value, &borrowed)) goto host_done;
    if (!validate_authority(interpreter, operation, receiver, &flow.value, span)) {
        sol_interpreter_value_free(&flow.value);
        goto host_done;
    }
    if (!check_postconditions(interpreter, &contract, callable, &flow.value)) {
        sol_interpreter_value_free(&flow.value);
        goto host_done;
    }
    error = flow;
host_done:
    release_operation_contracts(interpreter, &host_frame, &contract);
    return error;
}

static const SolIrDispatchEvidence *resolve_parameter_evidence(
    Frame *frame, SolIrGenericParameterId parameter,
    SolIrDefinitionId trait, SolIrCallableId requirement
) {
    if (frame == NULL) return NULL;
    for (size_t index = 0; index < frame->evidence_count; ++index) {
        const SolIrDispatchEvidence *entry = &frame->evidence[index];
        if (entry->binding != parameter || entry->trait != trait
            || entry->requirement != requirement) continue;
        if (!entry->forwarded) return entry;
        return resolve_parameter_evidence(frame->parent, entry->parameter,
            trait, requirement);
    }
    return NULL;
}

/* The implementation method a method call's evidence selects, or SOL_IR_NONE. */
static SolIrCallableId resolve_evidence(Interpreter *interpreter,
    const SolIrDispatchEvidence *candidate) {
    if (!candidate->forwarded) return candidate->method;
    /* `Self` in a trait's clauses: the implementation they are checked for. */
    if (candidate->parameter == SOL_IR_NONE) {
        return sol_ir_self_method(interpreter->request->ir,
            interpreter->frame->contract_callable, candidate->requirement);
    }
    const SolIrDispatchEvidence *selected = resolve_parameter_evidence(interpreter->frame,
        candidate->parameter, candidate->trait, candidate->requirement);
    return selected == NULL ? SOL_IR_NONE : selected->method;
}

static bool evidence_domain_valid(const SolIr *ir,
    const SolIrDispatchEvidence *evidence) {
    if (evidence->trait >= ir->definition_count
        || evidence->requirement >= ir->callable_count
        || ir->definitions[evidence->trait].kind != SOL_IR_DEFINITION_TRAIT
        || ir->callables[evidence->requirement].kind
            != SOL_IR_CALLABLE_TRAIT_REQUIREMENT
        || ir->callables[evidence->requirement].owner != evidence->trait) return false;
    if (evidence->forwarded) {
        return evidence->parameter < ir->generic_parameter_count
            && ir->generic_parameters[evidence->parameter].trait_bound
                == evidence->trait
            && evidence->implementation == SOL_IR_NONE
            && evidence->method == SOL_IR_NONE && evidence->type == SOL_IR_NONE;
    }
    return evidence->parameter == SOL_IR_NONE
        && evidence->implementation < ir->definition_count
        && evidence->method < ir->callable_count && evidence->type < ir->type_count
        && ir->definitions[evidence->implementation].kind
            == SOL_IR_DEFINITION_IMPLEMENTATION
        && ir->definitions[evidence->implementation].implementation_trait
            == evidence->trait
        && ir->definitions[evidence->implementation].implementation_target
            == evidence->type
        && ir->callables[evidence->method].kind
            == SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION
        && ir->callables[evidence->method].owner == evidence->implementation;
}

static bool validate_invocation_evidence(Interpreter *interpreter,
    const SolIrCallable *callable, const SolIrTypeId *type_arguments,
    size_t type_argument_count, const SolIrDispatchEvidence *evidence,
    size_t evidence_count, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    SolInterpreterCode code = interpreter->depth == 0
        ? SOL_INTERPRETER_INVALID_REQUEST : SOL_INTERPRETER_TYPE_INVARIANT;
    if ((type_argument_count != 0 && type_arguments == NULL)
        || (evidence_count != 0 && evidence == NULL)) {
        sol_interpreter_fail(interpreter, code, span,
            "generic invocation metadata is missing");
        return false;
    }
    for (size_t index = 0; index < type_argument_count; ++index) {
        if (type_arguments[index] >= ir->type_count) {
            sol_interpreter_fail(interpreter, code, span,
                "generic invocation type argument is out of range");
            return false;
        }
    }
    for (size_t index = 0; index < evidence_count; ++index) {
        const SolIrDispatchEvidence *entry = &evidence[index];
        if (!evidence_domain_valid(ir, entry)
            || entry->binding < callable->generic_parameters.offset
            || entry->binding - callable->generic_parameters.offset
                >= callable->generic_parameters.count
            || ir->generic_parameters[entry->binding].trait_bound != entry->trait) {
            sol_interpreter_fail(interpreter, code, span,
                "generic invocation evidence domain is invalid");
            return false;
        }
        size_t ordinal = entry->binding - callable->generic_parameters.offset;
        SolIrTypeId argument = type_arguments[ordinal];
        if (entry->forwarded) {
            Frame *caller = interpreter->frame;
            if (caller == NULL
                || entry->parameter < caller->type_parameter_offset
                || entry->parameter - caller->type_parameter_offset
                    >= caller->type_argument_count
                || ir->types[argument].kind != SOL_IR_TYPE_PARAMETER
                || ir->types[argument].definition != entry->parameter) {
                sol_interpreter_fail(interpreter, code, span,
                    "forwarded invocation evidence has no matching caller parameter");
                return false;
            }
        } else if (entry->type != argument) {
            sol_interpreter_fail(interpreter, code, span,
                "concrete invocation evidence has the wrong type");
            return false;
        }
        for (size_t previous = 0; previous < index; ++previous) {
            if (evidence[previous].binding == entry->binding
                && evidence[previous].requirement == entry->requirement) {
                sol_interpreter_fail(interpreter, code, span,
                    "generic invocation evidence binding is duplicated");
                return false;
            }
        }
    }
    for (size_t ordinal = 0; ordinal < callable->generic_parameters.count; ++ordinal) {
        SolIrGenericParameterId parameter
            = callable->generic_parameters.offset + ordinal;
        SolIrDefinitionId trait = ir->generic_parameters[parameter].trait_bound;
        if (trait == SOL_IR_NONE) continue;
        SolIrSlice requirements = ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            SolIrCallableId requirement
                = ir->members[requirements.offset + member].callable;
            size_t found = 0;
            for (size_t index = 0; index < evidence_count; ++index) {
                if (evidence[index].binding == parameter
                    && evidence[index].requirement == requirement) ++found;
            }
            if (found != 1) {
                sol_interpreter_fail(interpreter, code, span,
                    "generic invocation evidence binding is incomplete");
                return false;
            }
        }
    }
    return true;
}

static bool validate_authority(Interpreter *interpreter,
    const SolIrCallable *callable, const SolInterpreterValue *receiver,
    const SolInterpreterValue *result, SolSpan span) {
    if (callable->result_authority_kind == SOL_IR_AUTHORITY_NONE) return true;
    if (result->kind != SOL_INTERPRETER_VALUE_CAPABILITY) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "authority-returning callable returned a non-capability");
        return false;
    }
    void *authority_root = receiver != NULL
        && receiver->kind == SOL_INTERPRETER_VALUE_CAPABILITY
        ? receiver->as.capability.root : NULL;
    bool authority_known = receiver != NULL
        && receiver->kind == SOL_INTERPRETER_VALUE_CAPABILITY;
    if (callable->result_authority_kind == SOL_IR_AUTHORITY_LOCAL) {
        SolIrLocalId local = callable->result_authority;
        authority_known = interpreter->frame != NULL
            && local < interpreter->request->ir->local_count
            && interpreter->frame->authority_known[local];
        authority_root = authority_known
            ? interpreter->frame->authority_roots[local] : NULL;
    }
    if (!authority_known || authority_root != result->as.capability.root) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
static Flow invoke_intrinsic(Interpreter *interpreter, const SolIrCallable *callable,
    Frame *frame, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    /* Views of the parameters, which stay owned by the frame. */
    SolInterpreterValue arguments[4];
    size_t count = callable->parameters.count;
    Flow output = flow_new(FLOW_ERROR);
    if (count > sizeof(arguments) / sizeof(arguments[0])) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, span,
            "intrinsic '%s' has too many parameters", callable->name);
        return output;
    }
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = frame->locals[ir->roots[callable->parameters.offset + index]];
    }
    if (sol_interpreter_intrinsic(interpreter, ir->definitions[callable->owner].intrinsic,
            arguments, count, span, &output.value)) {
        output.kind = FLOW_VALUE;
    }
    return output;
}

static Flow invoke(Interpreter *interpreter, SolIrCallableId callable_id,
    const SolInterpreterValue *receiver, const SolInterpreterValue *arguments,
    size_t argument_count, const SolIrTypeId *type_arguments,
    size_t type_argument_count, const SolIrDispatchEvidence *evidence,
    size_t evidence_count, SolInterpreterValue *receiver_writeback,
    SolInterpreterValue *argument_writebacks, SolSpan span) {
    Flow error = flow_new(FLOW_ERROR);
    const SolIr *ir = interpreter->request->ir;
    if (callable_id >= ir->callable_count) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_REQUEST, span,
            "callable is out of range");
        return error;
    }
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (callable->parameters.count != argument_count
        || callable->generic_parameters.count != type_argument_count) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "call argument count does not match callable metadata");
        return error;
    }
    if (!validate_invocation_evidence(interpreter, callable, type_arguments,
        type_argument_count, evidence, evidence_count, span)) return error;
    if (interpreter->depth >= interpreter->request->limits.call_depth) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, span,
            "call depth limit exceeded");
        return error;
    }
    Frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.parent = interpreter->frame;
    frame.type_arguments = type_arguments;
    frame.type_argument_count = type_argument_count;
    frame.type_parameter_offset = callable->generic_parameters.offset;
    frame.evidence = evidence;
    frame.evidence_count = evidence_count;
    if (!frame_allocate(interpreter, &frame, span)) return error;
    interpreter->frame = &frame;
    ++interpreter->depth;
    /* What called this: a measured body on a cycle, or nothing to check. */
    size_t caller_cycle = interpreter->measure_cycle;
    int64_t caller_measure = interpreter->measure;
    interpreter->measure_cycle = 0;
    if (interpreter->depth > interpreter->result->used.call_depth) {
        interpreter->result->used.call_depth = interpreter->depth;
    }
    bool bound = true;
    if (callable->receiver != SOL_IR_NONE) {
        if (receiver == NULL) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "callable receiver is missing");
            bound = false;
        }
    }
    if (bound && callable->capability_source != SOL_IR_NONE) {
        if (!capability_value_valid(ir, receiver, 0)
            || receiver->as.capability.source == NULL) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "derived capability source is missing or malformed");
            bound = false;
        }
    }
    /* The arguments of the entry call come from outside the program; the
       type checker has already made every other call's agree with its types. */
    for (size_t index = 0; bound && interpreter->depth == 1 && index < argument_count;
        ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (!value_shape_valid(&arguments[index])
            || !value_matches_type(interpreter, &arguments[index],
                ir->locals[local].type, receiver)) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                span, "call argument does not match its substituted IR type");
            bound = false;
        }
    }
    if (bound && callable->receiver != SOL_IR_NONE) {
        bound = bind_local(interpreter, &frame, callable->receiver, receiver, span);
    }
    if (bound && callable->capability_source != SOL_IR_NONE) {
        bound = bind_local(interpreter, &frame, callable->capability_source,
            receiver->as.capability.source, span);
    }
    for (size_t index = 0; bound && index < argument_count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        bound = bind_local(interpreter, &frame, local, &arguments[index], span);
    }
    Frame contract;
    bool contract_ready = false;
    if (bound) {
        contract_ready = contract_frame_init(interpreter, &contract, &frame,
            callable_id, span);
        bound = contract_ready;
        for (size_t index = 0; bound && index < callable->contracts.count; ++index) {
            const SolIrObligation *obligation = callable_contract(ir, callable_id, index);
            if (obligation->kind == SOL_CONTRACT_REQUIRES) {
                bound = evaluate_contract(interpreter, &contract, obligation, NULL);
            }
        }
    }
    if (bound && interpreter->request->observe_call != NULL
        && callable->kind == SOL_IR_CALLABLE_FUNCTION && receiver == NULL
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
    if (bound && !guarded && callable->cycle != 0) {
        bound = check_recursion_measure(interpreter, &contract, callable_id,
            caller_cycle, caller_measure, &measure);
        if (bound && sol_ir_callable_measure(ir, callable_id) != NULL) {
            interpreter->measure_cycle = callable->cycle;
            interpreter->measure = measure;
        }
    }
    Flow result = error;
    if (bound && guarded) result = guard;
    else if (bound && callable->body != SOL_IR_NONE) {
        result = evaluate(interpreter, callable->body);
    } else if (bound && callable->kind == SOL_IR_CALLABLE_FUNCTION
        && ir->definitions[callable->owner].intrinsic != SOL_INTRINSIC_NONE) {
        result = invoke_intrinsic(interpreter, callable, &frame, span);
    } else if (bound) sol_interpreter_fail(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
        "bodyless callable '%s' cannot execute directly", callable->name);
    interpreter->measure_cycle = 0;
    /* A failed call returns no value, checks no postcondition and writes
       nothing back: its `inout` arguments stay as they were. What its body
       fails with must be an error its `fails` clause allows. */
    bool failed = result.kind == FLOW_FAIL;
    if (failed && !guarded && contract_ready
        && !check_fails_failed(interpreter, callable_id, &result)) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
        failed = false;
    }
    if (result.kind != FLOW_ERROR && !failed
        && !validate_authority(interpreter, callable, receiver, &result.value, span)) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && contract_ready
        && !refresh_contract_writebacks(interpreter, &contract, &frame,
            callable, span)) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && contract_ready
        && !check_postconditions(interpreter, &contract, callable_id, &result.value)) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && callable->receiver != SOL_IR_NONE
        && callable->receiver_access == SOL_ACCESS_EXCLUSIVE) {
        SolIrLocalId local = callable->receiver;
        if (receiver_writeback == NULL || !frame.bound[local]) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "exclusive receiver did not remain complete for writeback");
            sol_interpreter_value_free(&result.value);
            result.kind = FLOW_ERROR;
        } else {
            *receiver_writeback = frame.locals[local];
            sol_interpreter_value_init(&frame.locals[local]);
            frame.bound[local] = false;
        }
    }
    for (size_t index = 0;
        result.kind != FLOW_ERROR && !failed && index < argument_count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (ir->locals[local].access != SOL_ACCESS_EXCLUSIVE) continue;
        if (argument_writebacks == NULL || !frame.bound[local]) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "exclusive parameter did not remain complete for writeback");
            sol_interpreter_value_free(&result.value);
            result.kind = FLOW_ERROR;
            break;
        }
        argument_writebacks[index] = frame.locals[local];
        sol_interpreter_value_init(&frame.locals[local]);
        frame.bound[local] = false;
    }
    if (contract_ready) frame_release(interpreter, &contract);
    frame_release(interpreter, &frame);
    --interpreter->depth;
    interpreter->frame = frame.parent;
    interpreter->measure_cycle = caller_cycle;
    interpreter->measure = caller_measure;
    if (result.kind == FLOW_RETURN) result.kind = FLOW_VALUE;
    return result;
}

/* Every Int64 result outside the type's range, whatever the operator. */
static const char overflow_message[] = "checked Int64 arithmetic overflow";

static Flow evaluate_binary(Interpreter *interpreter,
    const SolIrExpression *expression) {
    Flow left = evaluate(interpreter, expression->as.binary.left);
    if (left.kind != FLOW_VALUE) return left;
    SolTokenKind operator_kind = expression->as.binary.operator_kind;
    if ((operator_kind == SOL_TOKEN_AMP_AMP || operator_kind == SOL_TOKEN_PIPE_PIPE)
        && left.value.kind == SOL_INTERPRETER_VALUE_BOOL
        && ((operator_kind == SOL_TOKEN_AMP_AMP && !left.value.as.boolean)
            || (operator_kind == SOL_TOKEN_PIPE_PIPE && left.value.as.boolean))) {
        return left;
    }
    Flow right = evaluate(interpreter, expression->as.binary.right);
    if (right.kind != FLOW_VALUE) {
        sol_interpreter_value_free(&left.value);
        return right;
    }
    Flow output = flow_new(FLOW_VALUE);
    bool valid = new_value(interpreter, expression->span);
    if (valid && (operator_kind == SOL_TOKEN_EQUAL_EQUAL
        || operator_kind == SOL_TOKEN_BANG_EQUAL)) {
        bool supported = true;
        bool equal = value_equal(&left.value, &right.value, &supported);
        if (!supported) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
                "runtime-only values do not support structural equality");
            valid = false;
        } else {
            sol_interpreter_value_bool(&output.value,
                operator_kind == SOL_TOKEN_EQUAL_EQUAL ? equal : !equal);
        }
    } else if (valid && left.value.kind == SOL_INTERPRETER_VALUE_BOOL
        && right.value.kind == SOL_INTERPRETER_VALUE_BOOL
        && (operator_kind == SOL_TOKEN_AMP_AMP || operator_kind == SOL_TOKEN_PIPE_PIPE)) {
        sol_interpreter_value_bool(&output.value, operator_kind == SOL_TOKEN_AMP_AMP
            ? left.value.as.boolean && right.value.as.boolean
            : left.value.as.boolean || right.value.as.boolean);
    } else if (valid && left.value.kind == SOL_INTERPRETER_VALUE_INT64
        && right.value.kind == SOL_INTERPRETER_VALUE_INT64) {
        int64_t a = left.value.as.integer;
        int64_t b = right.value.as.integer;
        int64_t value = 0;
        bool boolean = false;
        bool comparison = false;
        switch (operator_kind) {
            case SOL_TOKEN_PLUS:
                valid = !((b > 0 && a > INT64_MAX - b)
                    || (b < 0 && a < INT64_MIN - b));
                if (valid) value = a + b;
                break;
            case SOL_TOKEN_MINUS:
                valid = !((b < 0 && a > INT64_MAX + b)
                    || (b > 0 && a < INT64_MIN + b));
                if (valid) value = a - b;
                break;
            case SOL_TOKEN_STAR:
                if (a == 0 || b == 0) value = 0;
                else if (a == -1) valid = b != INT64_MIN, value = valid ? -b : 0;
                else if (b == -1) valid = a != INT64_MIN, value = valid ? -a : 0;
                else valid = !((a > 0 && b > 0 && a > INT64_MAX / b)
                    || (a > 0 && b < 0 && b < INT64_MIN / a)
                    || (a < 0 && b > 0 && a < INT64_MIN / b)
                    || (a < 0 && b < 0 && a < INT64_MAX / b));
                if (valid && a != 0 && b != 0 && a != -1 && b != -1) value = a * b;
                break;
            case SOL_TOKEN_SLASH:
            case SOL_TOKEN_PERCENT:
                if (b == 0) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_DIVISION_BY_ZERO,
                        expression->span, "integer division by zero");
                    valid = false;
                } else if (a == INT64_MIN && b == -1) valid = false;
                else value = operator_kind == SOL_TOKEN_SLASH ? a / b : a % b;
                break;
            case SOL_TOKEN_LESS: comparison = true; boolean = a < b; break;
            case SOL_TOKEN_LESS_EQUAL: comparison = true; boolean = a <= b; break;
            case SOL_TOKEN_GREATER: comparison = true; boolean = a > b; break;
            case SOL_TOKEN_GREATER_EQUAL: comparison = true; boolean = a >= b; break;
            default: valid = false; break;
        }
        if (!valid && interpreter->result->diagnostic.code == SOL_INTERPRETER_OK) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTEGER_OVERFLOW,
                expression->span, overflow_message);
        }
        if (valid) {
            if (comparison) sol_interpreter_value_bool(&output.value, boolean);
            else sol_interpreter_value_int64(&output.value, value);
        }
    } else if (valid && left.value.kind == SOL_INTERPRETER_VALUE_LIST
        && right.value.kind == SOL_INTERPRETER_VALUE_LIST
        && operator_kind == SOL_TOKEN_PLUS) {
        valid = sol_interpreter_list_concat(interpreter, &left.value, &right.value,
            expression->span, &output.value);
    } else if (valid && left.value.kind == SOL_INTERPRETER_VALUE_TEXT
        && right.value.kind == SOL_INTERPRETER_VALUE_TEXT) {
        valid = sol_interpreter_text_binary(interpreter, operator_kind,
            &left.value.as.text, &right.value.as.text, expression->span, &output.value);
    } else if (valid) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
            "binary operand runtime types are invalid");
        valid = false;
    }
    sol_interpreter_value_free(&left.value);
    sol_interpreter_value_free(&right.value);
    if (!valid) output.kind = FLOW_ERROR;
    return output;
}

static bool compound_integer(Interpreter *interpreter, SolTokenKind operator_kind,
    int64_t left, int64_t right, SolSpan span, int64_t *result) {
    bool valid = true;
    switch (operator_kind) {
        case SOL_TOKEN_PLUS_EQUAL:
            valid = !((right > 0 && left > INT64_MAX - right)
                || (right < 0 && left < INT64_MIN - right));
            if (valid) *result = left + right;
            break;
        case SOL_TOKEN_MINUS_EQUAL:
            valid = !((right < 0 && left > INT64_MAX + right)
                || (right > 0 && left < INT64_MIN + right));
            if (valid) *result = left - right;
            break;
        case SOL_TOKEN_STAR_EQUAL:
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
        case SOL_TOKEN_SLASH_EQUAL:
        case SOL_TOKEN_PERCENT_EQUAL:
            if (right == 0) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_DIVISION_BY_ZERO, span,
                    "integer division by zero");
                return false;
            }
            valid = left != INT64_MIN || right != -1;
            if (valid) *result = operator_kind == SOL_TOKEN_SLASH_EQUAL
                ? left / right : left % right;
            break;
        default: return false;
    }
    if (!valid) sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTEGER_OVERFLOW, span,
        overflow_message);
    return valid;
}

static Flow evaluate_call(Interpreter *interpreter,
    const SolIrExpression *expression) {
    const SolIr *ir = interpreter->request->ir;
    bool tried = interpreter->tried_call == expression;
    interpreter->tried_call = NULL;
    Flow callee = flow_new(FLOW_VALUE);
    bool evaluate_callee = expression->as.call.kind == SOL_IR_CALL_CALLBACK
        || expression->as.call.kind == SOL_IR_CALL_CAPABILITY;
    if (evaluate_callee) {
        callee = evaluate(interpreter, expression->as.call.callee);
        if (callee.kind != FLOW_VALUE) return callee;
    }
    Flow receiver = flow_new(FLOW_VALUE);
    if (expression->as.call.kind == SOL_IR_CALL_METHOD) {
        receiver = evaluate(interpreter, expression->as.call.receiver);
        if (receiver.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&callee.value);
            return receiver;
        }
    }
    size_t count = expression->as.call.operands.count;
    SolInterpreterValue *arguments = count == 0 ? NULL : calloc(count, sizeof(*arguments));
    SolInterpreterValue *writebacks = count == 0 ? NULL : calloc(count, sizeof(*writebacks));
    SolInterpreterValue receiver_writeback;
    sol_interpreter_value_init(&receiver_writeback);
    if (count != 0 && (arguments == NULL || writebacks == NULL)) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, expression->span,
            "argument allocation failed");
        sol_interpreter_value_free(&callee.value);
        sol_interpreter_value_free(&receiver.value);
        free(arguments);
        free(writebacks);
        return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; index < count; ++index) {
        SolIrExpressionId value = ir->operands[
            expression->as.call.operands.offset + index
        ].value;
        Flow argument = evaluate(interpreter, value);
        if (argument.kind != FLOW_VALUE) {
            free_values(arguments, index);
            free_values(writebacks, count);
            sol_interpreter_value_free(&callee.value);
            sol_interpreter_value_free(&receiver.value);
            return argument;
        }
        arguments[index] = argument.value;
    }
    Flow output = flow_new(FLOW_ERROR);
    switch (expression->as.call.kind) {
        case SOL_IR_CALL_ENUM_CONSTRUCTOR:
            if (new_value(interpreter, expression->span)) {
                output.kind = FLOW_VALUE;
                output.value.kind = SOL_INTERPRETER_VALUE_ENUM;
                output.value.as.aggregate.definition = expression->as.call.definition;
                output.value.as.aggregate.variant = expression->as.call.variant;
                output.value.as.aggregate.fields = arguments;
                output.value.as.aggregate.field_count = count;
                arguments = NULL;
            }
            break;
        case SOL_IR_CALL_DISTINCT_CONSTRUCTOR: {
            bool failed = false;
            if (!check_refinement(interpreter, expression->as.call.definition,
                    expression->type, expression->span, &arguments[0], tried,
                    &output, &failed)) {
                /* A defect, or a failure under `try`, which `output` holds. */
            } else if (new_value(interpreter, expression->span)) {
                output.kind = FLOW_VALUE;
                output.value.kind = SOL_INTERPRETER_VALUE_DISTINCT;
                output.value.as.distinct.definition = expression->as.call.definition;
                output.value.as.distinct.value = malloc(sizeof(*output.value.as.distinct.value));
                if (output.value.as.distinct.value == NULL) output.kind = FLOW_ERROR;
                else {
                    *output.value.as.distinct.value = arguments[0];
                    sol_interpreter_value_init(&arguments[0]);
                }
            }
            break;
        }
        case SOL_IR_CALL_CALLBACK:
            if (callee.value.kind == SOL_INTERPRETER_VALUE_FUNCTION
                && callee.value.as.callable.callable < ir->callable_count
                && ir->callables[callee.value.as.callable.callable].kind
                    == SOL_IR_CALLABLE_FUNCTION) {
                output = invoke(interpreter, callee.value.as.callable.callable, NULL,
                    arguments, count, NULL, 0, NULL, 0, NULL, writebacks,
                    expression->span);
            } else if (callee.value.kind == SOL_INTERPRETER_VALUE_BOUND_OPERATION) {
                bool exclusive = false;
                for (size_t index = 0; index < count; ++index) {
                    exclusive = exclusive || ir->operands[
                        expression->as.call.operands.offset + index].access
                            == SOL_ACCESS_EXCLUSIVE;
                }
                if (exclusive && callee.value.as.callable.callable >= ir->callable_count) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                        expression->span, "capability callback metadata is invalid");
                } else output = invoke_operation(interpreter,
                    callee.value.as.callable.receiver,
                    callee.value.as.callable.callable, arguments, count,
                    writebacks, expression->span);
            } else sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                expression->span, "callback callee is not executable");
            break;
        case SOL_IR_CALL_CAPABILITY:
            {
            if (callee.value.kind != SOL_INTERPRETER_VALUE_BOUND_OPERATION) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "capability callee is not a bound operation");
            } else output = invoke_operation(interpreter,
                callee.value.as.callable.receiver, callee.value.as.callable.callable,
                arguments, count, writebacks, expression->span);
            break;
            }
        case SOL_IR_CALL_METHOD: {
            SolIrCallableId selected = SOL_IR_NONE;
            for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
                const SolIrDispatchEvidence *candidate = &ir->evidence[
                    expression->as.call.evidence.offset + index
                ];
                if (candidate->requirement == expression->as.call.callable) {
                    selected = resolve_evidence(interpreter, candidate);
                    break;
                }
            }
            if (selected == SOL_IR_NONE) sol_interpreter_fail(interpreter,
                SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
                "method invocation evidence is unavailable");
            else output = invoke(interpreter, selected, &receiver.value,
                arguments, count, NULL, 0, NULL, 0,
                expression->as.call.receiver_access == SOL_ACCESS_EXCLUSIVE
                    ? &receiver_writeback : NULL,
                writebacks, expression->span);
            break;
        }
        case SOL_IR_CALL_FUNCTION:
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
        if (receiver_writeback.kind != SOL_INTERPRETER_VALUE_INVALID) {
            const SolIrPlace *place = runtime_expression_place(ir,
                expression->as.call.receiver);
            if (!charge_place_update(interpreter, place, expression->span)) {
                sol_interpreter_value_free(&output.value);
                output = flow_new(FLOW_ERROR);
            }
        }
        for (size_t index = 0; output.kind != FLOW_ERROR && index < count; ++index) {
            if (writebacks[index].kind == SOL_INTERPRETER_VALUE_INVALID) continue;
            SolIrExpressionId actual = ir->operands[
                expression->as.call.operands.offset + index].value;
            if (!charge_place_update(interpreter, runtime_expression_place(ir, actual),
                    expression->span)) {
                sol_interpreter_value_free(&output.value);
                output = flow_new(FLOW_ERROR);
            }
        }
    }
    if (output.kind != FLOW_ERROR
        && receiver_writeback.kind != SOL_INTERPRETER_VALUE_INVALID) {
        const SolIrPlace *place = runtime_expression_place(ir,
            expression->as.call.receiver);
        if (place == NULL || !update_place(interpreter, place,
                &receiver_writeback, expression->span)) {
            sol_interpreter_value_free(&output.value);
            output = flow_new(FLOW_ERROR);
        }
    }
    for (size_t index = 0; output.kind != FLOW_ERROR && index < count; ++index) {
        if (writebacks[index].kind == SOL_INTERPRETER_VALUE_INVALID) continue;
        SolIrExpressionId actual = ir->operands[
            expression->as.call.operands.offset + index].value;
        const SolIrPlace *place = runtime_expression_place(ir, actual);
        if (place == NULL || !update_place(interpreter, place,
                &writebacks[index], expression->span)) {
            sol_interpreter_value_free(&output.value);
            output = flow_new(FLOW_ERROR);
        }
    }
    free_values(arguments, count);
    free_values(writebacks, count);
    sol_interpreter_value_free(&receiver_writeback);
    sol_interpreter_value_free(&callee.value);
    sol_interpreter_value_free(&receiver.value);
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
static Flow evaluate_arms(Interpreter *interpreter, SolIrSlice arms,
    SolInterpreterValue *subject, SolIrTypeId subject_type, SolIrArmId success,
    bool returned, bool *selected) {
    const SolIr *ir = interpreter->request->ir;
    *selected = true;
    for (size_t index = 0; index < arms.count; ++index) {
        SolIrArmId arm_id = ir->arm_ids[arms.offset + index];
        const SolIrArm *arm = &ir->arms[arm_id];
        if ((arm_id == success) != returned) continue;
        if (subject_type != SOL_IR_NONE
            && ir->patterns[arm->pattern].type != subject_type) continue;
        const SolInterpreterValue **leaves = arm->bindings.count == 0 ? NULL
            : calloc(arm->bindings.count, sizeof(*leaves));
        if (arm->bindings.count != 0 && leaves == NULL) {
            sol_interpreter_value_free(subject);
            return flow_new(FLOW_ERROR);
        }
        size_t leaf_count = 0;
        int matched = match_pattern(interpreter, arm->pattern,
            subject, leaves, &leaf_count, arm->bindings.count, 0);
        if (matched < 0) {
            free(leaves);
            sol_interpreter_value_free(subject);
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
                sol_interpreter_value_free(subject);
                cleanup_arm_slice(interpreter, arm->cleanup);
                return flow_new(FLOW_ERROR);
            }
        }
        free(leaves);
        if (arm->guard != SOL_IR_NONE) {
            Flow guard = evaluate(interpreter, arm->guard);
            if (guard.kind != FLOW_VALUE) {
                cleanup_arm_slice(interpreter, arm->cleanup);
                sol_interpreter_value_free(subject);
                return guard;
            }
            if (guard.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
                sol_interpreter_value_free(&guard.value);
                cleanup_arm_slice(interpreter, arm->cleanup);
                sol_interpreter_value_free(subject);
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    arm->span, "match guard is not Bool");
                return flow_new(FLOW_ERROR);
            }
            bool holds = guard.value.as.boolean;
            sol_interpreter_value_free(&guard.value);
            if (!holds) {
                cleanup_arm_slice(interpreter, arm->cleanup);
                continue;
            }
        }
        sol_interpreter_value_free(subject);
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
static bool loop_value(Interpreter *interpreter, const SolIrLoopObligation *obligation,
    SolInterpreterValueKind kind, SolInterpreterValue *value) {
    Flow flow = evaluate(interpreter, obligation->expression);
    if (flow.kind == FLOW_ERROR) return false;
    if (flow.kind != FLOW_VALUE || flow.value.kind != kind) {
        sol_interpreter_value_free(&flow.value);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, obligation->span,
            "a loop clause did not produce a value of its type");
        return false;
    }
    *value = flow.value;
    return true;
}

static bool loop_invariants_hold(Interpreter *interpreter, const SolIrStatement *loop) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < loop->loop_obligations.count; ++index) {
        const SolIrLoopObligation *obligation
            = &ir->loop_obligations[loop->loop_obligations.offset + index];
        if (obligation->kind != SOL_LOOP_OBLIGATION_INVARIANT_ENTRY) continue;
        SolInterpreterValue value;
        if (!loop_value(interpreter, obligation, SOL_INTERPRETER_VALUE_BOOL, &value)) {
            return false;
        }
        bool holds = value.as.boolean;
        sol_interpreter_value_free(&value);
        if (!holds) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_LOOP_INVARIANT_VIOLATION,
                obligation->span, "loop invariant was not satisfied");
            return false;
        }
    }
    return true;
}

/* `previous` is the measure when the body last began; `begun` says whether it has. */
static bool loop_measure_decreases(Interpreter *interpreter, const SolIrStatement *loop,
    int64_t *previous, bool *begun) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < loop->loop_obligations.count; ++index) {
        const SolIrLoopObligation *obligation
            = &ir->loop_obligations[loop->loop_obligations.offset + index];
        if (obligation->kind != SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE) continue;
        SolInterpreterValue value;
        if (!loop_value(interpreter, obligation, SOL_INTERPRETER_VALUE_INT64, &value)) {
            return false;
        }
        int64_t measure = value.as.integer;
        sol_interpreter_value_free(&value);
        if (*begun && *previous < 0) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION,
                obligation->span, "decreases measure was negative");
            return false;
        }
        if (*begun && measure >= *previous) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION,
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
   checked again, as its construction does. */
static Flow evaluate_record_update(Interpreter *interpreter,
    const SolIrExpression *expression) {
    const SolIr *ir = interpreter->request->ir;
    Flow output = evaluate(interpreter, expression->as.record.base);
    if (output.kind != FLOW_VALUE) return output;
    SolIrSlice fields = ir->definitions[expression->as.record.definition].fields;
    SolInterpreterValue *record = &output.value;
    if (expression->as.record.wrapper != SOL_IR_NONE) {
        record = output.value.kind == SOL_INTERPRETER_VALUE_DISTINCT
            ? output.value.as.distinct.value : NULL;
    }
    if (record == NULL || record->kind != SOL_INTERPRETER_VALUE_RECORD
        || record->as.aggregate.field_count != fields.count) {
        sol_interpreter_value_free(&output.value);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
            expression->span, "record update base runtime type is invalid");
        return flow_new(FLOW_ERROR);
    }
    for (size_t index = 0; index < expression->as.record.fields.count; ++index) {
        const SolIrOperand *operand
            = &ir->operands[expression->as.record.fields.offset + index];
        Flow field = evaluate(interpreter, operand->value);
        if (field.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&output.value);
            return field;
        }
        SolInterpreterValue *slot
            = &record->as.aggregate.fields[operand->formal - fields.offset];
        sol_interpreter_value_free(slot);
        *slot = field.value;
    }
    Flow failure = flow_new(FLOW_ERROR);
    bool failed = false;
    if ((expression->as.record.wrapper != SOL_IR_NONE
            && !check_refinement(interpreter, expression->as.record.wrapper,
                expression->type, expression->span, record, false, &failure, &failed))
        || !new_value(interpreter, expression->span)) {
        sol_interpreter_value_free(&output.value);
        return flow_new(FLOW_ERROR);
    }
    return output;
}

static Flow evaluate_block(Interpreter *interpreter,
    const SolIrExpression *expression) {
    Flow last = flow_new(FLOW_VALUE);
    sol_interpreter_value_unit(&last.value);
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < expression->as.block.statements.count; ++index) {
        const SolIrStatement *statement = &ir->statements[ir->statement_ids[
            expression->as.block.statements.offset + index
        ]];
        if (statement->kind == SOL_IR_STATEMENT_PANIC) {
            Flow message = evaluate(interpreter, statement->expression);
            if (message.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return message;
            }
            if (message.value.kind != SOL_INTERPRETER_VALUE_TEXT) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    statement->span, "panic message is not Text");
            } else {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_PANIC, statement->span,
                    "%s", message.value.as.text.bytes);
            }
            sol_interpreter_value_free(&message.value);
            sol_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(FLOW_ERROR);
        }
        if (statement->kind == SOL_IR_STATEMENT_FAIL) {
            Flow error = evaluate(interpreter, statement->expression);
            sol_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            if (error.kind != FLOW_VALUE) return error;
            error.kind = FLOW_FAIL;
            error.error_type = ir->expressions[statement->expression].type;
            error.fail_span = statement->span;
            error.failed_call = NULL;
            return error;
        }
        if (statement->kind == SOL_IR_STATEMENT_UNREACHABLE) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_REACHED_UNREACHABLE,
                statement->span, "execution reached an unreachable statement");
            sol_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(FLOW_ERROR);
        }
        if (statement->kind == SOL_IR_STATEMENT_REQUIRE) {
            Flow condition = evaluate(interpreter, statement->condition);
            if (condition.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return condition;
            }
            if (condition.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
                sol_interpreter_value_free(&condition.value);
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    statement->span, "require condition is not Bool");
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            bool required = condition.value.as.boolean;
            sol_interpreter_value_free(&condition.value);
            if (!required) {
                Flow fallback = evaluate(interpreter, statement->expression);
                if (fallback.kind == FLOW_VALUE) {
                    sol_interpreter_value_free(&fallback.value);
                    sol_interpreter_fail(interpreter,
                        SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED,
                        statement->span,
                        "require fallback returned a value instead of terminating");
                    fallback = flow_new(FLOW_ERROR);
                }
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return fallback;
            }
            sol_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            sol_interpreter_value_unit(&last.value);
            continue;
        }
        if (statement->kind == SOL_IR_STATEMENT_BREAK
            || statement->kind == SOL_IR_STATEMENT_CONTINUE) {
            sol_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return flow_new(statement->kind == SOL_IR_STATEMENT_BREAK
                ? FLOW_BREAK : FLOW_CONTINUE);
        }
        if (statement->kind == SOL_IR_STATEMENT_LOOP
            || statement->kind == SOL_IR_STATEMENT_WHILE) {
            Flow loop = flow_new(FLOW_VALUE);
            sol_interpreter_value_unit(&loop.value);
            int64_t measure = 0;
            bool begun = false;
            for (;;) {
                if (!loop_invariants_hold(interpreter, statement)) {
                    sol_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_ERROR);
                    break;
                }
                if (statement->kind == SOL_IR_STATEMENT_WHILE) {
                    sol_interpreter_value_free(&loop.value);
                    loop = evaluate(interpreter, statement->condition);
                    if (loop.kind == FLOW_BREAK) {
                        sol_interpreter_value_free(&loop.value);
                        loop = flow_new(FLOW_VALUE);
                        sol_interpreter_value_unit(&loop.value);
                        break;
                    }
                    if (loop.kind == FLOW_CONTINUE) {
                        sol_interpreter_value_free(&loop.value);
                        loop = flow_new(FLOW_VALUE);
                        sol_interpreter_value_unit(&loop.value);
                        continue;
                    }
                    if (loop.kind != FLOW_VALUE) break;
                    if (loop.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
                        sol_interpreter_value_free(&loop.value);
                        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                            statement->span, "while condition is not Bool");
                        loop = flow_new(FLOW_ERROR);
                        break;
                    }
                    bool condition = loop.value.as.boolean;
                    sol_interpreter_value_free(&loop.value);
                    if (!condition) {
                        loop = flow_new(FLOW_VALUE);
                        sol_interpreter_value_unit(&loop.value);
                        break;
                    }
                } else {
                    sol_interpreter_value_free(&loop.value);
                }
                if (!loop_measure_decreases(interpreter, statement, &measure, &begun)) {
                    loop = flow_new(FLOW_ERROR);
                    break;
                }
                loop = evaluate(interpreter, statement->expression);
                if (loop.kind == FLOW_BREAK) {
                    sol_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_VALUE);
                    sol_interpreter_value_unit(&loop.value);
                    break;
                }
                if (loop.kind == FLOW_CONTINUE || loop.kind == FLOW_VALUE) {
                    sol_interpreter_value_free(&loop.value);
                    loop = flow_new(FLOW_VALUE);
                    sol_interpreter_value_unit(&loop.value);
                    continue;
                }
                break;
            }
            if (loop.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return loop;
            }
            sol_interpreter_value_free(&loop.value);
            sol_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            sol_interpreter_value_unit(&last.value);
            continue;
        }
        /* An assignment stores its value itself and yields unit. */
        Flow value = statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            ? sol_interpreter_assign(interpreter, statement)
            : evaluate(interpreter, statement->expression);
        if (value.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&last.value);
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return value;
        }
        if (statement->kind == SOL_IR_STATEMENT_RETURN) {
            sol_interpreter_value_free(&last.value);
            value.kind = FLOW_RETURN;
            cleanup_slice(interpreter, expression->as.block.cleanup);
            return value;
        }
        if (statement->kind == SOL_IR_STATEMENT_LET) {
            if (!bind_local(interpreter, interpreter->frame, statement->local,
                &value.value, statement->span)) {
                sol_interpreter_value_free(&value.value);
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            sol_interpreter_value_free(&value.value);
            sol_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            sol_interpreter_value_unit(&last.value);
        } else {
            sol_interpreter_value_free(&last.value);
            last = value;
        }
    }
    cleanup_slice(interpreter, expression->as.block.cleanup);
    return last;
}

static Flow evaluate(Interpreter *interpreter, SolIrExpressionId expression_id) {
    const SolIr *ir = interpreter->request->ir;
    if (expression_id >= ir->expression_count) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, (SolSpan){0},
            "expression is out of range");
        return flow_new(FLOW_ERROR);
    }
    const SolIrExpression *expression = &ir->expressions[expression_id];
    if (!consume(interpreter, &interpreter->result->used.steps,
        interpreter->request->limits.steps, SOL_INTERPRETER_STEP_LIMIT,
        expression->span, "step")) return flow_new(FLOW_ERROR);
    if (interpreter->request->stack_bytes != 0) {
        uintptr_t position = stack_position();
        uintptr_t used = position < interpreter->stack_base
            ? interpreter->stack_base - position : position - interpreter->stack_base;
        if (used > interpreter->request->stack_bytes) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, expression->span,
                "call stack budget exceeded");
            return flow_new(FLOW_ERROR);
        }
    }
    Flow output = flow_new(FLOW_VALUE);
    switch (expression->kind) {
        case SOL_IR_EXPR_INTEGER:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            sol_interpreter_value_int64(&output.value, expression->as.integer);
            return output;
        case SOL_IR_EXPR_BOOL:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            sol_interpreter_value_bool(&output.value, expression->as.boolean);
            return output;
        case SOL_IR_EXPR_STRING:
            if (strlen(expression->as.string) > interpreter->request->limits.text_bytes
                    - interpreter->result->used.text_bytes) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TEXT_LIMIT, expression->span,
                    "text byte limit exceeded");
                return flow_new(FLOW_ERROR);
            }
            if (!new_value(interpreter, expression->span)
                || !sol_interpreter_value_text(&output.value, expression->as.string,
                    strlen(expression->as.string))) return flow_new(FLOW_ERROR);
            interpreter->result->used.text_bytes += strlen(expression->as.string);
            return output;
        case SOL_IR_EXPR_UNIT:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            sol_interpreter_value_unit(&output.value);
            return output;
        case SOL_IR_EXPR_PLACE: {
            const SolIrPlace *place = &ir->places[expression->as.place];
            if (sol_interpreter_place_indexed(ir, place)) {
                return sol_interpreter_read_indexed(interpreter, expression, place);
            }
            size_t projection_steps = place->projections.count;
            if (place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY) {
                --projection_steps;
            }
            for (size_t index = 0; index < projection_steps; ++index) {
                SolSpan step_span = index + 1 < place->projections.count
                    ? ir->projections[place->projections.offset
                        + place->projections.count - index - 2].span
                    : place->root_span;
                if (!consume(interpreter, &interpreter->result->used.steps,
                    interpreter->request->limits.steps, SOL_INTERPRETER_STEP_LIMIT,
                    step_span, "step")) return flow_new(FLOW_ERROR);
            }
            if (place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY) {
                output = evaluate(interpreter, place->temporary);
                if (output.kind != FLOW_VALUE) return output;
                for (size_t index = 0; index < place->projections.count; ++index) {
                    const SolIrProjection *projection
                        = &ir->projections[place->projections.offset + index];
                    SolInterpreterValue *slot = place_field(interpreter,
                        &output.value, projection);
                    if (slot == NULL || slot->kind == SOL_INTERPRETER_VALUE_INVALID) {
                        sol_interpreter_value_free(&output.value);
                        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                            projection->span, "field projection base is invalid");
                        return flow_new(FLOW_ERROR);
                    }
                    SolInterpreterValue selected = *slot;
                    sol_interpreter_value_init(slot);
                    sol_interpreter_value_free(&output.value);
                    output.value = selected;
                }
                return output;
            } else {
                Frame *owner = NULL;
                SolInterpreterValue *value = place->projections.count == 0
                    ? lookup_local(interpreter, place->local, &owner)
                    : local_place_slot(interpreter, place, &owner);
                bool move = expression->local_use == SOL_IR_LOCAL_USE_MOVE;
                bool copied = value != NULL && !move
                    && clone_runtime(interpreter, place->root_span, &output.value, value);
                if (value != NULL && move) {
                    output.value = *value;
                    sol_interpreter_value_init(value);
                    if (place->projections.count == 0) owner->bound[place->local] = false;
                    copied = true;
                }
                if (!copied) {
                    if (value == NULL) sol_interpreter_fail(interpreter,
                        SOL_INTERPRETER_INTERNAL_INVARIANT, place->root_span,
                        "local is not bound in the active frame");
                    return flow_new(FLOW_ERROR);
                }
                return output;
            }
        }
        case SOL_IR_EXPR_DEFINITION: {
            SolIrDefinitionId definition = expression->as.definition;
            if (definition >= ir->definition_count
                || ir->definitions[definition].kind != SOL_IR_DEFINITION_FUNCTION
                || ir->definitions[definition].callable >= ir->callable_count) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "definition is not an executable function");
                return flow_new(FLOW_ERROR);
            }
            SolIrCallableId callable = ir->definitions[definition].callable;
            if (ir->callables[callable].kind != SOL_IR_CALLABLE_FUNCTION
                || ir->callables[callable].owner != definition
                || ir->callables[callable].generic_parameters.count != 0
                || ir->callables[callable].effect_parameters.count != 0) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                    expression->span,
                    "generic functions cannot become runtime function values");
                return flow_new(FLOW_ERROR);
            }
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            output.value.kind = SOL_INTERPRETER_VALUE_FUNCTION;
            output.value.as.callable.callable = callable;
            return output;
        }
        case SOL_IR_EXPR_BOUND_OPERATION: {
            Flow receiver = evaluate(interpreter, expression->as.operation.receiver);
            if (receiver.kind != FLOW_VALUE) return receiver;
            bool capability = capability_value_valid(ir, &receiver.value, 0)
                && expression->as.operation.callable < ir->callable_count
                && ir->callables[expression->as.operation.callable].kind
                    == SOL_IR_CALLABLE_CAPABILITY
                && ir->callables[expression->as.operation.callable].owner
                    == receiver.value.as.capability.definition;
            if (!capability || !new_value(interpreter, expression->span)) {
                sol_interpreter_value_free(&receiver.value);
                if (!capability) sol_interpreter_fail(
                    interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
                    "bound operation receiver is not a capability");
                return flow_new(FLOW_ERROR);
            }
            output.value.kind = SOL_INTERPRETER_VALUE_BOUND_OPERATION;
            output.value.as.callable.callable = expression->as.operation.callable;
            output.value.as.callable.receiver = malloc(sizeof(*output.value.as.callable.receiver));
            if (output.value.as.callable.receiver == NULL) {
                sol_interpreter_value_free(&receiver.value);
                return flow_new(FLOW_ERROR);
            }
            *output.value.as.callable.receiver = receiver.value;
            return output;
        }
        case SOL_IR_EXPR_UNARY: {
            Flow operand = evaluate(interpreter, expression->as.unary.operand);
            if (operand.kind != FLOW_VALUE) return operand;
            if (!new_value(interpreter, expression->span)) {
                sol_interpreter_value_free(&operand.value);
                return flow_new(FLOW_ERROR);
            }
            if (expression->as.unary.operator_kind == SOL_TOKEN_BANG
                && operand.value.kind == SOL_INTERPRETER_VALUE_BOOL) {
                sol_interpreter_value_bool(&output.value, !operand.value.as.boolean);
            } else if (expression->as.unary.operator_kind == SOL_TOKEN_MINUS
                && operand.value.kind == SOL_INTERPRETER_VALUE_INT64) {
                if (operand.value.as.integer == INT64_MIN) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTEGER_OVERFLOW,
                        expression->span, overflow_message);
                    output.kind = FLOW_ERROR;
                } else {
                    sol_interpreter_value_int64(&output.value, -operand.value.as.integer);
                }
            } else {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "unary operand runtime type is invalid");
                output.kind = FLOW_ERROR;
            }
            sol_interpreter_value_free(&operand.value);
            return output;
        }
        case SOL_IR_EXPR_BINARY: return evaluate_binary(interpreter, expression);
        case SOL_IR_EXPR_CALL: return evaluate_call(interpreter, expression);
        case SOL_IR_EXPR_RECORD: {
            if (expression->as.record.base != SOL_IR_NONE) {
                return evaluate_record_update(interpreter, expression);
            }
            size_t count = expression->as.record.fields.count;
            SolInterpreterValue *fields = count == 0 ? NULL : calloc(count, sizeof(*fields));
            if (count != 0 && fields == NULL) return flow_new(FLOW_ERROR);
            for (size_t index = 0; index < count; ++index) {
                Flow field = evaluate(interpreter, ir->operands[
                    expression->as.record.fields.offset + index
                ].value);
                if (field.kind != FLOW_VALUE) {
                    free_values(fields, index);
                    return field;
                }
                fields[index] = field.value;
            }
            if (!new_value(interpreter, expression->span)) {
                free_values(fields, count);
                return flow_new(FLOW_ERROR);
            }
            if (ir->definitions[expression->as.record.definition].kind
                == SOL_IR_DEFINITION_CAPABILITY) {
                if (count != 1 || fields[0].kind != SOL_INTERPRETER_VALUE_CAPABILITY) {
                    free_values(fields, count);
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                        expression->span, "capability wrapper source is invalid");
                    return flow_new(FLOW_ERROR);
                }
                output.value.kind = SOL_INTERPRETER_VALUE_CAPABILITY;
                output.value.as.capability.definition = expression->as.record.definition;
                output.value.as.capability.root = fields[0].as.capability.root;
                output.value.as.capability.source = malloc(
                    sizeof(*output.value.as.capability.source));
                if (output.value.as.capability.source == NULL) {
                    free_values(fields, count);
                    return flow_new(FLOW_ERROR);
                }
                *output.value.as.capability.source = fields[0];
                sol_interpreter_value_init(&fields[0]);
                free_values(fields, count);
            } else {
                output.value.kind = SOL_INTERPRETER_VALUE_RECORD;
                output.value.as.aggregate.definition = expression->as.record.definition;
                output.value.as.aggregate.variant = SOL_IR_NONE;
                output.value.as.aggregate.fields = fields;
                output.value.as.aggregate.field_count = count;
            }
            return output;
        }
        case SOL_IR_EXPR_TUPLE: {
            size_t count = expression->as.tuple.operands.count;
            SolInterpreterValue *elements = calloc(count, sizeof(*elements));
            if (elements == NULL) return flow_new(FLOW_ERROR);
            for (size_t index = 0; index < count; ++index) {
                Flow element = evaluate(interpreter, ir->operands[
                    expression->as.tuple.operands.offset + index].value);
                if (element.kind != FLOW_VALUE) {
                    free_values(elements, index);
                    return element;
                }
                elements[index] = element.value;
            }
            if (!new_value(interpreter, expression->span)) {
                free_values(elements, count);
                return flow_new(FLOW_ERROR);
            }
            output.value.kind = SOL_INTERPRETER_VALUE_TUPLE;
            output.value.as.aggregate.definition = SOL_IR_NONE;
            output.value.as.aggregate.variant = SOL_IR_NONE;
            output.value.as.aggregate.fields = elements;
            output.value.as.aggregate.field_count = count;
            return output;
        }
        case SOL_IR_EXPR_VARIANT:
            if (!new_value(interpreter, expression->span)) return flow_new(FLOW_ERROR);
            output.value.kind = SOL_INTERPRETER_VALUE_ENUM;
            output.value.as.aggregate.definition
                = ir->variants[expression->as.variant.variant].owner;
            output.value.as.aggregate.variant = expression->as.variant.variant;
            return output;
        case SOL_IR_EXPR_IF: {
            Flow condition = evaluate(interpreter, expression->as.if_expr.condition);
            if (condition.kind != FLOW_VALUE) return condition;
            if (condition.value.kind != SOL_INTERPRETER_VALUE_BOOL) {
                sol_interpreter_value_free(&condition.value);
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "if condition is not Bool");
                return flow_new(FLOW_ERROR);
            }
            bool choice = condition.value.as.boolean;
            sol_interpreter_value_free(&condition.value);
            return evaluate(interpreter, choice ? expression->as.if_expr.then_branch
                : expression->as.if_expr.else_branch);
        }
        case SOL_IR_EXPR_MATCH: {
            Flow scrutinee = evaluate(interpreter, expression->as.match_expr.scrutinee);
            if (scrutinee.kind != FLOW_VALUE) return scrutinee;
            bool selected = false;
            Flow value = evaluate_arms(interpreter, expression->as.match_expr.arms,
                &scrutinee.value, SOL_IR_NONE, SOL_IR_NONE, false, &selected);
            if (selected) return value;
            sol_interpreter_value_free(&scrutinee.value);
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_NO_MATCH, expression->span,
                "match has no runtime arm");
            return flow_new(FLOW_ERROR);
        }
        case SOL_IR_EXPR_TRY: {
            /* A call that does not fail is the value of the `try`, unless
               an arm takes its result: then that arm produces the value. A
               failure of the call itself, not of evaluating its operands,
               goes to the first arm for its error type that matches it, and
               propagates when there is none. */
            interpreter->tried_call = &ir->expressions[expression->as.try_expr.call];
            Flow call = evaluate(interpreter, expression->as.try_expr.call);
            interpreter->tried_call = NULL;
            SolIrArmId success = expression->as.try_expr.success;
            bool selected = false;
            if (call.kind == FLOW_VALUE && success != SOL_IR_NONE) {
                Flow value = evaluate_arms(interpreter, expression->as.try_expr.arms,
                    &call.value, SOL_IR_NONE, success, true, &selected);
                if (selected) return value;
                sol_interpreter_value_free(&call.value);
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, expression->span,
                    "the recover arm for the call's result did not take it");
                return flow_new(FLOW_ERROR);
            }
            if (call.kind != FLOW_FAIL || expression->as.try_expr.arms.count == 0
                || call.failed_call != &ir->expressions[expression->as.try_expr.call]) {
                return call;
            }
            Flow value = evaluate_arms(interpreter, expression->as.try_expr.arms,
                &call.value, call.error_type, success, false, &selected);
            return selected ? value : call;
        }
        case SOL_IR_EXPR_BLOCK: return evaluate_block(interpreter, expression);
        case SOL_IR_EXPR_HANDLE: {
            Flow authority = evaluate(interpreter, expression->as.handler.authority);
            if (authority.kind != FLOW_VALUE) return authority;
            Flow provider = evaluate(interpreter, expression->as.handler.provider);
            if (provider.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&authority.value);
                return provider;
            }
            if (!capability_value_valid(ir, &authority.value, 0)
                || !capability_value_valid(ir, &provider.value, 0)
                || expression->as.handler.source >= ir->callable_count
                || expression->as.handler.provider_callable >= ir->callable_count
                || ir->callables[expression->as.handler.source].owner
                    != authority.value.as.capability.definition
                || ir->callables[expression->as.handler.provider_callable].owner
                    != provider.value.as.capability.definition) {
                sol_interpreter_value_free(&authority.value);
                sol_interpreter_value_free(&provider.value);
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "handler authority/provider domains are invalid");
                return flow_new(FLOW_ERROR);
            }
            Handler handler = {
                .parent = interpreter->handler,
                .source = expression->as.handler.source,
                .provider_callable = expression->as.handler.provider_callable,
                .effect_name = expression->as.handler.effect_name,
                .root = authority.value.as.capability.root,
                .provider = provider.value,
            };
            interpreter->handler = &handler;
            Flow body = evaluate(interpreter, expression->as.handler.body);
            interpreter->handler = handler.parent;
            sol_interpreter_value_free(&authority.value);
            sol_interpreter_value_free(&handler.provider);
            return body;
        }
        case SOL_IR_EXPR_RESULT:
            if (interpreter->frame == NULL
                || interpreter->frame->contract_obligation == NULL
                || interpreter->frame->contract_result == NULL
                || !clone_runtime(interpreter, expression->span, &output.value,
                    interpreter->frame->contract_result)) {
                if (interpreter->result->diagnostic.code == SOL_INTERPRETER_OK) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                        expression->span, "result is unavailable in this contract");
                }
                return flow_new(FLOW_ERROR);
            }
            return output;
        case SOL_IR_EXPR_SNAPSHOT_READ: {
            SolIrSnapshotId snapshot = expression->as.snapshot;
            if (interpreter->frame == NULL
                || interpreter->frame->contract_obligation == NULL
                || snapshot >= ir->snapshot_count
                || interpreter->frame->contract_snapshot_bound == NULL
                || !interpreter->frame->contract_snapshot_bound[snapshot]
                || ir->snapshots[snapshot].obligation
                    != interpreter->frame->contract_obligation->id
                || !clone_runtime(interpreter, expression->span, &output.value,
                    &interpreter->frame->contract_snapshots[snapshot])) {
                if (interpreter->result->diagnostic.code == SOL_INTERPRETER_OK) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                        expression->span, "old snapshot is unavailable in this contract");
                }
                return flow_new(FLOW_ERROR);
            }
            return output;
        }
        case SOL_IR_EXPR_REFINEMENT_SELF:
            if (interpreter->frame == NULL
                || interpreter->frame->contract_self == NULL
                || !clone_runtime(interpreter, expression->span, &output.value,
                    interpreter->frame->contract_self)) {
                if (interpreter->result->diagnostic.code == SOL_INTERPRETER_OK) {
                    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR,
                        expression->span,
                        "self is unavailable outside a refinement predicate");
                }
                return flow_new(FLOW_ERROR);
            }
            return output;
        case SOL_IR_EXPR_COLLECTION:
            return sol_interpreter_collection(interpreter, expression);
        case SOL_IR_EXPR_ITERATION:
            return sol_interpreter_iteration(interpreter, expression);
        case SOL_IR_EXPR_COMPILE_TIME_HEAD:
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, expression->span,
                "contract-only or compile-time expression reached an ordinary body");
            return flow_new(FLOW_ERROR);
    }
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, expression->span,
        "unknown expression kind");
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
    const SolInterpreterValue *value;
    const char *text;
} RenderItem;

static void render_later(Rendering *out, SolValueWalk *walk,
    const SolInterpreterValue *value, const char *text) {
    RenderItem item = {value, text};
    if (!sol_value_walk_push(walk, &item)) out->failed = true;
}

/* Pushes the items of a sequence last to first, so they come out in order,
   each but the first after `separator`; with a `between`, an item is a pair. */
static void render_items_later(Rendering *out, SolValueWalk *walk,
    const SolInterpreterValue *values, size_t count, size_t stride,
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
static void render_node(const SolIr *ir, const SolInterpreterValue *value,
    Rendering *out, SolValueWalk *walk) {
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INT64: {
            char digits[32];
            snprintf(digits, sizeof(digits), "%lld", (long long)value->as.integer);
            render_text(out, digits);
            return;
        }
        case SOL_INTERPRETER_VALUE_BOOL:
            render_text(out, value->as.boolean ? "true" : "false");
            return;
        case SOL_INTERPRETER_VALUE_UNIT:
            render_text(out, "()");
            return;
        case SOL_INTERPRETER_VALUE_TEXT:
            render_text(out, "\"");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte = value->as.text.bytes[index];
                const char *escape = byte == '"' ? "\\\"" : byte == '\\' ? "\\\\"
                    : byte == '\n' ? "\\n" : byte == '\r' ? "\\r"
                    : byte == '\t' ? "\\t" : NULL;
                if (escape != NULL) render_text(out, escape);
                else render_bytes(out, &byte, 1);
            }
            render_text(out, "\"");
            return;
        case SOL_INTERPRETER_VALUE_TUPLE:
            render_text(out, "(");
            render_later(out, walk, NULL, ")");
            render_items_later(out, walk, value->as.aggregate.fields,
                value->as.aggregate.field_count, 1, NULL, ", ");
            return;
        case SOL_INTERPRETER_VALUE_RECORD: {
            if (value->as.aggregate.definition >= ir->definition_count) return;
            const SolIrDefinition *definition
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
        case SOL_INTERPRETER_VALUE_ENUM:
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
        case SOL_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.definition >= ir->definition_count) return;
            render_text(out, ir->definitions[value->as.distinct.definition].name);
            render_text(out, "(");
            render_later(out, walk, NULL, ")");
            if (value->as.distinct.value != NULL) {
                render_later(out, walk, value->as.distinct.value, NULL);
            }
            return;
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            /* As written in source: `[a, b]`, `[k: v]`, `[]` and `[:]`. */
            bool map = value->kind == SOL_INTERPRETER_VALUE_MAP;
            const SolInterpreterCollection *collection = value->as.collection;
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
static void render_error(const SolIr *ir, const SolInterpreterValue *value,
    Rendering *out) {
    SolValueWalk walk = {.size = sizeof(RenderItem)};
    RenderItem item = {value, NULL};
    do {
        if (item.text != NULL) render_text(out, item.text);
        else if (item.value != NULL) render_node(ir, item.value, out, &walk);
    } while (!out->failed && sol_value_walk_pop(&walk, &item));
    sol_value_walk_free(&walk);
}

char *sol_interpreter_value_render(const SolIr *ir, const SolInterpreterValue *value,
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

Flow sol_interpreter_evaluate(Interpreter *interpreter, SolIrExpressionId expression) {
    return evaluate(interpreter, expression);
}

Flow sol_interpreter_flow(FlowKind kind) {
    return flow_new(kind);
}

bool sol_interpreter_clone(Interpreter *interpreter, SolSpan span,
    SolInterpreterValue *destination, const SolInterpreterValue *source) {
    return clone_runtime(interpreter, span, destination, source);
}

SolInterpreterValue *sol_interpreter_local(Interpreter *interpreter, SolIrLocalId local) {
    return lookup_local(interpreter, local, NULL);
}

SolInterpreterValue *sol_interpreter_place_part(Interpreter *interpreter,
    SolInterpreterValue *base, const SolIrProjection *projection) {
    return place_field(interpreter, base, projection);
}

bool sol_interpreter_update_place(Interpreter *interpreter, const SolIrPlace *place,
    SolInterpreterValue *value, SolSpan span) {
    return update_place(interpreter, place, value, span);
}

bool sol_interpreter_charge_place(Interpreter *interpreter, const SolIrPlace *place,
    SolSpan span) {
    return charge_place_update(interpreter, place, span);
}

bool sol_interpreter_compound_integer(Interpreter *interpreter, SolTokenKind operator_kind,
    int64_t left, int64_t right, SolSpan span, int64_t *result) {
    return compound_integer(interpreter, operator_kind, left, right, span, result);
}

int sol_interpreter_match(Interpreter *interpreter, SolIrPatternId pattern,
    const SolInterpreterValue *value, const SolInterpreterValue **leaves,
    size_t *leaf_count, size_t leaf_capacity) {
    return match_pattern(interpreter, pattern, value, leaves, leaf_count, leaf_capacity, 0);
}

bool sol_interpreter_bind(Interpreter *interpreter, SolIrLocalId local,
    const SolInterpreterValue *value, SolSpan span) {
    return bind_local(interpreter, interpreter->frame, local, value, span);
}

void sol_interpreter_unbind(Interpreter *interpreter, SolIrSlice cleanup) {
    cleanup_arm_slice(interpreter, cleanup);
}

static SolInterpreterLimits default_limits(void) {
    return (SolInterpreterLimits){
        .steps = 100000,
        .call_depth = 128,
        .value_nodes = 100000,
        .text_bytes = 1024 * 1024,
        .host_calls = 10000,
    };
}

static bool sol_interpret_impl(
    const SolInterpreterRequest *request,
    SolInterpreterResult *result,
    bool validate_ir
) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (request == NULL || request->ir == NULL) {
        result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
        sol_interpreter_diagnostic_message(&result->diagnostic,
            "interpreter request and owning IR are required");
        return false;
    }
    SolInterpreterRequest normalized = *request;
    SolInterpreterLimits zero = {0};
    if (memcmp(&normalized.limits, &zero, sizeof(zero)) == 0) {
        normalized.limits = default_limits();
    }
    Interpreter interpreter = {
        .request = &normalized, .result = result, .stack_base = stack_position(),
    };
    if (validate_ir) {
        SolDiagnostics diagnostics;
        sol_diagnostics_init(&diagnostics);
        bool valid = sol_ir_validate(request->ir, &diagnostics);
        sol_diagnostics_free(&diagnostics);
        if (!valid) {
            sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_IR, (SolSpan){0},
                "interpreter input IR failed validation");
            return false;
        }
    }
    SolIrCallableId callable = request->callable;
    bool selected_definition = callable == SOL_IR_NONE;
    if (callable == SOL_IR_NONE) {
        if (request->definition >= request->ir->definition_count) {
            sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                (SolSpan){0}, "request selects no valid callable or definition");
            return false;
        }
        callable = request->ir->definitions[request->definition].callable;
    }
    if (callable >= request->ir->callable_count
        || (request->argument_count != 0 && request->arguments == NULL)
        || (request->type_argument_count != 0 && request->type_arguments == NULL)
        || (request->evidence.count != 0 && request->evidence.items == NULL)) {
        sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
            (SolSpan){0}, "request argument or callable domain is malformed");
        return false;
    }
    SolIrCallableKind kind = request->ir->callables[callable].kind;
    if (selected_definition) {
        const SolIrDefinition *definition
            = &request->ir->definitions[request->definition];
        SolIrDefinitionKind expected = request->test_entry
            ? SOL_IR_DEFINITION_TEST : SOL_IR_DEFINITION_FUNCTION;
        if (definition->kind != expected
            || request->ir->callables[callable].owner != request->definition) {
            sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                (SolSpan){0}, "definition does not own the requested entry kind");
            return false;
        }
    }
    if ((!request->test_entry && kind != SOL_IR_CALLABLE_FUNCTION)
        || (request->test_entry && kind != SOL_IR_CALLABLE_TEST)) {
        sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
            (SolSpan){0}, request->test_entry
                ? "test request must select a test callable"
                : "request must select a free-function callable");
        return false;
    }
    const SolIrCallable *entry = &request->ir->callables[callable];
    for (size_t index = 0; index < entry->parameters.count; ++index) {
        SolIrLocalId local = request->ir->roots[entry->parameters.offset + index];
        if (request->ir->locals[local].access == SOL_ACCESS_EXCLUSIVE
            && request->argument_writebacks == NULL) {
            sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                entry->span,
                "top-level exclusive parameters require a mutable argument ABI");
            return false;
        }
    }
    Flow flow = invoke(&interpreter, callable, NULL, request->arguments,
        request->argument_count, request->type_arguments, request->type_argument_count,
        request->evidence.items, request->evidence.count, NULL,
        request->argument_writebacks, request->ir->callables[callable].span);
    if (flow.kind == FLOW_ERROR) {
        if (result->diagnostic.code == SOL_INTERPRETER_OK) {
            sol_interpreter_fail(&interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
                request->ir->callables[callable].span,
                "execution failed without a more specific diagnostic");
        }
        return false;
    }
    if (flow.kind == FLOW_FAIL) {
        /* Nothing recovered the failure: the run ends with it. */
        size_t length = 0;
        char *rendered = sol_interpreter_value_render(request->ir, &flow.value, &length);
        sol_interpreter_fail(&interpreter, SOL_INTERPRETER_UNHANDLED_FAILURE, flow.fail_span,
            "unhandled failure: %s", rendered == NULL ? no_memory_message : rendered);
        free(rendered);
        result->value = flow.value;
        return false;
    }
    result->value = flow.value;
    return true;
}

bool sol_interpret(const SolInterpreterRequest *request, SolInterpreterResult *result) {
    return sol_interpret_impl(request, result, true);
}

bool sol_validated_ir_interpret(
    const SolValidatedIr *validated,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
) {
    if (validated == NULL || request == NULL) {
        return sol_interpret_impl(NULL, result, false);
    }
    if (result == NULL) return false;
    if (request->host_operation != NULL || request->host_allows != NULL) {
        sol_interpreter_result_init(result);
        result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
        sol_interpreter_diagnostic_message(&result->diagnostic,
            "validated IR handles do not expose raw IR host callbacks; use a host registry");
        return false;
    }
    SolInterpreterRequest private_request = *request;
    private_request.ir = &validated->ir;
    return sol_interpret_impl(&private_request, result, false);
}

bool sol_validated_ir_interpret_function(
    const SolValidatedIr *validated,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
) {
    if (validated == NULL || request == NULL || result == NULL
        || request->host_operation != NULL || request->host_allows != NULL) return false;
    SolInterpreterRequest private_request = *request;
    private_request.ir = &validated->ir;
    return sol_interpret_impl(&private_request, result, false);
}

bool sol_validated_ir_refinement_holds(
    const SolValidatedIr *validated,
    SolIrDefinitionId definition,
    const SolInterpreterValue *value,
    const SolInterpreterRequest *budget,
    SolInterpreterResult *result
) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (validated == NULL || value == NULL
        || definition >= validated->ir.definition_count
        || validated->ir.definitions[definition].kind != SOL_IR_DEFINITION_REFINED
        || validated->ir.definitions[definition].generic_parameters.count != 0
        || validated->ir.definitions[definition].declared_type
            >= validated->ir.type_count) {
        result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
        return false;
    }
    SolInterpreterRequest request = {.ir = &validated->ir, .limits = default_limits()};
    if (budget != NULL) {
        request.limits = budget->limits;
        request.stack_bytes = budget->stack_bytes;
    }
    Interpreter interpreter = {
        .request = &request, .result = result, .stack_base = stack_position(),
    };
    const SolIrDefinition *refined = &validated->ir.definitions[definition];
    Flow failure = flow_new(FLOW_ERROR);
    bool failed = false;
    return check_refinement(&interpreter, definition, refined->declared_type,
        refined->span, value, false, &failure, &failed);
}

static const SolHostGrant *host_registry_grant(
    const SolHostRegistry *registry,
    void *root,
    SolIrCallableId callable
) {
    size_t parameter = SIZE_MAX;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (root == &registry->roots[index]) {
            parameter = index;
            break;
        }
    }
    if (parameter == SIZE_MAX) return NULL;
    for (size_t index = 0; index < registry->grant_count; ++index) {
        if (registry->grants[index].parameter == parameter
            && registry->grants[index].callable == callable) return &registry->grants[index];
    }
    return NULL;
}

typedef struct {
    const SolHostRegistry *registry;
    SolInterpreterValue pending_result;
    bool has_pending_result;
} SolHostExecution;

static void host_value_view_free(SolHostValue *value) {
    if (value == NULL) return;
    if (value->kind == SOL_HOST_VALUE_OPTION && value->as.option.value != NULL) {
        host_value_view_free((SolHostValue *)value->as.option.value);
        free((SolHostValue *)value->as.option.value);
    }
    memset(value, 0, sizeof(*value));
}

static bool host_value_view_child(
    const SolIr *ir,
    const SolInterpreterValue *source,
    SolHostValue *output,
    size_t depth
);

/* A host sees the prelude's Option<T> as SOL_HOST_VALUE_OPTION. */
static bool host_value_view(
    const SolIr *ir,
    const SolInterpreterValue *source,
    SolHostValue *output,
    size_t depth
) {
    if (source == NULL || output == NULL || depth >= 256) return false;
    memset(output, 0, sizeof(*output));
    switch (source->kind) {
        case SOL_INTERPRETER_VALUE_INT64:
            output->kind = SOL_HOST_VALUE_INT64;
            output->as.integer = source->as.integer;
            return true;
        case SOL_INTERPRETER_VALUE_BOOL:
            output->kind = SOL_HOST_VALUE_BOOL;
            output->as.boolean = source->as.boolean;
            return true;
        case SOL_INTERPRETER_VALUE_TEXT:
            output->kind = SOL_HOST_VALUE_TEXT;
            output->as.text.bytes = source->as.text.bytes;
            output->as.text.length = source->as.text.length;
            return true;
        case SOL_INTERPRETER_VALUE_UNIT:
            output->kind = SOL_HOST_VALUE_UNIT;
            return true;
        case SOL_INTERPRETER_VALUE_ENUM: {
            SolIrOption option;
            if (!sol_ir_prelude_option(ir, &option)
                || source->as.aggregate.definition != option.definition) return false;
            output->kind = SOL_HOST_VALUE_OPTION;
            if (source->as.aggregate.variant == option.none) {
                return source->as.aggregate.field_count == 0;
            }
            return source->as.aggregate.variant == option.some
                && source->as.aggregate.field_count == 1
                && host_value_view_child(
                    ir, &source->as.aggregate.fields[0], output, depth);
        }
        default:
            return false;
    }
}

static bool host_value_view_child(
    const SolIr *ir,
    const SolInterpreterValue *source,
    SolHostValue *output,
    size_t depth
) {
    output->as.option.value = calloc(1, sizeof(*output->as.option.value));
    if (output->as.option.value == NULL
        || !host_value_view(ir, source,
            (SolHostValue *)output->as.option.value, depth + 1)) {
        host_value_view_free(output);
        return false;
    }
    return true;
}

static bool host_value_result(
    const SolIr *ir,
    SolIrTypeId type_id,
    const SolHostValue *source,
    SolInterpreterValue *output,
    size_t depth
) {
    static char empty_text;
    if (type_id >= ir->type_count || source == NULL || output == NULL
        || depth > ir->type_count) return false;
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
            if (source->kind != SOL_HOST_VALUE_INT64) return false;
            output->kind = SOL_INTERPRETER_VALUE_INT64;
            output->as.integer = source->as.integer;
            return true;
        case SOL_IR_TYPE_BOOL:
            if (source->kind != SOL_HOST_VALUE_BOOL) return false;
            output->kind = SOL_INTERPRETER_VALUE_BOOL;
            output->as.boolean = source->as.boolean;
            return true;
        case SOL_IR_TYPE_TEXT:
            if (source->kind != SOL_HOST_VALUE_TEXT
                || (source->as.text.length != 0 && source->as.text.bytes == NULL)) return false;
            output->kind = SOL_INTERPRETER_VALUE_TEXT;
            output->as.text.bytes = source->as.text.bytes == NULL
                ? &empty_text : (char *)source->as.text.bytes;
            output->as.text.length = source->as.text.length;
            return true;
        case SOL_IR_TYPE_UNIT:
            if (source->kind != SOL_HOST_VALUE_UNIT) return false;
            output->kind = SOL_INTERPRETER_VALUE_UNIT;
            return true;
        case SOL_IR_TYPE_NOMINAL: {
            SolIrOption option;
            SolIrTypeId payload = SOL_IR_NONE;
            if (!sol_ir_prelude_option(ir, &option)
                || !sol_ir_type_option_payload(ir, type_id, &payload)
                || source->kind != SOL_HOST_VALUE_OPTION) {
                return false;
            }
            output->kind = SOL_INTERPRETER_VALUE_ENUM;
            output->as.aggregate.definition = option.definition;
            output->as.aggregate.variant = source->as.option.value == NULL
                ? option.none : option.some;
            if (source->as.option.value == NULL) return true;
            output->as.aggregate.fields = calloc(1, sizeof(*output->as.aggregate.fields));
            if (output->as.aggregate.fields == NULL) return false;
            output->as.aggregate.field_count = 1;
            return host_value_result(ir, payload, source->as.option.value,
                &output->as.aggregate.fields[0], depth + 1);
        }
        default:
            return false;
    }
}

/* Releases the containers of a converted host result; its text is the host's. */
static void host_borrowed_result_free(SolInterpreterValue *value) {
    if (value == NULL) return;
    if (value->kind == SOL_INTERPRETER_VALUE_ENUM) {
        for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
            host_borrowed_result_free(&value->as.aggregate.fields[index]);
        }
        free(value->as.aggregate.fields);
    }
    sol_interpreter_value_init(value);
}

static bool host_registry_allows(
    void *context,
    const SolIr *ir,
    SolIrCallableId operation,
    void *root
) {
    const SolHostExecution *execution = context;
    const SolHostRegistry *registry = execution == NULL ? NULL : execution->registry;
    return registry != NULL && ir == &registry->validated->ir
        && host_registry_grant(registry, root, operation) != NULL;
}

static bool host_registry_dispatch(
    void *context,
    const SolIr *ir,
    SolIrCallableId operation,
    void *root,
    const SolInterpreterValue *private_source,
    const SolInterpreterValue *arguments,
    size_t argument_count,
    SolInterpreterValue *result,
    SolInterpreterHostFailure *failure
) {
    SolHostExecution *execution = context;
    const SolHostRegistry *registry = execution == NULL ? NULL : execution->registry;
    const SolHostGrant *grant = registry == NULL || ir != &registry->validated->ir
        || private_source != NULL
        ? NULL : host_registry_grant(registry, root, operation);
    if (grant == NULL) return false;
    if (execution->has_pending_result) {
        host_borrowed_result_free(&execution->pending_result);
        execution->has_pending_result = false;
    }
    SolHostValue *views = argument_count == 0
        ? NULL : calloc(argument_count, sizeof(*views));
    if (views == NULL && argument_count != 0) return false;
    bool valid = true;
    for (size_t index = 0; index < argument_count; ++index) {
        if (!host_value_view(ir, &arguments[index], &views[index], 0)) {
            valid = false;
            break;
        }
    }
    SolHostValue host_result = {0};
    bool succeeded = valid && grant->callback(
        grant->context, views, argument_count, &host_result, failure);
    bool converted = false;
    if (succeeded) {
        sol_interpreter_value_init(&execution->pending_result);
        converted = host_value_result(ir, ir->callables[operation].result,
            &host_result, &execution->pending_result, 0);
    }
    for (size_t index = 0; index < argument_count; ++index) {
        host_value_view_free(&views[index]);
    }
    free(views);
    if (!succeeded) return false;
    if (!converted) {
        host_borrowed_result_free(&execution->pending_result);
        return false;
    }
    execution->has_pending_result = true;
    *result = execution->pending_result;
    return true;
}

static bool host_entry_effect_matches(
    const SolIr *ir,
    const SolIrCallable *entry,
    size_t parameter,
    const SolIrEffect *operation_effect
) {
    SolIrLocalId root = ir->roots[entry->parameters.offset + parameter];
    for (size_t index = 0; index < entry->effects.count; ++index) {
        const SolIrEffect *effect = &ir->effects[entry->effects.offset + index];
        if (effect->authority_kind == SOL_IR_AUTHORITY_LOCAL
            && effect->authority == root
            && strcmp(effect->name, operation_effect->name) == 0) return true;
    }
    return false;
}

static bool host_invalid_result(SolInterpreterResult *result, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool host_registry_preflight(
    const SolHostRegistry *registry,
    const SolIrCallable *entry,
    SolInterpreterResult *result
) {
    const SolIr *ir = &registry->validated->ir;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (registry->roots[index].capability != SOL_IR_NONE && !registry->roots[index].bound) {
            return host_invalid_result(result,
                "entrypoint capability parameter %zu has no bound host root", index);
        }
    }
    for (size_t index = 0; index < registry->grant_count; ++index) {
        const SolHostGrant *grant = &registry->grants[index];
        const SolIrCallable *operation = &ir->callables[grant->callable];
        const SolIrEffect *effect = &ir->effects[operation->effects.offset];
        if (!host_entry_effect_matches(ir, entry, grant->parameter, effect)) {
            return host_invalid_result(result,
                "allowed host operation '%s' is not declared by the entrypoint",
                operation->name);
        }
    }
    for (size_t effect_index = 0; effect_index < entry->effects.count; ++effect_index) {
        const SolIrEffect *effect = &ir->effects[entry->effects.offset + effect_index];
        if (effect->authority_kind == SOL_IR_AUTHORITY_NONE) continue;
        if (effect->authority_kind != SOL_IR_AUTHORITY_LOCAL) {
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
        if (parameter == SIZE_MAX) {
            return host_invalid_result(result,
                "entrypoint effect refers to undeclared authority");
        }
        const SolIrDefinition *capability
            = &ir->definitions[registry->roots[parameter].capability];
        SolIrCallableId required = SOL_IR_NONE;
        for (size_t member = 0; member < capability->members.count; ++member) {
            SolIrCallableId callable
                = ir->members[capability->members.offset + member].callable;
            const SolIrCallable *operation = &ir->callables[callable];
            if (operation->body != SOL_IR_NONE || operation->effects.count != 1) continue;
            const SolIrEffect *operation_effect
                = &ir->effects[operation->effects.offset];
            if (strcmp(effect->name, operation_effect->name) != 0) continue;
            if (!sol_host_operation_supported_internal(ir, callable)) {
                return host_invalid_result(result,
                    "entrypoint effect '%s' names an unsupported host operation",
                    effect->name);
            }
            if (required != SOL_IR_NONE) {
                return host_invalid_result(result,
                    "entrypoint effect '%s' ambiguously names multiple host operations",
                    effect->name);
            }
            required = callable;
        }
        if (required == SOL_IR_NONE) {
            return host_invalid_result(result,
                "entrypoint effect '%s' names no host operation", effect->name);
        }
        if (host_registry_grant(
                registry, (void *)&registry->roots[parameter], required
            ) == NULL) {
            return host_invalid_result(result,
                "entrypoint host operation '%s' is not allowed", ir->callables[required].name);
        }
    }
    return true;
}

static bool host_invalid_result(SolInterpreterResult *result, const char *format, ...) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
    va_list arguments;
    va_start(arguments, format);
    diagnostic_message_vformat(&result->diagnostic, format, arguments);
    va_end(arguments);
    return false;
}

bool sol_validated_ir_entrypoint_admit(
    const SolValidatedIr *validated,
    const SolHostRegistry *registry,
    SolInterpreterResult *result
) {
    SolEntrypointView entrypoint;
    if (validated == NULL || registry == NULL || registry->validated != validated) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!sol_validated_ir_entrypoint(validated, &entrypoint)) {
        return host_invalid_result(result,
                "application declares no entrypoint");
    }
    if (registry->root_count != entrypoint.parameter_count)
        return host_invalid_result(result,
                "entrypoint host registry root count mismatch");
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        SolEntrypointParameterView parameter;
        if (!sol_validated_ir_entrypoint_parameter_at(validated, index, &parameter)
            || registry->roots == NULL
            || registry->roots[index].capability != (parameter.capability == NULL
                ? SOL_IR_NONE : parameter.capability_definition))
            return host_invalid_result(result,
                "entrypoint host registry root mismatch");
        if (parameter.capability == NULL
            && registry->roots[index].input.kind == SOL_INTERPRETER_VALUE_INVALID)
            return host_invalid_result(result,
                "entrypoint data parameter has no argument");
    }
    if (!host_registry_preflight(registry, &validated->ir.callables[entrypoint.callable],
            result)) {
        return false;
    }
    if (result != NULL) sol_interpreter_result_init(result);
    return true;
}

bool sol_validated_ir_interpret_entrypoint(
    const SolValidatedIr *validated,
    const SolHostRegistry *registry,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
) {
    SolEntrypointView entrypoint;
    if (request == NULL) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!sol_validated_ir_entrypoint_admit(validated, registry, result)) return false;
    (void)sol_validated_ir_entrypoint(validated, &entrypoint);
    const SolIr *ir = &validated->ir;
    SolInterpreterValue *arguments = entrypoint.parameter_count == 0
        ? NULL : calloc(entrypoint.parameter_count, sizeof(*arguments));
    if (arguments == NULL && entrypoint.parameter_count != 0) {
        return host_invalid_result(result,
                "entrypoint argument allocation failed");
    }
    bool initialized = true;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        sol_interpreter_value_init(&arguments[index]);
        const SolHostRoot *root = &registry->roots[index];
        if (root->capability == SOL_IR_NONE
            ? !sol_interpreter_value_clone(&arguments[index], &root->input)
            : !sol_interpreter_value_capability(&arguments[index], root->capability,
                (void *)root, NULL)) {
            initialized = false;
            break;
        }
    }
    if (!initialized) {
        free_values(arguments, entrypoint.parameter_count);
        return host_invalid_result(result,
                "entrypoint argument construction failed");
    }
    SolInterpreterRequest hosted = {
        .ir = ir,
        .callable = entrypoint.callable,
        .definition = SOL_IR_NONE,
        .arguments = arguments,
        .argument_count = entrypoint.parameter_count,
        .limits = request->limits,
        .stack_bytes = request->stack_bytes,
        .host_operation = host_registry_dispatch,
        .host_allows = host_registry_allows,
        .host_context = NULL,
    };
    SolHostExecution execution = {.registry = registry};
    sol_interpreter_value_init(&execution.pending_result);
    hosted.host_context = &execution;
    bool executed = sol_interpret_impl(&hosted, result, false);
    if (execution.has_pending_result) {
        host_borrowed_result_free(&execution.pending_result);
    }
    free_values(arguments, entrypoint.parameter_count);
    return executed;
}
