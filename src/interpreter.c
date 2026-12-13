#include "sol/interpreter.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

#include "validated_ir_internal.h"
#include "host_internal.h"

typedef enum {
    FLOW_VALUE, FLOW_RETURN, FLOW_BREAK, FLOW_CONTINUE, FLOW_ERROR,
    /* A `fail`: like FLOW_RETURN it unwinds to the enclosing call, but the
       call then fails in turn unless a `try ... recover` arm takes it. */
    FLOW_FAIL
} FlowKind;

typedef struct {
    FlowKind kind;
    /* For FLOW_FAIL the error value, with its type and the `fail` site. */
    SolInterpreterValue value;
    SolIrTypeId error_type;
    SolSpan fail_span;
    /* The call that failed, once the failure has left the function that
       raised it: a `try` recovers only from failures of its own call. */
    const SolIrExpression *failed_call;
} Flow;

typedef struct Frame Frame;
typedef struct Handler Handler;

struct Frame {
    Frame *parent;
    SolInterpreterValue *locals;
    bool *bound;
    bool *registered;
    void **authority_roots;
    bool *authority_known;
    SolIrLocalId *binding_order;
    size_t binding_count;
    const SolIrTypeId *type_arguments;
    size_t type_argument_count;
    SolIrGenericParameterId type_parameter_offset;
    const SolIrDispatchEvidence *evidence;
    size_t evidence_count;
    const SolIrObligation *contract_obligation;
    const SolInterpreterValue *contract_result;
    const SolInterpreterValue *contract_self;
    SolInterpreterValue *contract_snapshots;
    bool *contract_snapshot_bound;
    /* Indexed by obligation: whether the `when` condition of a `fails` line
       of the callable held on entry. NULL when it has no such line. */
    bool *contract_fails_held;
    bool observe_cleanup;
};

struct Handler {
    Handler *parent;
    SolIrCallableId source;
    SolIrCallableId provider_callable;
    const char *effect_name;
    void *root;
    SolInterpreterValue provider;
};

typedef struct {
    const SolInterpreterRequest *request;
    SolInterpreterResult *result;
    Frame *frame;
    Handler *handler;
    size_t depth;
    uintptr_t stack_base;
} Interpreter;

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

typedef struct {
    const void **items;
    size_t count;
    size_t capacity;
} ShapePointers;

static bool shape_pointer_add(ShapePointers *pointers, const void *pointer) {
    if (pointer == NULL) return true;
    for (size_t index = 0; index < pointers->count; ++index) {
        if (pointers->items[index] == pointer) return false;
    }
    if (pointers->count == pointers->capacity) {
        size_t capacity = pointers->capacity == 0 ? 16 : pointers->capacity * 2;
        if (capacity < pointers->capacity
            || capacity > SIZE_MAX / sizeof(*pointers->items)) return false;
        const void **items = realloc(pointers->items,
            capacity * sizeof(*items));
        if (items == NULL) return false;
        pointers->items = items;
        pointers->capacity = capacity;
    }
    pointers->items[pointers->count++] = pointer;
    return true;
}

static bool value_shape_valid_recursive(const SolInterpreterValue *value,
    const SolInterpreterValue **ancestors, ShapePointers *owned, size_t depth) {
    if (value == NULL || depth >= 256 || (int)value->kind < 0
        || value->kind > SOL_INTERPRETER_VALUE_BOUND_OPERATION) return false;
    for (size_t index = 0; index < depth; ++index) {
        if (ancestors[index] == value) return false;
    }
    ancestors[depth] = value;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INVALID: return false;
        case SOL_INTERPRETER_VALUE_TEXT:
            return value->as.text.bytes != NULL
                && shape_pointer_add(owned, value->as.text.bytes);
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
            if (!shape_pointer_add(owned, value->as.aggregate.fields)) return false;
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!value_shape_valid_recursive(&value->as.aggregate.fields[index],
                    ancestors, owned, depth + 1)) return false;
            }
            return true;
        case SOL_INTERPRETER_VALUE_RESULT:
            return value->as.sum.has_value && value->as.sum.value != NULL
                && shape_pointer_add(owned, value->as.sum.value)
                && value_shape_valid_recursive(value->as.sum.value,
                    ancestors, owned, depth + 1);
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return value->as.distinct.value != NULL
                && shape_pointer_add(owned, value->as.distinct.value)
                && value_shape_valid_recursive(value->as.distinct.value,
                    ancestors, owned, depth + 1);
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            return value->as.capability.source == NULL
                || (shape_pointer_add(owned, value->as.capability.source)
                    && value_shape_valid_recursive(value->as.capability.source,
                        ancestors, owned, depth + 1));
        case SOL_INTERPRETER_VALUE_FUNCTION:
            return value->as.callable.receiver == NULL;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            return value->as.callable.receiver != NULL
                && shape_pointer_add(owned, value->as.callable.receiver)
                && value_shape_valid_recursive(value->as.callable.receiver,
                    ancestors, owned, depth + 1);
        default: return true;
    }
}

static bool value_shape_valid(const SolInterpreterValue *value) {
    const SolInterpreterValue *ancestors[256];
    ShapePointers owned = {0};
    bool valid = value_shape_valid_recursive(value, ancestors, &owned, 0);
    free(owned.items);
    return valid;
}

void sol_interpreter_value_init(SolInterpreterValue *value) {
    if (value != NULL) value_clear(value);
}

typedef struct {
    SolInterpreterValue **items;
    size_t count;
    size_t capacity;
} ValuePointers;

static bool value_pointer_add(ValuePointers *pointers, SolInterpreterValue *value) {
    for (size_t index = 0; index < pointers->count; ++index) {
        if (pointers->items[index] == value) return false;
    }
    if (pointers->count == pointers->capacity) {
        size_t capacity = pointers->capacity == 0 ? 16 : pointers->capacity * 2;
        if (capacity < pointers->capacity
            || capacity > SIZE_MAX / sizeof(*pointers->items)) return false;
        SolInterpreterValue **items = realloc(pointers->items,
            capacity * sizeof(*items));
        if (items == NULL) return false;
        pointers->items = items;
        pointers->capacity = capacity;
    }
    pointers->items[pointers->count++] = value;
    return true;
}

static void value_free_recursive(SolInterpreterValue *value, ValuePointers *pointers) {
    if (value == NULL || !value_pointer_add(pointers, value)) return;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_TEXT:
            free(value->as.text.bytes);
            break;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM: {
            size_t before = pointers->count;
            if (value->as.aggregate.fields != NULL) {
                for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                    value_free_recursive(&value->as.aggregate.fields[index], pointers);
                }
            }
            if (pointers->count != before) free(value->as.aggregate.fields);
            break;
        }
        case SOL_INTERPRETER_VALUE_RESULT:
            if (value->as.sum.value != NULL) {
                SolInterpreterValue *child = value->as.sum.value;
                size_t before = pointers->count;
                value_free_recursive(child, pointers);
                if (pointers->count != before) free(child);
            }
            break;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.value != NULL) {
                SolInterpreterValue *child = value->as.distinct.value;
                size_t before = pointers->count;
                value_free_recursive(child, pointers);
                if (pointers->count != before) free(child);
            }
            break;
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            if (value->as.capability.source != NULL) {
                SolInterpreterValue *child = value->as.capability.source;
                size_t before = pointers->count;
                value_free_recursive(child, pointers);
                if (pointers->count != before) free(child);
            }
            break;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            if (value->as.callable.receiver != NULL) {
                SolInterpreterValue *child = value->as.callable.receiver;
                size_t before = pointers->count;
                value_free_recursive(child, pointers);
                if (pointers->count != before) free(child);
            }
            break;
        default: break;
    }
    value_clear(value);
}

void sol_interpreter_value_free(SolInterpreterValue *value) {
    ValuePointers pointers = {0};
    value_free_recursive(value, &pointers);
    free(pointers.items);
}

static bool clone_pointer(SolInterpreterValue **destination,
    const SolInterpreterValue *source) {
    *destination = malloc(sizeof(**destination));
    if (*destination == NULL) return false;
    sol_interpreter_value_init(*destination);
    if (!sol_interpreter_value_clone(*destination, source)) {
        free(*destination);
        *destination = NULL;
        return false;
    }
    return true;
}

