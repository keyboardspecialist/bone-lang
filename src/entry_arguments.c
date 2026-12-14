#include "sol/compilation.h"

#include "host_internal.h"
#include "interpreter_internal.h"
#include "validated_ir_internal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The program arguments as values of the entrypoint's data parameters. A
 * value is read as the interpreter writes one (sol_interpreter_value_render),
 * guided by the type it must have, so a value that a diagnostic or `sol diff`
 * showed can be passed back as it was shown. Only literals and constructors
 * are read: nothing runs except the predicates of refined types.
 */

#define TYPE_ARGUMENTS 8
#define VALUE_DEPTH 64

/* The type arguments of the generic definition whose fields are being read. */
typedef struct TypeScope {
    const struct TypeScope *parent;
    size_t offset;
    size_t count;
    SolIrTypeId arguments[TYPE_ARGUMENTS];
} TypeScope;

typedef struct {
    const SolValidatedIr *validated;
    const SolIr *ir;
    const char *text;
    size_t at;
    /* Why the value was not read; empty while it is being read. */
    char reason[200];
    bool exhausted;
} Reader;

static SolIrTypeId resolve_type(const SolIr *ir, SolIrTypeId type, const TypeScope *scope) {
    for (size_t hops = 0; hops < 64 && type < ir->type_count; ++hops) {
        if (ir->types[type].kind != SOL_IR_TYPE_PARAMETER) return type;
        size_t parameter = ir->types[type].definition;
        const TypeScope *found = scope;
        while (found != NULL && (parameter < found->offset
            || parameter - found->offset >= found->count)) found = found->parent;
        if (found == NULL) return SOL_IR_NONE;
        type = found->arguments[parameter - found->offset];
    }
    return SOL_IR_NONE;
}

/* The type as it is written in source, for messages. */
static void type_name(const SolIr *ir, SolIrTypeId type_id, const TypeScope *scope,
    char *buffer, size_t capacity, size_t *length, size_t depth) {
    type_id = resolve_type(ir, type_id, scope);
#define PUT(string) do { \
        int written = snprintf(buffer + *length, capacity - *length, "%s", (string)); \
        if (written > 0) *length += (size_t)written < capacity - *length \
            ? (size_t)written : capacity - *length - 1; \
    } while (0)
    if (type_id == SOL_IR_NONE || depth > 16 || *length + 1 >= capacity) {
        PUT("?");
        return;
    }
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_INT64: PUT("Int64"); return;
        case SOL_IR_TYPE_BOOL: PUT("Bool"); return;
        case SOL_IR_TYPE_TEXT: PUT("Text"); return;
        case SOL_IR_TYPE_UNIT: PUT("()"); return;
        case SOL_IR_TYPE_TUPLE:
            PUT("(");
            for (size_t index = 0; index < type->argument_count; ++index) {
                if (index != 0) PUT(", ");
                type_name(ir, ir->type_ids[type->argument_offset + index], scope,
                    buffer, capacity, length, depth + 1);
            }
            PUT(")");
            return;
        case SOL_IR_TYPE_NOMINAL:
            PUT(ir->definitions[type->definition].name);
            if (type->argument_count == 0) return;
            PUT("<");
            for (size_t index = 0; index < type->argument_count; ++index) {
                if (index != 0) PUT(", ");
                type_name(ir, ir->type_ids[type->argument_offset + index], scope,
                    buffer, capacity, length, depth + 1);
            }
            PUT(">");
            return;
        default:
            PUT("a function");
            return;
    }
#undef PUT
}

static bool reject(Reader *reader, const char *format, ...) {
    if (reader->reason[0] != '\0') return false;
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(reader->reason, sizeof(reader->reason), format, arguments);
    va_end(arguments);
    return false;
}

static bool exhausted(Reader *reader) {
    reader->exhausted = true;
    return reject(reader, "out of memory");
}

static void skip_space(Reader *reader) {
    while (reader->text[reader->at] == ' ' || reader->text[reader->at] == '\t'
        || reader->text[reader->at] == '\n' || reader->text[reader->at] == '\r') {
        ++reader->at;
    }
}

