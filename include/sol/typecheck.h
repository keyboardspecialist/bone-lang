#ifndef SOL_TYPECHECK_H
#define SOL_TYPECHECK_H

#include "sol/diagnostic.h"
#include "sol/effect.h"
#include "sol/hir.h"
#include "sol/parser.h"
#include "sol/type.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool is_loop;
    bool reachable_backedge;
    bool reachable_break;
    SolDefId owner;
    SolCapabilityMemberId owner_member;
    SolTraitMethodId owner_trait_method;
} SolLoopFact;

typedef enum {
    SOL_TYPE_CONSTRUCTOR_USER,
    SOL_TYPE_CONSTRUCTOR_TUPLE,
} SolTypeConstructor;

typedef struct {
    SolTypeConstructor constructor;
    /* SOL_AST_NONE for builtins; otherwise the record/enum SolDefId. */
    SolDefId definition;
    size_t argument_offset;
    size_t argument_count;
} SolTypeApplication;

typedef struct {
    SolDefId function;
    size_t argument_offset;
    size_t argument_count;
} SolCallInstantiation;

typedef struct {
    SolVariantId variant;
    SolType owner;
} SolVariantConstructor;

typedef struct {
    SolTypeDeclarationFlavor flavor;
    SolType representation;
    /* The type of the error a refined type names with `fails`: what
       `try Type(value)` fails with. SOL_TYPE_UNKNOWN when it names none. */
    SolType error;
} SolTypeRepresentation;

typedef struct {
    SolDefId definition;
    SolType representation;
    SolType result;
} SolTypeConstruction;

typedef struct {
    SolType *parameters;
    SolAccessMode *accesses;
    size_t parameter_count;
    SolType result;
    SolEffectSet effects;
    /* SOL_AST_NONE for a closed row; otherwise declaration-owned identity. */
    SolEffectParameterId effect_parameter;
} SolFunctionType;

typedef struct {
    SolExprId expression;
    SolType expected;
} SolFunctionCoercion;

typedef size_t SolProvenanceId;

#define SOL_PROVENANCE_NONE SIZE_MAX

typedef struct {
    size_t root_offset;
    size_t root_count;
} SolProvenanceSet;

typedef struct {
    const SolParameterId *roots;
    size_t count;
} SolProvenance;

typedef struct {
    SolCapabilityMemberId source_member;
    SolCapabilityMemberId provider_member;
    SolParameterId root;
} SolHandler;

typedef enum {
    SOL_METHOD_RESOLUTION_NONE,
    SOL_METHOD_RESOLUTION_REQUIREMENT,
    SOL_METHOD_RESOLUTION_IMPLEMENTATION,
} SolMethodResolutionKind;

typedef struct {
    SolMethodResolutionKind kind;
    SolExprId call;
    SolDefId trait;
    SolTraitMethodId requirement;
    SolDefId implementation;
    SolTraitMethodId method;
} SolMethodResolution;

/* A set of error types (the E of `fails<E>`): a slice of error_types. */
typedef struct {
    size_t offset;
    size_t count;
} SolErrorSet;

