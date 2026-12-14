#ifndef SOL_PROGRAM_DESCRIPTION_H
#define SOL_PROGRAM_DESCRIPTION_H

#include "sol/compilation.h"
#include "sol/interpreter.h"
#include "sol/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * What a host needs to know about a program to start its entry point and to
 * report what happens, without the program itself: the entry's parameters,
 * the types of its data parameters written out as a table, and the table that
 * turns a source offset into a file, line and column. `sol build` records it
 * in the module it writes (docs/wasm-backend.md, "Module interface"); `sol
 * run` builds it from the IR to read the program arguments.
 */

typedef enum {
    SOL_DESCRIBED_INT64,
    SOL_DESCRIBED_BOOL,
    SOL_DESCRIBED_TEXT,
    SOL_DESCRIBED_UNIT,
    /* Members: the elements. */
    SOL_DESCRIBED_TUPLE,
    /* The prelude's List<T>; member: the element. */
    SOL_DESCRIBED_LIST,
    /* The prelude's Map<K, V>; members: the key, then the value. */
    SOL_DESCRIBED_MAP,
    /* Members: the fields, named, in declaration order. */
    SOL_DESCRIBED_RECORD,
    /* Variants, in declaration order, each with its fields. */
    SOL_DESCRIBED_ENUM,
    /* Member: the representation. */
    SOL_DESCRIBED_DISTINCT,
    /* Member: the representation; checked by the module's export `checker`. */
    SOL_DESCRIBED_REFINED,
    /* A capability, which the host supplies. */
    SOL_DESCRIBED_CAPABILITY,
    /* Any other named type: no argument can give a value of it. */
    SOL_DESCRIBED_OTHER,
    /* A function type, which no argument can give either. */
    SOL_DESCRIBED_FUNCTION,
} SolDescribedKind;

/* A field, element or parameter: a name (NULL for an element) and a type. */
typedef struct {
    char *name;
    size_t type;
} SolDescribedMember;

typedef struct {
    char *name;
    /* Its fields: members[first .. first + count). */
    size_t first;
    size_t count;
} SolDescribedVariant;

typedef struct {
    SolDescribedKind kind;
    /* The type as source writes it, for messages: `Map<Text, Int64>`. */
    char *written;
    /* A named type's own name, without type arguments; NULL otherwise. */
    char *name;
    /* members[first .. first + count), or variants[...] for an enum. */
    size_t first;
    size_t count;
    /* A refined type's predicate check export, or NULL when the type is
       generic and its values cannot be checked. */
    char *checker;
    /* Built from the IR only, for the interpreter: the definition, and the
       IR id of an enum's first variant. SOL_IR_NONE and 0 when decoded. */
    SolIrDefinitionId definition;
    SolIrVariantId variant_base;
} SolDescribedType;

typedef struct {
    char *path;
    /* The file's bytes in the program's aggregated source. */
    size_t start;
    size_t end;
} SolDescribedFile;

typedef struct {
    /* The path the program was compiled from. */
    char *program;
    /* The entry point's name, which is also its export; NULL when there is
       no entry (a module of tests). */
    char *entry;
    /* Source offset of the entry's declaration. */
    size_t entry_offset;
    SolEntrypointResultKind result;
    /* Upper bound, in bytes, on the engine stack one level of call depth
       uses; 0 when unknown. Recorded by `sol build`. */
    size_t frame_bytes;
    SolDescribedMember *parameters;
    size_t parameter_count;
    SolDescribedType *types;
    size_t type_count;
    SolDescribedMember *members;
    size_t member_count;
    SolDescribedVariant *variants;
    size_t variant_count;
    SolDescribedFile *files;
    size_t file_count;
    /* Length of the aggregated source, and every offset in it at which a
       line begins after a line break (LF, CR or CRLF), ascending. */
    size_t source_length;
    size_t *lines;
    size_t line_count;
} SolProgramDescription;

/* The export that checks a refined definition's predicate. */
#define SOL_DESCRIPTION_CHECKER_FORMAT "check:%zu"

/*
 * Describes the program; entry may be SOL_IR_NONE for the source locations
 * only. On failure *reason says why (static: "out of memory" when memory ran
 * out) and the description is left empty.
 */
bool sol_program_description_build(const SolIr *ir, SolIrCallableId entry,
    SolProgramDescription *description, const char **reason);
void sol_program_description_free(SolProgramDescription *description);

/* The description as `sol build` records it; NULL when memory runs out. */
uint8_t *sol_program_description_encode(const SolProgramDescription *description,
    size_t *length);
/* Reads a recorded description; NULL on success, else why not (static). */
const char *sol_program_description_decode(const uint8_t *bytes, size_t length,
    SolProgramDescription *description);

/* As sol_interpreter_diagnostic_locate: the file, line and column of offset. */
void sol_program_description_locate(const SolProgramDescription *description,
    size_t offset, SolInterpreterDiagnostic *diagnostic);

/* A value of the type, written as the interpreter writes it; NULL on exhaustion. */
char *sol_program_description_render(const SolProgramDescription *description,
    size_t type, const SolInterpreterValue *value);

typedef enum {
    SOL_REFINEMENT_HOLDS,
    SOL_REFINEMENT_VIOLATED,
    /* The predicate itself failed; the message says how. */
    SOL_REFINEMENT_FAILED,
    SOL_REFINEMENT_EXHAUSTED,
} SolRefinementOutcome;

/*
 * Checks the predicate of the refined type on value, its representation. On
 * SOL_REFINEMENT_FAILED, writes the failure's message to message.
 */
typedef SolRefinementOutcome (*SolRefinementCheck)(void *context,
    const SolProgramDescription *description, size_t type,
    const SolInterpreterValue *value, char *message, size_t capacity);

/*
 * Reads the program arguments as the values of the entry's data parameters
 * (see sol_host_registry_bind_arguments): values has one slot per parameter,
 * initialized; the data parameters' slots are filled. On
 * SOL_ARGUMENTS_REJECTED, error says why.
 */
SolArgumentsOutcome sol_program_read_arguments(const SolProgramDescription *description,
    const char *const *arguments, size_t count, SolRefinementCheck check, void *context,
    SolInterpreterValue *values, char *error, size_t capacity);

#endif
