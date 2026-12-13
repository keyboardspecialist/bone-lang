#ifndef SOL_PACKAGE_H
#define SOL_PACKAGE_H

#include "sol/diagnostic.h"
#include "sol/parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    char *path;
    SolSource source;
    size_t aggregate_start;
    size_t aggregate_end;
    SolSpan module_name;
    size_t import_start;
    size_t import_count;
    size_t item_start;
    size_t item_count;
} SolPackageFile;

typedef struct {
    char *path;
    bool is_directory;
    SolSource source;
    SolSyntaxTree syntax;
    SolPackageFile *files;
    size_t file_count;
    size_t file_capacity;
    /*
     * The standard prelude (sol/prelude.h), aggregated and parsed after the
     * package's own files, so their offsets and arena indices are unaffected.
     * It is not one of `files`: tools that list, format or rewrite a package
     * see only the files the package owns. Absent (has_prelude false) until a
     * load aggregates at least one file.
     */
    SolPackageFile prelude;
    bool has_prelude;
} SolPackage;

/* Initializes an empty package. Call once before loading or freeing the package. */
void sol_package_init(SolPackage *package);
void sol_package_free(SolPackage *package);

/*
 * Loads one regular .sol file, or recursively aggregates a directory. Direct
 * symbolic-link operands are rejected and nested symbolic links are ignored.
 * The package must be initialized. Each load discards its prior state, including
 * state left by a failed load; diagnostics remain owned by the caller.
 */
bool sol_package_load(
    SolPackage *package,
    const char *path,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/* Behaves like sol_package_load, but requires a directory. */
bool sol_package_load_directory(
    SolPackage *package,
    const char *directory,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/*
 * Behaves like sol_package_load over in-memory sources: count files with the
 * given paths and NUL-terminated texts, in package order. is_directory selects
 * package (multi-module) rather than single-file semantics.
 */
bool sol_package_load_texts(
    SolPackage *package,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts,
    SolDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/* The file containing an aggregate offset; the prelude for offsets inside it. */
const SolPackageFile *sol_package_file_at(const SolPackage *package, size_t aggregate_offset);
void sol_package_diagnostics_render_human(
    FILE *stream,
    const SolPackage *package,
    const SolDiagnostics *diagnostics
);
void sol_package_diagnostics_render_json(
    FILE *stream,
    const SolPackage *package,
    const SolDiagnostics *diagnostics
);

#endif