bool sol_interpreter_value_clone(SolInterpreterValue *destination,
    const SolInterpreterValue *source) {
    if (destination == NULL || source == NULL || destination == source
        || !value_shape_valid(source)) return false;
    sol_interpreter_value_init(destination);
    destination->kind = source->kind;
    switch (source->kind) {
        case SOL_INTERPRETER_VALUE_INT64:
            destination->as.integer = source->as.integer;
            return true;
        case SOL_INTERPRETER_VALUE_BOOL:
            destination->as.boolean = source->as.boolean;
            return true;
        case SOL_INTERPRETER_VALUE_TEXT:
            return sol_interpreter_value_text(destination, source->as.text.bytes,
                source->as.text.length);
        case SOL_INTERPRETER_VALUE_UNIT: return true;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            destination->as.aggregate = source->as.aggregate;
            destination->as.aggregate.fields = NULL;
            if (source->as.aggregate.field_count != 0) {
                destination->as.aggregate.fields = calloc(source->as.aggregate.field_count,
                    sizeof(*destination->as.aggregate.fields));
                if (destination->as.aggregate.fields == NULL) goto fail;
                for (size_t index = 0; index < source->as.aggregate.field_count; ++index) {
                    if (!sol_interpreter_value_clone(
                        &destination->as.aggregate.fields[index],
                        &source->as.aggregate.fields[index])) goto fail;
                }
            }
            return true;
        case SOL_INTERPRETER_VALUE_RESULT:
            destination->as.sum = source->as.sum;
            destination->as.sum.value = NULL;
            if (source->as.sum.value != NULL
                && !clone_pointer(&destination->as.sum.value, source->as.sum.value)) goto fail;
            return true;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            destination->as.distinct.definition = source->as.distinct.definition;
            return source->as.distinct.value != NULL
                && clone_pointer(&destination->as.distinct.value, source->as.distinct.value);
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            destination->as.capability = source->as.capability;
            destination->as.capability.source = NULL;
            if (source->as.capability.source != NULL
                && !clone_pointer(&destination->as.capability.source,
                    source->as.capability.source)) goto fail;
            return true;
        case SOL_INTERPRETER_VALUE_FUNCTION:
            destination->as.callable.callable = source->as.callable.callable;
            destination->as.callable.receiver = NULL;
            return true;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            destination->as.callable.callable = source->as.callable.callable;
            destination->as.callable.receiver = NULL;
            return source->as.callable.receiver != NULL
                && clone_pointer(&destination->as.callable.receiver,
                    source->as.callable.receiver);
        case SOL_INTERPRETER_VALUE_INVALID: return true;
    }
fail:
    sol_interpreter_value_free(destination);
    return false;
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

bool sol_interpreter_value_result(SolInterpreterValue *value, bool is_error,
    const SolInterpreterValue *payload) {
    if (value == NULL || payload == NULL) return false;
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_RESULT;
    value->as.sum.has_value = true;
    value->as.sum.is_error = is_error;
    if (!clone_pointer(&value->as.sum.value, payload)) {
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
    if (private_source != NULL
        && !clone_pointer(&value->as.capability.source, private_source)) {
        sol_interpreter_value_free(value);
        return false;
    }
    return true;
}

void sol_interpreter_result_init(SolInterpreterResult *result) {
    if (result != NULL) memset(result, 0, sizeof(*result));
}

void sol_interpreter_result_free(SolInterpreterResult *result) {
    if (result == NULL) return;
    sol_interpreter_value_free(&result->value);
    memset(result, 0, sizeof(*result));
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
    if (failure->length > sizeof(failure->bytes)) {
        message = "host operation returned an invalid failure length";
    } else if (failure->length == 0) {
        message = "host operation failed";
    } else if (memchr(failure->bytes, '\0', failure->length) != NULL) {
        message = "host operation returned invalid failure text";
    } else {
        *length = failure->length;
        return failure->bytes;
    }
    *length = strlen(message);
    return message;
}

static void diagnostic(Interpreter *interpreter, SolInterpreterCode code,
    SolSpan span, const char *format, ...) {
    SolInterpreterDiagnostic *output = &interpreter->result->diagnostic;
    if (output->code != SOL_INTERPRETER_OK) return;
    output->code = code;
    sol_interpreter_diagnostic_locate(interpreter->request->ir, span, output);
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(output->message, sizeof(output->message), format, arguments);
    va_end(arguments);
}

static bool consume(Interpreter *interpreter, size_t *used, size_t limit,
    SolInterpreterCode code, SolSpan span, const char *name) {
    if (*used == SIZE_MAX || *used >= limit) {
        diagnostic(interpreter, code, span, "%s limit exceeded", name);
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

static bool value_metrics(const SolInterpreterValue *value,
    size_t *nodes, size_t *text_bytes) {
    if (*nodes == SIZE_MAX) return false;
    ++*nodes;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_TEXT:
            if (value->as.text.length > SIZE_MAX - *text_bytes) return false;
            *text_bytes += value->as.text.length;
            break;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!value_metrics(&value->as.aggregate.fields[index],
                    nodes, text_bytes)) return false;
            }
            break;
        case SOL_INTERPRETER_VALUE_RESULT:
            if (value->as.sum.value != NULL
                && !value_metrics(value->as.sum.value, nodes, text_bytes)) return false;
            break;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.value != NULL
                && !value_metrics(value->as.distinct.value, nodes, text_bytes)) return false;
            break;
        case SOL_INTERPRETER_VALUE_CAPABILITY:
            if (value->as.capability.source != NULL
                && !value_metrics(value->as.capability.source, nodes, text_bytes)) return false;
            break;
        case SOL_INTERPRETER_VALUE_BOUND_OPERATION:
            if (value->as.callable.receiver != NULL
                && !value_metrics(value->as.callable.receiver, nodes, text_bytes)) return false;
            break;
        default: break;
    }
    return true;
}

static bool reserve_clone(Interpreter *interpreter, SolSpan span,
    const SolInterpreterValue *value) {
    size_t nodes = 0;
    size_t bytes = 0;
    if (!value_shape_valid(value)) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "runtime value shape is malformed or cyclic");
        return false;
    }
    if (!value_metrics(value, &nodes, &bytes)
        || nodes > interpreter->request->limits.value_nodes
            - interpreter->result->used.value_nodes) {
        diagnostic(interpreter, SOL_INTERPRETER_VALUE_LIMIT, span,
            "value node limit exceeded");
        return false;
    }
    if (bytes > interpreter->request->limits.text_bytes
            - interpreter->result->used.text_bytes) {
        diagnostic(interpreter, SOL_INTERPRETER_TEXT_LIMIT, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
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

static bool declare_local(Interpreter *interpreter, Frame *frame,
    SolIrLocalId local, SolSpan span) {
    if (local >= interpreter->request->ir->local_count || frame->registered[local]) {
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "invalid or duplicate local declaration");
        return false;
    }
    frame->registered[local] = true;
    frame->binding_order[frame->binding_count++] = local;
    return true;
}

static void cleanup_local(Interpreter *interpreter, Frame *frame,
    SolIrLocalId local) {
    if (local >= interpreter->request->ir->local_count || !frame->bound[local]) return;
    const SolIrLocal *metadata = &interpreter->request->ir->locals[local];
    if (metadata->access == SOL_ACCESS_OWNED && frame->observe_cleanup) {
        size_t ordinal = interpreter->result->cleanup_actions++;
        if (interpreter->request->cleanup_observer != NULL) {
            interpreter->request->cleanup_observer(
                interpreter->request->cleanup_context, local, ordinal);
        }
    }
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
            "assignment target has a missing strict ancestor");
        return false;
    }
    if (slot->kind != SOL_INTERPRETER_VALUE_INVALID) {
        const SolIrLocal *metadata = &ir->locals[place->local];
        if (metadata->access == SOL_ACCESS_OWNED) {
            size_t ordinal = interpreter->result->cleanup_actions++;
            if (interpreter->request->cleanup_observer != NULL) {
                interpreter->request->cleanup_observer(
                    interpreter->request->cleanup_context, place->local, ordinal);
            }
        }
        sol_interpreter_value_free(slot);
    }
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

static bool value_equal(const SolInterpreterValue *left,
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
                || left->as.aggregate.field_count != right->as.aggregate.field_count) return false;
            for (size_t index = 0; index < left->as.aggregate.field_count; ++index) {
                if (!value_equal(&left->as.aggregate.fields[index],
                    &right->as.aggregate.fields[index], supported) || !*supported) return false;
            }
            return true;
        case SOL_INTERPRETER_VALUE_RESULT:
            if (left->as.sum.has_value != right->as.sum.has_value
                || left->as.sum.is_error != right->as.sum.is_error) return false;
            return !left->as.sum.has_value || value_equal(left->as.sum.value,
                right->as.sum.value, supported);
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return left->as.distinct.definition == right->as.distinct.definition
                && value_equal(left->as.distinct.value, right->as.distinct.value, supported);
        default:
            *supported = false;
            return false;
    }
}

