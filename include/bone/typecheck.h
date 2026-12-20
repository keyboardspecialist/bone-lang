#ifndef BONE_TYPECHECK_H
#define BONE_TYPECHECK_H

#include "bone/diagnostic.h"
#include "bone/effect.h"
#include "bone/hir.h"
#include "bone/parser.h"
#include "bone/type.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool is_loop;
    bool reachable_backedge;
    bool reachable_break;
    BoneDefId owner;
    BoneCapabilityMemberId owner_member;
    BoneTraitMethodId owner_trait_method;
} BoneLoopFact;

typedef enum {
    BONE_TYPE_CONSTRUCTOR_USER,
    BONE_TYPE_CONSTRUCTOR_TUPLE,
} BoneTypeConstructor;

typedef struct {
    BoneTypeConstructor constructor;
    /* BONE_AST_NONE for builtins; otherwise the record/enum BoneDefId. */
    BoneDefId definition;
    size_t argument_offset;
    size_t argument_count;
} BoneTypeApplication;

typedef struct {
    BoneDefId function;
    size_t argument_offset;
    size_t argument_count;
} BoneCallInstantiation;

typedef struct {
    BoneVariantId variant;
    BoneType owner;
} BoneVariantConstructor;

typedef struct {
    BoneTypeDeclarationFlavor flavor;
    BoneType representation;
    /* The type of the error a refined type names with `fails`: what
       `try Type(value)` fails with. BONE_TYPE_UNKNOWN when it names none. */
    BoneType error;
} BoneTypeRepresentation;

typedef struct {
    BoneDefId definition;
    BoneType representation;
    BoneType result;
} BoneTypeConstruction;

typedef struct {
    BoneType *parameters;
    BoneAccessMode *accesses;
    size_t parameter_count;
    BoneType result;
    BoneEffectSet effects;
    /* BONE_AST_NONE for a closed row; otherwise declaration-owned identity. */
    BoneEffectParameterId effect_parameter;
} BoneFunctionType;

typedef struct {
    BoneExprId expression;
    BoneType expected;
} BoneFunctionCoercion;

/* A value of a capability given where an interface it implements is
   expected (@interfaces): the boundary check judges it (@boundaries). */
typedef struct {
    BoneExprId expression;
    BoneDefId interface;
    BoneDefId capability;
} BoneInterfaceCoercion;

typedef size_t BoneProvenanceId;

#define BONE_PROVENANCE_NONE SIZE_MAX
/* The provenance of a capability built from nothing, such as `Fixed {}` for
   a capability without a source: it holds no authority. */
#define BONE_PROVENANCE_EMPTY (SIZE_MAX - 1)

typedef struct {
    size_t root_offset;
    size_t root_count;
} BoneProvenanceSet;

typedef struct {
    const BoneParameterId *roots;
    size_t count;
} BoneProvenance;

typedef enum {
    BONE_METHOD_RESOLUTION_NONE,
    BONE_METHOD_RESOLUTION_REQUIREMENT,
    BONE_METHOD_RESOLUTION_IMPLEMENTATION,
} BoneMethodResolutionKind;

typedef struct {
    BoneMethodResolutionKind kind;
    BoneExprId call;
    BoneDefId trait;
    BoneTraitMethodId requirement;
    BoneDefId implementation;
    BoneTraitMethodId method;
} BoneMethodResolution;

/* A set of error types (the E of `fails<E>`): a slice of error_types. */
typedef struct {
    size_t offset;
    size_t count;
} BoneErrorSet;

