#ifndef BONE_HIR_H
#define BONE_HIR_H

#include "bone/diagnostic.h"
#include "bone/package.h"
#include "bone/parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef size_t BoneDefId;
typedef size_t BoneLocalId;

typedef struct {
    uint64_t high;
    uint64_t low;
} BoneSemanticId;

typedef enum {
    BONE_TYPE_RESOLUTION_ERROR,
    BONE_TYPE_RESOLUTION_BUILTIN,
    BONE_TYPE_RESOLUTION_DEFINITION,
    BONE_TYPE_RESOLUTION_PARAMETER,
    BONE_TYPE_RESOLUTION_SELF,
} BoneTypeResolutionKind;

typedef enum {
    BONE_TYPE_BUILTIN_INT64,
    BONE_TYPE_BUILTIN_BOOL,
    BONE_TYPE_BUILTIN_TEXT,
} BoneTypeBuiltin;

typedef struct {
    BoneTypeResolutionKind kind;
    size_t target;
} BoneTypeResolution;

typedef enum {
    BONE_EFFECT_RESOLUTION_ATOM,
    BONE_EFFECT_RESOLUTION_PARAMETER,
    BONE_EFFECT_RESOLUTION_ERROR,
} BoneEffectResolutionKind;

typedef struct {
    BoneEffectResolutionKind kind;
    size_t target;
} BoneEffectResolution;

typedef struct {
    BoneItemKind kind;
    BoneSpan name;
    BoneSpan stable_identity;
    BoneSemanticId semantic_id;
    size_t syntax_item;
    bool is_entrypoint;
} BoneHirDefinition;

typedef enum {
    BONE_SEMANTIC_REFERENCE_DECLARATION,
    BONE_SEMANTIC_REFERENCE_IMPORT,
    BONE_SEMANTIC_REFERENCE_EXPRESSION,
    BONE_SEMANTIC_REFERENCE_TYPE,
    BONE_SEMANTIC_REFERENCE_TRAIT,
    BONE_SEMANTIC_REFERENCE_BOUND,
} BoneSemanticReferenceKind;

typedef struct {
    BoneSemanticReferenceKind kind;
    BoneSpan span;
    BoneDefId target;
    BoneSemanticId target_id;
} BoneSemanticReference;

typedef enum {
    BONE_LOCAL_PARAMETER,
    BONE_LOCAL_BINDING,
    BONE_LOCAL_PATTERN,
    /* A name a lambda uses from a body around it: the lambda's own immutable
       copy, made when the lambda is created. syntax_id is the local it copies
       (BoneHirCapture.outer). */
    BONE_LOCAL_CAPTURE,
} BoneLocalKind;

typedef struct {
    BoneLocalKind kind;
    BoneSpan name;
    BoneDefId owner;
    size_t syntax_id;
    BoneAccessMode access;
    bool mutable;
} BoneHirLocal;

typedef enum {
    BONE_RESOLUTION_NOT_APPLICABLE,
    BONE_RESOLUTION_ERROR,
    BONE_RESOLUTION_DEFINITION,
    BONE_RESOLUTION_LOCAL,
    BONE_RESOLUTION_REFINEMENT_SELF,
} BoneResolutionKind;

typedef struct {
    BoneResolutionKind kind;
    size_t target;
} BoneResolution;

/*
 * A name a lambda captures: `inner`, a local of the lambda, is a copy of
 * `outer`, a local of the body that creates the lambda (the function's, or
 * an enclosing lambda's). The captures of one lambda appear in the order
 * their names first occur in its body.
 */
typedef struct {
    BoneDefId lambda;
    BoneLocalId outer;
    BoneLocalId inner;
} BoneHirCapture;

typedef struct {
    BoneSpan module_name;
    size_t import_start;
    size_t import_count;
    size_t item_start;
    size_t item_count;
    /* The package the file belongs to, 0 for the root package. */
    size_t package;
} BoneHirFileScope;

typedef struct {
    BoneHirDefinition *definitions;
    size_t definition_count;
    BoneHirLocal *locals;
    size_t local_count;
    /* How many locals syntax_locals has room for, and locals. */
    size_t local_capacity;
    size_t local_room;
    BoneHirCapture *captures;
    size_t capture_count;
    size_t capture_capacity;
    /* The local each parameter, binding statement and binding pattern
       declares, BONE_AST_NONE if none: parameters first, then statements,
       then patterns. Use bone_hir_local_for. */
    BoneLocalId *syntax_locals;
    size_t syntax_local_offsets[3];
    BoneResolution *resolutions;
    size_t resolution_count;
    /* Indexed by BoneExprId. */
    BoneDefId *expression_owners;
    /* Indexed by BoneTypeId; path types have declaration-owned resolutions. */
    BoneTypeResolution *type_resolutions;
    size_t type_resolution_count;
    /* Indexed by BoneEffectId and BoneTypeId respectively. */
    BoneEffectResolution *effect_resolutions;
    size_t effect_resolution_count;
    BoneEffectResolution *type_effect_resolutions;
    size_t type_effect_resolution_count;
    /* Indexed by item: the trait an implementation implements, or the
       interface a capability implements. */
    BoneResolution *trait_resolutions;
    size_t trait_resolution_count;
    BoneResolution *bound_resolutions;
    size_t bound_resolution_count;
    /* Stable symbol occurrences; targets remain valid independent of arena ordering. */
    BoneSemanticReference *semantic_references;
    size_t semantic_reference_count;
    size_t semantic_reference_capacity;
    /* Indexed by BoneImport when package-aware. */
    BoneResolution *import_resolutions;
    size_t import_resolution_count;
    /* Owned package scope metadata; item_files is indexed by syntax item. */
    BoneHirFileScope *file_scopes;
    size_t file_scope_count;
    size_t *item_files;
} BoneHirModule;

void bone_hir_module_init(BoneHirModule *module);
void bone_hir_module_free(BoneHirModule *module);
/* The local that syntax node declares in owner, or BONE_AST_NONE. */
BoneLocalId bone_hir_local_for(
    const BoneHirModule *module,
    BoneDefId owner,
    BoneLocalKind kind,
    size_t syntax_id
);
bool bone_hir_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
);
bool bone_hir_lower_scoped(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirFileScope *scopes,
    size_t scope_count,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
);
/*
 * Behaves like bone_hir_lower_scoped for files of several packages: each
 * scope's package indexes packages, which says what each package's
 * dependencies are named. A `use` whose first segment names a dependency of
 * the importing file's package reaches that package's modules.
 */
bool bone_hir_lower_packages(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirFileScope *scopes,
    size_t scope_count,
    const BonePackageUnit *packages,
    size_t package_count,
    BoneHirModule *module,
    BoneDiagnostics *diagnostics
);

#endif
