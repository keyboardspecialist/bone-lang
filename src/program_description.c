#include "program_description.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Reading the program description a module records, and locating an offset
 * in the program's source with it. Reading arguments is entry_arguments.c.
 */

/* Version 2 adds directories and host-raised failure to the module interface,
   and version 3 the WebAssembly 2.0 features, tail calls and exception
   handling; the description itself is unchanged, so versions 1 and 2 are
   still read. */
#define FORMAT_VERSION 3u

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

/* Reading: unsigned LEB128 numbers and length-prefixed UTF-8 texts. */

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
    size_t offset, BoneRuntimeError *diagnostic) {
    const char *file = description->program;
    size_t file_start = 0;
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