typedef struct {
    BoneType *expressions;
    size_t expression_count;
    /* Indexed by BoneExprId; BONE_PROVENANCE_NONE means no known provenance. */
    BoneProvenanceId *expression_capability_origins;
    BoneProvenanceId *expression_operation_origins;
    BoneType *locals;
    size_t local_count;
    /* Indexed by BoneLocalId; BONE_PROVENANCE_NONE means no known provenance. */
    BoneProvenanceId *local_capability_origins;
    BoneProvenanceId *local_operation_origins;
    BoneType *definitions;
    size_t definition_count;
    BoneType *declared_types;
    size_t declared_type_count;
    BoneTypeApplication *type_applications;
    size_t type_application_count;
    size_t type_application_capacity;
    BoneType *type_application_arguments;
    size_t type_application_argument_count;
    size_t type_application_argument_capacity;
    BoneFunctionType *function_types;
    size_t function_type_count;
    size_t function_type_capacity;
    BoneFunctionCoercion *function_coercions;
    size_t function_coercion_count;
    size_t function_coercion_capacity;
    BoneInterfaceCoercion *interface_coercions;
    size_t interface_coercion_count;
    size_t interface_coercion_capacity;
    /* Interned normalized finite nonempty sets of lexical capability roots. */
    BoneProvenanceSet *provenances;
    size_t provenance_count;
    size_t provenance_capacity;
    BoneParameterId *provenance_roots;
    size_t provenance_root_count;
    size_t provenance_root_capacity;
    /* Indexed by BoneExprId; non-call entries have function == BONE_AST_NONE. */
    BoneCallInstantiation *call_instantiations;
    size_t call_instantiation_count;
    BoneType *call_instantiation_arguments;
    size_t call_instantiation_argument_count;
    size_t call_instantiation_argument_capacity;
    BoneVariantConstructor *variant_constructors;
    size_t variant_constructor_count;
    size_t variant_constructor_capacity;
    /* Indexed by BoneExprId; non-method calls use BONE_METHOD_RESOLUTION_NONE. */
    BoneMethodResolution *method_resolutions;
    size_t method_resolution_count;
    /* Indexed by BoneExprId; resolved record fields/enum heads use BONE_AST_NONE otherwise. */
    BoneFieldId *field_resolutions;
    BoneVariantId *variant_resolutions;
    size_t member_resolution_count;
    /* Indexed by BoneExprId; tuple projections contain an ordinal, BONE_AST_NONE otherwise. */
    size_t *tuple_projections;
    size_t tuple_projection_count;
    /* Indexed by BoneExprId: a field expression `e.value` that reads the
       underlying value of a distinct or refined value. */
    bool *value_projections;
    size_t value_projection_count;
    /* Indexed by BoneExprId. The standard prelude may declare several
       functions of one name; a path naming such a function resolves to the
       first of them, and this is the one the call it is the callee of chose
       by its first argument. BONE_AST_NONE for every other expression. */
    BoneDefId *overloads;
    size_t overload_count;
    /* Indexed by BonePatternId; non-variant patterns use BONE_AST_NONE. */
    BoneVariantId *pattern_variant_resolutions;
    /* Indexed by BonePatternId; the exact scrutinee type expected at this node. */
    BoneType *pattern_types;
    size_t pattern_resolution_count;
    /* Indexed by BonePatternBindingId; only record/tuple child edges are resolved. */
    BoneFieldId *pattern_field_resolutions;
    size_t *pattern_tuple_ordinals;
    size_t pattern_child_resolution_count;
    /* Indexed by BoneArgumentId; record literal fields use BONE_AST_NONE otherwise. */
    BoneFieldId *argument_field_resolutions;
    size_t argument_resolution_count;
    /* Indexed by BoneDefId; only implementation entries are meaningful. */
    BoneType *implementation_targets;
    size_t implementation_target_count;
    /* Indexed by BoneDefId; non-type entries use BONE_TYPE_DECLARATION_NONE. */
    BoneTypeRepresentation *representations;
    size_t representation_count;
    /* Indexed by BoneExprId; non-construction entries have definition == BONE_AST_NONE. */
    BoneTypeConstruction *constructions;
    size_t construction_count;
    /* Indexed by BoneStatementId; non-loop entries have is_loop == false. */
    BoneLoopFact *loop_facts;
    size_t loop_fact_count;
    /* The error types every BoneErrorSet below is a slice of. */
    BoneType *error_types;
    size_t error_type_count;
    size_t error_type_capacity;
    /* Indexed by BoneDefId: the errors a function can fail with, as declared
       in its effects clause or, without one, as inferred from its body. */
    BoneErrorSet *function_errors;
    size_t function_error_count;
    /* Indexed by BoneCapabilityMemberId and BoneTraitMethodId: as declared. */
    BoneErrorSet *member_errors;
    size_t member_error_count;
    BoneErrorSet *trait_method_errors;
    size_t trait_method_error_count;
    /* Indexed by BoneExprId. For a call: the errors that call can fail with.
       For a `try`: those of its call's errors that it lets propagate. */
    BoneErrorSet *expression_errors;
    size_t expression_error_count;
    /* Indexed by BonePatternId: the top-level pattern of a recover arm or
       `fails` line that is a bare name naming a whole type rather than a
       variant: an error type, or in a recover arm the call's result type. */
    bool *pattern_type_tests;
    size_t pattern_type_test_count;
    /* Indexed by BonePatternId: the top-level pattern of the recover arm that
       names the result type of its call and so takes a call that returned. */
    bool *pattern_results;
    size_t pattern_result_count;
} BoneTypeTable;

/* The error types in a set; false when the set is out of range. */
bool bone_type_error_set(
    const BoneTypeTable *table,
    BoneErrorSet set,
    const BoneType **types,
    size_t *count
);

/*
 * What a path expression names: its resolution, with the function a call
 * chose among the standard prelude's functions of that name.
 */
BoneResolution bone_type_path_resolution(
    const BoneHirModule *hir,
    const BoneTypeTable *table,
    BoneExprId expression
);

const BoneMethodResolution *bone_type_method_resolution(
    const BoneTypeTable *table,
    BoneExprId call
);

void bone_type_table_init(BoneTypeTable *table);
void bone_type_table_free(BoneTypeTable *table);
const BoneTypeApplication *bone_type_application(
    const BoneTypeTable *table,
    BoneType type
);
bool bone_type_application_arguments(
    const BoneTypeTable *table,
    BoneType type,
    const BoneType **arguments,
    size_t *count
);
const BoneCallInstantiation *bone_type_call_instantiation(
    const BoneTypeTable *table,
    BoneExprId expression
);
bool bone_type_call_instantiation_arguments(
    const BoneTypeTable *table,
    BoneExprId expression,
    const BoneType **arguments,
    size_t *count
);
const BoneVariantConstructor *bone_type_variant_constructor(
    const BoneTypeTable *table,
    BoneType type
);
const BoneTypeRepresentation *bone_type_representation(
    const BoneTypeTable *table,
    BoneDefId definition
);
const BoneTypeConstruction *bone_type_construction(
    const BoneTypeTable *table,
    BoneExprId expression
);
bool bone_type_provenance(
    const BoneTypeTable *table,
    BoneProvenanceId id,
    BoneProvenance *provenance
);
bool bone_type_check(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    BoneTypeTable *types,
    BoneDiagnostics *diagnostics
);

#endif