static SolIrTypeId substituted_type(Interpreter *interpreter,
    SolIrTypeId type_id) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t depth = 0; depth < 256 && type_id < ir->type_count; ++depth) {
        const SolIrType *type = &ir->types[type_id];
        if (type->kind != SOL_IR_TYPE_PARAMETER) return type_id;
        bool found = false;
        for (Frame *frame = interpreter->frame; frame != NULL; frame = frame->parent) {
            if (type->definition >= frame->type_parameter_offset
                && type->definition - frame->type_parameter_offset
                    < frame->type_argument_count) {
                type_id = frame->type_arguments[
                    type->definition - frame->type_parameter_offset
                ];
                found = true;
                break;
            }
        }
        if (!found) return SOL_IR_NONE;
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

static bool value_matches_type(Interpreter *interpreter,
    const SolInterpreterValue *value, SolIrTypeId type_id,
    const SolInterpreterValue *self, size_t depth) {
    const SolIr *ir = interpreter->request->ir;
    if (type_id >= ir->type_count || depth >= 256) return false;
    const SolIrType *type = &ir->types[type_id];
    /* A type parameter stands for its argument at the same nesting depth;
       the hop count bounds a parameter that never reaches a type. */
    for (size_t hops = 0; type->kind == SOL_IR_TYPE_PARAMETER; ++hops) {
        SolIrTypeId argument = SOL_IR_NONE;
        for (Frame *frame = interpreter->frame; frame != NULL; frame = frame->parent) {
            if (type->definition >= frame->type_parameter_offset
                && type->definition - frame->type_parameter_offset
                    < frame->type_argument_count) {
                argument = frame->type_arguments[type->definition
                    - frame->type_parameter_offset];
                break;
            }
        }
        if (argument >= ir->type_count || hops >= 256) return false;
        type_id = argument;
        type = &ir->types[type_id];
    }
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
            return value->kind == SOL_INTERPRETER_VALUE_TEXT;
        case SOL_IR_TYPE_UNIT:
            return value->kind == SOL_INTERPRETER_VALUE_UNIT;
        case SOL_IR_TYPE_NEVER:
            return false;
        case SOL_IR_TYPE_FUNCTION: {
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
            if (callable->parameters.count != type->parameter_count
                || callable->result != substituted_type(interpreter, type->result)
                || callable->effects.count != type->effects.count) return false;
            for (size_t index = 0; index < type->parameter_count; ++index) {
                SolIrLocalId local = ir->roots[callable->parameters.offset + index];
                if (local >= ir->local_count
                    || ir->locals[local].access
                        != ir->accesses[type->parameter_access_offset + index]
                    || ir->locals[local].type != substituted_type(interpreter,
                        ir->type_ids[type->parameter_offset + index])) return false;
            }
            for (size_t index = 0; index < type->effects.count; ++index) {
                const SolIrEffect *left = &ir->effects[callable->effects.offset + index];
                const SolIrEffect *right = &ir->effects[type->effects.offset + index];
                if (left->authority_kind != right->authority_kind
                    || left->authority != right->authority
                    || strcmp(left->name, right->name) != 0) return false;
            }
            return true;
        }
        case SOL_IR_TYPE_RESULT:
            if (value->kind != SOL_INTERPRETER_VALUE_RESULT
                || !value->as.sum.has_value || value->as.sum.value == NULL
                || type->argument_count != 2) return false;
            return value_matches_type(interpreter, value->as.sum.value,
                ir->type_ids[type->argument_offset + (value->as.sum.is_error ? 1u : 0u)],
                self, depth + 1);
        case SOL_IR_TYPE_TUPLE:
            if (value->kind != SOL_INTERPRETER_VALUE_TUPLE
                || value->as.aggregate.definition != SOL_IR_NONE
                || value->as.aggregate.variant != SOL_IR_NONE
                || value->as.aggregate.field_count != type->argument_count) return false;
            for (size_t index = 0; index < type->argument_count; ++index) {
                if (!value_matches_type(interpreter, &value->as.aggregate.fields[index],
                    ir->type_ids[type->argument_offset + index], self, depth + 1)) {
                    return false;
                }
            }
            return true;
        case SOL_IR_TYPE_NOMINAL: {
            if (type->definition >= ir->definition_count) return false;
            const SolIrDefinition *definition = &ir->definitions[type->definition];
            if (definition->generic_parameters.count != type->argument_count) return false;
            Frame substitution;
            memset(&substitution, 0, sizeof(substitution));
            substitution.parent = interpreter->frame;
            substitution.type_parameter_offset = definition->generic_parameters.offset;
            substitution.type_argument_count = type->argument_count;
            substitution.type_arguments = type->argument_count == 0 ? NULL
                : ir->type_ids + type->argument_offset;
            interpreter->frame = &substitution;
            bool matches = false;
            if (definition->kind == SOL_IR_DEFINITION_CAPABILITY) {
                matches = value->kind == SOL_INTERPRETER_VALUE_CAPABILITY
                    && value->as.capability.definition == type->definition
                    && capability_value_valid(ir, value, 0);
            } else if (definition->kind == SOL_IR_DEFINITION_RECORD) {
                matches = value->kind == SOL_INTERPRETER_VALUE_RECORD
                    && value->as.aggregate.definition == type->definition
                    && value->as.aggregate.field_count == definition->fields.count;
                for (size_t index = 0; matches && index < definition->fields.count; ++index) {
                    matches = value_matches_type(interpreter,
                        &value->as.aggregate.fields[index],
                        ir->fields[definition->fields.offset + index].type,
                        self, depth + 1);
                }
            } else if (definition->kind == SOL_IR_DEFINITION_ENUM) {
                matches = value->kind == SOL_INTERPRETER_VALUE_ENUM
                    && value->as.aggregate.definition == type->definition
                    && value->as.aggregate.variant < ir->variant_count;
                SolIrSlice fields = matches
                    ? ir->variants[value->as.aggregate.variant].fields : (SolIrSlice){0};
                matches = matches
                    && ir->variants[value->as.aggregate.variant].owner == type->definition
                    && fields.count == value->as.aggregate.field_count;
                for (size_t index = 0; matches && index < fields.count; ++index) {
                    matches = value_matches_type(interpreter,
                        &value->as.aggregate.fields[index],
                        ir->fields[fields.offset + index].type, self, depth + 1);
                }
            } else if (definition->kind == SOL_IR_DEFINITION_DISTINCT
                || definition->kind == SOL_IR_DEFINITION_REFINED) {
                matches = value->kind == SOL_INTERPRETER_VALUE_DISTINCT
                    && value->as.distinct.definition == type->definition
                    && value->as.distinct.value != NULL
                    && value_matches_type(interpreter, value->as.distinct.value,
                        definition->representation, self, depth + 1);
            }
            interpreter->frame = substitution.parent;
            return matches;
        }
        default: return false;
    }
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
    diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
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
    free(frame->contract_fails_held);
    free(frame->locals);
    free(frame->bound);
    free(frame->registered);
    free(frame->authority_roots);
    free(frame->authority_known);
    free(frame->binding_order);
}

static bool contract_owner_matches(const SolIr *ir,
    const SolIrObligation *obligation, SolIrCallableId callable_id) {
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (obligation->owner_kind == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER) {
        return obligation->owner == callable_id;
    }
    return obligation->owner_kind == SOL_CONTRACT_OWNER_ITEM
        && obligation->owner == callable->owner;
}

static bool contract_frame_init(Interpreter *interpreter, Frame *contract,
    const Frame *source, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    memset(contract, 0, sizeof(*contract));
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
            diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
                "contract snapshot allocation failed");
            frame_release(interpreter, contract);
            return false;
        }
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
        diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
            ir->expressions[obligation->predicate].span,
            "contract predicate did not produce Bool");
        return false;
    }
    *satisfied = predicate.value.as.boolean;
    sol_interpreter_value_free(&predicate.value);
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
        diagnostic(interpreter, obligation->kind == SOL_CONTRACT_REQUIRES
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
    for (size_t index = 0; index < ir->snapshot_count; ++index) {
        const SolIrSnapshot *snapshot = &ir->snapshots[index];
        const SolIrObligation *obligation = &ir->obligations[snapshot->obligation];
        if (obligation->kind != SOL_CONTRACT_ENSURES
            || !contract_owner_matches(ir, obligation, callable_id)) continue;
        contract->contract_obligation = obligation;
        Flow value = evaluate(interpreter, snapshot->operand);
        contract->contract_obligation = NULL;
        if (value.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&value.value);
            interpreter->frame = saved;
            return false;
        }
        contract->contract_snapshots[index] = value.value;
        contract->contract_snapshot_bound[index] = true;
    }
    interpreter->frame = saved;
    return true;
}

/*
 * `fails` clauses. Each line is an error pattern with an optional condition
 * that is evaluated on entry, in the state `requires` sees:
 *   - a function that fails with an error matching a conditioned line must
 *     have had that condition hold on entry;
 *   - a function any of whose conditions held on entry must not return;
 *   - with a `fails` clause present, every error must match some line.
 */
static bool evaluate_fails_conditions(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind != SOL_CONTRACT_FAILS
            || !contract_owner_matches(ir, obligation, callable_id)) continue;
        if (contract->contract_fails_held == NULL) {
            contract->contract_fails_held = calloc(ir->obligation_count,
                sizeof(*contract->contract_fails_held));
            if (contract->contract_fails_held == NULL) {
                diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
                    ir->callables[callable_id].span, "contract allocation failed");
                return false;
            }
        }
        if (obligation->predicate != SOL_IR_NONE && !evaluate_predicate(interpreter,
            contract, obligation, NULL, &contract->contract_fails_held[index])) {
            return false;
        }
    }
    return true;
}