static bool take(Reader *reader, char expected) {
    skip_space(reader);
    if (reader->text[reader->at] != expected) return false;
    ++reader->at;
    return true;
}

static bool expect(Reader *reader, char expected) {
    if (take(reader, expected)) return true;
    return reject(reader, "expected '%c' at offset %zu", expected, reader->at);
}

/* The identifier at the reader, or an empty one. */
static size_t identifier(Reader *reader, const char **start) {
    skip_space(reader);
    *start = reader->text + reader->at;
    size_t length = 0;
    for (;;) {
        char byte = reader->text[reader->at + length];
        bool letter = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')
            || byte == '_';
        bool digit = byte >= '0' && byte <= '9';
        if (!letter && !(digit && length != 0)) break;
        ++length;
    }
    reader->at += length;
    return length;
}

static bool is_name(const char *start, size_t length, const char *name) {
    return strlen(name) == length && memcmp(start, name, length) == 0;
}

/* An optional `-` and decimal digits, as the prelude's to_int reads them. */
static bool read_integer(Reader *reader, int64_t *value) {
    skip_space(reader);
    const char *text = reader->text + reader->at;
    bool negative = *text == '-';
    if (negative) ++text;
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    uint64_t magnitude = 0;
    size_t digits = 0;
    while (text[digits] >= '0' && text[digits] <= '9') {
        unsigned int digit = (unsigned int)(text[digits] - '0');
        if (magnitude > (limit - digit) / 10) {
            return reject(reader, "the number at offset %zu is out of the range of Int64",
                reader->at);
        }
        magnitude = magnitude * 10 + digit;
        ++digits;
    }
    if (digits == 0) return reject(reader, "expected an Int64 at offset %zu", reader->at);
    reader->at += (size_t)(text - (reader->text + reader->at)) + digits;
    *value = !negative ? (int64_t)magnitude
        : magnitude == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)magnitude;
    return true;
}

/* A text in double quotes, with `\"`, `\\`, `\n`, `\r` and `\t`. */
static bool read_text(Reader *reader, SolInterpreterValue *value) {
    skip_space(reader);
    if (reader->text[reader->at] != '"') {
        return reject(reader, "expected a quoted text at offset %zu", reader->at);
    }
    size_t start = ++reader->at;
    size_t length = 0;
    while (reader->text[start + length] != '"') {
        if (reader->text[start + length] == '\0') {
            return reject(reader, "the text at offset %zu has no closing quote", start - 1);
        }
        length += reader->text[start + length] == '\\' && reader->text[start + length + 1]
            != '\0' ? 2 : 1;
    }
    char *bytes = malloc(length + 1);
    if (bytes == NULL) return exhausted(reader);
    size_t written = 0;
    for (size_t index = 0; index < length; ++index) {
        char byte = reader->text[start + index];
        if (byte == '\\') {
            char escaped = reader->text[start + ++index];
            byte = escaped == 'n' ? '\n' : escaped == 'r' ? '\r' : escaped == 't' ? '\t'
                : escaped == '"' || escaped == '\\' ? escaped : '\0';
            if (byte == '\0') {
                free(bytes);
                return reject(reader, "unknown escape '\\%c' at offset %zu", escaped,
                    start + index - 1);
            }
        }
        bytes[written++] = byte;
    }
    reader->at = start + length + 1;
    bool built = sol_interpreter_value_text(value, bytes, written);
    free(bytes);
    return built || exhausted(reader);
}

static bool read_value(Reader *reader, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value);

/* `count` values of the types, separated by commas, into fields. */
static bool read_fields(Reader *reader, const SolIrTypeId *types, const SolIrField *fields,
    size_t count, const TypeScope *scope, size_t depth, SolInterpreterValue *aggregate) {
    aggregate->as.aggregate.field_count = count;
    if (count == 0) return true;
    aggregate->as.aggregate.fields = calloc(count, sizeof(SolInterpreterValue));
    if (aggregate->as.aggregate.fields == NULL) return exhausted(reader);
    for (size_t index = 0; index < count; ++index) {
        if (index != 0 && !expect(reader, ',')) return false;
        if (!read_value(reader, types != NULL ? types[index] : fields[index].type, scope,
            depth + 1, &aggregate->as.aggregate.fields[index])) return false;
    }
    return true;
}

