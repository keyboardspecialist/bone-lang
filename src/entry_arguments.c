#include "sol/compilation.h"

#include "host_internal.h"
#include "interpreter_internal.h"
#include "program_description.h"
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
 * are read: nothing runs except the predicates of refined types, through the
 * caller's check. The types come from a program description, so the same
 * reader serves the interpreter and a built module.
 */

#define VALUE_DEPTH 64

typedef struct {
    const SolProgramDescription *description;
    SolRefinementCheck check;
    void *context;
    const char *text;
    size_t at;
    /* Why the value was not read; empty while it is being read. */
    char reason[200];
    bool exhausted;
} Reader;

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

static bool read_value(Reader *reader, size_t type_index, size_t depth,
    SolInterpreterValue *value);

static const SolDescribedType *type_at(const Reader *reader, size_t type_index) {
    return &reader->description->types[type_index];
}

/* `count` values of the members' types, separated by commas, into fields. */
static bool read_fields(Reader *reader, size_t first, size_t count, size_t depth,
    SolInterpreterValue *aggregate) {
    aggregate->as.aggregate.field_count = count;
    if (count == 0) return true;
    aggregate->as.aggregate.fields = calloc(count, sizeof(SolInterpreterValue));
    if (aggregate->as.aggregate.fields == NULL) return exhausted(reader);
    for (size_t index = 0; index < count; ++index) {
        if (index != 0 && !expect(reader, ',')) return false;
        if (!read_value(reader, reader->description->members[first + index].type,
            depth + 1, &aggregate->as.aggregate.fields[index])) return false;
    }
    return true;
}

