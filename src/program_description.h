#ifndef BONE_PROGRAM_DESCRIPTION_H
#define BONE_PROGRAM_DESCRIPTION_H

#include "bone/compilation.h"
#include "bone/interpreter.h"
#include "bone/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * What a host needs to know about a program to start its entry point and to
 * report what happens, without the program itself: the entry's parameters,
 * the types of its data parameters written out as a table, and the table that
 * turns a source offset into a file, line and column. `bone build` records it
 * in the module it writes (docs/wasm-backend.md, "Module interface"); `bone
 * run` builds it from the IR to read the program arguments.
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
    /* Built from the IR only, for the interpreter: the definition, and the
       IR id of an enum's first variant. BONE_IR_NONE and 0 when decoded. */
    BoneIrDefinitionId definition;
    BoneIrVariantId variant_base;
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
    BoneEntrypointResultKind result;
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

/*
 * Describes the program; entry may be BONE_IR_NONE for the source locations
 * only. On failure *reason says why (static: "out of memory" when memory ran
 * out) and the description is left empty.
 */
bool bone_program_description_build(const BoneIr *ir, BoneIrCallableId entry,
    BoneProgramDescription *description, const char **reason);
void bone_program_description_free(BoneProgramDescription *description);

/* The description as `bone build` records it; NULL when memory runs out. */
uint8_t *bone_program_description_encode(const BoneProgramDescription *description,
    size_t *length);
/* Reads a recorded description; NULL on success, else why not (static). */
const char *bone_program_description_decode(const uint8_t *bytes, size_t length,
    BoneProgramDescription *description);

/* As bone_interpreter_diagnostic_locate: the file, line and column of offset. */
void bone_program_description_locate(const BoneProgramDescription *description,
    size_t offset, BoneInterpreterDiagnostic *diagnostic);

/* A value of the type, written as the interpreter writes it; NULL on exhaustion. */
char *bone_program_description_render(const BoneProgramDescription *description,
    size_t type, const BoneInterpreterValue *value);

/*
 * Reads the program arguments as the values of the entry's data parameters
 * (see bone_host_registry_bind_arguments): values has one slot per parameter,
 * initialized; the data parameters' slots are filled. On
 * BONE_ARGUMENTS_REJECTED, error says why. Refined values are read, not
 * checked: the program checks them when it starts.
 */
BoneArgumentsOutcome bone_program_read_arguments(const BoneProgramDescription *description,
    const char *const *arguments, size_t count, BoneInterpreterValue *values, char *error,
    size_t capacity);

/*
 * The message of BONE-RUNTIME-REFINEMENT-VIOLATION for an entry argument
 * holding a value of the refined type `refined` that does not satisfy its
 * predicate: the prefix names the argument (its position among the data
 * parameters, counted from 1, and the parameter), the rest names the type.
 * Both back ends report it at the entry point's declaration. The prefix is
 * NULL when memory runs out.
 */
char *bone_program_argument_violation_prefix(const BoneProgramDescription *description,
    size_t parameter);
#define BONE_ARGUMENT_VIOLATION_FORMAT "the predicate of %s does not hold"

#endif