typedef struct {
    SolType *expressions;
    size_t expression_count;
    /* Indexed by SolExprId; SOL_PROVENANCE_NONE means no known provenance. */
    SolProvenanceId *expression_capability_origins;
    SolProvenanceId *expression_operation_origins;
    SolType *locals;
    size_t local_count;
    /* Indexed by SolLocalId; SOL_PROVENANCE_NONE means no known provenance. */
    SolProvenanceId *local_capability_origins;
    SolProvenanceId *local_operation_origins;
    SolType *definitions;
    size_t definition_count;
    SolType *declared_types;
    size_t declared_type_count;
    SolTypeApplication *type_applications;
    size_t type_application_count;
    size_t type_application_capacity;
    SolType *type_application_arguments;
    size_t type_application_argument_count;
    size_t type_application_argument_capacity;
    SolFunctionType *function_types;
    size_t function_type_count;
    size_t function_type_capacity;
    SolFunctionCoercion *function_coercions;
    size_t function_coercion_count;
    size_t function_coercion_capacity;
    /* Interned normalized finite nonempty sets of lexical capability roots. */
    SolProvenanceSet *provenances;
    size_t provenance_count;
    size_t provenance_capacity;
    SolParameterId *provenance_roots;
    size_t provenance_root_count;
    size_t provenance_root_capacity;
    /* Indexed by SolExprId; non-handler entries contain SOL_AST_NONE fields. */
    SolHandler *handlers;
    size_t handler_count;
    /* Indexed by SolExprId; non-call entries have function == SOL_AST_NONE. */
    SolCallInstantiation *call_instantiations;
    size_t call_instantiation_count;
    SolType *call_instantiation_arguments;
    size_t call_instantiation_argument_count;
    size_t call_instantiation_argument_capacity;
    SolVariantConstructor *variant_constructors;
    size_t variant_constructor_count;
    size_t variant_constructor_capacity;
    /* Indexed by SolExprId; non-method calls use SOL_METHOD_RESOLUTION_NONE. */
    SolMethodResolution *method_resolutions;
    size_t method_resolution_count;
    /* Indexed by SolExprId; resolved record fields/enum heads use SOL_AST_NONE otherwise. */
    SolFieldId *field_resolutions;
    SolVariantId *variant_resolutions;
    size_t member_resolution_count;
    /* Indexed by SolExprId; tuple projections contain an ordinal, SOL_AST_NONE otherwise. */
    size_t *tuple_projections;
    size_t tuple_projection_count;
    /* Indexed by SolExprId: a field expression `e.value` that reads the
       underlying value of a distinct or refined value. */
    bool *value_projections;
    size_t value_projection_count;
    /* Indexed by SolExprId. The standard prelude may declare several
       functions of one name; a path naming such a function resolves to the
       first of them, and this is the one the call it is the callee of chose
       by its first argument. SOL_AST_NONE for every other expression. */
    SolDefId *overloads;
    size_t overload_count;
    /* Indexed by SolPatternId; non-variant patterns use SOL_AST_NONE. */
    SolVariantId *pattern_variant_resolutions;
    /* Indexed by SolPatternId; the exact scrutinee type expected at this node. */
    SolType *pattern_types;
    size_t pattern_resolution_count;
    /* Indexed by SolPatternBindingId; only record/tuple child edges are resolved. */
    SolFieldId *pattern_field_resolutions;
    size_t *pattern_tuple_ordinals;
    size_t pattern_child_resolution_count;
    /* Indexed by SolArgumentId; record literal fields use SOL_AST_NONE otherwise. */
    SolFieldId *argument_field_resolutions;
    size_t argument_resolution_count;
    /* Indexed by SolDefId; only implementation entries are meaningful. */
    SolType *implementation_targets;
    size_t implementation_target_count;
    /* Indexed by SolDefId; non-type entries use SOL_TYPE_DECLARATION_NONE. */
    SolTypeRepresentation *representations;
    size_t representation_count;
    /* Indexed by SolExprId; non-construction entries have definition == SOL_AST_NONE. */
    SolTypeConstruction *constructions;
    size_t construction_count;
    /* Indexed by SolStatementId; non-loop entries have is_loop == false. */
    SolLoopFact *loop_facts;
    size_t loop_fact_count;
    /* The error types every SolErrorSet below is a slice of. */
    SolType *error_types;
    size_t error_type_count;
    size_t error_type_capacity;
    /* Indexed by SolDefId: the errors a function can fail with, as declared
       in its effects clause or, without one, as inferred from its body. */
    SolErrorSet *function_errors;
    size_t function_error_count;
    /* Indexed by SolCapabilityMemberId and SolTraitMethodId: as declared. */
    SolErrorSet *member_errors;
    size_t member_error_count;
    SolErrorSet *trait_method_errors;
    size_t trait_method_error_count;
    /* Indexed by SolExprId. For a call: the errors that call can fail with.
       For a `try`: those of its call's errors that it lets propagate. */
    SolErrorSet *expression_errors;
    size_t expression_error_count;
    /* Indexed by SolPatternId: the top-level pattern of a recover arm or
       `fails` line that is a bare name naming a whole type rather than a
       variant: an error type, or in a recover arm the call's result type. */
    bool *pattern_type_tests;
    size_t pattern_type_test_count;
    /* Indexed by SolPatternId: the top-level pattern of the recover arm that
       names the result type of its call and so takes a call that returned. */
    bool *pattern_results;
    size_t pattern_result_count;
} SolTypeTable;

/* The error types in a set; false when the set is out of range. */
bool sol_type_error_set(
    const SolTypeTable *table,
    SolErrorSet set,
    const SolType **types,
    size_t *count
);

/*
 * What a path expression names: its resolution, with the function a call
 * chose among the standard prelude's functions of that name.
 */
SolResolution sol_type_path_resolution(
    const SolHirModule *hir,
    const SolTypeTable *table,
    SolExprId expression
);

const SolMethodResolution *sol_type_method_resolution(
    const SolTypeTable *table,
    SolExprId call
);

void sol_type_table_init(SolTypeTable *table);
void sol_type_table_free(SolTypeTable *table);
const SolTypeApplication *sol_type_application(
    const SolTypeTable *table,
    SolType type
);
bool sol_type_application_arguments(
    const SolTypeTable *table,
    SolType type,
    const SolType **arguments,
    size_t *count
);
const SolCallInstantiation *sol_type_call_instantiation(
    const SolTypeTable *table,
    SolExprId expression
);
bool sol_type_call_instantiation_arguments(
    const SolTypeTable *table,
    SolExprId expression,
    const SolType **arguments,
    size_t *count
);
bool sol_type_call_instantiation_valid(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolExprId expression
);
const SolVariantConstructor *sol_type_variant_constructor(
    const SolTypeTable *table,
    SolType type
);
const SolTypeRepresentation *sol_type_representation(
    const SolTypeTable *table,
    SolDefId definition
);
const SolTypeConstruction *sol_type_construction(
    const SolTypeTable *table,
    SolExprId expression
);
bool sol_type_exact_reference_valid(
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolType type
);
bool sol_type_provenance(
    const SolTypeTable *table,
    SolProvenanceId id,
    SolProvenance *provenance
);
bool sol_type_resolution_metadata_valid(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolTypeTable *table
);
bool sol_type_check(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    SolTypeTable *types,
    SolDiagnostics *diagnostics
);

#endif
