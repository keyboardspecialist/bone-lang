#include "bone/typecheck.h"
#include "bone/intrinsic.h"
#include "bone/lexer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    bool saw_break;
    bool saw_continue;
} BoneTypeLoopFrame;

typedef struct {
    BoneDefId from;
    BoneDefId to;
    size_t next_outgoing;
    size_t next_incoming;
} BoneTypeCallEdge;

typedef struct {
    BoneType *items;
    size_t count;
    size_t capacity;
} BoneTypeList;

/* Functions whose errors are still being inferred when a call is checked. */
typedef struct {
    BoneDefId items[8];
    size_t count;
    bool overflow;
} BoneDefList;

typedef enum {
    /* A function without an effects clause whose body is not yet checked. */
    BONE_FUNCTION_ERRORS_UNCHECKED,
    BONE_FUNCTION_ERRORS_INFERRING,
    /* Declared, or inferred from a body that has been checked. */
    BONE_FUNCTION_ERRORS_KNOWN,
} BoneFunctionErrorState;

typedef enum {
    BONE_FAILURE_OWNER_FUNCTION,
    BONE_FAILURE_OWNER_MEMBER,
    BONE_FAILURE_OWNER_TRAIT_METHOD,
    /* A test may fail with anything: a failed expression is a failed test. */
    BONE_FAILURE_OWNER_TEST,
    /* A predicate or guard, which cannot fail at all. */
    BONE_FAILURE_OWNER_PURE,
} BoneFailureOwnerKind;

/* The code an error leaves when it propagates. */
typedef struct {
    BoneFailureOwnerKind kind;
    size_t index;
} BoneFailureOwner;

/* errors(from) includes errors(to): `from` lets a failure of `to` propagate. */
typedef struct {
    BoneDefId from;
    BoneDefId to;
} BoneFailureEdge;

typedef struct {
    /* A call, or a record update, which can fail under `try`. */
    BoneExprId call;
    /* The `try` the call is written under, or BONE_AST_NONE. */
    BoneExprId try_expression;
    /* The `try` whose operand contains the call without covering it. */
    BoneExprId within_try;
    BoneFailureOwner owner;
    const char *pure_context;
} BoneFailureSite;

typedef struct {
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    BoneTypeTable *types;
    BoneDiagnostics *diagnostics;
    /* Per expression, the pass in which its type was found; an expression is
       checked once per pass. A new pass starts with ++checked_pass. */
    size_t *checked_in;
    size_t checked_pass;
    unsigned char *declared_states;
    /* Failure analysis; see the block of functions that begins with
       bone_type_list_free. Indexed by BoneDefId: */
    BoneTypeList *function_error_lists;
    unsigned char *function_error_states;
    /* Set for a function whose inferred errors cannot be trusted because its
       body misuses failure; what calls it is then not judged a second time. */
    unsigned char *function_error_doubts;
    BoneFailureEdge *failure_edges;
    size_t failure_edge_count;
    size_t failure_edge_capacity;
    BoneFailureSite *failure_sites;
    size_t failure_site_count;
    size_t failure_site_capacity;
    /* The call or record update a `try` is being checked for, and that
       `try`; and the `try` whose operand is being checked. */
    BoneExprId try_call;
    BoneExprId try_expression;
    BoneExprId try_operand;
    /* The standard prelude's List, Map and Bytes types, or BONE_AST_NONE. */
    BoneDefId list_definition;
    BoneDefId map_definition;
    BoneDefId bytes_definition;
    /* The path being checked as the callee of a call, or BONE_AST_NONE: only
       there may it name a prelude function declared for several types. */
    BoneExprId callee_path;
    /* What the code being checked is when it must be pure ("a contract
       predicate", "a guard", ...); NULL in ordinary code. */
    const char *pure_context;
    size_t depth;
    BoneDefId current_definition;
    BoneCapabilityMemberId current_member;
    BoneTraitMethodId current_trait_method;
    /* The unary minus whose operand is being checked, if any. */
    BoneExprId negation;
    BoneType contextual_self;
    BoneType expected_return;
    BoneType contextual_expected;
    BoneContractClauseKind contract_kind;
    BoneType contract_result;
    BoneTypeLoopFrame loops[256];
    size_t loop_count;
    size_t loop_overflow;
    /* Per local: 1 if it is called, 2 if with a named argument; see
       bone_type_local_needs_callback_signature. */
    unsigned char *local_call_uses;
    /* Scratch for bone_type_equality_supported, indexed by item. */
    unsigned char *equality_active;
    /* Nonzero while an alternative after the first is checked: its names
       are the first alternative's, whose types they must have. */
    size_t later_alternative;
    /* Per pattern binding edge, whether that alternative was found useful;
       set while `tracking_alternatives`, when the usefulness analysis tries
       every way an arm can be useful instead of stopping at the first. */
    unsigned char *alternative_reached;
    bool tracking_alternatives;
    /* Set just before an expression in statement position is checked, and
       taken by it: see bone_type_statement. */
    bool statement_position;
    bool in_contract;
    bool in_old;
    bool allocation_failed;
    bool depth_reported;
} BoneTypeChecker;

static void bone_type_error(
    BoneTypeChecker *checker,
    const char *code,
    BoneSpan span,
    const char *message
);
static void bone_type_error_named(
    BoneTypeChecker *checker,
    const char *code,
    BoneSpan span,
    const char *before,
    BoneType type,
    const char *after
);
static bool bone_type_span_equal(const BoneSource *source, BoneSpan span, const char *text);
static bool bone_type_exact_equal(BoneType left, BoneType right);
static size_t bone_type_parameter_count(BoneTypeChecker *checker, BoneDefId definition);

static bool bone_type_static_call_edge(
    const BoneTypeChecker *checker,
    BoneExprId expression,
    BoneDefId *from,
    BoneDefId *to
) {
    if (checker->syntax->expressions[expression].kind != BONE_EXPR_CALL) return false;
    BoneExprId callee = checker->syntax->expressions[expression].as.call.callee;
    BoneType callee_type = checker->types->expressions[callee];
    BoneDefId owner = checker->hir->expression_owners[expression];
    if (callee_type.kind != BONE_TYPE_FUNCTION
        || callee_type.definition >= checker->syntax->item_count
        || owner >= checker->syntax->item_count) return false;
    *from = owner;
    *to = callee_type.definition;
    return true;
}

static void bone_type_reject_recursive_generics(BoneTypeChecker *checker) {
    size_t count = checker->syntax->item_count;
    size_t edge_count = 0;
    for (BoneExprId expression = 0;
        expression < checker->syntax->expression_count;
        ++expression) {
        BoneDefId from;
        BoneDefId to;
        if (bone_type_static_call_edge(checker, expression, &from, &to)) ++edge_count;
    }
    if (count > SIZE_MAX / sizeof(size_t)
        || count > SIZE_MAX / sizeof(BoneDefId)
        || edge_count > SIZE_MAX / sizeof(BoneTypeCallEdge)) {
        checker->allocation_failed = true;
        return;
    }
    BoneTypeCallEdge *edges = edge_count == 0
        ? NULL : malloc(edge_count * sizeof(*edges));
    size_t *first_outgoing = count == 0
        ? NULL : malloc(count * sizeof(*first_outgoing));
    size_t *first_incoming = count == 0
        ? NULL : malloc(count * sizeof(*first_incoming));
    unsigned char *state = calloc(count, sizeof(*state));
    size_t *component = count == 0 ? NULL : malloc(count * sizeof(*component));
    size_t *component_sizes = calloc(count, sizeof(*component_sizes));
    unsigned char *self_edge = calloc(count, sizeof(*self_edge));
    BoneDefId *order = count == 0 ? NULL : malloc(count * sizeof(*order));
    BoneDefId *stack = count == 0 ? NULL : malloc(count * sizeof(*stack));
    size_t *edge_stack = count == 0 ? NULL : malloc(count * sizeof(*edge_stack));
    if ((edge_count != 0 && edges == NULL) || (count != 0
        && (first_outgoing == NULL || first_incoming == NULL || state == NULL
            || component == NULL || component_sizes == NULL || self_edge == NULL
            || order == NULL || stack == NULL || edge_stack == NULL))) {
        checker->allocation_failed = true;
        goto cleanup;
    }
    for (size_t index = 0; index < count; ++index) {
        first_outgoing[index] = BONE_AST_NONE;
        first_incoming[index] = BONE_AST_NONE;
        component[index] = BONE_AST_NONE;
    }
    size_t edge_cursor = 0;
    for (BoneExprId expression = 0;
        expression < checker->syntax->expression_count;
        ++expression) {
        BoneDefId from;
        BoneDefId to;
        if (!bone_type_static_call_edge(checker, expression, &from, &to)) continue;
        edges[edge_cursor] = (BoneTypeCallEdge){
            .from = from,
            .to = to,
            .next_outgoing = first_outgoing[from],
            .next_incoming = first_incoming[to],
        };
        first_outgoing[from] = edge_cursor;
        first_incoming[to] = edge_cursor;
        if (from == to) self_edge[from] = 1;
        ++edge_cursor;
    }

    size_t order_count = 0;
    for (BoneDefId root = 0; root < count; ++root) {
        if (state[root] != 0) continue;
        size_t stack_count = 1;
        stack[0] = root;
        edge_stack[0] = first_outgoing[root];
        state[root] = 1;
        while (stack_count != 0) {
            size_t top = stack_count - 1;
            size_t edge = edge_stack[top];
            if (edge == BONE_AST_NONE) {
                BoneDefId finished = stack[top];
                state[finished] = 2;
                order[order_count++] = finished;
                --stack_count;
                continue;
            }
            edge_stack[top] = edges[edge].next_outgoing;
            BoneDefId target = edges[edge].to;
            if (state[target] == 0) {
                state[target] = 1;
                stack[stack_count] = target;
                edge_stack[stack_count] = first_outgoing[target];
                ++stack_count;
            }
        }
    }

    size_t component_count = 0;
    while (order_count != 0) {
        BoneDefId root = order[--order_count];
        if (component[root] != BONE_AST_NONE) continue;
        size_t stack_count = 1;
        stack[0] = root;
        component[root] = component_count;
        while (stack_count != 0) {
            BoneDefId current = stack[--stack_count];
            ++component_sizes[component_count];
            size_t edge = first_incoming[current];
            while (edge != BONE_AST_NONE) {
                BoneDefId source = edges[edge].from;
                if (component[source] == BONE_AST_NONE) {
                    component[source] = component_count;
                    stack[stack_count++] = source;
                }
                edge = edges[edge].next_incoming;
            }
        }
        ++component_count;
    }
    for (BoneDefId function = 0; function < count; ++function) {
        bool recursive = self_edge[function] != 0
            || component_sizes[component[function]] > 1;
        if (recursive && (bone_type_parameter_count(checker, function) != 0
            || checker->syntax->items[function].first_effect_parameter
                != BONE_AST_NONE)) {
            bone_type_error(checker, "BONE-TYPE-019",
                checker->syntax->items[function].name,
                "a function with type parameters or an effect-row parameter cannot call "
                "itself by name, directly or through functions it calls by name");
        }
    }

cleanup:
    free(edges);
    free(first_outgoing);
    free(first_incoming);
    free(state);
    free(component);
    free(component_sizes);
    free(self_edge);
    free(order);
    free(stack);
    free(edge_stack);
}

static bool bone_type_authority_free_effect(
    const BoneTypeChecker *checker,
    const BoneEffect *effect
) {
    return !effect->has_argument
        && (bone_type_span_equal(checker->source, effect->name, "panic")
            || bone_type_span_equal(checker->source, effect->name, "diverge"));
}

/* The package that declares item: 0 for the root package, BONE_AST_NONE for
   the prelude. A single-file package is all root. */
static size_t bone_type_item_package(const BoneTypeChecker *checker, size_t item) {
    const BoneHirModule *hir = checker->hir;
    if (hir->item_files == NULL) return 0;
    size_t file = hir->item_files[item];
    return file < hir->file_scope_count ? hir->file_scopes[file].package : BONE_AST_NONE;
}

void bone_type_table_init(BoneTypeTable *table) {
    memset(table, 0, sizeof(*table));
}

void bone_type_table_free(BoneTypeTable *table) {
    free(table->expressions);
    free(table->expression_capability_origins);
    free(table->expression_operation_origins);
    free(table->locals);
    free(table->local_capability_origins);
    free(table->local_operation_origins);
    free(table->definitions);
    free(table->declared_types);
    free(table->type_applications);
    free(table->type_application_arguments);
    for (size_t index = 0; index < table->function_type_count; ++index) {
        free(table->function_types[index].parameters);
        free(table->function_types[index].accesses);
        free(table->function_types[index].effects.atoms);
    }
    free(table->function_types);
    free(table->function_coercions);
    free(table->interface_coercions);
    free(table->provenances);
    free(table->provenance_roots);
    free(table->call_instantiations);
    free(table->call_instantiation_arguments);
    free(table->variant_constructors);
    free(table->method_resolutions);
    free(table->field_resolutions);
    free(table->variant_resolutions);
    free(table->tuple_projections);
    free(table->value_projections);
    free(table->overloads);
    free(table->pattern_variant_resolutions);
    free(table->pattern_types);
    free(table->pattern_field_resolutions);
    free(table->pattern_tuple_ordinals);
    free(table->argument_field_resolutions);
    free(table->implementation_targets);
    free(table->representations);
    free(table->constructions);
    free(table->loop_facts);
    free(table->error_types);
    free(table->function_errors);
    free(table->member_errors);
    free(table->trait_method_errors);
    free(table->expression_errors);
    free(table->pattern_type_tests);
    free(table->pattern_results);
    memset(table, 0, sizeof(*table));
}

const BoneTypeApplication *bone_type_application(
    const BoneTypeTable *table,
    BoneType type
) {
    if (table == NULL || type.kind != BONE_TYPE_APPLICATION
        || table->type_application_count > table->type_application_capacity
        || (table->type_application_capacity != 0 && table->type_applications == NULL)
        || type.definition >= table->type_application_count) {
        return NULL;
    }
    const BoneTypeApplication *application = &table->type_applications[type.definition];
    if ((int)application->constructor < 0
        || application->constructor > BONE_TYPE_CONSTRUCTOR_TUPLE
        || application->argument_count == 0
        || (application->constructor == BONE_TYPE_CONSTRUCTOR_USER
            && application->definition == BONE_AST_NONE)
        || (application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE
            && (application->definition != BONE_AST_NONE
                || application->argument_count < 2
                || application->argument_count > 16))) return NULL;
    return application;
}

bool bone_type_application_arguments(
    const BoneTypeTable *table,
    BoneType type,
    const BoneType **arguments,
    size_t *count
) {
    if (arguments != NULL) *arguments = NULL;
    if (count != NULL) *count = 0;
    const BoneTypeApplication *application = bone_type_application(table, type);
    if (application == NULL || arguments == NULL || count == NULL
        || table->type_application_argument_count
            > table->type_application_argument_capacity
        || (table->type_application_argument_capacity != 0
            && table->type_application_arguments == NULL)
        || application->argument_count == 0
        || application->argument_offset > table->type_application_argument_count
        || application->argument_count > table->type_application_argument_count
            - application->argument_offset) {
        return false;
    }
    *arguments = table->type_application_arguments + application->argument_offset;
    *count = application->argument_count;
    return true;
}

bool bone_type_call_instantiation_arguments(
    const BoneTypeTable *table,
    BoneExprId expression,
    const BoneType **arguments,
    size_t *count
) {
    if (arguments != NULL) *arguments = NULL;
    if (count != NULL) *count = 0;
    const BoneCallInstantiation *instantiation = bone_type_call_instantiation(
        table,
        expression
    );
    if (instantiation == NULL || arguments == NULL || count == NULL
        || table->call_instantiation_argument_count
            > table->call_instantiation_argument_capacity
        || (table->call_instantiation_argument_capacity != 0
            && table->call_instantiation_arguments == NULL)
        || instantiation->argument_count == 0
        || instantiation->argument_offset > table->call_instantiation_argument_count
        || instantiation->argument_count > table->call_instantiation_argument_count
            - instantiation->argument_offset) {
        return false;
    }
    *arguments = table->call_instantiation_arguments + instantiation->argument_offset;
    *count = instantiation->argument_count;
    return true;
}

const BoneVariantConstructor *bone_type_variant_constructor(
    const BoneTypeTable *table,
    BoneType type
) {
    if (table == NULL || type.kind != BONE_TYPE_VARIANT
        || table->variant_constructor_count > table->variant_constructor_capacity
        || type.definition >= table->variant_constructor_count
        || table->variant_constructors == NULL) return NULL;
    return &table->variant_constructors[type.definition];
}

const BoneTypeRepresentation *bone_type_representation(
    const BoneTypeTable *table,
    BoneDefId definition
) {
    if (table == NULL || table->representation_count != table->definition_count
        || definition >= table->representation_count || table->representations == NULL) {
        return NULL;
    }
    const BoneTypeRepresentation *representation = &table->representations[definition];
    if ((representation->flavor != BONE_TYPE_DECLARATION_DISTINCT
            && representation->flavor != BONE_TYPE_DECLARATION_REFINED)
        || (int)representation->representation.kind < 0
        || (int)representation->representation.kind < 0
        || representation->representation.kind > BONE_TYPE_TRAIT_METHOD
        || representation->representation.kind == BONE_TYPE_UNKNOWN
        || representation->representation.kind == BONE_TYPE_ERROR
        || representation->representation.kind == BONE_TYPE_NEVER) return NULL;
    return representation;
}

const BoneTypeConstruction *bone_type_construction(
    const BoneTypeTable *table,
    BoneExprId expression
) {
    if (table == NULL || table->construction_count != table->expression_count
        || expression >= table->construction_count || table->constructions == NULL) {
        return NULL;
    }
    const BoneTypeConstruction *construction = &table->constructions[expression];
    const BoneTypeRepresentation *representation = construction->definition == BONE_AST_NONE
        ? NULL
        : bone_type_representation(table, construction->definition);
    if (construction->definition == BONE_AST_NONE
        || construction->definition >= table->representation_count
        || representation == NULL
        || (representation->flavor != BONE_TYPE_DECLARATION_DISTINCT
            && representation->flavor != BONE_TYPE_DECLARATION_REFINED)
        || (construction->result.kind != BONE_TYPE_NOMINAL
            && construction->result.kind != BONE_TYPE_APPLICATION)
        || (int)construction->representation.kind < 0
        || (int)construction->representation.kind < 0
        || construction->representation.kind > BONE_TYPE_TRAIT_METHOD
        || construction->representation.kind == BONE_TYPE_UNKNOWN
        || construction->representation.kind == BONE_TYPE_ERROR
        || construction->representation.kind == BONE_TYPE_NEVER) return NULL;
    BoneDefId result_definition = construction->result.kind == BONE_TYPE_NOMINAL
        ? construction->result.definition
        : BONE_AST_NONE;
    if (construction->result.kind == BONE_TYPE_APPLICATION) {
        const BoneTypeApplication *application = bone_type_application(
            table, construction->result
        );
        if (application == NULL || application->constructor != BONE_TYPE_CONSTRUCTOR_USER) {
            return NULL;
        }
        result_definition = application->definition;
    }
    if (result_definition != construction->definition) return NULL;
    return construction;
}

const BoneCallInstantiation *bone_type_call_instantiation(
    const BoneTypeTable *table,
    BoneExprId expression
) {
    if (table == NULL || table->call_instantiation_count != table->expression_count
        || expression >= table->call_instantiation_count
        || table->call_instantiations == NULL
        || table->call_instantiations[expression].function == BONE_AST_NONE) {
        return NULL;
    }
    return &table->call_instantiations[expression];
}

BoneResolution bone_type_path_resolution(
    const BoneHirModule *hir,
    const BoneTypeTable *table,
    BoneExprId expression
) {
    if (hir == NULL || expression >= hir->resolution_count) {
        return (BoneResolution){.kind = BONE_RESOLUTION_ERROR};
    }
    BoneResolution resolution = hir->resolutions[expression];
    if (table != NULL && expression < table->overload_count
        && table->overloads[expression] != BONE_AST_NONE
        && resolution.kind == BONE_RESOLUTION_DEFINITION) {
        resolution.target = table->overloads[expression];
    }
    return resolution;
}

const BoneMethodResolution *bone_type_method_resolution(
    const BoneTypeTable *table,
    BoneExprId call
) {
    if (table == NULL || table->method_resolution_count != table->expression_count
        || call >= table->method_resolution_count || table->method_resolutions == NULL
        || table->method_resolutions[call].kind == BONE_METHOD_RESOLUTION_NONE) return NULL;
    return &table->method_resolutions[call];
}

bool bone_type_provenance(
    const BoneTypeTable *table,
    BoneProvenanceId id,
    BoneProvenance *provenance
) {
    if (provenance != NULL) *provenance = (BoneProvenance){0};
    if (table != NULL && provenance != NULL && id == BONE_PROVENANCE_EMPTY) return true;
    if (table == NULL || provenance == NULL
        || table->provenance_count > table->provenance_capacity
        || table->provenance_root_count > table->provenance_root_capacity
        || table->provenance_root_count > SIZE_MAX / sizeof(*table->provenance_roots)
        || id >= table->provenance_count || table->provenances == NULL
        || table->provenance_roots == NULL) {
        return false;
    }
    BoneProvenanceSet set = table->provenances[id];
    if (set.root_count == 0 || set.root_offset > table->provenance_root_count
        || set.root_count > table->provenance_root_count - set.root_offset) {
        return false;
    }
    provenance->roots = table->provenance_roots + set.root_offset;
    provenance->count = set.root_count;
    return true;
}

static BoneProvenanceId bone_type_intern_provenance(
    BoneTypeChecker *checker,
    const BoneParameterId *roots,
    size_t count
) {
    if (count == 0) return BONE_PROVENANCE_EMPTY;
    if (roots == NULL) return BONE_PROVENANCE_NONE;
    for (size_t index = 0; index < checker->types->provenance_count; ++index) {
        BoneProvenance existing;
        (void)bone_type_provenance(checker->types, index, &existing);
        if (existing.count == count
            && memcmp(existing.roots, roots, count * sizeof(*roots)) == 0) {
            return index;
        }
    }
    BoneTypeTable *table = checker->types;
    if (table->provenance_count == table->provenance_capacity) {
        size_t capacity = table->provenance_capacity == 0
            ? 8
            : table->provenance_capacity * 2;
        if (capacity < table->provenance_capacity
            || capacity > SIZE_MAX / sizeof(*table->provenances)) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        if (!bone_resource_charge_arena(capacity - table->provenance_capacity)) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        BoneProvenanceSet *grown = realloc(
            table->provenances,
            capacity * sizeof(*table->provenances)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        table->provenances = grown;
        table->provenance_capacity = capacity;
    }
    if (count > SIZE_MAX - table->provenance_root_count) {
        checker->allocation_failed = true;
        return BONE_PROVENANCE_NONE;
    }
    size_t required = table->provenance_root_count + count;
    if (required > table->provenance_root_capacity) {
        size_t capacity = table->provenance_root_capacity == 0
            ? 8
            : table->provenance_root_capacity;
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return BONE_PROVENANCE_NONE;
            }
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*table->provenance_roots)) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        if (!bone_resource_charge_arena(capacity - table->provenance_root_capacity)) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        BoneParameterId *grown = realloc(
            table->provenance_roots,
            capacity * sizeof(*table->provenance_roots)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return BONE_PROVENANCE_NONE;
        }
        table->provenance_roots = grown;
        table->provenance_root_capacity = capacity;
    }
    BoneProvenanceId id = table->provenance_count++;
    table->provenances[id] = (BoneProvenanceSet){
        .root_offset = table->provenance_root_count,
        .root_count = count,
    };
    memcpy(
        table->provenance_roots + table->provenance_root_count,
        roots,
        count * sizeof(*roots)
    );
    table->provenance_root_count = required;
    return id;
}

static BoneProvenanceId bone_type_singleton_provenance(
    BoneTypeChecker *checker,
    BoneParameterId root
) {
    return root == BONE_AST_NONE
        ? BONE_PROVENANCE_NONE
        : bone_type_intern_provenance(checker, &root, 1);
}

static bool bone_type_provenance_is_singleton(
    const BoneTypeTable *table,
    BoneProvenanceId id,
    BoneParameterId root
) {
    BoneProvenance provenance;
    return bone_type_provenance(table, id, &provenance)
        && provenance.count == 1 && provenance.roots[0] == root;
}

static BoneProvenanceId bone_type_union_provenance(
    BoneTypeChecker *checker,
    BoneProvenanceId left_id,
    BoneProvenanceId right_id
) {
    BoneProvenance left;
    BoneProvenance right;
    if (!bone_type_provenance(checker->types, left_id, &left)
        || !bone_type_provenance(checker->types, right_id, &right)
        || left.count > SIZE_MAX - right.count
        || left.count + right.count > SIZE_MAX / sizeof(BoneParameterId)) {
        return BONE_PROVENANCE_NONE;
    }
    if (left.count == 0) return right_id;
    if (right.count == 0) return left_id;
    size_t capacity = left.count + right.count;
    BoneParameterId *roots = malloc(capacity * sizeof(*roots));
    if (roots == NULL) {
        checker->allocation_failed = true;
        return BONE_PROVENANCE_NONE;
    }
    size_t left_index = 0;
    size_t right_index = 0;
    size_t count = 0;
    while (left_index < left.count || right_index < right.count) {
        BoneParameterId root;
        if (right_index == right.count
            || (left_index < left.count && left.roots[left_index] < right.roots[right_index])) {
            root = left.roots[left_index++];
        } else if (left_index == left.count
            || right.roots[right_index] < left.roots[left_index]) {
            root = right.roots[right_index++];
        } else {
            root = left.roots[left_index++];
            ++right_index;
        }
        roots[count++] = root;
    }
    BoneProvenanceId result = bone_type_intern_provenance(checker, roots, count);
    free(roots);
    return result;
}

static bool bone_type_span_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool bone_type_span_text_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = strlen(text);
    return span.start <= span.end && span.end <= source->length
        && span.end - span.start == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool bone_type_name_equal(const BoneSource *source, BoneSpan left, BoneSpan right) {
    size_t left_length = left.end - left.start;
    size_t right_length = right.end - right.start;
    return left_length == right_length
        && memcmp(source->text + left.start, source->text + right.start, left_length) == 0;
}

static bool bone_type_equal(BoneType left, BoneType right) {
    if (left.kind == BONE_TYPE_UNKNOWN || right.kind == BONE_TYPE_UNKNOWN
        || left.kind == BONE_TYPE_ERROR || right.kind == BONE_TYPE_ERROR
        || left.kind == BONE_TYPE_NEVER || right.kind == BONE_TYPE_NEVER) {
        return true;
    }
    return left.kind == right.kind
        && ((left.kind != BONE_TYPE_NOMINAL
                && left.kind != BONE_TYPE_APPLICATION
                && left.kind != BONE_TYPE_FUNCTION
                && left.kind != BONE_TYPE_FUNCTION_SIGNATURE
                && left.kind != BONE_TYPE_CAPABILITY_OPERATION
                && left.kind != BONE_TYPE_VARIANT
                && left.kind != BONE_TYPE_PARAMETER
                && left.kind != BONE_TYPE_SELF
                && left.kind != BONE_TYPE_TRAIT_METHOD)
            || left.definition == right.definition);
}

static bool bone_type_exact_equal(BoneType left, BoneType right) {
    return left.kind == right.kind && left.definition == right.definition;
}

static int bone_type_effect_path_next_byte(
    const BoneSource *source,
    BoneSpan span,
    size_t *cursor
) {
    while (*cursor < span.end) {
        unsigned char byte = (unsigned char)source->text[*cursor];
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
            ++*cursor;
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '/') {
            *cursor += 2;
            while (*cursor < span.end
                && source->text[*cursor] != '\r'
                && source->text[*cursor] != '\n') {
                ++*cursor;
            }
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '*') {
            *cursor += 2;
            size_t depth = 1;
            while (*cursor < span.end && depth != 0) {
                if (*cursor + 1 < span.end && source->text[*cursor] == '/'
                    && source->text[*cursor + 1] == '*') {
                    ++depth;
                    *cursor += 2;
                } else if (*cursor + 1 < span.end && source->text[*cursor] == '*'
                    && source->text[*cursor + 1] == '/') {
                    --depth;
                    *cursor += 2;
                } else {
                    ++*cursor;
                }
            }
            continue;
        }
        ++*cursor;
        return (int)byte;
    }
    return -1;
}

static bool bone_type_effect_span_equal(
    const BoneSource *source,
    BoneSpan left,
    BoneSpan right
) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = bone_type_effect_path_next_byte(source, left, &left_cursor);
        int right_byte = bone_type_effect_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

static bool bone_type_effect_atom_equal(
    const BoneTypeChecker *checker,
    const BoneEffectAtom *left,
    const BoneEffectAtom *right
) {
    if (left->argument_kind == BONE_EFFECT_ATOM_ERROR
        || right->argument_kind == BONE_EFFECT_ATOM_ERROR) {
        return left->argument_kind == right->argument_kind
            && bone_type_exact_equal(left->error, right->error);
    }
    return left->argument_kind == right->argument_kind
        && bone_type_effect_span_equal(checker->source, left->name, right->name)
        && (left->argument_kind != BONE_EFFECT_ATOM_STATIC_PATH
            || bone_type_effect_span_equal(
                checker->source,
                left->argument,
                right->argument
            ));
}

static bool bone_type_effect_set_equal(
    const BoneTypeChecker *checker,
    const BoneEffectSet *left,
    const BoneEffectSet *right
) {
    if (left->count != right->count) return false;
    for (size_t left_index = 0; left_index < left->count; ++left_index) {
        bool found = false;
        for (size_t right_index = 0; right_index < right->count; ++right_index) {
            if (bone_type_effect_atom_equal(
                checker,
                &left->atoms[left_index],
                &right->atoms[right_index]
            )) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static BoneType bone_type_from_id(BoneTypeChecker *checker, BoneTypeId type_id);
static bool bone_type_valid_error_type(BoneTypeChecker *checker, BoneType type);

static bool bone_type_normalize_effects(
    BoneTypeChecker *checker,
    BoneTypeId owner,
    BoneEffectId effect_id,
    BoneEffectSet *set
) {
    size_t entry_count = 0;
    bool saw_pure = false;
    while (effect_id != BONE_AST_NONE) {
        ++entry_count;
        const BoneEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->is_pure) {
            saw_pure = true;
            if (effect->has_argument) {
                bone_type_error(
                    checker,
                    "BONE-EFFECT-001",
                    effect->span,
                    "pure cannot have an effect argument in a function type row"
                );
            }
        } else if (checker->hir->effect_resolutions[effect_id].kind
            != BONE_EFFECT_RESOLUTION_PARAMETER) {
            BoneEffectAtom atom = {
                .name = effect->name,
                .argument = effect->argument,
                .span = effect->span,
                .argument_kind = effect->is_fails ? BONE_EFFECT_ATOM_ERROR
                    : effect->has_argument
                    ? BONE_EFFECT_ATOM_STATIC_PATH
                    : BONE_EFFECT_ATOM_NO_ARGUMENT,
                .parameter = BONE_AST_NONE,
            };
            if (effect->is_fails) {
                /* `fails<E>` needs no authority; E must be a valid error type. */
                atom.error = bone_type_from_id(checker, effect->error_type);
                if (atom.error.kind == BONE_TYPE_ERROR) {
                    effect_id = effect->next;
                    continue;
                }
                if (!bone_type_valid_error_type(checker, atom.error)) {
                    bone_type_error(checker, "BONE-FAIL-009", effect->argument,
                        "an error type must be a concrete data type that can be copied: "
                        "it cannot hold a function, a capability or a type parameter");
                    effect_id = effect->next;
                    continue;
                }
            } else if (effect->has_argument) {
                bone_type_error(
                    checker,
                    "BONE-EFFECT-010",
                    effect->argument,
                    "static authority is unavailable in callback function types"
                );
            } else if (!bone_type_authority_free_effect(checker, effect)) {
                bone_type_error(
                    checker,
                    "BONE-EFFECT-010",
                    effect->span,
                    "callback effects require an explicit lexical capability authority"
                );
            }
            bool duplicate = false;
            for (size_t index = 0; index < set->count; ++index) {
                if (bone_type_effect_atom_equal(checker, &set->atoms[index], &atom)) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                bone_type_error(
                    checker,
                    "BONE-EFFECT-001",
                    effect->span,
                    "duplicate effect in function type row"
                );
            } else {
                if (set->count == SIZE_MAX / sizeof(*set->atoms)) {
                    checker->allocation_failed = true;
                    return false;
                }
                BoneEffectAtom *grown = realloc(
                    set->atoms,
                    (set->count + 1) * sizeof(*set->atoms)
                );
                if (grown == NULL) {
                    checker->allocation_failed = true;
                    return false;
                }
                set->atoms = grown;
                set->atoms[set->count++] = atom;
            }
        }
        effect_id = effect->next;
    }
    if (saw_pure && entry_count > 1) {
        bone_type_error(
            checker,
            "BONE-EFFECT-001",
            checker->syntax->types[owner].span,
            "pure cannot be combined with other effects in a function type row"
        );
    }
    return true;
}

static bool bone_type_function_equal(
    const BoneTypeChecker *checker,
    const BoneFunctionType *left,
    const BoneFunctionType *right
) {
    if (left->parameter_count != right->parameter_count
        || left->effect_parameter != right->effect_parameter
        || !bone_type_exact_equal(left->result, right->result)
        || !bone_type_effect_set_equal(checker, &left->effects, &right->effects)) {
        return false;
    }
    for (size_t index = 0; index < left->parameter_count; ++index) {
        if (left->accesses[index] != right->accesses[index]
            || !bone_type_exact_equal(left->parameters[index], right->parameters[index])) {
            return false;
        }
    }
    return true;
}

static BoneType bone_type_intern_function(
    BoneTypeChecker *checker,
    BoneFunctionType candidate
) {
    for (size_t index = 0; index < checker->types->function_type_count; ++index) {
        if (bone_type_function_equal(
            checker,
            &checker->types->function_types[index],
            &candidate
        )) {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (BoneType){.kind = BONE_TYPE_FUNCTION_SIGNATURE, .definition = index};
        }
    }
    if (!bone_resource_charge_arena(candidate.parameter_count)
        || !bone_resource_charge_arena(candidate.parameter_count)
        || !bone_resource_charge_arena(candidate.effects.count)) {
        checker->allocation_failed = true;
        free(candidate.parameters);
        free(candidate.accesses);
        free(candidate.effects.atoms);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (checker->types->function_type_count == checker->types->function_type_capacity) {
        size_t capacity = checker->types->function_type_capacity == 0
            ? 8
            : checker->types->function_type_capacity * 2;
        if (capacity < checker->types->function_type_capacity
            || capacity > SIZE_MAX / sizeof(*checker->types->function_types)) {
            checker->allocation_failed = true;
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        if (!bone_resource_charge_arena(
            capacity - checker->types->function_type_capacity)) {
            checker->allocation_failed = true;
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        BoneFunctionType *grown = realloc(
            checker->types->function_types,
            capacity * sizeof(*checker->types->function_types)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        checker->types->function_types = grown;
        checker->types->function_type_capacity = capacity;
    }
    size_t id = checker->types->function_type_count++;
    checker->types->function_types[id] = candidate;
    return (BoneType){.kind = BONE_TYPE_FUNCTION_SIGNATURE, .definition = id};
}

static BoneType bone_type_intern_application(
    BoneTypeChecker *checker,
    BoneTypeConstructor constructor,
    BoneDefId definition,
    BoneType *arguments,
    size_t argument_count
) {
    for (size_t argument = 0; argument < argument_count; ++argument) {
        BoneTypeKind kind = arguments[argument].kind;
        if (kind == BONE_TYPE_UNKNOWN || kind == BONE_TYPE_ERROR || kind == BONE_TYPE_NEVER) {
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    for (size_t index = 0; index < checker->types->type_application_count; ++index) {
        const BoneTypeApplication *application
            = &checker->types->type_applications[index];
        if (application->constructor != constructor
            || application->definition != definition
            || application->argument_count != argument_count) {
            continue;
        }
        const BoneType *existing = NULL;
        size_t existing_count = 0;
        (void)bone_type_application_arguments(
            checker->types,
            (BoneType){BONE_TYPE_APPLICATION, index},
            &existing,
            &existing_count
        );
        bool equal = true;
        for (size_t argument = 0; argument < argument_count; ++argument) {
            equal = equal && bone_type_exact_equal(
                existing[argument],
                arguments[argument]
            );
        }
        if (equal) {
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_APPLICATION, .definition = index};
        }
    }
    if (checker->types->type_application_count
        == checker->types->type_application_capacity) {
        size_t capacity = checker->types->type_application_capacity == 0
            ? 8
            : checker->types->type_application_capacity * 2;
        if (capacity < checker->types->type_application_capacity
            || capacity > SIZE_MAX / sizeof(*checker->types->type_applications)) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        if (!bone_resource_charge_arena(
            capacity - checker->types->type_application_capacity)) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        BoneTypeApplication *grown = realloc(
            checker->types->type_applications,
            capacity * sizeof(*checker->types->type_applications)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        checker->types->type_applications = grown;
        checker->types->type_application_capacity = capacity;
    }
    if (argument_count > SIZE_MAX - checker->types->type_application_argument_count) {
        checker->allocation_failed = true;
        free(arguments);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    size_t required = checker->types->type_application_argument_count + argument_count;
    if (required > checker->types->type_application_argument_capacity) {
        size_t capacity = checker->types->type_application_argument_capacity == 0
            ? 16
            : checker->types->type_application_argument_capacity;
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                free(arguments);
                return (BoneType){.kind = BONE_TYPE_ERROR};
            }
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*checker->types->type_application_arguments)) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        if (!bone_resource_charge_arena(
            capacity - checker->types->type_application_argument_capacity)) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        BoneType *grown = realloc(
            checker->types->type_application_arguments,
            capacity * sizeof(*checker->types->type_application_arguments)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        checker->types->type_application_arguments = grown;
        checker->types->type_application_argument_capacity = capacity;
    }
    size_t id = checker->types->type_application_count++;
    checker->types->type_applications[id] = (BoneTypeApplication){
        .constructor = constructor,
        .definition = definition,
        .argument_offset = checker->types->type_application_argument_count,
        .argument_count = argument_count,
    };
    memcpy(
        checker->types->type_application_arguments
            + checker->types->type_application_argument_count,
        arguments,
        argument_count * sizeof(*arguments)
    );
    checker->types->type_application_argument_count = required;
    free(arguments);
    return (BoneType){.kind = BONE_TYPE_APPLICATION, .definition = id};
}

static size_t bone_type_parameter_count(BoneTypeChecker *checker, BoneDefId definition) {
    size_t count = 0;
    BoneTypeParameterId parameter
        = checker->syntax->items[definition].first_type_parameter;
    while (parameter != BONE_AST_NONE) {
        ++count;
        parameter = checker->syntax->type_parameters[parameter].next;
    }
    return count;
}

static BoneType bone_type_from_id(BoneTypeChecker *checker, BoneTypeId type_id) {
    if (checker->declared_states[type_id] == 2) {
        return checker->types->declared_types[type_id];
    }
    const BoneSyntaxType *syntax_type = &checker->syntax->types[type_id];
    BoneType type = {.kind = BONE_TYPE_ERROR};
    if (syntax_type->kind == BONE_SYNTAX_TYPE_TUPLE) {
        size_t count = 0;
        BoneTypeArgumentId argument = syntax_type->first_argument;
        while (argument != BONE_AST_NONE) {
            ++count;
            argument = checker->syntax->type_arguments[argument].next;
        }
        BoneType *elements = malloc(count * sizeof(*elements));
        if (elements == NULL) {
            checker->allocation_failed = true;
        } else {
            argument = syntax_type->first_argument;
            bool valid = true;
            for (size_t index = 0; index < count; ++index) {
                elements[index] = bone_type_from_id(
                    checker, checker->syntax->type_arguments[argument].type);
                valid = valid && elements[index].kind != BONE_TYPE_ERROR;
                argument = checker->syntax->type_arguments[argument].next;
            }
            if (valid) {
                type = bone_type_intern_application(checker,
                    BONE_TYPE_CONSTRUCTOR_TUPLE, BONE_AST_NONE, elements, count);
            } else {
                free(elements);
            }
        }
    } else if (syntax_type->kind == BONE_SYNTAX_TYPE_FUNCTION) {
        size_t parameter_count = 0;
        BoneTypeArgumentId argument_id = syntax_type->first_argument;
        while (argument_id != BONE_AST_NONE) {
            ++parameter_count;
            argument_id = checker->syntax->type_arguments[argument_id].next;
        }
        BoneFunctionType candidate = {.effect_parameter = BONE_AST_NONE};
        if (syntax_type->has_effect_tail) {
            candidate.effect_parameter
                = checker->hir->type_effect_resolutions[type_id].target;
        } else {
            BoneEffectId effect = syntax_type->first_effect;
            while (effect != BONE_AST_NONE) {
                BoneEffectResolution resolution = checker->hir->effect_resolutions[effect];
                if (resolution.kind == BONE_EFFECT_RESOLUTION_PARAMETER) {
                    candidate.effect_parameter = resolution.target;
                }
                effect = checker->syntax->effects[effect].next;
            }
        }
        if (parameter_count != 0) {
            if (parameter_count > SIZE_MAX / sizeof(*candidate.parameters)
                || parameter_count > SIZE_MAX / sizeof(*candidate.accesses)) {
                checker->allocation_failed = true;
            } else {
                candidate.parameters = malloc(
                    parameter_count * sizeof(*candidate.parameters)
                );
                candidate.accesses = malloc(
                    parameter_count * sizeof(*candidate.accesses)
                );
                if (candidate.parameters == NULL || candidate.accesses == NULL) {
                    checker->allocation_failed = true;
                }
            }
        }
        candidate.parameter_count = parameter_count;
        bool valid = !checker->allocation_failed;
        argument_id = syntax_type->first_argument;
        for (size_t index = 0; valid && index < parameter_count; ++index) {
            const BoneTypeArgument *argument = &checker->syntax->type_arguments[argument_id];
            candidate.parameters[index] = bone_type_from_id(checker, argument->type);
            candidate.accesses[index] = argument->access;
            valid = candidate.parameters[index].kind != BONE_TYPE_ERROR;
            argument_id = argument->next;
        }
        if (valid) {
            candidate.result = bone_type_from_id(checker, syntax_type->return_type);
            valid = candidate.result.kind != BONE_TYPE_ERROR;
        }
        if (valid) {
            valid = bone_type_normalize_effects(
                checker,
                type_id,
                syntax_type->first_effect,
                &candidate.effects
            );
        }
        if (valid) {
            type = bone_type_intern_function(checker, candidate);
        } else {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
        }
    } else if (syntax_type->kind == BONE_SYNTAX_TYPE_UNIT) {
        type = (BoneType){.kind = BONE_TYPE_UNIT};
    } else {
        BoneTypeResolution resolution = checker->hir->type_resolutions[type_id];
        if (syntax_type->is_capability
            && (syntax_type->first_argument != BONE_AST_NONE
                || resolution.kind != BONE_TYPE_RESOLUTION_DEFINITION
                || resolution.target >= checker->syntax->item_count
                || checker->syntax->items[resolution.target].kind
                    != BONE_ITEM_CAPABILITY)) {
            bone_type_error(
                checker,
                "BONE-TYPE-009",
                syntax_type->span,
                "capability qualifies only a direct capability declaration"
            );
            checker->declared_states[type_id] = 2;
            checker->types->declared_types[type_id] = type;
            return type;
        }
        size_t expected_count = 0;
        BoneTypeConstructor constructor = BONE_TYPE_CONSTRUCTOR_USER;
        BoneDefId definition = BONE_AST_NONE;
        if (resolution.kind == BONE_TYPE_RESOLUTION_DEFINITION) {
            definition = resolution.target;
            expected_count = bone_type_parameter_count(checker, definition);
        }
        if (syntax_type->first_argument != BONE_AST_NONE) {
        size_t count = 0;
        bool valid = expected_count != 0
            && resolution.kind != BONE_TYPE_RESOLUTION_PARAMETER;
        BoneType *candidate_arguments = NULL;
        BoneTypeArgumentId argument_id = syntax_type->first_argument;
        while (argument_id != BONE_AST_NONE) {
            ++count;
            const BoneTypeArgument *argument = &checker->syntax->type_arguments[argument_id];
            BoneType argument_type = bone_type_from_id(checker, argument->type);
            valid = valid && argument_type.kind != BONE_TYPE_ERROR;
            argument_id = argument->next;
        }
        if (count != 0 && count <= SIZE_MAX / sizeof(*candidate_arguments)) {
            candidate_arguments = malloc(count * sizeof(*candidate_arguments));
            if (candidate_arguments == NULL) checker->allocation_failed = true;
        }
        argument_id = syntax_type->first_argument;
        for (size_t index = 0; candidate_arguments != NULL && index < count; ++index) {
            candidate_arguments[index] = bone_type_from_id(
                checker,
                checker->syntax->type_arguments[argument_id].type
            );
            argument_id = checker->syntax->type_arguments[argument_id].next;
        }
        if (!valid || count != expected_count) {
            free(candidate_arguments);
            bone_type_error(
                checker,
                "BONE-TYPE-009",
                syntax_type->span,
                resolution.kind == BONE_TYPE_RESOLUTION_PARAMETER
                    ? "type parameters cannot be applied"
                    : "type arguments do not match the type parameters of the type"
            );
        } else if (!checker->allocation_failed) {
            type = bone_type_intern_application(
                checker,
                constructor,
                definition,
                candidate_arguments,
                count
            );
        }
        } else if (resolution.kind == BONE_TYPE_RESOLUTION_PARAMETER) {
            type = (BoneType){.kind = BONE_TYPE_PARAMETER, .definition = resolution.target};
        } else if (resolution.kind == BONE_TYPE_RESOLUTION_SELF) {
            type = (BoneType){.kind = BONE_TYPE_SELF, .definition = resolution.target};
        } else if (resolution.kind == BONE_TYPE_RESOLUTION_BUILTIN
            && !syntax_type->is_capability) {
            if (resolution.target == BONE_TYPE_BUILTIN_INT64) {
                type = (BoneType){.kind = BONE_TYPE_INT64};
            } else if (resolution.target == BONE_TYPE_BUILTIN_BOOL) {
                type = (BoneType){.kind = BONE_TYPE_BOOL};
            } else if (resolution.target == BONE_TYPE_BUILTIN_TEXT) {
                type = (BoneType){.kind = BONE_TYPE_TEXT};
            } else {
                bone_type_error(
                    checker,
                    "BONE-TYPE-009",
                    syntax_type->span,
                    "a generic type is written with its type arguments"
                );
            }
        } else if (resolution.kind == BONE_TYPE_RESOLUTION_DEFINITION) {
            const BoneSyntaxItem *item = &checker->syntax->items[resolution.target];
            bool capability_matches = syntax_type->is_capability
                == (item->kind == BONE_ITEM_CAPABILITY);
            if (!capability_matches) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-009",
                    syntax_type->span,
                    "capability type qualifier does not match the declaration"
                );
            } else if (expected_count != 0) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-009",
                    syntax_type->span,
                    "a generic type is written with its type arguments"
                );
            } else {
                type = (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = resolution.target};
            }
        } else {
            bone_type_error(
                checker,
                "BONE-TYPE-009",
                syntax_type->span,
                bone_type_span_equal(checker->source, syntax_type->name, "_")
                    ? "'_' is not a type: every type and type argument is written explicitly"
                    : "unresolved declared type"
            );
        }
    }
    checker->declared_states[type_id] = 2;
    checker->types->declared_types[type_id] = type;
    return type;
}

static bool bone_type_effect_subset(
    const BoneTypeChecker *checker,
    const BoneEffectSet *actual,
    const BoneEffectSet *expected
) {
    for (size_t actual_index = 0; actual_index < actual->count; ++actual_index) {
        bool found = false;
        for (size_t expected_index = 0; expected_index < expected->count; ++expected_index) {
            if (bone_type_effect_atom_equal(
                checker,
                &actual->atoms[actual_index],
                &expected->atoms[expected_index]
            )) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static BoneType bone_type_substitute(
    BoneTypeChecker *checker,
    BoneType type,
    BoneDefId owner,
    const BoneType *arguments,
    size_t argument_count
) {
    if (type.kind == BONE_TYPE_PARAMETER) {
        BoneTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t index = 0; index < argument_count && parameter != BONE_AST_NONE; ++index) {
            if (parameter == type.definition) return arguments[index];
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return type;
    }
    if (type.kind == BONE_TYPE_APPLICATION) {
        const BoneTypeApplication *stored = bone_type_application(checker->types, type);
        const BoneType *stored_arguments = NULL;
        size_t count = 0;
        (void)bone_type_application_arguments(
            checker->types,
            type,
            &stored_arguments,
            &count
        );
        BoneTypeApplication descriptor = *stored;
        BoneType *original = malloc(count * sizeof(*original));
        BoneType *substituted = malloc(count * sizeof(*substituted));
        if (original == NULL || substituted == NULL) {
            free(original);
            free(substituted);
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        memcpy(original, stored_arguments, count * sizeof(*original));
        bool changed = false;
        for (size_t index = 0; index < count; ++index) {
            substituted[index] = bone_type_substitute(
                checker,
                original[index],
                owner,
                arguments,
                argument_count
            );
            changed = changed || !bone_type_exact_equal(
                substituted[index],
                original[index]
            );
        }
        free(original);
        if (!changed) {
            free(substituted);
            return type;
        }
        return bone_type_intern_application(
            checker,
            descriptor.constructor,
            descriptor.definition,
            substituted,
            count
        );
    }
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *stored = &checker->types->function_types[type.definition];
        BoneFunctionType candidate = {
            .parameter_count = stored->parameter_count,
            .result = stored->result,
            .effect_parameter = stored->effect_parameter,
        };
        BoneType *original = NULL;
        if (stored->parameter_count != 0) {
            original = malloc(stored->parameter_count * sizeof(*original));
            candidate.parameters = malloc(
                stored->parameter_count * sizeof(*candidate.parameters)
            );
            candidate.accesses = malloc(
                stored->parameter_count * sizeof(*candidate.accesses)
            );
            if (original == NULL || candidate.parameters == NULL
                || candidate.accesses == NULL) {
                free(original);
                free(candidate.parameters);
                free(candidate.accesses);
                checker->allocation_failed = true;
                return (BoneType){.kind = BONE_TYPE_ERROR};
            }
            memcpy(
                original,
                stored->parameters,
                stored->parameter_count * sizeof(*original)
            );
            memcpy(candidate.accesses, stored->accesses,
                stored->parameter_count * sizeof(*candidate.accesses));
        }
        BoneType original_result = stored->result;
        if (stored->effects.count != 0) {
            candidate.effects.atoms = malloc(
                stored->effects.count * sizeof(*candidate.effects.atoms)
            );
            if (candidate.effects.atoms == NULL) {
                free(original);
                free(candidate.parameters);
                free(candidate.accesses);
                checker->allocation_failed = true;
                return (BoneType){.kind = BONE_TYPE_ERROR};
            }
            memcpy(
                candidate.effects.atoms,
                stored->effects.atoms,
                stored->effects.count * sizeof(*candidate.effects.atoms)
            );
            candidate.effects.count = stored->effects.count;
        }
        bool changed = false;
        for (size_t index = 0; index < candidate.parameter_count; ++index) {
            candidate.parameters[index] = bone_type_substitute(
                checker,
                original[index],
                owner,
                arguments,
                argument_count
            );
            changed = changed || !bone_type_exact_equal(
                candidate.parameters[index],
                original[index]
            );
        }
        candidate.result = bone_type_substitute(
            checker,
            original_result,
            owner,
            arguments,
            argument_count
        );
        changed = changed || !bone_type_exact_equal(candidate.result, original_result);
        free(original);
        if (!changed) {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return type;
        }
        return bone_type_intern_function(checker, candidate);
    }
    return type;
}

static bool bone_type_equality_definition_supported(
    BoneTypeChecker *checker,
    BoneDefId definition,
    const BoneType *arguments,
    size_t argument_count,
    unsigned char *active
);

static bool bone_type_equality_supported_recursive(
    BoneTypeChecker *checker,
    BoneType type,
    unsigned char *active
) {
    switch (type.kind) {
        case BONE_TYPE_INT64:
        case BONE_TYPE_BOOL:
        case BONE_TYPE_TEXT:
        case BONE_TYPE_UNIT:
        case BONE_TYPE_NEVER:
        /* A type parameter stands for data, which is always comparable. */
        case BONE_TYPE_PARAMETER:
            return true;
        case BONE_TYPE_NOMINAL:
            return bone_type_equality_definition_supported(
                checker, type.definition, NULL, 0, active);
        case BONE_TYPE_APPLICATION: {
            const BoneTypeApplication *application
                = bone_type_application(checker->types, type);
            const BoneType *arguments = NULL;
            size_t argument_count = 0;
            (void)bone_type_application_arguments(
                checker->types, type, &arguments, &argument_count);
            if (application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE) {
                for (size_t index = 0; index < argument_count; ++index) {
                    if (!bone_type_equality_supported_recursive(
                        checker, arguments[index], active)) return false;
                }
                return true;
            }
            return bone_type_equality_definition_supported(checker,
                application->definition, arguments, argument_count, active);
        }
        case BONE_TYPE_UNKNOWN:
        case BONE_TYPE_ERROR:
        case BONE_TYPE_FUNCTION:
        case BONE_TYPE_FUNCTION_SIGNATURE:
        case BONE_TYPE_CAPABILITY_OPERATION:
        case BONE_TYPE_VARIANT:
        case BONE_TYPE_SELF:
        case BONE_TYPE_TRAIT_METHOD:
            return false;
    }
    return false;
}

static bool bone_type_equality_definition_supported(
    BoneTypeChecker *checker,
    BoneDefId definition,
    const BoneType *arguments,
    size_t argument_count,
    unsigned char *active
) {
    if (active[definition] != 0) return true;
    const BoneSyntaxItem *item = &checker->syntax->items[definition];
    if (item->kind == BONE_ITEM_CAPABILITY || item->kind == BONE_ITEM_FUNCTION
        || item->kind == BONE_ITEM_TRAIT || item->kind == BONE_ITEM_IMPLEMENTATION) {
        return false;
    }
    active[definition] = 1;
    bool supported = true;
    if (item->kind == BONE_ITEM_RECORD) {
        BoneFieldId field = item->first_field;
        while (supported && field != BONE_AST_NONE) {
            BoneType field_type = checker->types->declared_types[
                checker->syntax->fields[field].type
            ];
            if (argument_count != 0) field_type = bone_type_substitute(
                checker, field_type, definition, arguments, argument_count);
            supported = bone_type_equality_supported_recursive(
                checker, field_type, active);
            field = checker->syntax->fields[field].next;
        }
    } else if (item->kind == BONE_ITEM_ENUM) {
        BoneVariantId variant = item->first_variant;
        while (supported && variant != BONE_AST_NONE) {
            BoneFieldId field = checker->syntax->variants[variant].first_field;
            while (supported && field != BONE_AST_NONE) {
                BoneType field_type = checker->types->declared_types[
                    checker->syntax->fields[field].type
                ];
                if (argument_count != 0) field_type = bone_type_substitute(
                    checker, field_type, definition, arguments, argument_count);
                supported = bone_type_equality_supported_recursive(
                    checker, field_type, active);
                field = checker->syntax->fields[field].next;
            }
            variant = checker->syntax->variants[variant].next;
        }
    } else if (item->kind == BONE_ITEM_TYPE) {
        BoneType representation = checker->types->representations[definition].representation;
        if (argument_count != 0) representation = bone_type_substitute(
            checker, representation, definition, arguments, argument_count);
        supported = bone_type_equality_supported_recursive(
            checker, representation, active);
    }
    active[definition] = 0;
    return supported;
}

static bool bone_type_equality_supported(
    BoneTypeChecker *checker,
    BoneType type
) {
    /* The search clears what it marks, so one buffer serves every call. */
    if (checker->equality_active == NULL && checker->syntax->item_count != 0) {
        checker->equality_active = calloc(checker->syntax->item_count, 1);
        if (checker->equality_active == NULL) {
            checker->allocation_failed = true;
            return false;
        }
    }
    return bone_type_equality_supported_recursive(checker, type, checker->equality_active);
}

static bool bone_type_infer_argument(
    BoneTypeChecker *checker,
    BoneType pattern,
    BoneType actual,
    BoneDefId owner,
    BoneType *arguments,
    size_t argument_count,
    bool *conflict
) {
    if (pattern.kind == BONE_TYPE_PARAMETER) {
        BoneTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t index = 0; index < argument_count && parameter != BONE_AST_NONE; ++index) {
            if (parameter == pattern.definition) {
                if (arguments[index].kind == BONE_TYPE_UNKNOWN) {
                    if (actual.kind == BONE_TYPE_UNKNOWN || actual.kind == BONE_TYPE_ERROR
                        || actual.kind == BONE_TYPE_NEVER) return false;
                    arguments[index] = actual;
                    return true;
                }
                if (!bone_type_exact_equal(arguments[index], actual)) *conflict = true;
                return !*conflict;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (pattern.kind == BONE_TYPE_APPLICATION && actual.kind == BONE_TYPE_APPLICATION) {
        const BoneTypeApplication *left = bone_type_application(checker->types, pattern);
        const BoneTypeApplication *right = bone_type_application(checker->types, actual);
        const BoneType *left_arguments = NULL;
        const BoneType *right_arguments = NULL;
        size_t left_count = 0;
        size_t right_count = 0;
        (void)bone_type_application_arguments(
            checker->types, pattern, &left_arguments, &left_count);
        (void)bone_type_application_arguments(
            checker->types, actual, &right_arguments, &right_count);
        if (left->constructor != right->constructor || left->definition != right->definition
            || left_count != right_count) {
            *conflict = true;
            return false;
        }
        for (size_t index = 0; index < left_count; ++index) {
            if (!bone_type_infer_argument(
                checker,
                left_arguments[index],
                right_arguments[index],
                owner,
                arguments,
                argument_count,
                conflict
            )) return false;
        }
    } else if (pattern.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && actual.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *left = &checker->types->function_types[pattern.definition];
        const BoneFunctionType *right = &checker->types->function_types[actual.definition];
        if (left->parameter_count != right->parameter_count
            || (left->effect_parameter == BONE_AST_NONE
                && (right->effect_parameter != BONE_AST_NONE
                    || !bone_type_effect_set_equal(
                        checker, &left->effects, &right->effects
                    )))) {
            *conflict = true;
            return false;
        }
        for (size_t index = 0; index < left->parameter_count; ++index) {
            if (left->accesses[index] != right->accesses[index]) {
                *conflict = true;
                return false;
            }
            if (!bone_type_infer_argument(
                checker,
                left->parameters[index],
                right->parameters[index],
                owner,
                arguments,
                argument_count,
                conflict
            )) return false;
        }
        if (!bone_type_infer_argument(
            checker,
            left->result,
            right->result,
            owner,
            arguments,
            argument_count,
            conflict
        )) return false;
    } else if (pattern.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && actual.kind == BONE_TYPE_FUNCTION
        && actual.definition < checker->syntax->item_count
        && checker->syntax->items[actual.definition].kind == BONE_ITEM_FUNCTION
        && bone_type_parameter_count(checker, actual.definition) == 0
        && checker->syntax->items[actual.definition].first_effect_parameter == BONE_AST_NONE) {
        /* A named function or a lambda passed for a function parameter:
           its declared parameter and result types; its row is checked by
           the coercion. */
        const BoneFunctionType *left = &checker->types->function_types[pattern.definition];
        const BoneSyntaxItem *item = &checker->syntax->items[actual.definition];
        BoneParameterId parameter = item->first_parameter;
        for (size_t index = 0; index < left->parameter_count; ++index) {
            if (parameter == BONE_AST_NONE
                || checker->syntax->parameters[parameter].access != left->accesses[index]) {
                *conflict = true;
                return false;
            }
            if (!bone_type_infer_argument(checker, left->parameters[index],
                    bone_type_from_id(checker, checker->syntax->parameters[parameter].type_id),
                    owner, arguments, argument_count, conflict)) return false;
            parameter = checker->syntax->parameters[parameter].next;
        }
        if (parameter != BONE_AST_NONE) {
            *conflict = true;
            return false;
        }
        if (!bone_type_infer_argument(checker, left->result,
                checker->types->definitions[actual.definition],
                owner, arguments, argument_count, conflict)) return false;
    }
    return true;
}

static bool bone_type_signature_shape_matches_parameters(
    BoneTypeChecker *checker,
    size_t expected_id,
    BoneParameterId parameter_id,
    BoneType result
) {
    size_t expected_count
        = checker->types->function_types[expected_id].parameter_count;
    size_t index = 0;
    while (parameter_id != BONE_AST_NONE && index < expected_count) {
        BoneType parameter = bone_type_from_id(
            checker,
            checker->syntax->parameters[parameter_id].type_id
        );
        if (!bone_type_equal(
            parameter,
            checker->types->function_types[expected_id].parameters[index]
        ) || checker->syntax->parameters[parameter_id].access
            != checker->types->function_types[expected_id].accesses[index]) return false;
        parameter_id = checker->syntax->parameters[parameter_id].next;
        ++index;
    }
    return parameter_id == BONE_AST_NONE && index == expected_count
        && bone_type_equal(
            result,
            checker->types->function_types[expected_id].result
        );
}

static BoneType bone_type_closed_function_signature(BoneTypeChecker *checker,
    BoneType value);

static bool bone_type_record_coercion(
    BoneTypeChecker *checker,
    BoneExprId expression,
    BoneType expected
) {
    BoneTypeTable *types = checker->types;
    if (types->function_coercion_count == types->function_coercion_capacity) {
        size_t capacity = types->function_coercion_capacity == 0
            ? 8
            : types->function_coercion_capacity * 2;
        if (capacity < types->function_coercion_capacity
            || capacity > SIZE_MAX / sizeof(*types->function_coercions)) {
            checker->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(capacity - types->function_coercion_capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        BoneFunctionCoercion *grown = realloc(
            types->function_coercions,
            capacity * sizeof(*types->function_coercions)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        types->function_coercions = grown;
        types->function_coercion_capacity = capacity;
    }
    types->function_coercions[types->function_coercion_count++] = (BoneFunctionCoercion){
        .expression = expression,
        .expected = expected,
    };
    return true;
}

/* The interface a capability implements, or BONE_AST_NONE. */
static BoneDefId bone_type_capability_interface(
    const BoneTypeChecker *checker,
    BoneDefId capability
) {
    if (capability >= checker->syntax->item_count
        || checker->syntax->items[capability].kind != BONE_ITEM_CAPABILITY
        || capability >= checker->hir->trait_resolution_count
        || checker->hir->trait_resolutions[capability].kind != BONE_RESOLUTION_DEFINITION) {
        return BONE_AST_NONE;
    }
    return checker->hir->trait_resolutions[capability].target;
}

/*
 * A capability is an interface when it is built on no source, implements no
 * interface and none of its operations has a body: the host provides it, or
 * a capability that implements it stands in for it.
 */
static bool bone_type_capability_is_interface(
    const BoneTypeChecker *checker,
    BoneDefId capability
) {
    if (capability >= checker->syntax->item_count) return false;
    const BoneSyntaxItem *item = &checker->syntax->items[capability];
    if (item->kind != BONE_ITEM_CAPABILITY || item->capability_source != BONE_AST_NONE
        || item->trait_name.start != item->trait_name.end) return false;
    for (BoneCapabilityMemberId member = item->first_member; member != BONE_AST_NONE;
        member = checker->syntax->capability_members[member].next) {
        if (checker->syntax->capability_members[member].body != BONE_AST_NONE) return false;
    }
    return true;
}

/* Notes that the capability's value at expression is given as the
   interface, once per expression. */
static void bone_type_record_interface_coercion(
    BoneTypeChecker *checker,
    BoneExprId expression,
    BoneDefId interface,
    BoneDefId capability
) {
    BoneTypeTable *types = checker->types;
    for (size_t index = types->interface_coercion_count; index > 0; --index) {
        if (types->interface_coercions[index - 1].expression == expression) return;
    }
    if (types->interface_coercion_count == types->interface_coercion_capacity) {
        size_t capacity = types->interface_coercion_capacity == 0
            ? 8 : types->interface_coercion_capacity * 2;
        BoneInterfaceCoercion *grown = capacity > SIZE_MAX / sizeof(*grown)
            || !bone_resource_charge_arena(capacity - types->interface_coercion_capacity)
            ? NULL : realloc(types->interface_coercions, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return;
        }
        types->interface_coercions = grown;
        types->interface_coercion_capacity = capacity;
    }
    types->interface_coercions[types->interface_coercion_count++] = (BoneInterfaceCoercion){
        .expression = expression,
        .interface = interface,
        .capability = capability,
    };
}

static bool bone_type_assignable(
    BoneTypeChecker *checker,
    BoneType expected,
    BoneType actual,
    BoneExprId expression
) {
    /* A capability that implements an interface is accepted wherever the
       interface is expected. */
    if (expected.kind == BONE_TYPE_NOMINAL && actual.kind == BONE_TYPE_NOMINAL
        && expected.definition != BONE_AST_NONE
        && bone_type_capability_interface(checker, actual.definition)
            == expected.definition) {
        if (expression != BONE_AST_NONE) bone_type_record_interface_coercion(
            checker, expression, expected.definition, actual.definition);
        return true;
    }
    if (expected.kind != BONE_TYPE_FUNCTION_SIGNATURE) return bone_type_equal(expected, actual);
    const BoneFunctionType *expected_function
        = &checker->types->function_types[expected.definition];
    if (actual.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *actual_function
            = &checker->types->function_types[actual.definition];
        if (actual_function->parameter_count != expected_function->parameter_count
            || !bone_type_equal(actual_function->result, expected_function->result)) {
            return false;
        }
        for (size_t index = 0; index < actual_function->parameter_count; ++index) {
            if (actual_function->accesses[index] != expected_function->accesses[index]
                || !bone_type_equal(
                actual_function->parameters[index],
                expected_function->parameters[index]
            )) return false;
        }
        return expected_function->effect_parameter != BONE_AST_NONE
            || (actual_function->effect_parameter == BONE_AST_NONE
                && bone_type_effect_subset(checker, &actual_function->effects,
                    &expected_function->effects));
    }
    BoneParameterId first_parameter = BONE_AST_NONE;
    BoneType result = {.kind = BONE_TYPE_ERROR};
    if (actual.kind == BONE_TYPE_FUNCTION
        && actual.definition < checker->syntax->item_count) {
        if (bone_type_parameter_count(checker, actual.definition) != 0
            || checker->syntax->items[actual.definition].first_effect_parameter
                != BONE_AST_NONE) {
            bone_type_error(
                checker,
                "BONE-TYPE-020",
                checker->syntax->expressions[expression].span,
                "generic functions cannot be coerced to callbacks"
            );
            return false;
        }
        first_parameter = checker->syntax->items[actual.definition].first_parameter;
        result = checker->types->definitions[actual.definition];
    } else if (actual.kind == BONE_TYPE_CAPABILITY_OPERATION
        && actual.definition < checker->syntax->capability_member_count) {
        const BoneCapabilityMember *member
            = &checker->syntax->capability_members[actual.definition];
        first_parameter = member->first_parameter;
        result = bone_type_from_id(checker, member->return_type_id);
    } else {
        return bone_type_equal(expected, actual);
    }
    if (!bone_type_signature_shape_matches_parameters(
        checker,
        expected.definition,
        first_parameter,
        result
    )) return false;
    return bone_type_record_coercion(checker, expression, expected);
}

static bool bone_type_allocate(BoneTypeChecker *checker) {
    size_t expression_count = checker->syntax->expression_count;
    size_t local_count = checker->hir->local_count;
    size_t definition_count = checker->hir->definition_count;
    if (expression_count > SIZE_MAX / sizeof(*checker->types->expressions)
        || expression_count > SIZE_MAX
            / sizeof(*checker->types->expression_capability_origins)
        || expression_count > SIZE_MAX
            / sizeof(*checker->types->expression_operation_origins)
        || expression_count > SIZE_MAX / sizeof(*checker->types->call_instantiations)
        || expression_count > SIZE_MAX / sizeof(*checker->types->method_resolutions)
        || expression_count > SIZE_MAX / sizeof(*checker->types->field_resolutions)
        || expression_count > SIZE_MAX / sizeof(*checker->types->variant_resolutions)
        || expression_count > SIZE_MAX / sizeof(*checker->types->tuple_projections)
        || checker->syntax->pattern_count > SIZE_MAX
            / sizeof(*checker->types->pattern_variant_resolutions)
        || checker->syntax->pattern_count > SIZE_MAX
            / sizeof(*checker->types->pattern_types)
        || checker->syntax->pattern_binding_count > SIZE_MAX
            / sizeof(*checker->types->pattern_field_resolutions)
        || checker->syntax->pattern_binding_count > SIZE_MAX
            / sizeof(*checker->types->pattern_tuple_ordinals)
        || checker->syntax->argument_count > SIZE_MAX
            / sizeof(*checker->types->argument_field_resolutions)
        || checker->syntax->statement_count > SIZE_MAX
            / sizeof(*checker->types->loop_facts)
        || expression_count > SIZE_MAX / sizeof(*checker->types->constructions)
        || local_count > SIZE_MAX / sizeof(*checker->types->locals)
        || local_count > SIZE_MAX / sizeof(*checker->types->local_capability_origins)
        || local_count > SIZE_MAX / sizeof(*checker->types->local_operation_origins)
        || definition_count > SIZE_MAX / sizeof(*checker->types->definitions)
        || definition_count > SIZE_MAX / sizeof(*checker->types->representations)
        || checker->syntax->type_count > SIZE_MAX / sizeof(*checker->types->declared_types)) {
        return false;
    }
#define CHARGE_MANY(count, copies) \
    do { for (size_t charge = 0; charge < (copies); ++charge) { \
        if (!bone_resource_charge_arena(count)) return false; \
    } } while (0)
    CHARGE_MANY(expression_count, 11);
    CHARGE_MANY(local_count, 3);
    CHARGE_MANY(definition_count, 3);
    CHARGE_MANY(checker->syntax->type_count, 2);
    CHARGE_MANY(checker->syntax->pattern_count, 2);
    CHARGE_MANY(checker->syntax->pattern_binding_count, 2);
    CHARGE_MANY(checker->syntax->argument_count, 1);
    CHARGE_MANY(checker->syntax->statement_count, 2);
#undef CHARGE_MANY
    checker->types->expressions = calloc(expression_count, sizeof(*checker->types->expressions));
    checker->types->expression_capability_origins = malloc(
        expression_count * sizeof(*checker->types->expression_capability_origins)
    );
    checker->types->expression_operation_origins = malloc(
        expression_count * sizeof(*checker->types->expression_operation_origins)
    );
    checker->types->locals = calloc(local_count, sizeof(*checker->types->locals));
    checker->types->local_capability_origins = malloc(
        local_count * sizeof(*checker->types->local_capability_origins)
    );
    checker->types->local_operation_origins = malloc(
        local_count * sizeof(*checker->types->local_operation_origins)
    );
    checker->types->definitions = calloc(
        definition_count,
        sizeof(*checker->types->definitions)
    );
    checker->types->declared_types = calloc(
        checker->syntax->type_count,
        sizeof(*checker->types->declared_types)
    );
    checker->types->call_instantiations = calloc(
        expression_count,
        sizeof(*checker->types->call_instantiations)
    );
    checker->types->method_resolutions = calloc(
        expression_count,
        sizeof(*checker->types->method_resolutions)
    );
    checker->types->field_resolutions = malloc(
        expression_count * sizeof(*checker->types->field_resolutions)
    );
    checker->types->variant_resolutions = malloc(
        expression_count * sizeof(*checker->types->variant_resolutions)
    );
    checker->types->tuple_projections = malloc(
        expression_count * sizeof(*checker->types->tuple_projections)
    );
    checker->types->pattern_variant_resolutions = malloc(
        checker->syntax->pattern_count
            * sizeof(*checker->types->pattern_variant_resolutions)
    );
    checker->types->pattern_types = calloc(
        checker->syntax->pattern_count, sizeof(*checker->types->pattern_types)
    );
    checker->types->pattern_field_resolutions = malloc(
        checker->syntax->pattern_binding_count
            * sizeof(*checker->types->pattern_field_resolutions)
    );
    checker->types->pattern_tuple_ordinals = malloc(
        checker->syntax->pattern_binding_count
            * sizeof(*checker->types->pattern_tuple_ordinals)
    );
    checker->types->argument_field_resolutions = malloc(
        checker->syntax->argument_count
            * sizeof(*checker->types->argument_field_resolutions)
    );
    checker->types->implementation_targets = calloc(
        definition_count,
        sizeof(*checker->types->implementation_targets)
    );
    checker->types->representations = calloc(
        definition_count,
        sizeof(*checker->types->representations)
    );
    checker->types->constructions = calloc(
        expression_count,
        sizeof(*checker->types->constructions)
    );
    checker->types->value_projections = calloc(
        expression_count == 0 ? 1 : expression_count,
        sizeof(*checker->types->value_projections)
    );
    checker->types->overloads = malloc(
        (expression_count == 0 ? 1 : expression_count)
            * sizeof(*checker->types->overloads)
    );
    checker->types->loop_facts = calloc(
        checker->syntax->statement_count,
        sizeof(*checker->types->loop_facts)
    );
    checker->checked_in = calloc(expression_count, sizeof(*checker->checked_in));
    checker->checked_pass = 1;
    checker->declared_states = calloc(
        checker->syntax->type_count,
        sizeof(*checker->declared_states)
    );
    if ((expression_count != 0
            && (checker->types->expressions == NULL
                || checker->types->expression_capability_origins == NULL
                || checker->types->expression_operation_origins == NULL
                || checker->types->call_instantiations == NULL
                || checker->types->method_resolutions == NULL
                || checker->types->field_resolutions == NULL
                || checker->types->variant_resolutions == NULL
                || checker->types->tuple_projections == NULL
                || checker->types->value_projections == NULL
                || checker->types->overloads == NULL
                || checker->types->constructions == NULL
                || checker->checked_in == NULL))
        || (checker->syntax->statement_count != 0
            && checker->types->loop_facts == NULL)
        || (local_count != 0
            && (checker->types->locals == NULL
                || checker->types->local_capability_origins == NULL
                || checker->types->local_operation_origins == NULL))
        || (definition_count != 0 && (checker->types->definitions == NULL
                || checker->types->implementation_targets == NULL
                || checker->types->representations == NULL))) {
        return false;
    }
    if (checker->syntax->pattern_count != 0
        && (checker->types->pattern_variant_resolutions == NULL
            || checker->types->pattern_types == NULL)) return false;
    if (checker->syntax->pattern_binding_count != 0
        && (checker->types->pattern_field_resolutions == NULL
            || checker->types->pattern_tuple_ordinals == NULL)) return false;
    if (checker->syntax->argument_count != 0
        && checker->types->argument_field_resolutions == NULL) return false;
    if (checker->syntax->type_count != 0
        && (checker->types->declared_types == NULL || checker->declared_states == NULL)) {
        return false;
    }
    checker->types->expression_count = expression_count;
    checker->types->local_count = local_count;
    checker->types->definition_count = definition_count;
    checker->types->declared_type_count = checker->syntax->type_count;
    checker->types->call_instantiation_count = expression_count;
    checker->types->method_resolution_count = expression_count;
    checker->types->member_resolution_count = expression_count;
    checker->types->tuple_projection_count = expression_count;
    checker->types->value_projection_count = expression_count;
    checker->types->overload_count = expression_count;
    checker->types->pattern_resolution_count = checker->syntax->pattern_count;
    checker->types->pattern_child_resolution_count
        = checker->syntax->pattern_binding_count;
    checker->types->argument_resolution_count = checker->syntax->argument_count;
    for (size_t index = 0; index < expression_count; ++index) {
        checker->types->field_resolutions[index] = BONE_AST_NONE;
        checker->types->variant_resolutions[index] = BONE_AST_NONE;
        checker->types->tuple_projections[index] = BONE_AST_NONE;
        checker->types->overloads[index] = BONE_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->pattern_count; ++index) {
        checker->types->pattern_variant_resolutions[index] = BONE_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->pattern_binding_count; ++index) {
        checker->types->pattern_field_resolutions[index] = BONE_AST_NONE;
        checker->types->pattern_tuple_ordinals[index] = BONE_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->argument_count; ++index) {
        checker->types->argument_field_resolutions[index] = BONE_AST_NONE;
    }
    checker->types->implementation_target_count = definition_count;
    checker->types->representation_count = definition_count;
    checker->types->construction_count = expression_count;
    checker->types->loop_fact_count = checker->syntax->statement_count;
    for (size_t index = 0; index < expression_count; ++index) {
        checker->types->expression_capability_origins[index] = BONE_PROVENANCE_NONE;
        checker->types->expression_operation_origins[index] = BONE_PROVENANCE_NONE;
        checker->types->call_instantiations[index].function = BONE_AST_NONE;
        checker->types->constructions[index].definition = BONE_AST_NONE;
        checker->types->method_resolutions[index] = (BoneMethodResolution){
            .kind = BONE_METHOD_RESOLUTION_NONE,
            .call = BONE_AST_NONE,
            .trait = BONE_AST_NONE,
            .requirement = BONE_AST_NONE,
            .implementation = BONE_AST_NONE,
            .method = BONE_AST_NONE,
        };
    }
    for (size_t index = 0; index < local_count; ++index) {
        checker->types->local_capability_origins[index] = BONE_PROVENANCE_NONE;
        checker->types->local_operation_origins[index] = BONE_PROVENANCE_NONE;
    }
    return true;
}

static void bone_type_error(
    BoneTypeChecker *checker,
    const char *code,
    BoneSpan span,
    const char *message
) {
    bone_diagnostics_add(
        checker->diagnostics,
        code,
        BONE_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static BoneType bone_type_expression(BoneTypeChecker *checker, BoneExprId expression_id);
static BoneType bone_type_from_id(BoneTypeChecker *checker, BoneTypeId type_id);
static BoneVariantId bone_type_find_variant(
    BoneTypeChecker *checker, BoneDefId definition, BoneSpan name);

static bool bone_type_mentions_parameter(
    const BoneTypeChecker *checker,
    BoneType type,
    BoneTypeParameterId parameter,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == BONE_TYPE_PARAMETER) return type.definition == parameter;
    if (type.kind == BONE_TYPE_APPLICATION) {
        const BoneType *arguments = NULL;
        size_t count = 0;
        if (!bone_type_application_arguments(
                checker->types, type, &arguments, &count)) return false;
        for (size_t index = 0; index < count; ++index) {
            if (bone_type_mentions_parameter(
                    checker, arguments[index], parameter, depth + 1)) return true;
        }
        return false;
    }
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && type.definition < checker->types->function_type_count) {
        const BoneFunctionType *function
            = &checker->types->function_types[type.definition];
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (bone_type_mentions_parameter(
                    checker, function->parameters[index], parameter, depth + 1)) {
                return true;
            }
        }
        return bone_type_mentions_parameter(
            checker, function->result, parameter, depth + 1);
    }
    return false;
}

/*
 * True when the type of the expression has to come from the expected type: it
 * is a record literal or enum constructor of a generic type written without
 * type arguments whose fields or payload cannot fix every type parameter
 * (because a parameter does not occur in them, or an argument is itself such
 * an expression), a built-in constructor, a tuple with such an element, or a
 * block, `if` or `match` all of whose results are such expressions.
 * It decides which operand of a comparison, and which branch of an `if` or
 * arm of a `match`, is checked first.
 */
static bool bone_type_expression_needs_context(
    BoneTypeChecker *checker, BoneExprId expression, size_t depth
) {
    if (expression >= checker->syntax->expression_count || depth >= 256) return false;
    const BoneExpr *node = &checker->syntax->expressions[expression];
    BoneArgumentId first_argument = BONE_AST_NONE;
    BoneExprId head = BONE_AST_NONE;
    BoneSpan variant_name = {0};
    bool variant = false;
    if (node->kind == BONE_EXPR_TUPLE) {
        first_argument = node->as.tuple.first_element;
    } else if (node->kind == BONE_EXPR_COLLECTION) {
        /* An empty list or map says nothing about its element types. */
        if (node->as.collection.first_element == BONE_AST_NONE) return true;
        first_argument = node->as.collection.first_element;
    } else if (node->kind == BONE_EXPR_RECORD) {
        head = node->as.record.type;
        first_argument = node->as.record.first_field;
    } else if (node->kind == BONE_EXPR_FIELD) {
        head = node->as.field.base;
        variant_name = node->as.field.name;
        variant = true;
    } else if (node->kind == BONE_EXPR_CALL) {
        BoneExprId callee = node->as.call.callee;
        if (callee >= checker->syntax->expression_count) return false;
        if (checker->syntax->expressions[callee].kind != BONE_EXPR_FIELD) return false;
        head = checker->syntax->expressions[callee].as.field.base;
        variant_name = checker->syntax->expressions[callee].as.field.name;
        variant = true;
        first_argument = node->as.call.first_argument;
    } else if (node->kind == BONE_EXPR_BLOCK) {
        BoneStatementId statement = node->as.block.first_statement;
        size_t statements = 0;
        while (statement < checker->syntax->statement_count
            && checker->syntax->statements[statement].next != BONE_AST_NONE
            && statements++ < checker->syntax->statement_count) {
            statement = checker->syntax->statements[statement].next;
        }
        return statement < checker->syntax->statement_count
            && checker->syntax->statements[statement].kind == BONE_STATEMENT_EXPRESSION
            && bone_type_expression_needs_context(checker,
                checker->syntax->statements[statement].as.expression, depth + 1);
    } else if (node->kind == BONE_EXPR_IF) {
        return bone_type_expression_needs_context(
                checker, node->as.if_expr.then_branch, depth + 1)
            && bone_type_expression_needs_context(
                checker, node->as.if_expr.else_branch, depth + 1);
    } else if (node->kind == BONE_EXPR_MATCH) {
        BoneMatchArmId arm = node->as.match_expr.first_arm;
        size_t arms = 0;
        if (arm == BONE_AST_NONE) return false;
        while (arm < checker->syntax->match_arm_count
            && arms++ < checker->syntax->match_arm_count) {
            if (!bone_type_expression_needs_context(
                    checker, checker->syntax->match_arms[arm].value, depth + 1)) {
                return false;
            }
            arm = checker->syntax->match_arms[arm].next;
        }
        return arm == BONE_AST_NONE;
    } else {
        return false;
    }
    BoneFieldId first_field = BONE_AST_NONE;
    BoneTypeParameterId first_parameter = BONE_AST_NONE;
    if (node->kind != BONE_EXPR_TUPLE && node->kind != BONE_EXPR_COLLECTION) {
        if (head >= checker->syntax->expression_count
            || head >= checker->hir->resolution_count
            || checker->syntax->expressions[head].kind == BONE_EXPR_TYPE_APPLICATION) {
            return false;
        }
        BoneResolution resolution = checker->hir->resolutions[head];
        if (resolution.kind != BONE_RESOLUTION_DEFINITION
            || resolution.target >= checker->syntax->item_count) return false;
        const BoneSyntaxItem *item = &checker->syntax->items[resolution.target];
        if (item->first_type_parameter == BONE_AST_NONE
            || item->kind != (variant ? BONE_ITEM_ENUM : BONE_ITEM_RECORD)) return false;
        first_parameter = item->first_type_parameter;
        first_field = item->first_field;
        if (variant) {
            BoneVariantId found = bone_type_find_variant(
                checker, resolution.target, variant_name);
            if (found == BONE_AST_NONE) return false;
            first_field = checker->syntax->variants[found].first_field;
        }
    }
    size_t traversed = 0;
    for (BoneTypeParameterId parameter = first_parameter;
        parameter != BONE_AST_NONE && parameter < checker->syntax->type_parameter_count
            && traversed++ < checker->syntax->type_parameter_count;
        parameter = checker->syntax->type_parameters[parameter].next) {
        bool mentioned = false;
        size_t fields = 0;
        for (BoneFieldId field = first_field;
            !mentioned && field != BONE_AST_NONE && field < checker->syntax->field_count
                && fields++ < checker->syntax->field_count;
            field = checker->syntax->fields[field].next) {
            mentioned = bone_type_mentions_parameter(checker,
                bone_type_from_id(checker, checker->syntax->fields[field].type),
                parameter, 0);
        }
        if (!mentioned) return true;
    }
    traversed = 0;
    while (first_argument != BONE_AST_NONE
        && first_argument < checker->syntax->argument_count
        && traversed++ < checker->syntax->argument_count) {
        if (bone_type_expression_needs_context(checker,
                checker->syntax->arguments[first_argument].value, depth + 1)) return true;
        first_argument = checker->syntax->arguments[first_argument].next;
    }
    return false;
}

static bool bone_type_context_available(
    const BoneTypeChecker *checker,
    BoneType type,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == BONE_TYPE_PARAMETER) {
        /* A lambda's type parameters are its function's. */
        BoneDefId scope = checker->current_definition;
        if (scope < checker->syntax->item_count && checker->syntax->items[scope].is_lambda) {
            scope = checker->syntax->items[scope].lambda_owner;
        }
        return type.definition < checker->syntax->type_parameter_count
            && checker->syntax->type_parameters[type.definition].owner_item == scope;
    }
    if (type.kind != BONE_TYPE_APPLICATION) return type.kind != BONE_TYPE_UNKNOWN;
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (!bone_type_application_arguments(
            checker->types, type, &arguments, &count)) return false;
    for (size_t index = 0; index < count; ++index) {
        if (!bone_type_context_available(checker, arguments[index], depth + 1)) {
            return false;
        }
    }
    return true;
}
static BoneType bone_type_expression_contextual(
    BoneTypeChecker *checker, BoneExprId expression_id
);
/* Checks an expression in a position that expects the given type. */
static BoneType bone_type_expression_expected(
    BoneTypeChecker *checker, BoneExprId expression_id, BoneType expected
) {
    BoneType previous = checker->contextual_expected;
    checker->contextual_expected = expected;
    BoneType result = bone_type_expression_contextual(checker, expression_id);
    checker->contextual_expected = previous;
    return result;
}
/* Checks an expression in a position that expects no particular type: an
   enclosing expectation never reaches an operand, callee or condition. */
static BoneType bone_type_expression(BoneTypeChecker *checker, BoneExprId expression_id) {
    return bone_type_expression_expected(
        checker, expression_id, (BoneType){.kind = BONE_TYPE_UNKNOWN});
}
/* Checks an expression in statement position, whose value nothing uses. A
   block, `if`, `match` or `try … recover` there has type () (or Never when
   it cannot complete), and its branches are in statement position too, so
   they need not have one type. What is dropped is judged on the IR, once
   every call's effects are known (BONE-TYPE-043). */
static BoneType bone_type_statement(BoneTypeChecker *checker, BoneExprId expression_id) {
    checker->statement_position = true;
    BoneType type = bone_type_expression(checker, expression_id);
    checker->statement_position = false;
    return type;
}
/* The type of a construct in statement position so far, `combined`, with
   one more branch: Never while every branch is, else (). */
static BoneType bone_type_dropped_branch(BoneType combined, BoneType branch, bool first) {
    if (branch.kind == BONE_TYPE_ERROR || combined.kind == BONE_TYPE_ERROR) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (branch.kind == BONE_TYPE_NEVER && (first || combined.kind == BONE_TYPE_NEVER)) {
        return branch;
    }
    return (BoneType){.kind = BONE_TYPE_UNIT};
}
/* Checks a body: one whose result type is () is in statement position. */
static BoneType bone_type_body(BoneTypeChecker *checker, BoneExprId body, BoneType result) {
    if (result.kind == BONE_TYPE_UNIT) return bone_type_statement(checker, body);
    return bone_type_expression_expected(checker, body, result);
}
static BoneType bone_type_variant_call(
    BoneTypeChecker *checker,
    BoneType constructor,
    const BoneExpr *call
);

static BoneType bone_type_intern_variant_constructor(
    BoneTypeChecker *checker,
    BoneVariantId variant,
    BoneType owner
) {
    for (size_t index = 0; index < checker->types->variant_constructor_count; ++index) {
        const BoneVariantConstructor *candidate
            = &checker->types->variant_constructors[index];
        if (candidate->variant == variant
            && bone_type_exact_equal(candidate->owner, owner)) {
            return (BoneType){.kind = BONE_TYPE_VARIANT, .definition = index};
        }
    }
    if (checker->types->variant_constructor_count
        == checker->types->variant_constructor_capacity) {
        size_t capacity = checker->types->variant_constructor_capacity == 0
            ? 8
            : checker->types->variant_constructor_capacity * 2;
        if (capacity < checker->types->variant_constructor_capacity
            || capacity > SIZE_MAX / sizeof(*checker->types->variant_constructors)) {
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        if (!bone_resource_charge_arena(
            capacity - checker->types->variant_constructor_capacity)) {
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        BoneVariantConstructor *grown = realloc(
            checker->types->variant_constructors,
            capacity * sizeof(*checker->types->variant_constructors)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        checker->types->variant_constructors = grown;
        checker->types->variant_constructor_capacity = capacity;
    }
    size_t id = checker->types->variant_constructor_count++;
    checker->types->variant_constructors[id] = (BoneVariantConstructor){
        .variant = variant,
        .owner = owner,
    };
    return (BoneType){.kind = BONE_TYPE_VARIANT, .definition = id};
}

static BoneDefId bone_type_nominal_definition(
    BoneTypeChecker *checker,
    BoneType type
) {
    if (type.kind == BONE_TYPE_NOMINAL) return type.definition;
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    return application != NULL && application->constructor == BONE_TYPE_CONSTRUCTOR_USER
        ? application->definition
        : BONE_AST_NONE;
}

static BoneType bone_type_member_template(
    BoneTypeChecker *checker,
    BoneType owner_type,
    BoneType template
) {
    const BoneTypeApplication *application = bone_type_application(
        checker->types,
        owner_type
    );
    const BoneType *stored_arguments = NULL;
    size_t argument_count = 0;
    if (application == NULL || application->constructor != BONE_TYPE_CONSTRUCTOR_USER) {
        return template;
    }
    (void)bone_type_application_arguments(
        checker->types,
        owner_type,
        &stored_arguments,
        &argument_count
    );
    BoneType *arguments = malloc(argument_count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    memcpy(arguments, stored_arguments, argument_count * sizeof(*arguments));
    BoneDefId definition = application->definition;
    BoneType result = bone_type_substitute(
        checker,
        template,
        definition,
        arguments,
        argument_count
    );
    free(arguments);
    return result;
}

static bool bone_type_representation_has_capability(
    BoneTypeChecker *checker,
    BoneType type,
    size_t depth,
    BoneType *expanded,
    bool unresolved_parameters,
    bool function_shapes
) {
    if (depth >= 256) return true;
    if (type.kind == BONE_TYPE_PARAMETER) return unresolved_parameters;
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE && !function_shapes) return true;
    BoneDefId definition = bone_type_nominal_definition(checker, type);
    const BoneTypeApplication *application = NULL;
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (type.kind == BONE_TYPE_APPLICATION) {
        application = bone_type_application(checker->types, type);
        if (application == NULL || !bone_type_application_arguments(
            checker->types, type, &arguments, &count
        )) return true;
        if (application->constructor != BONE_TYPE_CONSTRUCTOR_USER) {
            for (size_t index = 0; index < count; ++index) {
                if (bone_type_representation_has_capability(
                    checker, arguments[index], depth + 1, expanded,
                    unresolved_parameters, function_shapes
                )) return true;
            }
        }
    }
    if (definition != BONE_AST_NONE) {
        if (definition >= checker->syntax->item_count) return true;
        BoneItemKind kind = checker->syntax->items[definition].kind;
        if (kind == BONE_ITEM_CAPABILITY) return true;
        if (kind != BONE_ITEM_TYPE && kind != BONE_ITEM_RECORD && kind != BONE_ITEM_ENUM) {
            return false;
        }
        for (size_t index = 0; index < depth; ++index) {
            if (bone_type_exact_equal(expanded[index], type)) return false;
        }
        expanded[depth] = type;
        if (kind == BONE_ITEM_TYPE) {
            const BoneTypeRepresentation *representation = bone_type_representation(
                checker->types, definition
            );
            if (representation == NULL) return true;
            BoneType next = type.kind == BONE_TYPE_APPLICATION
                ? bone_type_member_template(checker, type, representation->representation)
                : representation->representation;
            bool result = bone_type_representation_has_capability(
                checker, next, depth + 1, expanded,
                unresolved_parameters, function_shapes
            );
            return result;
        }
        if (kind == BONE_ITEM_RECORD) {
            BoneFieldId field = checker->syntax->items[definition].first_field;
            while (field != BONE_AST_NONE) {
                BoneType field_type = bone_type_member_template(
                    checker,
                    type,
                    bone_type_from_id(checker, checker->syntax->fields[field].type)
                );
                if (bone_type_representation_has_capability(
                    checker, field_type, depth + 1, expanded,
                    unresolved_parameters, function_shapes
                )) return true;
                field = checker->syntax->fields[field].next;
            }
        } else {
            BoneVariantId variant = checker->syntax->items[definition].first_variant;
            while (variant != BONE_AST_NONE) {
                BoneFieldId field = checker->syntax->variants[variant].first_field;
                while (field != BONE_AST_NONE) {
                    BoneType field_type = bone_type_member_template(
                        checker,
                        type,
                        bone_type_from_id(checker, checker->syntax->fields[field].type)
                    );
                    if (bone_type_representation_has_capability(
                        checker, field_type, depth + 1, expanded,
                        unresolved_parameters, function_shapes
                    )) return true;
                    field = checker->syntax->fields[field].next;
                }
                variant = checker->syntax->variants[variant].next;
            }
        }
    } else if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE && function_shapes) {
        if (type.definition >= checker->types->function_type_count) return true;
        const BoneFunctionType *function = &checker->types->function_types[type.definition];
        if (bone_type_representation_has_capability(
            checker, function->result, depth + 1, expanded,
            unresolved_parameters, function_shapes
        )) {
            return true;
        }
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (bone_type_representation_has_capability(
                checker, function->parameters[index], depth + 1, expanded,
                unresolved_parameters, function_shapes
            )) return true;
        }
    }
    return false;
}

static bool bone_type_representation_reaches(
    BoneTypeChecker *checker,
    BoneType type,
    BoneDefId target,
    size_t depth,
    unsigned char *expanded
) {
    if (depth >= 256) return true;
    BoneDefId definition = bone_type_nominal_definition(checker, type);
    if (definition == target) return true;
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (type.kind == BONE_TYPE_APPLICATION) {
        if (!bone_type_application_arguments(checker->types, type, &arguments, &count)) {
            return true;
        }
        const BoneTypeApplication *application = bone_type_application(checker->types, type);
        if (application == NULL) return true;
        if (application->constructor != BONE_TYPE_CONSTRUCTOR_USER) {
            for (size_t index = 0; index < count; ++index) {
                if (bone_type_representation_reaches(
                    checker, arguments[index], target, depth + 1, expanded
                )) return true;
            }
        }
    }
    if (definition != BONE_AST_NONE) {
        if (definition >= checker->syntax->item_count) return true;
        BoneItemKind kind = checker->syntax->items[definition].kind;
        if (kind != BONE_ITEM_TYPE && kind != BONE_ITEM_RECORD && kind != BONE_ITEM_ENUM) {
            return false;
        }
        if (expanded[definition] != 0) return false;
        expanded[definition] = 1;
        if (kind == BONE_ITEM_TYPE) {
            const BoneTypeRepresentation *representation = bone_type_representation(
                checker->types, definition
            );
            if (representation == NULL) return true;
            BoneType next = type.kind == BONE_TYPE_APPLICATION
                ? bone_type_member_template(checker, type, representation->representation)
                : representation->representation;
            bool result = bone_type_representation_reaches(
                checker, next, target, depth + 1, expanded
            );
            expanded[definition] = 0;
            return result;
        }
        if (kind == BONE_ITEM_RECORD) {
            BoneFieldId field = checker->syntax->items[definition].first_field;
            while (field != BONE_AST_NONE) {
                if (field >= checker->syntax->field_count) return true;
                BoneType field_type = bone_type_member_template(
                    checker, type,
                    bone_type_from_id(checker, checker->syntax->fields[field].type)
                );
                if (bone_type_representation_reaches(
                    checker, field_type, target, depth + 1, expanded
                )) return true;
                field = checker->syntax->fields[field].next;
            }
        } else {
            BoneVariantId variant = checker->syntax->items[definition].first_variant;
            while (variant != BONE_AST_NONE) {
                if (variant >= checker->syntax->variant_count) return true;
                BoneFieldId field = checker->syntax->variants[variant].first_field;
                while (field != BONE_AST_NONE) {
                    if (field >= checker->syntax->field_count) return true;
                    BoneType field_type = bone_type_member_template(
                        checker, type,
                        bone_type_from_id(checker, checker->syntax->fields[field].type)
                    );
                    if (bone_type_representation_reaches(
                        checker, field_type, target, depth + 1, expanded
                    )) return true;
                    field = checker->syntax->fields[field].next;
                }
                variant = checker->syntax->variants[variant].next;
            }
        }
        expanded[definition] = 0;
    }
    return false;
}

static bool bone_type_concrete_representation_has_capability(
    BoneTypeChecker *checker,
    BoneType type
) {
    BoneType *expanded = calloc(256, sizeof(*expanded));
    if (expanded == NULL) {
        checker->allocation_failed = true;
        return true;
    }
    bool result = bone_type_representation_has_capability(
        checker, type, 0, expanded, false, true);
    free(expanded);
    return result;
}

/*
 * Type parameters range over data: a type argument is never a capability or
 * a function, nor a type that holds one. Generic code can therefore copy and
 * compare a value of a parameter type, and no authority hides inside one.
 */
static bool bone_type_is_data(BoneTypeChecker *checker, BoneType type) {
    if (type.kind == BONE_TYPE_FUNCTION || type.kind == BONE_TYPE_FUNCTION_SIGNATURE
        || type.kind == BONE_TYPE_CAPABILITY_OPERATION
        || type.kind == BONE_TYPE_TRAIT_METHOD) return false;
    BoneType expanded[256] = {0};
    return !bone_type_representation_has_capability(
        checker, type, 0, expanded, false, false);
}

/* Reports the first inferred type argument that is not data. */
static bool bone_type_arguments_are_data(
    BoneTypeChecker *checker, const BoneType *arguments, size_t count, BoneSpan span
) {
    for (size_t index = 0; index < count; ++index) {
        if (bone_type_is_data(checker, arguments[index])) continue;
        bone_type_error_named(checker, "BONE-TYPE-032", span,
            "a type argument must be data, but ", arguments[index],
            " is or holds a capability or a function");
        return false;
    }
    return true;
}

/* Reports each written type argument in the list that is not data. */
static void bone_type_written_arguments_are_data(
    BoneTypeChecker *checker, BoneTypeArgumentId argument
) {
    for (size_t traversed = 0; argument < checker->syntax->type_argument_count
        && traversed < checker->syntax->type_argument_count; ++traversed) {
        BoneTypeId written = checker->syntax->type_arguments[argument].type;
        if (written < checker->syntax->type_count) {
            BoneType type = checker->types->declared_types[written];
            if (type.kind != BONE_TYPE_ERROR && type.kind != BONE_TYPE_UNKNOWN) {
                bone_type_arguments_are_data(checker, &type, 1,
                    checker->syntax->types[written].span);
            }
        }
        argument = checker->syntax->type_arguments[argument].next;
    }
}

static BoneType bone_type_replace_self(BoneTypeChecker *checker, BoneType type, BoneType target) {
    if (type.kind == BONE_TYPE_SELF) return target;
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *original = &checker->types->function_types[type.definition];
        BoneFunctionType candidate = {
            .parameter_count = original->parameter_count,
            .effect_parameter = original->effect_parameter,
        };
        if (candidate.parameter_count != 0) {
            candidate.parameters = malloc(
                candidate.parameter_count * sizeof(*candidate.parameters)
            );
            candidate.accesses = malloc(
                candidate.parameter_count * sizeof(*candidate.accesses)
            );
        }
        if (original->effects.count != 0) {
            candidate.effects.atoms = malloc(
                original->effects.count * sizeof(*candidate.effects.atoms)
            );
        }
        if ((candidate.parameter_count != 0
                && (candidate.parameters == NULL || candidate.accesses == NULL))
            || (original->effects.count != 0 && candidate.effects.atoms == NULL)) {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        if (candidate.parameter_count != 0) memcpy(
            candidate.parameters, original->parameters,
            candidate.parameter_count * sizeof(*candidate.parameters)
        );
        if (candidate.parameter_count != 0) memcpy(
            candidate.accesses, original->accesses,
            candidate.parameter_count * sizeof(*candidate.accesses)
        );
        candidate.result = original->result;
        candidate.effects.count = original->effects.count;
        if (original->effects.count != 0) memcpy(
            candidate.effects.atoms, original->effects.atoms,
            original->effects.count * sizeof(*candidate.effects.atoms)
        );
        for (size_t index = 0; index < candidate.parameter_count; ++index) {
            candidate.parameters[index] = bone_type_replace_self(
                checker, candidate.parameters[index], target
            );
        }
        candidate.result = bone_type_replace_self(checker, candidate.result, target);
        return bone_type_intern_function(checker, candidate);
    }
    if (type.kind != BONE_TYPE_APPLICATION) return type;
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    const BoneType *stored = NULL;
    size_t count = 0;
    (void)bone_type_application_arguments(checker->types, type, &stored, &count);
    BoneTypeApplication descriptor = *application;
    BoneType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    memcpy(arguments, stored, count * sizeof(*arguments));
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = bone_type_replace_self(checker, arguments[index], target);
    }
    return bone_type_intern_application(
        checker, descriptor.constructor, descriptor.definition, arguments, count
    );
}

static bool bone_type_closed_target(BoneTypeChecker *checker, BoneType type, size_t depth) {
    if (depth >= 256) return false;
    if (type.kind == BONE_TYPE_INT64 || type.kind == BONE_TYPE_BOOL
        || type.kind == BONE_TYPE_TEXT || type.kind == BONE_TYPE_UNIT) return true;
    if (type.kind == BONE_TYPE_NOMINAL) {
        return type.definition < checker->syntax->item_count
            && (checker->syntax->items[type.definition].kind == BONE_ITEM_RECORD
                || checker->syntax->items[type.definition].kind == BONE_ITEM_ENUM
                || checker->syntax->items[type.definition].kind == BONE_ITEM_TYPE)
            && bone_type_parameter_count(checker, type.definition) == 0;
    }
    if (type.kind != BONE_TYPE_APPLICATION) return false;
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || (application->constructor != BONE_TYPE_CONSTRUCTOR_USER
            && application->constructor != BONE_TYPE_CONSTRUCTOR_TUPLE)
        || !bone_type_application_arguments(checker->types, type, &arguments, &count)) {
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        if (!bone_type_closed_target(checker, arguments[index], depth + 1)) return false;
    }
    return true;
}

static BoneTraitMethodId bone_type_find_trait_method(
    BoneTypeChecker *checker,
    BoneDefId owner,
    BoneSpan name
) {
    BoneTraitMethodId method = checker->syntax->items[owner].first_trait_method;
    while (method != BONE_AST_NONE) {
        if (bone_type_name_equal(
            checker->source, checker->syntax->trait_methods[method].name, name
        )) return method;
        method = checker->syntax->trait_methods[method].next;
    }
    return BONE_AST_NONE;
}

static BoneTraitMethodId bone_type_resolve_method(
    BoneTypeChecker *checker,
    BoneType receiver,
    BoneSpan name,
    BoneDefId *trait,
    BoneDefId *implementation
) {
    *trait = BONE_AST_NONE;
    *implementation = BONE_AST_NONE;
    if (receiver.kind == BONE_TYPE_SELF) {
        /* Only a trait's own clauses see `Self` unreplaced: it is bounded by
           that trait. */
        if (receiver.definition >= checker->syntax->item_count
            || checker->syntax->items[receiver.definition].kind != BONE_ITEM_TRAIT) {
            return BONE_AST_NONE;
        }
        *trait = receiver.definition;
        return bone_type_find_trait_method(checker, *trait, name);
    }
    if (receiver.kind == BONE_TYPE_PARAMETER) {
        if (receiver.definition >= checker->hir->bound_resolution_count) return BONE_AST_NONE;
        BoneResolution bound = checker->hir->bound_resolutions[receiver.definition];
        if (bound.kind != BONE_RESOLUTION_DEFINITION) return BONE_AST_NONE;
        *trait = bound.target;
        return bone_type_find_trait_method(checker, *trait, name);
    }
    BoneTraitMethodId found = BONE_AST_NONE;
    for (BoneDefId item = 0; item < checker->syntax->item_count; ++item) {
        if (checker->syntax->items[item].kind != BONE_ITEM_IMPLEMENTATION
            || item >= checker->types->implementation_target_count
            || !bone_type_exact_equal(checker->types->implementation_targets[item], receiver)) {
            continue;
        }
        BoneTraitMethodId method = bone_type_find_trait_method(checker, item, name);
        if (method != BONE_AST_NONE) {
            if (found != BONE_AST_NONE) {
                bone_type_error(checker, "BONE-TYPE-021", name,
                    "method call is ambiguous across trait implementations");
                *trait = BONE_AST_NONE;
                *implementation = BONE_AST_NONE;
                return BONE_AST_NONE;
            }
            *implementation = item;
            BoneResolution resolution = checker->hir->trait_resolutions[item];
            *trait = resolution.kind == BONE_RESOLUTION_DEFINITION
                ? resolution.target : BONE_AST_NONE;
            found = method;
        }
    }
    return found;
}

static bool bone_type_has_implementation(
    BoneTypeChecker *checker,
    BoneDefId trait,
    BoneType target
) {
    if (target.kind == BONE_TYPE_PARAMETER) {
        if (target.definition >= checker->hir->bound_resolution_count) return false;
        BoneResolution evidence = checker->hir->bound_resolutions[target.definition];
        return evidence.kind == BONE_RESOLUTION_DEFINITION
            && evidence.target == trait;
    }
    for (BoneDefId item = 0; item < checker->syntax->item_count; ++item) {
        if (checker->syntax->items[item].kind == BONE_ITEM_IMPLEMENTATION
            && checker->hir->trait_resolutions[item].kind == BONE_RESOLUTION_DEFINITION
            && checker->hir->trait_resolutions[item].target == trait
            && bone_type_exact_equal(checker->types->implementation_targets[item], target)) {
            return true;
        }
    }
    return false;
}

static BoneType bone_type_expression_application(
    BoneTypeChecker *checker,
    const BoneExpr *expression
) {
    BoneType base = bone_type_expression(checker, expression->as.type_application.base);
    BoneDefId definition = base.kind == BONE_TYPE_FUNCTION
        ? base.definition
        : bone_type_nominal_definition(checker, base);
    size_t count = 0;
    BoneTypeArgumentId argument = expression->as.type_application.first_argument;
    while (argument != BONE_AST_NONE) {
        ++count;
        argument = checker->syntax->type_arguments[argument].next;
    }
    if (definition == BONE_AST_NONE || definition >= checker->syntax->item_count) {
        bone_type_error(
            checker,
            "BONE-TYPE-016",
            expression->span,
            "type arguments can only be applied to a generic declaration"
        );
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    size_t expected = bone_type_parameter_count(checker, definition);
    if (expected == 0 || count != expected) {
        bone_type_error(
            checker,
            "BONE-TYPE-016",
            expression->span,
            expected == 0
                ? "type arguments cannot be applied to a nongeneric declaration"
                : "explicit type argument count does not match the declaration"
        );
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (base.kind == BONE_TYPE_FUNCTION) return base;
    BoneType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    argument = expression->as.type_application.first_argument;
    bool valid = true;
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = bone_type_from_id(
            checker,
            checker->syntax->type_arguments[argument].type
        );
        valid = valid && arguments[index].kind != BONE_TYPE_ERROR;
        argument = checker->syntax->type_arguments[argument].next;
    }
    if (!valid) {
        free(arguments);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    BoneType result = bone_type_intern_application(
        checker,
        BONE_TYPE_CONSTRUCTOR_USER,
        definition,
        arguments,
        count
    );
    return result;
}

static BoneLocalId bone_type_find_local(
    BoneTypeChecker *checker,
    BoneLocalKind kind,
    size_t syntax_id
) {
    return bone_hir_local_for(
        checker->hir, checker->current_definition, kind, syntax_id
    );
}

static bool bone_type_is_capability(BoneTypeChecker *checker, BoneType type) {
    return type.kind == BONE_TYPE_NOMINAL
        && type.definition < checker->syntax->item_count
        && checker->syntax->items[type.definition].kind == BONE_ITEM_CAPABILITY;
}

static BoneProvenanceId bone_type_path_origin(
    BoneTypeChecker *checker,
    BoneExprId expression_id,
    const BoneProvenanceId *local_origins
) {
    const BoneExpr *expression = &checker->syntax->expressions[expression_id];
    BoneResolution resolution = checker->hir->resolutions[expression_id];
    if (expression->kind != BONE_EXPR_PATH
        || resolution.kind != BONE_RESOLUTION_LOCAL
        || resolution.target >= checker->hir->local_count) {
        return BONE_PROVENANCE_NONE;
    }
    const BoneHirLocal *local = &checker->hir->locals[resolution.target];
    if (local->owner != checker->current_definition
        || resolution.target >= checker->types->local_count) {
        return BONE_PROVENANCE_NONE;
    }
    return local_origins[resolution.target];
}

static BoneProvenanceId bone_type_block_origin(
    BoneTypeChecker *checker,
    const BoneExpr *block,
    const BoneProvenanceId *expression_origins
) {
    BoneProvenanceId result = BONE_PROVENANCE_NONE;
    bool terminated = false;
    BoneStatementId statement_id = block->as.block.first_statement;
    size_t traversed = 0;
    while (statement_id != BONE_AST_NONE && traversed++ < checker->syntax->statement_count) {
        const BoneStatement *statement = &checker->syntax->statements[statement_id];
        BoneExprId value_id = statement->kind == BONE_STATEMENT_LOOP
                || statement->kind == BONE_STATEMENT_WHILE
            ? statement->as.loop_statement.body
            : statement->kind == BONE_STATEMENT_BREAK
                    || statement->kind == BONE_STATEMENT_CONTINUE
                    || statement->kind == BONE_STATEMENT_UNREACHABLE
                ? BONE_AST_NONE
            : statement->kind == BONE_STATEMENT_LET
                || statement->kind == BONE_STATEMENT_VAR
            ? statement->as.let_statement.value
            : statement->kind == BONE_STATEMENT_ASSIGNMENT
                ? statement->as.assignment.value
            : statement->kind == BONE_STATEMENT_FAIL
                ? statement->as.fail_statement.error
            : statement->kind == BONE_STATEMENT_PANIC
                ? statement->as.panic_statement.message
            : statement->kind == BONE_STATEMENT_REQUIRE
                ? statement->as.require_statement.fallback_block
                : statement->as.expression;
        if (value_id == BONE_AST_NONE) {
            if (!terminated) result = BONE_PROVENANCE_NONE;
            if (statement->kind == BONE_STATEMENT_UNREACHABLE) terminated = true;
            statement_id = statement->next;
            continue;
        }
        BoneType value = checker->types->expressions[value_id];
        if (!terminated) {
            if (statement->kind == BONE_STATEMENT_EXPRESSION
                && value.kind != BONE_TYPE_NEVER
                && value.kind != BONE_TYPE_UNKNOWN
                && value.kind != BONE_TYPE_ERROR) {
                result = expression_origins[value_id];
            } else {
                result = BONE_PROVENANCE_NONE;
            }
            terminated = statement->kind == BONE_STATEMENT_RETURN
                || statement->kind == BONE_STATEMENT_BREAK
                || statement->kind == BONE_STATEMENT_CONTINUE
                || statement->kind == BONE_STATEMENT_PANIC
                || statement->kind == BONE_STATEMENT_FAIL
                || (statement->kind != BONE_STATEMENT_REQUIRE
                    && value.kind == BONE_TYPE_NEVER);
        }
        statement_id = statement->next;
    }
    return result;
}

static bool bone_type_join_origin(
    BoneTypeChecker *checker,
    BoneExprId value_id,
    const BoneProvenanceId *expression_origins,
    BoneProvenanceId *origin,
    bool *have_value
) {
    BoneType value = checker->types->expressions[value_id];
    if (value.kind == BONE_TYPE_NEVER) return true;
    BoneProvenanceId value_origin = expression_origins[value_id];
    if (value.kind == BONE_TYPE_UNKNOWN || value.kind == BONE_TYPE_ERROR
        || value_origin == BONE_PROVENANCE_NONE) {
        return false;
    }
    if (!*have_value) {
        *origin = value_origin;
        *have_value = true;
        return true;
    }
    *origin = bone_type_union_provenance(checker, *origin, value_origin);
    return *origin != BONE_PROVENANCE_NONE;
}

static BoneProvenanceId bone_type_join_expression_origin(
    BoneTypeChecker *checker,
    const BoneExpr *expression,
    const BoneProvenanceId *expression_origins
) {
    BoneProvenanceId origin = BONE_PROVENANCE_NONE;
    bool have_value = false;
    if (expression->kind == BONE_EXPR_IF) {
        if (!bone_type_join_origin(
                checker,
                expression->as.if_expr.then_branch,
                expression_origins,
                &origin,
                &have_value
            )
            || !bone_type_join_origin(
                checker,
                expression->as.if_expr.else_branch,
                expression_origins,
                &origin,
                &have_value
            )) {
            return BONE_PROVENANCE_NONE;
        }
    } else {
        BoneMatchArmId arm_id = expression->as.match_expr.first_arm;
        size_t traversed = 0;
        while (arm_id != BONE_AST_NONE && traversed++ < checker->syntax->match_arm_count) {
            const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
            if (!bone_type_join_origin(
                checker,
                arm->value,
                expression_origins,
                &origin,
                &have_value
            )) {
                return BONE_PROVENANCE_NONE;
            }
            arm_id = arm->next;
        }
    }
    return have_value ? origin : BONE_PROVENANCE_NONE;
}

static BoneExprId bone_type_find_authority_actual(
    BoneTypeChecker *checker,
    const BoneExpr *call,
    BoneParameterId first_parameter,
    BoneParameterId required
) {
    BoneParameterId parameter = first_parameter;
    BoneArgumentId argument = call->as.call.first_argument;
    size_t traversed = 0;
    while (argument != BONE_AST_NONE && parameter != BONE_AST_NONE) {
        if (argument >= checker->syntax->argument_count
            || parameter >= checker->syntax->parameter_count
            || traversed++ >= checker->syntax->argument_count) {
            return BONE_AST_NONE;
        }
        const BoneArgument *actual = &checker->syntax->arguments[argument];
        if (parameter == required) return actual->value;
        argument = actual->next;
        parameter = checker->syntax->parameters[parameter].next;
    }
    return BONE_AST_NONE;
}

static bool bone_type_projected_assignment_has_authority(
    BoneTypeChecker *checker, BoneType type
);

static BoneProvenanceId bone_type_expression_origin(
    BoneTypeChecker *checker,
    BoneExprId expression_id,
    BoneType type,
    bool capability
) {
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    bool tuple = application != NULL
        && application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE;
    if (capability ? !bone_type_is_capability(checker, type) && !tuple
                   : type.kind != BONE_TYPE_CAPABILITY_OPERATION && !tuple) {
        return BONE_PROVENANCE_NONE;
    }
    const BoneExpr *expression = &checker->syntax->expressions[expression_id];
    const BoneProvenanceId *expression_origins = capability
        ? checker->types->expression_capability_origins
        : checker->types->expression_operation_origins;
    const BoneProvenanceId *local_origins = capability
        ? checker->types->local_capability_origins
        : checker->types->local_operation_origins;
    if (expression->kind == BONE_EXPR_OLD) {
        return expression_origins[expression->as.old_expression];
    }
    if (capability && expression->kind == BONE_EXPR_RESULT && checker->in_contract) {
        if (checker->current_member != BONE_AST_NONE) {
            const BoneCapabilityMember *member
                = &checker->syntax->capability_members[checker->current_member];
            return member->result_authority_from_self
                ? bone_type_singleton_provenance(
                    checker,
                    checker->syntax->items[member->owner_item].capability_source
                )
                : BONE_PROVENANCE_NONE;
        }
        return bone_type_singleton_provenance(
            checker,
            checker->syntax->items[
                checker->current_definition
            ].result_authority_parameter
        );
    }
    if (expression->kind == BONE_EXPR_TUPLE) {
        BoneProvenanceId origin = BONE_PROVENANCE_NONE;
        BoneArgumentId element = expression->as.tuple.first_element;
        size_t traversed = 0;
        while (element != BONE_AST_NONE
            && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count) {
            BoneExprId value = checker->syntax->arguments[element].value;
            if (value >= checker->types->expression_count) return BONE_PROVENANCE_NONE;
            BoneProvenanceId value_origin = expression_origins[value];
            /* An element that holds authority from an unknown source makes
               the whole tuple's sources unknown. */
            if (checker->types->expression_capability_origins[value] == BONE_PROVENANCE_NONE
                && checker->types->expression_operation_origins[value] == BONE_PROVENANCE_NONE
                && bone_type_projected_assignment_has_authority(
                    checker, checker->types->expressions[value])) {
                return BONE_PROVENANCE_NONE;
            }
            if (value_origin != BONE_PROVENANCE_NONE) {
                origin = origin == BONE_PROVENANCE_NONE
                    ? value_origin
                    : bone_type_union_provenance(checker, origin, value_origin);
            }
            element = checker->syntax->arguments[element].next;
        }
        return origin;
    }
    if (expression->kind == BONE_EXPR_FIELD) {
        if (expression_id < checker->types->tuple_projection_count
            && checker->types->tuple_projections[expression_id] != BONE_AST_NONE) {
            return expression_origins[expression->as.field.base];
        }
        if (!capability) {
            return checker->types->expression_capability_origins[
                expression->as.field.base];
        }
    }
    if (capability && expression->kind == BONE_EXPR_CALL) {
        BoneExprId callee = expression->as.call.callee;
        if (callee < checker->types->expression_count) {
            BoneType callee_type = checker->types->expressions[callee];
            if (callee_type.kind == BONE_TYPE_FUNCTION
                && callee_type.definition < checker->syntax->item_count) {
                const BoneSyntaxItem *function
                    = &checker->syntax->items[callee_type.definition];
                if (function->result_authority_parameter != BONE_AST_NONE) {
                    BoneExprId actual = bone_type_find_authority_actual(
                        checker,
                        expression,
                        function->first_parameter,
                        function->result_authority_parameter
                    );
                    if (actual < checker->types->expression_count) {
                        return checker->types->expression_capability_origins[actual];
                    }
                }
            }
            if (callee_type.kind == BONE_TYPE_CAPABILITY_OPERATION
                && callee_type.definition < checker->syntax->capability_member_count
                && checker->syntax->capability_members[
                    callee_type.definition
                ].result_authority_from_self) {
                return checker->types->expression_operation_origins[callee];
            }
        }
    }
    if (capability && expression->kind == BONE_EXPR_RECORD) {
        BoneExprId type_expression = expression->as.record.type;
        BoneResolution resolution = checker->hir->resolutions[type_expression];
        if (resolution.kind == BONE_RESOLUTION_DEFINITION
            && resolution.target < checker->syntax->item_count) {
            const BoneSyntaxItem *item = &checker->syntax->items[resolution.target];
            if (item->kind == BONE_ITEM_CAPABILITY
                && item->capability_source == BONE_AST_NONE
                && expression->as.record.first_field == BONE_AST_NONE) {
                return BONE_PROVENANCE_EMPTY;
            }
            if (item->kind == BONE_ITEM_CAPABILITY
                && item->capability_source != BONE_AST_NONE) {
                BoneArgumentId field = expression->as.record.first_field;
                if (field < checker->syntax->argument_count) {
                    return checker->types->expression_capability_origins[
                        checker->syntax->arguments[field].value
                    ];
                }
            }
        }
    }
    if (expression->kind == BONE_EXPR_PATH) {
        return bone_type_path_origin(checker, expression_id, local_origins);
    }
    if (expression->kind == BONE_EXPR_BLOCK) {
        return bone_type_block_origin(checker, expression, expression_origins);
    }
    if (expression->kind == BONE_EXPR_IF || expression->kind == BONE_EXPR_MATCH) {
        return bone_type_join_expression_origin(checker, expression, expression_origins);
    }
    /* `try call` is what the call returns, when it returns, or with
       `recover` what an arm that does not leave produces. */
    if (expression->kind == BONE_EXPR_TRY) {
        BoneProvenanceId origin = BONE_PROVENANCE_NONE;
        bool have_value = false;
        if (!bone_type_join_origin(checker, expression->as.try_expr.call, expression_origins,
                &origin, &have_value)) return BONE_PROVENANCE_NONE;
        BoneMatchArmId arm_id = expression->as.try_expr.first_arm;
        size_t traversed = 0;
        while (arm_id != BONE_AST_NONE && traversed++ < checker->syntax->match_arm_count) {
            const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
            if (!bone_type_join_origin(checker, arm->value, expression_origins, &origin,
                    &have_value)) return BONE_PROVENANCE_NONE;
            arm_id = arm->next;
        }
        return have_value ? origin : BONE_PROVENANCE_NONE;
    }
    return BONE_PROVENANCE_NONE;
}

static BoneType bone_type_arguments(BoneTypeChecker *checker, BoneArgumentId argument_id) {
    BoneType last = {.kind = BONE_TYPE_UNIT};
    while (argument_id != BONE_AST_NONE) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        last = bone_type_expression(checker, argument->value);
        argument_id = argument->next;
    }
    return last;
}

/* Whether the type is the standard prelude's Bytes. */
static bool bone_type_is_bytes(const BoneTypeChecker *checker, BoneType type) {
    return type.kind == BONE_TYPE_NOMINAL && checker->bytes_definition != BONE_AST_NONE
        && type.definition == checker->bytes_definition;
}

static bool bone_type_assignment_root(BoneTypeChecker *checker, BoneExprId expression_id,
    BoneResolution *resolution, bool *projected) {
    if (expression_id >= checker->syntax->expression_count) return false;
    BoneExprId current = expression_id;
    *projected = false;
    for (;;) {
        const BoneExpr *node = &checker->syntax->expressions[current];
        if (node->kind == BONE_EXPR_FIELD) {
            if (checker->types->field_resolutions[current] == BONE_AST_NONE
                && checker->types->tuple_projections[current] == BONE_AST_NONE) return false;
            current = node->as.field.base;
        } else if (node->kind == BONE_EXPR_BINARY
            && node->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET) {
            /* `base[index]` is a place when its base is one, and is not
               bytes, whose bytes are read only. */
            current = node->as.binary.left;
            if (current < checker->syntax->expression_count
                && bone_type_is_bytes(checker, checker->types->expressions[current])) {
                return false;
            }
        } else {
            break;
        }
        *projected = true;
        if (current >= checker->syntax->expression_count) return false;
    }
    if (checker->syntax->expressions[current].kind != BONE_EXPR_PATH
        || current >= checker->hir->resolution_count) return false;
    *resolution = checker->hir->resolutions[current];
    return resolution->kind == BONE_RESOLUTION_LOCAL
        && resolution->target < checker->hir->local_count;
}

static bool bone_type_projected_assignment_has_authority(
    BoneTypeChecker *checker, BoneType type
) {
    if (type.kind == BONE_TYPE_SELF || type.kind == BONE_TYPE_CAPABILITY_OPERATION) return true;
    /* A function value that is not a bound operation is data. */
    if (type.kind == BONE_TYPE_FUNCTION || type.kind == BONE_TYPE_FUNCTION_SIGNATURE) return false;
    BoneType expanded[256] = {0};
    return bone_type_representation_has_capability(checker, type, 0, expanded, false, true);
}

static BoneType bone_type_closed_function_signature(BoneTypeChecker *checker,
    BoneType value) {
    if (value.kind != BONE_TYPE_FUNCTION || value.definition >= checker->syntax->item_count)
        return value;
    const BoneSyntaxItem *item = &checker->syntax->items[value.definition];
    if (item->kind != BONE_ITEM_FUNCTION || bone_type_parameter_count(checker, value.definition)
            != 0 || item->first_effect_parameter != BONE_AST_NONE) return value;
    /* A lambda's inferred row is not known yet; it stays a value of its own
       definition. */
    if (item->is_lambda && !item->has_effect_clause) return value;
    for (BoneEffectId effect = item->first_effect; effect != BONE_AST_NONE;
            effect = checker->syntax->effects[effect].next) {
        if (!checker->syntax->effects[effect].is_pure) return value;
    }
    size_t count = 0; BoneParameterId parameter = item->first_parameter;
    while (parameter != BONE_AST_NONE) {
        ++count; parameter = checker->syntax->parameters[parameter].next;
    }
    BoneFunctionType candidate = {.parameter_count = count, .effect_parameter = BONE_AST_NONE,
        .result = checker->types->definitions[value.definition]};
    if (count) {
        candidate.parameters = malloc(count * sizeof(*candidate.parameters));
        candidate.accesses = malloc(count * sizeof(*candidate.accesses));
        if (!candidate.parameters || !candidate.accesses) {
            free(candidate.parameters); free(candidate.accesses); checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    parameter = item->first_parameter;
    for (size_t i = 0; i < count; ++i) {
        candidate.parameters[i] = bone_type_from_id(checker,
            checker->syntax->parameters[parameter].type_id);
        candidate.accesses[i] = checker->syntax->parameters[parameter].access;
        parameter = checker->syntax->parameters[parameter].next;
    }
    return bone_type_intern_function(checker, candidate);
}

/* A local exact function remains a direct function unless every call through
 * that binding has callback syntax.  This preserves named-argument direct
 * calls while giving the bounded local callback producer its signature type. */
/* Whether a local is called, and only with positional arguments: then it
   holds a function of a fixed signature. Computed for every local at once. */
static bool bone_type_local_needs_callback_signature(BoneTypeChecker *checker,
    BoneLocalId local) {
    if (checker->local_call_uses == NULL) {
        size_t count = checker->hir->local_count;
        checker->local_call_uses = calloc(count == 0 ? 1 : count, 1);
        if (checker->local_call_uses == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        for (size_t expression = 0; expression < checker->syntax->expression_count;
                ++expression) {
            const BoneExpr *call = &checker->syntax->expressions[expression];
            if (call->kind != BONE_EXPR_CALL || call->as.call.callee
                    >= checker->hir->resolution_count) continue;
            const BoneResolution *resolution
                = &checker->hir->resolutions[call->as.call.callee];
            if (resolution->kind != BONE_RESOLUTION_LOCAL
                || resolution->target >= count) continue;
            unsigned char use = 1;
            for (BoneArgumentId argument = call->as.call.first_argument;
                    argument != BONE_AST_NONE;) {
                if (argument >= checker->syntax->argument_count
                    || checker->syntax->arguments[argument].is_named) {
                    use = 2;
                    break;
                }
                argument = checker->syntax->arguments[argument].next;
            }
            checker->local_call_uses[resolution->target] |= use;
        }
    }
    return local < checker->hir->local_count && checker->local_call_uses[local] == 1;
}

/*
 * Failure analysis.
 *
 * A function, capability operation or trait method that can fail lists the
 * error types in its effect row (`fails<E>`). A function without an effects
 * clause has its error types inferred from its body: the types of its `fail`
 * statements, of the errors of its `fails` guard lines, and the errors its
 * `try` calls let propagate. Function bodies
 * are checked callee first, so the errors of a callee are known where it is
 * called, except between functions of a recursive group that have no effects
 * clause; there a `try` records a dependency that is resolved once every
 * body has been checked.
 */

static void bone_type_list_free(BoneTypeList *list) {
    free(list->items);
    *list = (BoneTypeList){0};
}

static bool bone_type_list_contains(const BoneTypeList *list, BoneType type) {
    for (size_t index = 0; index < list->count; ++index) {
        if (bone_type_exact_equal(list->items[index], type)) return true;
    }
    return false;
}

/* Adds a type the list lacks; *added tells whether it did. */
static bool bone_type_list_add(
    BoneTypeChecker *checker, BoneTypeList *list, BoneType type, bool *added
) {
    if (added != NULL) *added = false;
    if (bone_type_list_contains(list, type)) return true;
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 4 : list->capacity * 2;
        BoneType *grown = capacity < list->capacity
            || capacity > SIZE_MAX / sizeof(*list->items)
            || !bone_resource_charge_arena(capacity - list->capacity)
            ? NULL : realloc(list->items, capacity * sizeof(*list->items));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = type;
    if (added != NULL) *added = true;
    return true;
}

static bool bone_type_list_add_all(
    BoneTypeChecker *checker, BoneTypeList *list, const BoneType *types, size_t count
) {
    for (size_t index = 0; index < count; ++index) {
        if (!bone_type_list_add(checker, list, types[index], NULL)) return false;
    }
    return true;
}

bool bone_type_error_set(
    const BoneTypeTable *table,
    BoneErrorSet set,
    const BoneType **types,
    size_t *count
) {
    if (types != NULL) *types = NULL;
    if (count != NULL) *count = 0;
    if (table == NULL || set.offset > table->error_type_count
        || set.count > table->error_type_count - set.offset
        || (table->error_type_count != 0 && table->error_types == NULL)) return false;
    if (types != NULL && set.count != 0) *types = table->error_types + set.offset;
    if (count != NULL) *count = set.count;
    return true;
}

/* Stores a set in the table's error type arena. */
static BoneErrorSet bone_type_store_errors(
    BoneTypeChecker *checker, const BoneType *types, size_t count
) {
    BoneTypeTable *table = checker->types;
    if (count == 0) return (BoneErrorSet){table->error_type_count, 0};
    if (count > table->error_type_capacity - table->error_type_count) {
        size_t capacity = table->error_type_capacity == 0 ? 16 : table->error_type_capacity;
        while (capacity - table->error_type_count < count) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return (BoneErrorSet){0, 0};
            }
            capacity *= 2;
        }
        BoneType *grown = capacity > SIZE_MAX / sizeof(*table->error_types)
            || !bone_resource_charge_arena(capacity - table->error_type_capacity)
            ? NULL : realloc(table->error_types, capacity * sizeof(*table->error_types));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return (BoneErrorSet){0, 0};
        }
        table->error_types = grown;
        table->error_type_capacity = capacity;
    }
    BoneErrorSet set = {table->error_type_count, count};
    memcpy(table->error_types + set.offset, types, count * sizeof(*types));
    table->error_type_count += count;
    return set;
}

/* Appends formatted text to a spelling, keeping it terminated when it is cut. */
static void bone_type_spell_append(char *buffer, size_t size, size_t *length, const char *text) {
    if (*length >= size) return;
    int written = snprintf(buffer + *length, size - *length, "%s", text);
    *length += written < 0 ? 0 : (size_t)written;
    if (*length >= size) *length = size;
}

static void bone_type_spell(
    const BoneTypeChecker *checker, BoneType type, char *buffer, size_t size, size_t depth);

/* Appends a span as source writes it without layout: an effect's name or argument. */
static void bone_type_spell_compact(
    const BoneTypeChecker *checker, BoneSpan span, char *buffer, size_t size, size_t *length
) {
    size_t cursor = span.start;
    for (int byte; (byte = bone_type_effect_path_next_byte(checker->source, span, &cursor)) >= 0;) {
        char text[2] = {(char)byte, '\0'};
        bone_type_spell_append(buffer, size, length, text);
    }
}

static int bone_type_spell_compare(const void *left, const void *right) {
    return strcmp(*(char *const *)left, *(char *const *)right);
}

/* A function type as source writes it: `function(Int64, inout T) -> Bool effects { pure }`.
   The effects of its row are in byte order of their spellings, then its
   effect-row parameter. */
static void bone_type_spell_function(
    const BoneTypeChecker *checker, const BoneFunctionType *function,
    char *buffer, size_t size, size_t depth
) {
    size_t length = 0;
    char part[256];
    bone_type_spell_append(buffer, size, &length, "function(");
    for (size_t index = 0; index < function->parameter_count; ++index) {
        if (index != 0) bone_type_spell_append(buffer, size, &length, ", ");
        if (function->accesses[index] == BONE_ACCESS_SHARED) {
            bone_type_spell_append(buffer, size, &length, "borrow ");
        } else if (function->accesses[index] == BONE_ACCESS_EXCLUSIVE) {
            bone_type_spell_append(buffer, size, &length, "inout ");
        }
        bone_type_spell(checker, function->parameters[index], part, sizeof(part), depth + 1);
        bone_type_spell_append(buffer, size, &length, part);
    }
    bone_type_spell_append(buffer, size, &length, ") -> ");
    bone_type_spell(checker, function->result, part, sizeof(part), depth + 1);
    bone_type_spell_append(buffer, size, &length, part);
    size_t count = function->effects.count;
    char (*atoms)[128] = count == 0 ? NULL : calloc(count, sizeof(*atoms));
    char **order = count == 0 ? NULL : calloc(count, sizeof(*order));
    if (count != 0 && (atoms == NULL || order == NULL)) count = 0;
    for (size_t index = 0; index < count; ++index) {
        const BoneEffectAtom *atom = &function->effects.atoms[index];
        size_t written = 0;
        if (atom->argument_kind == BONE_EFFECT_ATOM_ERROR) {
            bone_type_spell_append(atoms[index], sizeof(atoms[index]), &written, "fails<");
            bone_type_spell(checker, atom->error, part, sizeof(part), depth + 1);
            bone_type_spell_append(atoms[index], sizeof(atoms[index]), &written, part);
            bone_type_spell_append(atoms[index], sizeof(atoms[index]), &written, ">");
        } else {
            bone_type_spell_compact(checker, atom->name, atoms[index], sizeof(atoms[index]), &written);
            if (atom->argument_kind != BONE_EFFECT_ATOM_NO_ARGUMENT) {
                bone_type_spell_append(atoms[index], sizeof(atoms[index]), &written, "<");
                bone_type_spell_compact(
                    checker, atom->argument, atoms[index], sizeof(atoms[index]), &written);
                bone_type_spell_append(atoms[index], sizeof(atoms[index]), &written, ">");
            }
        }
        order[index] = atoms[index];
    }
    if (count > 1) qsort(order, count, sizeof(*order), bone_type_spell_compare);
    const char *tail = NULL;
    int tail_length = 0;
    if (function->effect_parameter < checker->syntax->effect_parameter_count) {
        BoneSpan name = checker->syntax->effect_parameters[function->effect_parameter].name;
        tail = checker->source->text + name.start;
        tail_length = (int)(name.end - name.start);
    }
    if (tail != NULL && count == 0) {
        snprintf(part, sizeof(part), " effects %.*s", tail_length, tail);
        bone_type_spell_append(buffer, size, &length, part);
    } else {
        bone_type_spell_append(buffer, size, &length, " effects { ");
        if (count == 0) bone_type_spell_append(buffer, size, &length, "pure");
        for (size_t index = 0; index < count; ++index) {
            if (index != 0) bone_type_spell_append(buffer, size, &length, ", ");
            bone_type_spell_append(buffer, size, &length, order[index]);
        }
        if (tail != NULL) {
            snprintf(part, sizeof(part), ", %.*s", tail_length, tail);
            bone_type_spell_append(buffer, size, &length, part);
        }
        bone_type_spell_append(buffer, size, &length, " }");
    }
    free(atoms);
    free(order);
}

/* Writes a type as source writes it, for diagnostics (@diagnostics): `Point`,
   `Option<Int64>`, `()`, `T`, a function type, and `never` for the type of
   expressions that do not complete. What is no written type is named in the
   specification's words. */
static void bone_type_spell(
    const BoneTypeChecker *checker, BoneType type, char *buffer, size_t size, size_t depth
) {
    if (size == 0) return;
    buffer[0] = '\0';
    const char *fixed = NULL;
    switch (type.kind) {
        case BONE_TYPE_INT64: fixed = "Int64"; break;
        case BONE_TYPE_BOOL: fixed = "Bool"; break;
        case BONE_TYPE_TEXT: fixed = "Text"; break;
        case BONE_TYPE_UNIT: fixed = "()"; break;
        case BONE_TYPE_NEVER: fixed = "never"; break;
        case BONE_TYPE_SELF: fixed = "Self"; break;
        case BONE_TYPE_FUNCTION: fixed = "function value"; break;
        case BONE_TYPE_CAPABILITY_OPERATION: fixed = "capability operation"; break;
        case BONE_TYPE_VARIANT: fixed = "variant"; break;
        case BONE_TYPE_TRAIT_METHOD: fixed = "trait method"; break;
        case BONE_TYPE_ERROR: fixed = "error"; break;
        case BONE_TYPE_UNKNOWN: fixed = "unknown"; break;
        default: break;
    }
    if (fixed != NULL) {
        snprintf(buffer, size, "%s", fixed);
        return;
    }
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition < checker->types->function_type_count) {
            bone_type_spell_function(checker,
                &checker->types->function_types[type.definition], buffer, size, depth);
        }
        return;
    }
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    BoneDefId definition = type.kind == BONE_TYPE_NOMINAL ? type.definition
        : application != NULL && application->constructor == BONE_TYPE_CONSTRUCTOR_USER
            ? application->definition : BONE_AST_NONE;
    size_t length = 0;
    if (definition < checker->syntax->item_count) {
        BoneSpan name = checker->syntax->items[definition].name;
        length = (size_t)snprintf(buffer, size, "%.*s",
            (int)(name.end - name.start), checker->source->text + name.start);
    } else if (type.kind == BONE_TYPE_PARAMETER
        && type.definition < checker->syntax->type_parameter_count) {
        BoneSpan name = checker->syntax->type_parameters[type.definition].name;
        snprintf(buffer, size, "%.*s",
            (int)(name.end - name.start), checker->source->text + name.start);
        return;
    } else if (application == NULL) {
        return;
    }
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || depth >= 8 || !bone_type_application_arguments(
            checker->types, type, &arguments, &count)) return;
    bool tuple = application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE;
    for (size_t index = 0; index < count && length < size; ++index) {
        length += (size_t)snprintf(buffer + length, size - length, "%s",
            index != 0 ? ", " : tuple ? "(" : "<");
        if (length >= size) break;
        bone_type_spell(checker, arguments[index], buffer + length, size - length, depth + 1);
        length += strlen(buffer + length);
    }
    if (length < size) snprintf(buffer + length, size - length, "%s", tuple ? ")" : ">");
}

/* Reports a mismatch of an expected and a found type, spelling both. */
static void bone_type_error_mismatch(
    BoneTypeChecker *checker, BoneSpan span, const char *what, BoneType expected, BoneType found
) {
    char here[256];
    char there[256];
    char message[640];
    bone_type_spell(checker, expected, here, sizeof(here), 0);
    bone_type_spell(checker, found, there, sizeof(there), 0);
    snprintf(message, sizeof(message), "%s type mismatch: expected %s, found %s", what, here, there);
    bone_type_error(checker, "BONE-TYPE-004", span, message);
}

static void bone_type_error_named(
    BoneTypeChecker *checker,
    const char *code,
    BoneSpan span,
    const char *before,
    BoneType type,
    const char *after
) {
    char spelling[256];
    char message[320];
    bone_type_spell(checker, type, spelling, sizeof(spelling), 0);
    if (snprintf(message, sizeof(message), "%s%s%s", before, spelling, after) < 0) {
        message[0] = '\0';
    }
    bone_type_error(checker, code, span, message);
}

/* An error is a concrete data value that can be copied: no function, no
   capability and no type that is still a parameter. */
static bool bone_type_valid_error_type(BoneTypeChecker *checker, BoneType type) {
    if (type.kind != BONE_TYPE_INT64 && type.kind != BONE_TYPE_BOOL
        && type.kind != BONE_TYPE_TEXT && type.kind != BONE_TYPE_UNIT
        && type.kind != BONE_TYPE_NOMINAL && type.kind != BONE_TYPE_APPLICATION) return false;
    BoneType expanded[256] = {0};
    return !bone_type_representation_has_capability(
        checker, type, 0, expanded, true, false);
}

/* The error types a row of effects declares, added to `list`. */
static void bone_type_declared_errors(
    BoneTypeChecker *checker, BoneEffectId effect_id, BoneTypeList *list
) {
    while (effect_id != BONE_AST_NONE) {
        const BoneEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->is_fails) {
            BoneType type = bone_type_from_id(checker, effect->error_type);
            if (type.kind == BONE_TYPE_ERROR) {
                /* Reported where the type was resolved. */
            } else if (!bone_type_valid_error_type(checker, type)) {
                bone_type_error(checker, "BONE-FAIL-009", effect->argument,
                    "an error type must be a concrete data type that can be copied: "
                    "it cannot hold a function, a capability or a type parameter");
            } else {
                bone_type_list_add(checker, list, type, NULL);
            }
        }
        effect_id = effect->next;
    }
}

/* Whether the errors of a function are known: it declares its effects, or
   its body has been checked. */
static bool bone_type_function_errors_known(const BoneTypeChecker *checker, BoneDefId function) {
    return function < checker->syntax->item_count
        && checker->function_error_states[function] == BONE_FUNCTION_ERRORS_KNOWN;
}

/* What can fail when the current code lets an error propagate. */
static BoneFailureOwner bone_type_failure_owner(const BoneTypeChecker *checker) {
    BoneFailureOwner owner = {
        .kind = BONE_FAILURE_OWNER_FUNCTION,
        .index = checker->current_definition,
    };
    if (checker->pure_context != NULL) {
        owner.kind = BONE_FAILURE_OWNER_PURE;
    } else if (checker->current_member != BONE_AST_NONE) {
        owner.kind = BONE_FAILURE_OWNER_MEMBER;
        owner.index = checker->current_member;
    } else if (checker->current_trait_method != BONE_AST_NONE) {
        owner.kind = BONE_FAILURE_OWNER_TRAIT_METHOD;
        owner.index = checker->current_trait_method;
    } else if (checker->current_definition < checker->syntax->item_count
        && checker->syntax->items[checker->current_definition].kind == BONE_ITEM_TEST) {
        owner.kind = BONE_FAILURE_OWNER_TEST;
    }
    return owner;
}

/* Whether the owner's errors are inferred from its body rather than declared. */
static bool bone_type_failure_owner_inferred(
    const BoneTypeChecker *checker, BoneFailureOwner owner
) {
    return owner.kind == BONE_FAILURE_OWNER_FUNCTION
        && owner.index < checker->syntax->item_count
        && !checker->syntax->items[owner.index].has_effect_clause;
}

/* The declared error types of a declared owner. */
static bool bone_type_failure_owner_declares(
    const BoneTypeChecker *checker, BoneFailureOwner owner, BoneType type
) {
    const BoneTypeList *list = NULL;
    BoneErrorSet set = {0, 0};
    if (owner.kind == BONE_FAILURE_OWNER_FUNCTION
        && owner.index < checker->syntax->item_count) {
        list = &checker->function_error_lists[owner.index];
    } else if (owner.kind == BONE_FAILURE_OWNER_MEMBER
        && owner.index < checker->types->member_error_count) {
        set = checker->types->member_errors[owner.index];
    } else if (owner.kind == BONE_FAILURE_OWNER_TRAIT_METHOD
        && owner.index < checker->types->trait_method_error_count) {
        set = checker->types->trait_method_errors[owner.index];
    }
    if (list != NULL) return bone_type_list_contains(list, type);
    for (size_t index = 0; index < set.count; ++index) {
        if (bone_type_exact_equal(checker->types->error_types[set.offset + index], type)) {
            return true;
        }
    }
    return false;
}

static bool bone_type_failure_add_edge(
    BoneTypeChecker *checker, BoneDefId from, BoneDefId to
) {
    for (size_t index = 0; index < checker->failure_edge_count; ++index) {
        if (checker->failure_edges[index].from == from
            && checker->failure_edges[index].to == to) return true;
    }
    if (checker->failure_edge_count == checker->failure_edge_capacity) {
        size_t capacity = checker->failure_edge_capacity == 0
            ? 8 : checker->failure_edge_capacity * 2;
        BoneFailureEdge *grown = capacity < checker->failure_edge_capacity
            || capacity > SIZE_MAX / sizeof(*checker->failure_edges)
            || !bone_resource_charge_arena(capacity - checker->failure_edge_capacity)
            ? NULL : realloc(checker->failure_edges, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        checker->failure_edges = grown;
        checker->failure_edge_capacity = capacity;
    }
    checker->failure_edges[checker->failure_edge_count++] = (BoneFailureEdge){from, to};
    return true;
}

/* The errors of a function used as a callee or passed as a value: added to
   `known`, or, while they are still being inferred, the function to `pending`. */
static void bone_type_function_failure(
    BoneTypeChecker *checker, BoneDefId function, BoneTypeList *known, BoneDefList *pending
) {
    if (function >= checker->syntax->item_count
        || checker->syntax->items[function].kind != BONE_ITEM_FUNCTION) return;
    if (bone_type_function_errors_known(checker, function)) {
        const BoneTypeList *errors = &checker->function_error_lists[function];
        bone_type_list_add_all(checker, known, errors->items, errors->count);
        return;
    }
    for (size_t index = 0; index < pending->count; ++index) {
        if (pending->items[index] == function) return;
    }
    if (pending->count < sizeof(pending->items) / sizeof(pending->items[0])) {
        pending->items[pending->count++] = function;
    } else {
        pending->overflow = true;
    }
}

/* The errors a value of a function type brings to a call it is passed to. */
static void bone_type_value_failure(
    BoneTypeChecker *checker, BoneType type, BoneTypeList *known, BoneDefList *pending
) {
    if (type.kind == BONE_TYPE_FUNCTION) {
        bone_type_function_failure(checker, type.definition, known, pending);
    } else if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && type.definition < checker->types->function_type_count) {
        const BoneEffectSet *effects
            = &checker->types->function_types[type.definition].effects;
        for (size_t index = 0; index < effects->count; ++index) {
            if (effects->atoms[index].argument_kind == BONE_EFFECT_ATOM_ERROR) {
                bone_type_list_add(checker, known, effects->atoms[index].error, NULL);
            }
        }
    } else if (type.kind == BONE_TYPE_CAPABILITY_OPERATION
        && type.definition < checker->types->member_error_count) {
        BoneErrorSet set = checker->types->member_errors[type.definition];
        bone_type_list_add_all(checker, known,
            set.count == 0 ? NULL : checker->types->error_types + set.offset,
            set.count);
    }
}

/*
 * The errors a checked call can fail with: those of what it calls and, when
 * the callee is generic in an effect row, those of each function value passed
 * for a callback parameter whose row is that parameter.
 */
static void bone_type_call_failure(
    BoneTypeChecker *checker, BoneExprId call_id, bool tried,
    BoneTypeList *known, BoneDefList *pending
) {
    const BoneExpr *call = &checker->syntax->expressions[call_id];
    if (call->kind == BONE_EXPR_RECORD_UPDATE) {
        /* An update of a refined type that names an error fails with it
           under `try`, as the type's construction does. */
        BoneDefId updated = bone_type_nominal_definition(
            checker, checker->types->expressions[call_id]);
        const BoneTypeRepresentation *representation = !tried
            || updated >= checker->types->definition_count
            || checker->syntax->items[updated].kind != BONE_ITEM_TYPE
            ? NULL : bone_type_representation(checker->types, updated);
        if (representation != NULL && representation->error.kind != BONE_TYPE_UNKNOWN) {
            bone_type_list_add(checker, known, representation->error, NULL);
        }
        return;
    }
    BoneExprId callee = call->as.call.callee;
    if (callee >= checker->syntax->expression_count) return;
    /* Constructing a refined type that names an error fails with it under
       `try`; without `try` a failed predicate is a defect, not a failure. */
    BoneDefId constructed = checker->types->constructions[call_id].definition;
    if (constructed != BONE_AST_NONE) {
        if (tried && constructed < checker->types->representation_count
            && checker->types->representations[constructed].error.kind
                != BONE_TYPE_UNKNOWN) {
            bone_type_list_add(checker, known,
                checker->types->representations[constructed].error, NULL);
        }
        return;
    }
    BoneType callee_type = checker->types->expressions[callee];
    const BoneMethodResolution *method = &checker->types->method_resolutions[call_id];
    if (method->kind != BONE_METHOD_RESOLUTION_NONE) {
        if (method->requirement < checker->types->trait_method_error_count) {
            BoneErrorSet set = checker->types->trait_method_errors[method->requirement];
            bone_type_list_add_all(checker, known,
                set.count == 0 ? NULL : checker->types->error_types + set.offset,
            set.count);
        }
        return;
    }
    if (callee_type.kind != BONE_TYPE_FUNCTION) {
        if (callee_type.kind == BONE_TYPE_FUNCTION_SIGNATURE
            || callee_type.kind == BONE_TYPE_CAPABILITY_OPERATION) {
            bone_type_value_failure(checker, callee_type, known, pending);
        }
        return;
    }
    BoneDefId target = callee_type.definition;
    if (target >= checker->syntax->item_count
        || checker->syntax->items[target].kind != BONE_ITEM_FUNCTION) return;
    bone_type_function_failure(checker, target, known, pending);
    const BoneSyntaxItem *item = &checker->syntax->items[target];
    if (item->first_effect_parameter == BONE_AST_NONE) return;
    /* Argument i supplies parameter i. */
    size_t traversed = 0;
    BoneParameterId parameter_id = item->first_parameter;
    for (BoneArgumentId argument_id = call->as.call.first_argument;
        argument_id != BONE_AST_NONE && argument_id < checker->syntax->argument_count
            && parameter_id != BONE_AST_NONE
            && parameter_id < checker->syntax->parameter_count
            && traversed++ < checker->syntax->argument_count;
        argument_id = checker->syntax->arguments[argument_id].next,
            parameter_id = checker->syntax->parameters[parameter_id].next) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        BoneType declared = bone_type_from_id(
            checker, checker->syntax->parameters[parameter_id].type_id);
        if (declared.kind != BONE_TYPE_FUNCTION_SIGNATURE
            || declared.definition >= checker->types->function_type_count
            || checker->types->function_types[declared.definition].effect_parameter
                != item->first_effect_parameter
            || argument->value >= checker->syntax->expression_count) continue;
        bone_type_value_failure(checker,
            checker->types->expressions[argument->value], known, pending);
    }
}

/* Remembers a checked call so that the rules for `try` are applied to it
   once the errors of every function are known. */
static void bone_type_record_failure_site(
    BoneTypeChecker *checker, BoneExprId call_id, BoneExprId try_id
) {
    if (checker->failure_site_count == checker->failure_site_capacity) {
        size_t capacity = checker->failure_site_capacity == 0
            ? 32 : checker->failure_site_capacity * 2;
        BoneFailureSite *grown = capacity < checker->failure_site_capacity
            || capacity > SIZE_MAX / sizeof(*checker->failure_sites)
            || !bone_resource_charge_arena(capacity - checker->failure_site_capacity)
            ? NULL : realloc(checker->failure_sites, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return;
        }
        checker->failure_sites = grown;
        checker->failure_site_capacity = capacity;
    }
    checker->failure_sites[checker->failure_site_count++] = (BoneFailureSite){
        .call = call_id,
        .try_expression = try_id,
        .within_try = try_id == BONE_AST_NONE ? checker->try_operand : BONE_AST_NONE,
        .owner = bone_type_failure_owner(checker),
        .pure_context = checker->pure_context,
    };
}

/* The current function misuses failure, so what it is inferred to fail with
   says nothing reliable to its callers. */
static void bone_type_failure_doubted(BoneTypeChecker *checker) {
    BoneFailureOwner owner = bone_type_failure_owner(checker);
    if (checker->function_error_doubts != NULL
        && bone_type_failure_owner_inferred(checker, owner)) {
        checker->function_error_doubts[owner.index] = 1;
    }
}

/* Whether the call names a function whose inferred errors are in doubt. */
static bool bone_type_call_doubted(const BoneTypeChecker *checker, BoneExprId call_id) {
    const BoneExpr *call = &checker->syntax->expressions[call_id];
    if (call->kind != BONE_EXPR_CALL || checker->function_error_doubts == NULL
        || call->as.call.callee >= checker->syntax->expression_count) return false;
    BoneType callee = checker->types->expressions[call->as.call.callee];
    return callee.kind == BONE_TYPE_FUNCTION
        && callee.definition < checker->syntax->item_count
        && checker->function_error_doubts[callee.definition] != 0;
}

/* An error leaves the current function: one that infers its errors gains
   it; a declared one is checked against it when every site is settled. */
static void bone_type_failure_propagates(
    BoneTypeChecker *checker, const BoneTypeList *known, const BoneDefList *pending
) {
    BoneFailureOwner owner = bone_type_failure_owner(checker);
    if (!bone_type_failure_owner_inferred(checker, owner)) return;
    BoneTypeList *errors = &checker->function_error_lists[owner.index];
    bone_type_list_add_all(checker, errors, known->items, known->count);
    for (size_t index = 0; pending != NULL && index < pending->count; ++index) {
        bone_type_failure_add_edge(checker, owner.index, pending->items[index]);
    }
}

/* `fail <expression>`. */
static void bone_type_fail_statement(
    BoneTypeChecker *checker, const BoneStatement *statement
) {
    BoneExprId error_id = statement->as.fail_statement.error;
    BoneFailureOwner owner = bone_type_failure_owner(checker);
    /* With one declared error type that type is what the value is expected
       to be, so the type arguments of a generic error can be left out. */
    BoneType expected = {.kind = BONE_TYPE_UNKNOWN};
    if (owner.kind == BONE_FAILURE_OWNER_FUNCTION
        && !bone_type_failure_owner_inferred(checker, owner)
        && checker->function_error_lists[owner.index].count == 1) {
        expected = checker->function_error_lists[owner.index].items[0];
    } else if (owner.kind == BONE_FAILURE_OWNER_MEMBER
        && checker->types->member_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->member_errors[owner.index].offset];
    } else if (owner.kind == BONE_FAILURE_OWNER_TRAIT_METHOD
        && checker->types->trait_method_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->trait_method_errors[owner.index].offset];
    }
    BoneType error = bone_type_expression_expected(checker, error_id, expected);
    if (error.kind == BONE_TYPE_ERROR || error.kind == BONE_TYPE_UNKNOWN
        || error.kind == BONE_TYPE_NEVER) return;
    BoneSpan span = checker->syntax->expressions[error_id].span;
    if (owner.kind == BONE_FAILURE_OWNER_PURE) {
        char message[160];
        snprintf(message, sizeof(message), "%s cannot fail", checker->pure_context);
        bone_type_error(checker, "BONE-FAIL-008", statement->span, message);
    } else if (!bone_type_valid_error_type(checker, error)) {
        bone_type_error(checker, "BONE-FAIL-009", span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
    } else if (owner.kind == BONE_FAILURE_OWNER_TEST) {
        /* A test whose expression fails is a failed test. */
    } else if (bone_type_failure_owner_inferred(checker, owner)) {
        bone_type_list_add(checker, &checker->function_error_lists[owner.index], error, NULL);
    } else if (!bone_type_failure_owner_declares(checker, owner, error)) {
        bone_type_error_named(checker, "BONE-FAIL-004", span,
            "the enclosing function does not declare this error: add fails<",
            error, "> to its effects");
    }
}

/* The element type of a `List<T>`; false for any other type. */
static bool bone_type_list_element(
    const BoneTypeChecker *checker, BoneType type, BoneType *element
) {
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || application->constructor != BONE_TYPE_CONSTRUCTOR_USER
        || checker->list_definition == BONE_AST_NONE
        || application->definition != checker->list_definition
        || !bone_type_application_arguments(checker->types, type, &arguments, &count)
        || count != 1) return false;
    *element = arguments[0];
    return true;
}

/* The key and value types of a `Map<K, V>`; false for any other type. */
static bool bone_type_map_entry(
    const BoneTypeChecker *checker, BoneType type, BoneType *key, BoneType *value
) {
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || application->constructor != BONE_TYPE_CONSTRUCTOR_USER
        || checker->map_definition == BONE_AST_NONE
        || application->definition != checker->map_definition
        || !bone_type_application_arguments(checker->types, type, &arguments, &count)
        || count != 2) return false;
    *key = arguments[0];
    *value = arguments[1];
    return true;
}

/* `List<element>`, or `Map<key, value>` when `value` is given. */
static BoneType bone_type_collection_of(
    BoneTypeChecker *checker, BoneType key, const BoneType *value
) {
    size_t count = value == NULL ? 1 : 2;
    BoneType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    arguments[0] = key;
    if (value != NULL) arguments[1] = *value;
    return bone_type_intern_application(checker, BONE_TYPE_CONSTRUCTOR_USER,
        value == NULL ? checker->list_definition : checker->map_definition,
        arguments, count);
}

/* Whether `+` joins two values of the type rather than adding them. */
static bool bone_type_joinable(const BoneTypeChecker *checker, BoneType type) {
    BoneType element;
    return type.kind == BONE_TYPE_TEXT || bone_type_is_bytes(checker, type)
        || bone_type_list_element(checker, type, &element);
}

/* Whether a type declaration is one whose values only the compiler builds. */
static bool bone_type_is_intrinsic(const BoneTypeChecker *checker, BoneDefId definition) {
    return definition < checker->syntax->item_count
        && checker->syntax->items[definition].intrinsic.start
            != checker->syntax->items[definition].intrinsic.end;
}

/* What part of the values of a type a pattern matches; see
   bone_type_pattern_coverage. */
typedef enum {
    BONE_COVERAGE_INVALID,
    BONE_COVERAGE_ALL,
    BONE_COVERAGE_PART,
} BonePatternCoverage;

static BonePatternCoverage bone_type_pattern_coverage(
    BoneTypeChecker *checker, BonePatternId pattern_id, BoneType type);

/* A block's statements are in statement position, and so is its last
   expression when the block is (`dropped`): it then has type () or Never. */
static BoneType bone_type_block(BoneTypeChecker *checker, const BoneExpr *block,
    bool dropped) {
    BoneType result = {.kind = BONE_TYPE_UNIT};
    bool terminated = false;
    BoneStatementId statement_id = block->as.block.first_statement;
    size_t traversed = 0;
    while (statement_id != BONE_AST_NONE && traversed++ < checker->syntax->statement_count) {
        const BoneStatement *statement = &checker->syntax->statements[statement_id];
        bool statement_reachable = !terminated;
        bool unreachable_loop_transfer = terminated && checker->loop_count != 0;
        BoneTypeLoopFrame saved_loop = unreachable_loop_transfer
            ? checker->loops[checker->loop_count - 1] : (BoneTypeLoopFrame){0};
        if (statement->kind == BONE_STATEMENT_LOOP
            || statement->kind == BONE_STATEMENT_WHILE) {
            bool pushed = checker->loop_overflow == 0 && checker->loop_count < 256;
            if (pushed) {
                checker->loops[checker->loop_count++] = (BoneTypeLoopFrame){0};
            } else {
                ++checker->loop_overflow;
                bone_type_error(
                    checker,
                    "BONE-TYPE-007",
                    statement->span,
                    "nested loops exceed the limit of 256"
                );
            }
            BoneType condition = {.kind = BONE_TYPE_BOOL};
            if (statement->kind == BONE_STATEMENT_WHILE) {
                condition = bone_type_expression(
                    checker, statement->as.loop_statement.condition
                );
                if (!bone_type_equal(condition, (BoneType){.kind = BONE_TYPE_BOOL})) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-003",
                        checker->syntax->expressions[
                            statement->as.loop_statement.condition
                        ].span,
                        "while condition must have type Bool"
                    );
                }
            }
            BoneTypeLoopFrame condition_transfers = pushed
                ? checker->loops[checker->loop_count - 1]
                : (BoneTypeLoopFrame){0};
            BoneLoopInvariantId invariant
                = statement->as.loop_statement.first_invariant;
            while (invariant != BONE_AST_NONE) {
                const BoneLoopInvariant *entry
                    = &checker->syntax->loop_invariants[invariant];
                const char *enclosing_context = checker->pure_context;
                checker->pure_context = "a loop invariant";
                BoneType predicate = bone_type_expression(checker, entry->expression);
                checker->pure_context = enclosing_context;
                if (predicate.kind != BONE_TYPE_BOOL
                    && predicate.kind != BONE_TYPE_ERROR) {
                    bone_type_error(checker, "BONE-CONTRACT-001", entry->span,
                        "loop invariant must have type Bool");
                }
                invariant = entry->next;
            }
            if (statement->as.loop_statement.decreases != BONE_AST_NONE) {
                BoneExprId decreases = statement->as.loop_statement.decreases;
                const char *enclosing_context = checker->pure_context;
                checker->pure_context = "a loop measure";
                BoneType measure = bone_type_expression(checker, decreases);
                checker->pure_context = enclosing_context;
                if (measure.kind != BONE_TYPE_INT64 && measure.kind != BONE_TYPE_ERROR) {
                    bone_type_error(checker, "BONE-CONTRACT-001",
                        checker->syntax->expressions[decreases].span,
                        "loop decreases expression must have type Int64");
                }
            }
            if (pushed) {
                /* Proof-only control forms are diagnosed later and cannot create runtime edges. */
                checker->loops[checker->loop_count - 1] = (BoneTypeLoopFrame){0};
            }
            BoneType body = bone_type_statement(checker, statement->as.loop_statement.body);
            BoneTypeLoopFrame body_transfers = pushed
                ? checker->loops[checker->loop_count - 1]
                : (BoneTypeLoopFrame){0};
            if (pushed) --checker->loop_count;
            else --checker->loop_overflow;
            if (statement_id < checker->types->loop_fact_count) {
                bool body_reachable = condition.kind != BONE_TYPE_NEVER;
                checker->types->loop_facts[statement_id] = (BoneLoopFact){
                    .is_loop = true,
                    .reachable_backedge = statement_reachable
                        && (condition_transfers.saw_continue
                            || (body_reachable && (body.kind != BONE_TYPE_NEVER
                                    || body_transfers.saw_continue))),
                    .reachable_break = statement_reachable
                        && (condition_transfers.saw_break
                            || (body_reachable && body_transfers.saw_break)),
                    .owner = checker->current_definition,
                    .owner_member = checker->current_member,
                    .owner_trait_method = checker->current_trait_method,
                };
            }
            if (!terminated) {
                bool falls_through = (statement->kind == BONE_STATEMENT_WHILE
                        && condition.kind != BONE_TYPE_NEVER)
                    || condition_transfers.saw_break
                    || (condition.kind != BONE_TYPE_NEVER
                        && body_transfers.saw_break);
                result = falls_through
                    ? (BoneType){.kind = BONE_TYPE_UNIT}
                    : (BoneType){.kind = BONE_TYPE_NEVER};
                terminated = !falls_through;
            }
        } else if (statement->kind == BONE_STATEMENT_FOR) {
            /* A `for` loop always ends, and may run no iteration at all, so
               what follows it is reached whatever its body does. */
            BoneType loop = bone_type_expression(checker, statement->as.expression);
            if (!terminated) {
                result = loop.kind == BONE_TYPE_NEVER
                    ? loop : (BoneType){.kind = BONE_TYPE_UNIT};
                terminated = loop.kind == BONE_TYPE_NEVER;
            }
        } else if (statement->kind == BONE_STATEMENT_BREAK
            || statement->kind == BONE_STATEMENT_CONTINUE) {
            if (!terminated && checker->loop_overflow == 0) {
                BoneTypeLoopFrame *loop = &checker->loops[checker->loop_count - 1];
                if (statement->kind == BONE_STATEMENT_BREAK) {
                    loop->saw_break = true;
                } else {
                    loop->saw_continue = true;
                }
            }
            if (!terminated) {
                result = (BoneType){.kind = BONE_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == BONE_STATEMENT_PANIC) {
            BoneExprId message_id = statement->as.panic_statement.message;
            BoneType message = bone_type_expression(checker, message_id);
            if (message.kind != BONE_TYPE_TEXT && message.kind != BONE_TYPE_ERROR) {
                bone_type_error(checker, "BONE-TYPE-002",
                    checker->syntax->expressions[message_id].span,
                    "panic message must have type Text");
            }
            if (!terminated) {
                result = (BoneType){.kind = BONE_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == BONE_STATEMENT_FAIL) {
            bone_type_fail_statement(checker, statement);
            if (!terminated) {
                result = (BoneType){.kind = BONE_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == BONE_STATEMENT_UNREACHABLE) {
            if (!terminated) {
                result = (BoneType){.kind = BONE_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == BONE_STATEMENT_REQUIRE) {
            BoneExprId condition_id = statement->as.require_statement.condition;
            BoneExprId fallback_id = statement->as.require_statement.fallback_block;
            BoneType condition = bone_type_expression(checker, condition_id);
            BoneType fallback = bone_type_expression(checker, fallback_id);
            if (condition.kind != BONE_TYPE_BOOL && condition.kind != BONE_TYPE_ERROR) {
                bone_type_error(checker, "BONE-TYPE-003",
                    checker->syntax->expressions[condition_id].span,
                    "require condition must have type Bool");
            }
            if (fallback.kind != BONE_TYPE_NEVER && fallback.kind != BONE_TYPE_ERROR) {
                bone_type_error(checker, "BONE-TYPE-002",
                    checker->syntax->expressions[fallback_id].span,
                    "require fallback must have type never");
            }
            if (!terminated) result = (BoneType){.kind = BONE_TYPE_UNIT};
        } else if (statement->kind == BONE_STATEMENT_LET
            || statement->kind == BONE_STATEMENT_VAR) {
            BoneExprId initializer = statement->as.let_statement.value;
            BoneType declared = statement->as.let_statement.type_id == BONE_AST_NONE
                ? (BoneType){.kind = BONE_TYPE_UNKNOWN}
                : bone_type_from_id(checker, statement->as.let_statement.type_id);
            BoneType value = bone_type_expression_expected(checker, initializer, declared);
            if (declared.kind != BONE_TYPE_UNKNOWN
                && value.kind != BONE_TYPE_NEVER) {
                /* `let name: Type = value`: the binding has the declared type. */
                if (declared.kind != BONE_TYPE_ERROR
                    && !bone_type_assignable(checker, declared, value, initializer)) {
                    bone_type_error(checker, "BONE-TYPE-002", statement->span,
                        "initializer does not have the binding's declared type");
                }
                value = declared;
            }
            BonePatternId pattern = statement->as.let_statement.pattern;
            BoneLocalId local = pattern != BONE_AST_NONE ? BONE_AST_NONE
                : bone_type_find_local(checker, BONE_LOCAL_BINDING, statement_id);
            /* A destructuring `let` matches every value of its type, unless
               an `else` block leaves when the value does not match. */
            BoneExprId else_block = statement->as.let_statement.else_block;
            BonePatternCoverage coverage = pattern == BONE_AST_NONE ? BONE_COVERAGE_ALL
                : bone_type_pattern_coverage(checker, pattern, value);
            if (coverage == BONE_COVERAGE_PART && else_block == BONE_AST_NONE) {
                bone_type_error(checker, "BONE-MATCH-004",
                    checker->syntax->patterns[pattern].span,
                    "this pattern does not match every value of its type; "
                    "add 'else { … }' that leaves, or use 'match'");
            }
            if (else_block != BONE_AST_NONE) {
                BoneType leaves = bone_type_expression(checker, else_block);
                if (coverage == BONE_COVERAGE_ALL) {
                    bone_type_error(checker, "BONE-MATCH-001",
                        checker->syntax->expressions[else_block].span,
                        "this else block never runs: the pattern matches every value "
                        "of its type");
                } else if (leaves.kind != BONE_TYPE_NEVER && leaves.kind != BONE_TYPE_ERROR) {
                    bone_type_error(checker, "BONE-TYPE-002",
                        checker->syntax->expressions[else_block].span,
                        "the else block of a 'let' must leave: end it with 'return', "
                        "'fail', 'panic', 'break' or 'continue'");
                }
            }
            /* A generic function has no one type to be a value of. */
            if (value.kind == BONE_TYPE_FUNCTION
                && value.definition < checker->syntax->item_count
                && (bone_type_parameter_count(checker, value.definition) != 0
                    || checker->syntax->items[value.definition].first_effect_parameter
                        != BONE_AST_NONE)) {
                bone_type_error(checker, "BONE-TYPE-020",
                    checker->syntax->expressions[initializer].span,
                    "a generic function is not a value: call it, or wrap the call in "
                    "a function with concrete types");
                value = (BoneType){.kind = BONE_TYPE_ERROR};
            }
            /* A `var` initialized with a named function holds any function of
               that signature, so that another one can be assigned to it. */
            if (local != BONE_AST_NONE && (statement->kind == BONE_STATEMENT_VAR
                    || bone_type_local_needs_callback_signature(checker, local)))
                value = bone_type_closed_function_signature(checker, value);
            if (local != BONE_AST_NONE) {
                checker->types->locals[local] = value;
                checker->types->local_capability_origins[local]
                    = checker->types->expression_capability_origins[initializer];
                checker->types->local_operation_origins[local]
                    = checker->types->expression_operation_origins[initializer];
            }
            if (!terminated) {
                result = value.kind == BONE_TYPE_NEVER
                    ? value
                    : (BoneType){.kind = BONE_TYPE_UNIT};
                terminated = value.kind == BONE_TYPE_NEVER;
            }
        } else if (statement->kind == BONE_STATEMENT_ASSIGNMENT) {
            BoneExprId target_id = statement->as.assignment.target;
            BoneExprId value_id = statement->as.assignment.value;
            BoneResolution resolution = {.kind = BONE_RESOLUTION_ERROR};
            bool projected = false;
            BoneType target_type = bone_type_expression(checker, target_id);
            bool has_root = bone_type_assignment_root(checker, target_id,
                &resolution, &projected);
            const BoneHirLocal *root = has_root
                ? &checker->hir->locals[resolution.target] : NULL;
            bool mutable_binding = root != NULL
                && root->kind == BONE_LOCAL_BINDING && root->mutable
                && root->access == BONE_ACCESS_OWNED;
            bool exclusive_parameter = root != NULL
                && root->kind == BONE_LOCAL_PARAMETER
                && root->access == BONE_ACCESS_EXCLUSIVE;
            bool valid_target = root != NULL
                && root->owner == checker->current_definition
                && (mutable_binding || exclusive_parameter);
            if (!valid_target && root != NULL && root->kind == BONE_LOCAL_CAPTURE) {
                bone_type_error(checker, "BONE-TYPE-025", statement->span,
                    "a lambda cannot assign to a name it captures: it holds a copy");
            } else if (!valid_target) {
                bone_type_error(checker, "BONE-TYPE-025", statement->span,
                    "assignment target must be a mutable local or inout parameter place");
            }
            bool compound = statement->as.assignment.operator_kind != BONE_TOKEN_EQUAL;
            /* `p op= e` is `p = p op e`: arithmetic on Int64, and for `+=`
               whatever else `+` joins. */
            bool joined = statement->as.assignment.operator_kind == BONE_TOKEN_PLUS_EQUAL
                && bone_type_joinable(checker, target_type);
            BoneType expected = compound && !joined
                ? (BoneType){.kind = BONE_TYPE_INT64} : target_type;
            BoneType value = bone_type_expression_expected(checker, value_id, expected);
            bool assignable = valid_target
                && (!compound || joined || target_type.kind == BONE_TYPE_INT64)
                && (!compound || joined || value.kind == BONE_TYPE_INT64
                    || value.kind == BONE_TYPE_NEVER
                    || value.kind == BONE_TYPE_ERROR)
                && bone_type_assignable(checker, expected, value, value_id);
            if (valid_target && !assignable) {
                bone_type_error(checker, "BONE-TYPE-002", statement->span,
                    "assignment value is not assignable to the mutable local's fixed type");
            }
            if (assignable && !projected
                && value.kind != BONE_TYPE_NEVER
                && (bone_type_projected_assignment_has_authority(checker, target_type)
                    || bone_type_projected_assignment_has_authority(checker, value))
                && checker->types->expression_capability_origins[target_id]
                    == BONE_PROVENANCE_NONE
                && checker->types->expression_operation_origins[target_id]
                    == BONE_PROVENANCE_NONE
                && checker->types->expression_capability_origins[value_id]
                    == BONE_PROVENANCE_NONE
                && checker->types->expression_operation_origins[value_id]
                    == BONE_PROVENANCE_NONE) {
                bone_type_error(checker, "BONE-AUTHORITY-001", statement->span,
                    "an assignment cannot replace a capability whose sources are not known, "
                    "as one held in a record or enum");
            } else if (assignable && projected && value.kind != BONE_TYPE_NEVER
                && (bone_type_projected_assignment_has_authority(checker, target_type)
                    || bone_type_projected_assignment_has_authority(checker, value)
                    || checker->types->expression_capability_origins[target_id]
                        != BONE_PROVENANCE_NONE
                    || checker->types->expression_capability_origins[value_id]
                        != BONE_PROVENANCE_NONE)) {
                bone_type_error(checker, "BONE-AUTHORITY-001", statement->span,
                    "a field or tuple element that holds a capability or a bound operation "
                    "cannot be assigned");
            } else if (assignable && !projected && value.kind != BONE_TYPE_NEVER
                && (checker->types->expression_capability_origins[value_id]
                        != checker->types->local_capability_origins[resolution.target]
                    || checker->types->expression_operation_origins[value_id]
                        != checker->types->local_operation_origins[resolution.target])) {
                bone_type_error(checker, "BONE-AUTHORITY-001", statement->span,
                    "an assignment must give a place a value whose capabilities derive from "
                    "the same sources as before");
            }
            if (!terminated) {
                result = value.kind == BONE_TYPE_NEVER
                    ? value : (BoneType){.kind = BONE_TYPE_UNIT};
                terminated = value.kind == BONE_TYPE_NEVER;
            }
        } else {
            BoneType value = statement->kind == BONE_STATEMENT_RETURN
                ? bone_type_expression_expected(
                    checker, statement->as.expression, checker->expected_return
                )
                : statement->next != BONE_AST_NONE || dropped
                    ? bone_type_statement(checker, statement->as.expression)
                    : !terminated && checker->contextual_expected.kind != BONE_TYPE_UNKNOWN
                    ? bone_type_expression_expected(checker, statement->as.expression,
                        checker->contextual_expected)
                    : bone_type_expression(checker, statement->as.expression);
            if (statement->kind == BONE_STATEMENT_RETURN) {
                BoneParameterId expected_authority = BONE_AST_NONE;
                if (checker->current_member != BONE_AST_NONE) {
                    const BoneCapabilityMember *member
                        = &checker->syntax->capability_members[checker->current_member];
                    if (member->result_authority_from_self) {
                        expected_authority = checker->syntax->items[
                            member->owner_item
                        ].capability_source;
                    }
                } else {
                    expected_authority = checker->syntax->items[
                        checker->current_definition
                    ].result_authority_parameter;
                }
                if (expected_authority != BONE_AST_NONE
                    && !bone_type_provenance_is_singleton(
                        checker->types,
                        checker->types->expression_capability_origins[
                            statement->as.expression
                        ],
                        expected_authority
                    )) {
                    bone_type_error(
                        checker,
                        "BONE-AUTHORITY-001",
                        statement->span,
                        "returned capability does not derive from the declared authority source"
                    );
                }
                if (!bone_type_assignable(
                    checker,
                    checker->expected_return,
                    value,
                    statement->as.expression
                )) {
                    bone_type_error_mismatch(checker, statement->span, "return",
                        checker->expected_return, value);
                }
                if (!terminated) {
                    result = (BoneType){.kind = BONE_TYPE_NEVER};
                    terminated = true;
                }
            } else if (!terminated) {
                result = value;
                terminated = value.kind == BONE_TYPE_NEVER;
            }
        }
        if (unreachable_loop_transfer && checker->loop_count != 0) {
            checker->loops[checker->loop_count - 1] = saved_loop;
        }
        statement_id = statement->next;
    }
    if (dropped && result.kind != BONE_TYPE_NEVER && result.kind != BONE_TYPE_ERROR) {
        result = (BoneType){.kind = BONE_TYPE_UNIT};
    }
    return result;
}

typedef struct {
    size_t last;
    bool reported;
} BoneArgumentOrder;

/* Named arguments are written in declaration order, so the written order is
   the evaluation order. Reported once per call, at the first argument that
   names a parameter declared before an earlier argument's. */
static void bone_type_argument_order(
    BoneTypeChecker *checker,
    BoneArgumentOrder *order,
    const BoneArgument *argument,
    size_t matched
) {
    if (matched == SIZE_MAX) return;
    if (order->last != SIZE_MAX && matched < order->last) {
        if (!order->reported) {
            bone_type_error(checker, "BONE-TYPE-030", argument->name,
                "named arguments must be written in declaration order");
        }
        order->reported = true;
        return;
    }
    order->last = matched;
}

static BoneResolution bone_type_callee_resolution(
    BoneTypeChecker *checker,
    BoneExprId callee_id
) {
    const BoneExpr *callee = &checker->syntax->expressions[callee_id];
    while (callee->kind == BONE_EXPR_TYPE_APPLICATION) {
        callee_id = callee->as.type_application.base;
        callee = &checker->syntax->expressions[callee_id];
    }
    if (callee->kind == BONE_EXPR_PATH) {
        return bone_type_path_resolution(checker->hir, checker->types, callee_id);
    }
    return (BoneResolution){.kind = BONE_RESOLUTION_NOT_APPLICABLE};
}

static bool bone_type_record_call_instantiation(
    BoneTypeChecker *checker,
    BoneExprId expression,
    BoneDefId function,
    const BoneType *arguments,
    size_t count
) {
    BoneTypeTable *table = checker->types;
    size_t required = table->call_instantiation_argument_count + count;
    if (required > table->call_instantiation_argument_capacity) {
        size_t capacity = table->call_instantiation_argument_capacity == 0
            ? 16
            : table->call_instantiation_argument_capacity;
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return false;
            }
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*table->call_instantiation_arguments)) {
            checker->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(
            capacity - table->call_instantiation_argument_capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        BoneType *grown = realloc(
            table->call_instantiation_arguments,
            capacity * sizeof(*table->call_instantiation_arguments)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        table->call_instantiation_arguments = grown;
        table->call_instantiation_argument_capacity = capacity;
    }
    table->call_instantiations[expression] = (BoneCallInstantiation){
        .function = function,
        .argument_offset = table->call_instantiation_argument_count,
        .argument_count = count,
    };
    memcpy(
        table->call_instantiation_arguments + table->call_instantiation_argument_count,
        arguments,
        count * sizeof(*arguments)
    );
    table->call_instantiation_argument_count = required;
    return true;
}

static bool bone_type_marked(BoneSpan marker) {
    return marker.end > marker.start;
}

/* An argument is written `inout` exactly when its parameter is inout. The
   parameter is named, or for a function value numbered from 1 by position. */
static void bone_type_argument_marker(
    BoneTypeChecker *checker,
    const BoneArgument *argument,
    BoneAccessMode access,
    BoneSpan name,
    size_t position
) {
    bool marked = bone_type_marked(argument->inout_marker);
    if (marked == (access == BONE_ACCESS_EXCLUSIVE)) return;
    char parameter[160];
    if (name.end > name.start) {
        snprintf(parameter, sizeof(parameter), "parameter '%.*s'",
            (int)(name.end - name.start), checker->source->text + name.start);
    } else {
        snprintf(parameter, sizeof(parameter), "parameter %zu", position + 1);
    }
    if (marked) {
        bone_diagnostics_add(checker->diagnostics, "BONE-TYPE-039", BONE_SEVERITY_ERROR,
            argument->inout_marker,
            "%s is not inout, so its argument is not written 'inout'", parameter);
    } else {
        bone_diagnostics_add(checker->diagnostics, "BONE-TYPE-039", BONE_SEVERITY_ERROR,
            checker->syntax->expressions[argument->value].span,
            "the argument to inout %s must be written 'inout'", parameter);
    }
}

/* A constructor has no inout parameters. */
static void bone_type_unmarked_arguments(BoneTypeChecker *checker, BoneArgumentId argument) {
    size_t traversed = 0;
    while (argument != BONE_AST_NONE && argument < checker->syntax->argument_count
        && traversed++ < checker->syntax->argument_count) {
        const BoneArgument *actual = &checker->syntax->arguments[argument];
        if (bone_type_marked(actual->inout_marker)) {
            bone_type_error(checker, "BONE-TYPE-039", actual->inout_marker,
                "a constructor has no inout parameters, so no argument is written 'inout'");
        }
        argument = actual->next;
    }
}

static BoneType bone_type_method_call(
    BoneTypeChecker *checker,
    BoneExprId call_id,
    const BoneExpr *call,
    BoneTraitMethodId method_id
) {
    BoneExprId callee_id = call->as.call.callee;
    const BoneExpr *callee = &checker->syntax->expressions[callee_id];
    BoneType receiver = bone_type_expression(checker, callee->as.field.base);
    BoneDefId trait = BONE_AST_NONE;
    BoneDefId implementation = BONE_AST_NONE;
    (void)bone_type_resolve_method(
        checker, receiver, callee->as.field.name, &trait, &implementation
    );
    BoneTraitMethodId requirement_id = bone_type_find_trait_method(
        checker, trait, callee->as.field.name
    );
    const BoneTraitMethod *signature = &checker->syntax->trait_methods[requirement_id];
    BoneParameterId parameter = signature->first_parameter;
    BoneType self_type = bone_type_replace_self(
        checker, bone_type_from_id(checker, checker->syntax->parameters[parameter].type_id), receiver
    );
    if (!bone_type_equal(self_type, receiver)) {
        bone_type_error(checker, "BONE-TYPE-021", callee->span,
            "method receiver does not match the implementation target");
    }
    bool receiver_inout = checker->syntax->parameters[parameter].access == BONE_ACCESS_EXCLUSIVE;
    if (receiver_inout != bone_type_marked(call->as.call.receiver_marker)) {
        int length = (int)(callee->as.field.name.end - callee->as.field.name.start);
        const char *text = checker->source->text + callee->as.field.name.start;
        if (receiver_inout) {
            bone_diagnostics_add(checker->diagnostics, "BONE-TYPE-039", BONE_SEVERITY_ERROR,
                call->span, "the receiver of '%.*s' is inout: write 'inout' before the call",
                length, text);
        } else {
            bone_diagnostics_add(checker->diagnostics, "BONE-TYPE-039", BONE_SEVERITY_ERROR,
                call->as.call.receiver_marker,
                "the receiver of '%.*s' is not inout, so the call is not written 'inout'",
                length, text);
        }
    }
    parameter = checker->syntax->parameters[parameter].next;
    size_t parameter_count = 0;
    BoneParameterId parameter_id = parameter;
    while (parameter_id != BONE_AST_NONE) {
        ++parameter_count;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    BoneParameterId *parameter_ids = parameter_count == 0
        ? NULL : malloc(parameter_count * sizeof(*parameter_ids));
    bool *used = parameter_count == 0 ? NULL : calloc(parameter_count, sizeof(*used));
    if (parameter_count != 0 && (parameter_ids == NULL || used == NULL)) {
        free(parameter_ids);
        free(used);
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    parameter_id = parameter;
    for (size_t index = 0; index < parameter_count; ++index) {
        parameter_ids[index] = parameter_id;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    BoneArgumentId argument = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional_index = 0;
    bool seen_named = false;
    BoneArgumentOrder order = {SIZE_MAX, false};
    while (argument != BONE_AST_NONE) {
        ++argument_count;
        const BoneArgument *actual = &checker->syntax->arguments[argument];
        size_t matched = SIZE_MAX;
        if (actual->is_named) {
            seen_named = true;
            for (size_t index = 0; index < parameter_count; ++index) {
                if (bone_type_name_equal(
                    checker->source,
                    checker->syntax->parameters[parameter_ids[index]].name,
                    actual->name
                )) {
                    matched = index;
                    break;
                }
            }
            if (matched == SIZE_MAX) {
                bone_type_error(checker, "BONE-TYPE-012", actual->name,
                    "named argument does not match a parameter");
            }
            bone_type_argument_order(checker, &order, actual, matched);
        } else if (seen_named) {
            bone_type_error(checker, "BONE-TYPE-012",
                checker->syntax->expressions[actual->value].span,
                "positional arguments cannot follow named arguments");
        } else if (positional_index < parameter_count) {
            matched = positional_index++;
        }
        BoneType expected = {.kind = BONE_TYPE_UNKNOWN};
        if (matched != SIZE_MAX) {
            expected = bone_type_replace_self(
                checker,
                bone_type_from_id(checker,
                    checker->syntax->parameters[parameter_ids[matched]].type_id),
                receiver
            );
        }
        BoneType actual_type = bone_type_expression_expected(
            checker, actual->value, expected
        );
        if (matched != SIZE_MAX) {
            if (used[matched]) {
                bone_type_error(checker, "BONE-TYPE-012",
                    actual->is_named ? actual->name
                        : checker->syntax->expressions[actual->value].span,
                    "parameter is supplied more than once");
            } else {
                used[matched] = true;
                const BoneParameter *formal
                    = &checker->syntax->parameters[parameter_ids[matched]];
                bone_type_argument_marker(checker, actual, formal->access, formal->name, matched);
                if (!bone_type_assignable(checker, expected, actual_type, actual->value)) {
                    bone_type_error(checker, "BONE-TYPE-005",
                        checker->syntax->expressions[actual->value].span,
                        "method argument type does not match parameter type");
                }
            }
        }
        argument = actual->next;
    }
    bool missing = false;
    for (size_t index = 0; index < parameter_count; ++index) {
        missing = missing || !used[index];
    }
    if (missing || argument_count != parameter_count) {
        bone_type_error(checker, "BONE-TYPE-006", call->span,
            "method call has the wrong number of arguments");
    }
    free(parameter_ids);
    free(used);
    checker->types->method_resolutions[call_id] = (BoneMethodResolution){
        .kind = implementation == BONE_AST_NONE
            ? BONE_METHOD_RESOLUTION_REQUIREMENT
            : BONE_METHOD_RESOLUTION_IMPLEMENTATION,
        .call = call_id,
        .trait = trait,
        .requirement = requirement_id,
        .implementation = implementation,
        .method = method_id,
    };
    return bone_type_replace_self(checker,
        bone_type_from_id(checker, signature->return_type_id), receiver);
}

static BoneType bone_type_declared_constructor_call(
    BoneTypeChecker *checker,
    BoneExprId call_id,
    const BoneExpr *call,
    BoneType result,
    BoneDefId definition
) {
    const BoneTypeRepresentation *metadata = bone_type_representation(
        checker->types, definition
    );
    BoneArgumentId argument = call->as.call.first_argument;
    size_t count = 0;
    BoneType actual = {.kind = BONE_TYPE_ERROR};
    BoneExprId value = BONE_AST_NONE;
    bool positional = true;
    while (argument != BONE_AST_NONE) {
        ++count;
        const BoneArgument *entry = &checker->syntax->arguments[argument];
        value = entry->value;
        positional = positional && !entry->is_named;
        argument = entry->next;
    }
    if (count != 1 || !positional) {
        bone_type_error(
            checker,
            "BONE-TYPE-024",
            call->span,
            "type construction requires exactly one positional argument"
        );
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    BoneType representation = result.kind == BONE_TYPE_APPLICATION
        ? bone_type_member_template(checker, result, metadata->representation)
        : metadata->representation;
    actual = bone_type_expression_expected(checker, value, representation);
    if (!bone_type_assignable(checker, representation, actual, value)) {
        bone_type_error(
            checker,
            "BONE-TYPE-024",
            checker->syntax->expressions[value].span,
            "type constructor argument does not match its representation"
        );
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    checker->types->constructions[call_id] = (BoneTypeConstruction){
        .definition = definition,
        .representation = representation,
        .result = result,
    };
    return result;
}

/*
 * Whether another function of the standard prelude shares this one's name.
 * A call of such a name chooses among them by the type of its first
 * argument; nothing outside the prelude can be declared this way.
 */
static bool bone_type_overloaded(const BoneTypeChecker *checker, BoneDefId function) {
    const BoneSyntaxTree *syntax = checker->syntax;
    if (function >= syntax->item_count || syntax->prelude_item_count > syntax->item_count
        || function < syntax->item_count - syntax->prelude_item_count
        || syntax->items[function].kind != BONE_ITEM_FUNCTION) return false;
    for (size_t other = syntax->item_count - syntax->prelude_item_count;
        other < syntax->item_count; ++other) {
        if (other != function && syntax->items[other].kind == BONE_ITEM_FUNCTION
            && bone_type_name_equal(checker->source, syntax->items[other].name,
                syntax->items[function].name)) return true;
    }
    return false;
}

/* Whether a value of type `actual` can be the first argument of `function`:
   the two types are the same primitive or instances of the same type. */
static bool bone_type_overload_accepts(
    BoneTypeChecker *checker, BoneDefId function, BoneType actual
) {
    BoneParameterId parameter = checker->syntax->items[function].first_parameter;
    if (parameter >= checker->syntax->parameter_count) return false;
    BoneType declared = bone_type_from_id(
        checker, checker->syntax->parameters[parameter].type_id);
    BoneDefId declared_definition = bone_type_nominal_definition(checker, declared);
    if (declared_definition != BONE_AST_NONE) {
        return bone_type_nominal_definition(checker, actual) == declared_definition;
    }
    return declared.kind == actual.kind && bone_type_equal(declared, actual);
}

/*
 * The function a call of an overloaded prelude name means: the one whose
 * first parameter takes the call's first argument. BONE_AST_NONE, with a
 * diagnostic, when there is none.
 */
static BoneDefId bone_type_select_overload(
    BoneTypeChecker *checker, const BoneExpr *call, BoneDefId named
) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneSpan callee_span = syntax->expressions[call->as.call.callee].span;
    if (call->as.call.first_argument >= syntax->argument_count) {
        bone_type_error(checker, "BONE-TYPE-006", call->span,
            "function call has the wrong number of arguments");
        return BONE_AST_NONE;
    }
    BoneType actual = bone_type_expression(
        checker, syntax->arguments[call->as.call.first_argument].value);
    if (actual.kind == BONE_TYPE_ERROR || actual.kind == BONE_TYPE_UNKNOWN) {
        return BONE_AST_NONE;
    }
    for (size_t other = syntax->item_count - syntax->prelude_item_count;
        other < syntax->item_count; ++other) {
        if (syntax->items[other].kind == BONE_ITEM_FUNCTION
            && bone_type_name_equal(checker->source, syntax->items[other].name,
                syntax->items[named].name)
            && bone_type_overload_accepts(checker, other, actual)) return other;
    }
    bone_type_error_named(checker, "BONE-TYPE-034", callee_span,
        "no function of this name takes a first argument of type ", actual, "");
    return BONE_AST_NONE;
}

static BoneType bone_type_call(
    BoneTypeChecker *checker,
    BoneExprId call_id,
    const BoneExpr *call
) {
    BoneExprId callee_path = call->as.call.callee;
    while (callee_path < checker->syntax->expression_count
        && checker->syntax->expressions[callee_path].kind == BONE_EXPR_TYPE_APPLICATION) {
        callee_path = checker->syntax->expressions[callee_path].as.type_application.base;
    }
    BoneExprId enclosing_callee = checker->callee_path;
    checker->callee_path = callee_path;
    BoneType callee_type = bone_type_expression(checker, call->as.call.callee);
    checker->callee_path = enclosing_callee;
    if (callee_path < checker->hir->resolution_count
        && checker->syntax->expressions[callee_path].kind == BONE_EXPR_PATH
        && checker->hir->resolutions[callee_path].kind == BONE_RESOLUTION_DEFINITION
        && bone_type_overloaded(checker, checker->hir->resolutions[callee_path].target)) {
        BoneDefId selected = bone_type_select_overload(
            checker, call, checker->hir->resolutions[callee_path].target);
        if (selected == BONE_AST_NONE) {
            bone_type_arguments(checker, call->as.call.first_argument);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        checker->types->overloads[callee_path] = selected;
        callee_type = (BoneType){.kind = BONE_TYPE_FUNCTION, .definition = selected};
        checker->types->expressions[callee_path] = callee_type;
        if (callee_path != call->as.call.callee) {
            /* Explicit type arguments are those of the chosen function. */
            checker->checked_in[call->as.call.callee] = 0;
            callee_type = bone_type_expression(checker, call->as.call.callee);
        }
    }
    if (callee_type.kind == BONE_TYPE_TRAIT_METHOD) {
        return bone_type_method_call(checker, call_id, call, callee_type.definition);
    }
    if (bone_type_marked(call->as.call.receiver_marker)
        && callee_type.kind != BONE_TYPE_ERROR && callee_type.kind != BONE_TYPE_UNKNOWN) {
        bone_type_error(checker, "BONE-TYPE-039", call->as.call.receiver_marker,
            "only a trait method call has a receiver to write 'inout'");
    }
    BoneResolution resolution = bone_type_callee_resolution(checker, call->as.call.callee);
    BoneDefId declared_type = bone_type_nominal_definition(checker, callee_type);
    if (resolution.kind == BONE_RESOLUTION_DEFINITION
        && resolution.target == declared_type
        && declared_type < checker->syntax->item_count
        && checker->syntax->items[declared_type].kind == BONE_ITEM_TYPE) {
        bool generic = bone_type_parameter_count(checker, declared_type) != 0;
        bool explicit_arguments = checker->syntax->expressions[
            call->as.call.callee
        ].kind == BONE_EXPR_TYPE_APPLICATION;
        if (generic && !explicit_arguments) {
            /* BONE-TYPE-016 reports the missing type arguments, once, after
               the bodies. */
            bone_type_arguments(checker, call->as.call.first_argument);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        bone_type_unmarked_arguments(checker, call->as.call.first_argument);
        return bone_type_declared_constructor_call(
            checker, call_id, call, callee_type, declared_type
        );
    }
    BoneDefId target = BONE_AST_NONE;
    BoneCapabilityMemberId operation = BONE_AST_NONE;
    bool invalid_operation_origin = false;
    if (resolution.kind == BONE_RESOLUTION_DEFINITION
        && resolution.target < checker->syntax->item_count
        && checker->syntax->items[resolution.target].kind == BONE_ITEM_FUNCTION) {
        target = resolution.target;
    } else if (callee_type.kind == BONE_TYPE_FUNCTION
        && callee_type.definition < checker->syntax->item_count) {
        target = callee_type.definition;
    } else if (callee_type.kind == BONE_TYPE_CAPABILITY_OPERATION
        && callee_type.definition < checker->syntax->capability_member_count) {
        operation = callee_type.definition;
    }
    if (callee_type.kind == BONE_TYPE_VARIANT) {
        bone_type_unmarked_arguments(checker, call->as.call.first_argument);
        return bone_type_variant_call(checker, callee_type, call);
    }
    if (callee_type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *function
            = &checker->types->function_types[callee_type.definition];
        BoneArgumentId argument_id = call->as.call.first_argument;
        size_t argument_count = 0;
        while (argument_id != BONE_AST_NONE) {
            const BoneArgument *argument = &checker->syntax->arguments[argument_id];
            BoneType actual = argument_count < function->parameter_count
                ? bone_type_expression_expected(
                    checker, argument->value, function->parameters[argument_count]
                )
                : bone_type_expression(checker, argument->value);
            if (argument->is_named) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-012",
                    argument->name,
                    "calls through function values require positional arguments"
                );
            }
            if (argument_count < function->parameter_count) {
                bone_type_argument_marker(checker, argument,
                    function->accesses[argument_count], (BoneSpan){0}, argument_count);
            }
            if (argument_count < function->parameter_count
                && !bone_type_assignable(
                    checker,
                    function->parameters[argument_count],
                    actual,
                    argument->value
                )) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-005",
                    checker->syntax->expressions[argument->value].span,
                    "function argument type does not match parameter type"
                );
            }
            ++argument_count;
            argument_id = argument->next;
        }
        if (argument_count != function->parameter_count) {
            bone_type_error(
                checker,
                "BONE-TYPE-006",
                call->span,
                "function call has the wrong number of arguments"
            );
        }
        return function->result;
    }
    if (operation != BONE_AST_NONE) {
        const BoneExpr *callee = &checker->syntax->expressions[call->as.call.callee];
        bool known_authority = checker->types->expression_operation_origins[
            call->as.call.callee
        ] != BONE_PROVENANCE_NONE;
        if (!known_authority) {
            bone_type_error(
                checker,
                "BONE-TYPE-015",
                callee->span,
                "capability operation receiver has no known parameter authority"
            );
            invalid_operation_origin = true;
        }
    }
    if (target == BONE_AST_NONE && operation == BONE_AST_NONE) {
        bone_type_arguments(checker, call->as.call.first_argument);
        if (callee_type.kind != BONE_TYPE_UNKNOWN
            && callee_type.kind != BONE_TYPE_ERROR) {
            bone_type_error(
                checker,
                "BONE-TYPE-010",
                checker->syntax->expressions[call->as.call.callee].span,
                "expression is not callable"
            );
        }
        return (BoneType){.kind = BONE_TYPE_UNKNOWN};
    }

    BoneParameterId first_parameter;
    BoneType result;
    size_t generic_count = target == BONE_AST_NONE
        ? 0
        : bone_type_parameter_count(checker, target);
    BoneType *generic_arguments = generic_count == 0
        ? NULL
        : calloc(generic_count, sizeof(*generic_arguments));
    if (generic_count != 0 && generic_arguments == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    bool explicit_arguments = checker->syntax->expressions[
        call->as.call.callee
    ].kind == BONE_EXPR_TYPE_APPLICATION;
    if (explicit_arguments && generic_count != 0) {
        BoneTypeArgumentId type_argument = checker->syntax->expressions[
            call->as.call.callee
        ].as.type_application.first_argument;
        for (size_t index = 0; index < generic_count; ++index) {
            if (type_argument == BONE_AST_NONE) break;
            generic_arguments[index] = bone_type_from_id(
                checker,
                checker->syntax->type_arguments[type_argument].type
            );
            type_argument = checker->syntax->type_arguments[type_argument].next;
        }
    }
    if (operation != BONE_AST_NONE) {
        const BoneCapabilityMember *member = &checker->syntax->capability_members[operation];
        first_parameter = member->first_parameter;
        result = bone_type_from_id(checker, member->return_type_id);
    } else {
        first_parameter = checker->syntax->items[target].first_parameter;
        result = checker->types->definitions[target];
    }
    size_t parameter_count = 0;
    BoneParameterId parameter_id = first_parameter;
    while (parameter_id != BONE_AST_NONE) {
        ++parameter_count;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    BoneParameterId *parameter_ids = NULL;
    bool *used = NULL;
    BoneType *actual_types = NULL;
    BoneExprId *actual_expressions = NULL;
    if (parameter_count != 0) {
        if (parameter_count > SIZE_MAX / sizeof(*parameter_ids)) {
            checker->allocation_failed = true;
            free(generic_arguments);
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        parameter_ids = malloc(parameter_count * sizeof(*parameter_ids));
        used = calloc(parameter_count, sizeof(*used));
        actual_types = calloc(parameter_count, sizeof(*actual_types));
        actual_expressions = malloc(parameter_count * sizeof(*actual_expressions));
        if (parameter_ids == NULL || used == NULL || actual_types == NULL
            || actual_expressions == NULL) {
            free(parameter_ids);
            free(used);
            free(actual_types);
            free(actual_expressions);
            free(generic_arguments);
            checker->allocation_failed = true;
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    parameter_id = first_parameter;
    for (size_t index = 0; index < parameter_count; ++index) {
        parameter_ids[index] = parameter_id;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }

    BoneArgumentId argument_id = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional_index = 0;
    bool seen_named = false;
    BoneArgumentOrder order = {SIZE_MAX, false};
    while (argument_id != BONE_AST_NONE) {
        ++argument_count;
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        if (argument->is_named) {
            seen_named = true;
            for (size_t index = 0; index < parameter_count; ++index) {
                const BoneParameter *parameter = &checker->syntax->parameters[parameter_ids[index]];
                if (bone_type_name_equal(checker->source, parameter->name, argument->name)) {
                    matched = index;
                    break;
                }
            }
            if (matched == SIZE_MAX) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-012",
                    argument->name,
                    "named argument does not match a parameter"
                );
            }
            bone_type_argument_order(checker, &order, argument, matched);
        } else if (seen_named) {
            bone_type_error(
                checker,
                "BONE-TYPE-012",
                checker->syntax->expressions[argument->value].span,
                "positional arguments cannot follow named arguments"
            );
        } else if (positional_index < parameter_count) {
            matched = positional_index++;
        }

        BoneType contextual = {.kind = BONE_TYPE_UNKNOWN};
        if (matched != SIZE_MAX) {
            contextual = bone_type_from_id(
                checker, checker->syntax->parameters[parameter_ids[matched]].type_id
            );
            bool known_arguments = generic_count != 0;
            for (size_t index = 0; index < generic_count; ++index) {
                known_arguments = known_arguments
                    && generic_arguments[index].kind != BONE_TYPE_UNKNOWN
                    && generic_arguments[index].kind != BONE_TYPE_ERROR;
            }
            if (generic_count != 0 && (explicit_arguments || known_arguments)) {
                contextual = bone_type_substitute(checker, contextual, target,
                    generic_arguments, generic_count);
            }
        }
        BoneType actual = bone_type_expression_expected(
            checker, argument->value, contextual
        );

        if (matched != SIZE_MAX) {
            if (used[matched]) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-012",
                    argument->is_named
                        ? argument->name
                        : checker->syntax->expressions[argument->value].span,
                    "parameter is supplied more than once"
                );
            }
            used[matched] = true;
            const BoneParameter *parameter = &checker->syntax->parameters[parameter_ids[matched]];
            bone_type_argument_marker(checker, argument, parameter->access, parameter->name, matched);
            actual_types[matched] = actual;
            actual_expressions[matched] = argument->value;
            if (generic_count != 0 && !explicit_arguments) {
                bool conflict = false;
                bone_type_infer_argument(
                    checker,
                    bone_type_from_id(checker, parameter->type_id),
                    actual,
                    target,
                    generic_arguments,
                    generic_count,
                    &conflict
                );
                if (conflict) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-017",
                        checker->syntax->expressions[argument->value].span,
                        "generic argument inference produced conflicting exact types"
                    );
                }
            }
        }
        argument_id = argument->next;
    }

    bool missing = false;
    for (size_t index = 0; index < parameter_count; ++index) {
        missing = missing || !used[index];
    }
    if (missing || argument_count != parameter_count) {
        bone_type_error(
            checker,
            "BONE-TYPE-006",
            call->span,
            "function call has the wrong number of arguments"
        );
    }
    bool complete = true;
    for (size_t index = 0; index < generic_count; ++index) {
        if (generic_arguments[index].kind == BONE_TYPE_UNKNOWN
            || generic_arguments[index].kind == BONE_TYPE_ERROR
            || generic_arguments[index].kind == BONE_TYPE_NEVER) complete = false;
    }
    if (generic_count != 0 && !complete) {
        bone_type_error(
            checker,
            "BONE-TYPE-018",
            call->span,
            "generic call has an uninferred type argument"
        );
    }
    if (complete) {
        BoneTypeParameterId bounded = target == BONE_AST_NONE
            ? BONE_AST_NONE : checker->syntax->items[target].first_type_parameter;
        for (size_t index = 0; index < generic_count; ++index) {
            if (bounded == BONE_AST_NONE) break;
            BoneResolution bound = checker->hir->bound_resolutions[bounded];
            if (bound.kind == BONE_RESOLUTION_DEFINITION
                && !bone_type_has_implementation(
                    checker, bound.target, generic_arguments[index]
                )) {
                bone_type_error(checker, "BONE-TYPE-022", call->span,
                    "type argument does not satisfy its trait bound");
            }
            bounded = checker->syntax->type_parameters[bounded].next;
        }
        for (size_t index = 0; index < parameter_count; ++index) {
            if (!used[index]) continue;
            const BoneParameter *parameter = &checker->syntax->parameters[parameter_ids[index]];
            BoneType expected = bone_type_from_id(checker, parameter->type_id);
            if (generic_count != 0) {
                expected = bone_type_substitute(
                    checker,
                    expected,
                    target,
                    generic_arguments,
                    generic_count
                );
            }
            if (!bone_type_assignable(
                checker,
                expected,
                actual_types[index],
                actual_expressions[index]
            )) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-005",
                    checker->syntax->expressions[actual_expressions[index]].span,
                    "function argument type does not match parameter type"
                );
            }
        }
        if (generic_count != 0) {
            result = bone_type_substitute(
                checker,
                result,
                target,
                generic_arguments,
                generic_count
            );
            if (!explicit_arguments && !bone_type_arguments_are_data(
                    checker, generic_arguments, generic_count, call->span)) {
                result = (BoneType){.kind = BONE_TYPE_ERROR};
            }
            bone_type_record_call_instantiation(
                checker,
                call_id,
                target,
                generic_arguments,
                generic_count
            );
        }
    }
    free(parameter_ids);
    free(used);
    free(actual_types);
    free(actual_expressions);
    free(generic_arguments);
    return invalid_operation_origin ? (BoneType){.kind = BONE_TYPE_ERROR} : result;
}

static BoneFieldId bone_type_find_field(
    BoneTypeChecker *checker,
    BoneDefId definition,
    BoneSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != BONE_ITEM_RECORD) {
        return BONE_AST_NONE;
    }
    BoneFieldId field_id = checker->syntax->items[definition].first_field;
    while (field_id != BONE_AST_NONE) {
        const BoneField *field = &checker->syntax->fields[field_id];
        if (bone_type_name_equal(checker->source, field->name, name)) {
            return field_id;
        }
        field_id = field->next;
    }
    return BONE_AST_NONE;
}

static BoneVariantId bone_type_find_variant(
    BoneTypeChecker *checker,
    BoneDefId definition,
    BoneSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != BONE_ITEM_ENUM) {
        return BONE_AST_NONE;
    }
    BoneVariantId variant_id = checker->syntax->items[definition].first_variant;
    while (variant_id != BONE_AST_NONE) {
        const BoneVariant *variant = &checker->syntax->variants[variant_id];
        if (bone_type_name_equal(checker->source, variant->name, name)) return variant_id;
        variant_id = variant->next;
    }
    return BONE_AST_NONE;
}

static BoneCapabilityMemberId bone_type_find_capability_member(
    BoneTypeChecker *checker,
    BoneDefId definition,
    BoneSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != BONE_ITEM_CAPABILITY) {
        return BONE_AST_NONE;
    }
    BoneCapabilityMemberId member_id = checker->syntax->items[definition].first_member;
    while (member_id != BONE_AST_NONE) {
        const BoneCapabilityMember *member = &checker->syntax->capability_members[member_id];
        if (bone_type_name_equal(checker->source, member->name, name)) return member_id;
        member_id = member->next;
    }
    return BONE_AST_NONE;
}

static BoneDefId bone_type_variant_owner(BoneTypeChecker *checker, BoneVariantId variant_id) {
    if (variant_id >= checker->syntax->variant_count) return BONE_AST_NONE;
    return checker->syntax->variants[variant_id].owner_item;
}

/*
 * Inference of the type arguments omitted from a record literal or an enum
 * constructor of a generic type. Each type parameter is taken from the
 * expected type when that is an instantiation of the same type; a parameter
 * still unknown is fixed by the first field or payload argument whose declared
 * type mentions it, matched against that argument's type.
 */
typedef struct {
    BoneDefId definition;
    /* One entry per type parameter; BONE_TYPE_UNKNOWN until fixed. NULL when
       the type arguments were written or the type is not generic. */
    BoneType *arguments;
    size_t count;
    /* An argument was itself in error, so an unknown is not reported again. */
    bool erroneous;
} BoneTypeArgumentInference;

static bool bone_type_inference_begin(
    BoneTypeChecker *checker,
    BoneType owner,
    BoneTypeArgumentInference *inference
) {
    *inference = (BoneTypeArgumentInference){.definition = BONE_AST_NONE};
    if (owner.kind != BONE_TYPE_NOMINAL
        || owner.definition >= checker->syntax->item_count) return true;
    size_t count = bone_type_parameter_count(checker, owner.definition);
    if (count == 0) return true;
    BoneType *arguments = calloc(count, sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    const BoneTypeApplication *expected = bone_type_application(
        checker->types, checker->contextual_expected);
    const BoneType *expected_arguments = NULL;
    size_t expected_count = 0;
    if (expected != NULL && expected->constructor == BONE_TYPE_CONSTRUCTOR_USER
        && expected->definition == owner.definition
        && bone_type_application_arguments(checker->types,
            checker->contextual_expected, &expected_arguments, &expected_count)
        && expected_count == count) {
        for (size_t index = 0; index < count; ++index) {
            if (bone_type_context_available(checker, expected_arguments[index], 0)) {
                arguments[index] = expected_arguments[index];
            }
        }
    }
    *inference = (BoneTypeArgumentInference){owner.definition, arguments, count, false};
    return true;
}

/* Whether every type parameter of the inferred type that `type` mentions is fixed. */
static bool bone_type_inference_determines(
    const BoneTypeChecker *checker,
    const BoneTypeArgumentInference *inference,
    BoneType type,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == BONE_TYPE_PARAMETER) {
        BoneTypeParameterId parameter
            = checker->syntax->items[inference->definition].first_type_parameter;
        for (size_t index = 0;
            index < inference->count && parameter != BONE_AST_NONE; ++index) {
            if (parameter == type.definition) {
                return inference->arguments[index].kind != BONE_TYPE_UNKNOWN;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (type.kind == BONE_TYPE_APPLICATION) {
        const BoneType *arguments = NULL;
        size_t count = 0;
        if (!bone_type_application_arguments(
                checker->types, type, &arguments, &count)) return false;
        for (size_t index = 0; index < count; ++index) {
            if (!bone_type_inference_determines(
                    checker, inference, arguments[index], depth + 1)) return false;
        }
        return true;
    }
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) return false;
        const BoneFunctionType *function
            = &checker->types->function_types[type.definition];
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (!bone_type_inference_determines(
                    checker, inference, function->parameters[index], depth + 1)) {
                return false;
            }
        }
        return bone_type_inference_determines(
            checker, inference, function->result, depth + 1);
    }
    return true;
}

/* The type expected of a field or payload argument whose declared type is
   `declared`, as far as inference has got. */
static BoneType bone_type_inference_expected(
    BoneTypeChecker *checker,
    const BoneTypeArgumentInference *inference,
    BoneType declared
) {
    if (!bone_type_inference_determines(checker, inference, declared, 0)) {
        return (BoneType){.kind = BONE_TYPE_UNKNOWN};
    }
    return bone_type_substitute(checker, declared, inference->definition,
        inference->arguments, inference->count);
}

static void bone_type_inference_observe(
    BoneTypeChecker *checker,
    BoneTypeArgumentInference *inference,
    BoneType declared,
    BoneType actual
) {
    if (actual.kind == BONE_TYPE_ERROR) inference->erroneous = true;
    /* A conflict surfaces as a type mismatch once the arguments are fixed. */
    bool conflict = false;
    bone_type_infer_argument(checker, declared, actual, inference->definition,
        inference->arguments, inference->count, &conflict);
}

/* Ends inference: the instantiated type, or BONE_TYPE_ERROR after reporting at
   `span` that an argument could not be inferred. Releases the inference. */
static BoneType bone_type_inference_finish(
    BoneTypeChecker *checker,
    BoneTypeArgumentInference *inference,
    BoneSpan span
) {
    BoneType *arguments = inference->arguments;
    inference->arguments = NULL;
    bool erroneous = inference->erroneous;
    bool unknown = false;
    for (size_t index = 0; index < inference->count; ++index) {
        erroneous = erroneous || arguments[index].kind == BONE_TYPE_ERROR;
        unknown = unknown || arguments[index].kind == BONE_TYPE_UNKNOWN;
    }
    if (erroneous || unknown) {
        free(arguments);
        if (!erroneous) {
            bone_type_error(checker, "BONE-TYPE-016", span,
                "cannot infer the type arguments of this generic type; write them "
                "explicitly or use the value where its type is expected");
        }
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (!bone_type_arguments_are_data(checker, arguments, inference->count, span)) {
        free(arguments);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    BoneType result = bone_type_intern_application(checker,
        BONE_TYPE_CONSTRUCTOR_USER, inference->definition, arguments, inference->count);
    return result;
}

static BoneType bone_type_variant_call(
    BoneTypeChecker *checker,
    BoneType constructor_type,
    const BoneExpr *call
) {
    const BoneVariantConstructor *constructor = bone_type_variant_constructor(
        checker->types,
        constructor_type
    );
    BoneVariantId variant_id = constructor->variant;
    BoneType owner_type = constructor->owner;
    BoneDefId owner = bone_type_variant_owner(checker, variant_id);
    if (owner == BONE_AST_NONE) return (BoneType){.kind = BONE_TYPE_ERROR};
    const BoneVariant *variant = &checker->syntax->variants[variant_id];
    size_t field_count = 0;
    BoneFieldId field_id = variant->first_field;
    while (field_id != BONE_AST_NONE) {
        ++field_count;
        field_id = checker->syntax->fields[field_id].next;
    }
    if (field_count > SIZE_MAX / sizeof(BoneFieldId)) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    BoneFieldId *field_ids = field_count == 0
        ? NULL
        : malloc(field_count * sizeof(*field_ids));
    bool *used = field_count == 0 ? NULL : calloc(field_count, sizeof(*used));
    if (field_count != 0 && (field_ids == NULL || used == NULL)) {
        free(field_ids);
        free(used);
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    field_id = variant->first_field;
    for (size_t index = 0; index < field_count; ++index) {
        field_ids[index] = field_id;
        field_id = checker->syntax->fields[field_id].next;
    }
    BoneTypeArgumentInference inference;
    if (!bone_type_inference_begin(checker, owner_type, &inference)) {
        free(field_ids);
        free(used);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }

    BoneArgumentId argument_id = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional = 0;
    bool seen_named = false;
    BoneArgumentOrder order = {SIZE_MAX, false};
    while (argument_id != BONE_AST_NONE) {
        ++argument_count;
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        if (argument->is_named) {
            seen_named = true;
            for (size_t index = 0; index < field_count; ++index) {
                if (bone_type_name_equal(
                    checker->source,
                    checker->syntax->fields[field_ids[index]].name,
                    argument->name
                )) {
                    matched = index;
                    break;
                }
            }
            bone_type_argument_order(checker, &order, argument, matched);
        } else if (seen_named) {
            bone_type_error(
                checker,
                "BONE-TYPE-014",
                checker->syntax->expressions[argument->value].span,
                "positional payload arguments cannot follow named arguments"
            );
        } else if (positional < field_count) {
            matched = positional++;
        }
        if (matched == SIZE_MAX) {
            bone_type_expression(checker, argument->value);
            bone_type_error(
                checker,
                "BONE-TYPE-014",
                argument->is_named
                    ? argument->name
                    : checker->syntax->expressions[argument->value].span,
                "variant has an unknown payload argument"
            );
        } else if (used[matched]) {
            bone_type_expression(checker, argument->value);
            bone_type_error(
                checker,
                "BONE-TYPE-014",
                argument->is_named
                    ? argument->name
                    : checker->syntax->expressions[argument->value].span,
                "variant payload field is given more than once"
            );
        } else {
            used[matched] = true;
            checker->types->argument_field_resolutions[argument_id] = field_ids[matched];
            BoneType declared = bone_type_from_id(
                checker,
                checker->syntax->fields[field_ids[matched]].type
            );
            BoneType expected = inference.arguments != NULL
                ? bone_type_inference_expected(checker, &inference, declared)
                : bone_type_member_template(checker, owner_type, declared);
            BoneType actual = bone_type_expression_expected(
                checker, argument->value, expected
            );
            if (inference.arguments != NULL) {
                bone_type_inference_observe(checker, &inference, declared, actual);
            } else if (!bone_type_assignable(checker, expected, actual, argument->value)) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-014",
                    checker->syntax->expressions[argument->value].span,
                    "variant payload has the wrong type"
                );
            }
        }
        argument_id = argument->next;
    }
    if (inference.arguments != NULL) {
        owner_type = bone_type_inference_finish(checker, &inference,
            checker->syntax->expressions[call->as.call.callee].span);
        argument_id = owner_type.kind == BONE_TYPE_ERROR
            ? BONE_AST_NONE : call->as.call.first_argument;
        while (argument_id != BONE_AST_NONE) {
            const BoneArgument *argument = &checker->syntax->arguments[argument_id];
            BoneFieldId field = checker->types->argument_field_resolutions[argument_id];
            if (field != BONE_AST_NONE) {
                BoneType expected = bone_type_member_template(checker, owner_type,
                    bone_type_from_id(checker, checker->syntax->fields[field].type));
                if (!bone_type_assignable(checker, expected,
                        checker->types->expressions[argument->value], argument->value)) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-014",
                        checker->syntax->expressions[argument->value].span,
                        "variant payload has the wrong type"
                    );
                }
            }
            argument_id = argument->next;
        }
        /* The head and the constructor now denote the instantiated type. */
        const BoneExpr *callee = &checker->syntax->expressions[call->as.call.callee];
        if (callee->kind == BONE_EXPR_FIELD
            && callee->as.field.base < checker->syntax->expression_count) {
            checker->types->expressions[callee->as.field.base] = owner_type;
        }
        checker->types->expressions[call->as.call.callee]
            = owner_type.kind == BONE_TYPE_ERROR ? owner_type
            : bone_type_intern_variant_constructor(checker, variant_id, owner_type);
    }
    bool missing = false;
    for (size_t index = 0; index < field_count; ++index) missing = missing || !used[index];
    if (missing || argument_count != field_count) {
        bone_type_error(
            checker,
            "BONE-TYPE-014",
            call->span,
            "variant has the wrong number of payload arguments"
        );
    }
    free(field_ids);
    free(used);
    return owner_type.kind == BONE_TYPE_UNKNOWN
        ? (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = owner}
        : owner_type;
}

static BoneType bone_type_record(BoneTypeChecker *checker, const BoneExpr *record) {
    BoneExprId type_expression = record->as.record.type;
    BoneResolution resolution = checker->hir->resolutions[type_expression];
    BoneType record_type = bone_type_expression(checker, type_expression);
    BoneDefId record_definition = bone_type_nominal_definition(checker, record_type);
    if (resolution.kind == BONE_RESOLUTION_DEFINITION
        && resolution.target < checker->types->definition_count
        && checker->syntax->items[resolution.target].kind == BONE_ITEM_CAPABILITY) {
        const BoneSyntaxItem *wrapper = &checker->syntax->items[resolution.target];
        BoneArgumentId field_id = record->as.record.first_field;
        if (wrapper->capability_source == BONE_AST_NONE) {
            /* A capability built on no source holds no authority: its
               operations are ordinary code, so it is constructed with no
               fields. An interface has no operations to run. */
            bool interface = bone_type_capability_is_interface(checker, resolution.target);
            if (!interface && field_id == BONE_AST_NONE) {
                return (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = resolution.target};
            }
            bone_type_arguments(checker, field_id);
            bone_type_error(
                checker,
                "BONE-TYPE-015",
                record->span,
                interface
                    ? "an interface cannot be constructed; construct a capability that "
                      "implements it"
                    : "a capability without a source is constructed with no fields"
            );
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
        const BoneParameter *source
            = &checker->syntax->parameters[wrapper->capability_source];
        size_t field_count = 0;
        bool valid = true;
        while (field_id != BONE_AST_NONE) {
            const BoneArgument *field = &checker->syntax->arguments[field_id];
            BoneType actual = bone_type_expression(checker, field->value);
            ++field_count;
            if (!field->is_named
                || !bone_type_name_equal(checker->source, field->name, source->name)) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-015",
                    field->is_named ? field->name : record->span,
                    "derived capability construction only accepts its private source"
                );
                valid = false;
            } else {
                BoneType expected = bone_type_from_id(checker, source->type_id);
                if (!bone_type_assignable(checker, expected, actual, field->value)) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-015",
                        checker->syntax->expressions[field->value].span,
                        "derived capability source has the wrong capability type"
                    );
                    valid = false;
                }
                if (checker->types->expression_capability_origins[field->value]
                    == BONE_PROVENANCE_NONE) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-015",
                        checker->syntax->expressions[field->value].span,
                        "derived capability source has no known root authority"
                    );
                    valid = false;
                }
            }
            field_id = field->next;
        }
        if (field_count != 1) {
            bone_type_error(
                checker,
                "BONE-TYPE-015",
                record->span,
                "derived capability construction requires exactly one source"
            );
            valid = false;
        }
        return valid
            ? (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = resolution.target}
            : (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (bone_type_is_intrinsic(checker, record_definition)) {
        bone_type_arguments(checker, record->as.record.first_field);
        bone_type_error(checker, "BONE-TYPE-038", record->span,
            "this type has no fields to give: a list is written '[a, b]' and a map "
            "'[key: value]'");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (record_definition >= checker->types->definition_count
        || checker->syntax->items[record_definition].kind != BONE_ITEM_RECORD) {
        bone_type_arguments(checker, record->as.record.first_field);
        bone_type_error(
            checker,
            "BONE-TYPE-011",
            record->span,
            "record construction requires a record type"
        );
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }

    size_t field_count = 0;
    BoneFieldId field_id = checker->syntax->items[record_definition].first_field;
    while (field_id != BONE_AST_NONE) {
        ++field_count;
        field_id = checker->syntax->fields[field_id].next;
    }
    if (field_count > SIZE_MAX / sizeof(BoneFieldId)) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    bool *used = field_count == 0 ? NULL : calloc(field_count, sizeof(*used));
    BoneFieldId *field_ids = field_count == 0
        ? NULL
        : malloc(field_count * sizeof(*field_ids));
    if (field_count != 0 && (used == NULL || field_ids == NULL)) {
        free(used);
        free(field_ids);
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    field_id = checker->syntax->items[record_definition].first_field;
    for (size_t index = 0; index < field_count; ++index) {
        field_ids[index] = field_id;
        field_id = checker->syntax->fields[field_id].next;
    }
    BoneTypeArgumentInference inference;
    if (!bone_type_inference_begin(checker, record_type, &inference)) {
        free(used);
        free(field_ids);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }

    BoneArgumentId argument_id = record->as.record.first_field;
    while (argument_id != BONE_AST_NONE) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        for (size_t index = 0; index < field_count; ++index) {
            if (bone_type_name_equal(
                checker->source,
                checker->syntax->fields[field_ids[index]].name,
                argument->name
            )) {
                matched = index;
                break;
            }
        }
        if (matched == SIZE_MAX) {
            bone_type_error(
                checker,
                "BONE-TYPE-013",
                argument->name,
                "record literal contains an unknown field"
            );
        } else if (used[matched]) {
            bone_type_expression(checker, argument->value);
            bone_type_error(
                checker,
                "BONE-TYPE-013",
                argument->name,
                "record literal supplies a field more than once"
            );
        } else {
            used[matched] = true;
            checker->types->argument_field_resolutions[argument_id] = field_ids[matched];
            BoneType declared = bone_type_from_id(
                checker,
                checker->syntax->fields[field_ids[matched]].type
            );
            BoneType expected = inference.arguments != NULL
                ? bone_type_inference_expected(checker, &inference, declared)
                : bone_type_member_template(checker, record_type, declared);
            BoneType actual = bone_type_expression_expected(
                checker, argument->value, expected
            );
            if (inference.arguments != NULL) {
                bone_type_inference_observe(checker, &inference, declared, actual);
            } else if (!bone_type_assignable(checker, expected, actual, argument->value)) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-013",
                    checker->syntax->expressions[argument->value].span,
                    "record field value has the wrong type"
                );
            }
        }
        if (matched == SIZE_MAX || (matched != SIZE_MAX && used[matched]
                && checker->types->argument_field_resolutions[argument_id] == BONE_AST_NONE)) {
            bone_type_expression(checker, argument->value);
        }
        argument_id = argument->next;
    }
    if (inference.arguments != NULL) {
        record_type = bone_type_inference_finish(checker, &inference,
            checker->syntax->expressions[type_expression].span);
        argument_id = record_type.kind == BONE_TYPE_ERROR
            ? BONE_AST_NONE : record->as.record.first_field;
        while (argument_id != BONE_AST_NONE) {
            const BoneArgument *argument = &checker->syntax->arguments[argument_id];
            BoneFieldId field = checker->types->argument_field_resolutions[argument_id];
            if (field != BONE_AST_NONE) {
                BoneType expected = bone_type_member_template(checker, record_type,
                    bone_type_from_id(checker, checker->syntax->fields[field].type));
                if (!bone_type_assignable(checker, expected,
                        checker->types->expressions[argument->value], argument->value)) {
                    bone_type_error(
                        checker,
                        "BONE-TYPE-013",
                        checker->syntax->expressions[argument->value].span,
                        "record field value has the wrong type"
                    );
                }
            }
            argument_id = argument->next;
        }
        checker->types->expressions[type_expression] = record_type;
    }
    for (size_t index = 0; index < field_count; ++index) {
        if (!used[index]) {
            bone_type_error(
                checker,
                "BONE-TYPE-013",
                record->span,
                "record literal is missing a required field"
            );
            break;
        }
    }
    free(used);
    free(field_ids);
    return record_type;
}

/* `base with { field = value, ... }` has the type of `base`, which must be a
   record of data, or a distinct or refined type whose representation is one;
   each named field must be one of the record's fields, named once, and
   receive a value of that field's type. */
static BoneType bone_type_record_update(BoneTypeChecker *checker, const BoneExpr *update) {
    BoneType base_type = bone_type_expression(checker, update->as.record_update.base);
    if (base_type.kind == BONE_TYPE_ERROR) {
        bone_type_arguments(checker, update->as.record_update.first_field);
        return base_type;
    }
    BoneType record_type = base_type;
    BoneDefId definition = bone_type_nominal_definition(checker, base_type);
    if (definition < checker->types->definition_count
        && checker->syntax->items[definition].kind == BONE_ITEM_TYPE
        && !bone_type_is_intrinsic(checker, definition)) {
        const BoneTypeRepresentation *wrapped
            = bone_type_representation(checker->types, definition);
        record_type = wrapped == NULL ? (BoneType){.kind = BONE_TYPE_ERROR}
            : base_type.kind == BONE_TYPE_APPLICATION
            ? bone_type_member_template(checker, base_type, wrapped->representation)
            : wrapped->representation;
        definition = bone_type_nominal_definition(checker, record_type);
    }
    if (definition >= checker->types->definition_count
        || checker->syntax->items[definition].kind != BONE_ITEM_RECORD
        || bone_type_is_intrinsic(checker, definition)) {
        bone_type_arguments(checker, update->as.record_update.first_field);
        bone_type_error_named(checker, "BONE-TYPE-011",
            checker->syntax->expressions[update->as.record_update.base].span,
            "'with' updates a record, or a distinct or refined type over one, "
            "but this value has type ", base_type, "");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (!bone_type_is_data(checker, base_type)) {
        bone_type_arguments(checker, update->as.record_update.first_field);
        bone_type_error_named(checker, "BONE-TYPE-011",
            checker->syntax->expressions[update->as.record_update.base].span,
            "'with' updates a record of data, but ", base_type,
            " holds a capability or a function");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    bool valid = true;
    for (BoneArgumentId argument_id = update->as.record_update.first_field;
        argument_id != BONE_AST_NONE;
        argument_id = checker->syntax->arguments[argument_id].next) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        BoneFieldId field = BONE_AST_NONE;
        size_t fields = 0;
        for (BoneFieldId current = checker->syntax->items[definition].first_field;
            current != BONE_AST_NONE && current < checker->syntax->field_count
                && fields++ < checker->syntax->field_count;
            current = checker->syntax->fields[current].next) {
            if (bone_type_name_equal(checker->source,
                    checker->syntax->fields[current].name, argument->name)) {
                field = current;
                break;
            }
        }
        bool repeated = false;
        for (BoneArgumentId earlier = update->as.record_update.first_field;
            field != BONE_AST_NONE && earlier != argument_id;
            earlier = checker->syntax->arguments[earlier].next) {
            repeated = repeated
                || checker->types->argument_field_resolutions[earlier] == field;
        }
        if (field == BONE_AST_NONE || repeated) {
            bone_type_expression(checker, argument->value);
            bone_type_error(checker, "BONE-TYPE-013", argument->name,
                field == BONE_AST_NONE ? "record update names an unknown field"
                    : "record update names a field more than once");
            valid = false;
            continue;
        }
        checker->types->argument_field_resolutions[argument_id] = field;
        BoneType expected = bone_type_member_template(checker, record_type,
            bone_type_from_id(checker, checker->syntax->fields[field].type));
        BoneType actual = bone_type_expression_expected(checker, argument->value, expected);
        if (!bone_type_assignable(checker, expected, actual, argument->value)) {
            bone_type_error(checker, "BONE-TYPE-013",
                checker->syntax->expressions[argument->value].span,
                "record field value has the wrong type");
            valid = false;
        }
    }
    return valid ? base_type : (BoneType){.kind = BONE_TYPE_ERROR};
}

/* A pattern binding carries no authority provenance, so it may not hold a
   function or capability. A type parameter (or Self) stands for data. */
static bool bone_type_pattern_binding_safe(BoneTypeChecker *checker, BoneType type) {
    if (type.kind == BONE_TYPE_CAPABILITY_OPERATION) return false;
    /* A function value that is not a bound operation is data. */
    if (type.kind == BONE_TYPE_SELF || type.kind == BONE_TYPE_FUNCTION
        || type.kind == BONE_TYPE_FUNCTION_SIGNATURE) return true;
    BoneType expanded[256] = {0};
    return !bone_type_representation_has_capability(
        checker, type, 0, expanded, false, true
    );
}

static size_t bone_type_pattern_child_count(
    BoneTypeChecker *checker,
    BonePatternId pattern_id
) {
    size_t count = 0;
    BonePatternBindingId child = checker->syntax->patterns[pattern_id].first_binding;
    while (child != BONE_AST_NONE) {
        ++count;
        child = checker->syntax->pattern_bindings[child].next;
    }
    return count;
}

/*
 * The Int64 values a literal or range pattern matches, as the inclusive
 * interval [*low, *high]; false when it is neither or a bound does not parse.
 * A half-open range's high bound is excluded, so an empty range has
 * *low > *high.
 */
static bool bone_type_pattern_interval(
    const BoneTypeChecker *checker, BonePatternId pattern_id, int64_t *low, int64_t *high
) {
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_INTEGER) {
        if (!bone_integer_pattern_value(checker->source, pattern->span, low)) return false;
        *high = *low;
        return true;
    }
    if (pattern->kind != BONE_PATTERN_RANGE || pattern->first_binding == BONE_AST_NONE) {
        return false;
    }
    const BonePatternBinding *first = &checker->syntax->pattern_bindings[pattern->first_binding];
    if (first->next == BONE_AST_NONE) return false;
    const BonePatternBinding *second = &checker->syntax->pattern_bindings[first->next];
    int64_t end = 0;
    if (!bone_integer_pattern_value(checker->source,
            checker->syntax->patterns[first->pattern].span, low)
        || !bone_integer_pattern_value(checker->source,
            checker->syntax->patterns[second->pattern].span, &end)) return false;
    if (pattern->bool_value) {
        *high = end;
        return true;
    }
    if (end == INT64_MIN) {
        *high = INT64_MIN;
        if (*low == INT64_MIN) *low = INT64_MAX;
        return true;
    }
    *high = end - 1;
    return true;
}

static bool bone_type_pattern(
    BoneTypeChecker *checker,
    BonePatternId pattern_id,
    BoneType expected,
    size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) {
        if (pattern_id < checker->syntax->pattern_count) {
            bone_type_error(checker, "BONE-MATCH-002",
                checker->syntax->patterns[pattern_id].span,
                "pattern structure exceeds the semantic limit of 64");
        }
        return false;
    }
    checker->types->pattern_types[pattern_id] = expected;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_WILDCARD) return true;
    if (pattern->kind == BONE_PATTERN_OR) {
        /* Every alternative is checked against the same type. */
        bool valid = true;
        for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
            child = checker->syntax->pattern_bindings[child].next) {
            bool later = child != pattern->first_binding;
            checker->later_alternative += later;
            valid = bone_type_pattern(checker, checker->syntax->pattern_bindings[child].pattern,
                expected, depth + 1) && valid;
            checker->later_alternative -= later;
        }
        return valid;
    }
    if (pattern->kind == BONE_PATTERN_BINDING) {
        BoneLocalId local = bone_type_find_local(
            checker, BONE_LOCAL_PATTERN, pattern_id
        );
        BoneType first = local == BONE_AST_NONE ? (BoneType){.kind = BONE_TYPE_ERROR}
            : checker->types->locals[local];
        if (checker->later_alternative != 0 && first.kind != BONE_TYPE_ERROR
            && first.kind != BONE_TYPE_UNKNOWN && expected.kind != BONE_TYPE_ERROR
            && !bone_type_exact_equal(first, expected)) {
            char here[256];
            char there[256];
            char message[768];
            bone_type_spell(checker, expected, here, sizeof(here), 0);
            bone_type_spell(checker, first, there, sizeof(there), 0);
            snprintf(message, sizeof(message),
                "every alternative binds a name with one type, but '%.*s' has type %s "
                "here and %s in the first alternative",
                (int)(pattern->name.end - pattern->name.start),
                checker->source->text + pattern->name.start, here, there);
            bone_type_error(checker, "BONE-MATCH-003", pattern->span, message);
        }
        if (local != BONE_AST_NONE && checker->later_alternative == 0) {
            checker->types->locals[local] = expected;
        }
        /* `name: Type` says it binds; a bare name could have meant a variant. */
        BoneDefId definition = bone_type_nominal_definition(checker, expected);
        if (!pattern->has_type && definition < checker->syntax->item_count
            && checker->syntax->items[definition].kind == BONE_ITEM_ENUM
            && bone_type_find_variant(checker, definition, pattern->name) != BONE_AST_NONE) {
            /* The enum is the type of this position, not the one matched. */
            char spelling[256];
            char message[768];
            bone_type_spell(checker, expected, spelling, sizeof(spelling), 0);
            snprintf(message, sizeof(message),
                "'%.*s' binds a value of %s, which has a variant '%.*s'; write '%.*s()' "
                "to match the variant, or rename the binding",
                (int)(pattern->name.end - pattern->name.start),
                checker->source->text + pattern->name.start, spelling,
                (int)(pattern->name.end - pattern->name.start),
                checker->source->text + pattern->name.start,
                (int)(pattern->name.end - pattern->name.start),
                checker->source->text + pattern->name.start);
            bone_type_error(checker, "BONE-MATCH-001", pattern->span, message);
            return false;
        }
        if (!bone_type_pattern_binding_safe(checker, expected)) {
            bone_type_error(checker, "BONE-TYPE-028", pattern->span,
                "a pattern binding requires a concrete authority-free value type");
            return false;
        }
        return true;
    }
    if (pattern->kind == BONE_PATTERN_BOOL) {
        if (expected.kind != BONE_TYPE_BOOL) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "boolean pattern requires an exact Bool value");
            return false;
        }
        return true;
    }
    if (pattern->kind == BONE_PATTERN_RANGE) {
        if (expected.kind == BONE_TYPE_ERROR) return false;
        if (expected.kind != BONE_TYPE_INT64) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "a range pattern requires an exact Int64 value");
            return false;
        }
        bool valid = true;
        for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
            child = checker->syntax->pattern_bindings[child].next) {
            valid = bone_type_pattern(checker, checker->syntax->pattern_bindings[child].pattern,
                expected, depth + 1) && valid;
        }
        int64_t low = 0;
        int64_t high = 0;
        if (valid && bone_type_pattern_interval(checker, pattern_id, &low, &high)
            && low > high) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span, pattern->bool_value
                ? "this range matches nothing: its first bound must not be greater than its second"
                : "this range matches nothing: its first bound must be less than its second");
            return false;
        }
        return valid;
    }
    if (pattern->kind == BONE_PATTERN_INTEGER || pattern->kind == BONE_PATTERN_TEXT) {
        bool integer = pattern->kind == BONE_PATTERN_INTEGER;
        BoneTypeKind literal = integer ? BONE_TYPE_INT64 : BONE_TYPE_TEXT;
        if (expected.kind == BONE_TYPE_ERROR) return false;
        if (expected.kind != literal) {
            /* A distinct or refined type is matched through `.value`. */
            BoneDefId nominal = bone_type_nominal_definition(checker, expected);
            const BoneTypeRepresentation *representation = nominal == BONE_AST_NONE
                ? NULL : bone_type_representation(checker->types, nominal);
            bool over = representation != NULL
                && representation->representation.kind == literal;
            bool character = integer && checker->source->text[pattern->span.start] == '\'';
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                integer
                    ? (over ? "an integer pattern requires an exact Int64 value; match on '.value'"
                        : character && expected.kind == BONE_TYPE_TEXT
                        ? "a character literal is an Int64 code point; a text pattern is "
                          "written in double quotes"
                        : "an integer pattern requires an exact Int64 value")
                    : (over ? "a text pattern requires an exact Text value; match on '.value'"
                        : "a text pattern requires an exact Text value"));
            return false;
        }
        int64_t value;
        if (integer && !bone_integer_pattern_value(checker->source, pattern->span, &value)) {
            bone_type_error(checker, "BONE-TYPE-029", pattern->span,
                "integer literal is out of range for Int64");
            return false;
        }
        return true;
    }

    BoneDefId definition = bone_type_nominal_definition(checker, expected);
    if (pattern->kind == BONE_PATTERN_VARIANT) {
        if (definition >= checker->syntax->item_count
            || checker->syntax->items[definition].kind != BONE_ITEM_ENUM) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "variant pattern requires an exact enum value");
            return false;
        }
        BoneVariantId variant = bone_type_find_variant(checker, definition, pattern->name);
        if (variant == BONE_AST_NONE) {
            char message[320];
            snprintf(message, sizeof(message), "enum %.*s has no variant '%.*s'",
                (int)(checker->syntax->items[definition].name.end
                    - checker->syntax->items[definition].name.start),
                checker->source->text + checker->syntax->items[definition].name.start,
                (int)(pattern->name.end - pattern->name.start),
                checker->source->text + pattern->name.start);
            bone_type_error(checker, "BONE-MATCH-001", pattern->name, message);
            return false;
        }
        checker->types->pattern_variant_resolutions[pattern_id] = variant;
        BonePatternBindingId child = pattern->first_binding;
        BoneFieldId payload = checker->syntax->variants[variant].first_field;
        bool valid = true;
        while (child != BONE_AST_NONE && payload != BONE_AST_NONE) {
            BoneType child_type = bone_type_member_template(checker, expected,
                bone_type_from_id(checker, checker->syntax->fields[payload].type));
            valid = bone_type_pattern(checker,
                checker->syntax->pattern_bindings[child].pattern,
                child_type, depth + 1) && valid;
            child = checker->syntax->pattern_bindings[child].next;
            payload = checker->syntax->fields[payload].next;
        }
        if (child != BONE_AST_NONE || payload != BONE_AST_NONE) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "variant pattern has the wrong payload arity");
            valid = false;
            while (child != BONE_AST_NONE) {
                BonePatternId nested = checker->syntax->pattern_bindings[child].pattern;
                checker->types->pattern_types[nested] = (BoneType){.kind = BONE_TYPE_ERROR};
                child = checker->syntax->pattern_bindings[child].next;
            }
        }
        return valid;
    }
    if (pattern->kind == BONE_PATTERN_TUPLE) {
        const BoneType *elements = NULL;
        size_t element_count = 0;
        const BoneTypeApplication *tuple = bone_type_application(checker->types, expected);
        if (tuple == NULL || tuple->constructor != BONE_TYPE_CONSTRUCTOR_TUPLE
            || !bone_type_application_arguments(
                checker->types, expected, &elements, &element_count)) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "tuple pattern requires an exact structural tuple value");
            return false;
        }
        size_t child_count = bone_type_pattern_child_count(checker, pattern_id);
        if (child_count != element_count || child_count < 2 || child_count > 16) {
            bone_type_error(checker, "BONE-MATCH-001", pattern->span,
                "tuple pattern has the wrong arity");
            return false;
        }
        BonePatternBindingId child = pattern->first_binding;
        bool valid = true;
        for (size_t ordinal = 0; ordinal < element_count; ++ordinal) {
            checker->types->pattern_tuple_ordinals[child] = ordinal;
            valid = bone_type_pattern(checker,
                checker->syntax->pattern_bindings[child].pattern,
                elements[ordinal], depth + 1) && valid;
            child = checker->syntax->pattern_bindings[child].next;
        }
        return valid;
    }

    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != BONE_ITEM_RECORD
        || !bone_type_name_equal(checker->source,
            checker->syntax->items[definition].name, pattern->name)) {
        bone_type_error(checker, "BONE-MATCH-001", pattern->span,
            "record pattern head must name the exact record type");
        return false;
    }
    if (bone_type_is_intrinsic(checker, definition)) {
        bone_type_error(checker, "BONE-TYPE-038", pattern->span,
            "a list or a map has no fields for a pattern to match");
        return false;
    }
    bool valid = true;
    BonePatternBindingId child = pattern->first_binding;
    while (child != BONE_AST_NONE) {
        const BonePatternBinding *entry = &checker->syntax->pattern_bindings[child];
        BoneFieldId field = bone_type_find_field(checker, definition, entry->field);
        if (field == BONE_AST_NONE) {
            bone_type_error(checker, "BONE-MATCH-001", entry->field,
                "record pattern contains an unknown field");
            valid = false;
        } else {
            for (BonePatternBindingId previous = pattern->first_binding;
                previous != child;
                previous = checker->syntax->pattern_bindings[previous].next) {
                if (checker->types->pattern_field_resolutions[previous] == field) {
                    bone_type_error(checker, "BONE-MATCH-001", entry->field,
                        "record pattern supplies a field more than once");
                    field = BONE_AST_NONE;
                    valid = false;
                    break;
                }
            }
            if (field != BONE_AST_NONE) {
                checker->types->pattern_field_resolutions[child] = field;
                BoneType child_type = bone_type_member_template(checker, expected,
                    bone_type_from_id(checker, checker->syntax->fields[field].type));
                valid = bone_type_pattern(checker, entry->pattern,
                    child_type, depth + 1) && valid;
            }
        }
        child = entry->next;
    }
    return valid;
}

typedef struct {
    BonePatternId pattern;
} BoneMatchCell;

typedef struct {
    BoneMatchCell *cells;
    size_t row_count;
    size_t column_count;
} BoneMatchMatrix;

typedef struct {
    unsigned kind;
    size_t id;
} BoneMatchConstructor;

static bool bone_type_pattern_constructor(
    const BoneTypeChecker *checker,
    BonePatternId pattern_id,
    BoneMatchConstructor *constructor
) {
    if (pattern_id == BONE_AST_NONE) return false;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_BOOL) {
        *constructor = (BoneMatchConstructor){1, pattern->bool_value ? 1 : 0};
        return true;
    }
    /* A literal is a constructor of no fields among infinitely many; it is
       identified by its pattern and compared by value. */
    if (pattern->kind == BONE_PATTERN_INTEGER || pattern->kind == BONE_PATTERN_TEXT
        || pattern->kind == BONE_PATTERN_RANGE) {
        *constructor = (BoneMatchConstructor){
            pattern->kind == BONE_PATTERN_TEXT ? 5 : 4, pattern_id
        };
        return true;
    }
    if (pattern->kind == BONE_PATTERN_VARIANT) {
        *constructor = (BoneMatchConstructor){
            2, checker->types->pattern_variant_resolutions[pattern_id]
        };
        return constructor->id != BONE_AST_NONE;
    }
    if (pattern->kind == BONE_PATTERN_TUPLE
        || pattern->kind == BONE_PATTERN_RECORD) {
        *constructor = (BoneMatchConstructor){3, 0};
        return true;
    }
    /* Alternatives are not a constructor of their own: the analysis below
       expands them before it looks at a column's constructors. */
    if (pattern->kind == BONE_PATTERN_OR) {
        *constructor = (BoneMatchConstructor){6, pattern_id};
        return true;
    }
    return false;
}

static bool bone_type_pattern_is_or(const BoneTypeChecker *checker, BonePatternId id) {
    return id != BONE_AST_NONE && checker->syntax->patterns[id].kind == BONE_PATTERN_OR;
}

/*
 * A copy of the matrix in which every row whose first cell is alternatives
 * is replaced by one row for each alternative, in order. *overflow is set
 * when it would exceed the analysis limit.
 */
static bool bone_type_match_expand(
    const BoneTypeChecker *checker,
    const BoneMatchMatrix *source,
    BoneMatchMatrix *result,
    bool *overflow
) {
    size_t rows = 0;
    for (size_t row = 0; row < source->row_count; ++row) {
        BonePatternId first = source->cells[row * source->column_count].pattern;
        if (!bone_type_pattern_is_or(checker, first)) {
            ++rows;
            continue;
        }
        for (BonePatternBindingId child = checker->syntax->patterns[first].first_binding;
            child != BONE_AST_NONE; child = checker->syntax->pattern_bindings[child].next) {
            ++rows;
        }
    }
    result->row_count = 0;
    result->column_count = source->column_count;
    if (rows > 8192 / source->column_count) {
        *overflow = true;
        result->cells = NULL;
        return false;
    }
    result->cells = malloc(rows * source->column_count * sizeof(*result->cells));
    if (result->cells == NULL) return false;
    for (size_t row = 0; row < source->row_count; ++row) {
        const BoneMatchCell *input = source->cells + row * source->column_count;
        BonePatternId first = input[0].pattern;
        BonePatternBindingId child = bone_type_pattern_is_or(checker, first)
            ? checker->syntax->patterns[first].first_binding : BONE_AST_NONE;
        do {
            BoneMatchCell *output = result->cells + result->row_count++ * source->column_count;
            memcpy(output, input, source->column_count * sizeof(*output));
            if (child != BONE_AST_NONE) {
                output[0].pattern = checker->syntax->pattern_bindings[child].pattern;
                child = checker->syntax->pattern_bindings[child].next;
            }
        } while (child != BONE_AST_NONE);
    }
    /* An alternative may itself begin with alternatives only through
       nesting, which a later expansion handles. */
    return true;
}

static bool bone_type_match_constructor_same(
    const BoneTypeChecker *checker,
    BoneMatchConstructor left,
    BoneMatchConstructor right
) {
    /* Kind 7 is one Int64 value, held in the id: a literal or range
       pattern (kind 4) is the same when it contains the value. */
    if (left.kind == 4 && right.kind == 7) {
        int64_t low = 0;
        int64_t high = 0;
        int64_t value = (int64_t)right.id;
        return bone_type_pattern_interval(checker, left.id, &low, &high)
            && low <= value && value <= high;
    }
    if (left.kind != right.kind) return false;
    if (left.kind == 4) {
        int64_t left_value = 0;
        int64_t right_value = 0;
        return bone_integer_pattern_value(checker->source,
                checker->syntax->patterns[left.id].span, &left_value)
            && bone_integer_pattern_value(checker->source,
                checker->syntax->patterns[right.id].span, &right_value)
            && left_value == right_value;
    }
    if (left.kind == 5) {
        return bone_text_literals_equal(checker->source,
            checker->syntax->patterns[left.id].span,
            checker->syntax->patterns[right.id].span);
    }
    return left.id == right.id;
}

static bool bone_type_match_constructor_fields(
    BoneTypeChecker *checker,
    BoneType type,
    BoneMatchConstructor constructor,
    BoneType **field_types,
    BoneFieldId **field_ids,
    size_t *field_count
) {
    *field_types = NULL;
    *field_ids = NULL;
    *field_count = 0;
    if (constructor.kind == 1) return type.kind == BONE_TYPE_BOOL;
    if (constructor.kind == 4) return type.kind == BONE_TYPE_INT64;
    if (constructor.kind == 5) return type.kind == BONE_TYPE_TEXT;
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    if (constructor.kind == 3 && application != NULL
        && application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE) {
        const BoneType *arguments = NULL;
        if (!bone_type_application_arguments(
            checker->types, type, &arguments, field_count)) return false;
        *field_types = malloc(*field_count * sizeof(**field_types));
        if (*field_types == NULL) return false;
        memcpy(*field_types, arguments, *field_count * sizeof(**field_types));
        return true;
    }
    BoneDefId definition = bone_type_nominal_definition(checker, type);
    BoneFieldId field = BONE_AST_NONE;
    if (constructor.kind == 2 && constructor.id < checker->syntax->variant_count
        && checker->syntax->variants[constructor.id].owner_item == definition) {
        field = checker->syntax->variants[constructor.id].first_field;
    } else if (constructor.kind == 3 && definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == BONE_ITEM_RECORD) {
        field = checker->syntax->items[definition].first_field;
    } else {
        return false;
    }
    BoneFieldId current = field;
    while (current != BONE_AST_NONE) {
        if ((*field_count)++ >= checker->syntax->field_count) return false;
        current = checker->syntax->fields[current].next;
    }
    if (*field_count == 0) return true;
    *field_types = malloc(*field_count * sizeof(**field_types));
    *field_ids = malloc(*field_count * sizeof(**field_ids));
    if (*field_types == NULL || *field_ids == NULL) {
        free(*field_types);
        free(*field_ids);
        *field_types = NULL;
        *field_ids = NULL;
        return false;
    }
    current = field;
    for (size_t index = 0; index < *field_count; ++index) {
        (*field_ids)[index] = current;
        (*field_types)[index] = bone_type_member_template(checker, type,
            bone_type_from_id(checker, checker->syntax->fields[current].type));
        current = checker->syntax->fields[current].next;
    }
    return true;
}

typedef enum {
    BONE_INHABITATION_EMPTY,
    BONE_INHABITATION_INHABITED,
    BONE_INHABITATION_CYCLE,
    BONE_INHABITATION_INDETERMINATE,
} BoneInhabitation;

static BoneInhabitation bone_type_finite_inhabitation(
    BoneTypeChecker *checker,
    BoneType type,
    BoneType *stack,
    size_t depth,
    size_t *steps
);

static BoneInhabitation bone_type_fields_inhabitation(
    BoneTypeChecker *checker,
    BoneType owner,
    BoneFieldId field,
    BoneType *stack,
    size_t depth,
    size_t *steps
) {
    BoneInhabitation result = BONE_INHABITATION_INHABITED;
    size_t traversed = 0;
    while (field != BONE_AST_NONE) {
        if (field >= checker->syntax->field_count
            || traversed++ >= checker->syntax->field_count) {
            return BONE_INHABITATION_INDETERMINATE;
        }
        BoneType field_type = bone_type_member_template(checker, owner,
            bone_type_from_id(checker, checker->syntax->fields[field].type));
        BoneInhabitation child = bone_type_finite_inhabitation(
            checker, field_type, stack, depth, steps);
        if (child == BONE_INHABITATION_EMPTY) return child;
        if (child == BONE_INHABITATION_INDETERMINATE) {
            result = BONE_INHABITATION_INDETERMINATE;
        } else if (child == BONE_INHABITATION_CYCLE
            && result == BONE_INHABITATION_INHABITED) {
            result = BONE_INHABITATION_CYCLE;
        }
        field = checker->syntax->fields[field].next;
    }
    return result;
}

static BoneInhabitation bone_type_finite_inhabitation(
    BoneTypeChecker *checker,
    BoneType type,
    BoneType *stack,
    size_t depth,
    size_t *steps
) {
    if (depth >= 64 || (*steps)++ >= 1024) {
        return BONE_INHABITATION_INDETERMINATE;
    }
    if (type.kind == BONE_TYPE_NEVER) return BONE_INHABITATION_EMPTY;
    if (type.kind == BONE_TYPE_UNKNOWN || type.kind == BONE_TYPE_ERROR
        || type.kind == BONE_TYPE_PARAMETER || type.kind == BONE_TYPE_SELF) {
        return BONE_INHABITATION_INDETERMINATE;
    }
    for (size_t index = 0; index < depth; ++index) {
        if (bone_type_exact_equal(stack[index], type)) return BONE_INHABITATION_CYCLE;
    }
    stack[depth] = type;

    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    if (application != NULL && application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE) {
        const BoneType *arguments = NULL;
        size_t count = 0;
        if (!bone_type_application_arguments(
            checker->types, type, &arguments, &count)) {
            return BONE_INHABITATION_INDETERMINATE;
        }
        BoneInhabitation result = BONE_INHABITATION_INHABITED;
        for (size_t index = 0; index < count; ++index) {
            BoneInhabitation child = bone_type_finite_inhabitation(
                checker, arguments[index], stack, depth + 1, steps);
            if (child == BONE_INHABITATION_EMPTY) return child;
            if (child == BONE_INHABITATION_INDETERMINATE) {
                result = BONE_INHABITATION_INDETERMINATE;
            } else if (child == BONE_INHABITATION_CYCLE
                && result == BONE_INHABITATION_INHABITED) {
                result = BONE_INHABITATION_CYCLE;
            }
        }
        return result;
    }

    BoneDefId definition = bone_type_nominal_definition(checker, type);
    if (definition == BONE_AST_NONE) return BONE_INHABITATION_INHABITED;
    if (definition >= checker->syntax->item_count) {
        return BONE_INHABITATION_INDETERMINATE;
    }
    const BoneSyntaxItem *item = &checker->syntax->items[definition];
    if (item->kind == BONE_ITEM_RECORD) {
        return bone_type_fields_inhabitation(checker, type, item->first_field,
            stack, depth + 1, steps);
    }
    if (item->kind != BONE_ITEM_ENUM) {
        return BONE_INHABITATION_INHABITED;
    }
    BoneInhabitation result = BONE_INHABITATION_EMPTY;
    BoneVariantId variant = item->first_variant;
    size_t traversed = 0;
    while (variant != BONE_AST_NONE) {
        if (variant >= checker->syntax->variant_count
            || traversed++ >= checker->syntax->variant_count) {
            return BONE_INHABITATION_INDETERMINATE;
        }
        BoneInhabitation constructor = bone_type_fields_inhabitation(checker, type,
            checker->syntax->variants[variant].first_field,
            stack, depth + 1, steps);
        if (constructor == BONE_INHABITATION_INHABITED) return constructor;
        if (constructor == BONE_INHABITATION_INDETERMINATE) {
            result = BONE_INHABITATION_INDETERMINATE;
        } else if (constructor == BONE_INHABITATION_CYCLE
            && result == BONE_INHABITATION_EMPTY) {
            result = BONE_INHABITATION_CYCLE;
        }
        variant = checker->syntax->variants[variant].next;
    }
    return result;
}

static bool bone_type_maybe_finitely_inhabited(
    BoneTypeChecker *checker,
    BoneType type
) {
    BoneType stack[64];
    size_t steps = 0;
    BoneInhabitation result = bone_type_finite_inhabitation(
        checker, type, stack, 0, &steps);
    return result != BONE_INHABITATION_EMPTY && result != BONE_INHABITATION_CYCLE;
}

static bool bone_type_match_constructor_inhabited(
    BoneTypeChecker *checker,
    BoneType type,
    BoneMatchConstructor constructor
) {
    BoneType *fields = NULL;
    BoneFieldId *field_ids = NULL;
    size_t count = 0;
    if (!bone_type_match_constructor_fields(
        checker, type, constructor, &fields, &field_ids, &count)) {
        return true;
    }
    bool inhabited = true;
    for (size_t index = 0; inhabited && index < count; ++index) {
        inhabited = bone_type_maybe_finitely_inhabited(checker, fields[index]);
    }
    free(fields);
    free(field_ids);
    return inhabited;
}

static BonePatternId bone_type_pattern_constructor_child(
    const BoneTypeChecker *checker,
    BonePatternId pattern_id,
    size_t ordinal,
    BoneFieldId field
) {
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    BonePatternBindingId child = pattern->first_binding;
    size_t index = 0;
    while (child != BONE_AST_NONE) {
        if ((pattern->kind == BONE_PATTERN_RECORD
                && checker->types->pattern_field_resolutions[child] == field)
            || (pattern->kind != BONE_PATTERN_RECORD && index == ordinal)) {
            return checker->syntax->pattern_bindings[child].pattern;
        }
        child = checker->syntax->pattern_bindings[child].next;
        ++index;
    }
    return BONE_AST_NONE;
}

static bool bone_type_match_specialize(
    BoneTypeChecker *checker,
    const BoneMatchMatrix *source,
    BoneMatchConstructor constructor,
    size_t arity,
    const BoneFieldId *fields,
    BoneMatchMatrix *result,
    bool *overflow
) {
    result->column_count = source->column_count - 1 + arity;
    result->row_count = 0;
    result->cells = NULL;
    if (source->row_count != 0 && result->column_count > 8192 / source->row_count) {
        *overflow = true;
        return false;
    }
    size_t capacity = source->row_count * result->column_count;
    result->cells = capacity == 0 ? NULL : malloc(capacity * sizeof(*result->cells));
    if (capacity != 0 && result->cells == NULL) return false;
    for (size_t row = 0; row < source->row_count; ++row) {
        const BoneMatchCell *input = source->cells + row * source->column_count;
        BoneMatchConstructor actual;
        bool wildcard = !bone_type_pattern_constructor(
            checker, input[0].pattern, &actual);
        if (!wildcard && !bone_type_match_constructor_same(
                checker, actual, constructor)) continue;
        BoneMatchCell *output = result->column_count == 0 ? NULL
            : result->cells + result->row_count * result->column_count;
        ++result->row_count;
        for (size_t index = 0; index < arity; ++index) {
            output[index].pattern = wildcard ? BONE_AST_NONE
                : bone_type_pattern_constructor_child(checker,
                    input[0].pattern, index,
                    fields == NULL ? BONE_AST_NONE : fields[index]);
        }
        if (source->column_count > 1) {
            memcpy(output + arity, input + 1,
                (source->column_count - 1) * sizeof(*output));
        }
    }
    return true;
}

static bool bone_type_match_useful(
    BoneTypeChecker *checker,
    const BoneMatchMatrix *matrix,
    const BoneMatchCell *candidate,
    const BoneType *types,
    size_t depth,
    size_t *steps,
    bool *overflow
);

static int bone_type_compare_int64(const void *left, const void *right) {
    int64_t a = *(const int64_t *)left;
    int64_t b = *(const int64_t *)right;
    return (a > b) - (a < b);
}

/*
 * Usefulness of a candidate whose first cell is an Int64 literal or range.
 * Its interval is split at the bounds of the rows' literals and ranges into
 * pieces that each row either contains or misses; the candidate is useful
 * when, for one piece, the rows that contain it leave the rest of the
 * candidate useful.
 */
static bool bone_type_match_useful_interval(
    BoneTypeChecker *checker,
    const BoneMatchMatrix *matrix,
    const BoneMatchCell *candidate,
    const BoneType *types,
    size_t depth,
    size_t *steps,
    bool *overflow
) {
    int64_t low = 0;
    int64_t high = 0;
    if (!bone_type_pattern_interval(checker, candidate[0].pattern, &low, &high)
        || low > high) return false;
    /* The pieces start at `low` and at every row bound inside the interval. */
    int64_t *starts = malloc((2 * matrix->row_count + 1) * sizeof(*starts));
    if (starts == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    size_t count = 0;
    starts[count++] = low;
    for (size_t row = 0; row < matrix->row_count; ++row) {
        int64_t row_low = 0;
        int64_t row_high = 0;
        if (!bone_type_pattern_interval(checker,
                matrix->cells[row * matrix->column_count].pattern, &row_low, &row_high)
            || row_low > row_high) continue;
        if (row_low > low && row_low <= high) starts[count++] = row_low;
        if (row_high >= low && row_high < high) starts[count++] = row_high + 1;
    }
    qsort(starts, count, sizeof(*starts), bone_type_compare_int64);
    bool found = false;
    for (size_t index = 0; index < count && !*overflow; ++index) {
        if (index != 0 && starts[index] == starts[index - 1]) continue;
        BoneMatchMatrix specialized;
        if (!bone_type_match_specialize(checker, matrix,
                (BoneMatchConstructor){7, (size_t)starts[index]}, 0, NULL,
                &specialized, overflow)) {
            if (!*overflow) checker->allocation_failed = true;
            break;
        }
        bool useful = bone_type_match_useful(checker, &specialized, candidate + 1,
            types + 1, depth + 1, steps, overflow);
        free(specialized.cells);
        if (useful) {
            found = true;
            if (!checker->tracking_alternatives) break;
        }
    }
    free(starts);
    return found;
}

static bool bone_type_match_useful(
    BoneTypeChecker *checker,
    const BoneMatchMatrix *matrix,
    const BoneMatchCell *candidate,
    const BoneType *types,
    size_t depth,
    size_t *steps,
    bool *overflow
) {
    if (*overflow) return false;
    if (depth >= 64 || (*steps)++ >= 8192) {
        *overflow = true;
        return false;
    }
    if (matrix->column_count == 0) return matrix->row_count == 0;
    if (!bone_type_maybe_finitely_inhabited(checker, types[0])) return false;
    for (size_t row = 0; row < matrix->row_count; ++row) {
        if (!bone_type_pattern_is_or(checker,
                matrix->cells[row * matrix->column_count].pattern)) continue;
        BoneMatchMatrix expanded;
        if (!bone_type_match_expand(checker, matrix, &expanded, overflow)) {
            if (!*overflow) checker->allocation_failed = true;
            return false;
        }
        bool useful = bone_type_match_useful(checker, &expanded, candidate, types,
            depth + 1, steps, overflow);
        free(expanded.cells);
        return useful;
    }
    if (bone_type_pattern_is_or(checker, candidate[0].pattern)) {
        /* Each alternative is tried against the rows and the alternatives
           before it; the candidate is useful when one of them is. */
        const BonePattern *alternatives = &checker->syntax->patterns[candidate[0].pattern];
        size_t count = 0;
        for (BonePatternBindingId child = alternatives->first_binding; child != BONE_AST_NONE;
            child = checker->syntax->pattern_bindings[child].next) ++count;
        size_t columns = matrix->column_count;
        size_t rows = matrix->row_count + count;
        if (rows > 8192 / columns) {
            *overflow = true;
            return false;
        }
        BoneMatchMatrix extended = {malloc(rows * columns * sizeof(BoneMatchCell)),
            matrix->row_count, columns};
        BoneMatchCell *alternative = malloc(columns * sizeof(*alternative));
        if (extended.cells == NULL || alternative == NULL) {
            free(extended.cells);
            free(alternative);
            checker->allocation_failed = true;
            return false;
        }
        if (matrix->row_count != 0) {
            memcpy(extended.cells, matrix->cells,
                matrix->row_count * columns * sizeof(*extended.cells));
        }
        memcpy(alternative, candidate, columns * sizeof(*alternative));
        bool useful = false;
        for (BonePatternBindingId child = alternatives->first_binding;
            child != BONE_AST_NONE && !*overflow;
            child = checker->syntax->pattern_bindings[child].next) {
            alternative[0].pattern = checker->syntax->pattern_bindings[child].pattern;
            if (bone_type_match_useful(checker, &extended, alternative, types,
                    depth + 1, steps, overflow)) {
                useful = true;
                if (checker->alternative_reached != NULL) {
                    checker->alternative_reached[child] = 1;
                }
                if (!checker->tracking_alternatives) break;
            }
            memcpy(extended.cells + extended.row_count++ * columns, alternative,
                columns * sizeof(*alternative));
        }
        free(extended.cells);
        free(alternative);
        return useful;
    }
    bool candidate_wildcards = true;
    for (size_t column = 0; column < matrix->column_count; ++column) {
        BoneMatchConstructor ignored;
        candidate_wildcards = candidate_wildcards
            && !bone_type_pattern_constructor(checker, candidate[column].pattern, &ignored);
    }
    if (candidate_wildcards) {
        for (size_t row = 0; row < matrix->row_count; ++row) {
            bool row_wildcards = true;
            for (size_t column = 0; column < matrix->column_count; ++column) {
                BoneMatchConstructor ignored;
                row_wildcards = row_wildcards && !bone_type_pattern_constructor(checker,
                    matrix->cells[row * matrix->column_count + column].pattern,
                    &ignored);
            }
            if (row_wildcards) return false;
        }
    }
    BoneMatchConstructor direct;
    bool has_direct = bone_type_pattern_constructor(
        checker, candidate[0].pattern, &direct);
    if (has_direct && direct.kind == 4) {
        return bone_type_match_useful_interval(checker, matrix, candidate, types,
            depth, steps, overflow);
    }
    BoneDefId definition = bone_type_nominal_definition(checker, types[0]);
    bool product = bone_type_application(checker->types, types[0]) != NULL
        && bone_type_application(checker->types, types[0])->constructor
            == BONE_TYPE_CONSTRUCTOR_TUPLE;
    product = product || (definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == BONE_ITEM_RECORD);
    bool closed_enum = definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == BONE_ITEM_ENUM;
    bool complete = types[0].kind == BONE_TYPE_BOOL || product || closed_enum;

    /* A wildcard against a column with no constructor in any row is useful
       exactly when the rest of the candidate is useful against the rows'
       rest, whatever the type's constructors: trying each of them would only
       repeat that question, and for a recursive enum, whose payloads hold the
       enum again, would repeat it until the analysis gives up. */
    if (!has_direct && complete) {
        bool column_constructor = false;
        for (size_t row = 0; !column_constructor && row < matrix->row_count; ++row) {
            BoneMatchConstructor ignored;
            column_constructor = bone_type_pattern_constructor(checker,
                matrix->cells[row * matrix->column_count].pattern, &ignored);
        }
        complete = column_constructor;
    }

    BoneMatchConstructor constructors[2] = {{0}};
    size_t constructor_count = 0;
    BoneVariantId enum_constructor = BONE_AST_NONE;
    if (has_direct) {
        constructors[constructor_count++] = direct;
    } else if (types[0].kind == BONE_TYPE_BOOL) {
        constructors[0] = (BoneMatchConstructor){1, 0};
        constructors[1] = (BoneMatchConstructor){1, 1};
        constructor_count = 2;
    } else if (product) {
        constructors[constructor_count++] = (BoneMatchConstructor){3, 0};
    } else if (closed_enum) {
        enum_constructor = checker->syntax->items[definition].first_variant;
    }

    if (has_direct || complete) {
        bool found = false;
        for (;;) {
            BoneMatchConstructor constructor;
            if (enum_constructor != BONE_AST_NONE) {
                constructor = (BoneMatchConstructor){2, enum_constructor};
                enum_constructor = checker->syntax->variants[enum_constructor].next;
            } else if (constructor_count != 0) {
                constructor = constructors[--constructor_count];
            } else {
                break;
            }
            if (!bone_type_match_constructor_inhabited(
                checker, types[0], constructor)) continue;
            BoneType *fields = NULL;
            BoneFieldId *field_ids = NULL;
            size_t arity = 0;
            if (!bone_type_match_constructor_fields(checker, types[0], constructor,
                    &fields, &field_ids, &arity)) {
                checker->allocation_failed = true;
                return false;
            }
            size_t columns = matrix->column_count - 1 + arity;
            BoneType *specialized_types = columns == 0 ? NULL
                : malloc(columns * sizeof(*specialized_types));
            BoneMatchCell *specialized_candidate = columns == 0 ? NULL
                : malloc(columns * sizeof(*specialized_candidate));
            BoneMatchMatrix specialized;
            bool allocated = (columns == 0
                    || (specialized_types != NULL && specialized_candidate != NULL))
                && bone_type_match_specialize(checker, matrix, constructor,
                    arity, field_ids, &specialized, overflow);
            if (!allocated) {
                free(fields); free(field_ids); free(specialized_types);
                free(specialized_candidate);
                if (!*overflow) checker->allocation_failed = true;
                return false;
            }
            if (arity != 0) {
                memcpy(specialized_types, fields, arity * sizeof(*fields));
            }
            if (matrix->column_count > 1) {
                memcpy(specialized_types + arity, types + 1,
                    (matrix->column_count - 1) * sizeof(*types));
            }
            for (size_t index = 0; index < arity; ++index) {
                specialized_candidate[index].pattern = has_direct
                    ? bone_type_pattern_constructor_child(checker,
                        candidate[0].pattern, index,
                        field_ids == NULL ? BONE_AST_NONE : field_ids[index])
                    : BONE_AST_NONE;
            }
            if (matrix->column_count > 1) {
                memcpy(specialized_candidate + arity, candidate + 1,
                    (matrix->column_count - 1) * sizeof(*candidate));
            }
            bool useful = bone_type_match_useful(checker, &specialized,
                specialized_candidate, specialized_types,
                depth + 1, steps, overflow);
            free(fields); free(field_ids); free(specialized_types);
            free(specialized_candidate); free(specialized.cells);
            if (useful && !checker->tracking_alternatives) return true;
            found = found || useful;
        }
        return found;
    }

    BoneMatchConstructor fallback = {0, 0};
    BoneMatchMatrix defaults;
    if (!bone_type_match_specialize(checker, matrix, fallback, 0,
            NULL, &defaults, overflow)) {
        if (!*overflow) checker->allocation_failed = true;
        return false;
    }
    bool useful = bone_type_match_useful(checker, &defaults,
        candidate + 1, types + 1, depth + 1, steps, overflow);
    free(defaults.cells);
    return useful;
}

static bool bone_type_pattern_has_literal(
    const BoneTypeChecker *checker, BonePatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return false;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == BONE_PATTERN_INTEGER || pattern->kind == BONE_PATTERN_TEXT
        || pattern->kind == BONE_PATTERN_RANGE) {
        return true;
    }
    for (BonePatternBindingId child = pattern->first_binding;
        child < checker->syntax->pattern_binding_count;
        child = checker->syntax->pattern_bindings[child].next) {
        if (bone_type_pattern_has_literal(checker,
            checker->syntax->pattern_bindings[child].pattern, depth + 1)) return true;
    }
    return false;
}

/* Clears the analysis's record of the alternatives in a pattern; true when
   it has any. */
static bool bone_type_alternatives_clear(
    BoneTypeChecker *checker, BonePatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return false;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    bool found = pattern->kind == BONE_PATTERN_OR;
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = checker->syntax->pattern_bindings[child].next) {
        if (found) checker->alternative_reached[child] = 0;
        found = bone_type_alternatives_clear(checker,
            checker->syntax->pattern_bindings[child].pattern, depth + 1) || found;
    }
    return found;
}

/* Reports each alternative in a pattern that the analysis never found
   useful; not those inside an alternative already reported. */
static void bone_type_alternatives_report(
    BoneTypeChecker *checker, BonePatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = checker->syntax->pattern_bindings[child].next) {
        BonePatternId nested = checker->syntax->pattern_bindings[child].pattern;
        if (pattern->kind == BONE_PATTERN_OR && !checker->alternative_reached[child]) {
            bone_type_error(checker, "BONE-MATCH-001", checker->syntax->patterns[nested].span,
                "this alternative is unreachable: every value it matches is matched "
                "before it");
            continue;
        }
        bone_type_alternatives_report(checker, nested, depth + 1);
    }
}

/*
 * Whether an arm's pattern matches a value the rows before it do not; when
 * it does, an alternative in it that adds nothing is reported.
 */
static bool bone_type_arm_useful(
    BoneTypeChecker *checker,
    const BoneMatchMatrix *matrix,
    BonePatternId pattern_id,
    const BoneType *type,
    bool *overflow
) {
    if (checker->alternative_reached == NULL && checker->syntax->pattern_binding_count != 0) {
        checker->alternative_reached = calloc(checker->syntax->pattern_binding_count, 1);
        if (checker->alternative_reached == NULL) {
            checker->allocation_failed = true;
            return true;
        }
    }
    bool tracked = checker->alternative_reached != NULL
        && bone_type_alternatives_clear(checker, pattern_id, 0);
    checker->tracking_alternatives = tracked;
    BoneMatchCell candidate = {pattern_id};
    size_t steps = 0;
    bool useful = bone_type_match_useful(checker, matrix, &candidate, type, 0,
        &steps, overflow);
    checker->tracking_alternatives = false;
    if (tracked && useful && !*overflow) bone_type_alternatives_report(checker, pattern_id, 0);
    return useful;
}

static BoneType bone_type_match(BoneTypeChecker *checker, const BoneExpr *match_expression,
    bool dropped) {
    BoneType scrutinee = bone_type_expression(
        checker, match_expression->as.match_expr.scrutinee
    );
    size_t arm_count = 0;
    for (BoneMatchArmId arm = match_expression->as.match_expr.first_arm;
        arm != BONE_AST_NONE && arm_count < checker->syntax->match_arm_count;
        arm = checker->syntax->match_arms[arm].next) ++arm_count;
    BonePatternId *rows = arm_count == 0 ? NULL : malloc(arm_count * sizeof(*rows));
    /* Arms whose value is checked after the others; see below. */
    BoneMatchArmId *deferred = arm_count == 0 ? NULL
        : malloc(arm_count * sizeof(*deferred));
    if (arm_count != 0 && (rows == NULL || deferred == NULL)) {
        free(rows);
        free(deferred);
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    size_t row_count = 0;
    size_t deferred_count = 0;
    bool have_result = false;
    bool overflow_reported = false;
    BoneType result = {.kind = BONE_TYPE_UNKNOWN};
    BoneMatchArmId arm_id = match_expression->as.match_expr.first_arm;
    while (arm_id != BONE_AST_NONE) {
        const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
        bool pattern_valid = bone_type_pattern(
            checker, arm->pattern, scrutinee, 0
        );
        if (pattern_valid) {
            BoneMatchCell *matrix_cells = row_count == 0 ? NULL
                : malloc(row_count * sizeof(*matrix_cells));
            if (row_count != 0 && matrix_cells == NULL) {
                checker->allocation_failed = true;
            } else {
                for (size_t index = 0; index < row_count; ++index) {
                    matrix_cells[index].pattern = rows[index];
                }
                BoneMatchMatrix matrix = {matrix_cells, row_count, 1};
                bool overflow = false;
                bool useful = bone_type_arm_useful(checker, &matrix, arm->pattern,
                    &scrutinee, &overflow);
                if (overflow && !overflow_reported) {
                    bone_type_error(checker, "BONE-MATCH-002",
                        checker->syntax->patterns[arm->pattern].span,
                        "nested match analysis exceeds the deterministic complexity limit");
                    overflow_reported = true;
                } else if (!overflow && !useful && match_expression->as.match_expr.is_test) {
                    /* Only the `_` arm can be unreachable. */
                    bone_type_error(checker, "BONE-MATCH-001", match_expression->span,
                        "'is' test always holds: its pattern matches every value");
                } else if (!overflow && !useful) {
                    bone_type_error(checker, "BONE-MATCH-001",
                        checker->syntax->patterns[arm->pattern].span,
                        "match arm is structurally unreachable");
                }
                free(matrix_cells);
            }
            if (arm->guard == BONE_AST_NONE) rows[row_count++] = arm->pattern;
        }
        if (arm->guard != BONE_AST_NONE) {
            const char *enclosing_context = checker->pure_context;
            checker->pure_context = "a guard";
            BoneType guard = bone_type_expression_expected(checker, arm->guard,
                (BoneType){.kind = BONE_TYPE_BOOL});
            checker->pure_context = enclosing_context;
            if (guard.kind != BONE_TYPE_BOOL && guard.kind != BONE_TYPE_ERROR) {
                bone_type_error(checker, "BONE-TYPE-003",
                    checker->syntax->expressions[arm->guard].span,
                    "match guard must have exact type Bool");
            }
        }
        if (dropped) {
            /* The arms of a match in statement position are too. */
            result = bone_type_dropped_branch(result,
                bone_type_statement(checker, arm->value), !have_result);
            have_result = true;
            arm_id = arm->next;
            continue;
        }
        /* An arm is expected to have the type the match is expected to
           have, or else the type another arm produced. An arm whose type
           depends on context waits for one that does not. */
        BoneType arm_expected = checker->contextual_expected;
        if (arm_expected.kind == BONE_TYPE_UNKNOWN && have_result
            && result.kind != BONE_TYPE_NEVER && result.kind != BONE_TYPE_ERROR) {
            arm_expected = result;
        }
        if (arm_expected.kind == BONE_TYPE_UNKNOWN
            && bone_type_expression_needs_context(checker, arm->value, 0)) {
            deferred[deferred_count++] = arm_id;
            arm_id = arm->next;
            continue;
        }
        BoneType arm_type = bone_type_expression_expected(
            checker, arm->value, arm_expected);
        if (!have_result || result.kind == BONE_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != BONE_TYPE_NEVER
            && !bone_type_equal(result, arm_type)) {
            bone_type_error(checker, "BONE-TYPE-008", arm->span,
                "match arms must produce the same type");
            result = (BoneType){.kind = BONE_TYPE_ERROR};
        }
        arm_id = arm->next;
    }
    for (size_t index = 0; index < deferred_count; ++index) {
        const BoneMatchArm *arm = &checker->syntax->match_arms[deferred[index]];
        BoneType arm_expected = have_result && result.kind != BONE_TYPE_NEVER
            && result.kind != BONE_TYPE_ERROR ? result : (BoneType){.kind = BONE_TYPE_UNKNOWN};
        BoneType arm_type = bone_type_expression_expected(
            checker, arm->value, arm_expected);
        if (!have_result || result.kind == BONE_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != BONE_TYPE_NEVER
            && !bone_type_equal(result, arm_type)) {
            bone_type_error(checker, "BONE-TYPE-008", arm->span,
                "match arms must produce the same type");
            result = (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    bool uninhabited = !bone_type_maybe_finitely_inhabited(checker, scrutinee);
    if (!uninhabited) {
        BoneMatchCell *matrix_cells = row_count == 0 ? NULL
            : malloc(row_count * sizeof(*matrix_cells));
        if (row_count != 0 && matrix_cells == NULL) {
            checker->allocation_failed = true;
        } else {
            for (size_t index = 0; index < row_count; ++index) {
                matrix_cells[index].pattern = rows[index];
            }
            BoneMatchMatrix matrix = {matrix_cells, row_count, 1};
            BoneMatchCell wildcard = {BONE_AST_NONE};
            size_t steps = 0;
            bool overflow = false;
            bool missing = bone_type_match_useful(checker, &matrix,
                &wildcard, &scrutinee, 0, &steps, &overflow);
            if (overflow && !overflow_reported) {
                bone_type_error(checker, "BONE-MATCH-002", match_expression->span,
                    "nested match analysis exceeds the deterministic complexity limit");
            } else if (!overflow && missing) {
                bool literal = false;
                for (size_t index = 0; !literal && index < row_count; ++index) {
                    literal = bone_type_pattern_has_literal(checker, rows[index], 0);
                }
                bone_type_error(checker, "BONE-MATCH-001", match_expression->span,
                    literal ? "match expression is not exhaustive: a literal pattern matches "
                        "only the value it names; cover the rest with '_' or a binding"
                        : "match expression is not exhaustive");
            }
            free(matrix_cells);
        }
    }
    free(rows);
    free(deferred);
    if (have_result) return result;
    return uninhabited ? (BoneType){.kind = BONE_TYPE_NEVER}
        : (BoneType){.kind = BONE_TYPE_ERROR};
}

/* Gives a pattern that could not be typed, and the names it binds, the
   error type so that later uses do not report again. */
static void bone_type_pattern_poison(
    BoneTypeChecker *checker, BonePatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return;
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    checker->types->pattern_types[pattern_id] = (BoneType){.kind = BONE_TYPE_ERROR};
    if (pattern->kind == BONE_PATTERN_BINDING) {
        BoneLocalId local = bone_type_find_local(checker, BONE_LOCAL_PATTERN, pattern_id);
        if (local != BONE_AST_NONE) {
            checker->types->locals[local] = (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    size_t traversed = 0;
    for (BonePatternBindingId child = pattern->first_binding;
        child != BONE_AST_NONE && child < checker->syntax->pattern_binding_count
            && traversed++ < checker->syntax->pattern_binding_count;
        child = checker->syntax->pattern_bindings[child].next) {
        bone_type_pattern_poison(
            checker, checker->syntax->pattern_bindings[child].pattern, depth + 1);
    }
}

/*
 * Types a pattern that names the parts of a value of `type` and tells whether
 * it matches every value of the type, as the only arm of a `match` that is
 * exhaustive does. An invalid pattern has been reported, and it and its names
 * have the error type.
 */
static BonePatternCoverage bone_type_pattern_coverage(
    BoneTypeChecker *checker, BonePatternId pattern_id, BoneType type
) {
    if (type.kind == BONE_TYPE_ERROR || type.kind == BONE_TYPE_UNKNOWN
        || type.kind == BONE_TYPE_NEVER) {
        bone_type_pattern_poison(checker, pattern_id, 0);
        return type.kind == BONE_TYPE_NEVER ? BONE_COVERAGE_ALL : BONE_COVERAGE_INVALID;
    }
    if (!bone_type_pattern(checker, pattern_id, type, 0)) {
        bone_type_pattern_poison(checker, pattern_id, 0);
        return BONE_COVERAGE_INVALID;
    }
    if (!bone_type_maybe_finitely_inhabited(checker, type)) return BONE_COVERAGE_ALL;
    BoneMatchCell row = {pattern_id};
    BoneMatchMatrix matrix = {&row, 1, 1};
    BoneMatchCell wildcard = {BONE_AST_NONE};
    size_t steps = 0;
    bool overflow = false;
    bool missing = bone_type_match_useful(checker, &matrix, &wildcard, &type, 0,
        &steps, &overflow);
    if (overflow) {
        bone_type_error(checker, "BONE-MATCH-002", checker->syntax->patterns[pattern_id].span,
            "nested match analysis exceeds the deterministic complexity limit");
        return BONE_COVERAGE_INVALID;
    }
    return missing ? BONE_COVERAGE_PART : BONE_COVERAGE_ALL;
}

/* Whether a top-level pattern spelled as a bare name names this type. */
static bool bone_type_error_type_named(
    const BoneTypeChecker *checker, BoneType type, BoneSpan name
) {
    if (type.kind == BONE_TYPE_INT64) return bone_type_span_equal(checker->source, name, "Int64");
    if (type.kind == BONE_TYPE_BOOL) return bone_type_span_equal(checker->source, name, "Bool");
    if (type.kind == BONE_TYPE_TEXT) return bone_type_span_equal(checker->source, name, "Text");
    if (type.kind == BONE_TYPE_PARAMETER) {
        return type.definition < checker->syntax->type_parameter_count
            && bone_type_name_equal(checker->source,
                checker->syntax->type_parameters[type.definition].name, name);
    }
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    BoneDefId definition = type.kind == BONE_TYPE_NOMINAL ? type.definition
        : application != NULL && application->constructor == BONE_TYPE_CONSTRUCTOR_USER
            ? application->definition : BONE_AST_NONE;
    return definition < checker->syntax->item_count
        && bone_type_name_equal(checker->source,
            checker->syntax->items[definition].name, name);
}

/* Whether a top-level recover pattern names this type: `name: Type` and `()`
   name the type they write, a bare name the type so named. */
static bool bone_type_pattern_names_type(
    BoneTypeChecker *checker, BonePatternId pattern_id, BoneType type
) {
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    if (type.kind == BONE_TYPE_ERROR || type.kind == BONE_TYPE_UNKNOWN
        || type.kind == BONE_TYPE_NEVER) return false;
    if (pattern->has_type) {
        return bone_type_exact_equal(bone_type_from_id(checker, pattern->type_id), type);
    }
    return pattern->kind == BONE_PATTERN_VARIANT
        && pattern->first_binding == BONE_AST_NONE
        && pattern->span.end == pattern->name.end
        && bone_type_error_type_named(checker, type, pattern->name);
}

/* Whether a pattern that does not name a type in full can match an error of
   this type (see bone_type_error_pattern). */
static bool bone_type_error_pattern_fits(
    BoneTypeChecker *checker, const BonePattern *pattern, BoneType type
) {
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    BoneDefId definition = bone_type_nominal_definition(checker, type);
    switch (pattern->kind) {
        case BONE_PATTERN_WILDCARD:
            return true;
        case BONE_PATTERN_BOOL:
            return type.kind == BONE_TYPE_BOOL;
        case BONE_PATTERN_INTEGER:
        case BONE_PATTERN_RANGE:
            return type.kind == BONE_TYPE_INT64;
        case BONE_PATTERN_TEXT:
            return type.kind == BONE_TYPE_TEXT;
        case BONE_PATTERN_TUPLE:
            return application != NULL
                && application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE;
        case BONE_PATTERN_RECORD:
            return definition < checker->syntax->item_count
                && checker->syntax->items[definition].kind == BONE_ITEM_RECORD
                && bone_type_name_equal(checker->source,
                    checker->syntax->items[definition].name, pattern->name);
        case BONE_PATTERN_VARIANT:
            return definition < checker->syntax->item_count
                && checker->syntax->items[definition].kind == BONE_ITEM_ENUM
                && bone_type_find_variant(checker, definition, pattern->name)
                    != BONE_AST_NONE;
        case BONE_PATTERN_BINDING:
        case BONE_PATTERN_OR:
            return false;
    }
    return false;
}

/*
 * The error type an error pattern with alternatives is about: each
 * alternative fits exactly one of the error types, the same one for all.
 * A bare type name is not an alternative. Returns the index of the type, or
 * SIZE_MAX after a report.
 */
static size_t bone_type_error_alternatives(
    BoneTypeChecker *checker,
    BonePatternId pattern_id,
    const BoneType *errors,
    size_t error_count,
    bool of_call
) {
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    const char *source = of_call ? "this call" : "this function";
    char message[256];
    size_t found = SIZE_MAX;
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = checker->syntax->pattern_bindings[child].next) {
        const BonePattern *alternative
            = &checker->syntax->patterns[checker->syntax->pattern_bindings[child].pattern];
        size_t fits = 0;
        size_t index_found = SIZE_MAX;
        bool names_type = false;
        bool bare_name = alternative->kind == BONE_PATTERN_VARIANT
            && alternative->first_binding == BONE_AST_NONE
            && alternative->span.end == alternative->name.end;
        for (size_t index = 0; index < error_count; ++index) {
            if (bone_type_error_pattern_fits(checker, alternative, errors[index])) {
                ++fits;
                index_found = index;
            }
            names_type = names_type || (bare_name
                && bone_type_error_type_named(checker, errors[index], alternative->name));
        }
        if (fits == 0 && names_type) {
            bone_type_error(checker, "BONE-PARSE-016", alternative->span,
                "a type name is not an alternative: it stands for every error of the "
                "type; write one arm for each type");
        } else if (fits != 1) {
            snprintf(message, sizeof(message), fits == 0
                ? "this alternative matches none of the error types %s can fail with"
                : "this alternative could match more than one of the error types %s "
                    "can fail with", source);
            bone_type_error(checker, "BONE-FAIL-007", alternative->span, message);
        } else if (found != SIZE_MAX && found != index_found) {
            bone_type_error(checker, "BONE-FAIL-007", alternative->span,
                "every alternative of an error pattern is about one error type, "
                "but this one is about another; write one arm for each type");
            fits = 0;
        }
        if (fits != 1) {
            bone_type_pattern_poison(checker, pattern_id, 0);
            return SIZE_MAX;
        }
        found = index_found;
    }
    if (bone_type_pattern(checker, pattern_id, errors[found], 0)) return found;
    bone_type_pattern_poison(checker, pattern_id, 0);
    return SIZE_MAX;
}

/*
 * Finds the one error type a top-level error pattern is about and checks the
 * pattern against it. A pattern is about the error type it can match: a
 * variant pattern the enum with that variant, a record pattern the record it
 * names, a Bool or tuple pattern that type, a bare name the error type so
 * named (it then matches every error of the type), `name: Type` and `()` the
 * type they write, and `_` the only error type there is. Returns the index of
 * the type, or SIZE_MAX after a report.
 *
 * A recover arm may instead name the result type of its call. `takes_result`
 * is NULL where that cannot be (a `fails` line); otherwise it is set when the
 * pattern is such an arm's, and SIZE_MAX is returned without a report.
 */
static size_t bone_type_error_pattern(
    BoneTypeChecker *checker,
    BonePatternId pattern_id,
    const BoneType *errors,
    size_t error_count,
    bool of_call,
    BoneType result,
    bool *takes_result
) {
    const BonePattern *pattern = &checker->syntax->patterns[pattern_id];
    size_t found = SIZE_MAX;
    size_t candidates = 0;
    bool type_test = false;
    bool bare_name = pattern->kind == BONE_PATTERN_VARIANT
        && pattern->first_binding == BONE_AST_NONE
        && pattern->span.end == pattern->name.end;
    BoneType written = pattern->has_type
        ? bone_type_from_id(checker, pattern->type_id) : (BoneType){.kind = BONE_TYPE_UNKNOWN};
    if (takes_result != NULL) *takes_result = false;
    if (pattern->has_type && written.kind == BONE_TYPE_ERROR) {
        /* Reported where the type was resolved. */
        bone_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    if (pattern->kind == BONE_PATTERN_OR) {
        return bone_type_error_alternatives(checker, pattern_id, errors, error_count, of_call);
    }
    for (size_t index = 0; index < error_count; ++index) {
        BoneType type = errors[index];
        bool matches = false;
        bool names_type = false;
        if (pattern->has_type) {
            matches = bone_type_exact_equal(written, type);
        } else {
            matches = bone_type_error_pattern_fits(checker, pattern, type);
            names_type = bare_name && bone_type_error_type_named(checker, type, pattern->name);
        }
        if (matches || names_type) {
            /* A name that is both a variant of the type and the type's own
               name still selects that one type; the variant wins. */
            ++candidates;
            found = index;
            type_test = !matches;
        }
    }
    char message[256];
    const char *source = of_call ? "this call" : "this function";
    if (takes_result != NULL && bone_type_pattern_names_type(checker, pattern_id, result)) {
        if (candidates == 0) {
            /* The arm for the call's result. */
            if (pattern->has_type) {
                if (!bone_type_pattern(checker, pattern_id, result, 0)) {
                    bone_type_pattern_poison(checker, pattern_id, 0);
                    return SIZE_MAX;
                }
            } else {
                checker->types->pattern_types[pattern_id] = result;
                checker->types->pattern_type_tests[pattern_id] = true;
            }
            checker->types->pattern_results[pattern_id] = true;
            *takes_result = true;
            return SIZE_MAX;
        }
        bool same_type = false;
        for (size_t index = 0; index < error_count; ++index) {
            same_type = same_type || bone_type_exact_equal(errors[index], result);
        }
        if (same_type) {
            bone_type_error_named(checker, "BONE-FAIL-011", pattern->span,
                "this arm is ambiguous: ", result,
                " is both the result type of this call and one of its error types; "
                "give the error a type of its own");
        } else {
            bone_type_error(checker, "BONE-FAIL-007", pattern->span,
                "this name is ambiguous: it names the result type of this call and "
                "also matches one of its error types; write 'name: Type' for a type "
                "or 'variant()' for a variant");
        }
        bone_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    if (candidates == 1) {
        if (type_test) {
            checker->types->pattern_types[pattern_id] = errors[found];
            checker->types->pattern_type_tests[pattern_id] = true;
            return found;
        }
        if (bone_type_pattern(checker, pattern_id, errors[found], 0)) return found;
        bone_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    if (pattern->has_type) {
        bone_type_error_named(checker, "BONE-FAIL-007", pattern->span,
            "", written,
            takes_result != NULL
                ? " is neither the result type of this call nor one of the error "
                    "types it can fail with"
                : " is not one of the error types this function can fail with");
    } else {
        if (candidates == 0) {
            snprintf(message, sizeof(message),
                "this pattern matches none of the error types %s can fail with", source);
        } else if (pattern->kind == BONE_PATTERN_WILDCARD) {
            snprintf(message, sizeof(message),
                "'_' is ambiguous because %s can fail with several error types; "
                "name each error type instead", source);
        } else {
            snprintf(message, sizeof(message),
                "this pattern could match more than one of the error types %s can fail "
                "with; name the error type to handle all of its errors", source);
        }
        bone_type_error(checker, "BONE-FAIL-007", pattern->span, message);
    }
    bone_type_pattern_poison(checker, pattern_id, 0);
    return SIZE_MAX;
}

/* `try call` and `try call recover { arms }`. */
static BoneType bone_type_try(
    BoneTypeChecker *checker, BoneExprId try_id, const BoneExpr *expression, bool dropped
) {
    BoneExprId call_id = expression->as.try_expr.call;
    BoneExprId outer_operand = checker->try_operand;
    checker->try_call = call_id;
    checker->try_expression = try_id;
    checker->try_operand = try_id;
    BoneType call_type = bone_type_expression_expected(
        checker, call_id, checker->contextual_expected);
    checker->try_call = BONE_AST_NONE;
    checker->try_operand = outer_operand;
    BoneTypeList known = {0};
    BoneDefList pending = {0};
    bone_type_call_failure(checker, call_id, true, &known, &pending);
    /* One mistake is reported once: a call into a function whose own errors
       are in doubt is not judged, and passes the doubt on. */
    bool doubted = bone_type_call_doubted(checker, call_id);
    if (doubted) bone_type_failure_doubted(checker);
    if (!expression->as.try_expr.has_recover) {
        bone_type_failure_propagates(checker, &known, &pending);
        bone_type_list_free(&known);
        return call_type;
    }

    size_t arm_total = checker->syntax->match_arm_count;
    /* For each arm the index of its error type, and whether it is a row of
       the exhaustiveness analysis (a guarded arm is not). */
    size_t *arm_types = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*arm_types));
    BoneMatchArmId *arms = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*arms));
    BoneMatchArmId *deferred = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*deferred));
    BoneMatchCell *cells = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*cells));
    bool *mentioned = known.count == 0 ? NULL : calloc(known.count, sizeof(*mentioned));
    if ((arm_total != 0 && (arm_types == NULL || arms == NULL || deferred == NULL
                || cells == NULL))
        || (known.count != 0 && mentioned == NULL)) {
        checker->allocation_failed = true;
        free(arm_types);
        free(arms);
        free(deferred);
        free(cells);
        free(mentioned);
        bone_type_list_free(&known);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    bool resolvable = pending.count == 0 && !pending.overflow && known.count != 0
        && !doubted;
    /* A recover block that is itself rejected handles nothing reliably. */
    bool rejected = pending.count != 0 || pending.overflow;
    if (pending.count != 0 || pending.overflow) {
        bone_type_error(checker, "BONE-FAIL-010", expression->span,
            "the errors of this call are still being inferred, because the function "
            "it calls is in a recursive group without effects clauses; declare that "
            "function's effects to recover from it");
    }
    /*
     * An arm that names the call's result type takes the value of a call
     * that did not fail. With such an arm the block decides the type of the
     * whole expression: every arm produces one common type, as in `match`.
     * Without one the value of the expression is the call's, and so is the
     * type every arm produces.
     */
    BoneType context = checker->contextual_expected;
    bool takes_result = false;
    size_t scanned = 0;
    for (BoneMatchArmId scan = expression->as.try_expr.first_arm;
        resolvable && scan != BONE_AST_NONE && scan < arm_total && scanned++ < arm_total;
        scan = checker->syntax->match_arms[scan].next) {
        takes_result = takes_result || bone_type_pattern_names_type(
            checker, checker->syntax->match_arms[scan].pattern, call_type);
    }
    bool overflow_reported = false;
    bool result_taken = false;
    bool have_result = false;
    BoneType result = {.kind = BONE_TYPE_UNKNOWN};
    size_t deferred_count = 0;
    size_t arm_count = 0;
    BoneMatchArmId arm_id = expression->as.try_expr.first_arm;
    while (arm_id != BONE_AST_NONE) {
        const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
        size_t error_index = SIZE_MAX;
        bool result_arm = false;
        if (!resolvable) {
            bone_type_pattern_poison(checker, arm->pattern, 0);
        } else {
            error_index = bone_type_error_pattern(checker, arm->pattern,
                known.items, known.count, true, call_type, &result_arm);
            rejected = rejected || (error_index == SIZE_MAX && !result_arm);
        }
        arms[arm_count] = arm_id;
        arm_types[arm_count] = error_index;
        if (result_arm) {
            /* One arm takes every result, so it has no guard and no second. */
            if (result_taken) {
                bone_type_error(checker, "BONE-MATCH-001",
                    checker->syntax->patterns[arm->pattern].span,
                    "recover arm is structurally unreachable");
            } else if (arm->guard != BONE_AST_NONE) {
                bone_type_error(checker, "BONE-FAIL-012",
                    checker->syntax->expressions[arm->guard].span,
                    "the arm for the call's result cannot have a guard: it takes "
                    "every result");
                rejected = true;
            }
            result_taken = true;
        }
        if (error_index != SIZE_MAX) {
            /* The arm is reachable when it adds to the earlier unguarded
               arms for the same error type. */
            size_t row_count = 0;
            for (size_t previous = 0; previous < arm_count; ++previous) {
                const BoneMatchArm *earlier = &checker->syntax->match_arms[arms[previous]];
                if (arm_types[previous] != error_index || earlier->guard != BONE_AST_NONE) {
                    continue;
                }
                cells[row_count++].pattern
                    = checker->types->pattern_type_tests[earlier->pattern]
                    ? BONE_AST_NONE : earlier->pattern;
            }
            BoneMatchMatrix matrix = {cells, row_count, 1};
            bool overflow = false;
            bool useful = bone_type_arm_useful(checker, &matrix,
                checker->types->pattern_type_tests[arm->pattern]
                    ? BONE_AST_NONE : arm->pattern,
                &known.items[error_index], &overflow);
            if (overflow && !overflow_reported) {
                bone_type_error(checker, "BONE-MATCH-002",
                    checker->syntax->patterns[arm->pattern].span,
                    "nested match analysis exceeds the deterministic complexity limit");
                overflow_reported = true;
            } else if (!overflow && !useful) {
                bone_type_error(checker, "BONE-MATCH-001",
                    checker->syntax->patterns[arm->pattern].span,
                    "recover arm is structurally unreachable");
            }
            mentioned[error_index] = true;
        }
        if (arm->guard != BONE_AST_NONE) {
            const char *enclosing = checker->pure_context;
            checker->pure_context = "a guard";
            BoneType guard = bone_type_expression_expected(checker, arm->guard,
                (BoneType){.kind = BONE_TYPE_BOOL});
            checker->pure_context = enclosing;
            if (guard.kind != BONE_TYPE_BOOL && guard.kind != BONE_TYPE_ERROR) {
                bone_type_error(checker, "BONE-TYPE-003",
                    checker->syntax->expressions[arm->guard].span,
                    "recover guard must have exact type Bool");
            }
        }
        ++arm_count;
        arm_id = arm->next;
        if (dropped) {
            /* The arms of a `try` in statement position are too. */
            result = bone_type_dropped_branch(result,
                bone_type_statement(checker, arm->value), !have_result);
            have_result = true;
            continue;
        }
        if (!takes_result) {
            /* An arm yields the call's result, or leaves the function. */
            BoneType arm_type = bone_type_expression_expected(checker, arm->value, call_type);
            if (arm_type.kind != BONE_TYPE_NEVER && arm_type.kind != BONE_TYPE_ERROR
                && call_type.kind != BONE_TYPE_ERROR && call_type.kind != BONE_TYPE_UNKNOWN
                && !bone_type_assignable(checker, call_type, arm_type, arm->value)) {
                bone_type_error(checker, "BONE-FAIL-006", arm->span,
                    "a recover arm must produce a value of the call's result type "
                    "or leave the function");
            }
            continue;
        }
        /* As in `match`: an arm is expected to have the type the expression
           is expected to have, or else the type another arm produced, and an
           arm whose type depends on context waits for one that does not. */
        BoneType arm_expected = context;
        if (arm_expected.kind == BONE_TYPE_UNKNOWN && have_result
            && result.kind != BONE_TYPE_NEVER && result.kind != BONE_TYPE_ERROR) {
            arm_expected = result;
        }
        if (arm_expected.kind == BONE_TYPE_UNKNOWN
            && bone_type_expression_needs_context(checker, arm->value, 0)) {
            deferred[deferred_count++] = arms[arm_count - 1];
            continue;
        }
        BoneType arm_type = bone_type_expression_expected(checker, arm->value, arm_expected);
        if (!have_result || result.kind == BONE_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != BONE_TYPE_NEVER && arm_type.kind != BONE_TYPE_ERROR
            && result.kind != BONE_TYPE_ERROR && !bone_type_equal(result, arm_type)) {
            bone_type_error(checker, "BONE-FAIL-006", arm->span,
                "the arms of a recover block that takes the call's result must all "
                "produce the same type or leave the function");
            result = (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    for (size_t index = 0; index < deferred_count; ++index) {
        const BoneMatchArm *arm = &checker->syntax->match_arms[deferred[index]];
        BoneType arm_expected = have_result && result.kind != BONE_TYPE_NEVER
            && result.kind != BONE_TYPE_ERROR ? result : (BoneType){.kind = BONE_TYPE_UNKNOWN};
        BoneType arm_type = bone_type_expression_expected(checker, arm->value, arm_expected);
        if (!have_result || result.kind == BONE_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != BONE_TYPE_NEVER && arm_type.kind != BONE_TYPE_ERROR
            && result.kind != BONE_TYPE_ERROR && !bone_type_equal(result, arm_type)) {
            bone_type_error(checker, "BONE-FAIL-006", arm->span,
                "the arms of a recover block that takes the call's result must all "
                "produce the same type or leave the function");
            result = (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    /* The arms are exhaustive for every error type they mention; after a
       rejected arm the rows are incomplete, so that is not judged. */
    for (size_t error_index = 0; !rejected && error_index < known.count; ++error_index) {
        if (!mentioned[error_index]) continue;
        size_t row_count = 0;
        for (size_t index = 0; index < arm_count; ++index) {
            const BoneMatchArm *arm = &checker->syntax->match_arms[arms[index]];
            if (arm_types[index] != error_index || arm->guard != BONE_AST_NONE) continue;
            cells[row_count++].pattern
                = checker->types->pattern_type_tests[arm->pattern]
                ? BONE_AST_NONE : arm->pattern;
        }
        if (!bone_type_maybe_finitely_inhabited(checker, known.items[error_index])) continue;
        BoneMatchMatrix matrix = {cells, row_count, 1};
        BoneMatchCell wildcard = {BONE_AST_NONE};
        size_t steps = 0;
        bool overflow = false;
        bool missing = bone_type_match_useful(checker, &matrix, &wildcard,
            &known.items[error_index], 0, &steps, &overflow);
        if (overflow && !overflow_reported) {
            bone_type_error(checker, "BONE-MATCH-002", expression->span,
                "nested match analysis exceeds the deterministic complexity limit");
            overflow_reported = true;
        } else if (!overflow && missing) {
            bone_type_error_named(checker, "BONE-FAIL-005", expression->span,
                "recover arms are not exhaustive for the error type ",
                known.items[error_index], "");
            rejected = true;
        }
    }
    if (rejected) bone_type_failure_doubted(checker);
    /* What no arm mentions propagates. */
    BoneTypeList propagated = {0};
    for (size_t error_index = 0; !rejected && error_index < known.count; ++error_index) {
        if (!mentioned[error_index]) {
            bone_type_list_add(checker, &propagated, known.items[error_index], NULL);
        }
    }
    bone_type_failure_propagates(checker, &propagated, NULL);
    checker->types->expression_errors[try_id]
        = bone_type_store_errors(checker, propagated.items, propagated.count);
    bone_type_list_free(&propagated);
    free(arm_types);
    free(arms);
    free(deferred);
    free(cells);
    free(mentioned);
    bone_type_list_free(&known);
    /* Without an arm that takes it, the call's result is one more branch. */
    if (dropped && !takes_result) {
        return bone_type_dropped_branch(result, call_type, !have_result);
    }
    if (dropped) return result;
    if (!takes_result) return call_type;
    return have_result ? result : (BoneType){.kind = BONE_TYPE_ERROR};
}

static bool bone_type_expression_is_definition_head(
    const BoneTypeChecker *checker,
    BoneExprId expression,
    BoneDefId definition
) {
    while (expression < checker->syntax->expression_count
        && checker->syntax->expressions[expression].kind == BONE_EXPR_TYPE_APPLICATION) {
        expression = checker->syntax->expressions[expression].as.type_application.base;
    }
    if (expression >= checker->hir->resolution_count) return false;
    BoneResolution resolution = checker->hir->resolutions[expression];
    return resolution.kind == BONE_RESOLUTION_DEFINITION
        && resolution.target == definition;
}

static bool bone_type_field_ordinal(
    const BoneTypeChecker *checker,
    BoneSpan span,
    size_t *ordinal
) {
    if (span.start >= span.end || span.end > checker->source->length) return false;
    if (span.end - span.start > 1 && checker->source->text[span.start] == '0') return false;
    size_t value = 0;
    for (size_t index = span.start; index < span.end; ++index) {
        unsigned char byte = (unsigned char)checker->source->text[index];
        if (byte < '0' || byte > '9') return false;
        size_t digit = (size_t)(byte - '0');
        if (value > (SIZE_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *ordinal = value;
    return true;
}

static BoneType bone_type_tuple_expression(
    BoneTypeChecker *checker,
    const BoneExpr *expression
) {
    const BoneType *expected_elements = NULL;
    BoneType expected_copy[16];
    size_t expected_count = 0;
    const BoneTypeApplication *expected = bone_type_application(
        checker->types, checker->contextual_expected);
    if (expected == NULL || expected->constructor != BONE_TYPE_CONSTRUCTOR_TUPLE
        || !bone_type_application_arguments(checker->types,
            checker->contextual_expected, &expected_elements, &expected_count)) {
        expected_elements = NULL;
        expected_count = 0;
    } else {
        memcpy(expected_copy, expected_elements, expected_count * sizeof(*expected_copy));
        expected_elements = expected_copy;
    }
    size_t count = 0;
    BoneArgumentId element = expression->as.tuple.first_element;
    while (element != BONE_AST_NONE) {
        ++count;
        element = checker->syntax->arguments[element].next;
    }
    BoneType *elements = malloc(count * sizeof(*elements));
    if (elements == NULL) {
        checker->allocation_failed = true;
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    element = expression->as.tuple.first_element;
    bool valid = true;
    for (size_t index = 0; index < count; ++index) {
        const BoneArgument *entry = &checker->syntax->arguments[element];
        elements[index] = expected_elements != NULL && expected_count == count
                && bone_type_context_available(checker, expected_elements[index], 0)
            ? bone_type_expression_expected(checker, entry->value, expected_elements[index])
            : bone_type_expression(checker, entry->value);
        /* A generic function has no one type to be a value of. */
        if (elements[index].kind == BONE_TYPE_FUNCTION
            && elements[index].definition < checker->syntax->item_count
            && (bone_type_parameter_count(checker, elements[index].definition) != 0
                || checker->syntax->items[elements[index].definition].first_effect_parameter
                    != BONE_AST_NONE)) {
            bone_type_error(checker, "BONE-TYPE-020",
                checker->syntax->expressions[entry->value].span,
                "a generic function is not a value: call it, or wrap the call in "
                "a function with concrete types");
            elements[index] = (BoneType){.kind = BONE_TYPE_ERROR};
        }
        valid = valid && elements[index].kind != BONE_TYPE_ERROR;
        element = entry->next;
    }
    if (!valid) {
        free(elements);
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    return bone_type_intern_application(checker, BONE_TYPE_CONSTRUCTOR_TUPLE,
        BONE_AST_NONE, elements, count);
}

/*
 * `[a, b]` or `[k: v]`. The element types are those of the expected type when
 * it is a list or a map; otherwise the first element, or the first entry,
 * fixes them, and every other element must have them too. An empty literal
 * needs an expected type.
 */
/*
 * A list literal where Bytes is expected: each element is an Int64, and one
 * that is a literal must be a byte (BONE-TYPE-041); the others are checked
 * when the program runs.
 */
static BoneType bone_type_bytes_literal(BoneTypeChecker *checker, const BoneExpr *expression) {
    const BoneSyntaxTree *syntax = checker->syntax;
    const BoneType int64 = {.kind = BONE_TYPE_INT64};
    bool valid = true;
    size_t traversed = 0;
    for (BoneArgumentId element = expression->as.collection.first_element;
        element != BONE_AST_NONE && element < syntax->argument_count
            && traversed++ < syntax->argument_count;
        element = syntax->arguments[element].next) {
        BoneExprId value = syntax->arguments[element].value;
        BoneType actual = bone_type_expression_expected(checker, value, int64);
        if (actual.kind == BONE_TYPE_ERROR || actual.kind == BONE_TYPE_UNKNOWN) {
            valid = false;
            continue;
        }
        if (actual.kind == BONE_TYPE_NEVER) continue;
        const BoneExpr *node = &syntax->expressions[value];
        int64_t constant = 0;
        bool literal = node->kind == BONE_EXPR_INTEGER
            ? bone_integer_literal_value(checker->source, node->as.literal, &constant)
            : node->kind == BONE_EXPR_UNARY
                && node->as.unary.operator_kind == BONE_TOKEN_MINUS
                && node->as.unary.operand < syntax->expression_count
                && syntax->expressions[node->as.unary.operand].kind == BONE_EXPR_INTEGER
                && bone_negated_integer_literal_value(checker->source, node->span,
                    syntax->expressions[node->as.unary.operand].span, &constant);
        if (!bone_type_equal(actual, int64)) {
            bone_type_error_named(checker, "BONE-TYPE-041", node->span,
                "a byte is an Int64 from 0 to 255, but this element has type ", actual, "");
            valid = false;
        } else if (literal && node->kind == BONE_EXPR_INTEGER && constant >= 128
            && checker->source->text[node->as.literal.start] == '\'') {
            /* Its code point is not the byte its UTF-8 encoding begins with. */
            char message[128];
            (void)snprintf(message, sizeof(message),
                "a character literal is a code point, %lld, not a byte; "
                "write to_bytes with a text for its UTF-8 bytes", (long long)constant);
            bone_type_error(checker, "BONE-TYPE-041", node->span, message);
            valid = false;
        } else if (literal && (constant < 0 || constant > 255)) {
            char message[64];
            (void)snprintf(message, sizeof(message), "%lld is not a byte (0 to 255)",
                (long long)constant);
            bone_type_error(checker, "BONE-TYPE-041", node->span, message);
            valid = false;
        }
    }
    return valid ? (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = checker->bytes_definition}
        : (BoneType){.kind = BONE_TYPE_ERROR};
}

static BoneType bone_type_collection(BoneTypeChecker *checker, const BoneExpr *expression) {
    bool is_map = expression->as.collection.is_map;
    if (!is_map && bone_type_is_bytes(checker, checker->contextual_expected)) {
        return bone_type_bytes_literal(checker, expression);
    }
    BoneType parts[2] = {{.kind = BONE_TYPE_UNKNOWN}, {.kind = BONE_TYPE_UNKNOWN}};
    size_t part_count = is_map ? 2 : 1;
    if ((is_map ? checker->map_definition : checker->list_definition) == BONE_AST_NONE) {
        bone_type_arguments(checker, expression->as.collection.first_element);
        bone_type_error(checker, "BONE-TYPE-035", expression->span,
            "lists and maps need the standard prelude, which this compilation lacks");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    bool expected = is_map
        ? bone_type_map_entry(checker, checker->contextual_expected, &parts[0], &parts[1])
        : bone_type_list_element(checker, checker->contextual_expected, &parts[0]);
    if (expected) {
        expected = bone_type_context_available(checker, parts[0], 0)
            && (!is_map || bone_type_context_available(checker, parts[1], 0));
    }
    if (!expected) parts[0] = parts[1] = (BoneType){.kind = BONE_TYPE_UNKNOWN};
    bool valid = true;
    size_t position = 0;
    size_t traversed = 0;
    /* Without an expected type, the first element whose own type does not
       depend on context fixes it, so `[[], [1]]` is a list of lists of Int64
       as `[[1], []]` is. Elements are still evaluated in written order. */
    for (BoneArgumentId element = expression->as.collection.first_element;
        !expected && element != BONE_AST_NONE && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count;
        element = checker->syntax->arguments[element].next, ++position) {
        BoneExprId value = checker->syntax->arguments[element].value;
        BoneType *part = &parts[position % part_count];
        if (part->kind != BONE_TYPE_UNKNOWN
            || bone_type_expression_needs_context(checker, value, 0)) continue;
        BoneType actual = bone_type_expression(checker, value);
        if (actual.kind != BONE_TYPE_ERROR && actual.kind != BONE_TYPE_NEVER) *part = actual;
    }
    position = 0;
    traversed = 0;
    for (BoneArgumentId element = expression->as.collection.first_element;
        element != BONE_AST_NONE && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count;
        element = checker->syntax->arguments[element].next, ++position) {
        BoneExprId value = checker->syntax->arguments[element].value;
        BoneType *part = &parts[position % part_count];
        BoneType actual = bone_type_expression_expected(checker, value, *part);
        if (actual.kind == BONE_TYPE_ERROR || actual.kind == BONE_TYPE_UNKNOWN) {
            valid = false;
        } else if (actual.kind == BONE_TYPE_NEVER) {
            /* An element that does not complete fixes nothing. */
        } else if (part->kind == BONE_TYPE_UNKNOWN) {
            *part = actual;
        } else if (!bone_type_assignable(checker, *part, actual, value)) {
            bone_type_error_named(checker, "BONE-TYPE-035",
                checker->syntax->expressions[value].span,
                is_map ? "the keys of a map have one type and its values have one "
                        "type, but this one does not have type "
                    : "the elements of a list have one type, but this one does not "
                        "have type ",
                *part, "");
            valid = false;
        }
    }
    if (!valid) return (BoneType){.kind = BONE_TYPE_ERROR};
    BoneType other[2];
    if (expression->as.collection.first_element == BONE_AST_NONE && (is_map
            ? bone_type_list_element(checker, checker->contextual_expected, &other[0])
            : bone_type_map_entry(checker, checker->contextual_expected, &other[0],
                &other[1]))) {
        bone_type_error(checker, "BONE-TYPE-035", expression->span,
            is_map ? "'[:]' is the empty map, but a list is expected here: write '[]'"
                : "'[]' is the empty list, but a map is expected here: write '[:]'");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    for (size_t index = 0; index < part_count; ++index) {
        if (parts[index].kind == BONE_TYPE_UNKNOWN) {
            bone_type_error(checker, "BONE-TYPE-035", expression->span,
                is_map ? "the types of this map's keys and values are unknown: say "
                        "them where the map is used, as in "
                        "'let name: Map<Text, Int64> = [:]'"
                    : "the type of this list's elements is unknown: say it where the "
                        "list is used, as in 'let name: List<Int64> = []'");
            return (BoneType){.kind = BONE_TYPE_ERROR};
        }
    }
    if (!bone_type_arguments_are_data(checker, parts, part_count, expression->span)) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    return bone_type_collection_of(checker, parts[0], is_map ? &parts[1] : NULL);
}

/* `base[index]`: an element of a list, by position, or the value a map holds
   for a key. */
static BoneType bone_type_index(BoneTypeChecker *checker, const BoneExpr *expression) {
    BoneType base = bone_type_expression(checker, expression->as.binary.left);
    BoneType key = {.kind = BONE_TYPE_INT64};
    BoneType value = {.kind = BONE_TYPE_ERROR};
    bool list = bone_type_list_element(checker, base, &value);
    if (!list && bone_type_is_bytes(checker, base)) {
        list = true;
        value = (BoneType){.kind = BONE_TYPE_INT64};
    }
    bool indexable = list || bone_type_map_entry(checker, base, &key, &value);
    BoneType index = indexable
        ? bone_type_expression_expected(checker, expression->as.binary.right, key)
        : bone_type_expression(checker, expression->as.binary.right);
    if (base.kind == BONE_TYPE_ERROR || base.kind == BONE_TYPE_UNKNOWN) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (!indexable) {
        bone_type_error_named(checker, "BONE-TYPE-036", expression->span,
            "only a list, a map or bytes can be indexed, but this value has type ", base, "");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (index.kind == BONE_TYPE_ERROR || index.kind == BONE_TYPE_UNKNOWN) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (index.kind != BONE_TYPE_NEVER
        && !bone_type_assignable(checker, key, index, expression->as.binary.right)) {
        bone_type_error_named(checker, "BONE-TYPE-036",
            checker->syntax->expressions[expression->as.binary.right].span,
            list ? "a list or bytes is indexed by position, which has type "
                : "this map is indexed by its keys, which have type ",
            key, "");
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    return value;
}

/*
 * A `for` loop or a quantifier: `pattern in source { body }`. What is gone
 * through is a list, bytes, a map or a range between two Int64 values and
 * nothing else, which is what makes the number of iterations finite and known
 * before the first one. The pattern matches every element: an element of a
 * list or range, a byte as an Int64 from 0 to 255, or for a map the pair
 * `(key, value)`; the names it binds are immutable.
 */
static BoneType bone_type_iteration(BoneTypeChecker *checker, const BoneExpr *expression) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneIterationKind kind = expression->as.iteration.kind;
    bool loop = kind == BONE_ITERATION_FOR;
    const char *what = loop ? "a 'for' loop" : "a quantifier";
    BoneType source = bone_type_expression(checker, expression->as.iteration.source);
    BoneType element = {.kind = BONE_TYPE_ERROR};
    BoneType key = {.kind = BONE_TYPE_ERROR};
    BoneType value = {.kind = BONE_TYPE_ERROR};
    bool map = false;
    char message[200];
    if (expression->as.iteration.range_end != BONE_AST_NONE) {
        BoneType end = bone_type_expression(checker, expression->as.iteration.range_end);
        if ((source.kind != BONE_TYPE_INT64 && source.kind != BONE_TYPE_ERROR
                && source.kind != BONE_TYPE_UNKNOWN)
            || (end.kind != BONE_TYPE_INT64 && end.kind != BONE_TYPE_ERROR
                && end.kind != BONE_TYPE_UNKNOWN)) {
            bone_type_error(checker, "BONE-TYPE-037",
                (BoneSpan){syntax->expressions[expression->as.iteration.source].span.start,
                    syntax->expressions[expression->as.iteration.range_end].span.end},
                "the two bounds of a range 'a .. b' have type Int64");
        } else if (source.kind == BONE_TYPE_INT64 && end.kind == BONE_TYPE_INT64) {
            element = (BoneType){.kind = BONE_TYPE_INT64};
        }
    } else if (bone_type_list_element(checker, source, &element)) {
        /* The element type is set. */
    } else if (bone_type_is_bytes(checker, source)) {
        element = (BoneType){.kind = BONE_TYPE_INT64};
    } else if (bone_type_map_entry(checker, source, &key, &value)) {
        map = true;
        BoneType *entry = malloc(2 * sizeof(*entry));
        if (entry == NULL) {
            checker->allocation_failed = true;
        } else {
            entry[0] = key;
            entry[1] = value;
            element = bone_type_intern_application(
                checker, BONE_TYPE_CONSTRUCTOR_TUPLE, BONE_AST_NONE, entry, 2);
        }
    } else if (source.kind != BONE_TYPE_ERROR && source.kind != BONE_TYPE_UNKNOWN) {
        (void)snprintf(message, sizeof(message),
            "%s goes through a list, bytes, a map or a range 'a .. b', "
            "but this value has type ", what);
        bone_type_error_named(checker, "BONE-TYPE-037",
            syntax->expressions[expression->as.iteration.source].span, message, source,
            source.kind == BONE_TYPE_TEXT
                ? "; go through to_bytes(text) or code_points(text)" : "");
    }

    /* The pattern cannot fail to match, so the body runs once per element:
       an element of a list or range, or the pair `(key, value)` of a map
       entry, which is named by a tuple pattern of two parts. */
    BonePatternId pattern_id = expression->as.iteration.pattern;
    const BonePattern *pattern = &syntax->patterns[pattern_id];
    if (map && element.kind != BONE_TYPE_ERROR
        && (pattern->kind != BONE_PATTERN_TUPLE
            || bone_type_pattern_child_count(checker, pattern_id) != 2)) {
        bone_type_error(checker, "BONE-TYPE-037", pattern->span,
            "an entry of a map is named by a pair of patterns, '(key, value)'; "
            "either may be '_'");
        element = (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (bone_type_pattern_coverage(checker, pattern_id, element) == BONE_COVERAGE_PART) {
        (void)snprintf(message, sizeof(message),
            "%s visits every element, so its pattern must match every one; "
            "test the element in the body instead", what);
        bone_type_error(checker, "BONE-MATCH-004", pattern->span, message);
    }

    BoneTypeLoopFrame outer_frame = {0};
    bool framed = loop && checker->loop_overflow == 0 && checker->loop_count < 256;
    if (framed) {
        checker->loops[checker->loop_count++] = (BoneTypeLoopFrame){0};
    } else if (loop) {
        ++checker->loop_overflow;
        bone_type_error(checker, "BONE-TYPE-007", expression->span,
            "nested loops exceed the limit of 256");
    } else if (checker->loop_count != 0) {
        /* `break` and `continue` in a quantifier's body do not parse, so
           nothing it holds can reach the loop around it. */
        outer_frame = checker->loops[checker->loop_count - 1];
    }
    const char *enclosing_context = checker->pure_context;
    if (!loop) checker->pure_context = "the body of a quantifier";
    BoneType expected_body = loop ? (BoneType){.kind = BONE_TYPE_UNKNOWN}
        : kind == BONE_ITERATION_SUM ? (BoneType){.kind = BONE_TYPE_INT64}
        : (BoneType){.kind = BONE_TYPE_BOOL};
    BoneType body = loop ? bone_type_statement(checker, expression->as.iteration.body)
        : bone_type_expression_expected(checker, expression->as.iteration.body,
            expected_body);
    checker->pure_context = enclosing_context;
    if (framed) --checker->loop_count;
    else if (loop) --checker->loop_overflow;
    else if (checker->loop_count != 0) checker->loops[checker->loop_count - 1] = outer_frame;

    if (loop) return (BoneType){.kind = BONE_TYPE_UNIT};
    if (body.kind != expected_body.kind && body.kind != BONE_TYPE_ERROR) {
        bone_type_error(checker, "BONE-TYPE-037",
            syntax->expressions[expression->as.iteration.body].span,
            kind == BONE_ITERATION_SUM
                ? "the body of 'sum' is the Int64 value to add for each element"
                : "the body of 'all', 'any' and 'count' is a condition of type Bool");
    }
    return kind == BONE_ITERATION_ALL || kind == BONE_ITERATION_ANY
        ? (BoneType){.kind = BONE_TYPE_BOOL} : (BoneType){.kind = BONE_TYPE_INT64};
}


/* Whether a value of the type is, or holds, a capability or a bound capability
   operation: what a lambda cannot capture, take or return. */
static bool bone_type_holds_authority(BoneTypeChecker *checker, BoneType type) {
    if (type.kind == BONE_TYPE_SELF || type.kind == BONE_TYPE_CAPABILITY_OPERATION
        || type.kind == BONE_TYPE_TRAIT_METHOD) return true;
    if (type.kind == BONE_TYPE_FUNCTION || type.kind == BONE_TYPE_FUNCTION_SIGNATURE
        || type.kind == BONE_TYPE_ERROR) return false;
    BoneType expanded[256] = {0};
    return bone_type_representation_has_capability(checker, type, 0, expanded, false, true);
}

/*
 * A lambda: its body is checked where it is written, as the body of a
 * function of its own, after the names it captures have taken the types of
 * what they copy. Its value is a function value of its own definition, like
 * a named function's, so that its effects, inferred later, are its own.
 */
static BoneType bone_type_expression_contextual(
    BoneTypeChecker *checker, BoneExprId expression_id
);
static BoneType bone_type_lambda(BoneTypeChecker *checker, size_t item_index) {
    const BoneSyntaxTree *syntax = checker->syntax;
    if (item_index >= syntax->item_count || !syntax->items[item_index].is_lambda) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    const BoneSyntaxItem *item = &syntax->items[item_index];
    const BoneHirModule *hir = checker->hir;
    bool valid = true;
    for (size_t index = 0; index < hir->capture_count; ++index) {
        const BoneHirCapture *capture = &hir->captures[index];
        if (capture->lambda != item_index) continue;
        BoneType type = checker->types->locals[capture->outer];
        checker->types->locals[capture->inner] = type;
        if (bone_type_holds_authority(checker, type)
            || checker->types->local_capability_origins[capture->outer]
                != BONE_PROVENANCE_NONE
            || checker->types->local_operation_origins[capture->outer]
                != BONE_PROVENANCE_NONE) {
            bone_type_error_named(checker, "BONE-TYPE-042", hir->locals[capture->inner].name,
                "a lambda cannot capture a capability or a value that holds one, but this "
                "name has type ", type, "");
            checker->types->locals[capture->inner] = (BoneType){.kind = BONE_TYPE_ERROR};
            valid = false;
        }
    }
    for (BoneParameterId parameter = item->first_parameter; parameter != BONE_AST_NONE;
        parameter = syntax->parameters[parameter].next) {
        BoneType type = bone_type_from_id(checker, syntax->parameters[parameter].type_id);
        if (bone_type_holds_authority(checker, type)) {
            bone_type_error_named(checker, "BONE-TYPE-042", syntax->parameters[parameter].name,
                "a lambda cannot take a capability or a value that holds one, but this "
                "parameter has type ", type, "");
            valid = false;
        }
    }
    BoneType result = checker->types->definitions[item_index];
    if (bone_type_holds_authority(checker, result)) {
        bone_type_error_named(checker, "BONE-TYPE-042", item->return_type,
            "a lambda cannot return a capability or a value that holds one, but its result "
            "type is ", result, "");
        valid = false;
    }
    /* The body is a function body of its own: what the code around it is
       in (a loop, a `try`, a contract) does not reach into it. */
    BoneDefId definition = checker->current_definition;
    BoneCapabilityMemberId member = checker->current_member;
    BoneTraitMethodId trait_method = checker->current_trait_method;
    BoneType expected_return = checker->expected_return;
    BoneType contextual_self = checker->contextual_self;
    size_t loop_count = checker->loop_count;
    size_t loop_overflow = checker->loop_overflow;
    BoneExprId try_call = checker->try_call;
    BoneExprId try_expression = checker->try_expression;
    BoneExprId try_operand = checker->try_operand;
    BoneExprId callee_path = checker->callee_path;
    const char *pure_context = checker->pure_context;
    BoneExprId negation = checker->negation;
    bool in_contract = checker->in_contract;
    bool in_old = checker->in_old;
    size_t later_alternative = checker->later_alternative;
    BoneType contextual_expected = checker->contextual_expected;
    checker->current_definition = item_index;
    checker->current_member = BONE_AST_NONE;
    checker->current_trait_method = BONE_AST_NONE;
    checker->expected_return = result;
    checker->contextual_self = (BoneType){.kind = BONE_TYPE_UNKNOWN};
    checker->try_call = BONE_AST_NONE;
    checker->try_expression = BONE_AST_NONE;
    checker->try_operand = BONE_AST_NONE;
    checker->callee_path = BONE_AST_NONE;
    checker->pure_context = NULL;
    checker->negation = BONE_AST_NONE;
    checker->in_contract = false;
    checker->in_old = false;
    checker->later_alternative = 0;
    if (!item->has_effect_clause) {
        checker->function_error_states[item_index] = BONE_FUNCTION_ERRORS_INFERRING;
    }
    BoneType body = bone_type_body(checker, item->body, result);
    if (body.kind != BONE_TYPE_NEVER && !bone_type_assignable(checker, result, body, item->body)) {
        bone_type_error_mismatch(checker, syntax->expressions[item->body].span, "lambda body",
            result, body);
    }
    checker->function_error_states[item_index] = BONE_FUNCTION_ERRORS_KNOWN;
    checker->current_definition = definition;
    checker->current_member = member;
    checker->current_trait_method = trait_method;
    checker->expected_return = expected_return;
    checker->contextual_self = contextual_self;
    checker->loop_count = loop_count;
    checker->loop_overflow = loop_overflow;
    checker->try_call = try_call;
    checker->try_expression = try_expression;
    checker->try_operand = try_operand;
    checker->callee_path = callee_path;
    checker->pure_context = pure_context;
    checker->negation = negation;
    checker->in_contract = in_contract;
    checker->in_old = in_old;
    checker->later_alternative = later_alternative;
    checker->contextual_expected = contextual_expected;
    if (!valid) return (BoneType){.kind = BONE_TYPE_ERROR};
    return (BoneType){.kind = BONE_TYPE_FUNCTION, .definition = item_index};
}

static BoneType bone_type_expression_contextual(
    BoneTypeChecker *checker, BoneExprId expression_id
) {
    bool dropped = checker->statement_position;
    checker->statement_position = false;
    if (expression_id >= checker->syntax->expression_count) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (checker->checked_in[expression_id] == checker->checked_pass) {
        return checker->types->expressions[expression_id];
    }
    if (checker->depth >= 256) {
        if (!checker->depth_reported) {
            bone_type_error(
                checker,
                "BONE-TYPE-007",
                checker->syntax->expressions[expression_id].span,
                "expression structure exceeds the type-checking limit of 256"
            );
            checker->depth_reported = true;
        }
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }

    ++checker->depth;
    const BoneExpr *expression = &checker->syntax->expressions[expression_id];
    BoneType type = {.kind = BONE_TYPE_UNKNOWN};
    switch (expression->kind) {
        case BONE_EXPR_ERROR:
            type = (BoneType){.kind = BONE_TYPE_ERROR};
            break;
        case BONE_EXPR_INTEGER: {
            int64_t value;
            const BoneExpr *negation = checker->negation == BONE_AST_NONE ? NULL
                : &checker->syntax->expressions[checker->negation];
            if (!bone_integer_literal_value(checker->source, expression->as.literal, &value)
                && (negation == NULL || negation->as.unary.operand != expression_id
                    || !bone_negated_integer_literal_value(checker->source,
                        negation->span, expression->span, &value))) {
                bone_type_error(checker, "BONE-TYPE-029", expression->span,
                    "integer literal is out of range for Int64");
            }
            type = (BoneType){.kind = BONE_TYPE_INT64};
            break;
        }
        case BONE_EXPR_STRING:
            type = (BoneType){.kind = BONE_TYPE_TEXT};
            break;
        case BONE_EXPR_BOOL:
            type = (BoneType){.kind = BONE_TYPE_BOOL};
            break;
        case BONE_EXPR_UNIT:
            type = (BoneType){.kind = BONE_TYPE_UNIT};
            break;
        case BONE_EXPR_PATH: {
            BoneResolution resolution = checker->hir->resolutions[expression_id];
            if (resolution.kind == BONE_RESOLUTION_ERROR) {
                /* The resolver left only the name of a bare variant at the top
                   of an enclosing arm unresolved (see bone_resolver_arms). */
                bone_type_error(checker, "BONE-RESOLVE-002", expression->span,
                    "unresolved name: a bare name at the top of a match arm is a variant "
                    "and binds nothing; write '_' to match any value");
            } else if (resolution.kind == BONE_RESOLUTION_REFINEMENT_SELF) {
                type = bone_type_representation(checker->types, resolution.target)
                    ->representation;
            } else if (resolution.kind == BONE_RESOLUTION_LOCAL
                && resolution.target < checker->types->local_count) {
                type = checker->types->locals[resolution.target];
            } else if (resolution.kind == BONE_RESOLUTION_DEFINITION
                && resolution.target < checker->types->definition_count) {
                bool function
                    = checker->syntax->items[resolution.target].kind == BONE_ITEM_FUNCTION;
                if (function && expression_id != checker->callee_path
                    && (bone_type_overloaded(checker, resolution.target)
                        || checker->syntax->items[resolution.target].body
                            == BONE_AST_NONE)) {
                    bone_type_error(checker, "BONE-TYPE-034", expression->span,
                        "this function of the standard prelude is not a value: "
                        "it can only be called");
                    type = (BoneType){.kind = BONE_TYPE_ERROR};
                    break;
                }
                type = function
                    ? (BoneType){
                        .kind = BONE_TYPE_FUNCTION,
                        .definition = resolution.target,
                    }
                    : checker->types->definitions[resolution.target];
            }
            break;
        }
        case BONE_EXPR_UNARY: {
            BoneExprId enclosing_negation = checker->negation;
            checker->negation = expression->as.unary.operator_kind == BONE_TOKEN_MINUS
                ? expression_id : BONE_AST_NONE;
            BoneType operand = bone_type_expression(checker, expression->as.unary.operand);
            checker->negation = enclosing_negation;
            BoneType expected = expression->as.unary.operator_kind == BONE_TOKEN_BANG
                ? (BoneType){.kind = BONE_TYPE_BOOL}
                : (BoneType){.kind = BONE_TYPE_INT64};
            if (!bone_type_equal(operand, expected)) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-002",
                    expression->span,
                    "invalid operand type for unary operator"
                );
            }
            type = expected;
            break;
        }
        case BONE_EXPR_BINARY: {
            BoneTokenKind operator_kind = expression->as.binary.operator_kind;
            if (operator_kind == BONE_TOKEN_LEFT_BRACKET) {
                type = bone_type_index(checker, expression);
                break;
            }
            bool logical = operator_kind == BONE_TOKEN_AMP_AMP
                || operator_kind == BONE_TOKEN_PIPE_PIPE;
            bool equality = operator_kind == BONE_TOKEN_EQUAL_EQUAL
                || operator_kind == BONE_TOKEN_BANG_EQUAL;
            bool comparison = operator_kind == BONE_TOKEN_LESS
                || operator_kind == BONE_TOKEN_LESS_EQUAL
                || operator_kind == BONE_TOKEN_GREATER
                || operator_kind == BONE_TOKEN_GREATER_EQUAL;
            BoneType expected = logical
                ? (BoneType){.kind = BONE_TYPE_BOOL}
                : (BoneType){.kind = BONE_TYPE_INT64};
            /* Each operand of a comparison is the other's expected type; the
               one whose type does not depend on context is checked first. */
            /* The same holds for `+`, which joins two values of one type. */
            bool paired = equality || operator_kind == BONE_TOKEN_PLUS;
            /* A collection literal beside an operand that is none takes that
               operand's type as well, so `bytes + [0x0A]` joins two byte
               strings. */
            bool left_literal = checker->syntax->expressions[expression->as.binary.left].kind
                == BONE_EXPR_COLLECTION;
            bool right_literal = checker->syntax->expressions[expression->as.binary.right].kind
                == BONE_EXPR_COLLECTION;
            bool left_contextual = paired && (bone_type_expression_needs_context(
                checker, expression->as.binary.left, 0
            ) || (left_literal && !right_literal));
            bool right_contextual = paired && (bone_type_expression_needs_context(
                checker, expression->as.binary.right, 0
            ) || (right_literal && !left_literal));
            BoneType left;
            BoneType right;
            if (left_contextual && !right_contextual) {
                right = bone_type_expression(checker, expression->as.binary.right);
                left = bone_type_expression_expected(
                    checker, expression->as.binary.left, right
                );
            } else {
                left = bone_type_expression(checker, expression->as.binary.left);
                right = right_contextual
                    ? bone_type_expression_expected(
                        checker, expression->as.binary.right, left
                    )
                    : bone_type_expression(checker, expression->as.binary.right);
            }
            bool equal_types = bone_type_equal(left, right);
            /* `+` also joins two texts, and the ordering operators also
               compare two texts. */
            bool textual = (comparison || operator_kind == BONE_TOKEN_PLUS)
                && ((left.kind == BONE_TYPE_TEXT && right.kind == BONE_TYPE_TEXT)
                    || (bone_type_is_bytes(checker, left)
                        && bone_type_is_bytes(checker, right)));
            /* `+` also joins two lists of one element type. */
            textual = textual || (operator_kind == BONE_TOKEN_PLUS && equal_types
                && bone_type_joinable(checker, left));
            if (textual) expected = left;
            if ((equality && !equal_types)
                || (!equality
                    && (!bone_type_equal(left, expected) || !bone_type_equal(right, expected)))) {
                /* `text == 'a'` compares a text with a code point. */
                const BoneExpr *operands[2] = {
                    &checker->syntax->expressions[expression->as.binary.left],
                    &checker->syntax->expressions[expression->as.binary.right],
                };
                bool character = false;
                for (size_t side = 0; side < 2; ++side) {
                    character = character || (operands[side]->kind == BONE_EXPR_INTEGER
                        && checker->source->text[operands[side]->as.literal.start] == '\''
                        && (side == 0 ? right : left).kind == BONE_TYPE_TEXT);
                }
                bone_type_error(
                    checker,
                    "BONE-TYPE-002",
                    expression->span,
                    character ? "invalid operand types for binary operator: a character "
                        "literal is an Int64 code point, and a text is written in double quotes"
                        : "invalid operand types for binary operator"
                );
            } else if (equality && equal_types
                && left.kind != BONE_TYPE_ERROR && left.kind != BONE_TYPE_UNKNOWN
                && !bone_type_equality_supported(checker, left)
                && !checker->allocation_failed) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-027",
                    expression->span,
                    "capabilities and function values have no equality, nor do values that hold one"
                );
            }
            type = logical || equality || comparison
                ? (BoneType){.kind = BONE_TYPE_BOOL}
                : textual ? left : (BoneType){.kind = BONE_TYPE_INT64};
            break;
        }
        case BONE_EXPR_CALL: {
            /* Only the call a `try` is written before is covered by it. */
            BoneExprId covering_try = checker->try_call == expression_id
                ? checker->try_expression : BONE_AST_NONE;
            checker->try_call = BONE_AST_NONE;
            type = bone_type_call(checker, expression_id, expression);
            bone_type_record_failure_site(checker, expression_id, covering_try);
            if (covering_try == BONE_AST_NONE) {
                /* A failing call without `try` is reported when the sites are
                   settled; until it is marked, its function's errors are in
                   doubt. */
                BoneTypeList known = {0};
                BoneDefList pending = {0};
                bone_type_call_failure(checker, expression_id, false, &known, &pending);
                if (known.count != 0 || bone_type_call_doubted(checker, expression_id)) {
                    bone_type_failure_doubted(checker);
                }
                bone_type_list_free(&known);
            }
            break;
        }
        case BONE_EXPR_TRY:
            type = bone_type_try(checker, expression_id, expression, dropped);
            break;
        case BONE_EXPR_TUPLE:
            type = bone_type_tuple_expression(checker, expression);
            break;
        case BONE_EXPR_TYPE_APPLICATION:
            type = bone_type_expression_application(checker, expression);
            break;
        case BONE_EXPR_FIELD:
            {
                BoneType base = bone_type_expression(checker, expression->as.field.base);
                const BoneTypeApplication *base_application = bone_type_application(
                    checker->types, base);
                size_t ordinal = BONE_AST_NONE;
                bool numeric = bone_type_field_ordinal(
                    checker, expression->as.field.name, &ordinal);
                if (base_application != NULL
                    && base_application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE) {
                    const BoneType *elements = NULL;
                    size_t count = 0;
                    if (!numeric) {
                        /* A name that is not an index can only be a method
                           of an implementation for the tuple's type. */
                        BoneDefId trait;
                        BoneDefId implementation;
                        BoneTraitMethodId method = bone_type_resolve_method(
                            checker, base, expression->as.field.name,
                            &trait, &implementation
                        );
                        if (method != BONE_AST_NONE) {
                            type = (BoneType){BONE_TYPE_TRAIT_METHOD, method};
                            break;
                        }
                    }
                    if (!numeric || !bone_type_application_arguments(
                            checker->types, base, &elements, &count)) {
                        bone_type_error(checker, "BONE-TYPE-021", expression->as.field.name,
                            "tuple fields require a canonical numeric index");
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else if (ordinal >= count) {
                        bone_type_error(checker, "BONE-TYPE-021", expression->as.field.name,
                            "tuple projection index is out of range");
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else {
                        checker->types->tuple_projections[expression_id] = ordinal;
                        type = elements[ordinal];
                    }
                    break;
                }
                BoneDefId base_definition = bone_type_nominal_definition(checker, base);
                if (base_definition < checker->syntax->item_count
                    && checker->syntax->items[base_definition].kind == BONE_ITEM_RECORD) {
                    if (numeric) {
                        bone_type_error(checker, "BONE-TYPE-021", expression->as.field.name,
                            "record fields cannot use numeric tuple indices");
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                        break;
                    }
                    BoneFieldId field = bone_type_find_field(
                        checker,
                        base_definition,
                        expression->as.field.name
                    );
                    if (field == BONE_AST_NONE) {
                        BoneDefId trait;
                        BoneDefId implementation;
                        BoneTraitMethodId method = bone_type_resolve_method(
                            checker, base, expression->as.field.name,
                            &trait, &implementation
                        );
                        if (method == BONE_AST_NONE) {
                            bone_type_error(checker, "BONE-TYPE-021",
                                expression->as.field.name,
                                "no trait method candidate for receiver type");
                            type = (BoneType){.kind = BONE_TYPE_ERROR};
                        } else {
                            type = (BoneType){BONE_TYPE_TRAIT_METHOD, method};
                        }
                    } else {
                        checker->types->field_resolutions[expression_id] = field;
                        type = bone_type_member_template(
                            checker,
                            base,
                            bone_type_from_id(checker, checker->syntax->fields[field].type)
                        );
                    }
                } else if (base_definition < checker->syntax->item_count
                    && checker->syntax->items[base_definition].kind == BONE_ITEM_ENUM) {
                    bool enum_head = bone_type_expression_is_definition_head(
                        checker, expression->as.field.base, base_definition
                    );
                    if (!enum_head) {
                        BoneDefId trait;
                        BoneDefId implementation;
                        BoneTraitMethodId method = bone_type_resolve_method(
                            checker, base, expression->as.field.name,
                            &trait, &implementation
                        );
                        if (method == BONE_AST_NONE) {
                            bone_type_error(checker, "BONE-TYPE-021",
                                expression->as.field.name,
                                "no trait method candidate for receiver type");
                            type = (BoneType){.kind = BONE_TYPE_ERROR};
                        } else {
                            type = (BoneType){BONE_TYPE_TRAIT_METHOD, method};
                        }
                        break;
                    }
                    BoneVariantId variant = bone_type_find_variant(
                        checker,
                        base_definition,
                        expression->as.field.name
                    );
                    if (variant == BONE_AST_NONE) {
                        bone_type_error(
                            checker,
                            "BONE-TYPE-014",
                            expression->as.field.name,
                            "enum type has no variant with this name"
                        );
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else if (checker->syntax->variants[variant].first_field == BONE_AST_NONE) {
                        checker->types->variant_resolutions[expression_id] = variant;
                        BoneTypeArgumentInference inference;
                        if (!bone_type_inference_begin(checker, base, &inference)) {
                            type = (BoneType){.kind = BONE_TYPE_ERROR};
                        } else if (inference.arguments != NULL) {
                            type = bone_type_inference_finish(
                                checker, &inference, expression->span);
                            checker->types->expressions[expression->as.field.base] = type;
                        } else {
                            type = base;
                        }
                    } else if (expression_id != checker->callee_path) {
                        /* A variant with a payload can only be called. */
                        bone_type_error(checker, "BONE-TYPE-020", expression->span,
                            "an enum variant with a payload is not a value: call it, or wrap "
                            "the call in a lambda");
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else {
                        checker->types->variant_resolutions[expression_id] = variant;
                        type = bone_type_intern_variant_constructor(
                            checker,
                            variant,
                            base
                        );
                    }
                } else if (base.kind == BONE_TYPE_NOMINAL
                    && base.definition < checker->syntax->item_count
                    && checker->syntax->items[base.definition].kind == BONE_ITEM_CAPABILITY) {
                    BoneCapabilityMemberId member = bone_type_find_capability_member(
                        checker,
                        base.definition,
                        expression->as.field.name
                    );
                    if (member == BONE_AST_NONE) {
                        bone_type_error(
                            checker,
                            "BONE-TYPE-015",
                            expression->as.field.name,
                            "capability has no operation with this name"
                        );
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else {
                        type = (BoneType){
                            .kind = BONE_TYPE_CAPABILITY_OPERATION,
                            .definition = member,
                        };
                    }
                } else if (base.kind != BONE_TYPE_UNKNOWN && base.kind != BONE_TYPE_ERROR) {
                    BoneDefId trait;
                    BoneDefId implementation;
                    BoneTraitMethodId method = bone_type_resolve_method(
                        checker, base, expression->as.field.name, &trait, &implementation
                    );
                    /* `.value` reads the underlying value of a distinct or
                       refined value, unless the type has a trait method of
                       that name. */
                    const BoneTypeRepresentation *underlying
                        = method != BONE_AST_NONE || base_definition == BONE_AST_NONE
                            || base_definition >= checker->syntax->item_count
                            || checker->syntax->items[base_definition].kind != BONE_ITEM_TYPE
                            || !bone_type_span_text_equal(checker->source,
                                expression->as.field.name, "value")
                        ? NULL : bone_type_representation(checker->types, base_definition);
                    if (underlying != NULL) {
                        checker->types->value_projections[expression_id] = true;
                        type = base.kind == BONE_TYPE_APPLICATION
                            ? bone_type_member_template(
                                checker, base, underlying->representation)
                            : underlying->representation;
                        break;
                    }
                    if (method == BONE_AST_NONE) {
                        bone_type_error(checker, "BONE-TYPE-021", expression->span,
                            "no trait method candidate for receiver type");
                        type = (BoneType){.kind = BONE_TYPE_ERROR};
                    } else {
                        type = (BoneType){BONE_TYPE_TRAIT_METHOD, method};
                    }
                }
            }
            break;
        case BONE_EXPR_RECORD:
            type = bone_type_record(checker, expression);
            break;
        case BONE_EXPR_RECORD_UPDATE: {
            /* As for a call, a `try` covers the update alone. */
            BoneExprId covering_try = checker->try_call == expression_id
                ? checker->try_expression : BONE_AST_NONE;
            checker->try_call = BONE_AST_NONE;
            type = bone_type_record_update(checker, expression);
            if (covering_try != BONE_AST_NONE) {
                bone_type_record_failure_site(checker, expression_id, covering_try);
            }
            break;
        }
        case BONE_EXPR_IF: {
            BoneType condition = bone_type_expression(checker, expression->as.if_expr.condition);
            if (!bone_type_equal(condition, (BoneType){.kind = BONE_TYPE_BOOL})) {
                bone_type_error(
                    checker,
                    "BONE-TYPE-003",
                    checker->syntax->expressions[expression->as.if_expr.condition].span,
                    "if condition must have type Bool"
                );
            }
            /* The block of an `if` without `else` is in statement position,
               and so are both branches of an `if` that is. */
            BoneExprId else_id = expression->as.if_expr.else_branch;
            if (dropped || (else_id < checker->syntax->expression_count
                    && checker->syntax->expressions[else_id].span.start
                        == checker->syntax->expressions[else_id].span.end)) {
                BoneType then_type
                    = bone_type_statement(checker, expression->as.if_expr.then_branch);
                BoneType else_type = bone_type_statement(checker, else_id);
                type = bone_type_dropped_branch(then_type, else_type, false);
                break;
            }
            /* When nothing is expected of the `if`, each branch is expected
               to have the other's type; the one whose type does not depend on
               context is checked first. */
            BoneType branch_expected = checker->contextual_expected;
            BoneExprId first_branch = expression->as.if_expr.then_branch;
            BoneExprId second_branch = expression->as.if_expr.else_branch;
            bool swapped = branch_expected.kind == BONE_TYPE_UNKNOWN
                && bone_type_expression_needs_context(checker, first_branch, 0)
                && !bone_type_expression_needs_context(checker, second_branch, 0);
            if (swapped) {
                first_branch = expression->as.if_expr.else_branch;
                second_branch = expression->as.if_expr.then_branch;
            }
            BoneType first_type = bone_type_expression_expected(
                checker, first_branch, branch_expected);
            if (branch_expected.kind == BONE_TYPE_UNKNOWN
                && first_type.kind != BONE_TYPE_NEVER && first_type.kind != BONE_TYPE_ERROR) {
                branch_expected = first_type;
            }
            BoneType second_type = bone_type_expression_expected(
                checker, second_branch, branch_expected);
            BoneType then_type = swapped ? second_type : first_type;
            BoneType else_type = swapped ? first_type : second_type;
            if (then_type.kind == BONE_TYPE_NEVER) {
                type = else_type;
            } else if (else_type.kind == BONE_TYPE_NEVER) {
                type = then_type;
            } else if (!bone_type_equal(then_type, else_type)) {
                bone_type_error(checker, "BONE-TYPE-008", expression->span,
                    "if branches must produce the same type");
                type = (BoneType){.kind = BONE_TYPE_ERROR};
            } else {
                type = then_type.kind == BONE_TYPE_UNKNOWN ? else_type : then_type;
            }
            break;
        }
        case BONE_EXPR_MATCH:
            type = bone_type_match(checker, expression, dropped);
            break;
        case BONE_EXPR_BLOCK:
            type = bone_type_block(checker, expression, dropped);
            break;
        case BONE_EXPR_COLLECTION:
            type = bone_type_collection(checker, expression);
            break;
        case BONE_EXPR_ITERATION:
            type = bone_type_iteration(checker, expression);
            break;
        case BONE_EXPR_RESULT:
            if (!checker->in_contract || checker->contract_kind != BONE_CONTRACT_ENSURES) {
                bone_type_error(
                    checker,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "result is unavailable in this contract condition"
                );
                type = (BoneType){.kind = BONE_TYPE_ERROR};
            } else if (checker->in_old) {
                bone_type_error(
                    checker,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "old(result) is not a valid entry-state snapshot"
                );
                type = (BoneType){.kind = BONE_TYPE_ERROR};
            } else {
                type = checker->contract_result;
            }
            break;
        case BONE_EXPR_OLD: {
            if (!checker->in_contract || checker->contract_kind != BONE_CONTRACT_ENSURES) {
                bone_type_error(
                    checker,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "old is only available in postconditions"
                );
            }
            if (checker->in_old) {
                bone_type_error(
                    checker,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "nested old expressions are not allowed"
                );
            }
            bool previous = checker->in_old;
            checker->in_old = true;
            type = bone_type_expression(checker, expression->as.old_expression);
            checker->in_old = previous;
            break;
        }
        case BONE_EXPR_LAMBDA:
            type = bone_type_lambda(checker, expression->as.lambda_item);
            break;
    }
    --checker->depth;
    checker->checked_in[expression_id] = checker->checked_pass;
    checker->types->expressions[expression_id] = type;
    checker->types->expression_capability_origins[expression_id]
        = bone_type_expression_origin(checker, expression_id, type, true);
    checker->types->expression_operation_origins[expression_id]
        = bone_type_expression_origin(checker, expression_id, type, false);
    return type;
}

/*
 * The error of a `fails` guard line, `<error> when <condition>`: what would
 * follow `fail`. It is pure, reads the state `requires` sees, and has one of
 * the error types of its function. A function without an effects clause
 * gains the type, as it does from a `fail` in its body.
 */
static void bone_type_fails_guard(
    BoneTypeChecker *checker, const BoneContractCondition *condition
) {
    BoneFailureOwner owner = bone_type_failure_owner(checker);
    BoneType expected = {.kind = BONE_TYPE_UNKNOWN};
    if (owner.kind == BONE_FAILURE_OWNER_FUNCTION
        && !bone_type_failure_owner_inferred(checker, owner)
        && checker->function_error_lists[owner.index].count == 1) {
        expected = checker->function_error_lists[owner.index].items[0];
    } else if (owner.kind == BONE_FAILURE_OWNER_MEMBER
        && checker->types->member_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->member_errors[owner.index].offset];
    }
    checker->pure_context = "the error of a fails line";
    BoneType error = bone_type_expression_expected(checker, condition->error, expected);
    checker->pure_context = NULL;
    if (error.kind == BONE_TYPE_ERROR || error.kind == BONE_TYPE_UNKNOWN
        || error.kind == BONE_TYPE_NEVER) return;
    BoneSpan span = checker->syntax->expressions[condition->error].span;
    if (!bone_type_valid_error_type(checker, error)) {
        bone_type_error(checker, "BONE-FAIL-009", span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
    } else if (bone_type_failure_owner_inferred(checker, owner)) {
        bone_type_list_add(checker, &checker->function_error_lists[owner.index], error, NULL);
    } else if (!bone_type_failure_owner_declares(checker, owner, error)) {
        bone_type_error_named(checker, "BONE-FAIL-004", span,
            "the function does not declare this error: add fails<",
            error, "> to its effects");
    }
}

/*
 * The error a refined type names with `fails`: what `try Type(value)` fails
 * with when the predicate does not hold. It is pure and may read `self`.
 */
static void bone_type_refinement_error(
    BoneTypeChecker *checker, BoneDefId definition, const BoneContractCondition *condition
) {
    checker->pure_context = "the error of a refined type";
    BoneType error = bone_type_expression(checker, condition->error);
    checker->pure_context = NULL;
    if (error.kind == BONE_TYPE_ERROR || error.kind == BONE_TYPE_UNKNOWN
        || error.kind == BONE_TYPE_NEVER
        || definition >= checker->types->representation_count) return;
    if (!bone_type_valid_error_type(checker, error)) {
        bone_type_error(checker, "BONE-FAIL-009",
            checker->syntax->expressions[condition->error].span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
        return;
    }
    checker->types->representations[definition].error = error;
}

static void bone_type_contracts(
    BoneTypeChecker *checker,
    BoneContractClauseId clause_id,
    BoneType result
) {
    while (clause_id != BONE_AST_NONE) {
        const BoneContractClause *clause
            = &checker->syntax->contract_clauses[clause_id];
        bool owner_is_type = clause->owner_kind == BONE_CONTRACT_OWNER_TYPE;
        BoneContractConditionId condition_id = clause->first_condition;
        while (condition_id != BONE_AST_NONE) {
            const BoneContractCondition *condition
                = &checker->syntax->contract_conditions[condition_id];
            checker->in_contract = true;
            checker->in_old = false;
            checker->contract_kind = clause->kind;
            checker->contract_result = result;
            checker->expected_return = result;
            ++checker->checked_pass;
            if (condition->error != BONE_AST_NONE && owner_is_type) {
                bone_type_refinement_error(checker, clause->owner, condition);
            } else if (condition->error != BONE_AST_NONE) {
                bone_type_fails_guard(checker, condition);
            }
            /* A `fails` line without `when` has no predicate. */
            bool measure = clause->kind == BONE_CONTRACT_DECREASES;
            checker->pure_context = owner_is_type ? "a refinement predicate"
                : measure ? "a recursion measure" : "a contract predicate";
            BoneType predicate = condition->expression == BONE_AST_NONE
                ? (BoneType){.kind = BONE_TYPE_BOOL}
                : bone_type_expression(checker, condition->expression);
            checker->pure_context = NULL;
            if (measure) {
                if (predicate.kind != BONE_TYPE_INT64 && predicate.kind != BONE_TYPE_ERROR) {
                    bone_type_error(
                        checker,
                        "BONE-CONTRACT-001",
                        checker->syntax->expressions[condition->expression].span,
                        "decreases expression must have type Int64"
                    );
                }
            } else if (predicate.kind != BONE_TYPE_BOOL && predicate.kind != BONE_TYPE_ERROR) {
                bone_type_error(
                    checker,
                    "BONE-CONTRACT-001",
                    /* A `fails` line also spans its error. */
                    checker->syntax->expressions[condition->expression].span,
                    "contract predicate must have type Bool"
                );
            }
            checker->in_contract = false;
            condition_id = condition->next;
        }
        clause_id = clause->next;
    }
}

static bool bone_type_method_signature_equal(
    BoneTypeChecker *checker,
    const BoneTraitMethod *requirement,
    const BoneTraitMethod *method,
    BoneType target
) {
    BoneParameterId left = requirement->first_parameter;
    BoneParameterId right = method->first_parameter;
    while (left != BONE_AST_NONE && right != BONE_AST_NONE) {
        const BoneParameter *left_parameter = &checker->syntax->parameters[left];
        const BoneParameter *right_parameter = &checker->syntax->parameters[right];
        BoneType left_type = bone_type_replace_self(
            checker, bone_type_from_id(checker, left_parameter->type_id), target
        );
        BoneType right_type = bone_type_replace_self(
            checker, bone_type_from_id(checker, right_parameter->type_id), target
        );
        if (left_parameter->access != right_parameter->access
            || !bone_type_exact_equal(left_type, right_type)) return false;
        left = left_parameter->next;
        right = right_parameter->next;
    }
    BoneType left_result = bone_type_replace_self(
        checker, bone_type_from_id(checker, requirement->return_type_id), target
    );
    BoneType right_result = bone_type_replace_self(
        checker, bone_type_from_id(checker, method->return_type_id), target
    );
    return left == BONE_AST_NONE && right == BONE_AST_NONE
        && bone_type_exact_equal(left_result, right_result);
}

/*
 * An operation implements the interface's operation of its name when it
 * takes the same parameters, by position and mode (their names may differ),
 * and returns the same type.
 */
static bool bone_type_operation_signature_equal(
    BoneTypeChecker *checker,
    const BoneCapabilityMember *required,
    const BoneCapabilityMember *provided
) {
    BoneParameterId left = required->first_parameter;
    BoneParameterId right = provided->first_parameter;
    while (left != BONE_AST_NONE && right != BONE_AST_NONE) {
        const BoneParameter *expected = &checker->syntax->parameters[left];
        const BoneParameter *actual = &checker->syntax->parameters[right];
        if (expected->access != actual->access
            || !bone_type_exact_equal(bone_type_from_id(checker, expected->type_id),
                bone_type_from_id(checker, actual->type_id))) return false;
        left = expected->next;
        right = actual->next;
    }
    return left == BONE_AST_NONE && right == BONE_AST_NONE
        && required->result_authority_from_self == provided->result_authority_from_self
        && bone_type_exact_equal(bone_type_from_id(checker, required->return_type_id),
            bone_type_from_id(checker, provided->return_type_id));
}

/* A capability that names an interface provides each of its operations. */
static void bone_type_validate_capability_interface(BoneTypeChecker *checker, BoneDefId item) {
    BoneDefId interface = bone_type_capability_interface(checker, item);
    if (interface == BONE_AST_NONE) return;
    const BoneSyntaxItem *entry = &checker->syntax->items[item];
    if (!bone_type_capability_is_interface(checker, interface)) {
        bone_type_error(checker, "BONE-TYPE-023", entry->trait_name,
            "a capability implements an interface: a capability whose operations "
            "have no bodies");
        return;
    }
    for (BoneCapabilityMemberId member = checker->syntax->items[interface].first_member;
        member != BONE_AST_NONE; member = checker->syntax->capability_members[member].next) {
        const BoneCapabilityMember *required = &checker->syntax->capability_members[member];
        BoneCapabilityMemberId found
            = bone_type_find_capability_member(checker, item, required->name);
        if (found == BONE_AST_NONE) {
            bone_type_error(checker, "BONE-TYPE-023", entry->name,
                "capability is missing an operation of the interface it implements");
        } else if (!bone_type_operation_signature_equal(
            checker, required, &checker->syntax->capability_members[found])) {
            bone_type_error(checker, "BONE-TYPE-023",
                checker->syntax->capability_members[found].span,
                "operation signature does not match the interface's operation");
        }
    }
}

static void bone_type_validate_traits(BoneTypeChecker *checker) {
    for (BoneDefId item = 0; item < checker->syntax->item_count; ++item) {
        const BoneSyntaxItem *entry = &checker->syntax->items[item];
        if (entry->kind == BONE_ITEM_CAPABILITY) {
            bone_type_validate_capability_interface(checker, item);
            continue;
        }
        if (entry->kind != BONE_ITEM_TRAIT && entry->kind != BONE_ITEM_IMPLEMENTATION) continue;
        BoneTraitMethodId method = entry->first_trait_method;
        while (method != BONE_AST_NONE) {
            const BoneTraitMethod *current = &checker->syntax->trait_methods[method];
            BoneParameterId receiver = current->first_parameter;
            bool valid_receiver = receiver != BONE_AST_NONE
                && bone_type_span_equal(
                    checker->source, checker->syntax->parameters[receiver].name, "self"
                )
                && bone_type_from_id(
                    checker, checker->syntax->parameters[receiver].type_id
                ).kind == BONE_TYPE_SELF;
            if (!valid_receiver) {
                bone_type_error(checker, "BONE-TYPE-021", current->span,
                    "trait methods require first parameter 'self: Self'");
            }
            for (BoneTraitMethodId previous = entry->first_trait_method;
                previous != method;
                previous = checker->syntax->trait_methods[previous].next) {
                if (bone_type_name_equal(
                    checker->source,
                    checker->syntax->trait_methods[previous].name,
                    current->name
                )) {
                    bone_type_error(checker, "BONE-TYPE-023", current->name,
                        "method is declared more than once");
                    break;
                }
            }
            method = current->next;
        }
        if (entry->kind != BONE_ITEM_IMPLEMENTATION) continue;
        BoneResolution trait_resolution = checker->hir->trait_resolutions[item];
        if (trait_resolution.kind != BONE_RESOLUTION_DEFINITION) continue;
        BoneDefId trait = trait_resolution.target;
        BoneType target = checker->types->implementation_targets[item];
        /* Coherence: an implementation belongs to the package of its trait
           or of its type, so no two packages can implement one trait for one
           type. A builtin or prelude type belongs to no package. */
        BoneDefId owner = target.kind == BONE_TYPE_NOMINAL ? target.definition
            : target.kind == BONE_TYPE_APPLICATION
                ? checker->types->type_applications[target.definition].definition
                : BONE_AST_NONE;
        size_t package = bone_type_item_package(checker, item);
        if (target.kind != BONE_TYPE_ERROR && target.kind != BONE_TYPE_UNKNOWN
            && package != bone_type_item_package(checker, trait)
            && (owner >= checker->syntax->item_count
                || package != bone_type_item_package(checker, owner))) {
            bone_type_error(checker, "BONE-TYPE-040", entry->span,
                "implementation must be in the package that declares the trait "
                "or the one that declares the type");
        }
        for (BoneDefId previous = 0; previous < item; ++previous) {
            if (checker->syntax->items[previous].kind == BONE_ITEM_IMPLEMENTATION
                && checker->hir->trait_resolutions[previous].kind
                    == BONE_RESOLUTION_DEFINITION
                && checker->hir->trait_resolutions[previous].target == trait
                && bone_type_exact_equal(
                    checker->types->implementation_targets[previous], target
                )) {
                bone_type_error(checker, "BONE-TYPE-023", entry->span,
                    "duplicate coherent implementation for trait and target");
            }
        }
        BoneTraitMethodId requirement = checker->syntax->items[trait].first_trait_method;
        while (requirement != BONE_AST_NONE) {
            const BoneTraitMethod *required = &checker->syntax->trait_methods[requirement];
            BoneTraitMethodId found = bone_type_find_trait_method(checker, item, required->name);
            if (found == BONE_AST_NONE) {
                bone_type_error(checker, "BONE-TYPE-023", entry->span,
                    "implementation is missing a required trait method");
            } else if (!bone_type_method_signature_equal(
                checker, required, &checker->syntax->trait_methods[found], target
            )) {
                bone_type_error(checker, "BONE-TYPE-023",
                    checker->syntax->trait_methods[found].span,
                    "implementation method signature does not match its requirement");
            }
            requirement = required->next;
        }
        method = entry->first_trait_method;
        while (method != BONE_AST_NONE) {
            if (bone_type_find_trait_method(
                checker, trait, checker->syntax->trait_methods[method].name
            ) == BONE_AST_NONE) {
                bone_type_error(checker, "BONE-TYPE-023",
                    checker->syntax->trait_methods[method].name,
                    "implementation declares a method not present in the trait");
            }
            method = checker->syntax->trait_methods[method].next;
        }
    }
    /* Signature comparison above resolves result types only for methods that
       take part in an implementation.  Resolve the rest so a trait without an
       implementation still reaches IR lowering with declared result types. */
    for (BoneDefId item = 0; item < checker->syntax->item_count; ++item) {
        const BoneSyntaxItem *entry = &checker->syntax->items[item];
        if (entry->kind != BONE_ITEM_TRAIT && entry->kind != BONE_ITEM_IMPLEMENTATION) continue;
        BoneTraitMethodId method = entry->first_trait_method;
        while (method != BONE_AST_NONE) {
            (void)bone_type_from_id(
                checker, checker->syntax->trait_methods[method].return_type_id);
            method = checker->syntax->trait_methods[method].next;
        }
    }
}

/* Allocates the failure tables and records every declared error set. */
static bool bone_type_failure_prepare(BoneTypeChecker *checker) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneTypeTable *types = checker->types;
    size_t item_count = syntax->item_count;
    if (!bone_resource_charge_arena(item_count) || !bone_resource_charge_arena(item_count)
        || !bone_resource_charge_arena(syntax->capability_member_count)
        || !bone_resource_charge_arena(syntax->trait_method_count)
        || !bone_resource_charge_arena(syntax->expression_count)
        || !bone_resource_charge_arena(syntax->pattern_count)
        || !bone_resource_charge_arena(syntax->pattern_count)) return false;
    checker->function_error_lists = calloc(item_count, sizeof(*checker->function_error_lists));
    checker->function_error_states = calloc(item_count, 1);
    checker->function_error_doubts = calloc(item_count, 1);
    types->function_errors = calloc(item_count, sizeof(*types->function_errors));
    types->member_errors = calloc(
        syntax->capability_member_count, sizeof(*types->member_errors));
    types->trait_method_errors = calloc(
        syntax->trait_method_count, sizeof(*types->trait_method_errors));
    types->expression_errors = calloc(
        syntax->expression_count, sizeof(*types->expression_errors));
    types->pattern_type_tests = calloc(
        syntax->pattern_count, sizeof(*types->pattern_type_tests));
    types->pattern_results = calloc(
        syntax->pattern_count, sizeof(*types->pattern_results));
    if ((item_count != 0 && (checker->function_error_lists == NULL
                || checker->function_error_states == NULL
                || types->function_errors == NULL))
        || (syntax->capability_member_count != 0 && types->member_errors == NULL)
        || (syntax->trait_method_count != 0 && types->trait_method_errors == NULL)
        || (syntax->expression_count != 0 && types->expression_errors == NULL)
        || (syntax->pattern_count != 0 && (types->pattern_type_tests == NULL
                || types->pattern_results == NULL))) return false;
    types->function_error_count = item_count;
    types->member_error_count = syntax->capability_member_count;
    types->trait_method_error_count = syntax->trait_method_count;
    types->expression_error_count = syntax->expression_count;
    types->pattern_type_test_count = syntax->pattern_count;
    types->pattern_result_count = syntax->pattern_count;
    return true;
}

static void bone_type_declared_failures(BoneTypeChecker *checker) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneTypeTable *types = checker->types;
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &syntax->items[index];
        if (item->kind != BONE_ITEM_FUNCTION) {
            checker->function_error_states[index] = BONE_FUNCTION_ERRORS_KNOWN;
            continue;
        }
        checker->current_definition = index;
        bone_type_declared_errors(
            checker, item->first_effect, &checker->function_error_lists[index]);
        if (item->has_effect_clause) {
            checker->function_error_states[index] = BONE_FUNCTION_ERRORS_KNOWN;
        }
    }
    BoneTypeList declared = {0};
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        declared.count = 0;
        checker->current_definition = syntax->capability_members[member_id].owner_item;
        bone_type_declared_errors(
            checker, syntax->capability_members[member_id].first_effect, &declared);
        types->member_errors[member_id]
            = bone_type_store_errors(checker, declared.items, declared.count);
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        declared.count = 0;
        checker->current_definition = syntax->trait_methods[method_id].owner_item;
        bone_type_declared_errors(
            checker, syntax->trait_methods[method_id].first_effect, &declared);
        types->trait_method_errors[method_id]
            = bone_type_store_errors(checker, declared.items, declared.count);
    }
    bone_type_list_free(&declared);
}

static void bone_type_failure_release(BoneTypeChecker *checker) {
    for (size_t index = 0;
        checker->function_error_lists != NULL && index < checker->syntax->item_count;
        ++index) {
        bone_type_list_free(&checker->function_error_lists[index]);
    }
    free(checker->function_error_lists);
    free(checker->function_error_states);
    free(checker->function_error_doubts);
    free(checker->failure_edges);
    free(checker->failure_sites);
    free(checker->local_call_uses);
    free(checker->equality_active);
    free(checker->alternative_reached);
}

/* Resolves and checks the error patterns of a callable's `fails` clauses
   against the errors it can fail with. */
static void bone_type_fails_clauses(
    BoneTypeChecker *checker,
    BoneContractClauseId clause_id,
    const BoneType *errors,
    size_t error_count
) {
    size_t clauses = 0;
    while (clause_id != BONE_AST_NONE && clause_id < checker->syntax->contract_clause_count
        && clauses++ < checker->syntax->contract_clause_count) {
        const BoneContractClause *clause = &checker->syntax->contract_clauses[clause_id];
        size_t conditions = 0;
        for (BoneContractConditionId condition_id = clause->first_condition;
            clause->kind == BONE_CONTRACT_FAILS && condition_id != BONE_AST_NONE
                && condition_id < checker->syntax->contract_condition_count
                && conditions++ < checker->syntax->contract_condition_count;
            condition_id = checker->syntax->contract_conditions[condition_id].next) {
            BonePatternId pattern
                = checker->syntax->contract_conditions[condition_id].pattern;
            /* A guard line has an error expression instead, checked with the
               other contract expressions. */
            if (checker->syntax->contract_conditions[condition_id].error != BONE_AST_NONE) {
                continue;
            }
            if (error_count == 0) {
                bone_type_error(checker, "BONE-FAIL-007",
                    checker->syntax->patterns[pattern].span,
                    "this function cannot fail: its effects declare no fails<...>");
                bone_type_pattern_poison(checker, pattern, 0);
            } else {
                bone_type_error_pattern(checker, pattern, errors, error_count, false,
                    (BoneType){.kind = BONE_TYPE_UNKNOWN}, NULL);
            }
        }
        clause_id = clause->next;
    }
}

/* Appends the spellings of a set of error types to a message. */
static void bone_type_spell_errors(
    const BoneTypeChecker *checker, const BoneTypeList *errors, char *buffer, size_t size
) {
    size_t length = 0;
    buffer[0] = '\0';
    for (size_t index = 0; index < errors->count && length + 1 < size; ++index) {
        if (index != 0) {
            length += (size_t)snprintf(buffer + length, size - length, ", ");
            if (length + 1 >= size) break;
        }
        bone_type_spell(checker, errors->items[index], buffer + length, size - length, 0);
        length += strlen(buffer + length);
    }
}

/*
 * Runs once every body has been checked: completes the inferred errors of
 * recursive functions, stores every function's errors, and applies the rules
 * for `try` to each call.
 */
static void bone_type_settle_failures(BoneTypeChecker *checker) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneTypeTable *types = checker->types;
    /* errors(from) includes errors(to) for every recorded dependency. */
    bool changed = checker->failure_edge_count != 0;
    while (changed && !checker->allocation_failed) {
        changed = false;
        for (size_t index = 0; index < checker->failure_edge_count; ++index) {
            BoneFailureEdge edge = checker->failure_edges[index];
            const BoneTypeList *source = &checker->function_error_lists[edge.to];
            for (size_t error = 0; error < source->count; ++error) {
                bool added = false;
                if (!bone_type_list_add(checker, &checker->function_error_lists[edge.from],
                        source->items[error], &added)) break;
                changed = changed || added;
            }
        }
    }
    for (size_t index = 0; index < syntax->item_count; ++index) {
        checker->function_error_states[index] = BONE_FUNCTION_ERRORS_KNOWN;
        const BoneTypeList *errors = &checker->function_error_lists[index];
        types->function_errors[index]
            = bone_type_store_errors(checker, errors->items, errors->count);
    }
    for (size_t index = 0; index < checker->failure_site_count; ++index) {
        const BoneFailureSite *site = &checker->failure_sites[index];
        const BoneExpr *call = &syntax->expressions[site->call];
        BoneTypeList known = {0};
        BoneDefList pending = {0};
        bone_type_call_failure(checker, site->call,
            site->try_expression != BONE_AST_NONE, &known, &pending);
        types->expression_errors[site->call]
            = bone_type_store_errors(checker, known.items, known.count);
        const BoneExpr *try_expression = site->try_expression == BONE_AST_NONE
            ? NULL : &syntax->expressions[site->try_expression];
        char spelled[160];
        char message[400];
        bone_type_spell_errors(checker, &known, spelled, sizeof(spelled));
        bool update = call->kind == BONE_EXPR_RECORD_UPDATE;
        if (bone_type_call_doubted(checker, site->call)
            || (update && types->expressions[site->call].kind == BONE_TYPE_ERROR)) {
            /* Reported where the called function, or the update, goes wrong. */
        } else if (known.count == 0) {
            if (try_expression != NULL && update) {
                bone_type_error(checker, "BONE-FAIL-002",
                    (BoneSpan){try_expression->span.start, try_expression->span.start + 3},
                    "this record update cannot fail, so it must not be marked with 'try': "
                    "only an update of a refined type that names an error with 'fails' can");
            } else if (try_expression != NULL) {
                /* A callback with an open effect row fails with whatever the
                   row stands for; that is the enclosing function's own row. */
                BoneType callee = call->kind == BONE_EXPR_CALL
                    ? types->expressions[call->as.call.callee]
                    : (BoneType){.kind = BONE_TYPE_ERROR};
                bool open_row = callee.kind == BONE_TYPE_FUNCTION_SIGNATURE
                    && callee.definition < types->function_type_count
                    && types->function_types[callee.definition].effect_parameter
                        != BONE_AST_NONE;
                bone_type_error(checker, "BONE-FAIL-002",
                    (BoneSpan){try_expression->span.start, try_expression->span.start + 3},
                    open_row
                        ? "this call names no error type: what it can fail with is carried "
                            "by its effect-row parameter and propagates without 'try'"
                        : "this call cannot fail, so it must not be marked with 'try'");
            }
        } else if (site->owner.kind == BONE_FAILURE_OWNER_PURE) {
            snprintf(message, sizeof(message),
                "%s cannot fail, but this call can fail with %s",
                site->pure_context, spelled);
            bone_type_error(checker, "BONE-FAIL-008", call->span, message);
        } else if (try_expression == NULL && site->within_try != BONE_AST_NONE) {
            BoneExprId operand = syntax->expressions[site->within_try].as.try_expr.call;
            bool in_update = operand < syntax->expression_count
                && syntax->expressions[operand].kind == BONE_EXPR_RECORD_UPDATE;
            snprintf(message, sizeof(message),
                "this call can fail with %s: mark it with its own 'try'; the 'try' "
                "before %s covers only %s", spelled,
                in_update ? "the update" : "the call",
                in_update ? "the update, as in 'try (try load(id)) with { ... }'"
                    : "that call, not the calls among its operands");
            bone_type_error(checker, "BONE-FAIL-001", call->span, message);
        } else if (try_expression == NULL) {
            snprintf(message, sizeof(message),
                "this call can fail with %s: mark it with 'try'", spelled);
            bone_type_error(checker, "BONE-FAIL-001", call->span, message);
        } else {
            if (!try_expression->as.try_expr.has_recover) {
                types->expression_errors[site->try_expression]
                    = types->expression_errors[site->call];
            }
            BoneErrorSet propagated = types->expression_errors[site->try_expression];
            bool declared = site->owner.kind == BONE_FAILURE_OWNER_MEMBER
                || site->owner.kind == BONE_FAILURE_OWNER_TRAIT_METHOD
                || (site->owner.kind == BONE_FAILURE_OWNER_FUNCTION
                    && !bone_type_failure_owner_inferred(checker, site->owner));
            for (size_t error = 0; declared && error < propagated.count; ++error) {
                BoneType type = types->error_types[propagated.offset + error];
                if (!bone_type_failure_owner_declares(checker, site->owner, type)) {
                    bone_type_error_named(checker, "BONE-FAIL-003", try_expression->span,
                        "this call's error propagates, but the enclosing function does "
                        "not declare it: add fails<", type,
                        "> to its effects, or recover from it");
                }
            }
        }
        bone_type_list_free(&known);
    }
    /* A `fails` clause describes the errors its function can fail with. */
    for (size_t index = 0; index < syntax->item_count; ++index) {
        if (syntax->items[index].kind != BONE_ITEM_FUNCTION) continue;
        const BoneTypeList *errors = &checker->function_error_lists[index];
        checker->current_definition = index;
        checker->current_member = BONE_AST_NONE;
        checker->current_trait_method = BONE_AST_NONE;
        bone_type_fails_clauses(checker, syntax->items[index].first_contract,
            errors->items, errors->count);
    }
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        BoneErrorSet errors = types->member_errors[member_id];
        checker->current_definition = syntax->capability_members[member_id].owner_item;
        checker->current_member = member_id;
        checker->current_trait_method = BONE_AST_NONE;
        bone_type_fails_clauses(checker, syntax->capability_members[member_id].first_contract,
            errors.count == 0 ? NULL : types->error_types + errors.offset, errors.count);
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const BoneTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->first_contract == BONE_AST_NONE) continue;
        BoneErrorSet errors = types->trait_method_errors[method_id];
        checker->current_definition = method->owner_item;
        checker->current_member = BONE_AST_NONE;
        checker->current_trait_method = method_id;
        bone_type_fails_clauses(checker, method->first_contract,
            errors.count == 0 ? NULL : types->error_types + errors.offset, errors.count);
    }
}

/*
 * The order in which function and test bodies are checked: a function whose
 * errors are inferred comes before the functions that mention it, so its
 * errors are known where it is called. Functions of a recursive group keep
 * their source order. Returns item indices, `*count` of them, or NULL.
 */
static BoneDefId *bone_type_function_order(BoneTypeChecker *checker, size_t *count) {
    const BoneSyntaxTree *syntax = checker->syntax;
    const BoneHirModule *hir = checker->hir;
    size_t item_count = syntax->item_count;
    *count = 0;
    BoneDefId *order = item_count == 0 ? NULL : malloc(item_count * sizeof(*order));
    size_t *first = calloc(item_count + 1, sizeof(*first));
    unsigned char *state = item_count == 0 ? NULL : calloc(item_count, 1);
    BoneDefId *stack = item_count == 0 ? NULL : malloc(item_count * sizeof(*stack));
    size_t *cursor = item_count == 0 ? NULL : malloc(item_count * sizeof(*cursor));
    BoneDefId *targets = NULL;
    bool ready = first != NULL
        && (item_count == 0 || (order != NULL && state != NULL && stack != NULL
            && cursor != NULL));
    /* An edge runs from the owner of an expression to the function without
       an effects clause that the expression names. */
#define BONE_TYPE_ORDER_EDGE(expression, from, to) \
    (hir->resolutions[expression].kind == BONE_RESOLUTION_DEFINITION \
        && ((to) = hir->resolutions[expression].target) < item_count \
        && syntax->items[to].kind == BONE_ITEM_FUNCTION \
        && !syntax->items[to].has_effect_clause \
        && ((from) = hir->expression_owners[expression]) < item_count \
        && ((from) = syntax->items[from].is_lambda ? syntax->items[from].lambda_owner \
            : (from)) < item_count \
        && (from) != (to))
    size_t edge_count = 0;
    for (size_t index = 0; ready && index < syntax->expression_count; ++index) {
        BoneDefId from;
        BoneDefId to;
        if (BONE_TYPE_ORDER_EDGE(index, from, to)) {
            ++first[from + 1];
            ++edge_count;
        }
    }
    for (size_t index = 0; ready && index < item_count; ++index) {
        first[index + 1] += first[index];
    }
    if (ready && edge_count != 0) {
        targets = malloc(edge_count * sizeof(*targets));
        ready = targets != NULL;
    }
    for (size_t index = 0; ready && index < item_count; ++index) cursor[index] = first[index];
    for (size_t index = 0; ready && index < syntax->expression_count; ++index) {
        BoneDefId from;
        BoneDefId to;
        if (BONE_TYPE_ORDER_EDGE(index, from, to)) targets[cursor[from]++] = to;
    }
#undef BONE_TYPE_ORDER_EDGE
    for (size_t root = 0; ready && root < item_count; ++root) {
        if (state[root] != 0) continue;
        size_t depth = 0;
        stack[depth] = root;
        cursor[root] = first[root];
        state[root] = 1;
        for (;;) {
            BoneDefId node = stack[depth];
            if (cursor[node] < first[node + 1]) {
                BoneDefId next = targets[cursor[node]++];
                if (state[next] == 0) {
                    state[next] = 1;
                    cursor[next] = first[next];
                    stack[++depth] = next;
                }
                continue;
            }
            state[node] = 2;
            const BoneSyntaxItem *item = &syntax->items[node];
            /* A lambda's body is checked within its function's. */
            if ((item->kind == BONE_ITEM_FUNCTION || item->kind == BONE_ITEM_TEST)
                && item->body != BONE_AST_NONE && !item->is_lambda) order[(*count)++] = node;
            if (depth == 0) break;
            --depth;
        }
    }
    free(first);
    free(state);
    free(stack);
    free(cursor);
    free(targets);
    if (!ready) {
        checker->allocation_failed = true;
        free(order);
        *count = 0;
        return NULL;
    }
    return order;
}

/* Checks the body of one function or test. */
static void bone_type_function_body(BoneTypeChecker *checker, BoneDefId index) {
    const BoneSyntaxItem *item = &checker->syntax->items[index];
    checker->current_definition = index;
    checker->current_member = BONE_AST_NONE;
    checker->current_trait_method = BONE_AST_NONE;
    checker->expected_return = checker->types->definitions[index];
    ++checker->checked_pass;
    BoneType body_type = bone_type_body(checker, item->body, checker->expected_return);
    if (item->result_authority_parameter != BONE_AST_NONE
        && body_type.kind != BONE_TYPE_NEVER
        && !bone_type_provenance_is_singleton(
            checker->types,
            checker->types->expression_capability_origins[item->body],
            item->result_authority_parameter
        )) {
        bone_type_error(
            checker,
            "BONE-AUTHORITY-001",
            item->span,
            "function result does not derive from the declared authority parameter"
        );
    }
    if (body_type.kind != BONE_TYPE_NEVER
        && !bone_type_assignable(
            checker,
            checker->expected_return,
            body_type,
            item->body
        )) {
        bone_type_error_mismatch(checker, item->span,
            item->kind == BONE_ITEM_TEST ? "test body" : "function body",
            checker->expected_return, body_type);
    }
}

/*
 * Checks every function and test body, callee first, and leaves their
 * diagnostics in source order after those reported since `phase_start`
 * (the implementation method bodies, which are checked afterwards but
 * reported first).
 */
static void bone_type_function_bodies(BoneTypeChecker *checker) {
    size_t item_count = checker->syntax->item_count;
    size_t order_count = 0;
    BoneDefId *order = bone_type_function_order(checker, &order_count);
    size_t *starts = item_count == 0 ? NULL : calloc(item_count, sizeof(*starts));
    size_t *ends = item_count == 0 ? NULL : calloc(item_count, sizeof(*ends));
    if (item_count != 0 && (starts == NULL || ends == NULL)) {
        checker->allocation_failed = true;
        order_count = 0;
    }
    size_t phase_start = checker->diagnostics->count;
    for (size_t position = 0; position < order_count; ++position) {
        BoneDefId index = order[position];
        if (!checker->syntax->items[index].has_effect_clause) {
            checker->function_error_states[index] = BONE_FUNCTION_ERRORS_INFERRING;
        }
        starts[index] = checker->diagnostics->count;
        bone_type_function_body(checker, index);
        ends[index] = checker->diagnostics->count;
        checker->function_error_states[index] = BONE_FUNCTION_ERRORS_KNOWN;
    }
    size_t phase_end = checker->diagnostics->count;
    if (phase_end > phase_start && order_count != 0) {
        BoneDiagnostic *sorted = malloc((phase_end - phase_start) * sizeof(*sorted));
        if (sorted == NULL) {
            checker->allocation_failed = true;
        } else {
            size_t written = 0;
            for (size_t index = 0; index < item_count; ++index) {
                size_t length = ends[index] - starts[index];
                if (length == 0) continue;
                memcpy(sorted + written, checker->diagnostics->items + starts[index],
                    length * sizeof(*sorted));
                written += length;
            }
            if (written == phase_end - phase_start) {
                memcpy(checker->diagnostics->items + phase_start, sorted,
                    written * sizeof(*sorted));
            }
            free(sorted);
        }
    }
    free(order);
    free(starts);
    free(ends);
}

/*
 * Whether a declared type has a finite value. A record needs a value of every
 * field; an enum needs one variant whose payload it can supply (an enum with
 * no variants is deliberately empty and is not judged here); a distinct or
 * refined type needs a value of its representation. A generic type is judged
 * once for each combination of "this type argument has a value", so
 * `Option<Node>` has one whatever `Node` is, and `Box<Node>` only if `Node`
 * has. The answers are the least fixed point: a type that needs a value of
 * itself before one can exist has none.
 */
typedef struct {
    BoneDefId definition;
    uint64_t arguments;
    bool has_value;
} BoneTypeValueFact;

typedef struct {
    BoneTypeValueFact *items;
    size_t count;
    size_t capacity;
} BoneTypeValueFacts;

static bool bone_type_declares_values(const BoneTypeChecker *checker, BoneDefId definition) {
    if (definition >= checker->syntax->item_count) return false;
    BoneItemKind kind = checker->syntax->items[definition].kind;
    return kind == BONE_ITEM_RECORD || kind == BONE_ITEM_ENUM || kind == BONE_ITEM_TYPE;
}

/* The current answer for a definition under an argument mask; a fact met for
   the first time starts as "no value" and is settled by the iteration. */
static bool bone_type_value_fact(
    BoneTypeChecker *checker, BoneTypeValueFacts *facts, BoneDefId definition, uint64_t arguments
) {
    for (size_t index = 0; index < facts->count; ++index) {
        if (facts->items[index].definition == definition
            && facts->items[index].arguments == arguments) {
            return facts->items[index].has_value;
        }
    }
    if (facts->count == facts->capacity) {
        size_t capacity = facts->capacity == 0 ? 64 : facts->capacity * 2;
        BoneTypeValueFact *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(facts->items, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return true;
        }
        facts->items = grown;
        facts->capacity = capacity;
    }
    facts->items[facts->count++] = (BoneTypeValueFact){definition, arguments, false};
    return false;
}

static bool bone_type_has_value(
    BoneTypeChecker *checker,
    BoneTypeValueFacts *facts,
    BoneType type,
    BoneDefId owner,
    uint64_t owner_arguments,
    size_t depth
) {
    if (depth >= 64) return true;
    if (type.kind == BONE_TYPE_PARAMETER) {
        BoneTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t ordinal = 0; ordinal < 64 && parameter != BONE_AST_NONE
            && parameter < checker->syntax->type_parameter_count; ++ordinal) {
            if (parameter == type.definition) {
                return (owner_arguments >> ordinal & 1u) != 0;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (type.kind == BONE_TYPE_NOMINAL) {
        return !bone_type_declares_values(checker, type.definition)
            || bone_type_value_fact(checker, facts, type.definition, UINT64_MAX);
    }
    if (type.kind != BONE_TYPE_APPLICATION) return true;
    const BoneTypeApplication *application = bone_type_application(checker->types, type);
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || !bone_type_application_arguments(
            checker->types, type, &arguments, &count)) return true;
    bool tuple = application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE;
    uint64_t mask = UINT64_MAX;
    for (size_t index = 0; index < count; ++index) {
        if (bone_type_has_value(checker, facts, arguments[index], owner,
                owner_arguments, depth + 1)) continue;
        if (tuple) return false;
        if (index < 64) mask &= ~((uint64_t)1 << index);
    }
    return tuple || !bone_type_declares_values(checker, application->definition)
        || bone_type_value_fact(checker, facts, application->definition, mask);
}

static bool bone_type_fields_have_values(
    BoneTypeChecker *checker, BoneTypeValueFacts *facts, BoneFieldId field,
    const BoneTypeValueFact *fact
) {
    size_t traversed = 0;
    while (field != BONE_AST_NONE) {
        if (field >= checker->syntax->field_count
            || traversed++ >= checker->syntax->field_count) return true;
        BoneType type = bone_type_from_id(checker, checker->syntax->fields[field].type);
        if (!bone_type_has_value(checker, facts, type, fact->definition,
                fact->arguments, 0)) return false;
        field = checker->syntax->fields[field].next;
    }
    return true;
}

static bool bone_type_definition_has_value(
    BoneTypeChecker *checker, BoneTypeValueFacts *facts, BoneTypeValueFact fact
) {
    const BoneSyntaxItem *item = &checker->syntax->items[fact.definition];
    if (item->kind == BONE_ITEM_RECORD) {
        return bone_type_fields_have_values(checker, facts, item->first_field, &fact);
    }
    if (item->kind == BONE_ITEM_TYPE) {
        const BoneTypeRepresentation *representation
            = bone_type_representation(checker->types, fact.definition);
        return representation == NULL || bone_type_has_value(checker, facts,
            representation->representation, fact.definition, fact.arguments, 0);
    }
    BoneVariantId variant = item->first_variant;
    size_t traversed = 0;
    while (variant != BONE_AST_NONE) {
        if (variant >= checker->syntax->variant_count
            || traversed++ >= checker->syntax->variant_count) return true;
        if (bone_type_fields_have_values(checker, facts,
                checker->syntax->variants[variant].first_field, &fact)) return true;
        variant = checker->syntax->variants[variant].next;
    }
    return item->first_variant == BONE_AST_NONE;
}

/* Whether a field in the list holds the definition, through any type. */
static bool bone_type_fields_reach(
    BoneTypeChecker *checker, BoneFieldId field, BoneDefId target, unsigned char *expanded
) {
    for (size_t traversed = 0; field < checker->syntax->field_count
        && traversed < checker->syntax->field_count; ++traversed) {
        /* A search that finds nothing leaves expanded clear; one that finds
           the target may not. */
        if (bone_type_representation_reaches(checker,
                bone_type_from_id(checker, checker->syntax->fields[field].type),
                target, 0, expanded)) {
            memset(expanded, 0, checker->syntax->item_count);
            return true;
        }
        field = checker->syntax->fields[field].next;
    }
    return false;
}

/* Rejects a record, or an enum with no base case, that contains itself. */
static void bone_type_reject_valueless_types(BoneTypeChecker *checker) {
    const BoneSyntaxTree *syntax = checker->syntax;
    BoneTypeValueFacts facts = {0};
    for (BoneDefId item = 0; item < syntax->item_count; ++item) {
        if (bone_type_declares_values(checker, item)) {
            bone_type_value_fact(checker, &facts, item, UINT64_MAX);
        }
    }
    /* Facts only ever change from "no value" to "has a value", and the facts
       one definition can ask for are bounded by its type parameters. */
    size_t limit = syntax->item_count * 16 + 1024;
    for (bool changed = true; changed && !checker->allocation_failed;) {
        changed = false;
        for (size_t index = 0; index < facts.count && facts.count <= limit; ++index) {
            if (facts.items[index].has_value) continue;
            bool has_value = bone_type_definition_has_value(
                checker, &facts, facts.items[index]);
            if (has_value) {
                facts.items[index].has_value = true;
                changed = true;
            }
        }
    }
    unsigned char *expanded = syntax->item_count == 0 || facts.count > limit
        ? NULL : calloc(syntax->item_count, 1);
    if (syntax->item_count != 0 && facts.count <= limit && expanded == NULL) {
        checker->allocation_failed = true;
    }
    for (BoneDefId definition = 0; expanded != NULL
        && definition < syntax->item_count; ++definition) {
        const BoneSyntaxItem *item = &syntax->items[definition];
        if ((item->kind != BONE_ITEM_RECORD && item->kind != BONE_ITEM_ENUM)
            || bone_type_value_fact(checker, &facts, definition, UINT64_MAX)) continue;
        /* Report the types on the cycle, not those that merely hold one. */
        bool contains_itself = bone_type_fields_reach(
            checker, item->first_field, definition, expanded);
        BoneVariantId variant = item->first_variant;
        for (size_t traversed = 0; !contains_itself && variant < syntax->variant_count
            && traversed < syntax->variant_count; ++traversed) {
            contains_itself = bone_type_fields_reach(checker,
                syntax->variants[variant].first_field, definition, expanded);
            variant = syntax->variants[variant].next;
        }
        if (!contains_itself) continue;
        bone_type_error(checker, "BONE-TYPE-031", item->name,
            item->kind == BONE_ITEM_RECORD
                ? "a record cannot contain itself, directly or through other "
                  "types: no value of it could exist; put the recursion in an "
                  "enum variant that has an alternative"
                : "every variant of this enum contains the enum itself, so no "
                  "value of it could exist; add a variant that does not");
    }
    free(expanded);
    free(facts.items);
}

bool bone_type_check(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    BoneTypeTable *types,
    BoneDiagnostics *diagnostics
) {
    if (diagnostics == NULL) {
        return false;
    }
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL || types == NULL) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-INTERNAL-003",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "null compiler input passed to type checking"
        );
        return false;
    }
    BoneTypeChecker checker = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .diagnostics = diagnostics,
        .current_member = BONE_AST_NONE,
        .current_trait_method = BONE_AST_NONE,
        .negation = BONE_AST_NONE,
        .try_call = BONE_AST_NONE,
        .try_expression = BONE_AST_NONE,
        .try_operand = BONE_AST_NONE,
        .callee_path = BONE_AST_NONE,
        .list_definition = BONE_AST_NONE,
        .map_definition = BONE_AST_NONE,
        .bytes_definition = BONE_AST_NONE,
    };
    for (size_t index = syntax == NULL || syntax->prelude_item_count > syntax->item_count
            ? SIZE_MAX : syntax->item_count - syntax->prelude_item_count;
        index != SIZE_MAX && index < syntax->item_count; ++index) {
        BoneSpan name = syntax->items[index].intrinsic;
        if (name.end < name.start + 2 || name.end > source->length) continue;
        BoneIntrinsic intrinsic = bone_intrinsic_named(
            source->text + name.start + 1, name.end - name.start - 2);
        if (intrinsic == BONE_INTRINSIC_LIST) checker.list_definition = index;
        if (intrinsic == BONE_INTRINSIC_MAP) checker.map_definition = index;
        if (intrinsic == BONE_INTRINSIC_BYTES) checker.bytes_definition = index;
    }
    if (!bone_type_allocate(&checker)
        || !bone_type_failure_prepare(&checker)) {
        checker.allocation_failed = true;
        free(checker.checked_in);
        free(checker.declared_states);
        bone_type_failure_release(&checker);
        return false;
    }

    for (size_t index = 0; index < hir->definition_count; ++index) {
        const BoneSyntaxItem *item = &syntax->items[index];
        checker.current_definition = index;
        checker.types->definitions[index] = item->kind == BONE_ITEM_FUNCTION
            ? bone_type_from_id(&checker, item->return_type_id)
            : item->kind == BONE_ITEM_TEST
                ? (BoneType){.kind = BONE_TYPE_BOOL}
            : (item->kind == BONE_ITEM_RECORD || item->kind == BONE_ITEM_ENUM
                    || item->kind == BONE_ITEM_TYPE
                    || item->kind == BONE_ITEM_CAPABILITY)
                ? (BoneType){.kind = BONE_TYPE_NOMINAL, .definition = index}
                : (BoneType){.kind = BONE_TYPE_UNIT};
        if (item->kind == BONE_ITEM_TYPE) {
            checker.types->representations[index] = (BoneTypeRepresentation){
                .flavor = item->flavor,
                .representation = bone_type_from_id(&checker, item->representation_type),
            };
        }
        if (item->kind == BONE_ITEM_IMPLEMENTATION) {
            BoneType target = bone_type_from_id(&checker, item->implementation_type);
            checker.types->implementation_targets[index] = target;
            if (!bone_type_closed_target(&checker, target, 0)) {
                bone_type_error(&checker, "BONE-TYPE-023", item->span,
                    "implementation target must be one concrete type: Int64, Bool, Text, (), a tuple of concrete types, or a record, enum, distinct or refined type whose type arguments are concrete");
            }
        }
        if (item->kind == BONE_ITEM_RECORD) {
            BoneFieldId field_id = item->first_field;
            while (field_id != BONE_AST_NONE) {
                const BoneField *field = &syntax->fields[field_id];
                bone_type_from_id(&checker, field->type);
                BoneFieldId previous = item->first_field;
                while (previous != field_id) {
                    if (bone_type_name_equal(
                        source,
                        syntax->fields[previous].name,
                        field->name
                    )) {
                        bone_type_error(
                            &checker,
                            "BONE-TYPE-013",
                            field->name,
                            "record declares the same field more than once"
                        );
                        break;
                    }
                    previous = syntax->fields[previous].next;
                }
                field_id = field->next;
            }
        } else if (item->kind == BONE_ITEM_ENUM) {
            BoneVariantId variant_id = item->first_variant;
            while (variant_id != BONE_AST_NONE) {
                const BoneVariant *variant = &syntax->variants[variant_id];
                BoneVariantId previous = item->first_variant;
                while (previous != variant_id) {
                    if (bone_type_name_equal(
                        source,
                        syntax->variants[previous].name,
                        variant->name
                    )) {
                        bone_type_error(
                            &checker,
                            "BONE-TYPE-014",
                            variant->name,
                            "enum declares the same variant more than once"
                        );
                        break;
                    }
                    previous = syntax->variants[previous].next;
                }
                BoneFieldId payload = variant->first_field;
                while (payload != BONE_AST_NONE) {
                    const BoneField *payload_field = &syntax->fields[payload];
                    bone_type_from_id(&checker, payload_field->type);
                    BoneFieldId previous_payload = variant->first_field;
                    while (previous_payload != payload) {
                        if (bone_type_name_equal(
                            source,
                            syntax->fields[previous_payload].name,
                            payload_field->name
                        )) {
                            bone_type_error(
                                &checker,
                                "BONE-TYPE-014",
                                payload_field->name,
                                "enum payload declares the same field more than once"
                            );
                            break;
                        }
                        previous_payload = syntax->fields[previous_payload].next;
                    }
                    payload = syntax->fields[payload].next;
                }
                variant_id = variant->next;
            }
        } else if (item->kind == BONE_ITEM_CAPABILITY) {
            if (item->capability_source != BONE_AST_NONE) {
                bone_type_from_id(
                    &checker,
                    syntax->parameters[item->capability_source].type_id
                );
            }
            BoneCapabilityMemberId member_id = item->first_member;
            while (member_id != BONE_AST_NONE) {
                const BoneCapabilityMember *member = &syntax->capability_members[member_id];
                bone_type_from_id(&checker, member->return_type_id);
                BoneCapabilityMemberId previous_member = item->first_member;
                while (previous_member != member_id) {
                    if (bone_type_name_equal(
                        source,
                        syntax->capability_members[previous_member].name,
                        member->name
                    )) {
                        bone_type_error(
                            &checker,
                            "BONE-TYPE-015",
                            member->name,
                            "capability declares the same operation more than once"
                        );
                        break;
                    }
                    previous_member = syntax->capability_members[previous_member].next;
                }
                BoneParameterId parameter_id = member->first_parameter;
                while (parameter_id != BONE_AST_NONE) {
                    const BoneParameter *parameter = &syntax->parameters[parameter_id];
                    bone_type_from_id(&checker, parameter->type_id);
                    BoneParameterId previous_parameter = member->first_parameter;
                    while (previous_parameter != parameter_id) {
                        if (bone_type_name_equal(
                            source,
                            syntax->parameters[previous_parameter].name,
                            parameter->name
                        )) {
                            bone_type_error(
                                &checker,
                                "BONE-TYPE-015",
                                parameter->name,
                                "capability operation declares the same parameter more than once"
                            );
                            break;
                        }
                        previous_parameter = syntax->parameters[previous_parameter].next;
                    }
                    parameter_id = parameter->next;
                }
                member_id = member->next;
            }
        }
    }
    unsigned char *expanded = syntax->item_count == 0 ? NULL : calloc(syntax->item_count, 1);
    if (syntax->item_count != 0 && expanded == NULL) checker.allocation_failed = true;
    for (BoneDefId item = 0; expanded != NULL && item < syntax->item_count; ++item) {
        if (syntax->items[item].kind != BONE_ITEM_TYPE) continue;
        BoneType representation = checker.types->representations[item].representation;
        /* A search that finds nothing leaves expanded clear. */
        bool reaches = bone_type_representation_reaches(
            &checker, representation, item, 0, expanded
        );
        if (reaches) memset(expanded, 0, syntax->item_count);
        if (reaches) {
            bone_type_error(
                &checker,
                "BONE-TYPE-024",
                syntax->items[item].name,
                "type representation cycle"
            );
        } else if (bone_type_concrete_representation_has_capability(
            &checker, representation
        )) {
            bone_type_error(
                &checker,
                "BONE-TYPE-024",
                syntax->types[syntax->items[item].representation_type].span,
                "type representations cannot contain capabilities"
            );
        }
    }
    free(expanded);
    bone_type_reject_valueless_types(&checker);
    bone_type_validate_traits(&checker);
    for (size_t start = 0; start < syntax->item_count; ++start) {
        if (syntax->items[start].kind != BONE_ITEM_CAPABILITY
            || syntax->items[start].capability_source == BONE_AST_NONE) {
            continue;
        }
        BoneDefId current = start;
        for (size_t steps = 0; steps < syntax->item_count; ++steps) {
            const BoneSyntaxItem *item = &syntax->items[current];
            if (item->capability_source == BONE_AST_NONE) break;
            BoneType source_type = bone_type_from_id(
                &checker,
                syntax->parameters[item->capability_source].type_id
            );
            if (!bone_type_is_capability(&checker, source_type)) break;
            current = source_type.definition;
            if (current == start) {
                bone_type_error(
                    &checker,
                    "BONE-TYPE-015",
                    syntax->items[start].name,
                    "derived capability source cycle"
                );
                break;
            }
        }
    }
    for (size_t index = 0; index < hir->local_count; ++index) {
        const BoneHirLocal *local = &hir->locals[index];
        if (local->kind == BONE_LOCAL_PARAMETER && local->syntax_id < syntax->parameter_count) {
            checker.types->locals[index] = bone_type_from_id(
                &checker,
                syntax->parameters[local->syntax_id].type_id
            );
            if (local->owner < syntax->item_count
                && syntax->items[local->owner].kind == BONE_ITEM_IMPLEMENTATION) {
                checker.types->locals[index] = bone_type_replace_self(
                    &checker,
                    checker.types->locals[index],
                    checker.types->implementation_targets[local->owner]
                );
            }
            BoneType type = checker.types->locals[index];
            if (type.kind == BONE_TYPE_NOMINAL
                && type.definition < syntax->item_count
                && syntax->items[type.definition].kind == BONE_ITEM_CAPABILITY) {
                checker.types->local_capability_origins[index]
                    = bone_type_singleton_provenance(&checker, local->syntax_id);
            }
        }
    }
    bone_type_declared_failures(&checker);
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &syntax->items[index];
        if (item->kind == BONE_ITEM_FUNCTION) {
            checker.current_definition = index;
            checker.current_member = BONE_AST_NONE;
            checker.current_trait_method = BONE_AST_NONE;
            bone_type_contracts(
                &checker,
                item->first_contract,
                checker.types->definitions[index]
            );
        }
    }
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &syntax->items[index];
        if (item->kind != BONE_ITEM_TYPE || item->flavor != BONE_TYPE_DECLARATION_REFINED) {
            continue;
        }
        checker.current_definition = index;
        checker.current_member = BONE_AST_NONE;
        checker.current_trait_method = BONE_AST_NONE;
        bone_type_contracts(
            &checker,
            item->first_contract,
            checker.types->representations[index].representation
        );
    }
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        const BoneCapabilityMember *member = &syntax->capability_members[member_id];
        checker.current_definition = member->owner_item;
        checker.current_member = member_id;
        checker.current_trait_method = BONE_AST_NONE;
        bone_type_contracts(
            &checker,
            member->first_contract,
            bone_type_from_id(&checker, member->return_type_id)
        );
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const BoneTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->first_contract == BONE_AST_NONE) continue;
        checker.current_definition = method->owner_item;
        checker.current_member = BONE_AST_NONE;
        checker.current_trait_method = method_id;
        /* A trait's clauses are typed once, with `Self` kept abstract. */
        BoneType result = bone_type_from_id(&checker, method->return_type_id);
        if (syntax->items[method->owner_item].kind == BONE_ITEM_IMPLEMENTATION) {
            result = bone_type_replace_self(&checker, result,
                checker.types->implementation_targets[method->owner_item]);
        }
        bone_type_contracts(&checker, method->first_contract, result);
    }
    checker.current_trait_method = BONE_AST_NONE;
    /* Function bodies are checked first, so that the errors a function
       without an effects clause can fail with are known to the method bodies
       that call it; their diagnostics are still reported after the methods'. */
    size_t function_diagnostics = diagnostics->count;
    bone_type_function_bodies(&checker);
    size_t method_diagnostics = diagnostics->count;
    checker.current_member = BONE_AST_NONE;
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const BoneTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->body == BONE_AST_NONE) continue;
        checker.current_definition = method->owner_item;
        checker.current_member = BONE_AST_NONE;
        checker.current_trait_method = method_id;
        checker.expected_return = bone_type_replace_self(
            &checker,
            bone_type_from_id(&checker, method->return_type_id),
            checker.types->implementation_targets[method->owner_item]
        );
        ++checker.checked_pass;
        BoneType body_type = bone_type_body(&checker, method->body, checker.expected_return);
        if (body_type.kind != BONE_TYPE_NEVER && !bone_type_assignable(
            &checker, checker.expected_return, body_type, method->body
        )) {
            bone_type_error(&checker, "BONE-TYPE-004", method->span,
                "implementation method body type does not match its result type");
        }
    }
    if (diagnostics->count > method_diagnostics && method_diagnostics > function_diagnostics) {
        size_t moved = diagnostics->count - method_diagnostics;
        size_t kept = method_diagnostics - function_diagnostics;
        BoneDiagnostic *functions = malloc(kept * sizeof(*functions));
        if (functions == NULL) {
            checker.allocation_failed = true;
        } else {
            memcpy(functions, diagnostics->items + function_diagnostics,
                kept * sizeof(*functions));
            memmove(diagnostics->items + function_diagnostics,
                diagnostics->items + method_diagnostics, moved * sizeof(*functions));
            memcpy(diagnostics->items + function_diagnostics + moved, functions,
                kept * sizeof(*functions));
            free(functions);
        }
    }
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        const BoneCapabilityMember *member = &syntax->capability_members[member_id];
        if (member->body == BONE_AST_NONE) continue;
        checker.current_definition = member->owner_item;
        checker.current_member = member_id;
        checker.current_trait_method = BONE_AST_NONE;
        checker.expected_return = bone_type_from_id(&checker, member->return_type_id);
        ++checker.checked_pass;
        BoneType body_type = bone_type_body(&checker, member->body, checker.expected_return);
        BoneParameterId expected_authority = member->result_authority_from_self
            ? syntax->items[member->owner_item].capability_source
            : BONE_AST_NONE;
        if (expected_authority != BONE_AST_NONE && body_type.kind != BONE_TYPE_NEVER
            && !bone_type_provenance_is_singleton(
                checker.types,
                checker.types->expression_capability_origins[member->body],
                expected_authority
            )) {
            bone_type_error(
                &checker,
                "BONE-AUTHORITY-001",
                member->span,
                "capability member result does not derive from its source root"
            );
        }
        if (body_type.kind != BONE_TYPE_NEVER
            && !bone_type_assignable(
                &checker,
                checker.expected_return,
                body_type,
                member->body
            )) {
            bone_type_error(
                &checker,
                "BONE-TYPE-004",
                member->span,
                "capability member body type does not match its result type"
            );
        }
    }
    /* Call sites are judged once every error set is known, in the order the
       bodies were checked; report them in source order. */
    size_t settled = diagnostics->count;
    /* Every written type argument, of a type or of a call, now that the
       bodies have resolved theirs. */
    for (BoneTypeId type_id = 0; type_id < syntax->type_count; ++type_id) {
        if (syntax->types[type_id].kind == BONE_SYNTAX_TYPE_PATH) {
            bone_type_written_arguments_are_data(
                &checker, syntax->types[type_id].first_argument);
        }
    }
    for (BoneExprId expression = 0; expression < syntax->expression_count; ++expression) {
        if (syntax->expressions[expression].kind == BONE_EXPR_TYPE_APPLICATION) {
            bone_type_written_arguments_are_data(&checker,
                syntax->expressions[expression].as.type_application.first_argument);
        }
    }
    bone_type_settle_failures(&checker);
    for (size_t index = settled + 1; index < diagnostics->count; ++index) {
        BoneDiagnostic moved = diagnostics->items[index];
        size_t slot = index;
        for (; slot > settled
            && diagnostics->items[slot - 1].span.start > moved.span.start; --slot) {
            diagnostics->items[slot] = diagnostics->items[slot - 1];
        }
        diagnostics->items[slot] = moved;
    }
    bone_type_reject_recursive_generics(&checker);
    unsigned char *call_callees = calloc(syntax->expression_count, sizeof(*call_callees));
    if (syntax->expression_count != 0 && call_callees == NULL) {
        checker.allocation_failed = true;
    } else {
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            const BoneExpr *expression = &syntax->expressions[index];
            if (expression->kind == BONE_EXPR_CALL) {
                call_callees[expression->as.call.callee] = 1;
            }
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            if (checker.types->expressions[index].kind == BONE_TYPE_TRAIT_METHOD
                && !call_callees[index]) {
                bone_type_error(&checker, "BONE-TYPE-021",
                    syntax->expressions[index].span,
                    "trait methods can only be used as immediate dot calls");
            }
            if (checker.types->expressions[index].kind != BONE_TYPE_CAPABILITY_OPERATION
                || checker.types->expression_operation_origins[index]
                    != BONE_PROVENANCE_NONE
                || call_callees[index]) {
                continue;
            }
            bone_type_error(
                &checker,
                "BONE-TYPE-015",
                syntax->expressions[index].span,
                "capability operation has no known receiver authority"
            );
        }
    }
    free(call_callees);

    unsigned char *applied_heads = calloc(syntax->expression_count, 1);
    if (syntax->expression_count != 0 && applied_heads == NULL) {
        checker.allocation_failed = true;
    } else {
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            if (syntax->expressions[index].kind == BONE_EXPR_TYPE_APPLICATION) {
                applied_heads[syntax->expressions[index].as.type_application.base] = 1;
            }
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            BoneType type = checker.types->expressions[index];
            if (type.kind != BONE_TYPE_NOMINAL || applied_heads[index]
                || type.definition >= syntax->item_count
                || (syntax->items[type.definition].kind != BONE_ITEM_RECORD
                    && syntax->items[type.definition].kind != BONE_ITEM_ENUM
                    && syntax->items[type.definition].kind != BONE_ITEM_TYPE)
                || bone_type_parameter_count(&checker, type.definition) == 0) continue;
            bone_type_error(
                &checker,
                "BONE-TYPE-016",
                syntax->expressions[index].span,
                "a generic type is constructed with its type arguments written"
            );
        }
    }
    free(applied_heads);

    /* An expression names a type only as the head of something: of a field
       access (`Color.red`), a call (`Cents(250)`), a record value
       (`Point { x = 1 }`) or a type application. On its own it is no value. */
    unsigned char *heads = calloc(syntax->expression_count, 1);
    if (syntax->expression_count != 0 && heads == NULL) {
        checker.allocation_failed = true;
    } else {
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            const BoneExpr *expression = &syntax->expressions[index];
            /* The base of a field that reads a value is itself a value. */
            bool reads_value = expression->kind == BONE_EXPR_FIELD
                && (checker.types->field_resolutions[index] != BONE_AST_NONE
                    || checker.types->tuple_projections[index] != BONE_AST_NONE
                    || checker.types->value_projections[index]);
            BoneExprId head = reads_value ? BONE_AST_NONE
                : expression->kind == BONE_EXPR_FIELD ? expression->as.field.base
                : expression->kind == BONE_EXPR_CALL ? expression->as.call.callee
                : expression->kind == BONE_EXPR_RECORD ? expression->as.record.type
                : expression->kind == BONE_EXPR_TYPE_APPLICATION
                    ? expression->as.type_application.base
                : BONE_AST_NONE;
            if (head < syntax->expression_count) heads[head] = 1;
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            const BoneExpr *expression = &syntax->expressions[index];
            if (heads[index] || checker.types->expressions[index].kind == BONE_TYPE_ERROR
                || (expression->kind != BONE_EXPR_PATH
                    && expression->kind != BONE_EXPR_TYPE_APPLICATION)) continue;
            BoneExprId path = index;
            size_t steps = 0;
            while (path < syntax->expression_count
                && syntax->expressions[path].kind == BONE_EXPR_TYPE_APPLICATION
                && steps++ < syntax->expression_count) {
                path = syntax->expressions[path].as.type_application.base;
            }
            if (path >= syntax->expression_count || path >= hir->resolution_count
                || syntax->expressions[path].kind != BONE_EXPR_PATH
                || hir->resolutions[path].kind != BONE_RESOLUTION_DEFINITION
                || hir->resolutions[path].target >= syntax->item_count) continue;
            BoneDefId definition = hir->resolutions[path].target;
            BoneItemKind kind = syntax->items[definition].kind;
            if (kind != BONE_ITEM_RECORD && kind != BONE_ITEM_ENUM && kind != BONE_ITEM_TYPE
                && kind != BONE_ITEM_TRAIT && kind != BONE_ITEM_CAPABILITY) continue;
            /* A generic type named without arguments is reported above. */
            if (path == index && kind != BONE_ITEM_TRAIT && kind != BONE_ITEM_CAPABILITY
                && bone_type_parameter_count(&checker, definition) != 0) continue;
            bone_type_error(&checker, "BONE-TYPE-033", expression->span,
                "a type name is not a value: write a value of the type, such as "
                "one of its variants or a record with its fields");
        }
    }
    free(heads);

    for (size_t index = 0; index < syntax->item_count; ++index) {
        const BoneSyntaxItem *item = &syntax->items[index];
        if (!item->is_entrypoint) continue;
        bool valid = types->definitions[index].kind == BONE_TYPE_UNIT
            || types->definitions[index].kind == BONE_TYPE_INT64;
        BoneParameterId parameter = item->first_parameter;
        /* A capability parameter is supplied by the host, so it is a root
           capability; any other parameter is bound to a program argument, so
           it is data. */
        while (parameter != BONE_AST_NONE) {
            const BoneParameter *entry = &syntax->parameters[parameter];
            BoneType declared = types->declared_types[entry->type_id];
            if (entry->access != BONE_ACCESS_OWNED || declared.kind == BONE_TYPE_ERROR) {
                valid = false;
            } else if (syntax->types[entry->type_id].is_capability) {
                if (syntax->types[entry->type_id].kind != BONE_SYNTAX_TYPE_PATH
                    || syntax->types[entry->type_id].first_argument != BONE_AST_NONE
                    || declared.kind != BONE_TYPE_NOMINAL
                    || declared.definition >= syntax->item_count
                    || syntax->items[declared.definition].kind != BONE_ITEM_CAPABILITY
                    || syntax->items[declared.definition].capability_source
                        != BONE_AST_NONE) valid = false;
            } else if (!bone_type_is_data(&checker, declared)) {
                valid = false;
            }
            parameter = entry->next;
        }
        if (!valid) {
            bone_type_error(
                &checker,
                "BONE-ENTRY-003",
                item->span,
                "entrypoint must return () or Int64 and take owned parameters: root "
                "capabilities, which the host supplies, and data, which the program "
                "arguments supply"
            );
        }
    }

    free(checker.checked_in);
    free(checker.declared_states);
    bone_type_failure_release(&checker);
    return !checker.allocation_failed
        && !diagnostics->allocation_failed;
}
