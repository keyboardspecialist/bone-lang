#include "program_description.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Building a program description from the IR, recording it in a module and
 * reading it back, and the two things hosts do with it besides reading
 * arguments (entry_arguments.c): locating an offset and writing a value.
 */

/* Enough for any entry point a person writes; stops a runaway generic type. */
#define TYPE_LIMIT 65536u
/* Version 2 adds directories and host-raised failure to the module interface,
   and version 3 the WebAssembly 2.0 features, tail calls and exception
   handling; the description itself is unchanged, so versions 1 and 2 are
   still read. */
#define FORMAT_VERSION 3u

static char *copy_text(const char *text) {
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

void bone_program_description_free(BoneProgramDescription *description) {
    if (description == NULL) return;
    free(description->program);
    free(description->entry);
    for (size_t index = 0; index < description->parameter_count; ++index) {
        free(description->parameters[index].name);
    }
    free(description->parameters);
    for (size_t index = 0; index < description->type_count; ++index) {
        free(description->types[index].written);
        free(description->types[index].name);
    }
    free(description->types);
    for (size_t index = 0; index < description->member_count; ++index) {
        free(description->members[index].name);
    }
    free(description->members);
    for (size_t index = 0; index < description->variant_count; ++index) {
        free(description->variants[index].name);
    }
    free(description->variants);
    for (size_t index = 0; index < description->file_count; ++index) {
        free(description->files[index].path);
    }
    free(description->files);
    free(description->lines);
    memset(description, 0, sizeof(*description));
}

/* Building */

/* What makes two IR types the same described type. */
typedef struct {
    BoneIrTypeKind kind;
    BoneIrDefinitionId definition;
    size_t first;
    size_t count;
} TypeKey;

typedef struct {
    const BoneIr *ir;
    BoneProgramDescription *out;
    size_t type_capacity;
    size_t key_capacity;
    size_t member_capacity;
    size_t variant_capacity;
    TypeKey *keys;
    /* The described type arguments of every key, back to back. */
    size_t *arguments;
    size_t argument_count;
    size_t argument_capacity;
    const char *failure;
} Builder;

/* The generic parameters in scope and the described types they stand for. */
typedef struct Scope {
    const struct Scope *parent;
    size_t offset;
    size_t count;
    const size_t *arguments;
} Scope;

static bool grow(Builder *builder, void **items, size_t *capacity, size_t needed,
    size_t size) {
    if (needed <= *capacity) return true;
    size_t next = *capacity == 0 ? 16 : *capacity;
    while (next < needed) next *= 2;
    void *grown = next > SIZE_MAX / size ? NULL : realloc(*items, next * size);
    if (grown == NULL) {
        builder->failure = "out of memory";
        return false;
    }
    *items = grown;
    *capacity = next;
    return true;
}

/* Reserves count members; the index of the first. */
static size_t reserve_members(Builder *builder, size_t count) {
    BoneProgramDescription *out = builder->out;
    if (!grow(builder, (void **)&out->members, &builder->member_capacity,
            out->member_count + count, sizeof(*out->members))) return SIZE_MAX;
    size_t first = out->member_count;
    memset(out->members + first, 0, count * sizeof(*out->members));
    out->member_count += count;
    return first;
}

static void append(char *buffer, size_t capacity, size_t *length, const char *text) {
    int written = snprintf(buffer + *length, capacity - *length, "%s", text);
    if (written > 0) {
        *length += (size_t)written < capacity - *length
            ? (size_t)written : capacity - *length - 1;
    }
}

/* The written form of a named type with its arguments, as source writes it. */
static char *written_name(Builder *builder, const char *name, const char *open,
    const size_t *arguments, size_t count, const char *close) {
    size_t length = strlen(name) + strlen(open) + strlen(close) + 1;
    for (size_t index = 0; index < count; ++index) {
        length += strlen(builder->out->types[arguments[index]].written) + 2;
    }
    char *text = malloc(length);
    if (text == NULL) {
        builder->failure = "out of memory";
        return NULL;
    }
    size_t used = 0;
    text[0] = '\0';
    append(text, length, &used, name);
    if (count == 0 && name[0] != '\0') return text;
    append(text, length, &used, open);
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) append(text, length, &used, ", ");
        append(text, length, &used, builder->out->types[arguments[index]].written);
    }
    append(text, length, &used, close);
    return text;
}

