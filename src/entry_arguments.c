#include "program_description.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The program arguments as values of the entry point's data parameters. A
 * value is read as diagnostics write one, guided by the type it must have,
 * so a value that a diagnostic showed can be passed back as it was shown.
 * Only literals and constructors are read and nothing runs: the program
 * checks the predicates of the refined values among them when it starts.
 */

#define VALUE_DEPTH 64

/* Every block a reading allocates, freed together. */
typedef struct Block {
    struct Block *next;
    max_align_t data[];
} Block;

struct BoneProgramArguments {
    Block *blocks;
    BoneHostValue *values;
};

typedef struct {
    const BoneProgramDescription *description;
    BoneProgramArguments *owner;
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

/* The value of a digit in base 10 or 16, or -1. */
static int digit_value(char byte, unsigned int base) {
    if (byte >= '0' && byte <= '9') return byte - '0';
    if (base == 16 && byte >= 'a' && byte <= 'f') return byte - 'a' + 10;
    if (base == 16 && byte >= 'A' && byte <= 'F') return byte - 'A' + 10;
    return -1;
}

/* An optional `-` and decimal digits, as the prelude's to_int reads them, or
   `0x` and hexadecimal digits, as a literal is written. */
static bool read_integer(Reader *reader, int64_t *value) {
    skip_space(reader);
    const char *text = reader->text + reader->at;
    bool negative = *text == '-';
    if (negative) ++text;
    unsigned int base = 10;
    if (text[0] == '0' && text[1] == 'x') {
        base = 16;
        text += 2;
    }
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    uint64_t magnitude = 0;
    size_t digits = 0;
    while (digit_value(text[digits], base) >= 0) {
        unsigned int digit = (unsigned int)digit_value(text[digits], base);
        if (magnitude > (limit - digit) / base) {
            return reject(reader, "the number at offset %zu is out of the range of Int64",
                reader->at);
        }
        magnitude = magnitude * base + digit;
        ++digits;
    }
    if (digits == 0) return reject(reader, "expected an Int64 at offset %zu", reader->at);
    reader->at += (size_t)(text - (reader->text + reader->at)) + digits;
    *value = !negative ? (int64_t)magnitude
        : magnitude == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)magnitude;
    return true;
}

/* size bytes that live as long as the arguments; NULL when memory runs out. */
static void *allocate(Reader *reader, size_t size) {
    if (size > SIZE_MAX - sizeof(Block)) return NULL;
    Block *block = malloc(sizeof(Block) + (size == 0 ? 1 : size));
    if (block == NULL) return NULL;
    block->next = reader->owner->blocks;
    reader->owner->blocks = block;
    return block->data;
}

static bool set_text(Reader *reader, BoneHostValue *value, BoneHostValueKind kind,
    const char *bytes, size_t length) {
    char *copy = allocate(reader, length);
    if (copy == NULL) return exhausted(reader);
    if (length != 0) memcpy(copy, bytes, length);
    value->kind = kind;
    value->as.text.bytes = copy;
    value->as.text.length = length;
    return true;
}

/* An aggregate of count items, each BONE_HOST_VALUE_INVALID; NULL when
   memory runs out. */
static BoneHostValue *set_aggregate(Reader *reader, BoneHostValue *value,
    BoneHostValueKind kind, size_t variant, size_t count) {
    if (count > SIZE_MAX / sizeof(BoneHostValue)) {
        (void)exhausted(reader);
        return NULL;
    }
    BoneHostValue *items = allocate(reader, count * sizeof(*items));
    if (items == NULL) {
        (void)exhausted(reader);
        return NULL;
    }
    memset(items, 0, count * sizeof(*items));
    value->kind = kind;
    value->as.aggregate.variant = variant;
    value->as.aggregate.items = items;
    value->as.aggregate.count = count;
    return items;
}