/* The callable completed without failing. */
static bool check_fails_returned(Interpreter *interpreter, const Frame *contract,
    SolIrCallableId callable_id) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0;
        contract->contract_fails_held != NULL && index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind != SOL_CONTRACT_FAILS
            || !contract_owner_matches(ir, obligation, callable_id)
            || !contract->contract_fails_held[index]) continue;
        diagnostic(interpreter, SOL_INTERPRETER_FAILS_VIOLATION,
            ir->expressions[obligation->predicate].span,
            "fails contract was not satisfied: the function returned although "
            "this condition held on entry");
        return false;
    }
    return true;
}

/* The callable failed with the error carried by `failure`. */
static bool check_fails_failed(Interpreter *interpreter, const Frame *contract,
    SolIrCallableId callable_id, const Flow *failure) {
    const SolIr *ir = interpreter->request->ir;
    bool described = false;
    bool matched = false;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind != SOL_CONTRACT_FAILS
            || !contract_owner_matches(ir, obligation, callable_id)) continue;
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    ir->patterns[obligation->pattern].span,
                    "fails pattern could not be matched");
            }
            return false;
        }
        if (selected == 0) continue;
        matched = true;
        if (obligation->predicate != SOL_IR_NONE
            && (contract->contract_fails_held == NULL
                || !contract->contract_fails_held[index])) {
            diagnostic(interpreter, SOL_INTERPRETER_FAILS_VIOLATION,
                ir->expressions[obligation->predicate].span,
                "fails contract was not satisfied: the function failed with this "
                "error although its condition did not hold on entry");
            return false;
        }
    }
    if (described && !matched) {
        diagnostic(interpreter, SOL_INTERPRETER_FAILS_VIOLATION, failure->fail_span,
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows");
        return false;
    }
    return true;
}

static bool check_postconditions(Interpreter *interpreter, Frame *contract,
    SolIrCallableId callable_id, const SolInterpreterValue *result) {
    const SolIr *ir = interpreter->request->ir;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind != SOL_CONTRACT_ENSURES
            || !contract_owner_matches(ir, obligation, callable_id)) continue;
        bool success = result->kind == SOL_INTERPRETER_VALUE_RESULT
            && !result->as.sum.is_error;
        bool failure = result->kind == SOL_INTERPRETER_VALUE_RESULT
            && result->as.sum.is_error;
        if ((obligation->outcome == SOL_CONTRACT_OUTCOME_SUCCESS && !success)
            || (obligation->outcome == SOL_CONTRACT_OUTCOME_FAILURE && !failure)) {
            continue;
        }
        const SolInterpreterValue *binding = NULL;
        if (obligation->result_available) {
            binding = obligation->outcome == SOL_CONTRACT_OUTCOME_SUCCESS
                ? result->as.sum.value : result;
        }
        if (!evaluate_contract(interpreter, contract, obligation, binding)) return false;
    }
    return true;
}

static bool refresh_contract_local(Interpreter *interpreter, Frame *contract,
    const Frame *body, SolIrLocalId local, SolSpan span) {
    const SolIr *ir = interpreter->request->ir;
    if (local >= ir->local_count || !body->bound[local]) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
    return true;
}

static bool check_refinement(Interpreter *interpreter,
    const SolIrExpression *construction, const SolInterpreterValue *value) {
    const SolIr *ir = interpreter->request->ir;
    SolIrDefinitionId definition_id = construction->as.call.definition;
    const SolIrDefinition *definition = &ir->definitions[definition_id];
    if (definition->kind != SOL_IR_DEFINITION_REFINED) return true;
    const SolIrType *nominal = &ir->types[construction->type];
    Frame refinement;
    memset(&refinement, 0, sizeof(refinement));
    refinement.parent = interpreter->frame;
    refinement.type_arguments = nominal->argument_count == 0 ? NULL
        : &ir->type_ids[nominal->argument_offset];
    refinement.type_argument_count = nominal->argument_count;
    refinement.type_parameter_offset = definition->generic_parameters.offset;
    refinement.contract_self = value;
    if (!frame_allocate(interpreter, &refinement, construction->span)) return false;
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
            diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
                ir->expressions[obligation->predicate].span,
                "refinement predicate did not produce Bool");
            satisfied = false;
        } else {
            satisfied = predicate.value.as.boolean;
            sol_interpreter_value_free(&predicate.value);
            if (!satisfied) {
                diagnostic(interpreter, SOL_INTERPRETER_REFINEMENT_VIOLATION,
                    ir->expressions[obligation->predicate].span,
                    "refined type predicate was not satisfied");
            }
        }
    }
    if (satisfied && predicates != 1) {
        diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR, construction->span,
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
    Frame *operation_frame, Frame *contract) {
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
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
            operation_frame, span);
        bound = contract_ready;
    }
    for (size_t index = 0; bound && index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == SOL_CONTRACT_REQUIRES
            && contract_owner_matches(ir, obligation, callable)) {
            bound = evaluate_contract(interpreter, contract, obligation, NULL);
        }
    }
    if (bound) bound = evaluate_fails_conditions(interpreter, contract, callable);
    if (bound) bound = capture_contract_snapshots(interpreter, contract, callable);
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

static Flow invoke_operation(Interpreter *interpreter,
    const SolInterpreterValue *receiver, SolIrCallableId callable,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *argument_writebacks, SolSpan span) {
    Flow error = flow_new(FLOW_ERROR);
    const SolIr *ir = interpreter->request->ir;
    if (callable >= ir->callable_count || !capability_value_valid(ir, receiver, 0)
        || ir->callables[callable].kind != SOL_IR_CALLABLE_CAPABILITY
        || ir->callables[callable].owner != receiver->as.capability.definition) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
            bool check = interpreter->request->contracts
                == SOL_INTERPRETER_CONTRACTS_CHECK;
            if (check && !prepare_operation_contracts(interpreter, callable,
                receiver, arguments, argument_count, span,
                &source_frame, &source_contract)) return error;
            Handler *saved = interpreter->handler;
            interpreter->handler = handler->parent;
            Flow result = invoke_operation(interpreter, &handler->provider,
                handler->provider_callable, arguments, argument_count,
                argument_writebacks, span);
            interpreter->handler = saved;
            if (check && result.kind == FLOW_FAIL) {
                if (!check_fails_failed(interpreter, &source_contract, callable, &result)) {
                    sol_interpreter_value_free(&result.value);
                    result.kind = FLOW_ERROR;
                }
            } else if (check && result.kind != FLOW_ERROR
                && (!check_postconditions(interpreter, &source_contract,
                        callable, &result.value)
                    || !check_fails_returned(interpreter, &source_contract, callable))) {
                sol_interpreter_value_free(&result.value);
                result.kind = FLOW_ERROR;
            }
            if (check) release_operation_contracts(interpreter,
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
            diagnostic(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
                "bodyless capability operations do not support inout writeback");
            return error;
        }
    }
    Frame host_frame;
    Frame contract;
    bool host_frame_ready = false;
    bool contract_ready = false;
    if (interpreter->request->contracts == SOL_INTERPRETER_CONTRACTS_CHECK) {
        if (!prepare_operation_contracts(interpreter, callable, receiver,
            arguments, argument_count, span, &host_frame, &contract)) return error;
        host_frame_ready = true;
        contract_ready = true;
    }
    if (interpreter->request->host_operation == NULL) {
        diagnostic(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
            "capability operation '%s' is unbound", operation->name);
        goto host_done;
    }
    if (interpreter->request->host_allows != NULL
        && !interpreter->request->host_allows(interpreter->request->host_context,
            interpreter->request->ir, callable, receiver->as.capability.root)) {
        diagnostic(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_HOST_ERROR, span, "%.*s",
            (int)length, message);
        goto host_done;
    }
    if (!value_shape_valid(&borrowed)
        || !value_matches_type(interpreter, &borrowed, operation->result, receiver, 0)) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "host operation result does not match its IR type");
        goto host_done;
    }
    Flow flow = flow_new(FLOW_VALUE);
    if (!clone_runtime(interpreter, span, &flow.value, &borrowed)) goto host_done;
    if (!validate_authority(interpreter, operation, receiver, &flow.value, span)) {
        sol_interpreter_value_free(&flow.value);
        goto host_done;
    }
    if (contract_ready
        && (!check_postconditions(interpreter, &contract, callable, &flow.value)
            || !check_fails_returned(interpreter, &contract, callable))) {
        sol_interpreter_value_free(&flow.value);
        goto host_done;
    }
    error = flow;
host_done:
    if (host_frame_ready && contract_ready) {
        release_operation_contracts(interpreter, &host_frame, &contract);
    }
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