static bool read_collection(Reader *reader, SolIrTypeId key, SolIrTypeId element,
    const TypeScope *scope, size_t depth, SolInterpreterValue *value) {
    bool map = key != SOL_IR_NONE;
    SolInterpreterCollection *collection = calloc(1, sizeof(*collection));
    if (collection == NULL) return exhausted(reader);
    collection->references = 1;
    value->kind = map ? SOL_INTERPRETER_VALUE_MAP : SOL_INTERPRETER_VALUE_LIST;
    value->as.collection = collection;
    if (!expect(reader, '[')) return false;
    if (map && take(reader, ':')) return expect(reader, ']');
    if (take(reader, ']')) return true;
    do {
        size_t needed = map ? 2 * collection->count + 2 : collection->count + 1;
        if (needed > collection->capacity) {
            size_t capacity = collection->capacity == 0 ? 8 : 2 * collection->capacity;
            SolInterpreterValue *items = realloc(collection->items,
                capacity * sizeof(*items));
            if (items == NULL) return exhausted(reader);
            collection->items = items;
            collection->capacity = capacity;
        }
        SolInterpreterValue *slot = &collection->items[map ? 2 * collection->count
            : collection->count];
        sol_interpreter_value_init(&slot[0]);
        if (map) sol_interpreter_value_init(&slot[1]);
        /* An item is counted once it is read, so freeing the collection
           frees it; one read only in part is freed here. */
        size_t start = reader->at;
        bool read = read_value(reader, map ? key : element, scope, depth + 1, &slot[0])
            && (!map || (expect(reader, ':')
                && read_value(reader, element, scope, depth + 1, &slot[1])));
        for (size_t earlier = 0; read && map && earlier < collection->count; ++earlier) {
            bool supported = true;
            if (sol_interpreter_values_equal(&collection->items[2 * earlier], &slot[0],
                &supported) || !supported) {
                read = reject(reader, supported ? "the key at offset %zu is repeated"
                    : "the keys of this map cannot be compared", start);
            }
        }
        if (!read) {
            sol_interpreter_value_free(&slot[0]);
            if (map) sol_interpreter_value_free(&slot[1]);
            return false;
        }
        ++collection->count;
    } while (take(reader, ','));
    return expect(reader, ']');
}