/* The type with this key, or a new one; SIZE_MAX when building failed. */
static size_t find_or_add(Builder *builder, TypeKey key, const size_t *arguments,
    bool *added) {
    BoneProgramDescription *out = builder->out;
    *added = false;
    for (size_t index = 0; index < out->type_count; ++index) {
        const TypeKey *known = &builder->keys[index];
        if (known->kind == key.kind && known->definition == key.definition
            && known->count == key.count && (key.count == 0 || memcmp(
                builder->arguments + known->first, arguments,
                key.count * sizeof(*arguments)) == 0)) return index;
    }
    if (out->type_count >= TYPE_LIMIT) {
        builder->failure = "the entry point's parameter types are too large to describe";
        return SIZE_MAX;
    }
    if (!grow(builder, (void **)&out->types, &builder->type_capacity, out->type_count + 1,
            sizeof(*out->types))
        || !grow(builder, (void **)&builder->keys, &builder->key_capacity,
            out->type_count + 1, sizeof(*builder->keys))
        || !grow(builder, (void **)&builder->arguments, &builder->argument_capacity,
            builder->argument_count + key.count, sizeof(*builder->arguments))) {
        return SIZE_MAX;
    }
    key.first = builder->argument_count;
    if (key.count != 0) {
        memcpy(builder->arguments + key.first, arguments, key.count * sizeof(*arguments));
    }
    builder->argument_count += key.count;
    size_t index = out->type_count++;
    builder->keys[index] = key;
    memset(&out->types[index], 0, sizeof(out->types[index]));
    out->types[index].definition = BONE_IR_NONE;
    *added = true;
    return index;
}

static size_t describe(Builder *builder, BoneIrTypeId type_id, const Scope *scope);

/* Describes each of the IR types; false when building failed. */
static bool describe_all(Builder *builder, const BoneIrTypeId *types, size_t count,
    const Scope *scope, size_t *described) {
    for (size_t index = 0; index < count; ++index) {
        described[index] = describe(builder, types[index], scope);
        if (described[index] == SIZE_MAX) return false;
    }
    return true;
}

static bool describe_members(Builder *builder, size_t first, const BoneIrField *fields,
    size_t count, bool named, const Scope *scope) {
    for (size_t index = 0; index < count; ++index) {
        size_t type = describe(builder, fields[index].type, scope);
        if (type == SIZE_MAX) return false;
        BoneDescribedMember *member = &builder->out->members[first + index];
        member->type = type;
        if (named) {
            member->name = copy_text(fields[index].name);
            if (member->name == NULL) {
                builder->failure = "out of memory";
                return false;
            }
        }
    }
    return true;
}

