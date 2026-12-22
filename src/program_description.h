#ifndef BONE_PROGRAM_DESCRIPTION_H
#define BONE_PROGRAM_DESCRIPTION_H

#include "host.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * What a host needs to know about a program to start its entry point and to
 * report what happens, without the program itself: the entry's parameters,
 * the types of its data parameters written out as a table, and the table that
 * turns a source offset into a file, line and column. `bone build` records it
 * in the module it writes (docs/wasm-backend.md, "Module interface").
 */

typedef enum {
    BONE_DESCRIBED_INT64,
    BONE_DESCRIBED_BOOL,
    BONE_DESCRIBED_TEXT,
    BONE_DESCRIBED_UNIT,
    /* Members: the elements. */
    BONE_DESCRIBED_TUPLE,
    /* The prelude's List<T>; member: the element. */
    BONE_DESCRIBED_LIST,
    /* The prelude's Map<K, V>; members: the key, then the value. */
    BONE_DESCRIBED_MAP,
    /* Members: the fields, named, in declaration order. */
    BONE_DESCRIBED_RECORD,
    /* Variants, in declaration order, each with its fields. */
    BONE_DESCRIBED_ENUM,
    /* Member: the representation. */
    BONE_DESCRIBED_DISTINCT,
    /* Member: the representation. A generic refined type is described as
       BONE_DESCRIBED_OTHER: no argument can give a value of one. */
    BONE_DESCRIBED_REFINED,
    /* A capability, which the host supplies. */
    BONE_DESCRIBED_CAPABILITY,
    /* Any other named type: no argument can give a value of it. */
    BONE_DESCRIBED_OTHER,
    /* A function type, which no argument can give either. */
    BONE_DESCRIBED_FUNCTION,
    /* The prelude's Bytes. */
    BONE_DESCRIBED_BYTES,
} BoneDescribedKind;

/* A field, element or parameter: a name (NULL for an element) and a type. */
typedef struct {
    char *name;
    size_t type;
} BoneDescribedMember;

typedef struct {
    char *name;
    /* Its fields: members[first .. first + count). */
    size_t first;
    size_t count;
} BoneDescribedVariant;

typedef struct {
    BoneDescribedKind kind;
    /* The type as source writes it, for messages: `Map<Text, Int64>`. */
    char *written;
    /* A named type's own name, without type arguments; NULL otherwise. */
    char *name;
    /* members[first .. first + count), or variants[...] for an enum. */
    size_t first;
    size_t count;
} BoneDescribedType;

typedef struct {
    char *path;
    /* The file's bytes in the program's aggregated source. */
    size_t start;
    size_t end;
} BoneDescribedFile;

typedef struct {
    /* The path the program was compiled from. */
    char *program;
    /* The entry point's name, which is also its export; NULL when there is
       no entry (a module of tests). */
    char *entry;
    /* Source offset of the entry's declaration. */
    size_t entry_offset;
    /* Whether the entry returns an Int64, the exit status, rather than (). */
    bool returns_status;
    /* Upper bound, in bytes, on the engine stack one level of call depth
       uses; 0 when unknown. Recorded by `bone build`. */
    size_t frame_bytes;
    BoneDescribedMember *parameters;
    size_t parameter_count;
    BoneDescribedType *types;
    size_t type_count;
    BoneDescribedMember *members;
    size_t member_count;
    BoneDescribedVariant *variants;
    size_t variant_count;
    BoneDescribedFile *files;
    size_t file_count;
    /* Length of the aggregated source, and every offset in it at which a
       line begins after a line break (LF, CR or CRLF), ascending. */
    size_t source_length;
    size_t *lines;
    size_t line_count;
} BoneProgramDescription;

void bone_program_description_free(BoneProgramDescription *description);

/* Reads a description a module records (compiler/description.bone writes
   it); NULL on success, else why not (static). */
const char *bone_program_description_decode(const uint8_t *bytes, size_t length,
    BoneProgramDescription *description);

/* Sets the error's file, its offset in that file, and the line and column
   of offset, an offset in the program's aggregated source. */
void bone_program_description_locate(const BoneProgramDescription *description,
    size_t offset, BoneRuntimeError *error);

/*
 * The program arguments, read as the values of the entry's data parameters:
 * values[i] is the value of parameter i, or kind BONE_HOST_VALUE_INVALID for
 * a capability parameter. The values live as long as the arguments.
 */
typedef struct BoneProgramArguments BoneProgramArguments;

/*
 * Reads the program arguments (specification, "Entry points"). An argument
 * for an Int64 is decimal or hexadecimal, for a Bool `true` or `false`, for a
 * Text the argument itself; an argument for any other type is a value as
 * Bone writes it, with texts inside it quoted. A last data parameter of type
 * List<T> takes every remaining argument, each a T. Refined values are read,
 * not checked: the program checks them when it starts. On
 * BONE_ARGUMENTS_REJECTED, error says why; *read is set only on
 * BONE_ARGUMENTS_BOUND.
 */
BoneArgumentsOutcome bone_program_read_arguments(const BoneProgramDescription *description,
    const char *const *arguments, size_t count, BoneProgramArguments **read, char *error,
    size_t capacity);
const BoneHostValue *bone_program_arguments_values(const BoneProgramArguments *arguments);
void bone_program_arguments_free(BoneProgramArguments *arguments);

#endif