static const SolIrDispatchEvidence *resolve_evidence(Interpreter *interpreter,
    const SolIrDispatchEvidence *candidate) {
    if (!candidate->forwarded) return candidate;
    return resolve_parameter_evidence(interpreter->frame, candidate->parameter,
        candidate->trait, candidate->requirement);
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
        diagnostic(interpreter, code, span,
            "generic invocation metadata is missing");
        return false;
    }
    for (size_t index = 0; index < type_argument_count; ++index) {
        if (type_arguments[index] >= ir->type_count) {
            diagnostic(interpreter, code, span,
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
            diagnostic(interpreter, code, span,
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
                diagnostic(interpreter, code, span,
                    "forwarded invocation evidence has no matching caller parameter");
                return false;
            }
        } else if (entry->type != argument) {
            diagnostic(interpreter, code, span,
                "concrete invocation evidence has the wrong type");
            return false;
        }
        for (size_t previous = 0; previous < index; ++previous) {
            if (evidence[previous].binding == entry->binding
                && evidence[previous].requirement == entry->requirement) {
                diagnostic(interpreter, code, span,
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
                diagnostic(interpreter, code, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "returned capability has the wrong authority root");
        return false;
    }
    return true;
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
        diagnostic(interpreter, SOL_INTERPRETER_INVALID_REQUEST, span,
            "callable is out of range");
        return error;
    }
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (callable->parameters.count != argument_count
        || callable->generic_parameters.count != type_argument_count) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "call argument count does not match callable metadata");
        return error;
    }
    if (!validate_invocation_evidence(interpreter, callable, type_arguments,
        type_argument_count, evidence, evidence_count, span)) return error;
    if (interpreter->depth >= interpreter->request->limits.call_depth) {
        diagnostic(interpreter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, span,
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
    frame.observe_cleanup = true;
    if (!frame_allocate(interpreter, &frame, span)) return error;
    interpreter->frame = &frame;
    ++interpreter->depth;
    if (interpreter->depth > interpreter->result->used.call_depth) {
        interpreter->result->used.call_depth = interpreter->depth;
    }
    bool bound = true;
    if (callable->receiver != SOL_IR_NONE) {
        if (receiver == NULL) {
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "callable receiver is missing");
            bound = false;
        }
    }
    if (bound && callable->capability_source != SOL_IR_NONE) {
        if (!capability_value_valid(ir, receiver, 0)
            || receiver->as.capability.source == NULL) {
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "derived capability source is missing or malformed");
            bound = false;
        }
    }
    for (size_t index = 0; bound && index < argument_count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (!value_shape_valid(&arguments[index])
            || !value_matches_type(interpreter, &arguments[index],
                ir->locals[local].type, receiver, 0)) {
            diagnostic(interpreter, interpreter->depth == 1
                ? SOL_INTERPRETER_INVALID_REQUEST : SOL_INTERPRETER_TYPE_INVARIANT,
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
    if (bound && interpreter->request->contracts == SOL_INTERPRETER_CONTRACTS_CHECK) {
        contract_ready = contract_frame_init(interpreter, &contract, &frame, span);
        bound = contract_ready;
        for (size_t index = 0; bound && index < ir->obligation_count; ++index) {
            const SolIrObligation *obligation = &ir->obligations[index];
            if (obligation->kind == SOL_CONTRACT_REQUIRES
                && contract_owner_matches(ir, obligation, callable_id)) {
                bound = evaluate_contract(interpreter, &contract, obligation, NULL);
            }
        }
        if (bound) bound = evaluate_fails_conditions(interpreter, &contract, callable_id);
        if (bound) bound = capture_contract_snapshots(interpreter, &contract, callable_id);
    }
    Flow result = error;
    if (bound && callable->body != SOL_IR_NONE) result = evaluate(interpreter, callable->body);
    else if (bound) diagnostic(interpreter, SOL_INTERPRETER_UNBOUND_OPERATION, span,
        "bodyless callable '%s' cannot execute directly", callable->name);
    /* A failed call returns no value, checks no postcondition and writes
       nothing back: its `inout` arguments stay as they were. Only its
       `fails` clauses speak about it. */
    bool failed = result.kind == FLOW_FAIL;
    if (failed && contract_ready
        && !check_fails_failed(interpreter, &contract, callable_id, &result)) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
        failed = false;
    }
    if (result.kind != FLOW_ERROR && !failed
        && !value_matches_type(interpreter, &result.value, callable->result,
            receiver, 0)) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "callable result does not match its substituted IR type");
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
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
        && (!check_postconditions(interpreter, &contract, callable_id, &result.value)
            || !check_fails_returned(interpreter, &contract, callable_id))) {
        sol_interpreter_value_free(&result.value);
        result.kind = FLOW_ERROR;
    }
    if (result.kind != FLOW_ERROR && !failed && callable->receiver != SOL_IR_NONE
        && callable->receiver_access == SOL_ACCESS_EXCLUSIVE) {
        SolIrLocalId local = callable->receiver;
        if (receiver_writeback == NULL || !frame.bound[local]
            || !value_matches_type(interpreter, &frame.locals[local],
                ir->locals[local].type, receiver, 0)) {
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
        if (argument_writebacks == NULL || !frame.bound[local]
            || !value_matches_type(interpreter, &frame.locals[local],
                ir->locals[local].type, receiver, 0)) {
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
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
    if (result.kind == FLOW_RETURN) result.kind = FLOW_VALUE;
    return result;
}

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
            diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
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
                    diagnostic(interpreter, SOL_INTERPRETER_DIVISION_BY_ZERO,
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
            diagnostic(interpreter, SOL_INTERPRETER_INTEGER_OVERFLOW,
                expression->span, "checked Int64 arithmetic overflow");
        }
        if (valid) {
            if (comparison) sol_interpreter_value_bool(&output.value, boolean);
            else sol_interpreter_value_int64(&output.value, value);
        }
    } else if (valid) {
        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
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
                diagnostic(interpreter, SOL_INTERPRETER_DIVISION_BY_ZERO, span,
                    "integer division by zero");
                return false;
            }
            valid = left != INT64_MIN || right != -1;
            if (valid) *result = operator_kind == SOL_TOKEN_SLASH_EQUAL
                ? left / right : left % right;
            break;
        default: return false;
    }
    if (!valid) diagnostic(interpreter, SOL_INTERPRETER_INTEGER_OVERFLOW, span,
        "checked Int64 arithmetic overflow");
    return valid;
}