static size_t describe_nominal(Builder *builder, BoneIrTypeId type_id, const Scope *scope) {
    const BoneIr *ir = builder->ir;
    const BoneIrType *type = &ir->types[type_id];
    const BoneIrDefinition *definition = &ir->definitions[type->definition];
    size_t *arguments = type->argument_count == 0 ? NULL
        : malloc(type->argument_count * sizeof(*arguments));
    if (type->argument_count != 0 && arguments == NULL) {
        builder->failure = "out of memory";
        return SIZE_MAX;
    }
    bool added = false;
    size_t index = describe_all(builder, ir->type_ids + type->argument_offset,
        type->argument_count, scope, arguments)
        ? find_or_add(builder, (TypeKey){BONE_IR_TYPE_NOMINAL, type->definition, 0,
            type->argument_count}, arguments, &added)
        : SIZE_MAX;
    if (!added) {
        free(arguments);
        return index;
    }
    BoneProgramDescription *out = builder->out;
    char *written = written_name(builder, definition->name, "<", arguments,
        type->argument_count, ">");
    char *name = copy_text(definition->name);
    out->types[index].written = written;
    out->types[index].name = name;
    out->types[index].definition = type->definition;
    if (written == NULL || name == NULL) {
        builder->failure = "out of memory";
        free(arguments);
        return SIZE_MAX;
    }
    Scope inner = {
        .parent = scope,
        .offset = definition->generic_parameters.offset,
        .count = type->argument_count,
        .arguments = arguments,
    };
    BoneIrTypeId element = BONE_IR_NONE;
    BoneIrTypeId key = BONE_IR_NONE;
    bool built = true;
    BoneDescribedKind kind = BONE_DESCRIBED_OTHER;
    size_t first = 0;
    size_t count = 0;
    if (bone_ir_type_is_bytes(ir, type_id)) {
        kind = BONE_DESCRIBED_BYTES;
    } else if (bone_ir_type_list_element(ir, type_id, &element)
        || bone_ir_type_map_entry(ir, type_id, &key, &element)) {
        kind = key == BONE_IR_NONE ? BONE_DESCRIBED_LIST : BONE_DESCRIBED_MAP;
        count = key == BONE_IR_NONE ? 1 : 2;
        first = reserve_members(builder, count);
        BoneIrTypeId items[2] = {key == BONE_IR_NONE ? element : key, element};
        size_t described[2];
        built = first != SIZE_MAX && describe_all(builder, items, count, scope, described);
        for (size_t item = 0; built && item < count; ++item) {
            out->members[first + item].type = described[item];
        }
    } else if (definition->kind == BONE_IR_DEFINITION_RECORD) {
        kind = BONE_DESCRIBED_RECORD;
        count = definition->fields.count;
        first = reserve_members(builder, count);
        built = first != SIZE_MAX && describe_members(builder, first,
            ir->fields + definition->fields.offset, count, true, &inner);
    } else if (definition->kind == BONE_IR_DEFINITION_ENUM) {
        kind = BONE_DESCRIBED_ENUM;
        count = definition->variants.count;
        out->types[index].variant_base = definition->variants.offset;
        built = grow(builder, (void **)&out->variants, &builder->variant_capacity,
            out->variant_count + count, sizeof(*out->variants));
        first = out->variant_count;
        if (built) {
            memset(out->variants + first, 0, count * sizeof(*out->variants));
            out->variant_count += count;
        }
        /* Every variant's members are reserved before any is described. */
        for (size_t variant = 0; built && variant < count; ++variant) {
            const BoneIrVariant *source = &ir->variants[definition->variants.offset + variant];
            BoneDescribedVariant *target = &out->variants[first + variant];
            target->name = copy_text(source->name);
            target->count = source->fields.count;
            target->first = reserve_members(builder, target->count);
            built = target->name != NULL && target->first != SIZE_MAX;
            if (target->name == NULL) builder->failure = "out of memory";
        }
        for (size_t variant = 0; built && variant < count; ++variant) {
            const BoneIrVariant *source = &ir->variants[definition->variants.offset + variant];
            built = describe_members(builder, out->variants[first + variant].first,
                ir->fields + source->fields.offset, source->fields.count, false, &inner);
        }
    } else if (definition->kind == BONE_IR_DEFINITION_DISTINCT
        || (definition->kind == BONE_IR_DEFINITION_REFINED && type->argument_count == 0)) {
        /* A program checks the refined values among its arguments, but not
           those of a generic refined type, which no argument can give. */
        kind = definition->kind == BONE_IR_DEFINITION_REFINED ? BONE_DESCRIBED_REFINED
            : BONE_DESCRIBED_DISTINCT;
        count = 1;
        first = reserve_members(builder, 1);
        size_t representation = first == SIZE_MAX ? SIZE_MAX
            : describe(builder, definition->representation, &inner);
        built = representation != SIZE_MAX;
        if (built) out->members[first].type = representation;
    } else if (definition->kind == BONE_IR_DEFINITION_CAPABILITY) {
        kind = BONE_DESCRIBED_CAPABILITY;
    }
    out->types[index].kind = kind;
    out->types[index].first = first;
    out->types[index].count = count;
    free(arguments);
    return built ? index : SIZE_MAX;
}