static bool read_nominal(Reader *reader, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value) {
    const SolIr *ir = reader->ir;
    const SolIrType *type = &ir->types[type_id];
    const SolIrDefinition *definition = &ir->definitions[type->definition];
    SolIrTypeId key = SOL_IR_NONE;
    SolIrTypeId element = SOL_IR_NONE;
    if (definition->generic_parameters.count != type->argument_count
        || type->argument_count > TYPE_ARGUMENTS) {
        return reject(reader, "%s takes too many type arguments to be read", definition->name);
    }
    TypeScope inner = {
        .parent = scope,
        .offset = definition->generic_parameters.offset,
        .count = type->argument_count,
    };
    for (size_t index = 0; index < type->argument_count; ++index) {
        inner.arguments[index] = resolve_type(ir, ir->type_ids[type->argument_offset + index],
            scope);
    }
    if (sol_ir_type_list_element(ir, type_id, &element)) {
        return read_collection(reader, SOL_IR_NONE, element, scope, depth, value);
    }
    if (sol_ir_type_map_entry(ir, type_id, &key, &element)) {
        return read_collection(reader, key, element, scope, depth, value);
    }
    const char *name;
    size_t start = reader->at;
    size_t length = identifier(reader, &name);
    if (!is_name(name, length, definition->name)) {
        return reject(reader, "expected a %s at offset %zu", definition->name, start);
    }
    switch (definition->kind) {
        case SOL_IR_DEFINITION_RECORD: {
            value->kind = SOL_INTERPRETER_VALUE_RECORD;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = SOL_IR_NONE;
            size_t count = definition->fields.count;
            value->as.aggregate.field_count = count;
            if (count != 0) {
                value->as.aggregate.fields = calloc(count, sizeof(SolInterpreterValue));
                if (value->as.aggregate.fields == NULL) return exhausted(reader);
            }
            if (!expect(reader, '{')) return false;
            /* Fields by name, each once, in any order. */
            if (!take(reader, '}')) {
                do {
                    size_t at = reader->at;
                    const char *field;
                    size_t field_length = identifier(reader, &field);
                    if (field_length == 0) {
                        return reject(reader, "expected a field name at offset %zu", at);
                    }
                    size_t index = 0;
                    while (index < count && !is_name(field, field_length,
                        ir->fields[definition->fields.offset + index].name)) ++index;
                    if (index == count) {
                        return reject(reader, "%s has no field '%.*s'", definition->name,
                            (int)field_length, field);
                    }
                    if (value->as.aggregate.fields[index].kind
                        != SOL_INTERPRETER_VALUE_INVALID) {
                        return reject(reader, "field '%.*s' of %s is given twice",
                            (int)field_length, field, definition->name);
                    }
                    if (!expect(reader, '=') || !read_value(reader,
                        ir->fields[definition->fields.offset + index].type, &inner, depth + 1,
                        &value->as.aggregate.fields[index])) return false;
                } while (take(reader, ','));
                if (!expect(reader, '}')) return false;
            }
            for (size_t index = 0; index < count; ++index) {
                if (value->as.aggregate.fields[index].kind == SOL_INTERPRETER_VALUE_INVALID) {
                    return reject(reader, "field '%s' of %s is missing",
                        ir->fields[definition->fields.offset + index].name, definition->name);
                }
            }
            return true;
        }
        case SOL_IR_DEFINITION_ENUM: {
            if (!expect(reader, '.')) return false;
            const char *variant_name;
            size_t variant_length = identifier(reader, &variant_name);
            size_t chosen = 0;
            while (chosen < definition->variants.count && !is_name(variant_name,
                variant_length, ir->variants[definition->variants.offset + chosen].name)) {
                ++chosen;
            }
            if (chosen == definition->variants.count) {
                return reject(reader, "%s has no variant '%.*s'", definition->name,
                    (int)variant_length, variant_name);
            }
            const SolIrVariant *variant = &ir->variants[definition->variants.offset + chosen];
            value->kind = SOL_INTERPRETER_VALUE_ENUM;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = definition->variants.offset + chosen;
            if (variant->fields.count == 0) return true;
            return expect(reader, '(')
                && read_fields(reader, NULL, ir->fields + variant->fields.offset,
                    variant->fields.count, &inner, depth, value)
                && expect(reader, ')');
        }
        case SOL_IR_DEFINITION_DISTINCT:
        case SOL_IR_DEFINITION_REFINED: {
            value->kind = SOL_INTERPRETER_VALUE_DISTINCT;
            value->as.distinct.definition = type->definition;
            value->as.distinct.value = calloc(1, sizeof(SolInterpreterValue));
            if (value->as.distinct.value == NULL) return exhausted(reader);
            if (!expect(reader, '(') || !read_value(reader, definition->representation,
                &inner, depth + 1, value->as.distinct.value) || !expect(reader, ')')) {
                return false;
            }
            if (definition->kind != SOL_IR_DEFINITION_REFINED) return true;
            if (type->argument_count != 0) {
                return reject(reader, "a value of the generic refined type %s cannot be checked",
                    definition->name);
            }
            SolInterpreterResult check;
            bool holds = sol_validated_ir_refinement_holds(reader->validated, type->definition,
                value->as.distinct.value, NULL, &check);
            if (!holds) {
                char *shown = sol_interpreter_value_render(ir, value->as.distinct.value,
                    NULL);
                if (shown == NULL) {
                    (void)exhausted(reader);
                } else if (check.diagnostic.code == SOL_INTERPRETER_REFINEMENT_VIOLATION) {
                    (void)reject(reader, "%s is not a valid %s", shown, definition->name);
                } else {
                    (void)reject(reader, "the predicate of %s could not be checked on %s: %s",
                        definition->name, shown, check.diagnostic.message);
                }
                free(shown);
            }
            sol_interpreter_result_free(&check);
            return holds;
        }
        default:
            return reject(reader, "a value of %s cannot be given as an argument",
                definition->name);
    }
}

