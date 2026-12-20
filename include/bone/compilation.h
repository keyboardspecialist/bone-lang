#ifndef BONE_COMPILATION_H
#define BONE_COMPILATION_H

#include "bone/contract_view.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct BoneCompilationSession BoneCompilationSession;
typedef struct BoneValidatedIr BoneValidatedIr;
typedef struct BoneInterpreterRequest BoneInterpreterRequest;
typedef struct BoneInterpreterResult BoneInterpreterResult;
typedef struct BoneInterpreterHostFailure BoneInterpreterHostFailure;
typedef struct BoneHostRegistry BoneHostRegistry;
typedef struct BoneContractView BoneContractView;
typedef struct BoneDeclarationIndex BoneDeclarationIndex;

#define BONE_HOST_ROOT_LIMIT 64
#define BONE_HOST_OPERATION_LIMIT 256

typedef enum {
    BONE_COMPILATION_SUCCEEDED,
    BONE_COMPILATION_REJECTED,
    BONE_COMPILATION_LOAD_FAILED,
    BONE_COMPILATION_RESOURCE_FAILED,
    BONE_COMPILATION_INVALID_ARGUMENT,
} BoneCompilationOutcome;

typedef struct {
    size_t source_bytes_per_file;
    size_t package_source_bytes;
    size_t source_files;
    size_t directory_depth;
    size_t directory_entries;
    size_t tokens;
    size_t arena_entries;
    size_t diagnostics;
    size_t allocation_bytes;
    size_t allocation_count;
} BoneCompilationLimits;

typedef struct {
    size_t start;
    size_t end;
} BoneCompilationSpan;

typedef struct {
    /* Borrowed from the session until take_ir or bone_compilation_free. */
    const char *path;
    bool is_directory;
    size_t file_count;
    /* Declarations in the package's own files. */
    size_t declaration_count;
    /* Declarations of the standard prelude compiled with the package; the
       table sizes below count the package's, its dependencies' and the
       prelude's together. */
    size_t prelude_declaration_count;
    size_t diagnostic_count;
    size_t hir_definition_count;
    size_t hir_file_scope_count;
    size_t type_definition_count;
    size_t effect_function_count;
    size_t contract_obligation_count;
} BoneCompilationSummary;

typedef enum {
    BONE_COMPILATION_DIAGNOSTIC_ERROR,
    BONE_COMPILATION_DIAGNOSTIC_WARNING,
} BoneCompilationDiagnosticSeverity;

typedef struct {
    BoneCompilationDiagnosticSeverity severity;
    BoneCompilationSpan span;
    /* Borrowed from the session until take_ir or bone_compilation_free. */
    const char *code;
    const char *message;
} BoneCompilationDiagnosticView;

typedef enum {
    BONE_VALIDATED_DEFINITION_RECORD,
    BONE_VALIDATED_DEFINITION_ENUM,
    BONE_VALIDATED_DEFINITION_DISTINCT,
    BONE_VALIDATED_DEFINITION_REFINED,
    BONE_VALIDATED_DEFINITION_CAPABILITY,
    BONE_VALIDATED_DEFINITION_FUNCTION,
    BONE_VALIDATED_DEFINITION_TRAIT,
    BONE_VALIDATED_DEFINITION_IMPLEMENTATION,
    BONE_VALIDATED_DEFINITION_TEST,
} BoneValidatedDefinitionKind;

typedef struct {
    BoneValidatedDefinitionKind kind;
    size_t callable;
    BoneCompilationSpan span;
    /* Borrowed from the validated handle and valid until that handle is freed. */
    const char *name;
    bool is_entrypoint;
    /* Declared by a package the root package depends on. */
    bool in_dependency;
} BoneValidatedDefinitionView;

typedef enum {
    BONE_ENTRYPOINT_RESULT_UNIT,
    BONE_ENTRYPOINT_RESULT_INT64,
} BoneEntrypointResultKind;

typedef struct {
    size_t definition;
    size_t callable;
    size_t parameter_count;
    BoneEntrypointResultKind result;
    BoneCompilationSpan span;
    /* Borrowed from the validated handle and valid until that handle is freed. */
    const char *name;
} BoneEntrypointView;