static size_t describe(Builder *builder, BoneIrTypeId type_id, const Scope *scope) {
    const BoneIr *ir = builder->ir;
    if (type_id >= ir->type_count) {
        builder->failure = "the entry point's parameter types cannot be described";
        return SIZE_MAX;
    }
    const BoneIrType *type = &ir->types[type_id];
    bool added = false;
    size_t index;
    switch (type->kind) {
        case BONE_IR_TYPE_PARAMETER:
            for (const Scope *found = scope; found != NULL; found = found->parent) {
                if (type->definition >= found->offset
                    && type->definition - found->offset < found->count) {
                    return found->arguments[type->definition - found->offset];
                }
            }
            builder->failure = "the entry point's parameter types cannot be described";
            return SIZE_MAX;
        case BONE_IR_TYPE_NOMINAL:
            if (type->definition < ir->definition_count) {
                return describe_nominal(builder, type_id, scope);
            }
            break;
        case BONE_IR_TYPE_TUPLE: {
            size_t *elements = type->argument_count == 0 ? NULL
                : malloc(type->argument_count * sizeof(*elements));
            if (type->argument_count != 0 && elements == NULL) {
                builder->failure = "out of memory";
                return SIZE_MAX;
            }
            index = describe_all(builder, ir->type_ids + type->argument_offset,
                type->argument_count, scope, elements)
                ? find_or_add(builder, (TypeKey){BONE_IR_TYPE_TUPLE, BONE_IR_NONE, 0,
                    type->argument_count}, elements, &added)
                : SIZE_MAX;
            if (added) {
                BoneDescribedType *described = &builder->out->types[index];
                described->kind = BONE_DESCRIBED_TUPLE;
                described->written = written_name(builder, "", "(", elements,
                    type->argument_count, ")");
                described->count = type->argument_count;
                described->first = reserve_members(builder, type->argument_count);
                if (described->written == NULL || described->first == SIZE_MAX) {
                    index = SIZE_MAX;
                } else {
                    for (size_t element = 0; element < type->argument_count; ++element) {
                        builder->out->members[described->first + element].type
                            = elements[element];
                    }
                }
            }
            free(elements);
            return index;
        }
        default:
            break;
    }
    static const struct {
        BoneDescribedKind kind;
        const char *written;
    } simple[] = {
        [BONE_IR_TYPE_INT64] = {BONE_DESCRIBED_INT64, "Int64"},
        [BONE_IR_TYPE_BOOL] = {BONE_DESCRIBED_BOOL, "Bool"},
        [BONE_IR_TYPE_TEXT] = {BONE_DESCRIBED_TEXT, "Text"},
        [BONE_IR_TYPE_UNIT] = {BONE_DESCRIBED_UNIT, "()"},
    };
    bool plain = type->kind <= BONE_IR_TYPE_UNIT;
    BoneIrTypeKind key = plain ? type->kind : BONE_IR_TYPE_FUNCTION;
    index = find_or_add(builder, (TypeKey){key, BONE_IR_NONE, 0, 0}, NULL, &added);
    if (added) {
        BoneDescribedType *described = &builder->out->types[index];
        described->kind = plain ? simple[type->kind].kind : BONE_DESCRIBED_FUNCTION;
        described->written = copy_text(plain ? simple[type->kind].written : "a function");
        if (described->written == NULL) {
            builder->failure = "out of memory";
            return SIZE_MAX;
        }
    }
    return index;
}

static bool describe_entry(Builder *builder, BoneIrCallableId entry) {
    const BoneIr *ir = builder->ir;
    BoneProgramDescription *out = builder->out;
    const BoneIrCallable *callable = &ir->callables[entry];
    out->entry = copy_text(callable->name);
    out->entry_offset = callable->span.start;
    out->result = ir->types[callable->result].kind == BONE_IR_TYPE_UNIT
        ? BONE_ENTRYPOINT_RESULT_UNIT : BONE_ENTRYPOINT_RESULT_INT64;
    size_t count = callable->parameters.count;
    out->parameters = count == 0 ? NULL : calloc(count, sizeof(*out->parameters));
    if (out->entry == NULL || (count != 0 && out->parameters == NULL)) {
        builder->failure = "out of memory";
        return false;
    }
    out->parameter_count = count;
    for (size_t index = 0; index < count; ++index) {
        const BoneIrLocal *local = &ir->locals[ir->roots[callable->parameters.offset + index]];
        out->parameters[index].name = copy_text(local->name);
        out->parameters[index].type = describe(builder, local->type, NULL);
        if (out->parameters[index].name == NULL) builder->failure = "out of memory";
        if (out->parameters[index].name == NULL
            || out->parameters[index].type == SIZE_MAX) return false;
    }
    return true;
}

static bool describe_source(Builder *builder) {
    const BoneIr *ir = builder->ir;
    BoneProgramDescription *out = builder->out;
    out->program = copy_text(ir->source_path == NULL ? "" : ir->source_path);
    out->files = ir->file_count == 0 ? NULL : calloc(ir->file_count, sizeof(*out->files));
    if (out->program == NULL || (ir->file_count != 0 && out->files == NULL)) return false;
    for (size_t index = 0; index < ir->file_count; ++index) {
        out->files[index].path = copy_text(ir->files[index].path);
        out->files[index].start = ir->files[index].aggregate_start;
        out->files[index].end = ir->files[index].aggregate_end;
        if (out->files[index].path == NULL) return false;
        out->file_count = index + 1;
    }
    out->source_length = ir->source_bytes == NULL ? 0 : ir->source_length;
    size_t capacity = 0;
    for (size_t index = 0; index < out->source_length; ++index) {
        char byte = ir->source_bytes[index];
        if (byte == '\r' && index + 1 < out->source_length
            && ir->source_bytes[index + 1] == '\n') ++index;
        if (byte != '\r' && byte != '\n') continue;
        if (!grow(builder, (void **)&out->lines, &capacity, out->line_count + 1,
                sizeof(*out->lines))) return false;
        out->lines[out->line_count++] = index + 1;
    }
    return true;
}