static Flow evaluate_call(Interpreter *interpreter,
    const SolIrExpression *expression) {
    const SolIr *ir = interpreter->request->ir;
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, expression->span,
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
        case SOL_IR_CALL_BUILTIN_OK:
        case SOL_IR_CALL_BUILTIN_ERR:
            if (new_value(interpreter, expression->span)) {
                output.kind = FLOW_VALUE;
                output.value.kind = SOL_INTERPRETER_VALUE_RESULT;
                output.value.as.sum.has_value = true;
                output.value.as.sum.is_error
                    = expression->as.call.kind == SOL_IR_CALL_BUILTIN_ERR;
                if (output.value.as.sum.has_value) {
                    output.value.as.sum.value = malloc(sizeof(*output.value.as.sum.value));
                    if (output.value.as.sum.value == NULL) output.kind = FLOW_ERROR;
                    else {
                        *output.value.as.sum.value = arguments[0];
                        sol_interpreter_value_init(&arguments[0]);
                    }
                }
            }
            break;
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
        case SOL_IR_CALL_DISTINCT_CONSTRUCTOR:
            if (check_refinement(interpreter, expression, &arguments[0])
                && new_value(interpreter, expression->span)) {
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
                    diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                        expression->span, "capability callback metadata is invalid");
                } else output = invoke_operation(interpreter,
                    callee.value.as.callable.receiver,
                    callee.value.as.callable.callable, arguments, count,
                    writebacks, expression->span);
            } else diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                expression->span, "callback callee is not executable");
            break;
        case SOL_IR_CALL_CAPABILITY:
            {
            if (callee.value.kind != SOL_INTERPRETER_VALUE_BOUND_OPERATION) {
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "capability callee is not a bound operation");
            } else output = invoke_operation(interpreter,
                callee.value.as.callable.receiver, callee.value.as.callable.callable,
                arguments, count, writebacks, expression->span);
            break;
            }
        case SOL_IR_CALL_METHOD: {
            const SolIrDispatchEvidence *selected = NULL;
            for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
                const SolIrDispatchEvidence *candidate = &ir->evidence[
                    expression->as.call.evidence.offset + index
                ];
                if (candidate->requirement == expression->as.call.callable) {
                    selected = resolve_evidence(interpreter, candidate);
                    break;
                }
            }
            if (selected == NULL) diagnostic(interpreter,
                SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
                "method invocation evidence is unavailable");
            else output = invoke(interpreter, selected->method, &receiver.value,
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
 * only arms whose pattern has exactly that type are considered. `*selected`
 * tells whether an arm ran or the selection itself went wrong; the subject is
 * then released, and otherwise still belongs to the caller.
 */
static Flow evaluate_arms(Interpreter *interpreter, SolIrSlice arms,
    SolInterpreterValue *subject, SolIrTypeId subject_type, bool *selected) {
    const SolIr *ir = interpreter->request->ir;
    *selected = true;
    for (size_t index = 0; index < arms.count; ++index) {
        const SolIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    statement->span, "panic message is not Text");
            } else {
                diagnostic(interpreter, SOL_INTERPRETER_PANIC, statement->span,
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
            diagnostic(interpreter, SOL_INTERPRETER_REACHED_UNREACHABLE,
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                    diagnostic(interpreter,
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
        if (statement->kind == SOL_IR_STATEMENT_DECLARE) {
            if (!declare_local(interpreter, interpreter->frame, statement->local,
                    statement->span)) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            sol_interpreter_value_free(&last.value);
            last = flow_new(FLOW_VALUE);
            sol_interpreter_value_unit(&last.value);
            continue;
        }
        if (statement->kind == SOL_IR_STATEMENT_MODIFY) {
            Flow body = evaluate(interpreter, statement->expression);
            if (body.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return body;
            }
            sol_interpreter_value_free(&body.value);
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
            for (;;) {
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
                        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
        Flow value;
        if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT
            && statement->operator_kind != SOL_TOKEN_EQUAL) {
            const SolIrExpression *target = &ir->expressions[statement->target];
            const SolIrPlace *place = &ir->places[target->as.place];
            if (!charge_place_update(interpreter, place, statement->span)) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            SolInterpreterValue *slot = local_place_slot(interpreter, place, NULL);
            if (slot == NULL || slot->kind != SOL_INTERPRETER_VALUE_INT64) {
                diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
                    statement->span, "compound assignment target is unbound");
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            int64_t old = slot->as.integer;
            value = evaluate(interpreter, statement->expression);
            if (value.kind != FLOW_VALUE) {
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return value;
            }
            int64_t result = 0;
            if (value.value.kind != SOL_INTERPRETER_VALUE_INT64
                || !compound_integer(interpreter, statement->operator_kind, old,
                    value.value.as.integer, statement->span, &result)
                || !charge_place_update(interpreter, place, statement->span)) {
                sol_interpreter_value_free(&value.value);
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
            sol_interpreter_value_free(&value.value);
            sol_interpreter_value_int64(&value.value, result);
        } else {
            value = evaluate(interpreter, statement->expression);
        }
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
        } else if (statement->kind == SOL_IR_STATEMENT_ASSIGNMENT) {
            const SolIrExpression *target = &ir->expressions[statement->target];
            const SolIrPlace *place = &ir->places[target->as.place];
            if ((statement->operator_kind == SOL_TOKEN_EQUAL
                    && !charge_place_update(interpreter, place, statement->span))
                || !update_place(interpreter, place, &value.value,
                statement->span)) {
                sol_interpreter_value_free(&value.value);
                sol_interpreter_value_free(&last.value);
                cleanup_slice(interpreter, expression->as.block.cleanup);
                return flow_new(FLOW_ERROR);
            }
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
        diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, (SolSpan){0},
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
            diagnostic(interpreter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, expression->span,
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
                diagnostic(interpreter, SOL_INTERPRETER_TEXT_LIMIT, expression->span,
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
                        diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                    if (value == NULL) diagnostic(interpreter,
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "definition is not an executable function");
                return flow_new(FLOW_ERROR);
            }
            SolIrCallableId callable = ir->definitions[definition].callable;
            if (ir->callables[callable].kind != SOL_IR_CALLABLE_FUNCTION
                || ir->callables[callable].owner != definition
                || ir->callables[callable].generic_parameters.count != 0
                || ir->callables[callable].effect_parameters.count != 0) {
                diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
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
                if (!capability) diagnostic(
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
                && operand.value.kind == SOL_INTERPRETER_VALUE_INT64
                && operand.value.as.integer != INT64_MIN) {
                sol_interpreter_value_int64(&output.value, -operand.value.as.integer);
            } else {
                diagnostic(interpreter, operand.value.kind == SOL_INTERPRETER_VALUE_INT64
                    ? SOL_INTERPRETER_INTEGER_OVERFLOW : SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "invalid unary operation");
                output.kind = FLOW_ERROR;
            }
            sol_interpreter_value_free(&operand.value);
            return output;
        }
        case SOL_IR_EXPR_BINARY: return evaluate_binary(interpreter, expression);
        case SOL_IR_EXPR_CALL: return evaluate_call(interpreter, expression);
        case SOL_IR_EXPR_RECORD: {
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
                    diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                &scrutinee.value, SOL_IR_NONE, &selected);
            if (selected) return value;
            sol_interpreter_value_free(&scrutinee.value);
            diagnostic(interpreter, SOL_INTERPRETER_NO_MATCH, expression->span,
                "match has no runtime arm");
            return flow_new(FLOW_ERROR);
        }
        case SOL_IR_EXPR_TRY: {
            /* A call that does not fail is the value of the `try`. A failure
               of the call itself, not of evaluating its operands, goes to the
               first arm for its error type that matches it, and propagates
               when there is none. */
            Flow call = evaluate(interpreter, expression->as.try_expr.call);
            if (call.kind != FLOW_FAIL || expression->as.try_expr.arms.count == 0
                || call.failed_call != &ir->expressions[expression->as.try_expr.call]) {
                return call;
            }
            bool selected = false;
            Flow value = evaluate_arms(interpreter, expression->as.try_expr.arms,
                &call.value, call.error_type, &selected);
            return selected ? value : call;
        }
        case SOL_IR_EXPR_BLOCK: return evaluate_block(interpreter, expression);
        case SOL_IR_EXPR_PROPAGATE: {
            Flow operand = evaluate(interpreter, expression->as.propagate.operand);
            if (operand.kind != FLOW_VALUE) return operand;
            if (operand.value.kind != SOL_INTERPRETER_VALUE_RESULT
                || expression->as.propagate.kind != SOL_IR_PROPAGATE_RESULT) {
                sol_interpreter_value_free(&operand.value);
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
                    expression->span, "propagation operand is invalid");
                return flow_new(FLOW_ERROR);
            }
            bool residual = !operand.value.as.sum.has_value
                || operand.value.as.sum.is_error;
            if (residual) {
                operand.kind = FLOW_RETURN;
                return operand;
            }
            output.value = *operand.value.as.sum.value;
            sol_interpreter_value_init(operand.value.as.sum.value);
            sol_interpreter_value_free(&operand.value);
            return output;
        }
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
                diagnostic(interpreter, SOL_INTERPRETER_TYPE_INVARIANT,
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
                    diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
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
                    diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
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
                    diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR,
                        expression->span,
                        "self is unavailable outside a refinement predicate");
                }
                return flow_new(FLOW_ERROR);
            }
            return output;
        case SOL_IR_EXPR_COMPILE_TIME_HEAD:
            diagnostic(interpreter, SOL_INTERPRETER_INVALID_IR, expression->span,
                "contract-only or compile-time expression reached an ordinary body");
            return flow_new(FLOW_ERROR);
    }
    diagnostic(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, expression->span,
        "unknown expression kind");
    return flow_new(FLOW_ERROR);
}

/*
 * The text of an error value, as shown when a failure reaches the entry
 * point: an integer in decimal, `true`/`false`, `()`, text in double quotes
 * with `\"`, `\\`, `\n`, `\r` and `\t` escaped, a tuple as `(a, b)`, a record
 * as `Name { field = value, ... }`, an enum value as `Name.variant` or
 * `Name.variant(a, b)`, and a distinct or refined value as `Name(value)`.
 * Type arguments are not shown. Output past `capacity` bytes is dropped.
 */
static void render_bytes(char *buffer, size_t capacity, size_t *length,
    const char *bytes, size_t count) {
    for (size_t index = 0; index < count && *length < capacity; ++index) {
        buffer[(*length)++] = bytes[index];
    }
}

static void render_text(char *buffer, size_t capacity, size_t *length, const char *text) {
    render_bytes(buffer, capacity, length, text, strlen(text));
}

static void render_error(const SolIr *ir, const SolInterpreterValue *value,
    char *buffer, size_t capacity, size_t *length, size_t depth) {
    if (value == NULL || depth >= 256) return;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INT64: {
            char digits[32];
            snprintf(digits, sizeof(digits), "%lld", (long long)value->as.integer);
            render_text(buffer, capacity, length, digits);
            return;
        }
        case SOL_INTERPRETER_VALUE_BOOL:
            render_text(buffer, capacity, length, value->as.boolean ? "true" : "false");
            return;
        case SOL_INTERPRETER_VALUE_UNIT:
            render_text(buffer, capacity, length, "()");
            return;
        case SOL_INTERPRETER_VALUE_TEXT:
            render_text(buffer, capacity, length, "\"");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte = value->as.text.bytes[index];
                const char *escape = byte == '"' ? "\\\"" : byte == '\\' ? "\\\\"
                    : byte == '\n' ? "\\n" : byte == '\r' ? "\\r"
                    : byte == '\t' ? "\\t" : NULL;
                if (escape != NULL) render_text(buffer, capacity, length, escape);
                else render_bytes(buffer, capacity, length, &byte, 1);
            }
            render_text(buffer, capacity, length, "\"");
            return;
        case SOL_INTERPRETER_VALUE_TUPLE:
            render_text(buffer, capacity, length, "(");
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (index != 0) render_text(buffer, capacity, length, ", ");
                render_error(ir, &value->as.aggregate.fields[index],
                    buffer, capacity, length, depth + 1);
            }
            render_text(buffer, capacity, length, ")");
            return;
        case SOL_INTERPRETER_VALUE_RECORD: {
            if (value->as.aggregate.definition >= ir->definition_count) return;
            const SolIrDefinition *definition
                = &ir->definitions[value->as.aggregate.definition];
            render_text(buffer, capacity, length, definition->name);
            render_text(buffer, capacity, length,
                value->as.aggregate.field_count == 0 ? " {" : " { ");
            for (size_t index = 0; index < value->as.aggregate.field_count
                && index < definition->fields.count; ++index) {
                if (index != 0) render_text(buffer, capacity, length, ", ");
                render_text(buffer, capacity, length,
                    ir->fields[definition->fields.offset + index].name);
                render_text(buffer, capacity, length, " = ");
                render_error(ir, &value->as.aggregate.fields[index],
                    buffer, capacity, length, depth + 1);
            }
            render_text(buffer, capacity, length,
                value->as.aggregate.field_count == 0 ? "}" : " }");
            return;
        }
        case SOL_INTERPRETER_VALUE_ENUM:
            if (value->as.aggregate.definition >= ir->definition_count
                || value->as.aggregate.variant >= ir->variant_count) return;
            render_text(buffer, capacity, length,
                ir->definitions[value->as.aggregate.definition].name);
            render_text(buffer, capacity, length, ".");
            render_text(buffer, capacity, length,
                ir->variants[value->as.aggregate.variant].name);
            if (value->as.aggregate.field_count == 0) return;
            render_text(buffer, capacity, length, "(");
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (index != 0) render_text(buffer, capacity, length, ", ");
                render_error(ir, &value->as.aggregate.fields[index],
                    buffer, capacity, length, depth + 1);
            }
            render_text(buffer, capacity, length, ")");
            return;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            if (value->as.distinct.definition >= ir->definition_count) return;
            render_text(buffer, capacity, length,
                ir->definitions[value->as.distinct.definition].name);
            render_text(buffer, capacity, length, "(");
            render_error(ir, value->as.distinct.value, buffer, capacity, length, depth + 1);
            render_text(buffer, capacity, length, ")");
            return;
        default:
            return;
    }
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
    bool validate_ir,
    bool allow_scalar_entry
) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    if (request == NULL || request->ir == NULL) {
        result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
        (void)snprintf(result->diagnostic.message, sizeof(result->diagnostic.message),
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
            diagnostic(&interpreter, SOL_INTERPRETER_INVALID_IR, (SolSpan){0},
                "interpreter input IR failed validation");
            return false;
        }
    }
    if (request->contracts != SOL_INTERPRETER_CONTRACTS_IGNORE
        && request->contracts != SOL_INTERPRETER_CONTRACTS_CHECK) {
        diagnostic(&interpreter, SOL_INTERPRETER_UNSUPPORTED_CONTRACT_POLICY,
            (SolSpan){0}, "unknown runtime contract policy");
        return false;
    }
    SolIrCallableId callable = request->callable;
    bool selected_definition = callable == SOL_IR_NONE;
    if (callable == SOL_IR_NONE) {
        if (request->definition >= request->ir->definition_count) {
            diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                (SolSpan){0}, "request selects no valid callable or definition");
            return false;
        }
        callable = request->ir->definitions[request->definition].callable;
    }
    if (callable >= request->ir->callable_count
        || (request->argument_count != 0 && request->arguments == NULL)
        || (request->type_argument_count != 0 && request->type_arguments == NULL)
        || (request->evidence.count != 0 && request->evidence.items == NULL)) {
        diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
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
            diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                (SolSpan){0}, "definition does not own the requested entry kind");
            return false;
        }
    }
    if ((!request->test_entry && kind != SOL_IR_CALLABLE_FUNCTION)
        || (request->test_entry && kind != SOL_IR_CALLABLE_TEST)) {
        diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
            (SolSpan){0}, request->test_entry
                ? "test request must select a test callable"
                : "request must select a free-function callable");
        return false;
    }
    if (!allow_scalar_entry && sol_ir_entry_is_owned_i64_scalars(request->ir, callable)) {
        diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
            request->ir->callables[callable].span,
            "scalar Wasm entry cannot be interpreted");
        return false;
    }
    const SolIrCallable *entry = &request->ir->callables[callable];
    for (size_t index = 0; index < entry->parameters.count; ++index) {
        SolIrLocalId local = request->ir->roots[entry->parameters.offset + index];
        if (request->ir->locals[local].access == SOL_ACCESS_EXCLUSIVE) {
            diagnostic(&interpreter, SOL_INTERPRETER_INVALID_REQUEST,
                entry->span,
                "top-level exclusive parameters require a mutable argument ABI");
            return false;
        }
    }
    Flow flow = invoke(&interpreter, callable, NULL, request->arguments,
        request->argument_count, request->type_arguments, request->type_argument_count,
        request->evidence.items, request->evidence.count, NULL, NULL,
        request->ir->callables[callable].span);
    if (flow.kind == FLOW_ERROR) {
        if (result->diagnostic.code == SOL_INTERPRETER_OK) {
            diagnostic(&interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
                request->ir->callables[callable].span,
                "execution failed without a more specific diagnostic");
        }
        return false;
    }
    if (flow.kind == FLOW_FAIL) {
        /* Nothing recovered the failure: the run ends with it. */
        char rendered[sizeof(result->diagnostic.message)];
        size_t length = 0;
        render_error(request->ir, &flow.value, rendered, sizeof(rendered) - 1, &length, 0);
        rendered[length] = '\0';
        diagnostic(&interpreter, SOL_INTERPRETER_UNHANDLED_FAILURE, flow.fail_span,
            "unhandled failure: %s", rendered);
        sol_interpreter_value_free(&flow.value);
        return false;
    }
    result->value = flow.value;
    return true;
}

