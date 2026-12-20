#ifndef BONE_BOUNDARY_H
#define BONE_BOUNDARY_H

#include "bone/declaration_index.h"
#include "bone/diagnostic.h"
#include "bone/hir.h"
#include "bone/package.h"
#include "bone/typecheck.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * Boundaries (specification, "Boundaries"): the `confine` and `deny` lines
 * of the manifests of a package and its dependencies, checked against what
 * each declaration holds once the types check. Reports BONE-BOUNDARY-001 to
 * -005; false only when it runs out of memory.
 */
bool bone_boundary_check(
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneDiagnostics *diagnostics
);

/* A capability a top-level declaration holds, and where it first does. */
typedef struct {
    size_t item;
    size_t capability;
    BoneSpan at;
} BoneBoundaryHold;

/*
 * What every top-level declaration outside the prelude holds, ordered by
 * declaration and then by capability. The caller frees *holds.
 */
bool bone_boundary_holds(
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneBoundaryHold **holds,
    size_t *count
);

/* A capability a declaration holds, by the declaration's identity. */
typedef struct {
    BoneSemanticId id;
    char *name;
} BoneHeldName;

/*
 * What every top-level declaration of the root package holds, ordered by
 * identity and then by name, capabilities named as below. The caller frees
 * each name and the array.
 */
bool bone_boundary_held_names(
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneHeldName **held,
    size_t *count
);

/*
 * A capability as the root's manifest would name it: bare for the
 * prelude's, `module::Name` for the root's own, with the dependency's name
 * first for a direct dependency's, and otherwise after the package's
 * directory relative to the root and a colon. The caller frees it.
 */
char *bone_boundary_capability_name(
    const BonePackage *package,
    const BoneHirModule *hir,
    size_t capability
);

/* The text of a manifest line in canonical form; the caller frees it. */
char *bone_boundary_line_text(const BonePackageUnit *unit, const BoneBoundaryLine *line);

/*
 * The root manifest's boundaries, resolved: which capability each line
 * names and which modules and files its places cover. A place of a version
 * is (package qualifier, module, file relative to its package); "" is the
 * root package's qualifier.
 */
typedef struct BoneBoundaryMeaning BoneBoundaryMeaning;

/* NULL when out of memory, or when a line names no capability or place. */
BoneBoundaryMeaning *bone_boundary_meaning(
    const BonePackage *package,
    const BoneHirModule *hir
);
void bone_boundary_meaning_free(BoneBoundaryMeaning *meaning);
/* The capabilities the lines name, in the order they first name them. */
size_t bone_boundary_meaning_capability_count(const BoneBoundaryMeaning *meaning);
const char *bone_boundary_meaning_capability(const BoneBoundaryMeaning *meaning, size_t index);
/* Whether a declaration at the place may hold the capability named name. */
bool bone_boundary_meaning_allows(
    const BoneBoundaryMeaning *meaning,
    const char *name,
    const char *qualifier,
    const char *module,
    const char *file
);
/* The places of the version's files: count, and each one's parts. */
size_t bone_boundary_meaning_place_count(const BoneBoundaryMeaning *meaning);
void bone_boundary_meaning_place(
    const BoneBoundaryMeaning *meaning,
    size_t index,
    const char **qualifier,
    const char **module,
    const char **file
);
/*
 * Compares the boundaries of two versions, judged on the files of both:
 * when a capability is widened or narrowed, appends the entry `changed
 * manifest bone.package` (the lines added and removed, then `widened:` and
 * `narrowed:` per capability) to entry and `widened for C (modules)` parts,
 * separated by "; ", to summary. Either may be NULL; extra, when not NULL,
 * is a third version whose files are judged too. *changed, when not NULL,
 * says whether the meaning differs. False when out of memory. Appends
 * nothing when the meaning is the same.
 */
bool bone_boundary_compare(
    const BoneBoundaryMeaning *old_meaning,
    const BoneBoundaryMeaning *new_meaning,
    const BoneBoundaryMeaning *extra,
    BoneText *entry,
    BoneText *summary,
    bool *changed
);
/* What the root's declarations hold, of a compiled session. */
struct BoneCompilationSession;
bool bone_compilation_boundary_held_names(
    const struct BoneCompilationSession *session,
    BoneHeldName **held,
    size_t *count
);
/* The lines in canonical form, in manifest order. */
size_t bone_boundary_meaning_line_count(const BoneBoundaryMeaning *meaning);
const char *bone_boundary_meaning_line(const BoneBoundaryMeaning *meaning, size_t index);

#endif