/* Writes the UTF-8 encoding of a scalar value and returns its length. */
static size_t utf8_encode(uint32_t code_point, char output[4]) {
    if (code_point < 0x80) {
        output[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800) {
        output[0] = (char)(0xC0 | (code_point >> 6));
        output[1] = (char)(0x80 | (code_point & 0x3F));
        return 2;
    }
    if (code_point < 0x10000) {
        output[0] = (char)(0xE0 | (code_point >> 12));
        output[1] = (char)(0x80 | ((code_point >> 6) & 0x3F));
        output[2] = (char)(0x80 | (code_point & 0x3F));
        return 3;
    }
    output[0] = (char)(0xF0 | (code_point >> 18));
    output[1] = (char)(0x80 | ((code_point >> 12) & 0x3F));
    output[2] = (char)(0x80 | ((code_point >> 6) & 0x3F));
    output[3] = (char)(0x80 | (code_point & 0x3F));
    return 4;
}

typedef enum {
    ESCAPE_VALID,
    /* A backslash before a character that starts no escape. */
    ESCAPE_UNKNOWN,
    /* `\u` not followed by `{`, one to six hexadecimal digits naming a
       Unicode scalar value, and `}`. */
    ESCAPE_MALFORMED,
} Escape;

/* Reads the escape whose backslash is text[*index], within text[0, length),
   as a text literal has them (compiler/lexer.bone reads those):
   `\n \r \t \\ \" \'` or `\u{h}`. Stores its code point and moves *index
   past it. */
static Escape read_escape(const char *text, size_t length, size_t *index,
    uint32_t *code_point) {
    size_t at = *index + 1;
    char escaped = at < length ? text[at] : '\0';
    switch (escaped) {
        case 'n': *code_point = '\n'; break;
        case 'r': *code_point = '\r'; break;
        case 't': *code_point = '\t'; break;
        case '\\': case '"': case '\'': *code_point = (unsigned char)escaped; break;
        case 'u': {
            if (++at >= length || text[at] != '{') return ESCAPE_MALFORMED;
            uint32_t value = 0;
            size_t digits = 0;
            for (++at; at < length && digits < 7 && digit_value(text[at], 16) >= 0; ++at) {
                value = value * 16 + (uint32_t)digit_value(text[at], 16);
                ++digits;
            }
            if (digits == 0 || digits > 6 || at >= length || text[at] != '}'
                || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
                return ESCAPE_MALFORMED;
            }
            *code_point = value;
            break;
        }
        default: return ESCAPE_UNKNOWN;
    }
    *index = at + 1;
    return ESCAPE_VALID;
}

/* A text in double quotes, with the escapes of a text literal. */
static bool read_text(Reader *reader, BoneHostValue *value) {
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
    /* An escape is never shorter than its UTF-8 encoding. */
    char *bytes = allocate(reader, length);
    if (bytes == NULL) return exhausted(reader);
    size_t written = 0;
    for (size_t index = 0; index < length;) {
        if (reader->text[start + index] != '\\') {
            bytes[written++] = reader->text[start + index++];
            continue;
        }
        size_t escape = index;
        uint32_t code_point = 0;
        Escape read = read_escape(reader->text + start, length, &index, &code_point);
        if (read != ESCAPE_VALID) {
            return read == ESCAPE_UNKNOWN
                ? reject(reader, "unknown escape '\\%c' at offset %zu",
                    reader->text[start + escape + 1], start + escape)
                : reject(reader, "malformed '\\u' escape at offset %zu: write \\u{h} with "
                    "one to six hexadecimal digits naming a Unicode scalar value", start + escape);
        }
        written += utf8_encode(code_point, bytes + written);
    }
    reader->at = start + length + 1;
    value->kind = BONE_HOST_VALUE_TEXT;
    value->as.text.bytes = bytes;
    value->as.text.length = written;
    return true;
}

static bool read_value(Reader *reader, size_t type_index, size_t depth, BoneHostValue *value);

static const BoneDescribedType *type_at(const Reader *reader, size_t type_index) {
    return &reader->description->types[type_index];
}

/* Whether two values of the type are equal, as `==` says: the entries of a
   map in any order. */
static bool values_equal(const BoneProgramDescription *description, size_t type_index,
    const BoneHostValue *left, const BoneHostValue *right) {
    const BoneDescribedType *type = &description->types[type_index];
    switch (left->kind) {
        case BONE_HOST_VALUE_INT64:
            return left->as.integer == right->as.integer;
        case BONE_HOST_VALUE_BOOL:
            return left->as.boolean == right->as.boolean;
        case BONE_HOST_VALUE_UNIT:
            return true;
        case BONE_HOST_VALUE_TEXT:
        case BONE_HOST_VALUE_BYTES:
            return left->as.text.length == right->as.text.length
                && (left->as.text.length == 0 || memcmp(left->as.text.bytes,
                    right->as.text.bytes, left->as.text.length) == 0);
        default:
            break;
    }
    if (left->as.aggregate.variant != right->as.aggregate.variant
        || left->as.aggregate.count != right->as.aggregate.count) return false;
    size_t count = left->as.aggregate.count;
    const BoneHostValue *items = left->as.aggregate.items;
    const BoneHostValue *others = right->as.aggregate.items;
    if (left->kind == BONE_HOST_VALUE_MAP) {
        size_t key = description->members[type->first].type;
        size_t element = description->members[type->first + 1].type;
        for (size_t entry = 0; entry < count; entry += 2) {
            bool found = false;
            for (size_t other = 0; !found && other < count; other += 2) {
                found = values_equal(description, key, &items[entry], &others[other])
                    && values_equal(description, element, &items[entry + 1],
                        &others[other + 1]);
            }
            if (!found) return false;
        }
        return true;
    }
    size_t first = type->first;
    if (left->kind == BONE_HOST_VALUE_ENUM) {
        first = description->variants[type->first + left->as.aggregate.variant].first;
    }
    for (size_t index = 0; index < count; ++index) {
        size_t member = left->kind == BONE_HOST_VALUE_LIST ? type->first : first + index;
        if (!values_equal(description, description->members[member].type, &items[index],
                &others[index])) return false;
    }
    return true;
}

/* `count` values of the members' types, separated by commas, into items. */
static bool read_fields(Reader *reader, size_t first, size_t count, size_t depth,
    BoneHostValue *items) {
    for (size_t index = 0; index < count; ++index) {
        if (index != 0 && !expect(reader, ',')) return false;
        if (!read_value(reader, reader->description->members[first + index].type,
            depth + 1, &items[index])) return false;
    }
    return true;
}

/* The items read so far, moved to a block of the arguments. */
static bool keep_items(Reader *reader, BoneHostValue *value, BoneHostValueKind kind,
    const BoneHostValue *items, size_t count) {
    BoneHostValue *kept = set_aggregate(reader, value, kind, 0, count);
    if (kept == NULL) return false;
    if (count != 0) memcpy(kept, items, count * sizeof(*items));
    return true;
}

static bool read_collection(Reader *reader, size_t type_index, size_t depth,
    BoneHostValue *value) {
    const BoneDescribedType *type = type_at(reader, type_index);
    const BoneProgramDescription *description = reader->description;
    bool map = type->kind == BONE_DESCRIBED_MAP;
    size_t key = map ? description->members[type->first].type : SIZE_MAX;
    size_t element = description->members[type->first + (map ? 1 : 0)].type;
    BoneHostValueKind kind = map ? BONE_HOST_VALUE_MAP : BONE_HOST_VALUE_LIST;
    if (!expect(reader, '[')) return false;
    if ((map && take(reader, ':')) || (!map && take(reader, ']'))) {
        return (!map || expect(reader, ']')) && keep_items(reader, value, kind, NULL, 0);
    }
    BoneHostValue *items = NULL;
    size_t count = 0;
    size_t capacity = 0;
    bool read = true;
    do {
        size_t needed = count + (map ? 2 : 1);
        if (needed > capacity) {
            size_t grown_capacity = capacity == 0 ? 8 : 2 * capacity;
            BoneHostValue *grown = grown_capacity > SIZE_MAX / sizeof(*items) ? NULL
                : realloc(items, grown_capacity * sizeof(*items));
            if (grown == NULL) {
                read = exhausted(reader);
                break;
            }
            items = grown;
            capacity = grown_capacity;
        }
        BoneHostValue *slot = &items[count];
        memset(slot, 0, (map ? 2 : 1) * sizeof(*slot));
        size_t start = reader->at;
        read = read_value(reader, map ? key : element, depth + 1, &slot[0])
            && (!map || (expect(reader, ':')
                && read_value(reader, element, depth + 1, &slot[1])));
        for (size_t earlier = 0; read && map && earlier < count; earlier += 2) {
            if (values_equal(description, key, &items[earlier], &slot[0])) {
                read = reject(reader, "the key at offset %zu is repeated", start);
            }
        }
        if (read) count += map ? 2 : 1;
    } while (read && take(reader, ','));
    read = read && expect(reader, ']') && keep_items(reader, value, kind, items, count);
    free(items);
    return read;
}

/* Bytes, written as a list of bytes: `[0x00, 0x61]`, `[]`. */
static bool read_bytes(Reader *reader, BoneHostValue *value) {
    if (!expect(reader, '[')) return false;
    char *bytes = NULL;
    size_t length = 0;
    size_t capacity = 0;
    bool read = true;
    if (!take(reader, ']')) {
        do {
            skip_space(reader);
            size_t start = reader->at;
            int64_t byte = 0;
            read = read_integer(reader, &byte);
            if (read && (byte < 0 || byte > 255)) {
                read = reject(reader, "the number at offset %zu is not a byte (0 to 255)", start);
            }
            if (read && length == capacity) {
                capacity = capacity == 0 ? 16 : 2 * capacity;
                char *grown = realloc(bytes, capacity);
                if (grown == NULL) read = exhausted(reader);
                else bytes = grown;
            }
            if (read) bytes[length++] = (char)byte;
        } while (read && take(reader, ','));
        read = read && expect(reader, ']');
    }
    read = read && set_text(reader, value, BONE_HOST_VALUE_BYTES, bytes, length);
    free(bytes);
    return read;
}

static bool read_named(Reader *reader, size_t type_index, size_t depth, BoneHostValue *value) {
    const BoneProgramDescription *description = reader->description;
    const BoneDescribedType *type = type_at(reader, type_index);
    if (type->kind == BONE_DESCRIBED_LIST || type->kind == BONE_DESCRIBED_MAP) {
        return read_collection(reader, type_index, depth, value);
    }
    const char *name;
    size_t start = reader->at;
    size_t length = identifier(reader, &name);
    if (!is_name(name, length, type->name)) {
        return reject(reader, "expected a %s at offset %zu", type->name, start);
    }
    switch (type->kind) {
        case BONE_DESCRIBED_RECORD: {
            size_t count = type->count;
            BoneHostValue *items = set_aggregate(reader, value, BONE_HOST_VALUE_RECORD, 0,
                count);
            if (items == NULL) return false;
            if (!expect(reader, '{')) return false;
            /* Fields by name, each once, in any order. */
            const BoneDescribedMember *fields = description->members + type->first;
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
                    if (items[index].kind != BONE_HOST_VALUE_INVALID) {
                        return reject(reader, "field '%.*s' of %s is given twice",
                            (int)field_length, field, type->name);
                    }
                    if (!expect(reader, '=') || !read_value(reader, fields[index].type,
                        depth + 1, &items[index])) return false;
                } while (take(reader, ','));
                if (!expect(reader, '}')) return false;
            }
            for (size_t index = 0; index < count; ++index) {
                if (items[index].kind == BONE_HOST_VALUE_INVALID) {
                    return reject(reader, "field '%s' of %s is missing", fields[index].name,
                        type->name);
                }
            }
            return true;
        }
        case BONE_DESCRIBED_ENUM: {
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
            const BoneDescribedVariant *variant = &description->variants[type->first + chosen];
            BoneHostValue *items = set_aggregate(reader, value, BONE_HOST_VALUE_ENUM, chosen,
                variant->count);
            if (items == NULL) return false;
            if (variant->count == 0) return true;
            return expect(reader, '(')
                && read_fields(reader, variant->first, variant->count, depth, items)
                && expect(reader, ')');
        }
        case BONE_DESCRIBED_DISTINCT:
        case BONE_DESCRIBED_REFINED: {
            BoneHostValue *items = set_aggregate(reader, value, BONE_HOST_VALUE_DISTINCT, 0, 1);
            if (items == NULL) return false;
            return expect(reader, '(') && read_value(reader,
                description->members[type->first].type, depth + 1, &items[0])
                && expect(reader, ')');
        }
        default:
            return reject(reader, "a value of %s cannot be given as an argument", type->name);
    }
}

