#ifndef BONE_PACKAGE_H
#define BONE_PACKAGE_H

#include "bone/diagnostic.h"
#include "bone/parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    char *path;
    BoneSource source;
    size_t aggregate_start;
    size_t aggregate_end;
    BoneSpan module_name;
    size_t import_start;
    size_t import_count;
    size_t item_start;
    size_t item_count;
    /* The package the file belongs to: an index into BonePackage.packages,
       0 for the root package. */
    size_t package;
} BonePackageFile;

/* `dependency name = "path"` in a package's manifest. */
typedef struct {
    char *name;
    /* The package named: an index into BonePackage.packages. */
    size_t package;
} BonePackageDependency;

/* `confine CAPABILITIES to PLACES` or `deny CAPABILITIES in PLACES`. */
typedef enum {
    BONE_BOUNDARY_CONFINE,
    BONE_BOUNDARY_DENY,
} BoneBoundaryKind;

/*
 * A capability or a place of a boundary line. Spans are offsets into the
 * text of the unit's manifest. A capability is `name` alone (a prelude
 * capability, path empty) or `path::name`; a place is a module `path`, a
 * module and those below it (`path.*`, star), or a directory (`"path"`,
 * directory, the span between the quotes).
 */
typedef struct {
    BoneSpan span;
    BoneSpan path;
    BoneSpan name;
    bool star;
    bool directory;
} BoneBoundaryItem;

typedef struct {
    BoneBoundaryKind kind;
    /* The line's number, from 1, and the line without its surrounding blanks. */
    size_t line;
    BoneSpan span;
    /* Indices into BonePackageUnit.boundary_items. */
    size_t first_capability;
    size_t capability_count;
    size_t first_place;
    size_t place_count;
} BoneBoundaryLine;

/* One package of a build: the root, or a package it depends on. */
typedef struct {
    /* The directory, resolved to an absolute path without symbolic links. */
    char *directory;
    /* The directory relative to the root package's, with '/' separators:
       what a dependency's semantic identities are derived with. NULL for the
       root package. */
    char *qualifier;
    BonePackageDependency *dependencies;
    size_t dependency_count;
    bool loading;
    /* The directory as the files of the package are named under it. */
    char *load_directory;
    /* The manifest, when the package has one: its source, at offsets after
       the aggregate (bone_package_file_at), and its boundary lines. */
    bool has_manifest;
    BonePackageFile manifest;
    BoneBoundaryLine *boundaries;
    size_t boundary_count;
    BoneBoundaryItem *boundary_items;
    size_t boundary_item_count;
} BonePackageUnit;

typedef struct {
    char *path;
    bool is_directory;
    BoneSource source;
    BoneSyntaxTree syntax;
    /*
     * The root package's files, then dependency_file_count files of the
     * packages it depends on. file_count counts only the root's: tools that
     * list, format or rewrite a package see only the files the package owns.
     */
    BonePackageFile *files;
    size_t file_count;
    size_t file_capacity;
    size_t dependency_file_count;
    /*
     * The root package (index 0) and every package it depends on, directly
     * or not, each once. Empty for a single-file package, which has no
     * manifest.
     */
    BonePackageUnit *packages;
    size_t package_count;
    /*
     * The standard prelude (bone/prelude.h), aggregated and parsed after the
     * package's own files, so their offsets and arena indices are unaffected.
     * It is not one of `files`: tools that list, format or rewrite a package
     * see only the files the package owns. Absent (has_prelude false) until a
     * load aggregates at least one file.
     */
    BonePackageFile prelude;
    bool has_prelude;
} BonePackage;

/* Initializes an empty package. Call once before loading or freeing the package. */
void bone_package_init(BonePackage *package);
void bone_package_free(BonePackage *package);

/* The name of a package's manifest, at the root of its directory. */
#define BONE_PACKAGE_MANIFEST "bone.package"

/*
 * Loads one regular .bone file, or recursively aggregates a directory and the
 * packages its manifest, if any, depends on. A subdirectory with a manifest
 * of its own is another package, not part of this one. Direct
 * symbolic-link operands are rejected and nested symbolic links are ignored.
 * The package must be initialized. Each load discards its prior state, including
 * state left by a failed load; diagnostics remain owned by the caller.
 */
bool bone_package_load(
    BonePackage *package,
    const char *path,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/* Behaves like bone_package_load, but requires a directory. */
bool bone_package_load_directory(
    BonePackage *package,
    const char *directory,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/*
 * Behaves like bone_package_load over in-memory sources: count files with the
 * given paths and NUL-terminated texts, in package order. is_directory selects
 * package (multi-module) rather than single-file semantics; a directory
 * package's manifest and dependencies are read from disk under root.
 */
bool bone_package_load_texts(
    BonePackage *package,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts,
    BoneDiagnostics *diagnostics,
    char *error,
    size_t error_size
);

/* The file containing an aggregate offset; the prelude for offsets inside it. */
const BonePackageFile *bone_package_file_at(const BonePackage *package, size_t aggregate_offset);
void bone_package_diagnostics_render_human(
    FILE *stream,
    const BonePackage *package,
    const BoneDiagnostics *diagnostics
);
void bone_package_diagnostics_render_json(
    FILE *stream,
    const BonePackage *package,
    const BoneDiagnostics *diagnostics
);

#endif