bool bone_program_description_build(const BoneIr *ir, BoneIrCallableId entry,
    BoneProgramDescription *description, const char **reason) {
    memset(description, 0, sizeof(*description));
    Builder builder = {.ir = ir, .out = description};
    bool built = describe_source(&builder)
        && (entry == BONE_IR_NONE || describe_entry(&builder, entry));
    free(builder.keys);
    free(builder.arguments);
    if (!built) {
        *reason = builder.failure != NULL ? builder.failure : "out of memory";
        bone_program_description_free(description);
    }
    return built;
}

/* Recording: unsigned LEB128 numbers and length-prefixed UTF-8 texts. */

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool failed;
} Bytes;

static void put_byte(Bytes *bytes, uint8_t byte) {
    if (bytes->failed) return;
    if (bytes->length == bytes->capacity) {
        size_t capacity = bytes->capacity == 0 ? 256 : bytes->capacity * 2;
        uint8_t *grown = capacity < bytes->capacity ? NULL : realloc(bytes->data, capacity);
        if (grown == NULL) {
            bytes->failed = true;
            return;
        }
        bytes->data = grown;
        bytes->capacity = capacity;
    }
    bytes->data[bytes->length++] = byte;
}

static void put_number(Bytes *bytes, size_t value) {
    do {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        put_byte(bytes, value != 0 ? (uint8_t)(byte | 0x80) : byte);
    } while (value != 0);
}

static void put_text(Bytes *bytes, const char *text) {
    size_t length = text == NULL ? 0 : strlen(text);
    put_number(bytes, length);
    for (size_t index = 0; index < length; ++index) put_byte(bytes, (uint8_t)text[index]);
}

static void put_members(Bytes *bytes, const BoneProgramDescription *description,
    size_t first, size_t count) {
    put_number(bytes, count);
    for (size_t index = 0; index < count; ++index) {
        put_text(bytes, description->members[first + index].name);
        put_number(bytes, description->members[first + index].type);
    }
}

uint8_t *bone_program_description_encode(const BoneProgramDescription *description,
    size_t *length) {
    Bytes bytes = {0};
    put_number(&bytes, FORMAT_VERSION);
    put_text(&bytes, description->program);
    put_text(&bytes, description->entry);
    put_number(&bytes, description->entry_offset);
    put_number(&bytes, description->result == BONE_ENTRYPOINT_RESULT_UNIT ? 0 : 1);
    put_number(&bytes, description->frame_bytes);
    put_number(&bytes, description->parameter_count);
    for (size_t index = 0; index < description->parameter_count; ++index) {
        put_text(&bytes, description->parameters[index].name);
        put_number(&bytes, description->parameters[index].type);
    }
    put_number(&bytes, description->type_count);
    for (size_t index = 0; index < description->type_count; ++index) {
        const BoneDescribedType *type = &description->types[index];
        put_number(&bytes, (size_t)type->kind);
        put_text(&bytes, type->written);
        put_text(&bytes, type->name);
        if (type->kind == BONE_DESCRIBED_ENUM) {
            put_number(&bytes, type->count);
            for (size_t variant = 0; variant < type->count; ++variant) {
                const BoneDescribedVariant *item = &description->variants[type->first + variant];
                put_text(&bytes, item->name);
                put_members(&bytes, description, item->first, item->count);
            }
        } else {
            put_members(&bytes, description, type->first, type->count);
        }
    }
    put_number(&bytes, description->file_count);
    for (size_t index = 0; index < description->file_count; ++index) {
        put_text(&bytes, description->files[index].path);
        put_number(&bytes, description->files[index].start);
        put_number(&bytes, description->files[index].end);
    }
    put_number(&bytes, description->source_length);
    put_number(&bytes, description->line_count);
    for (size_t index = 0; index < description->line_count; ++index) {
        put_number(&bytes, description->lines[index]
            - (index == 0 ? 0 : description->lines[index - 1]));
    }
    if (bytes.failed) {
        free(bytes.data);
        return NULL;
    }
    *length = bytes.length;
    return bytes.data;
}

typedef struct {
    const uint8_t *data;
    size_t length;
    size_t offset;
    bool failed;
} Reader;

static size_t take_number(Reader *reader) {
    size_t value = 0;
    for (unsigned shift = 0; !reader->failed && shift < 64; shift += 7) {
        if (reader->offset == reader->length) break;
        uint8_t byte = reader->data[reader->offset++];
        value |= (size_t)(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0) return value;
    }
    reader->failed = true;
    return 0;
}