static bool read_collection(Reader *reader, size_t key, size_t element, size_t depth,
    SolInterpreterValue *value) {
    bool map = key != SIZE_MAX;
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
        bool read = read_value(reader, map ? key : element, depth + 1, &slot[0])
            && (!map || (expect(reader, ':')
                && read_value(reader, element, depth + 1, &slot[1])));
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

/* Checks a refined value just read; value is its representation. */
static bool check_refinement(Reader *reader, size_t type_index,
    const SolInterpreterValue *value) {
    const SolDescribedType *type = type_at(reader, type_index);
    if (type->checker == NULL) {
        return reject(reader, "a value of the generic refined type %s cannot be checked",
            type->name);
    }
    char message[160] = "";
    SolRefinementOutcome outcome = reader->check(reader->context, reader->description,
        type_index, value, message, sizeof(message));
    if (outcome == SOL_REFINEMENT_HOLDS) return true;
    if (outcome == SOL_REFINEMENT_EXHAUSTED) return exhausted(reader);
    char *shown = sol_program_description_render(reader->description,
        reader->description->members[type->first].type, value);
    if (shown == NULL) return exhausted(reader);
    if (outcome == SOL_REFINEMENT_VIOLATED) {
        (void)reject(reader, "%s is not a valid %s", shown, type->name);
    } else {
        (void)reject(reader, "the predicate of %s could not be checked on %s: %s",
            type->name, shown, message);
    }
    free(shown);
    return false;
}

static bool read_named(Reader *reader, size_t type_index, size_t depth,
    SolInterpreterValue *value) {
    const SolProgramDescription *description = reader->description;
    const SolDescribedType *type = type_at(reader, type_index);
    if (type->kind == SOL_DESCRIBED_LIST) {
        return read_collection(reader, SIZE_MAX, description->members[type->first].type,
            depth, value);
    }
    if (type->kind == SOL_DESCRIBED_MAP) {
        return read_collection(reader, description->members[type->first].type,
            description->members[type->first + 1].type, depth, value);
    }
    const char *name;
    size_t start = reader->at;
    size_t length = identifier(reader, &name);
    if (!is_name(name, length, type->name)) {
        return reject(reader, "expected a %s at offset %zu", type->name, start);
    }
    switch (type->kind) {
        case SOL_DESCRIBED_RECORD: {
            value->kind = SOL_INTERPRETER_VALUE_RECORD;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = SOL_IR_NONE;
            size_t count = type->count;
            value->as.aggregate.field_count = count;
            if (count != 0) {
                value->as.aggregate.fields = calloc(count, sizeof(SolInterpreterValue));
                if (value->as.aggregate.fields == NULL) return exhausted(reader);
            }
            if (!expect(reader, '{')) return false;
            /* Fields by name, each once, in any order. */
            const SolDescribedMember *fields = description->members + type->first;
            if (!take(reader, '}')) {
                do {
                    size_t at = reader->at;
                    const char *field;
                    size_t field_length = identifier(reader, &field);
                    if (field_length == 0) {
                        return reject(reader, "expected a field name at offset %zu", at);
                    }
                    size_t index = 0;
                    while (index < count && !is_name(field, field_length, fields[index].name)) {
                        ++index;
                    }
                    if (index == count) {
                        return reject(reader, "%s has no field '%.*s'", type->name,
                            (int)field_length, field);
                    }
                    if (value->as.aggregate.fields[index].kind
                        != SOL_INTERPRETER_VALUE_INVALID) {
                        return reject(reader, "field '%.*s' of %s is given twice",
                            (int)field_length, field, type->name);
                    }
                    if (!expect(reader, '=') || !read_value(reader, fields[index].type,
                        depth + 1, &value->as.aggregate.fields[index])) return false;
                } while (take(reader, ','));
                if (!expect(reader, '}')) return false;
            }
            for (size_t index = 0; index < count; ++index) {
                if (value->as.aggregate.fields[index].kind == SOL_INTERPRETER_VALUE_INVALID) {
                    return reject(reader, "field '%s' of %s is missing", fields[index].name,
                        type->name);
                }
            }
            return true;
        }
        case SOL_DESCRIBED_ENUM: {
            if (!expect(reader, '.')) return false;
            const char *variant_name;
            size_t variant_length = identifier(reader, &variant_name);
            size_t chosen = 0;
            while (chosen < type->count && !is_name(variant_name, variant_length,
                description->variants[type->first + chosen].name)) {
                ++chosen;
            }
            if (chosen == type->count) {
                return reject(reader, "%s has no variant '%.*s'", type->name,
                    (int)variant_length, variant_name);
            }
            const SolDescribedVariant *variant = &description->variants[type->first + chosen];
            value->kind = SOL_INTERPRETER_VALUE_ENUM;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = type->variant_base + chosen;
            if (variant->count == 0) return true;
            return expect(reader, '(')
                && read_fields(reader, variant->first, variant->count, depth, value)
                && expect(reader, ')');
        }
        case SOL_DESCRIBED_DISTINCT:
        case SOL_DESCRIBED_REFINED:
            value->kind = SOL_INTERPRETER_VALUE_DISTINCT;
            value->as.distinct.definition = type->definition;
            value->as.distinct.value = calloc(1, sizeof(SolInterpreterValue));
            if (value->as.distinct.value == NULL) return exhausted(reader);
            if (!expect(reader, '(') || !read_value(reader,
                description->members[type->first].type, depth + 1, value->as.distinct.value)
                || !expect(reader, ')')) {
                return false;
            }
            return type->kind != SOL_DESCRIBED_REFINED
                || check_refinement(reader, type_index, value->as.distinct.value);
        default:
            return reject(reader, "a value of %s cannot be given as an argument", type->name);
    }
}

/* Reads a value of the type into *value, which is initialized; on failure the
   caller frees what was read. */
static bool read_value(Reader *reader, size_t type_index, size_t depth,
    SolInterpreterValue *value) {
    if (depth > VALUE_DEPTH) return reject(reader, "the value is nested too deeply");
    const SolDescribedType *type = type_at(reader, type_index);
    switch (type->kind) {
        case SOL_DESCRIBED_INT64: {
            int64_t integer;
            return read_integer(reader, &integer)
                && (sol_interpreter_value_int64(value, integer) || exhausted(reader));
        }
        case SOL_DESCRIBED_BOOL: {
            const char *start;
            size_t at = reader->at;
            size_t length = identifier(reader, &start);
            bool truth = is_name(start, length, "true");
            if (!truth && !is_name(start, length, "false")) {
                return reject(reader, "expected true or false at offset %zu", at);
            }
            return sol_interpreter_value_bool(value, truth) || exhausted(reader);
        }
        case SOL_DESCRIBED_TEXT:
            return read_text(reader, value);
        case SOL_DESCRIBED_UNIT:
            return expect(reader, '(') && expect(reader, ')')
                && (sol_interpreter_value_unit(value) || exhausted(reader));
        case SOL_DESCRIBED_TUPLE:
            value->kind = SOL_INTERPRETER_VALUE_TUPLE;
            value->as.aggregate.definition = SOL_IR_NONE;
            value->as.aggregate.variant = SOL_IR_NONE;
            return expect(reader, '(')
                && read_fields(reader, type->first, type->count, depth, value)
                && expect(reader, ')');
        case SOL_DESCRIBED_FUNCTION:
            return reject(reader, "a function cannot be given as an argument");
        default:
            return read_named(reader, type_index, depth, value);
    }
}

/* One argument as a value of the type: a Text as it is, anything else read. */
static bool read_argument(Reader *reader, size_t type_index, const char *argument,
    SolInterpreterValue *value) {
    reader->text = argument;
    reader->at = 0;
    reader->reason[0] = '\0';
    if (type_at(reader, type_index)->kind == SOL_DESCRIBED_TEXT) {
        return sol_interpreter_value_text(value, argument, strlen(argument))
            || exhausted(reader);
    }
    /* Spaces may separate the parts of a value, but not surround it. */
    if (reader->text[0] == ' ' || reader->text[0] == '\t' || reader->text[0] == '\n'
        || reader->text[0] == '\r') {
        return reject(reader, "unexpected space at offset 0");
    }
    if (!read_value(reader, type_index, 0, value)) return false;
    if (reader->text[reader->at] != '\0') {
        return reject(reader, "unexpected text at offset %zu after the value", reader->at);
    }
    return true;
}

/* Appends text, keeping what fits, as snprintf would. */
static void append(char *buffer, size_t capacity, size_t *length, const char *text) {
    int written = snprintf(buffer + *length, capacity - *length, "%s", text);
    if (written > 0) {
        *length += (size_t)written < capacity - *length
            ? (size_t)written : capacity - *length - 1;
    }
}

static SolArgumentsOutcome refuse(char *error, size_t capacity, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(error, capacity, format, arguments);
    va_end(arguments);
    return SOL_ARGUMENTS_REJECTED;
}

static bool is_data(const SolProgramDescription *description, size_t parameter) {
    return description->types[description->parameters[parameter].type].kind
        != SOL_DESCRIBED_CAPABILITY;
}

SolArgumentsOutcome sol_program_read_arguments(const SolProgramDescription *description,
    const char *const *arguments, size_t count, SolRefinementCheck check, void *context,
    SolInterpreterValue *values, char *error, size_t capacity) {
    if (description == NULL || description->entry == NULL || capacity == 0
        || (count != 0 && arguments == NULL)) {
        return SOL_ARGUMENTS_EXHAUSTED;
    }
    error[0] = '\0';
    /* The data parameters, and how they are written for a message. */
    size_t data = 0;
    size_t last = SIZE_MAX;
    char signature[512] = "";
    size_t signature_length = 0;
    for (size_t index = 0; index < description->parameter_count; ++index) {
        if (!is_data(description, index)) continue;
        const SolDescribedMember *parameter = &description->parameters[index];
        int written = snprintf(signature + signature_length,
            sizeof(signature) - signature_length, "%s%s: ", data == 0 ? "" : ", ",
            parameter->name);
        if (written > 0 && (size_t)written < sizeof(signature) - signature_length) {
            signature_length += (size_t)written;
            append(signature, sizeof(signature), &signature_length,
                description->types[parameter->type].written);
        }
        ++data;
        last = index;
    }
    size_t rest = SIZE_MAX;
    if (last != SIZE_MAX) {
        const SolDescribedType *type
            = &description->types[description->parameters[last].type];
        if (type->kind == SOL_DESCRIBED_LIST) rest = description->members[type->first].type;
    }
    size_t fixed = rest == SIZE_MAX ? data : data - 1;
    if (count < fixed || (rest == SIZE_MAX && count > fixed)) {
        return refuse(error, capacity, "%s takes %s%zu argument%s, but %zu %s given (%s)",
            description->entry, rest == SIZE_MAX ? "" : "at least ", fixed,
            fixed == 1 ? "" : "s", count, count == 1 ? "was" : "were", signature);
    }
    Reader reader = {.description = description, .check = check, .context = context};
    size_t next = 0;
    for (size_t index = 0; index < description->parameter_count; ++index) {
        if (!is_data(description, index)) continue;
        const SolDescribedMember *parameter = &description->parameters[index];
        SolInterpreterValue *input = &values[index];
        sol_interpreter_value_free(input);
        sol_interpreter_value_init(input);
        bool read;
        size_t failed = next;
        if (index == last && rest != SIZE_MAX) {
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
            input->kind = SOL_INTERPRETER_VALUE_LIST;
            input->as.collection = collection;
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
            read = read_argument(&reader, parameter->type, arguments[next++], input);
        }
        if (reader.exhausted) return SOL_ARGUMENTS_EXHAUSTED;
        if (!read) {
            char shown[64];
            size_t length = strlen(arguments[failed]);
            (void)snprintf(shown, sizeof(shown), "%.*s%s", length > 48 ? 48 : (int)length,
                arguments[failed], length > 48 ? "..." : "");
            char wanted[80] = "";
            size_t wanted_length = 0;
            append(wanted, sizeof(wanted), &wanted_length,
                description->types[index == last && rest != SIZE_MAX ? rest
                    : parameter->type].written);
            return refuse(error, capacity, "argument %zu ('%s') for '%s: %s': %s",
                failed + 1, shown, parameter->name, wanted, reader.reason);
        }
    }
    return SOL_ARGUMENTS_BOUND;
}

/* The interpreter checks a refined argument with the program it runs. */
static SolRefinementOutcome interpreter_check(void *context,
    const SolProgramDescription *description, size_t type,
    const SolInterpreterValue *value, char *message, size_t capacity) {
    const SolValidatedIr *validated = context;
    SolInterpreterResult check;
    bool holds = sol_validated_ir_refinement_holds(validated,
        description->types[type].definition, value, NULL, &check);
    SolRefinementOutcome outcome = holds ? SOL_REFINEMENT_HOLDS
        : check.diagnostic.code == SOL_INTERPRETER_REFINEMENT_VIOLATION
            ? SOL_REFINEMENT_VIOLATED : SOL_REFINEMENT_FAILED;
    if (outcome == SOL_REFINEMENT_FAILED) {
        (void)snprintf(message, capacity, "%s", check.diagnostic.message);
    }
    sol_interpreter_result_free(&check);
    return outcome;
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
    SolProgramDescription description;
    const char *reason = NULL;
    if (!sol_program_description_build(&registry->validated->ir, entrypoint.callable,
            &description, &reason)) {
        if (strcmp(reason, "out of memory") == 0) return SOL_ARGUMENTS_EXHAUSTED;
        (void)refuse(registry->error, sizeof(registry->error), "%s", reason);
        return SOL_ARGUMENTS_REJECTED;
    }
    SolInterpreterValue *values = calloc(registry->root_count + 1, sizeof(*values));
    if (values == NULL || description.parameter_count != registry->root_count) {
        free(values);
        sol_program_description_free(&description);
        return SOL_ARGUMENTS_EXHAUSTED;
    }
    for (size_t index = 0; index < registry->root_count; ++index) {
        sol_interpreter_value_init(&values[index]);
    }
    SolArgumentsOutcome outcome = sol_program_read_arguments(&description, arguments, count,
        interpreter_check, (void *)registry->validated, values, registry->error,
        sizeof(registry->error));
    for (size_t index = 0; index < registry->root_count; ++index) {
        if (outcome == SOL_ARGUMENTS_BOUND && registry->roots[index].capability == SOL_IR_NONE) {
            sol_interpreter_value_free(&registry->roots[index].input);
            registry->roots[index].input = values[index];
        } else {
            sol_interpreter_value_free(&values[index]);
        }
    }
    free(values);
    sol_program_description_free(&description);
    if (outcome == SOL_ARGUMENTS_BOUND) registry->error[0] = '\0';
    return outcome;
}