/*
 * One entrypoint parameter. A capability parameter is supplied by the host;
 * any other is a data parameter, bound to the program arguments
 * (bone_host_registry_bind_arguments).
 */
typedef struct {
    /* The capability's definition, or SIZE_MAX for a data parameter. */
    size_t capability_definition;
    /* Borrowed from the validated handle and valid until that handle is freed. */
    const char *name;
    /* The capability's name, or NULL for a data parameter. */
    const char *capability;
} BoneEntrypointParameterView;

typedef enum {
    BONE_HOST_VALUE_INVALID,
    BONE_HOST_VALUE_INT64,
    BONE_HOST_VALUE_BOOL,
    BONE_HOST_VALUE_TEXT,
    BONE_HOST_VALUE_UNIT,
    BONE_HOST_VALUE_OPTION,
    /* The prelude's Bytes, in as.text. */
    BONE_HOST_VALUE_BYTES,
    /* as.aggregate.items: a tuple's elements, a record's fields in
       declaration order, a list's items. */
    BONE_HOST_VALUE_TUPLE,
    BONE_HOST_VALUE_RECORD,
    BONE_HOST_VALUE_LIST,
    /* A value of an enum other than Option: as.aggregate.variant is the
       variant's position in the declaration, from 0, and items its payload. */
    BONE_HOST_VALUE_ENUM,
    /* A result only: a capability the host mints, which derives from the
       operation's receiver; as.capability.handle is the host's choice, not 0
       and not the handle of any other capability of the same entry call. */
    BONE_HOST_VALUE_CAPABILITY,
    /* A result only: the operation fails with as.failed.error, of the type of
       the as.failed.index-th `fails<E>` of its row, counted from 1. */
    BONE_HOST_VALUE_FAILED,
} BoneHostValueKind;

typedef struct BoneHostValue BoneHostValue;

struct BoneHostValue {
    BoneHostValueKind kind;
    union {
        int64_t integer;
        bool boolean;
        struct {
            const char *bytes;
            size_t length;
        } text;
        /* The payload of `Option.some`, or NULL for `Option.none`. */
        struct {
            const BoneHostValue *value;
        } option;
        struct {
            size_t variant;
            const BoneHostValue *items;
            size_t count;
        } aggregate;
        struct {
            uint64_t handle;
        } capability;
        struct {
            size_t index;
            const BoneHostValue *error;
        } failed;
    } as;
};

/*
 * Safe host callback for one explicitly allowed host operation. receiver is
 * the handle of the capability it is called on: an entrypoint root's is its
 * parameter position plus 1, a minted capability's the handle the host gave
 * it. Argument views are borrowed for the callback duration and the result
 * may alias them. Other storage referenced by the result remains host-owned
 * and valid through hosted interpretation.
 * No IR, mutable interpreter value, callable, root, or private source is exposed.
 */
typedef bool (*BoneHostOperation)(
    void *context,
    uint64_t receiver,
    const BoneHostValue *arguments,
    size_t argument_count,
    BoneHostValue *result,
    BoneInterpreterHostFailure *failure
);

BoneCompilationSession *bone_compilation_create(void);
void bone_compilation_limits_default(BoneCompilationLimits *limits);
BoneCompilationSession *bone_compilation_create_with_limits(
    const BoneCompilationLimits *limits
);
BoneCompilationOutcome bone_compilation_compile_path(
    BoneCompilationSession *session,
    const char *path
);
BoneCompilationOutcome bone_compilation_compile_text(
    BoneCompilationSession *session,
    const char *path,
    const char *text
);
/*
 * Compiles an exact byte sequence after copying it. Embedded NUL bytes and
 * lengths that cannot be NUL-terminated are rejected without consuming the
 * session. compile_text is the NUL-terminated convenience form.
 */
BoneCompilationOutcome bone_compilation_compile_source(
    BoneCompilationSession *session,
    const char *path,
    const void *bytes,
    size_t length
);
/*
 * Compiles count in-memory files, given in package order, as if loaded from
 * root: a package directory when is_directory, else exactly one source file.
 * Paths name the files in diagnostics; nothing is read from disk.
 */