bool sol_interpret(const SolInterpreterRequest *request, SolInterpreterResult *result) {
    return sol_interpret_impl(request, result, true, false);
}

bool sol_validated_ir_interpret(
    const SolValidatedIr *validated,
    const SolInterpreterRequest *request,
    SolInterpreterResult *result
) {
    if (validated == NULL || request == NULL) {
        return sol_interpret_impl(NULL, result, false, false);
    }
    if (result == NULL) return false;
    if (request->host_operation != NULL || request->host_allows != NULL) {
        sol_interpreter_result_init(result);
        result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
        (void)snprintf(result->diagnostic.message,
            sizeof(result->diagnostic.message),
            "validated IR handles do not expose raw IR host callbacks; use a host registry");
        return false;
    }
    SolInterpreterRequest private_request = *request;
    private_request.ir = &validated->ir;
    return sol_interpret_impl(&private_request, result, false, false);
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
    if ((value->kind == SOL_HOST_VALUE_OPTION || value->kind == SOL_HOST_VALUE_RESULT)
        && value->as.sum.value != NULL) {
        host_value_view_free((SolHostValue *)value->as.sum.value);
        free((SolHostValue *)value->as.sum.value);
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
        case SOL_INTERPRETER_VALUE_RESULT:
            output->kind = SOL_HOST_VALUE_RESULT;
            output->as.sum.is_error = source->as.sum.is_error;
            if (!source->as.sum.has_value) return true;
            return host_value_view_child(ir, source->as.sum.value, output, depth);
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
    output->as.sum.value = calloc(1, sizeof(*output->as.sum.value));
    if (output->as.sum.value == NULL
        || !host_value_view(ir, source,
            (SolHostValue *)output->as.sum.value, depth + 1)) {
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
                || source->kind != SOL_HOST_VALUE_OPTION || source->as.sum.is_error) {
                return false;
            }
            output->kind = SOL_INTERPRETER_VALUE_ENUM;
            output->as.aggregate.definition = option.definition;
            output->as.aggregate.variant = source->as.sum.value == NULL
                ? option.none : option.some;
            if (source->as.sum.value == NULL) return true;
            output->as.aggregate.fields = calloc(1, sizeof(*output->as.aggregate.fields));
            if (output->as.aggregate.fields == NULL) return false;
            output->as.aggregate.field_count = 1;
            return host_value_result(ir, payload, source->as.sum.value,
                &output->as.aggregate.fields[0], depth + 1);
        }
        case SOL_IR_TYPE_RESULT: {
            if (source->kind != SOL_HOST_VALUE_RESULT || source->as.sum.value == NULL
                || type->argument_count != 2) return false;
            size_t argument = source->as.sum.is_error ? 1 : 0;
            output->kind = SOL_INTERPRETER_VALUE_RESULT;
            output->as.sum.has_value = true;
            output->as.sum.is_error = source->as.sum.is_error;
            output->as.sum.value = calloc(1, sizeof(*output->as.sum.value));
            return output->as.sum.value != NULL
                && host_value_result(ir,
                    ir->type_ids[type->argument_offset + argument],
                    source->as.sum.value, output->as.sum.value, depth + 1);
        }
        default:
            return false;
    }
}