/* Reads a value of the type into *value, which is initialized; on failure the
   caller frees what was read. */
static bool read_value(Reader *reader, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value) {
    const SolIr *ir = reader->ir;
    type_id = resolve_type(ir, type_id, scope);
    if (type_id == SOL_IR_NONE || depth > VALUE_DEPTH) {
        return reject(reader, "the value is nested too deeply");
    }
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_INT64: {
            int64_t integer;
            return read_integer(reader, &integer)
                && (sol_interpreter_value_int64(value, integer) || exhausted(reader));
        }
        case SOL_IR_TYPE_BOOL: {
            const char *start;
            size_t at = reader->at;
            size_t length = identifier(reader, &start);
            bool truth = is_name(start, length, "true");
            if (!truth && !is_name(start, length, "false")) {
                return reject(reader, "expected true or false at offset %zu", at);
            }
            return sol_interpreter_value_bool(value, truth) || exhausted(reader);
        }
        case SOL_IR_TYPE_TEXT:
            return read_text(reader, value);
        case SOL_IR_TYPE_UNIT:
            return expect(reader, '(') && expect(reader, ')')
                && (sol_interpreter_value_unit(value) || exhausted(reader));
        case SOL_IR_TYPE_TUPLE:
            value->kind = SOL_INTERPRETER_VALUE_TUPLE;
            value->as.aggregate.definition = SOL_IR_NONE;
            value->as.aggregate.variant = SOL_IR_NONE;
            return expect(reader, '(')
                && read_fields(reader, ir->type_ids + type->argument_offset, NULL,
                    type->argument_count, scope, depth, value)
                && expect(reader, ')');
        case SOL_IR_TYPE_NOMINAL:
            if (type->definition < ir->definition_count) {
                return read_nominal(reader, type_id, scope, depth, value);
            }
            return reject(reader, "the type cannot be given as an argument");
        default:
            return reject(reader, "a function cannot be given as an argument");
    }
}

/* One argument as a value of the type: a Text as it is, anything else read. */
static bool read_argument(Reader *reader, SolIrTypeId type_id, const char *argument,
    SolInterpreterValue *value) {
    reader->text = argument;
    reader->at = 0;
    reader->reason[0] = '\0';
    if (reader->ir->types[type_id].kind == SOL_IR_TYPE_TEXT) {
        return sol_interpreter_value_text(value, argument, strlen(argument))
            || exhausted(reader);
    }
    /* Spaces may separate the parts of a value, but not surround it. */
    if (reader->text[0] == ' ' || reader->text[0] == '\t' || reader->text[0] == '\n'
        || reader->text[0] == '\r') {
        return reject(reader, "unexpected space at offset 0");
    }
    if (!read_value(reader, type_id, NULL, 0, value)) return false;
    if (reader->text[reader->at] != '\0') {
        return reject(reader, "unexpected text at offset %zu after the value", reader->at);
    }
    return true;
}

static SolArgumentsOutcome refuse(SolHostRegistry *registry, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(registry->error, sizeof(registry->error), format, arguments);
    va_end(arguments);
    return SOL_ARGUMENTS_REJECTED;
}