/* A count of items each at least one byte long, so it cannot exceed what is left. */
static size_t take_count(Reader *reader) {
    size_t count = take_number(reader);
    if (count > reader->length - reader->offset) reader->failed = true;
    return reader->failed ? 0 : count;
}

/* An owned text, or NULL for an empty one when empty_is_null. */
static char *take_text(Reader *reader, bool empty_is_null) {
    size_t length = take_number(reader);
    if (reader->failed || length > reader->length - reader->offset
        || memchr(reader->data + reader->offset, '\0', length) != NULL) {
        reader->failed = true;
        return NULL;
    }
    const uint8_t *start = reader->data + reader->offset;
    reader->offset += length;
    if (length == 0 && empty_is_null) return NULL;
    char *text = malloc(length + 1);
    if (text == NULL) {
        reader->failed = true;
        return NULL;
    }
    memcpy(text, start, length);
    text[length] = '\0';
    return text;
}

static void *take_array(Reader *reader, size_t count, size_t size) {
    if (reader->failed || count == 0) return NULL;
    void *items = calloc(count, size);
    if (items == NULL) reader->failed = true;
    return items;
}

static bool add_members(Reader *reader, BoneProgramDescription *out, size_t *capacity,
    size_t *first, size_t *count) {
    *count = take_count(reader);
    *first = out->member_count;
    size_t needed = out->member_count + *count;
    if (reader->failed) return false;
    if (needed > *capacity) {
        size_t next = *capacity == 0 ? 16 : *capacity;
        while (next < needed) next *= 2;
        BoneDescribedMember *members = realloc(out->members, next * sizeof(*members));
        if (members == NULL) {
            reader->failed = true;
            return false;
        }
        out->members = members;
        *capacity = next;
    }
    for (size_t index = 0; index < *count && !reader->failed; ++index) {
        BoneDescribedMember *member = &out->members[out->member_count];
        member->name = take_text(reader, true);
        member->type = take_number(reader);
        ++out->member_count;
    }
    return !reader->failed;
}

/* Whether every type index in the description names a type. */
static bool indices_valid(const BoneProgramDescription *out) {
    for (size_t index = 0; index < out->parameter_count; ++index) {
        if (out->parameters[index].type >= out->type_count) return false;
    }
    for (size_t index = 0; index < out->member_count; ++index) {
        if (out->members[index].type >= out->type_count) return false;
    }
    for (size_t index = 0; index < out->type_count; ++index) {
        const BoneDescribedType *type = &out->types[index];
        size_t needed = type->kind == BONE_DESCRIBED_LIST || type->kind == BONE_DESCRIBED_DISTINCT
            || type->kind == BONE_DESCRIBED_REFINED ? 1 : type->kind == BONE_DESCRIBED_MAP ? 2
            : SIZE_MAX;
        if (type->kind > BONE_DESCRIBED_BYTES || type->written == NULL
            || (needed != SIZE_MAX && type->count != needed)) return false;
        bool named = type->kind >= BONE_DESCRIBED_RECORD && type->kind <= BONE_DESCRIBED_OTHER;
        if (named && type->name == NULL) return false;
    }
    for (size_t index = 1; index < out->line_count; ++index) {
        if (out->lines[index] < out->lines[index - 1]) return false;
    }
    return out->entry == NULL || out->entry_offset <= out->source_length;
}