/*
 * Names the directory compile_files' paths of the root's files are under,
 * when it is not root (a merge written elsewhere): what directories in
 * boundaries are matched against. Call before compile_files.
 */
bool bone_compilation_set_files_directory(BoneCompilationSession *session, const char *directory);
BoneCompilationOutcome bone_compilation_compile_files(
    BoneCompilationSession *session,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts
);
/* Caller owns the output value; its path is borrowed as documented above. */
bool bone_compilation_summary(
    const BoneCompilationSession *session,
    BoneCompilationSummary *summary
);
size_t bone_compilation_diagnostic_count(const BoneCompilationSession *session);
/* Caller owns the output value; its strings are borrowed as documented above. */
bool bone_compilation_diagnostic_at(
    const BoneCompilationSession *session,
    size_t index,
    BoneCompilationDiagnosticView *diagnostic
);
bool bone_compilation_diagnostics_render_human(
    FILE *stream,
    const BoneCompilationSession *session
);
bool bone_compilation_diagnostics_render_json(
    FILE *stream,
    const BoneCompilationSession *session
);
/* Available only after a successful compile and before take_ir. */
bool bone_compilation_inspection_render(
    FILE *stream,
    const BoneCompilationSession *session
);
/* Writes the IR as text, for comparing it with compiler/'s (src/ir_text.c);
   with with_prelude false, without the records of the prelude's
   declarations. */
bool bone_compilation_ir_text_render(
    FILE *stream,
    const BoneCompilationSession *session,
    bool with_prelude
);
/*
 * Renders the compact contract view (see bone/contract_view.h) into an
 * initialized view. Available only after a successful compile and before
 * take_ir.
 */
bool bone_compilation_contract_view_render(
    const BoneCompilationSession *session,
    const BoneContractViewOptions *options,
    BoneContractView *view
);
/*
 * Builds the declaration index (see bone/declaration_index.h) of a successfully
 * compiled session, with semantic identities, into an initialized index.
 * Available only before take_ir.
 */
bool bone_compilation_declaration_index(
    const BoneCompilationSession *session,
    BoneDeclarationIndex *index
);
/*
 * The boundaries of a successfully compiled session (bone/boundary.h): the
 * root manifest's meaning, NULL when out of memory, and what each of the
 * root's declarations holds. Available only before take_ir.
 */
typedef struct BoneBoundaryMeaning BoneBoundaryMeaning;
BoneBoundaryMeaning *bone_compilation_boundary_meaning(const BoneCompilationSession *session);
/* Borrowed from the session and valid until bone_compilation_free. */
const char *bone_compilation_error(const BoneCompilationSession *session);
/* Names the BoneCompilationLimits budget that stopped compilation, or NULL when
   no limit was exceeded. Static storage. */
const char *bone_compilation_resource_limit(const BoneCompilationSession *session);
/* The program of a successfully compiled session, which keeps owning it;
   NULL before that and once bone_compilation_take_ir has taken it. */
const BoneValidatedIr *bone_compilation_program(const BoneCompilationSession *session);
/*
 * The package a compiled session loaded, until its IR is taken: the root it
 * was loaded from, whether that is a directory, and each source file's path
 * and text (not the prelude). Borrowed from the session. False when the
 * session holds no loaded package or index is out of range.
 */
bool bone_compilation_package(const BoneCompilationSession *session, const char **root,
    bool *is_directory, size_t *file_count);
bool bone_compilation_package_file(const BoneCompilationSession *session, size_t index,
    const char **path, const char **text, size_t *length);
/*
 * On entry, validated must be non-null and *validated must be NULL. On failure
 * caller storage is unchanged. The returned handle owns immutable validated IR.
 */
BoneCompilationOutcome bone_compilation_take_ir(
    BoneCompilationSession *session,
    BoneValidatedIr **validated
);
void bone_compilation_free(BoneCompilationSession *session);