SolArgumentsOutcome sol_host_registry_bind_arguments(
    SolHostRegistry *registry,
    const char *const *arguments,
    size_t count
) {
    SolEntrypointView entrypoint;
    if (registry == NULL || (count != 0 && arguments == NULL)
        || !sol_validated_ir_entrypoint(registry->validated, &entrypoint)) {
        return SOL_ARGUMENTS_EXHAUSTED;
    }
    const SolIr *ir = &registry->validated->ir;
    const SolIrCallable *callable = &ir->callables[entrypoint.callable];
    /* The data parameters, and how they are written for a message. */
    size_t data = 0;
    size_t last = SIZE_MAX;
    char signature[sizeof(registry->error)] = "";
    size_t signature_length = 0;
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (registry->roots[index].capability != SOL_IR_NONE) continue;
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        int written = snprintf(signature + signature_length,
            sizeof(signature) - signature_length, "%s%s: ", data == 0 ? "" : ", ",
            ir->locals[local].name);
        if (written > 0 && (size_t)written < sizeof(signature) - signature_length) {
            signature_length += (size_t)written;
            type_name(ir, ir->locals[local].type, NULL, signature, sizeof(signature),
                &signature_length, 0);
        }
        ++data;
        last = index;
    }
    SolIrTypeId rest = SOL_IR_NONE;
    if (last != SIZE_MAX && !sol_ir_type_list_element(ir,
        ir->locals[ir->roots[callable->parameters.offset + last]].type, &rest)) {
        rest = SOL_IR_NONE;
    }
    size_t fixed = rest == SOL_IR_NONE ? data : data - 1;
    if (count < fixed || (rest == SOL_IR_NONE && count > fixed)) {
        return refuse(registry, "%s takes %s%zu argument%s, but %zu %s given (%s)",
            entrypoint.name, rest == SOL_IR_NONE ? "" : "at least ", fixed,
            fixed == 1 ? "" : "s", count, count == 1 ? "was" : "were", signature);
    }
    Reader reader = {.validated = registry->validated, .ir = ir};
    size_t next = 0;
    for (size_t index = 0; index < registry->root_count; ++index) {
        SolHostRoot *root = &registry->roots[index];
        if (root->capability != SOL_IR_NONE) continue;
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        sol_interpreter_value_free(&root->input);
        sol_interpreter_value_init(&root->input);
        bool read;
        size_t failed = next;
        if (index == last && rest != SOL_IR_NONE) {
            /* The remaining arguments, each an item of the list. */
            SolInterpreterCollection *collection = calloc(1, sizeof(*collection));
            size_t items = count - next;
            if (collection != NULL && items != 0) {
                collection->items = calloc(items, sizeof(*collection->items));
            }
            if (collection == NULL || (items != 0 && collection->items == NULL)) {
                free(collection);
                return SOL_ARGUMENTS_EXHAUSTED;
            }
            collection->references = 1;
            collection->capacity = items;
            root->input.kind = SOL_INTERPRETER_VALUE_LIST;
            root->input.as.collection = collection;
            read = true;
            while (read && next < count) {
                failed = next;
                read = read_argument(&reader, rest, arguments[next],
                    &collection->items[collection->count]);
                if (read) ++collection->count;
                else sol_interpreter_value_free(&collection->items[collection->count]);
                ++next;
            }
        } else {
            read = read_argument(&reader, ir->locals[local].type, arguments[next++],
                &root->input);
        }
        if (reader.exhausted) return SOL_ARGUMENTS_EXHAUSTED;
        if (!read) {
            char shown[64];
            size_t length = strlen(arguments[failed]);
            (void)snprintf(shown, sizeof(shown), "%.*s%s", length > 48 ? 48 : (int)length,
                arguments[failed], length > 48 ? "..." : "");
            char wanted[80] = "";
            size_t wanted_length = 0;
            type_name(ir, index == last && rest != SOL_IR_NONE ? rest : ir->locals[local].type,
                NULL, wanted, sizeof(wanted), &wanted_length, 0);
            return refuse(registry, "argument %zu ('%s') for '%s: %s': %s",
                failed + 1, shown, ir->locals[local].name, wanted, reader.reason);
        }
    }
    registry->error[0] = '\0';
    return SOL_ARGUMENTS_BOUND;
}