const char *bone_program_description_decode(const uint8_t *bytes, size_t length,
    BoneProgramDescription *out) {
    memset(out, 0, sizeof(*out));
    Reader reader = {.data = bytes, .length = length};
    size_t version = take_number(&reader);
    if (version < 1 || version > FORMAT_VERSION || reader.failed) {
        return "the module was written by an incompatible version of bone build";
    }
    out->program = take_text(&reader, false);
    out->entry = take_text(&reader, true);
    out->entry_offset = take_number(&reader);
    size_t result = take_number(&reader);
    out->result = result == 0 ? BONE_ENTRYPOINT_RESULT_UNIT : BONE_ENTRYPOINT_RESULT_INT64;
    out->frame_bytes = take_number(&reader);
    out->parameter_count = take_count(&reader);
    out->parameters = take_array(&reader, out->parameter_count, sizeof(*out->parameters));
    for (size_t index = 0; index < out->parameter_count && !reader.failed; ++index) {
        out->parameters[index].name = take_text(&reader, false);
        out->parameters[index].type = take_number(&reader);
    }
    size_t member_capacity = 0;
    size_t type_count = take_count(&reader);
    out->types = take_array(&reader, type_count, sizeof(*out->types));
    size_t variant_capacity = 0;
    for (size_t index = 0; index < type_count && !reader.failed; ++index) {
        BoneDescribedType *type = &out->types[index];
        out->type_count = index + 1;
        type->definition = BONE_IR_NONE;
        type->kind = (BoneDescribedKind)take_number(&reader);
        type->written = take_text(&reader, false);
        type->name = take_text(&reader, true);
        if (type->kind != BONE_DESCRIBED_ENUM) {
            (void)add_members(&reader, out, &member_capacity, &type->first, &type->count);
        } else {
            type->count = take_count(&reader);
            type->first = out->variant_count;
            size_t needed = out->variant_count + type->count;
            if (!reader.failed && needed > variant_capacity) {
                size_t next = variant_capacity == 0 ? 16 : variant_capacity;
                while (next < needed) next *= 2;
                BoneDescribedVariant *variants = realloc(out->variants,
                    next * sizeof(*variants));
                if (variants == NULL) reader.failed = true;
                else {
                    out->variants = variants;
                    variant_capacity = next;
                }
            }
            for (size_t variant = 0; variant < type->count && !reader.failed; ++variant) {
                BoneDescribedVariant *item = &out->variants[out->variant_count++];
                memset(item, 0, sizeof(*item));
                item->name = take_text(&reader, false);
                (void)add_members(&reader, out, &member_capacity, &item->first, &item->count);
            }
        }
    }
    out->file_count = take_count(&reader);
    out->files = take_array(&reader, out->file_count, sizeof(*out->files));
    for (size_t index = 0; index < out->file_count && !reader.failed; ++index) {
        out->files[index].path = take_text(&reader, false);
        out->files[index].start = take_number(&reader);
        out->files[index].end = take_number(&reader);
    }
    out->source_length = take_number(&reader);
    out->line_count = take_count(&reader);
    out->lines = take_array(&reader, out->line_count, sizeof(*out->lines));
    for (size_t index = 0; index < out->line_count && !reader.failed; ++index) {
        size_t delta = take_number(&reader);
        size_t previous = index == 0 ? 0 : out->lines[index - 1];
        if (delta > SIZE_MAX - previous) reader.failed = true;
        else out->lines[index] = previous + delta;
    }
    if (reader.failed || reader.offset != reader.length || out->program == NULL
        || !indices_valid(out)) {
        bone_program_description_free(out);
        return "the module's description is malformed";
    }
    return NULL;
}

/* Locating */

void bone_program_description_locate(const BoneProgramDescription *description,
    size_t offset, BoneInterpreterDiagnostic *diagnostic) {
    const char *file = description->program;
    size_t file_start = 0;
    diagnostic->span = (BoneSpan){offset, offset};
    diagnostic->file_offset = offset;
    for (size_t index = 0; index < description->file_count; ++index) {
        if (offset >= description->files[index].start
            && offset <= description->files[index].end) {
            file = description->files[index].path;
            file_start = description->files[index].start;
            diagnostic->file_offset = offset - file_start;
            break;
        }
    }
    if (offset <= description->source_length) {
        /* The lines that begin in (file_start, offset]: the first at or after
           file_start + 1, up to the last at or before offset. */
        size_t low = 0;
        size_t high = description->line_count;
        while (low < high) {
            size_t middle = low + (high - low) / 2;
            if (description->lines[middle] <= file_start) low = middle + 1;
            else high = middle;
        }
        size_t first = low;
        high = description->line_count;
        while (low < high) {
            size_t middle = low + (high - low) / 2;
            if (description->lines[middle] <= offset) low = middle + 1;
            else high = middle;
        }
        diagnostic->line = 1 + (low - first);
        size_t line_start = low == first ? file_start : description->lines[low - 1];
        diagnostic->column = offset - line_start + 1;
    }
    if (file != NULL) {
        (void)snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", file);
    }
}

/* Writing values */

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} Text;