/* Reads a value of the type into *value. */
static bool read_value(Reader *reader, size_t type_index, size_t depth, BoneHostValue *value) {
    if (depth > VALUE_DEPTH) return reject(reader, "the value is nested too deeply");
    const BoneDescribedType *type = type_at(reader, type_index);
    switch (type->kind) {
        case BONE_DESCRIBED_INT64:
            value->kind = BONE_HOST_VALUE_INT64;
            return read_integer(reader, &value->as.integer);
        case BONE_DESCRIBED_BOOL: {
            const char *start;
            size_t at = reader->at;
            size_t length = identifier(reader, &start);
            bool truth = is_name(start, length, "true");
            if (!truth && !is_name(start, length, "false")) {
                return reject(reader, "expected true or false at offset %zu", at);
            }
            value->kind = BONE_HOST_VALUE_BOOL;
            value->as.boolean = truth;
            return true;
        }
        case BONE_DESCRIBED_TEXT:
            return read_text(reader, value);
        case BONE_DESCRIBED_BYTES:
            return read_bytes(reader, value);
        case BONE_DESCRIBED_UNIT:
            value->kind = BONE_HOST_VALUE_UNIT;
            return expect(reader, '(') && expect(reader, ')');
        case BONE_DESCRIBED_TUPLE: {
            BoneHostValue *items = set_aggregate(reader, value, BONE_HOST_VALUE_TUPLE, 0,
                type->count);
            return items != NULL && expect(reader, '(')
                && read_fields(reader, type->first, type->count, depth, items)
                && expect(reader, ')');
        }
        case BONE_DESCRIBED_FUNCTION:
            return reject(reader, "a function cannot be given as an argument");
        default:
            return read_named(reader, type_index, depth, value);
    }
}