size_t bone_validated_ir_definition_count(const BoneValidatedIr *validated);
size_t bone_validated_ir_file_count(const BoneValidatedIr *validated);
bool bone_validated_ir_definition_at(
    const BoneValidatedIr *validated,
    size_t index,
    BoneValidatedDefinitionView *definition
);
/* False means the validated program is a library with no declared entrypoint. */
bool bone_validated_ir_entrypoint(
    const BoneValidatedIr *validated,
    BoneEntrypointView *entrypoint
);
bool bone_validated_ir_entrypoint_parameter_at(
    const BoneValidatedIr *validated,
    size_t index,
    BoneEntrypointParameterView *parameter
);
/* Maps a successful entrypoint result to the exact process status ABI. */
bool bone_validated_ir_entrypoint_exit_status(
    const BoneValidatedIr *validated,
    const BoneInterpreterResult *result,
    int *status
);
/* The validated handle must outlive its registry. */
BoneHostRegistry *bone_host_registry_create(const BoneValidatedIr *validated);
void bone_host_registry_free(BoneHostRegistry *registry);
/* Binds one exact entrypoint capability parameter to a fresh opaque root. */
bool bone_host_registry_bind_root(BoneHostRegistry *registry, size_t parameter);
/*
 * Allows one host operation on that exact root. A host operation is a bodyless
 * member of a capability, not generic, with no `inout` parameter and only
 * effects on Self and `fails<E>` in its row, possibly none. Its parameters,
 * result and error types are data: Int64, Bool, Text, Bytes, (), and
 * tuples, lists, Options, records and enums of those. Its result may instead
 * be a capability that derives from Self (`authority { result derives_from
 * Self }`), which the host mints.
 */
bool bone_host_registry_allow(
    BoneHostRegistry *registry,
    size_t parameter,
    const char *operation,
    BoneHostOperation callback,
    void *context
);
/*
 * Allows one host operation on every capability of the definition (an index
 * as bone_validated_ir_definition_at counts them) that a host operation
 * mints.
 */
bool bone_host_registry_allow_minted(
    BoneHostRegistry *registry,
    size_t definition,
    const char *operation,
    BoneHostOperation callback,
    void *context
);
const char *bone_host_registry_error(const BoneHostRegistry *registry);

typedef enum {
    BONE_ARGUMENTS_BOUND,
    /* The arguments do not fit the data parameters; the registry's error
       says why. */
    BONE_ARGUMENTS_REJECTED,
    BONE_ARGUMENTS_EXHAUSTED,
} BoneArgumentsOutcome;
/*
 * Binds the program arguments to the entrypoint's data parameters, in
 * order. An argument for an Int64 is decimal, for a Bool `true` or `false`,
 * and for a Text the argument itself; an argument for any other type is a
 * value as Bone writes it (`Point { x = 1, y = 2 }`, `Shape.circle(2)`,
 * `[1, 2]`, `["a": 1]`, `Option.some(4)`, `Count(3)`), with texts inside it
 * quoted, and a refined value must satisfy its predicate. A last data
 * parameter of type List<T> takes every remaining argument, each a T.
 */
BoneArgumentsOutcome bone_host_registry_bind_arguments(
    BoneHostRegistry *registry,
    const char *const *arguments,
    size_t count
);
/*
 * The admission checks of bone_validated_ir_interpret_entrypoint (registry and
 * root shape, then every declared authority), executing nothing. True when
 * that call would invoke the entrypoint; otherwise result holds the same
 * BONE_INTERPRETER_INVALID_REQUEST rejection it would return.
 */
bool bone_validated_ir_entrypoint_admit(
    const BoneValidatedIr *validated,
    const BoneHostRegistry *registry,
    BoneInterpreterResult *result
);
/*
 * Preflights all declared authority before invoking the entrypoint. Only the
 * request's limits and stack_bytes fields are read.
 */
bool bone_validated_ir_interpret_entrypoint(
    const BoneValidatedIr *validated,
    const BoneHostRegistry *registry,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
);
/* Returned paths are borrowed and valid until the validated handle is freed. */
const char *bone_validated_ir_path_at(
    const BoneValidatedIr *validated,
    BoneCompilationSpan span
);
/*
 * request->ir is ignored; the validated handle's private IR is always used.
 * Host-operation callbacks are rejected because they would expose private IR.
 */
bool bone_validated_ir_interpret(
    const BoneValidatedIr *validated,
    const BoneInterpreterRequest *request,
    BoneInterpreterResult *result
);
void bone_validated_ir_free(BoneValidatedIr *validated);

#endif
