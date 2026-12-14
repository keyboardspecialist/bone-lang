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
    /* The package the file belongs to: an index into SolPackage.packages,
       0 for the root package. */
    size_t package;
} SolPackageFile;

/* `dependency name = "path"` in a package's manifest. */
typedef struct {
    char *name;
    /* The package named: an index into SolPackage.packages. */
    size_t package;
} SolPackageDependency;

/* One package of a build: the root, or a package it depends on. */
typedef struct {
    /* The directory, resolved to an absolute path without symbolic links. */
    char *directory;
    /* The directory relative to the root package's, with '/' separators:
       what a dependency's semantic identities are derived with. NULL for the
       root package. */
    char *qualifier;
    SolPackageDependency *dependencies;
    size_t dependency_count;
    bool loading;
} SolPackageUnit;

typedef struct {
    char *path;
    bool is_directory;
    SolSource source;
    SolSyntaxTree syntax;
    /*
     * The root package's files, then dependency_file_count files of the
     * packages it depends on. file_count counts only the root's: tools that
     * list, format or rewrite a package see only the files the package owns.
     */
    SolPackageFile *files;
    size_t file_count;
    size_t file_capacity;
    size_t dependency_file_count;
    /*
     * The root package (index 0) and every package it depends on, directly
     * or not, each once. Empty for a single-file package, which has no
     * manifest.
     */
    SolPackageUnit *packages;
    size_t package_count;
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

/* The name of a package's manifest, at the root of its directory. */
#define SOL_PACKAGE_MANIFEST "sol.package"

/*
 * Loads one regular .sol file, or recursively aggregates a directory and the
 * packages its manifest, if any, depends on. A subdirectory with a manifest
 * of its own is another package, not part of this one. Direct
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
 * package (multi-module) rather than single-file semantics; a directory
 * package's manifest and dependencies are read from disk under root.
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
