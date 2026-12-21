#ifndef BONE_COMPILATION_H
#define BONE_COMPILATION_H

#include "bone/contract_view.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct BoneCompilationSession BoneCompilationSession;
typedef struct BoneValidatedIr BoneValidatedIr;
typedef struct BoneContractView BoneContractView;
typedef struct BoneDeclarationIndex BoneDeclarationIndex;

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
 * any other is a data parameter, bound to a program argument.
 */
typedef struct {
    /* The capability's definition, or SIZE_MAX for a data parameter. */
    size_t capability_definition;
    /* Borrowed from the validated handle and valid until that handle is freed. */
    const char *name;
    /* The capability's name, or NULL for a data parameter. */
    const char *capability;
} BoneEntrypointParameterView;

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
/* Returned paths are borrowed and valid until the validated handle is freed. */
const char *bone_validated_ir_path_at(
    const BoneValidatedIr *validated,
    BoneCompilationSpan span
);
void bone_validated_ir_free(BoneValidatedIr *validated);

#endif