/* Releases the containers of a converted host result; its text is the host's. */
static void host_borrowed_result_free(SolInterpreterValue *value) {
    if (value == NULL) return;
    if (value->kind == SOL_INTERPRETER_VALUE_RESULT && value->as.sum.value != NULL) {
        host_borrowed_result_free(value->as.sum.value);
        free(value->as.sum.value);
    } else if (value->kind == SOL_INTERPRETER_VALUE_ENUM) {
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

static bool host_registry_preflight(
    const SolHostRegistry *registry,
    const SolIrCallable *entry,
    char *error,
    size_t error_capacity
) {
    const SolIr *ir = &registry->validated->ir;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (!registry->roots[index].bound) {
            (void)snprintf(error, error_capacity,
                "entrypoint capability parameter %zu has no bound host root", index);
            return false;
        }
    }
    for (size_t index = 0; index < registry->grant_count; ++index) {
        const SolHostGrant *grant = &registry->grants[index];
        const SolIrCallable *operation = &ir->callables[grant->callable];
        const SolIrEffect *effect = &ir->effects[operation->effects.offset];
        if (!host_entry_effect_matches(ir, entry, grant->parameter, effect)) {
            (void)snprintf(error, error_capacity,
                "allowed host operation '%s' is not declared by the entrypoint",
                operation->name);
            return false;
        }
    }
    for (size_t effect_index = 0; effect_index < entry->effects.count; ++effect_index) {
        const SolIrEffect *effect = &ir->effects[entry->effects.offset + effect_index];
        if (effect->authority_kind == SOL_IR_AUTHORITY_NONE) continue;
        if (effect->authority_kind != SOL_IR_AUTHORITY_LOCAL) {
            (void)snprintf(error, error_capacity,
                "entrypoint effect authority is not a registered root");
            return false;
        }
        size_t parameter = SIZE_MAX;
        for (size_t index = 0; index < entry->parameters.count; ++index) {
            if (ir->roots[entry->parameters.offset + index] == effect->authority) {
                parameter = index;
                break;
            }
        }
        if (parameter == SIZE_MAX) {
            (void)snprintf(error, error_capacity,
                "entrypoint effect refers to undeclared authority");
            return false;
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
                (void)snprintf(error, error_capacity,
                    "entrypoint effect '%s' names an unsupported host operation",
                    effect->name);
                return false;
            }
            if (required != SOL_IR_NONE) {
                (void)snprintf(error, error_capacity,
                    "entrypoint effect '%s' ambiguously names multiple host operations",
                    effect->name);
                return false;
            }
            required = callable;
        }
        if (required == SOL_IR_NONE) {
            (void)snprintf(error, error_capacity,
                "entrypoint effect '%s' names no host operation", effect->name);
            return false;
        }
        if (host_registry_grant(
                registry, (void *)&registry->roots[parameter], required
            ) == NULL) {
            (void)snprintf(error, error_capacity,
                "entrypoint host operation '%s' is not allowed", ir->callables[required].name);
            return false;
        }
    }
    return true;
}

static bool host_invalid_result(SolInterpreterResult *result, const char *message) {
    if (result == NULL) return false;
    sol_interpreter_result_init(result);
    result->diagnostic.code = SOL_INTERPRETER_INVALID_REQUEST;
    (void)snprintf(result->diagnostic.message,
        sizeof(result->diagnostic.message), "%s", message);
    return false;
}

static bool scalar_entry_effects_supported(const SolIr *ir, const SolIrCallable *callable) {
    /* A scalar entry has no capabilities: it may panic and it may fail. */
    if (callable->effect_parameter != SOL_IR_NONE) return false;
    for (size_t index = 0; index < callable->effects.count; ++index) {
        const SolIrEffect *effect = &ir->effects[callable->effects.offset + index];
        if (effect->authority_kind != SOL_IR_AUTHORITY_NONE
            || effect->authority != SOL_IR_NONE
            || (effect->error_type == SOL_IR_NONE
                && strcmp(effect->name, "panic") != 0)) return false;
    }
    return true;
}

bool sol_validated_ir_scalar_entry_admit(const SolValidatedIr *validated,
    const int64_t *values, size_t count, SolInterpreterResult *result) {
    SolEntrypointView entry;
    if (validated == NULL || values == NULL || count < 1 || count > 2
        || !sol_validated_ir_entrypoint(validated, &entry)
        || !sol_ir_entry_is_owned_i64_scalars(&validated->ir, entry.callable)
        || entry.parameter_count != count
        || !scalar_entry_effects_supported(&validated->ir, &validated->ir.callables[entry.callable])) {
        return host_invalid_result(result, "entrypoint requires one or two owned Int64 parameters matching the supplied values and no effects other than an unqualified, authority-free panic and fails<E>");
    }
    if (result != NULL) sol_interpreter_result_init(result);
    return true;
}

bool sol_validated_ir_interpret_run_i64_limited(const SolValidatedIr *validated,
    const int64_t *values, size_t count, const SolInterpreterRequest *budget,
    SolInterpreterResult *result) {
    if (!sol_validated_ir_scalar_entry_admit(validated, values, count, result)) return false;
    SolEntrypointView entry;
    (void)sol_validated_ir_entrypoint(validated, &entry);
    SolInterpreterValue arguments[2];
    for (size_t index = 0; index < count; ++index) {
        sol_interpreter_value_init(&arguments[index]);
        (void)sol_interpreter_value_int64(&arguments[index], values[index]);
    }
    SolInterpreterRequest request = {
        .ir = &validated->ir,
        .callable = entry.callable,
        .definition = SOL_IR_NONE,
        .arguments = arguments,
        .argument_count = count,
        .contracts = SOL_INTERPRETER_CONTRACTS_CHECK,
    };
    if (budget != NULL) {
        request.limits = budget->limits;
        request.stack_bytes = budget->stack_bytes;
    }
    return sol_interpret_impl(&request, result, false, true);
}

bool sol_validated_ir_entrypoint_admit(
    const SolValidatedIr *validated,
    const SolHostRegistry *registry,
    SolInterpreterResult *result
) {
    SolEntrypointView entrypoint;
    if (validated != NULL && sol_validated_ir_entrypoint(validated, &entrypoint)
        && sol_ir_entry_is_owned_i64_scalars(&validated->ir, entrypoint.callable)) {
        return host_invalid_result(result, "scalar Wasm entry cannot be interpreted");
    }
    if (validated == NULL || registry == NULL || registry->validated != validated) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!sol_validated_ir_entrypoint(validated, &entrypoint)) {
        return host_invalid_result(result, "application declares no entrypoint");
    }
    if (registry->root_count != entrypoint.parameter_count)
        return host_invalid_result(result, "entrypoint host registry root count mismatch");
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        SolEntrypointParameterView parameter;
        if (!sol_validated_ir_entrypoint_parameter_at(validated, index, &parameter)
            || registry->roots == NULL
            || registry->roots[index].capability != parameter.capability_definition)
            return host_invalid_result(result, "entrypoint host registry root mismatch");
    }
    char error[192];
    if (!host_registry_preflight(registry, &validated->ir.callables[entrypoint.callable],
            error, sizeof(error))) {
        return host_invalid_result(result, error);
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
    bool scalar = validated != NULL && sol_validated_ir_entrypoint(validated, &entrypoint)
        && sol_ir_entry_is_owned_i64_scalars(&validated->ir, entrypoint.callable);
    if (request == NULL && !scalar) {
        return host_invalid_result(result,
            "entrypoint execution requires a matching validated host registry");
    }
    if (!sol_validated_ir_entrypoint_admit(validated, registry, result)) return false;
    (void)sol_validated_ir_entrypoint(validated, &entrypoint);
    const SolIr *ir = &validated->ir;
    SolInterpreterValue *arguments = entrypoint.parameter_count == 0
        ? NULL : calloc(entrypoint.parameter_count, sizeof(*arguments));
    if (arguments == NULL && entrypoint.parameter_count != 0) {
        return host_invalid_result(result, "entrypoint argument allocation failed");
    }
    bool initialized = true;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        sol_interpreter_value_init(&arguments[index]);
        if (!sol_interpreter_value_capability(&arguments[index],
                registry->roots[index].capability,
                (void *)&registry->roots[index], NULL)) {
            initialized = false;
            break;
        }
    }
    if (!initialized) {
        free_values(arguments, entrypoint.parameter_count);
        return host_invalid_result(result, "entrypoint capability construction failed");
    }
    SolInterpreterRequest hosted = {
        .ir = ir,
        .callable = entrypoint.callable,
        .definition = SOL_IR_NONE,
        .arguments = arguments,
        .argument_count = entrypoint.parameter_count,
        .contracts = request->contracts,
        .limits = request->limits,
        .stack_bytes = request->stack_bytes,
        .host_operation = host_registry_dispatch,
        .host_allows = host_registry_allows,
        .host_context = NULL,
    };
    SolHostExecution execution = {.registry = registry};
    sol_interpreter_value_init(&execution.pending_result);
    hosted.host_context = &execution;
    bool executed = sol_interpret_impl(&hosted, result, false, false);
    if (execution.has_pending_result) {
        host_borrowed_result_free(&execution.pending_result);
    }
    free_values(arguments, entrypoint.parameter_count);
    return executed;
}