static void put(Text *text, const char *bytes, size_t length) {
    if (text->failed) return;
    if (length >= text->capacity - text->length) {
        size_t capacity = text->capacity == 0 ? 64 : text->capacity;
        while (length >= capacity - text->length) capacity *= 2;
        char *grown = realloc(text->data, capacity);
        if (grown == NULL) {
            text->failed = true;
            return;
        }
        text->data = grown;
        text->capacity = capacity;
    }
    memcpy(text->data + text->length, bytes, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static void puts_text(Text *text, const char *string) {
    put(text, string, strlen(string));
}

/* Values read from arguments are at most a few dozen levels deep. */
static void render(const BoneProgramDescription *description, size_t type_index,
    const BoneInterpreterValue *value, Text *out) {
    const BoneDescribedType *type = &description->types[type_index];
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_INT64: {
            char digits[32];
            (void)snprintf(digits, sizeof(digits), "%lld", (long long)value->as.integer);
            puts_text(out, digits);
            return;
        }
        case BONE_INTERPRETER_VALUE_BOOL:
            puts_text(out, value->as.boolean ? "true" : "false");
            return;
        case BONE_INTERPRETER_VALUE_UNIT:
            puts_text(out, "()");
            return;
        case BONE_INTERPRETER_VALUE_TEXT:
            puts_text(out, "\"");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte = value->as.text.bytes[index];
                const char *escape = byte == '"' ? "\\\"" : byte == '\\' ? "\\\\"
                    : byte == '\n' ? "\\n" : byte == '\r' ? "\\r"
                    : byte == '\t' ? "\\t" : NULL;
                if (escape != NULL) {
                    puts_text(out, escape);
                } else if ((unsigned char)byte < 32 || byte == 127) {
                    /* Another control character, as the escape that reads
                       back as it: "\u{1B}". */
                    char code[8];
                    (void)snprintf(code, sizeof(code), "\\u{%X}", (unsigned int)byte);
                    puts_text(out, code);
                } else {
                    put(out, &byte, 1);
                }
            }
            puts_text(out, "\"");
            return;
        case BONE_INTERPRETER_VALUE_BYTES:
            puts_text(out, "[");
            for (size_t index = 0; index < value->as.text.length; ++index) {
                char byte[8];
                (void)snprintf(byte, sizeof(byte), "%s0x%02x", index == 0 ? "" : ", ",
                    (unsigned int)(unsigned char)value->as.text.bytes[index]);
                puts_text(out, byte);
            }
            puts_text(out, "]");
            return;
        case BONE_INTERPRETER_VALUE_TUPLE:
            puts_text(out, "(");
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (index != 0) puts_text(out, ", ");
                render(description, description->members[type->first + index].type,
                    &value->as.aggregate.fields[index], out);
            }
            puts_text(out, ")");
            return;
        case BONE_INTERPRETER_VALUE_RECORD: {
            bool empty = value->as.aggregate.field_count == 0;
            puts_text(out, type->name);
            puts_text(out, empty ? " {" : " { ");
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                const BoneDescribedMember *field = &description->members[type->first + index];
                if (index != 0) puts_text(out, ", ");
                puts_text(out, field->name);
                puts_text(out, " = ");
                render(description, field->type, &value->as.aggregate.fields[index], out);
            }
            puts_text(out, empty ? "}" : " }");
            return;
        }
        case BONE_INTERPRETER_VALUE_ENUM: {
            const BoneDescribedVariant *variant = &description->variants[type->first
                + (value->as.aggregate.variant - type->variant_base)];
            puts_text(out, type->name);
            puts_text(out, ".");
            puts_text(out, variant->name);
            if (value->as.aggregate.field_count == 0) return;
            puts_text(out, "(");
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (index != 0) puts_text(out, ", ");
                render(description, description->members[variant->first + index].type,
                    &value->as.aggregate.fields[index], out);
            }
            puts_text(out, ")");
            return;
        }
        case BONE_INTERPRETER_VALUE_DISTINCT:
            puts_text(out, type->name);
            puts_text(out, "(");
            render(description, description->members[type->first].type,
                value->as.distinct.value, out);
            puts_text(out, ")");
            return;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            bool map = value->kind == BONE_INTERPRETER_VALUE_MAP;
            const BoneInterpreterCollection *collection = value->as.collection;
            puts_text(out, "[");
            if (map && collection->count == 0) puts_text(out, ":");
            for (size_t index = 0; index < collection->count; ++index) {
                if (index != 0) puts_text(out, ", ");
                if (map) {
                    render(description, description->members[type->first].type,
                        &collection->items[2 * index], out);
                    puts_text(out, ": ");
                    render(description, description->members[type->first + 1].type,
                        &collection->items[2 * index + 1], out);
                } else {
                    render(description, description->members[type->first].type,
                        &collection->items[index], out);
                }
            }
            puts_text(out, "]");
            return;
        }
        default:
            return;
    }
}

char *bone_program_description_render(const BoneProgramDescription *description,
    size_t type, const BoneInterpreterValue *value) {
    Text out = {0};
    puts_text(&out, "");
    render(description, type, value, &out);
    if (out.failed) {
        free(out.data);
        return NULL;
    }
    return out.data;
}