/* One argument as a value of the type: a Text as it is, anything else read. */
static bool read_argument(Reader *reader, size_t type_index, const char *argument,
    BoneHostValue *value) {
    reader->text = argument;
    reader->at = 0;
    reader->reason[0] = '\0';
    if (type_at(reader, type_index)->kind == BONE_DESCRIBED_TEXT) {
        return set_text(reader, value, BONE_HOST_VALUE_TEXT, argument, strlen(argument));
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

static BoneArgumentsOutcome refuse(char *error, size_t capacity, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(error, capacity, format, arguments);
    va_end(arguments);
    return BONE_ARGUMENTS_REJECTED;
}

static bool is_data(const BoneProgramDescription *description, size_t parameter) {
    return description->types[description->parameters[parameter].type].kind
        != BONE_DESCRIBED_CAPABILITY;
}

void bone_program_arguments_free(BoneProgramArguments *arguments) {
    if (arguments == NULL) return;
    while (arguments->blocks != NULL) {
        Block *next = arguments->blocks->next;
        free(arguments->blocks);
        arguments->blocks = next;
    }
    free(arguments->values);
    free(arguments);
}

const BoneHostValue *bone_program_arguments_values(const BoneProgramArguments *arguments) {
    return arguments->values;
}

/* Reads the arguments into owner's values; the outcome. */
static BoneArgumentsOutcome read_all(const BoneProgramDescription *description,
    const char *const *arguments, size_t count, BoneProgramArguments *owner, char *error,
    size_t capacity) {
    /* The data parameters, and how they are written for a message. */
    size_t data = 0;
    size_t last = SIZE_MAX;
    char signature[512] = "";
    size_t signature_length = 0;
    for (size_t index = 0; index < description->parameter_count; ++index) {
        if (!is_data(description, index)) continue;
        const BoneDescribedMember *parameter = &description->parameters[index];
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
        const BoneDescribedType *type
            = &description->types[description->parameters[last].type];
        if (type->kind == BONE_DESCRIBED_LIST) rest = description->members[type->first].type;
    }
    size_t fixed = rest == SIZE_MAX ? data : data - 1;
    if (count < fixed || (rest == SIZE_MAX && count > fixed)) {
        return refuse(error, capacity, "%s takes %s%zu argument%s, but %zu %s given (%s)",
            description->entry, rest == SIZE_MAX ? "" : "at least ", fixed,
            fixed == 1 ? "" : "s", count, count == 1 ? "was" : "were", signature);
    }
    Reader reader = {.description = description, .owner = owner};
    size_t next = 0;
    for (size_t index = 0; index < description->parameter_count; ++index) {
        if (!is_data(description, index)) continue;
        const BoneDescribedMember *parameter = &description->parameters[index];
        BoneHostValue *input = &owner->values[index];
        bool read = true;
        size_t failed = next;
        if (index == last && rest != SIZE_MAX) {
            /* The remaining arguments, each an item of the list. */
            BoneHostValue *items = set_aggregate(&reader, input, BONE_HOST_VALUE_LIST, 0,
                count - next);
            read = items != NULL;
            for (size_t item = 0; read && next < count; ++item) {
                failed = next;
                read = read_argument(&reader, rest, arguments[next++], &items[item]);
            }
        } else {
            read = read_argument(&reader, parameter->type, arguments[next++], input);
        }
        if (reader.exhausted) return BONE_ARGUMENTS_EXHAUSTED;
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
    return BONE_ARGUMENTS_BOUND;
}

BoneArgumentsOutcome bone_program_read_arguments(const BoneProgramDescription *description,
    const char *const *arguments, size_t count, BoneProgramArguments **read, char *error,
    size_t capacity) {
    if (description == NULL || description->entry == NULL || capacity == 0
        || (count != 0 && arguments == NULL)) {
        return BONE_ARGUMENTS_EXHAUSTED;
    }
    error[0] = '\0';
    BoneProgramArguments *owner = calloc(1, sizeof(*owner));
    if (owner == NULL) return BONE_ARGUMENTS_EXHAUSTED;
    owner->values = calloc(description->parameter_count + 1, sizeof(*owner->values));
    if (owner->values == NULL) {
        free(owner);
        return BONE_ARGUMENTS_EXHAUSTED;
    }
    BoneArgumentsOutcome outcome = read_all(description, arguments, count, owner, error,
        capacity);
    if (outcome == BONE_ARGUMENTS_BOUND) {
        *read = owner;
    } else {
        bone_program_arguments_free(owner);
    }
    return outcome;
}
