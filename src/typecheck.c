#include "sol/typecheck.h"
#include "sol/intrinsic.h"
#include "sol/lexer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    bool saw_break;
    bool saw_continue;
} SolTypeLoopFrame;

typedef struct {
    SolDefId from;
    SolDefId to;
    size_t next_outgoing;
    size_t next_incoming;
} SolTypeCallEdge;

typedef struct {
    SolType *items;
    size_t count;
    size_t capacity;
} SolTypeList;

/* Functions whose errors are still being inferred when a call is checked. */
typedef struct {
    SolDefId items[8];
    size_t count;
    bool overflow;
} SolDefList;

typedef enum {
    /* A function without an effects clause whose body is not yet checked. */
    SOL_FUNCTION_ERRORS_UNCHECKED,
    SOL_FUNCTION_ERRORS_INFERRING,
    /* Declared, or inferred from a body that has been checked. */
    SOL_FUNCTION_ERRORS_KNOWN,
} SolFunctionErrorState;

typedef enum {
    SOL_FAILURE_OWNER_FUNCTION,
    SOL_FAILURE_OWNER_MEMBER,
    SOL_FAILURE_OWNER_TRAIT_METHOD,
    /* A test may fail with anything: a failed expression is a failed test. */
    SOL_FAILURE_OWNER_TEST,
    /* A predicate or guard, which cannot fail at all. */
    SOL_FAILURE_OWNER_PURE,
} SolFailureOwnerKind;

/* The code an error leaves when it propagates. */
typedef struct {
    SolFailureOwnerKind kind;
    size_t index;
} SolFailureOwner;

/* errors(from) includes errors(to): `from` lets a failure of `to` propagate. */
typedef struct {
    SolDefId from;
    SolDefId to;
} SolFailureEdge;

typedef struct {
    SolExprId call;
    /* The `try` the call is written under, or SOL_AST_NONE. */
    SolExprId try_expression;
    SolFailureOwner owner;
    const char *pure_context;
} SolFailureSite;

typedef struct {
    const SolSource *source;
    const SolSyntaxTree *syntax;
    const SolHirModule *hir;
    SolTypeTable *types;
    SolDiagnostics *diagnostics;
    unsigned char *states;
    unsigned char *declared_states;
    /* Failure analysis; see the block of functions that begins with
       sol_type_list_free. Indexed by SolDefId: */
    SolTypeList *function_error_lists;
    unsigned char *function_error_states;
    /* Set for a function whose inferred errors cannot be trusted because its
       body misuses failure; what calls it is then not judged a second time. */
    unsigned char *function_error_doubts;
    SolFailureEdge *failure_edges;
    size_t failure_edge_count;
    size_t failure_edge_capacity;
    SolFailureSite *failure_sites;
    size_t failure_site_count;
    size_t failure_site_capacity;
    /* The call a `try` is being checked for, and that `try`. */
    SolExprId try_call;
    SolExprId try_expression;
    /* The standard prelude's List and Map types, or SOL_AST_NONE. */
    SolDefId list_definition;
    SolDefId map_definition;
    /* The path being checked as the callee of a call, or SOL_AST_NONE: only
       there may it name a prelude function declared for several types. */
    SolExprId callee_path;
    /* What the code being checked is when it must be pure ("a contract
       predicate", "a guard", ...); NULL in ordinary code. */
    const char *pure_context;
    size_t depth;
    SolDefId current_definition;
    SolCapabilityMemberId current_member;
    SolTraitMethodId current_trait_method;
    /* The unary minus whose operand is being checked, if any. */
    SolExprId negation;
    SolType contextual_self;
    SolType expected_return;
    SolType contextual_expected;
    SolContractClauseKind contract_kind;
    SolType contract_result;
    SolTypeLoopFrame loops[256];
    size_t loop_count;
    size_t loop_overflow;
    bool in_contract;
    bool in_old;
    bool allocation_failed;
    bool depth_reported;
    bool malformed;
} SolTypeChecker;

static void sol_type_error(
    SolTypeChecker *checker,
    const char *code,
    SolSpan span,
    const char *message
);
static void sol_type_error_named(
    SolTypeChecker *checker,
    const char *code,
    SolSpan span,
    const char *before,
    SolType type,
    const char *after
);
static bool sol_type_span_equal(const SolSource *source, SolSpan span, const char *text);
static bool sol_type_exact_equal(SolType left, SolType right);
static size_t sol_type_parameter_count(SolTypeChecker *checker, SolDefId definition);

static bool sol_type_static_call_edge(
    const SolTypeChecker *checker,
    SolExprId expression,
    SolDefId *from,
    SolDefId *to
) {
    if (checker->syntax->expressions[expression].kind != SOL_EXPR_CALL) return false;
    SolExprId callee = checker->syntax->expressions[expression].as.call.callee;
    SolType callee_type = checker->types->expressions[callee];
    SolDefId owner = checker->hir->expression_owners[expression];
    if (callee_type.kind != SOL_TYPE_FUNCTION
        || callee_type.definition >= checker->syntax->item_count
        || owner >= checker->syntax->item_count) return false;
    *from = owner;
    *to = callee_type.definition;
    return true;
}

static void sol_type_reject_recursive_generics(SolTypeChecker *checker) {
    size_t count = checker->syntax->item_count;
    size_t edge_count = 0;
    for (SolExprId expression = 0;
        expression < checker->syntax->expression_count;
        ++expression) {
        SolDefId from;
        SolDefId to;
        if (sol_type_static_call_edge(checker, expression, &from, &to)) ++edge_count;
    }
    if (count > SIZE_MAX / sizeof(size_t)
        || count > SIZE_MAX / sizeof(SolDefId)
        || edge_count > SIZE_MAX / sizeof(SolTypeCallEdge)) {
        checker->allocation_failed = true;
        return;
    }
    SolTypeCallEdge *edges = edge_count == 0
        ? NULL : malloc(edge_count * sizeof(*edges));
    size_t *first_outgoing = count == 0
        ? NULL : malloc(count * sizeof(*first_outgoing));
    size_t *first_incoming = count == 0
        ? NULL : malloc(count * sizeof(*first_incoming));
    unsigned char *state = calloc(count, sizeof(*state));
    size_t *component = count == 0 ? NULL : malloc(count * sizeof(*component));
    size_t *component_sizes = calloc(count, sizeof(*component_sizes));
    unsigned char *self_edge = calloc(count, sizeof(*self_edge));
    SolDefId *order = count == 0 ? NULL : malloc(count * sizeof(*order));
    SolDefId *stack = count == 0 ? NULL : malloc(count * sizeof(*stack));
    size_t *edge_stack = count == 0 ? NULL : malloc(count * sizeof(*edge_stack));
    if ((edge_count != 0 && edges == NULL) || (count != 0
        && (first_outgoing == NULL || first_incoming == NULL || state == NULL
            || component == NULL || component_sizes == NULL || self_edge == NULL
            || order == NULL || stack == NULL || edge_stack == NULL))) {
        checker->allocation_failed = true;
        goto cleanup;
    }
    for (size_t index = 0; index < count; ++index) {
        first_outgoing[index] = SOL_AST_NONE;
        first_incoming[index] = SOL_AST_NONE;
        component[index] = SOL_AST_NONE;
    }
    size_t edge_cursor = 0;
    for (SolExprId expression = 0;
        expression < checker->syntax->expression_count;
        ++expression) {
        SolDefId from;
        SolDefId to;
        if (!sol_type_static_call_edge(checker, expression, &from, &to)) continue;
        edges[edge_cursor] = (SolTypeCallEdge){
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
    for (SolDefId root = 0; root < count; ++root) {
        if (state[root] != 0) continue;
        size_t stack_count = 1;
        stack[0] = root;
        edge_stack[0] = first_outgoing[root];
        state[root] = 1;
        while (stack_count != 0) {
            size_t top = stack_count - 1;
            size_t edge = edge_stack[top];
            if (edge == SOL_AST_NONE) {
                SolDefId finished = stack[top];
                state[finished] = 2;
                order[order_count++] = finished;
                --stack_count;
                continue;
            }
            edge_stack[top] = edges[edge].next_outgoing;
            SolDefId target = edges[edge].to;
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
        SolDefId root = order[--order_count];
        if (component[root] != SOL_AST_NONE) continue;
        size_t stack_count = 1;
        stack[0] = root;
        component[root] = component_count;
        while (stack_count != 0) {
            SolDefId current = stack[--stack_count];
            ++component_sizes[component_count];
            size_t edge = first_incoming[current];
            while (edge != SOL_AST_NONE) {
                SolDefId source = edges[edge].from;
                if (component[source] == SOL_AST_NONE) {
                    component[source] = component_count;
                    stack[stack_count++] = source;
                }
                edge = edges[edge].next_incoming;
            }
        }
        ++component_count;
    }
    for (SolDefId function = 0; function < count; ++function) {
        bool recursive = self_edge[function] != 0
            || component_sizes[component[function]] > 1;
        if (recursive && (sol_type_parameter_count(checker, function) != 0
            || checker->syntax->items[function].first_effect_parameter
                != SOL_AST_NONE)) {
            sol_type_error(checker, "SOL-TYPE-019",
                checker->syntax->items[function].name,
                "recursive generic or effect-polymorphic function calls are unsupported");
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

static bool sol_type_authority_free_effect(
    const SolTypeChecker *checker,
    const SolEffect *effect
) {
    return !effect->has_argument
        && (sol_type_span_equal(checker->source, effect->name, "panic")
            || sol_type_span_equal(checker->source, effect->name, "diverge"));
}

static void sol_type_malformed(SolTypeChecker *checker) {
    if (!checker->malformed) {
        sol_type_error(
            checker,
            "SOL-INTERNAL-003",
            (SolSpan){0},
            "malformed syntax or HIR passed to type checking"
        );
    }
    checker->malformed = true;
}

static void sol_type_malformed_effect(SolTypeChecker *checker, SolSpan span) {
    if (!checker->malformed) {
        sol_type_error(
            checker,
            "SOL-INTERNAL-004",
            span,
            "malformed effect metadata passed to type checking"
        );
    }
    checker->malformed = true;
}

static bool sol_type_span_valid(const SolSource *source, SolSpan span) {
    return source->text != NULL && span.start <= span.end && span.end <= source->length;
}

static bool sol_type_validate_trait_method_links(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    unsigned char *seen = calloc(syntax->trait_method_count, 1);
    if (syntax->trait_method_count != 0 && seen == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    bool valid = true;
    for (size_t item = 0; valid && item < syntax->item_count; ++item) {
        SolItemKind kind = syntax->items[item].kind;
        SolTraitMethodId method = syntax->items[item].first_trait_method;
        if (kind != SOL_ITEM_TRAIT && kind != SOL_ITEM_IMPLEMENTATION) {
            valid = method == SOL_AST_NONE;
            continue;
        }
        size_t traversed = 0;
        while (method != SOL_AST_NONE) {
            if (method >= syntax->trait_method_count
                || traversed++ >= syntax->trait_method_count
                || seen[method] != 0
                || syntax->trait_methods[method].owner_item != item) {
                valid = false;
                break;
            }
            seen[method] = 1;
            method = syntax->trait_methods[method].next;
        }
    }
    for (size_t method = 0; valid && method < syntax->trait_method_count; ++method) {
        if (seen[method] == 0) valid = false;
    }
    free(seen);
    if (!valid) sol_type_malformed(checker);
    return valid;
}

static int sol_type_path_next_byte(
    const SolSource *source,
    SolSpan span,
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
            while (*cursor < span.end && source->text[*cursor] != '\r'
                && source->text[*cursor] != '\n') ++*cursor;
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

static bool sol_type_path_equal(const SolSource *source, SolSpan left, SolSpan right) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = sol_type_path_next_byte(source, left, &left_cursor);
        int right_byte = sol_type_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

static bool sol_type_same_module(
    const SolTypeChecker *checker,
    size_t left_item,
    size_t right_item
) {
    const SolHirModule *hir = checker->hir;
    if (hir->item_files == NULL) return true;
    if (left_item >= checker->syntax->item_count
        || right_item >= checker->syntax->item_count) {
        return false;
    }
    size_t left = hir->item_files[left_item];
    size_t right = hir->item_files[right_item];
    return left < hir->file_scope_count && right < hir->file_scope_count
        && sol_type_path_equal(
            checker->source,
            hir->file_scopes[left].module_name,
            hir->file_scopes[right].module_name
        );
}

static SolEffectId sol_type_effect_root(
    const SolSyntaxTree *syntax,
    const SolEffect *effect
) {
    switch (effect->owner_kind) {
        case SOL_EFFECT_OWNER_ITEM:
            return effect->owner < syntax->item_count
                ? syntax->items[effect->owner].first_effect
                : SOL_AST_NONE;
        case SOL_EFFECT_OWNER_CAPABILITY_MEMBER:
            return effect->owner < syntax->capability_member_count
                ? syntax->capability_members[effect->owner].first_effect
                : SOL_AST_NONE;
        case SOL_EFFECT_OWNER_TRAIT_METHOD:
            return effect->owner < syntax->trait_method_count
                ? syntax->trait_methods[effect->owner].first_effect
                : SOL_AST_NONE;
        case SOL_EFFECT_OWNER_TYPE:
            return effect->owner < syntax->type_count
                ? syntax->types[effect->owner].first_effect
                : SOL_AST_NONE;
    }
    return SOL_AST_NONE;
}

static bool sol_type_validate(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    const SolHirModule *hir = checker->hir;
    if (syntax == NULL || hir == NULL
        || syntax->item_count > syntax->item_capacity
        || syntax->parameter_count > syntax->parameter_capacity
        || syntax->argument_count > syntax->argument_capacity
        || syntax->statement_count > syntax->statement_capacity
        || syntax->loop_invariant_count > syntax->loop_invariant_capacity
        || syntax->expression_count > syntax->expression_capacity
        || syntax->type_count > syntax->type_capacity
        || syntax->type_argument_count > syntax->type_argument_capacity
        || syntax->type_parameter_count > syntax->type_parameter_capacity
        || syntax->effect_parameter_count > syntax->effect_parameter_capacity
        || syntax->field_count > syntax->field_capacity
        || syntax->variant_count > syntax->variant_capacity
        || syntax->pattern_count > syntax->pattern_capacity
        || syntax->pattern_binding_count > syntax->pattern_binding_capacity
        || syntax->match_arm_count > syntax->match_arm_capacity
        || syntax->effect_count > syntax->effect_capacity
        || syntax->capability_member_count > syntax->capability_member_capacity
        || syntax->trait_method_count > syntax->trait_method_capacity
        || syntax->contract_clause_count > syntax->contract_clause_capacity
        || syntax->contract_condition_count > syntax->contract_condition_capacity
        || (syntax->item_count != 0 && syntax->items == NULL)
        || (syntax->parameter_count != 0 && syntax->parameters == NULL)
        || (syntax->argument_count != 0 && syntax->arguments == NULL)
        || (syntax->statement_count != 0 && syntax->statements == NULL)
        || (syntax->loop_invariant_count != 0 && syntax->loop_invariants == NULL)
        || (syntax->expression_count != 0 && syntax->expressions == NULL)
        || (syntax->type_count != 0 && syntax->types == NULL)
        || (syntax->type_argument_count != 0 && syntax->type_arguments == NULL)
        || (syntax->type_parameter_count != 0 && syntax->type_parameters == NULL)
        || (syntax->effect_parameter_count != 0 && syntax->effect_parameters == NULL)
        || (syntax->field_count != 0 && syntax->fields == NULL)
        || (syntax->variant_count != 0 && syntax->variants == NULL)
        || (syntax->pattern_count != 0 && syntax->patterns == NULL)
        || (syntax->pattern_binding_count != 0 && syntax->pattern_bindings == NULL)
        || (syntax->match_arm_count != 0 && syntax->match_arms == NULL)
        || (syntax->effect_count != 0 && syntax->effects == NULL)
        || (syntax->capability_member_count != 0
            && syntax->capability_members == NULL)
        || (syntax->trait_method_count != 0 && syntax->trait_methods == NULL)
        || (syntax->contract_clause_count != 0 && syntax->contract_clauses == NULL)
        || (syntax->contract_condition_count != 0
            && syntax->contract_conditions == NULL)
        || hir->definition_count != syntax->item_count
        || hir->resolution_count != syntax->expression_count
        || hir->type_resolution_count != syntax->type_count
        || hir->effect_resolution_count != syntax->effect_count
        || hir->type_effect_resolution_count != syntax->type_count
        || hir->trait_resolution_count != syntax->item_count
        || hir->bound_resolution_count != syntax->type_parameter_count
        || hir->local_count > hir->local_capacity
        || syntax->parameter_count > SIZE_MAX - syntax->argument_count
        || (hir->definition_count != 0 && hir->definitions == NULL)
        || (hir->resolution_count != 0 && hir->resolutions == NULL)
        || (hir->resolution_count != 0 && hir->expression_owners == NULL)
        || (hir->type_resolution_count != 0 && hir->type_resolutions == NULL)
        || (hir->effect_resolution_count != 0 && hir->effect_resolutions == NULL)
        || (hir->type_effect_resolution_count != 0
            && hir->type_effect_resolutions == NULL)
        || (hir->trait_resolution_count != 0 && hir->trait_resolutions == NULL)
        || (hir->bound_resolution_count != 0 && hir->bound_resolutions == NULL)
        || (hir->local_count != 0 && hir->locals == NULL)) {
        sol_type_malformed(checker);
        return false;
    }
    if (!sol_type_validate_trait_method_links(checker)) return false;
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        const SolHirDefinition *definition = &hir->definitions[index];
        if (!sol_type_span_valid(checker->source, item->span)
            || !sol_type_span_valid(checker->source, item->name)
            || !sol_type_span_valid(checker->source, item->return_type)
            || (item->body != SOL_AST_NONE && item->body >= syntax->expression_count)
            || (item->first_parameter != SOL_AST_NONE
                && item->first_parameter >= syntax->parameter_count)
            || (item->return_type_id != SOL_AST_NONE
                && item->return_type_id >= syntax->type_count)
            || (item->first_field != SOL_AST_NONE && item->first_field >= syntax->field_count)
            || (item->first_variant != SOL_AST_NONE
                && item->first_variant >= syntax->variant_count)
            || (item->first_effect != SOL_AST_NONE
                && item->first_effect >= syntax->effect_count)
            || (item->first_member != SOL_AST_NONE
                && item->first_member >= syntax->capability_member_count)
            || (item->first_contract != SOL_AST_NONE
                && item->first_contract >= syntax->contract_clause_count)
            || (item->capability_source != SOL_AST_NONE
                && item->capability_source >= syntax->parameter_count)
            || (item->first_type_parameter != SOL_AST_NONE
                && item->first_type_parameter >= syntax->type_parameter_count)
            || (item->first_effect_parameter != SOL_AST_NONE
                && item->first_effect_parameter >= syntax->effect_parameter_count)
            || (item->first_trait_method != SOL_AST_NONE
                && item->first_trait_method >= syntax->trait_method_count)
            || (item->kind == SOL_ITEM_TYPE
                && item->representation_type >= syntax->type_count)
            || (item->kind == SOL_ITEM_IMPLEMENTATION
                && item->implementation_type >= syntax->type_count)
            || definition->syntax_item != index
            || definition->kind != item->kind
            || !sol_type_span_valid(checker->source, definition->name)
            || !sol_type_span_valid(checker->source, definition->stable_identity)
            || definition->name.start != item->name.start
            || definition->name.end != item->name.end
            || definition->stable_identity.start != item->stable_identity.start
            || definition->stable_identity.end != item->stable_identity.end
            || definition->is_entrypoint != item->is_entrypoint) {
            sol_type_malformed(checker);
            return false;
        }
        if ((item->capability_source != SOL_AST_NONE
                && item->kind != SOL_ITEM_CAPABILITY)
            || (item->capability_source != SOL_AST_NONE
                && (syntax->parameters[item->capability_source].next != SOL_AST_NONE
                    || syntax->parameters[item->capability_source].access
                        != SOL_ACCESS_OWNED
                    || syntax->parameters[item->capability_source].type_id
                        >= syntax->type_count
                    || syntax->types[
                        syntax->parameters[item->capability_source].type_id
                    ].kind != SOL_SYNTAX_TYPE_PATH
                    || !syntax->types[
                        syntax->parameters[item->capability_source].type_id
                    ].is_capability
                    || syntax->types[
                        syntax->parameters[item->capability_source].type_id
                    ].first_argument != SOL_AST_NONE))) {
            sol_type_malformed(checker);
            return false;
        }
        SolCapabilityMemberId member_id = item->first_member;
        size_t member_count = 0;
        while (member_id != SOL_AST_NONE) {
            if (member_id >= syntax->capability_member_count
                || member_count++ >= syntax->capability_member_count
                || syntax->capability_members[member_id].owner_item != index) {
                sol_type_malformed(checker);
                return false;
            }
            member_id = syntax->capability_members[member_id].next;
        }
        if (item->result_authority_parameter != SOL_AST_NONE) {
            SolParameterId parameter = item->first_parameter;
            size_t traversed = 0;
            while (parameter != SOL_AST_NONE
                && parameter != item->result_authority_parameter) {
                if (parameter >= syntax->parameter_count
                    || traversed++ >= syntax->parameter_count) {
                    sol_type_malformed(checker);
                    return false;
                }
                parameter = syntax->parameters[parameter].next;
            }
            if (item->kind != SOL_ITEM_FUNCTION || parameter == SOL_AST_NONE
                || parameter >= syntax->parameter_count
                || item->return_type_id >= syntax->type_count
                || !syntax->types[item->return_type_id].is_capability
                || syntax->parameters[parameter].type_id >= syntax->type_count
                || !syntax->types[syntax->parameters[parameter].type_id].is_capability) {
                sol_type_malformed(checker);
                return false;
            }
        }
    }
    for (size_t index = 0; index < syntax->parameter_count; ++index) {
        const SolParameter *parameter = &syntax->parameters[index];
        if (!sol_type_span_valid(checker->source, parameter->name)
            || !sol_type_span_valid(checker->source, parameter->type)
            || parameter->type_id >= syntax->type_count
            || (int)parameter->access < 0 || parameter->access > SOL_ACCESS_EXCLUSIVE
            || (parameter->next != SOL_AST_NONE && parameter->next >= syntax->parameter_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->type_count; ++index) {
        const SolSyntaxType *type = &syntax->types[index];
        if ((int)type->kind < 0 || type->kind > SOL_SYNTAX_TYPE_TUPLE
            || !sol_type_span_valid(checker->source, type->span)
            || !sol_type_span_valid(checker->source, type->name)
            || type->owner_item >= syntax->item_count
            || (type->has_effect_tail
                && (type->kind != SOL_SYNTAX_TYPE_FUNCTION
                    || !sol_type_span_valid(checker->source, type->effect_tail)
                    || type->effect_tail.start == type->effect_tail.end
                    || type->first_effect != SOL_AST_NONE))
            || (!type->has_effect_tail
                && (type->effect_tail.start != 0 || type->effect_tail.end != 0))
            || (type->first_argument != SOL_AST_NONE
                && type->first_argument >= syntax->type_argument_count)
            || (type->kind == SOL_SYNTAX_TYPE_FUNCTION
                && (type->return_type >= syntax->type_count
                    || (type->first_effect != SOL_AST_NONE
                        && type->first_effect >= syntax->effect_count)))
            || (type->kind == SOL_SYNTAX_TYPE_TUPLE
                && type->first_argument == SOL_AST_NONE)) {
            sol_type_malformed(checker);
            return false;
        }
        if (type->kind == SOL_SYNTAX_TYPE_FUNCTION && type->first_effect != SOL_AST_NONE
            && (syntax->effects[type->first_effect].owner_kind != SOL_EFFECT_OWNER_TYPE
                || syntax->effects[type->first_effect].owner != index)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->type_parameter_count; ++index) {
        const SolTypeParameter *parameter = &syntax->type_parameters[index];
        if (!sol_type_span_valid(checker->source, parameter->name)
            || !sol_type_span_valid(checker->source, parameter->bound)
            || parameter->owner_item >= syntax->item_count
            || (parameter->next != SOL_AST_NONE
                && parameter->next >= syntax->type_parameter_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->effect_parameter_count; ++index) {
        const SolEffectParameter *parameter = &syntax->effect_parameters[index];
        if (!sol_type_span_valid(checker->source, parameter->name)
            || parameter->owner_item >= syntax->item_count
            || syntax->items[parameter->owner_item].kind != SOL_ITEM_FUNCTION
            || syntax->items[parameter->owner_item].first_effect_parameter != index
            || parameter->next != SOL_AST_NONE) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->type_argument_count; ++index) {
        const SolTypeArgument *argument = &syntax->type_arguments[index];
        if (argument->type >= syntax->type_count
            || (int)argument->access < 0 || argument->access > SOL_ACCESS_EXCLUSIVE
            || (argument->next != SOL_AST_NONE
                && argument->next >= syntax->type_argument_count)) {
            sol_type_malformed(checker);
            return false;
        }
        if (argument->access != SOL_ACCESS_OWNED) {
            bool function_parameter = false;
            for (size_t type = 0; type < syntax->type_count; ++type) {
                if (syntax->types[type].kind != SOL_SYNTAX_TYPE_FUNCTION) continue;
                SolTypeArgumentId parameter = syntax->types[type].first_argument;
                size_t traversed = 0;
                while (parameter != SOL_AST_NONE
                    && traversed++ < syntax->type_argument_count) {
                    if (parameter == index) function_parameter = true;
                    parameter = syntax->type_arguments[parameter].next;
                }
            }
            if (!function_parameter) {
                sol_type_malformed(checker);
                return false;
            }
        }
    }
    for (size_t index = 0; index < syntax->field_count; ++index) {
        const SolField *field = &syntax->fields[index];
        if (!sol_type_span_valid(checker->source, field->name)
            || !sol_type_span_valid(checker->source, field->span)
            || field->type >= syntax->type_count
            || (field->next != SOL_AST_NONE && field->next >= syntax->field_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->variant_count; ++index) {
        const SolVariant *variant = &syntax->variants[index];
        if (!sol_type_span_valid(checker->source, variant->name)
            || !sol_type_span_valid(checker->source, variant->span)
            || (variant->first_field != SOL_AST_NONE
                && variant->first_field >= syntax->field_count)
            || (variant->next != SOL_AST_NONE && variant->next >= syntax->variant_count)
            || variant->owner_item >= syntax->item_count
            || syntax->items[variant->owner_item].kind != SOL_ITEM_ENUM) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->pattern_count; ++index) {
        const SolPattern *pattern = &syntax->patterns[index];
        if ((int)pattern->kind < 0 || pattern->kind > SOL_PATTERN_TEXT
            || !sol_type_span_valid(checker->source, pattern->span)
            || !sol_type_span_valid(checker->source, pattern->name)
            || (pattern->first_binding != SOL_AST_NONE
                && pattern->first_binding >= syntax->pattern_binding_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->pattern_binding_count; ++index) {
        const SolPatternBinding *binding = &syntax->pattern_bindings[index];
        if (binding->pattern >= syntax->pattern_count
            || !sol_type_span_valid(checker->source, binding->field)
            || (binding->next != SOL_AST_NONE
                && binding->next >= syntax->pattern_binding_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->match_arm_count; ++index) {
        const SolMatchArm *arm = &syntax->match_arms[index];
        if (arm->pattern >= syntax->pattern_count
            || (arm->guard != SOL_AST_NONE
                && arm->guard >= syntax->expression_count)
            || arm->value >= syntax->expression_count
            || !sol_type_span_valid(checker->source, arm->span)
            || (arm->next != SOL_AST_NONE && arm->next >= syntax->match_arm_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->effect_count; ++index) {
        const SolEffect *effect = &syntax->effects[index];
        if (!sol_type_span_valid(checker->source, effect->name)
            || !sol_type_span_valid(checker->source, effect->argument)
            || !sol_type_span_valid(checker->source, effect->span)
            || (effect->next != SOL_AST_NONE && effect->next >= syntax->effect_count)
            || (int)effect->owner_kind < 0
            || (int)effect->owner_kind < 0 || effect->owner_kind > SOL_EFFECT_OWNER_TYPE
            || (effect->owner_kind == SOL_EFFECT_OWNER_ITEM
                && (effect->owner >= syntax->item_count
                    || syntax->items[effect->owner].kind != SOL_ITEM_FUNCTION))
            || (effect->owner_kind == SOL_EFFECT_OWNER_CAPABILITY_MEMBER
                && effect->owner >= syntax->capability_member_count)
            || (effect->owner_kind == SOL_EFFECT_OWNER_TRAIT_METHOD
                && effect->owner >= syntax->trait_method_count)
            || (effect->owner_kind == SOL_EFFECT_OWNER_TYPE
                && effect->owner >= syntax->type_count)) {
            sol_type_malformed(checker);
            return false;
        }
        bool zero_argument = effect->argument.start == 0 && effect->argument.end == 0;
        bool pure_spelling = sol_type_span_equal(checker->source, effect->name, "pure");
        if (effect->name.start == effect->name.end
            || effect->span.start != effect->name.start
            || (effect->has_argument
                ? (effect->argument.start == effect->argument.end
                    || effect->name.end >= effect->argument.start
                    || effect->argument.end >= effect->span.end)
                : (!zero_argument || effect->span.end != effect->name.end))
            || effect->is_pure != pure_spelling
            ) {
            sol_type_malformed_effect(checker, effect->span);
            return false;
        }
        SolEffectId linked = sol_type_effect_root(syntax, effect);
        size_t traversed = 0;
        bool found = false;
        while (linked != SOL_AST_NONE) {
            if (linked >= syntax->effect_count
                || traversed++ >= syntax->effect_count
                || syntax->effects[linked].owner_kind != effect->owner_kind
                || syntax->effects[linked].owner != effect->owner) {
                sol_type_malformed(checker);
                return false;
            }
            if (linked == index) found = true;
            linked = syntax->effects[linked].next;
        }
        if (!found) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->capability_member_count; ++index) {
        const SolCapabilityMember *member = &syntax->capability_members[index];
        if (!sol_type_span_valid(checker->source, member->name)
            || !sol_type_span_valid(checker->source, member->span)
            || !sol_type_span_valid(checker->source, member->return_type)
            || (member->first_parameter != SOL_AST_NONE
                && member->first_parameter >= syntax->parameter_count)
            || member->return_type_id >= syntax->type_count
            || (member->first_effect != SOL_AST_NONE
                && member->first_effect >= syntax->effect_count)
            || (member->body != SOL_AST_NONE
                && member->body >= syntax->expression_count)
            || (member->next != SOL_AST_NONE
                && member->next >= syntax->capability_member_count)
            || (member->first_contract != SOL_AST_NONE
                && member->first_contract >= syntax->contract_clause_count)
            || member->owner_item >= syntax->item_count
            || syntax->items[member->owner_item].kind != SOL_ITEM_CAPABILITY) {
            sol_type_malformed(checker);
            return false;
        }
        if (syntax->items[member->owner_item].capability_source != SOL_AST_NONE
            && member->body == SOL_AST_NONE) {
            sol_type_malformed(checker);
            return false;
        }
        if (member->result_authority_from_self
            && !syntax->types[member->return_type_id].is_capability) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->trait_method_count; ++index) {
        const SolTraitMethod *method = &syntax->trait_methods[index];
        if (!sol_type_span_valid(checker->source, method->name)
            || !sol_type_span_valid(checker->source, method->span)
            || method->owner_item >= syntax->item_count
            || method->return_type_id >= syntax->type_count
            || (method->first_parameter != SOL_AST_NONE
                && method->first_parameter >= syntax->parameter_count)
            || (method->first_effect != SOL_AST_NONE
                && method->first_effect >= syntax->effect_count)
            || (method->body != SOL_AST_NONE
                && method->body >= syntax->expression_count)
            || (method->next != SOL_AST_NONE
                && method->next >= syntax->trait_method_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->argument_count; ++index) {
        const SolArgument *argument = &syntax->arguments[index];
        if (argument->value >= syntax->expression_count
            || (argument->next != SOL_AST_NONE && argument->next >= syntax->argument_count)
            || (argument->is_named && !sol_type_span_valid(checker->source, argument->name))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->statement_count; ++index) {
        const SolStatement *statement = &syntax->statements[index];
        if ((int)statement->kind < 0 || statement->kind > SOL_STATEMENT_FOR
            || !sol_type_span_valid(checker->source, statement->span)) {
            sol_type_malformed(checker);
            return false;
        }
        SolExprId value = statement->kind == SOL_STATEMENT_LOOP
                || statement->kind == SOL_STATEMENT_WHILE
            ? statement->as.loop_statement.body
            : statement->kind == SOL_STATEMENT_BREAK
                    || statement->kind == SOL_STATEMENT_CONTINUE
                    || statement->kind == SOL_STATEMENT_UNREACHABLE
                ? SOL_AST_NONE
            : statement->kind == SOL_STATEMENT_LET
                || statement->kind == SOL_STATEMENT_VAR
            ? statement->as.let_statement.value
            : statement->kind == SOL_STATEMENT_ASSIGNMENT
                ? statement->as.assignment.value
            : statement->kind == SOL_STATEMENT_FAIL
                ? statement->as.fail_statement.error
            : statement->kind == SOL_STATEMENT_PANIC
                ? statement->as.panic_statement.message
            : statement->kind == SOL_STATEMENT_REQUIRE
                ? statement->as.require_statement.fallback_block
                : statement->as.expression;
        bool binding = statement->kind == SOL_STATEMENT_LET
            || statement->kind == SOL_STATEMENT_VAR;
        bool loop_exit = statement->kind == SOL_STATEMENT_BREAK
            || statement->kind == SOL_STATEMENT_CONTINUE;
        if ((!loop_exit && statement->kind != SOL_STATEMENT_UNREACHABLE
                && value >= syntax->expression_count)
            || (loop_exit && statement->next != SOL_AST_NONE)
            || (loop_exit && statement->as.expression != SOL_AST_NONE)
            || (binding && statement->as.let_statement.type_id != SOL_AST_NONE
                && statement->as.let_statement.type_id >= syntax->type_count)
            || (statement->kind == SOL_STATEMENT_ASSIGNMENT
                && (statement->as.assignment.target >= syntax->expression_count
                    || (statement->as.assignment.operator_kind != SOL_TOKEN_EQUAL
                        && statement->as.assignment.operator_kind
                            != SOL_TOKEN_PLUS_EQUAL
                        && statement->as.assignment.operator_kind
                            != SOL_TOKEN_MINUS_EQUAL
                        && statement->as.assignment.operator_kind
                            != SOL_TOKEN_STAR_EQUAL
                        && statement->as.assignment.operator_kind
                            != SOL_TOKEN_SLASH_EQUAL
                        && statement->as.assignment.operator_kind
                            != SOL_TOKEN_PERCENT_EQUAL)))
            || (statement->kind == SOL_STATEMENT_PANIC
                && (statement->span.end - statement->span.start < 5
                    || !sol_type_span_equal(checker->source,
                        (SolSpan){statement->span.start,
                            statement->span.start + 5}, "panic")))
            || (statement->kind == SOL_STATEMENT_REQUIRE
                && (statement->as.require_statement.condition
                        >= syntax->expression_count
                    || syntax->expressions[value].kind != SOL_EXPR_BLOCK))
            || (statement->next != SOL_AST_NONE && statement->next >= syntax->statement_count)) {
            sol_type_malformed(checker);
            return false;
        }
        if ((statement->kind == SOL_STATEMENT_LOOP
                || statement->kind == SOL_STATEMENT_WHILE)
            && (value >= syntax->expression_count
                || syntax->expressions[value].kind != SOL_EXPR_BLOCK
                || (statement->kind == SOL_STATEMENT_LOOP
                    && statement->as.loop_statement.condition != SOL_AST_NONE)
                || (statement->kind == SOL_STATEMENT_WHILE
                    && statement->as.loop_statement.condition
                        >= syntax->expression_count))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->loop_invariant_count; ++index) {
        const SolLoopInvariant *invariant = &syntax->loop_invariants[index];
        if (invariant->expression >= syntax->expression_count
            || !sol_type_span_valid(checker->source, invariant->span)
            || (invariant->next != SOL_AST_NONE
                && invariant->next >= syntax->loop_invariant_count)) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const SolExpr *expression = &syntax->expressions[index];
        bool valid = (int)expression->kind >= 0
            && expression->kind <= SOL_EXPR_RECORD_UPDATE
            && sol_type_span_valid(checker->source, expression->span);
        switch (expression->kind) {
            case SOL_EXPR_COLLECTION:
            case SOL_EXPR_ITERATION:
                valid = valid && sol_syntax_data_expression_valid(syntax, expression);
                break;
            case SOL_EXPR_UNARY:
                valid = valid && expression->as.unary.operand < syntax->expression_count;
                break;
            case SOL_EXPR_BINARY:
                valid = valid
                    && expression->as.binary.left < syntax->expression_count
                    && expression->as.binary.right < syntax->expression_count;
                break;
            case SOL_EXPR_CALL:
                valid = valid
                    && expression->as.call.callee < syntax->expression_count
                    && (expression->as.call.first_argument == SOL_AST_NONE
                        || expression->as.call.first_argument < syntax->argument_count);
                break;
            case SOL_EXPR_TUPLE:
                valid = valid
                    && expression->as.tuple.first_element < syntax->argument_count;
                break;
            case SOL_EXPR_TYPE_APPLICATION:
                valid = valid
                    && expression->as.type_application.base < syntax->expression_count
                    && expression->as.type_application.first_argument
                        < syntax->type_argument_count;
                break;
            case SOL_EXPR_FIELD:
                valid = valid && expression->as.field.base < syntax->expression_count
                    && sol_type_span_valid(checker->source, expression->as.field.name)
                    && expression->as.field.name.start < expression->as.field.name.end;
                break;
            case SOL_EXPR_RECORD:
                valid = valid
                    && expression->as.record.type < syntax->expression_count
                    && (expression->as.record.first_field == SOL_AST_NONE
                        || expression->as.record.first_field < syntax->argument_count);
                break;
            case SOL_EXPR_RECORD_UPDATE:
                valid = valid
                    && expression->as.record_update.base < syntax->expression_count
                    && expression->as.record_update.first_field < syntax->argument_count;
                break;
            case SOL_EXPR_IF:
                valid = valid
                    && expression->as.if_expr.condition < syntax->expression_count
                    && expression->as.if_expr.then_branch < syntax->expression_count
                    && expression->as.if_expr.else_branch < syntax->expression_count;
                break;
            case SOL_EXPR_MATCH:
                valid = valid
                    && expression->as.match_expr.scrutinee < syntax->expression_count
                    && (expression->as.match_expr.first_arm == SOL_AST_NONE
                        || expression->as.match_expr.first_arm < syntax->match_arm_count);
                break;
            case SOL_EXPR_BLOCK:
                valid = valid
                    && (expression->as.block.first_statement == SOL_AST_NONE
                        || expression->as.block.first_statement < syntax->statement_count);
                break;
            case SOL_EXPR_TRY:
                valid = valid
                    && expression->as.try_expr.call < syntax->expression_count
                    && (expression->as.try_expr.first_arm == SOL_AST_NONE
                        || expression->as.try_expr.first_arm < syntax->match_arm_count);
                break;
            case SOL_EXPR_HANDLE:
                valid = valid
                    && sol_type_span_valid(
                        checker->source,
                        expression->as.handle.effect_name
                    )
                    && expression->as.handle.effect_name.start
                        < expression->as.handle.effect_name.end
                    && expression->as.handle.authority < syntax->expression_count
                    && expression->as.handle.provider < syntax->expression_count
                    && expression->as.handle.body < syntax->expression_count
                    && syntax->expressions[expression->as.handle.body].kind == SOL_EXPR_BLOCK;
                break;
            case SOL_EXPR_OLD:
                valid = valid && expression->as.old_expression < syntax->expression_count;
                break;
            default:
                break;
        }
        SolResolution resolution = hir->resolutions[index];
        valid = valid
            && (int)resolution.kind >= 0
            && resolution.kind <= SOL_RESOLUTION_REFINEMENT_SELF;
        if (resolution.kind == SOL_RESOLUTION_DEFINITION) {
            valid = valid && resolution.target < hir->definition_count;
        } else if (resolution.kind == SOL_RESOLUTION_LOCAL) {
            valid = valid && resolution.target < hir->local_count;
        } else if (resolution.kind == SOL_RESOLUTION_REFINEMENT_SELF) {
            valid = valid && resolution.target < syntax->item_count
                && syntax->items[resolution.target].kind == SOL_ITEM_TYPE
                && syntax->items[resolution.target].flavor == SOL_TYPE_DECLARATION_REFINED
                && hir->expression_owners[index] == resolution.target;
        }
        if (!valid) {
            sol_type_malformed(checker);
            return false;
        }
        if (hir->expression_owners[index] >= hir->definition_count) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->type_count; ++index) {
        SolTypeResolution resolution = hir->type_resolutions[index];
        const SolSyntaxType *type = &syntax->types[index];
        if ((int)resolution.kind < 0 || resolution.kind > SOL_TYPE_RESOLUTION_SELF
            || (resolution.kind == SOL_TYPE_RESOLUTION_BUILTIN
                && resolution.target > SOL_TYPE_BUILTIN_TEXT)
            || (resolution.kind == SOL_TYPE_RESOLUTION_DEFINITION
                && resolution.target >= hir->definition_count)
            || (resolution.kind == SOL_TYPE_RESOLUTION_PARAMETER
                && resolution.target >= syntax->type_parameter_count)
            || (resolution.kind == SOL_TYPE_RESOLUTION_SELF
                && (resolution.target >= syntax->item_count
                    || (syntax->items[resolution.target].kind != SOL_ITEM_TRAIT
                        && syntax->items[resolution.target].kind
                            != SOL_ITEM_IMPLEMENTATION)))) {
            sol_type_malformed(checker);
            return false;
        }
        if (type->kind != SOL_SYNTAX_TYPE_PATH) {
            if (resolution.kind != SOL_TYPE_RESOLUTION_ERROR) {
                sol_type_malformed(checker);
                return false;
            }
            continue;
        }
        if (resolution.kind == SOL_TYPE_RESOLUTION_PARAMETER) {
            const SolTypeParameter *parameter
                = &syntax->type_parameters[resolution.target];
            if (parameter->owner_item != type->owner_item
                || !sol_type_path_equal(checker->source, parameter->name, type->name)) {
                sol_type_malformed(checker);
                return false;
            }
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_DEFINITION) {
            const SolHirDefinition *definition = &hir->definitions[resolution.target];
                if ((definition->kind != SOL_ITEM_RECORD
                    && definition->kind != SOL_ITEM_ENUM
                    && definition->kind != SOL_ITEM_TYPE
                    && definition->kind != SOL_ITEM_CAPABILITY)
                || !sol_type_path_equal(checker->source, definition->name, type->name)) {
                sol_type_malformed(checker);
                return false;
            }
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_BUILTIN) {
            const char *name = resolution.target == SOL_TYPE_BUILTIN_INT64
                ? "Int64"
                : resolution.target == SOL_TYPE_BUILTIN_BOOL
                    ? "Bool"
                    : "Text";
            if (!sol_type_span_equal(checker->source, type->name, name)) {
                sol_type_malformed(checker);
                return false;
            }
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_ERROR) {
            bool resolvable = sol_type_span_equal(checker->source, type->name, "Int64")
                || sol_type_span_equal(checker->source, type->name, "Bool")
                || sol_type_span_equal(checker->source, type->name, "Text");
            SolTypeParameterId parameter
                = syntax->items[type->owner_item].first_type_parameter;
            size_t traversed = 0;
            while (!resolvable && parameter != SOL_AST_NONE) {
                if (parameter >= syntax->type_parameter_count
                    || traversed++ >= syntax->type_parameter_count) {
                    sol_type_malformed(checker);
                    return false;
                }
                resolvable = sol_type_path_equal(
                    checker->source,
                    syntax->type_parameters[parameter].name,
                    type->name
                );
                parameter = syntax->type_parameters[parameter].next;
            }
            for (size_t definition = 0;
                !resolvable && definition < hir->definition_count;
                ++definition) {
                SolItemKind kind = hir->definitions[definition].kind;
                /* A type declared in another module is visible only through
                   a `use`, so failing to resolve it is an ordinary error. */
                resolvable = sol_type_same_module(
                        checker, type->owner_item, definition
                    )
                    && (kind == SOL_ITEM_RECORD || kind == SOL_ITEM_ENUM
                        || kind == SOL_ITEM_TYPE
                        || kind == SOL_ITEM_CAPABILITY)
                    && sol_type_path_equal(
                        checker->source,
                        hir->definitions[definition].name,
                        type->name
                    );
            }
            if (resolvable) {
                sol_type_malformed(checker);
                return false;
            }
        } else if (!sol_type_span_equal(checker->source, type->name, "Self")) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->effect_count; ++index) {
        const SolEffect *effect = &syntax->effects[index];
        SolEffectResolution resolution = hir->effect_resolutions[index];
        SolDefId owner = SOL_AST_NONE;
        if (effect->owner_kind == SOL_EFFECT_OWNER_ITEM) {
            owner = effect->owner;
        } else if (effect->owner_kind == SOL_EFFECT_OWNER_TYPE
            && effect->owner < syntax->type_count) {
            owner = syntax->types[effect->owner].owner_item;
        }
        SolEffectParameterId parameter = owner < syntax->item_count
            ? syntax->items[owner].first_effect_parameter
            : SOL_AST_NONE;
        bool parameter_use = !effect->is_pure && parameter != SOL_AST_NONE
            && sol_type_path_equal(
                checker->source,
                syntax->effect_parameters[parameter].name,
                effect->name
            );
        if ((int)resolution.kind < 0 || resolution.kind > SOL_EFFECT_RESOLUTION_ERROR
            || (parameter_use
                && (resolution.kind != SOL_EFFECT_RESOLUTION_PARAMETER
                    || resolution.target != parameter))
            || (!parameter_use
                && (resolution.kind != SOL_EFFECT_RESOLUTION_ATOM
                    || resolution.target != SOL_AST_NONE))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < syntax->type_count; ++index) {
        const SolSyntaxType *type = &syntax->types[index];
        SolEffectResolution resolution = hir->type_effect_resolutions[index];
        SolEffectParameterId parameter = syntax->items[
            type->owner_item
        ].first_effect_parameter;
        bool parameter_use = type->has_effect_tail && parameter != SOL_AST_NONE
            && sol_type_path_equal(
                checker->source,
                syntax->effect_parameters[parameter].name,
                type->effect_tail
            );
        if ((int)resolution.kind < 0 || resolution.kind > SOL_EFFECT_RESOLUTION_ERROR
            || (parameter_use
                && (resolution.kind != SOL_EFFECT_RESOLUTION_PARAMETER
                    || resolution.target != parameter))
            || (!parameter_use
                && (resolution.kind != SOL_EFFECT_RESOLUTION_ERROR
                    || resolution.target != SOL_AST_NONE))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < hir->local_count; ++index) {
        const SolHirLocal *local = &hir->locals[index];
        if ((int)local->kind < 0 || local->kind > SOL_LOCAL_PATTERN
            || local->owner >= hir->definition_count
            || (int)local->access < 0 || local->access > SOL_ACCESS_EXCLUSIVE
            || (local->kind == SOL_LOCAL_PARAMETER
                && (local->syntax_id >= syntax->parameter_count
                    || local->access != syntax->parameters[local->syntax_id].access))
            || (local->kind != SOL_LOCAL_PARAMETER
                && local->access != SOL_ACCESS_OWNED)
            || (local->kind == SOL_LOCAL_BINDING
                && (local->syntax_id >= syntax->statement_count
                    || (syntax->statements[local->syntax_id].kind != SOL_STATEMENT_LET
                        && syntax->statements[local->syntax_id].kind
                            != SOL_STATEMENT_VAR)
                    || local->mutable != (syntax->statements[
                        local->syntax_id].kind == SOL_STATEMENT_VAR)))
            || (local->kind != SOL_LOCAL_BINDING && local->mutable)
            || (local->kind == SOL_LOCAL_PATTERN
                && (local->syntax_id >= syntax->pattern_count
                    || syntax->patterns[local->syntax_id].kind
                        != SOL_PATTERN_BINDING))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < hir->trait_resolution_count; ++index) {
        SolResolution resolution = hir->trait_resolutions[index];
        bool implementation = syntax->items[index].kind == SOL_ITEM_IMPLEMENTATION;
        if ((!implementation && (resolution.kind != SOL_RESOLUTION_NOT_APPLICABLE
                || resolution.target != SOL_AST_NONE))
            || (implementation && (resolution.kind != SOL_RESOLUTION_DEFINITION
                || resolution.target >= syntax->item_count
                || syntax->items[resolution.target].kind != SOL_ITEM_TRAIT))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    for (size_t index = 0; index < hir->bound_resolution_count; ++index) {
        SolResolution resolution = hir->bound_resolutions[index];
        bool bounded = syntax->type_parameters[index].bound.start
            != syntax->type_parameters[index].bound.end;
        if ((!bounded && (resolution.kind != SOL_RESOLUTION_NOT_APPLICABLE
                || resolution.target != SOL_AST_NONE))
            || (bounded && (resolution.kind != SOL_RESOLUTION_DEFINITION
                || resolution.target >= syntax->item_count
                || syntax->items[resolution.target].kind != SOL_ITEM_TRAIT))) {
            sol_type_malformed(checker);
            return false;
        }
    }
    if (!sol_syntax_contracts_validate(checker->source, syntax)) {
        sol_type_malformed(checker);
        return false;
    }
    return true;
}

void sol_type_table_init(SolTypeTable *table) {
    memset(table, 0, sizeof(*table));
}

void sol_type_table_free(SolTypeTable *table) {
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
    free(table->provenances);
    free(table->provenance_roots);
    free(table->handlers);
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

const SolTypeApplication *sol_type_application(
    const SolTypeTable *table,
    SolType type
) {
    if (table == NULL || type.kind != SOL_TYPE_APPLICATION
        || table->type_application_count > table->type_application_capacity
        || (table->type_application_capacity != 0 && table->type_applications == NULL)
        || type.definition >= table->type_application_count) {
        return NULL;
    }
    const SolTypeApplication *application = &table->type_applications[type.definition];
    if ((int)application->constructor < 0
        || application->constructor > SOL_TYPE_CONSTRUCTOR_TUPLE
        || application->argument_count == 0
        || (application->constructor == SOL_TYPE_CONSTRUCTOR_USER
            && application->definition == SOL_AST_NONE)
        || (application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE
            && (application->definition != SOL_AST_NONE
                || application->argument_count < 2
                || application->argument_count > 16))) return NULL;
    return application;
}

bool sol_type_application_arguments(
    const SolTypeTable *table,
    SolType type,
    const SolType **arguments,
    size_t *count
) {
    if (arguments != NULL) *arguments = NULL;
    if (count != NULL) *count = 0;
    const SolTypeApplication *application = sol_type_application(table, type);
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

bool sol_type_call_instantiation_arguments(
    const SolTypeTable *table,
    SolExprId expression,
    const SolType **arguments,
    size_t *count
) {
    if (arguments != NULL) *arguments = NULL;
    if (count != NULL) *count = 0;
    const SolCallInstantiation *instantiation = sol_type_call_instantiation(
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

const SolVariantConstructor *sol_type_variant_constructor(
    const SolTypeTable *table,
    SolType type
) {
    if (table == NULL || type.kind != SOL_TYPE_VARIANT
        || table->variant_constructor_count > table->variant_constructor_capacity
        || type.definition >= table->variant_constructor_count
        || table->variant_constructors == NULL) return NULL;
    return &table->variant_constructors[type.definition];
}

const SolTypeRepresentation *sol_type_representation(
    const SolTypeTable *table,
    SolDefId definition
) {
    if (table == NULL || table->representation_count != table->definition_count
        || definition >= table->representation_count || table->representations == NULL) {
        return NULL;
    }
    const SolTypeRepresentation *representation = &table->representations[definition];
    if ((representation->flavor != SOL_TYPE_DECLARATION_DISTINCT
            && representation->flavor != SOL_TYPE_DECLARATION_REFINED)
        || (int)representation->representation.kind < 0
        || (int)representation->representation.kind < 0
        || representation->representation.kind > SOL_TYPE_TRAIT_METHOD
        || representation->representation.kind == SOL_TYPE_UNKNOWN
        || representation->representation.kind == SOL_TYPE_ERROR
        || representation->representation.kind == SOL_TYPE_NEVER) return NULL;
    return representation;
}

const SolTypeConstruction *sol_type_construction(
    const SolTypeTable *table,
    SolExprId expression
) {
    if (table == NULL || table->construction_count != table->expression_count
        || expression >= table->construction_count || table->constructions == NULL) {
        return NULL;
    }
    const SolTypeConstruction *construction = &table->constructions[expression];
    const SolTypeRepresentation *representation = construction->definition == SOL_AST_NONE
        ? NULL
        : sol_type_representation(table, construction->definition);
    if (construction->definition == SOL_AST_NONE
        || construction->definition >= table->representation_count
        || representation == NULL
        || (representation->flavor != SOL_TYPE_DECLARATION_DISTINCT
            && representation->flavor != SOL_TYPE_DECLARATION_REFINED)
        || (construction->result.kind != SOL_TYPE_NOMINAL
            && construction->result.kind != SOL_TYPE_APPLICATION)
        || (int)construction->representation.kind < 0
        || (int)construction->representation.kind < 0
        || construction->representation.kind > SOL_TYPE_TRAIT_METHOD
        || construction->representation.kind == SOL_TYPE_UNKNOWN
        || construction->representation.kind == SOL_TYPE_ERROR
        || construction->representation.kind == SOL_TYPE_NEVER) return NULL;
    SolDefId result_definition = construction->result.kind == SOL_TYPE_NOMINAL
        ? construction->result.definition
        : SOL_AST_NONE;
    if (construction->result.kind == SOL_TYPE_APPLICATION) {
        const SolTypeApplication *application = sol_type_application(
            table, construction->result
        );
        if (application == NULL || application->constructor != SOL_TYPE_CONSTRUCTOR_USER) {
            return NULL;
        }
        result_definition = application->definition;
    }
    if (result_definition != construction->definition) return NULL;
    return construction;
}

bool sol_type_exact_reference_valid(
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolType type
) {
    if (syntax == NULL || table == NULL || (int)type.kind < 0
        || type.kind > SOL_TYPE_TRAIT_METHOD || type.kind == SOL_TYPE_UNKNOWN
        || type.kind == SOL_TYPE_ERROR || type.kind == SOL_TYPE_NEVER) return false;
    switch (type.kind) {
        case SOL_TYPE_NOMINAL:
            return type.definition < syntax->item_count
                && syntax->items != NULL
                && (syntax->items[type.definition].kind == SOL_ITEM_RECORD
                    || syntax->items[type.definition].kind == SOL_ITEM_ENUM
                    || syntax->items[type.definition].kind == SOL_ITEM_TYPE
                    || syntax->items[type.definition].kind == SOL_ITEM_CAPABILITY);
        case SOL_TYPE_APPLICATION:
            return type.definition < table->type_application_count;
        case SOL_TYPE_FUNCTION:
            return type.definition < syntax->item_count && syntax->items != NULL
                && syntax->items[type.definition].kind == SOL_ITEM_FUNCTION;
        case SOL_TYPE_FUNCTION_SIGNATURE:
            return type.definition < table->function_type_count;
        case SOL_TYPE_CAPABILITY_OPERATION:
            return type.definition < syntax->capability_member_count;
        case SOL_TYPE_VARIANT:
            return type.definition < table->variant_constructor_count;
        case SOL_TYPE_PARAMETER:
            return type.definition < syntax->type_parameter_count;
        case SOL_TYPE_SELF:
            return type.definition < syntax->item_count;
        case SOL_TYPE_TRAIT_METHOD:
            return type.definition < syntax->trait_method_count;
        default:
            return type.definition == 0;
    }
}

const SolCallInstantiation *sol_type_call_instantiation(
    const SolTypeTable *table,
    SolExprId expression
) {
    if (table == NULL || table->call_instantiation_count != table->expression_count
        || expression >= table->call_instantiation_count
        || table->call_instantiations == NULL
        || table->call_instantiations[expression].function == SOL_AST_NONE) {
        return NULL;
    }
    return &table->call_instantiations[expression];
}

SolResolution sol_type_path_resolution(
    const SolHirModule *hir,
    const SolTypeTable *table,
    SolExprId expression
) {
    if (hir == NULL || expression >= hir->resolution_count) {
        return (SolResolution){.kind = SOL_RESOLUTION_ERROR};
    }
    SolResolution resolution = hir->resolutions[expression];
    if (table != NULL && expression < table->overload_count
        && table->overloads[expression] != SOL_AST_NONE
        && resolution.kind == SOL_RESOLUTION_DEFINITION) {
        resolution.target = table->overloads[expression];
    }
    return resolution;
}

const SolMethodResolution *sol_type_method_resolution(
    const SolTypeTable *table,
    SolExprId call
) {
    if (table == NULL || table->method_resolution_count != table->expression_count
        || call >= table->method_resolution_count || table->method_resolutions == NULL
        || table->method_resolutions[call].kind == SOL_METHOD_RESOLUTION_NONE) return NULL;
    return &table->method_resolutions[call];
}

bool sol_type_provenance(
    const SolTypeTable *table,
    SolProvenanceId id,
    SolProvenance *provenance
) {
    if (provenance != NULL) *provenance = (SolProvenance){0};
    if (table == NULL || provenance == NULL
        || table->provenance_count > table->provenance_capacity
        || table->provenance_root_count > table->provenance_root_capacity
        || table->provenance_root_count > SIZE_MAX / sizeof(*table->provenance_roots)
        || id >= table->provenance_count || table->provenances == NULL
        || table->provenance_roots == NULL) {
        return false;
    }
    SolProvenanceSet set = table->provenances[id];
    if (set.root_count == 0 || set.root_offset > table->provenance_root_count
        || set.root_count > table->provenance_root_count - set.root_offset) {
        return false;
    }
    provenance->roots = table->provenance_roots + set.root_offset;
    provenance->count = set.root_count;
    return true;
}

static SolDefId sol_type_metadata_nominal_definition(
    const SolTypeTable *table, SolType type
) {
    if (type.kind == SOL_TYPE_NOMINAL) return type.definition;
    const SolTypeApplication *application = sol_type_application(table, type);
    return application != NULL && application->constructor == SOL_TYPE_CONSTRUCTOR_USER
        ? application->definition : SOL_AST_NONE;
}

static bool sol_type_argument_chain_contains(
    const SolSyntaxTree *syntax, SolArgumentId first, SolArgumentId target
) {
    size_t traversed = 0;
    while (first != SOL_AST_NONE) {
        if (first >= syntax->argument_count || traversed++ >= syntax->argument_count) {
            return false;
        }
        if (first == target) return true;
        first = syntax->arguments[first].next;
    }
    return false;
}

static bool sol_type_metadata_span_equal(
    const SolSource *source, SolSpan left, SolSpan right
) {
    size_t left_length = left.end >= left.start ? left.end - left.start : SIZE_MAX;
    size_t right_length = right.end >= right.start ? right.end - right.start : SIZE_MAX;
    return source != NULL && source->text != NULL && left_length == right_length
        && left.end <= source->length && right.end <= source->length
        && memcmp(source->text + left.start, source->text + right.start,
            left_length) == 0;
}

static bool sol_type_metadata_substituted_equal(
    const SolSyntaxTree *syntax, const SolTypeTable *table,
    SolType actual, SolType template, SolType owner_type, SolDefId owner,
    size_t depth
) {
    if (depth >= 64) return false;
    if (template.kind == SOL_TYPE_PARAMETER && template.definition
            < syntax->type_parameter_count
        && syntax->type_parameters[template.definition].owner_item == owner) {
        const SolTypeApplication *application = sol_type_application(table, owner_type);
        if (application == NULL || application->constructor
                != SOL_TYPE_CONSTRUCTOR_USER || application->definition != owner) {
            return false;
        }
        SolTypeParameterId parameter = syntax->items[owner].first_type_parameter;
        for (size_t ordinal = 0; ordinal < application->argument_count; ++ordinal) {
            if (parameter == SOL_AST_NONE || parameter >= syntax->type_parameter_count) {
                return false;
            }
            if (parameter == template.definition) {
                return sol_type_exact_equal(actual, table->type_application_arguments[
                    application->argument_offset + ordinal]);
            }
            parameter = syntax->type_parameters[parameter].next;
        }
        return false;
    }
    if (template.kind != SOL_TYPE_APPLICATION) return sol_type_exact_equal(actual, template);
    const SolTypeApplication *expected_application = sol_type_application(table, template);
    const SolTypeApplication *actual_application = sol_type_application(table, actual);
    if (expected_application == NULL || actual_application == NULL
        || expected_application->constructor != actual_application->constructor
        || expected_application->definition != actual_application->definition
        || expected_application->argument_count != actual_application->argument_count) {
        return false;
    }
    for (size_t index = 0; index < expected_application->argument_count; ++index) {
        if (!sol_type_metadata_substituted_equal(syntax, table,
            table->type_application_arguments[actual_application->argument_offset + index],
            table->type_application_arguments[expected_application->argument_offset + index],
            owner_type, owner, depth + 1)) return false;
    }
    return true;
}

bool sol_type_resolution_metadata_valid(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolTypeTable *table
) {
    if (source == NULL || source->text == NULL || syntax == NULL || table == NULL
        || syntax->item_count > syntax->item_capacity
        || syntax->argument_count > syntax->argument_capacity
        || syntax->field_count > syntax->field_capacity
        || syntax->variant_count > syntax->variant_capacity
        || syntax->pattern_count > syntax->pattern_capacity
        || syntax->pattern_binding_count > syntax->pattern_binding_capacity
        || syntax->match_arm_count > syntax->match_arm_capacity
        || (syntax->item_count != 0 && syntax->items == NULL)
        || table->member_resolution_count != syntax->expression_count
        || table->tuple_projection_count != syntax->expression_count
        || table->pattern_resolution_count != syntax->pattern_count
        || table->pattern_child_resolution_count != syntax->pattern_binding_count
        || table->argument_resolution_count != syntax->argument_count
        || (table->member_resolution_count != 0
            && (table->field_resolutions == NULL || table->variant_resolutions == NULL))
        || (table->tuple_projection_count != 0 && table->tuple_projections == NULL)
        || (table->pattern_resolution_count != 0
            && (table->pattern_variant_resolutions == NULL
                || table->pattern_types == NULL))
        || (table->pattern_child_resolution_count != 0
            && (table->pattern_field_resolutions == NULL
                || table->pattern_tuple_ordinals == NULL))
        || (table->argument_resolution_count != 0
            && table->argument_field_resolutions == NULL)
        || (syntax->expression_count != 0 && syntax->expressions == NULL)
        || (syntax->argument_count != 0 && syntax->arguments == NULL)
        || (syntax->field_count != 0 && syntax->fields == NULL)
        || (syntax->variant_count != 0 && syntax->variants == NULL)
        || (syntax->pattern_count != 0 && syntax->patterns == NULL)
        || (syntax->pattern_binding_count != 0
            && syntax->pattern_bindings == NULL)
        || (syntax->match_arm_count != 0 && syntax->match_arms == NULL)
        || table->expression_count != syntax->expression_count
        || table->declared_type_count != syntax->type_count
        || (table->declared_type_count != 0 && table->declared_types == NULL)
        || table->type_application_count > table->type_application_capacity
        || table->type_application_argument_count
            > table->type_application_argument_capacity
        || table->variant_constructor_count > table->variant_constructor_capacity
        || (table->type_application_count != 0 && table->type_applications == NULL)
        || (table->type_application_argument_count != 0
            && table->type_application_arguments == NULL)
        || (table->variant_constructor_count != 0
            && table->variant_constructors == NULL)
        || (table->expression_count != 0 && table->expressions == NULL)) return false;
    for (size_t expression = 0; expression < syntax->expression_count; ++expression) {
        SolFieldId field = table->field_resolutions[expression];
        SolVariantId variant = table->variant_resolutions[expression];
        size_t projection = table->tuple_projections[expression];
        if (projection != SOL_AST_NONE) {
            if (syntax->expressions[expression].kind != SOL_EXPR_FIELD) return false;
            SolExprId base = syntax->expressions[expression].as.field.base;
            const SolTypeApplication *tuple = base < table->expression_count
                ? sol_type_application(table, table->expressions[base]) : NULL;
            if (tuple == NULL || tuple->constructor != SOL_TYPE_CONSTRUCTOR_TUPLE
                || tuple->definition != SOL_AST_NONE
                || tuple->argument_count < 2 || tuple->argument_count > 16
                || projection >= tuple->argument_count
                || field != SOL_AST_NONE || variant != SOL_AST_NONE) return false;
        } else if (syntax->expressions[expression].kind == SOL_EXPR_FIELD) {
            SolExprId base = syntax->expressions[expression].as.field.base;
            const SolTypeApplication *tuple = base < table->expression_count
                ? sol_type_application(table, table->expressions[base]) : NULL;
            if (tuple != NULL && tuple->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE) return false;
        }
        if (field != SOL_AST_NONE) {
            if (syntax->expressions[expression].kind != SOL_EXPR_FIELD
                || field >= syntax->field_count) return false;
            SolExprId base = syntax->expressions[expression].as.field.base;
            if (base >= table->expression_count
                || syntax->fields[field].type >= table->declared_type_count
                || sol_type_metadata_nominal_definition(
                    table, table->expressions[base]
                ) == SOL_AST_NONE) return false;
            SolDefId owner = sol_type_metadata_nominal_definition(
                table, table->expressions[base]
            );
            if (owner >= syntax->item_count || syntax->items[owner].kind != SOL_ITEM_RECORD) {
                return false;
            }
            bool found = false;
            size_t traversed = 0;
            for (SolFieldId current = syntax->items[owner].first_field;
                current != SOL_AST_NONE;
                current = syntax->fields[current].next) {
                if (current >= syntax->field_count
                    || traversed++ >= syntax->field_count) return false;
                found = found || current == field;
            }
            if (!found) return false;
        }
        if (variant != SOL_AST_NONE) {
            if (syntax->expressions[expression].kind != SOL_EXPR_FIELD
                || variant >= syntax->variant_count) return false;
            SolExprId base = syntax->expressions[expression].as.field.base;
            if (base >= table->expression_count
                || syntax->variants[variant].owner_item
                    != sol_type_metadata_nominal_definition(
                        table, table->expressions[base]
                    )) return false;
        }
    }
    for (size_t argument = 0; argument < syntax->argument_count; ++argument) {
        SolFieldId field = table->argument_field_resolutions[argument];
        if (field == SOL_AST_NONE) continue;
        if (field >= syntax->field_count) return false;
        bool found_owner = false;
        for (size_t expression = 0; expression < syntax->expression_count; ++expression) {
            const SolExpr *candidate = &syntax->expressions[expression];
            SolArgumentId first = candidate->kind == SOL_EXPR_RECORD
                ? candidate->as.record.first_field
                : candidate->kind == SOL_EXPR_RECORD_UPDATE
                ? candidate->as.record_update.first_field
                : candidate->kind == SOL_EXPR_CALL
                    ? candidate->as.call.first_argument : SOL_AST_NONE;
            if (first == SOL_AST_NONE
                || !sol_type_argument_chain_contains(syntax, first, argument)) continue;
            SolDefId owner = SOL_AST_NONE;
            SolVariantId receiving_variant = SOL_AST_NONE;
            if (candidate->kind == SOL_EXPR_RECORD
                || candidate->kind == SOL_EXPR_RECORD_UPDATE) {
                owner = sol_type_metadata_nominal_definition(
                    table, table->expressions[expression]
                );
                /* An update of a distinct or refined value names the fields
                   of the record it wraps. */
                const SolTypeRepresentation *wrapped
                    = candidate->kind == SOL_EXPR_RECORD_UPDATE
                        && owner < syntax->item_count
                        && syntax->items[owner].kind == SOL_ITEM_TYPE
                    ? sol_type_representation(table, owner) : NULL;
                if (wrapped != NULL) {
                    owner = sol_type_metadata_nominal_definition(
                        table, wrapped->representation);
                }
            } else {
                SolExprId callee = candidate->as.call.callee;
                if (callee < table->expression_count
                    && table->expressions[callee].kind == SOL_TYPE_VARIANT) {
                    const SolVariantConstructor *constructor = sol_type_variant_constructor(
                        table, table->expressions[callee]
                    );
                    if (constructor != NULL && constructor->variant < syntax->variant_count) {
                        receiving_variant = constructor->variant;
                        owner = syntax->variants[constructor->variant].owner_item;
                    }
                }
            }
            if (owner == SOL_AST_NONE) continue;
            bool owner_field = false;
            if (owner < syntax->item_count && syntax->items[owner].kind == SOL_ITEM_RECORD) {
                size_t traversed = 0;
                for (SolFieldId current = syntax->items[owner].first_field;
                    current != SOL_AST_NONE;
                    current = syntax->fields[current].next) {
                    if (current >= syntax->field_count
                        || traversed++ >= syntax->field_count) return false;
                    owner_field = owner_field || current == field;
                }
            }
            if (!owner_field && receiving_variant != SOL_AST_NONE) {
                size_t traversed = 0;
                for (SolFieldId current = syntax->variants[receiving_variant].first_field;
                    current != SOL_AST_NONE;
                    current = syntax->fields[current].next) {
                    if (current >= syntax->field_count
                        || traversed++ >= syntax->field_count) return false;
                    owner_field = owner_field || current == field;
                }
            }
            found_owner = found_owner || owner_field;
        }
        if (!found_owner) return false;
    }
    for (size_t pattern = 0; pattern < syntax->pattern_count; ++pattern) {
        SolVariantId variant = table->pattern_variant_resolutions[pattern];
        SolType expected = table->pattern_types[pattern];
        if (!sol_type_exact_reference_valid(syntax, table, expected)) return false;
        if (variant == SOL_AST_NONE) {
            /* A bare name that is no variant is a test for an error type. */
            if (syntax->patterns[pattern].kind == SOL_PATTERN_VARIANT
                && (table->pattern_type_tests == NULL
                    || !table->pattern_type_tests[pattern]
                    || syntax->patterns[pattern].first_binding != SOL_AST_NONE)) {
                return false;
            }
            continue;
        }
        if (table->pattern_type_tests != NULL && table->pattern_type_tests[pattern]) {
            return false;
        }
        if (variant >= syntax->variant_count
            || syntax->patterns[pattern].kind != SOL_PATTERN_VARIANT) return false;
        if (syntax->variants[variant].owner_item
            != sol_type_metadata_nominal_definition(table, expected)) return false;
        if (!sol_type_metadata_span_equal(source, syntax->patterns[pattern].name,
            syntax->variants[variant].name)) return false;
    }
    for (size_t child = 0; child < syntax->pattern_binding_count; ++child) {
        SolFieldId field = table->pattern_field_resolutions[child];
        size_t ordinal = table->pattern_tuple_ordinals[child];
        if (field != SOL_AST_NONE && ordinal != SOL_AST_NONE) return false;
        if (field != SOL_AST_NONE && field >= syntax->field_count) return false;
        if (ordinal != SOL_AST_NONE && ordinal >= 16) return false;
        size_t parent_count = 0;
        for (size_t pattern = 0; pattern < syntax->pattern_count; ++pattern) {
            SolPatternBindingId current = syntax->patterns[pattern].first_binding;
            size_t traversed = 0;
            size_t position = 0;
            while (current != SOL_AST_NONE) {
                if (current >= syntax->pattern_binding_count
                    || traversed++ >= syntax->pattern_binding_count) return false;
                if (current == child) {
                    ++parent_count;
                    SolPatternId nested = syntax->pattern_bindings[child].pattern;
                    if (nested >= syntax->pattern_count) return false;
                    SolType parent_type = table->pattern_types[pattern];
                    SolType child_type = table->pattern_types[nested];
                    SolDefId owner = sol_type_metadata_nominal_definition(table, parent_type);
                    if (field != SOL_AST_NONE
                        && syntax->patterns[pattern].kind != SOL_PATTERN_RECORD) return false;
                    if (ordinal != SOL_AST_NONE
                        && syntax->patterns[pattern].kind != SOL_PATTERN_TUPLE) return false;
                    SolType template = {.kind = SOL_TYPE_UNKNOWN};
                    if (syntax->patterns[pattern].kind == SOL_PATTERN_RECORD) {
                        if (field == SOL_AST_NONE || owner >= syntax->item_count
                            || syntax->items[owner].kind != SOL_ITEM_RECORD
                            || !sol_type_metadata_span_equal(source,
                                syntax->patterns[pattern].name, syntax->items[owner].name)
                            || !sol_type_metadata_span_equal(source,
                                syntax->pattern_bindings[child].field,
                                syntax->fields[field].name)) return false;
                        bool owned = false;
                        for (SolFieldId entry = syntax->items[owner].first_field;
                            entry != SOL_AST_NONE; entry = syntax->fields[entry].next) {
                            if (entry >= syntax->field_count) return false;
                            owned = owned || entry == field;
                        }
                        if (!owned) return false;
                        template = table->declared_types[syntax->fields[field].type];
                    } else if (syntax->patterns[pattern].kind == SOL_PATTERN_TUPLE) {
                        const SolTypeApplication *tuple = sol_type_application(table,
                            parent_type);
                        if (tuple == NULL || tuple->constructor
                                != SOL_TYPE_CONSTRUCTOR_TUPLE
                            || ordinal != position || position >= tuple->argument_count) {
                            return false;
                        }
                        if (!sol_type_exact_equal(child_type,
                            table->type_application_arguments[
                                tuple->argument_offset + position])) return false;
                        template = child_type;
                    } else if (syntax->patterns[pattern].kind
                            == SOL_PATTERN_VARIANT) {
                        SolVariantId parent_variant
                            = table->pattern_variant_resolutions[pattern];
                        if (field != SOL_AST_NONE || ordinal != SOL_AST_NONE
                            || parent_variant >= syntax->variant_count
                            || syntax->variants[parent_variant].owner_item != owner) return false;
                        SolFieldId payload = syntax->variants[parent_variant].first_field;
                        for (size_t index = 0; index < position; ++index) {
                            if (payload == SOL_AST_NONE || payload >= syntax->field_count) {
                                return false;
                            }
                            payload = syntax->fields[payload].next;
                        }
                        if (payload == SOL_AST_NONE || payload >= syntax->field_count) {
                            return false;
                        }
                        template = table->declared_types[syntax->fields[payload].type];
                    } else {
                        return false;
                    }
                    if (template.kind != SOL_TYPE_UNKNOWN
                        && !sol_type_metadata_substituted_equal(syntax, table,
                            child_type, template, parent_type, owner, 0)) return false;
                }
                current = syntax->pattern_bindings[current].next;
                ++position;
            }
        }
        if (parent_count != 1) return false;
    }
    return true;
}

static SolProvenanceId sol_type_intern_provenance(
    SolTypeChecker *checker,
    const SolParameterId *roots,
    size_t count
) {
    if (count == 0 || roots == NULL) return SOL_PROVENANCE_NONE;
    for (size_t index = 0; index < checker->types->provenance_count; ++index) {
        SolProvenance existing;
        if (!sol_type_provenance(checker->types, index, &existing)) {
            sol_type_malformed(checker);
            return SOL_PROVENANCE_NONE;
        }
        if (existing.count == count
            && memcmp(existing.roots, roots, count * sizeof(*roots)) == 0) {
            return index;
        }
    }
    SolTypeTable *table = checker->types;
    if (table->provenance_count == table->provenance_capacity) {
        size_t capacity = table->provenance_capacity == 0
            ? 8
            : table->provenance_capacity * 2;
        if (capacity < table->provenance_capacity
            || capacity > SIZE_MAX / sizeof(*table->provenances)) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        if (!sol_resource_charge_arena(capacity - table->provenance_capacity)) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        SolProvenanceSet *grown = realloc(
            table->provenances,
            capacity * sizeof(*table->provenances)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        table->provenances = grown;
        table->provenance_capacity = capacity;
    }
    if (count > SIZE_MAX - table->provenance_root_count) {
        checker->allocation_failed = true;
        return SOL_PROVENANCE_NONE;
    }
    size_t required = table->provenance_root_count + count;
    if (required > table->provenance_root_capacity) {
        size_t capacity = table->provenance_root_capacity == 0
            ? 8
            : table->provenance_root_capacity;
        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return SOL_PROVENANCE_NONE;
            }
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*table->provenance_roots)) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        if (!sol_resource_charge_arena(capacity - table->provenance_root_capacity)) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        SolParameterId *grown = realloc(
            table->provenance_roots,
            capacity * sizeof(*table->provenance_roots)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return SOL_PROVENANCE_NONE;
        }
        table->provenance_roots = grown;
        table->provenance_root_capacity = capacity;
    }
    SolProvenanceId id = table->provenance_count++;
    table->provenances[id] = (SolProvenanceSet){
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

static SolProvenanceId sol_type_singleton_provenance(
    SolTypeChecker *checker,
    SolParameterId root
) {
    return root == SOL_AST_NONE
        ? SOL_PROVENANCE_NONE
        : sol_type_intern_provenance(checker, &root, 1);
}

static bool sol_type_provenance_is_singleton(
    const SolTypeTable *table,
    SolProvenanceId id,
    SolParameterId root
) {
    SolProvenance provenance;
    return sol_type_provenance(table, id, &provenance)
        && provenance.count == 1 && provenance.roots[0] == root;
}

static SolProvenanceId sol_type_union_provenance(
    SolTypeChecker *checker,
    SolProvenanceId left_id,
    SolProvenanceId right_id
) {
    SolProvenance left;
    SolProvenance right;
    if (!sol_type_provenance(checker->types, left_id, &left)
        || !sol_type_provenance(checker->types, right_id, &right)
        || left.count > SIZE_MAX - right.count
        || left.count + right.count > SIZE_MAX / sizeof(SolParameterId)) {
        if (left_id != SOL_PROVENANCE_NONE && right_id != SOL_PROVENANCE_NONE) {
            sol_type_malformed(checker);
        }
        return SOL_PROVENANCE_NONE;
    }
    size_t capacity = left.count + right.count;
    SolParameterId *roots = malloc(capacity * sizeof(*roots));
    if (roots == NULL) {
        checker->allocation_failed = true;
        return SOL_PROVENANCE_NONE;
    }
    size_t left_index = 0;
    size_t right_index = 0;
    size_t count = 0;
    while (left_index < left.count || right_index < right.count) {
        SolParameterId root;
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
    SolProvenanceId result = sol_type_intern_provenance(checker, roots, count);
    free(roots);
    return result;
}

static bool sol_type_span_equal(const SolSource *source, SolSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool sol_type_span_text_equal(const SolSource *source, SolSpan span, const char *text) {
    size_t length = strlen(text);
    return span.start <= span.end && span.end <= source->length
        && span.end - span.start == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool sol_type_name_equal(const SolSource *source, SolSpan left, SolSpan right) {
    size_t left_length = left.end - left.start;
    size_t right_length = right.end - right.start;
    return left_length == right_length
        && memcmp(source->text + left.start, source->text + right.start, left_length) == 0;
}

static bool sol_type_equal(SolType left, SolType right) {
    if (left.kind == SOL_TYPE_UNKNOWN || right.kind == SOL_TYPE_UNKNOWN
        || left.kind == SOL_TYPE_ERROR || right.kind == SOL_TYPE_ERROR
        || left.kind == SOL_TYPE_NEVER || right.kind == SOL_TYPE_NEVER) {
        return true;
    }
    return left.kind == right.kind
        && ((left.kind != SOL_TYPE_NOMINAL
                && left.kind != SOL_TYPE_APPLICATION
                && left.kind != SOL_TYPE_FUNCTION
                && left.kind != SOL_TYPE_FUNCTION_SIGNATURE
                && left.kind != SOL_TYPE_CAPABILITY_OPERATION
                && left.kind != SOL_TYPE_VARIANT
                && left.kind != SOL_TYPE_PARAMETER
                && left.kind != SOL_TYPE_SELF
                && left.kind != SOL_TYPE_TRAIT_METHOD)
            || left.definition == right.definition);
}

static bool sol_type_exact_equal(SolType left, SolType right) {
    return left.kind == right.kind && left.definition == right.definition;
}

static bool sol_type_effect_set_identity_equal(
    const SolEffectSet *left,
    const SolEffectSet *right
) {
    if (left->count != right->count
        || (left->count != 0 && (left->atoms == NULL || right->atoms == NULL))) return false;
    for (size_t index = 0; index < left->count; ++index) {
        const SolEffectAtom *left_atom = &left->atoms[index];
        bool found = false;
        for (size_t candidate = 0; candidate < right->count; ++candidate) {
            const SolEffectAtom *right_atom = &right->atoms[candidate];
            if (left_atom->name.start == right_atom->name.start
                && left_atom->name.end == right_atom->name.end
                && left_atom->argument.start == right_atom->argument.start
                && left_atom->argument.end == right_atom->argument.end
                && left_atom->span.start == right_atom->span.start
                && left_atom->span.end == right_atom->span.end
                && left_atom->argument_kind == right_atom->argument_kind
                && left_atom->parameter == right_atom->parameter
                && (left_atom->argument_kind != SOL_EFFECT_ATOM_ERROR
                    || (left_atom->error.kind == right_atom->error.kind
                        && left_atom->error.definition == right_atom->error.definition))) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static bool sol_type_instantiation_parameter_index(
    const SolSyntaxTree *syntax,
    SolDefId owner,
    SolTypeParameterId target,
    size_t argument_count,
    size_t *result
) {
    if (owner >= syntax->item_count || syntax->items == NULL
        || syntax->type_parameters == NULL) return false;
    SolTypeParameterId parameter = syntax->items[owner].first_type_parameter;
    for (size_t index = 0; index < argument_count; ++index) {
        if (parameter == SOL_AST_NONE || parameter >= syntax->type_parameter_count) {
            return false;
        }
        if (parameter == target) {
            *result = index;
            return true;
        }
        parameter = syntax->type_parameters[parameter].next;
    }
    return false;
}

static bool sol_type_matches_instantiation(
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolType pattern,
    SolType actual,
    SolDefId owner,
    const SolType *arguments,
    size_t argument_count,
    size_t depth
) {
    if (table->function_type_count == SIZE_MAX
        || table->type_application_count > SIZE_MAX - table->function_type_count - 1
        || depth > table->type_application_count + table->function_type_count + 1) {
        return false;
    }
    if (pattern.kind == SOL_TYPE_PARAMETER) {
        size_t index = 0;
        if (sol_type_instantiation_parameter_index(
            syntax,
            owner,
            pattern.definition,
            argument_count,
            &index
        )) return sol_type_exact_equal(arguments[index], actual);
    }
    if (!sol_type_exact_equal(pattern, actual)) {
        if (pattern.kind != actual.kind) return false;
        if (pattern.kind != SOL_TYPE_APPLICATION
            && pattern.kind != SOL_TYPE_FUNCTION_SIGNATURE) return false;
    }
    if (pattern.kind == SOL_TYPE_APPLICATION) {
        const SolTypeApplication *left = sol_type_application(table, pattern);
        const SolTypeApplication *right = sol_type_application(table, actual);
        const SolType *left_arguments = NULL;
        const SolType *right_arguments = NULL;
        size_t left_count = 0;
        size_t right_count = 0;
        if (left == NULL || right == NULL
            || left->constructor != right->constructor
            || left->definition != right->definition
            || !sol_type_application_arguments(
                table,
                pattern,
                &left_arguments,
                &left_count
            )
            || !sol_type_application_arguments(
                table,
                actual,
                &right_arguments,
                &right_count
            )
            || left_count != right_count) return false;
        for (size_t index = 0; index < left_count; ++index) {
            if (!sol_type_matches_instantiation(
                syntax,
                table,
                left_arguments[index],
                right_arguments[index],
                owner,
                arguments,
                argument_count,
                depth + 1
            )) return false;
        }
    } else if (pattern.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (pattern.definition >= table->function_type_count
            || actual.definition >= table->function_type_count
            || table->function_types == NULL) return false;
        const SolFunctionType *left = &table->function_types[pattern.definition];
        const SolFunctionType *right = &table->function_types[actual.definition];
        if (left->parameter_count != right->parameter_count
            || (left->parameter_count != 0
                && (left->parameters == NULL || right->parameters == NULL
                    || left->accesses == NULL || right->accesses == NULL))
            || !sol_type_effect_set_identity_equal(&left->effects, &right->effects)) {
            return false;
        }
        for (size_t index = 0; index < left->parameter_count; ++index) {
            if (left->accesses[index] != right->accesses[index]) return false;
            if (!sol_type_matches_instantiation(
                syntax,
                table,
                left->parameters[index],
                right->parameters[index],
                owner,
                arguments,
                argument_count,
                depth + 1
            )) return false;
        }
        if (!sol_type_matches_instantiation(
            syntax,
            table,
            left->result,
            right->result,
            owner,
            arguments,
            argument_count,
            depth + 1
        )) return false;
    }
    return true;
}

static bool sol_type_instantiated_argument_matches(
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolType pattern,
    SolType actual,
    SolExprId expression,
    SolDefId owner,
    const SolType *arguments,
    size_t argument_count
) {
    if (sol_type_matches_instantiation(
        syntax,
        table,
        pattern,
        actual,
        owner,
        arguments,
        argument_count,
        0
    )) return true;
    for (size_t index = 0; index < table->function_coercion_count; ++index) {
        const SolFunctionCoercion *coercion = &table->function_coercions[index];
        if (coercion->expression == expression
            && sol_type_matches_instantiation(
                syntax,
                table,
                pattern,
                coercion->expected,
                owner,
                arguments,
                argument_count,
                0
            )) return true;
    }
    return false;
}

bool sol_type_call_instantiation_valid(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolTypeTable *table,
    SolExprId expression
) {
    const SolCallInstantiation *instantiation = sol_type_call_instantiation(
        table,
        expression
    );
    const SolType *arguments = NULL;
    size_t argument_count = 0;
    if (source == NULL || source->text == NULL || syntax == NULL || table == NULL
        || instantiation == NULL || syntax->expressions == NULL
        || (syntax->parameter_count != 0 && syntax->parameters == NULL)
        || (syntax->argument_count != 0 && syntax->arguments == NULL)
        || syntax->type_parameters == NULL
        || table->expressions == NULL
        || table->definitions == NULL || table->declared_types == NULL
        || table->function_coercion_count > table->function_coercion_capacity
        || (table->function_coercion_count != 0 && table->function_coercions == NULL)
        || instantiation->function >= syntax->item_count
        || instantiation->function >= table->definition_count
        || syntax->items == NULL
        || syntax->items[instantiation->function].kind != SOL_ITEM_FUNCTION
        || expression >= syntax->expression_count
        || syntax->expressions[expression].kind != SOL_EXPR_CALL
        || !sol_type_call_instantiation_arguments(
            table,
            expression,
            &arguments,
            &argument_count
        )) return false;
    const SolSyntaxItem *function = &syntax->items[instantiation->function];
    SolTypeParameterId type_parameter = function->first_type_parameter;
    for (size_t index = 0; index < argument_count; ++index) {
        if (type_parameter == SOL_AST_NONE
            || type_parameter >= syntax->type_parameter_count) return false;
        type_parameter = syntax->type_parameters[type_parameter].next;
    }
    if (type_parameter != SOL_AST_NONE) return false;
    if (!sol_type_matches_instantiation(
        syntax,
        table,
        table->definitions[instantiation->function],
        table->expressions[expression],
        instantiation->function,
        arguments,
        argument_count,
        0
    )) return false;

    /* Argument i supplies parameter i (named arguments are in declaration order). */
    SolParameterId parameter = function->first_parameter;
    SolArgumentId argument = syntax->expressions[expression].as.call.first_argument;
    size_t traversed = 0;
    while (argument != SOL_AST_NONE || parameter != SOL_AST_NONE) {
        if (argument >= syntax->argument_count || parameter >= syntax->parameter_count
            || traversed++ >= syntax->argument_count) return false;
        const SolArgument *actual_argument = &syntax->arguments[argument];
        if (actual_argument->value >= table->expression_count
            || syntax->parameters[parameter].type_id >= table->declared_type_count
            || !sol_type_instantiated_argument_matches(
                syntax,
                table,
                table->declared_types[syntax->parameters[parameter].type_id],
                table->expressions[actual_argument->value],
                actual_argument->value,
                instantiation->function,
                arguments,
                argument_count
            )) return false;
        argument = actual_argument->next;
        parameter = syntax->parameters[parameter].next;
    }
    return true;
}

static const char *sol_type_name(SolType type) {
    switch (type.kind) {
        case SOL_TYPE_INT64: return "Int64";
        case SOL_TYPE_BOOL: return "Bool";
        case SOL_TYPE_TEXT: return "Text";
        case SOL_TYPE_UNIT: return "Unit";
        case SOL_TYPE_NOMINAL: return "nominal type";
        case SOL_TYPE_APPLICATION: return "generic type";
        case SOL_TYPE_FUNCTION: return "function";
        case SOL_TYPE_FUNCTION_SIGNATURE: return "function type";
        case SOL_TYPE_CAPABILITY_OPERATION: return "capability operation";
        case SOL_TYPE_VARIANT: return "enum constructor";
        case SOL_TYPE_NEVER: return "Never";
        case SOL_TYPE_PARAMETER: return "type parameter";
        case SOL_TYPE_ERROR: return "error";
        default: return "unknown type";
    }
}

static int sol_type_effect_path_next_byte(
    const SolSource *source,
    SolSpan span,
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

static bool sol_type_effect_span_equal(
    const SolSource *source,
    SolSpan left,
    SolSpan right
) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = sol_type_effect_path_next_byte(source, left, &left_cursor);
        int right_byte = sol_type_effect_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

static bool sol_type_effect_atom_equal(
    const SolTypeChecker *checker,
    const SolEffectAtom *left,
    const SolEffectAtom *right
) {
    if (left->argument_kind == SOL_EFFECT_ATOM_ERROR
        || right->argument_kind == SOL_EFFECT_ATOM_ERROR) {
        return left->argument_kind == right->argument_kind
            && sol_type_exact_equal(left->error, right->error);
    }
    return left->argument_kind == right->argument_kind
        && sol_type_effect_span_equal(checker->source, left->name, right->name)
        && (left->argument_kind != SOL_EFFECT_ATOM_STATIC_PATH
            || sol_type_effect_span_equal(
                checker->source,
                left->argument,
                right->argument
            ));
}

static bool sol_type_effect_set_equal(
    const SolTypeChecker *checker,
    const SolEffectSet *left,
    const SolEffectSet *right
) {
    if (left->count != right->count) return false;
    for (size_t left_index = 0; left_index < left->count; ++left_index) {
        bool found = false;
        for (size_t right_index = 0; right_index < right->count; ++right_index) {
            if (sol_type_effect_atom_equal(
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

static SolType sol_type_from_id(SolTypeChecker *checker, SolTypeId type_id);
static bool sol_type_valid_error_type(SolTypeChecker *checker, SolType type);

static bool sol_type_normalize_effects(
    SolTypeChecker *checker,
    SolTypeId owner,
    SolEffectId effect_id,
    SolEffectSet *set
) {
    size_t entry_count = 0;
    bool saw_pure = false;
    while (effect_id != SOL_AST_NONE) {
        if (effect_id >= checker->syntax->effect_count
            || entry_count++ >= checker->syntax->effect_count) {
            sol_type_malformed(checker);
            return false;
        }
        const SolEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->owner_kind != SOL_EFFECT_OWNER_TYPE || effect->owner != owner) {
            sol_type_malformed(checker);
            return false;
        }
        if (effect->is_pure) {
            saw_pure = true;
            if (effect->has_argument) {
                sol_type_error(
                    checker,
                    "SOL-EFFECT-001",
                    effect->span,
                    "pure cannot have an effect argument"
                );
            }
        } else if (checker->hir->effect_resolutions[effect_id].kind
            != SOL_EFFECT_RESOLUTION_PARAMETER) {
            SolEffectAtom atom = {
                .name = effect->name,
                .argument = effect->argument,
                .span = effect->span,
                .argument_kind = effect->is_fails ? SOL_EFFECT_ATOM_ERROR
                    : effect->has_argument
                    ? SOL_EFFECT_ATOM_STATIC_PATH
                    : SOL_EFFECT_ATOM_NO_ARGUMENT,
                .parameter = SOL_AST_NONE,
            };
            if (effect->is_fails) {
                /* `fails<E>` needs no authority; E must be a valid error type. */
                atom.error = sol_type_from_id(checker, effect->error_type);
                if (atom.error.kind == SOL_TYPE_ERROR) {
                    effect_id = effect->next;
                    continue;
                }
                if (!sol_type_valid_error_type(checker, atom.error)) {
                    sol_type_error(checker, "SOL-FAIL-009", effect->argument,
                        "an error type must be a concrete data type that can be copied: "
                        "it cannot hold a function, a capability or a type parameter");
                    effect_id = effect->next;
                    continue;
                }
            } else if (effect->has_argument) {
                sol_type_error(
                    checker,
                    "SOL-EFFECT-010",
                    effect->argument,
                    "static authority is unavailable in callback function types"
                );
            } else if (!sol_type_authority_free_effect(checker, effect)) {
                sol_type_error(
                    checker,
                    "SOL-EFFECT-010",
                    effect->span,
                    "callback effects require an explicit lexical capability authority"
                );
            }
            bool duplicate = false;
            for (size_t index = 0; index < set->count; ++index) {
                if (sol_type_effect_atom_equal(checker, &set->atoms[index], &atom)) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                sol_type_error(
                    checker,
                    "SOL-EFFECT-001",
                    effect->span,
                    "duplicate effect in function type row"
                );
            } else {
                if (set->count == SIZE_MAX / sizeof(*set->atoms)) {
                    checker->allocation_failed = true;
                    return false;
                }
                SolEffectAtom *grown = realloc(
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
        sol_type_error(
            checker,
            "SOL-EFFECT-001",
            checker->syntax->types[owner].span,
            "pure cannot be combined with other effects"
        );
    }
    return true;
}

static bool sol_type_function_equal(
    const SolTypeChecker *checker,
    const SolFunctionType *left,
    const SolFunctionType *right
) {
    if (left->parameter_count != right->parameter_count
        || left->effect_parameter != right->effect_parameter
        || !sol_type_exact_equal(left->result, right->result)
        || !sol_type_effect_set_equal(checker, &left->effects, &right->effects)) {
        return false;
    }
    for (size_t index = 0; index < left->parameter_count; ++index) {
        if (left->accesses[index] != right->accesses[index]
            || !sol_type_exact_equal(left->parameters[index], right->parameters[index])) {
            return false;
        }
    }
    return true;
}

static SolType sol_type_intern_function(
    SolTypeChecker *checker,
    SolFunctionType candidate
) {
    for (size_t index = 0; index < checker->types->function_type_count; ++index) {
        if (sol_type_function_equal(
            checker,
            &checker->types->function_types[index],
            &candidate
        )) {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (SolType){.kind = SOL_TYPE_FUNCTION_SIGNATURE, .definition = index};
        }
    }
    if (!sol_resource_charge_arena(candidate.parameter_count)
        || !sol_resource_charge_arena(candidate.parameter_count)
        || !sol_resource_charge_arena(candidate.effects.count)) {
        checker->allocation_failed = true;
        free(candidate.parameters);
        free(candidate.accesses);
        free(candidate.effects.atoms);
        return (SolType){.kind = SOL_TYPE_ERROR};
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
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        if (!sol_resource_charge_arena(
            capacity - checker->types->function_type_capacity)) {
            checker->allocation_failed = true;
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        SolFunctionType *grown = realloc(
            checker->types->function_types,
            capacity * sizeof(*checker->types->function_types)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        checker->types->function_types = grown;
        checker->types->function_type_capacity = capacity;
    }
    size_t id = checker->types->function_type_count++;
    checker->types->function_types[id] = candidate;
    return (SolType){.kind = SOL_TYPE_FUNCTION_SIGNATURE, .definition = id};
}

static SolType sol_type_intern_application(
    SolTypeChecker *checker,
    SolTypeConstructor constructor,
    SolDefId definition,
    SolType *arguments,
    size_t argument_count
) {
    bool tuple = constructor == SOL_TYPE_CONSTRUCTOR_TUPLE;
    if (argument_count == 0 || arguments == NULL
        || (tuple && (definition != SOL_AST_NONE
                || argument_count < 2 || argument_count > 16))
        || (!tuple && constructor != SOL_TYPE_CONSTRUCTOR_USER)) {
        free(arguments);
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    for (size_t argument = 0; argument < argument_count; ++argument) {
        SolTypeKind kind = arguments[argument].kind;
        if (kind == SOL_TYPE_UNKNOWN || kind == SOL_TYPE_ERROR || kind == SOL_TYPE_NEVER) {
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    for (size_t index = 0; index < checker->types->type_application_count; ++index) {
        const SolTypeApplication *application
            = &checker->types->type_applications[index];
        if (application->constructor != constructor
            || application->definition != definition
            || application->argument_count != argument_count) {
            continue;
        }
        const SolType *existing = NULL;
        size_t existing_count = 0;
        if (!sol_type_application_arguments(
            checker->types,
            (SolType){SOL_TYPE_APPLICATION, index},
            &existing,
            &existing_count
        )) {
            free(arguments);
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        bool equal = true;
        for (size_t argument = 0; argument < argument_count; ++argument) {
            equal = equal && sol_type_exact_equal(
                existing[argument],
                arguments[argument]
            );
        }
        if (equal) {
            free(arguments);
            return (SolType){.kind = SOL_TYPE_APPLICATION, .definition = index};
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
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        if (!sol_resource_charge_arena(
            capacity - checker->types->type_application_capacity)) {
            checker->allocation_failed = true;
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        SolTypeApplication *grown = realloc(
            checker->types->type_applications,
            capacity * sizeof(*checker->types->type_applications)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        checker->types->type_applications = grown;
        checker->types->type_application_capacity = capacity;
    }
    if (argument_count > SIZE_MAX - checker->types->type_application_argument_count) {
        checker->allocation_failed = true;
        free(arguments);
        return (SolType){.kind = SOL_TYPE_ERROR};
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
                return (SolType){.kind = SOL_TYPE_ERROR};
            }
            capacity *= 2;
        }
        if (capacity > SIZE_MAX / sizeof(*checker->types->type_application_arguments)) {
            checker->allocation_failed = true;
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        if (!sol_resource_charge_arena(
            capacity - checker->types->type_application_argument_capacity)) {
            checker->allocation_failed = true;
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        SolType *grown = realloc(
            checker->types->type_application_arguments,
            capacity * sizeof(*checker->types->type_application_arguments)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            free(arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        checker->types->type_application_arguments = grown;
        checker->types->type_application_argument_capacity = capacity;
    }
    size_t id = checker->types->type_application_count++;
    checker->types->type_applications[id] = (SolTypeApplication){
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
    return (SolType){.kind = SOL_TYPE_APPLICATION, .definition = id};
}

static size_t sol_type_parameter_count(SolTypeChecker *checker, SolDefId definition) {
    if (definition >= checker->syntax->item_count) {
        sol_type_malformed(checker);
        return 0;
    }
    size_t count = 0;
    SolTypeParameterId parameter
        = checker->syntax->items[definition].first_type_parameter;
    while (parameter != SOL_AST_NONE) {
        if (parameter >= checker->syntax->type_parameter_count
            || count++ >= checker->syntax->type_parameter_count
            || checker->syntax->type_parameters[parameter].owner_item != definition) {
            sol_type_malformed(checker);
            return 0;
        }
        parameter = checker->syntax->type_parameters[parameter].next;
    }
    return count;
}

static SolType sol_type_from_id(SolTypeChecker *checker, SolTypeId type_id) {
    if (type_id >= checker->syntax->type_count) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (checker->declared_states[type_id] == 2) {
        return checker->types->declared_types[type_id];
    }
    if (checker->declared_states[type_id] == 1) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    checker->declared_states[type_id] = 1;
    const SolSyntaxType *syntax_type = &checker->syntax->types[type_id];
    SolType type = {.kind = SOL_TYPE_ERROR};
    if (syntax_type->kind == SOL_SYNTAX_TYPE_TUPLE) {
        size_t count = 0;
        SolTypeArgumentId argument = syntax_type->first_argument;
        while (argument != SOL_AST_NONE) {
            if (argument >= checker->syntax->type_argument_count
                || count++ >= checker->syntax->type_argument_count) {
                sol_type_malformed(checker);
                break;
            }
            argument = checker->syntax->type_arguments[argument].next;
        }
        if (count < 2 || count > 16 || checker->malformed) {
            sol_type_malformed(checker);
        } else {
            SolType *elements = malloc(count * sizeof(*elements));
            if (elements == NULL) {
                checker->allocation_failed = true;
            } else {
                argument = syntax_type->first_argument;
                bool valid = true;
                for (size_t index = 0; index < count; ++index) {
                    elements[index] = sol_type_from_id(
                        checker, checker->syntax->type_arguments[argument].type);
                    valid = valid && elements[index].kind != SOL_TYPE_ERROR;
                    argument = checker->syntax->type_arguments[argument].next;
                }
                if (valid) {
                    type = sol_type_intern_application(checker,
                        SOL_TYPE_CONSTRUCTOR_TUPLE, SOL_AST_NONE, elements, count);
                } else {
                    free(elements);
                }
            }
        }
    } else if (syntax_type->kind == SOL_SYNTAX_TYPE_FUNCTION) {
        size_t parameter_count = 0;
        SolTypeArgumentId argument_id = syntax_type->first_argument;
        while (argument_id != SOL_AST_NONE) {
            if (argument_id >= checker->syntax->type_argument_count
                || parameter_count++ >= checker->syntax->type_argument_count) {
                sol_type_malformed(checker);
                break;
            }
            argument_id = checker->syntax->type_arguments[argument_id].next;
        }
        SolFunctionType candidate = {.effect_parameter = SOL_AST_NONE};
        if (syntax_type->has_effect_tail) {
            SolEffectResolution resolution
                = checker->hir->type_effect_resolutions[type_id];
            if (resolution.kind != SOL_EFFECT_RESOLUTION_PARAMETER
                || resolution.target >= checker->syntax->effect_parameter_count) {
                sol_type_malformed(checker);
            } else {
                candidate.effect_parameter = resolution.target;
            }
        } else {
            SolEffectId effect = syntax_type->first_effect;
            while (effect != SOL_AST_NONE) {
                SolEffectResolution resolution = checker->hir->effect_resolutions[effect];
                if (resolution.kind == SOL_EFFECT_RESOLUTION_PARAMETER) {
                    if (candidate.effect_parameter != SOL_AST_NONE
                        && candidate.effect_parameter != resolution.target) {
                        sol_type_malformed(checker);
                    }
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
        bool valid = !checker->malformed && !checker->allocation_failed;
        argument_id = syntax_type->first_argument;
        for (size_t index = 0; valid && index < parameter_count; ++index) {
            const SolTypeArgument *argument = &checker->syntax->type_arguments[argument_id];
            candidate.parameters[index] = sol_type_from_id(checker, argument->type);
            candidate.accesses[index] = argument->access;
            valid = candidate.parameters[index].kind != SOL_TYPE_ERROR;
            argument_id = argument->next;
        }
        if (valid) {
            candidate.result = sol_type_from_id(checker, syntax_type->return_type);
            valid = candidate.result.kind != SOL_TYPE_ERROR;
        }
        if (valid) {
            valid = sol_type_normalize_effects(
                checker,
                type_id,
                syntax_type->first_effect,
                &candidate.effects
            );
        }
        if (valid) {
            type = sol_type_intern_function(checker, candidate);
        } else {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
        }
    } else if (syntax_type->kind == SOL_SYNTAX_TYPE_UNIT) {
        type = (SolType){.kind = SOL_TYPE_UNIT};
    } else {
        SolTypeResolution resolution = checker->hir->type_resolutions[type_id];
        if (syntax_type->is_capability
            && (syntax_type->first_argument != SOL_AST_NONE
                || resolution.kind != SOL_TYPE_RESOLUTION_DEFINITION
                || resolution.target >= checker->syntax->item_count
                || checker->syntax->items[resolution.target].kind
                    != SOL_ITEM_CAPABILITY)) {
            sol_type_error(
                checker,
                "SOL-TYPE-009",
                syntax_type->span,
                "capability qualifies only a direct capability declaration"
            );
            checker->declared_states[type_id] = 2;
            checker->types->declared_types[type_id] = type;
            return type;
        }
        size_t expected_count = 0;
        SolTypeConstructor constructor = SOL_TYPE_CONSTRUCTOR_USER;
        SolDefId definition = SOL_AST_NONE;
        if (resolution.kind == SOL_TYPE_RESOLUTION_DEFINITION) {
            definition = resolution.target;
            expected_count = sol_type_parameter_count(checker, definition);
        }
        if (syntax_type->first_argument != SOL_AST_NONE) {
        size_t count = 0;
        bool valid = expected_count != 0
            && resolution.kind != SOL_TYPE_RESOLUTION_PARAMETER;
        SolType *candidate_arguments = NULL;
        SolTypeArgumentId argument_id = syntax_type->first_argument;
        while (argument_id != SOL_AST_NONE) {
            if (count++ >= checker->syntax->type_argument_count) {
                sol_type_malformed(checker);
                valid = false;
                break;
            }
            const SolTypeArgument *argument = &checker->syntax->type_arguments[argument_id];
            SolType argument_type = sol_type_from_id(checker, argument->type);
            valid = valid && argument_type.kind != SOL_TYPE_ERROR;
            argument_id = argument->next;
        }
        if (count != 0 && count <= SIZE_MAX / sizeof(*candidate_arguments)) {
            candidate_arguments = malloc(count * sizeof(*candidate_arguments));
            if (candidate_arguments == NULL) checker->allocation_failed = true;
        }
        argument_id = syntax_type->first_argument;
        for (size_t index = 0; candidate_arguments != NULL && index < count; ++index) {
            candidate_arguments[index] = sol_type_from_id(
                checker,
                checker->syntax->type_arguments[argument_id].type
            );
            argument_id = checker->syntax->type_arguments[argument_id].next;
        }
        if (!valid || count != expected_count) {
            free(candidate_arguments);
            sol_type_error(
                checker,
                "SOL-TYPE-009",
                syntax_type->span,
                resolution.kind == SOL_TYPE_RESOLUTION_PARAMETER
                    ? "type parameters cannot be applied"
                    : "generic type application has incorrect arity or constructor"
            );
        } else if (!checker->allocation_failed) {
            type = sol_type_intern_application(
                checker,
                constructor,
                definition,
                candidate_arguments,
                count
            );
        }
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_PARAMETER) {
            type = (SolType){.kind = SOL_TYPE_PARAMETER, .definition = resolution.target};
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_SELF) {
            type = (SolType){.kind = SOL_TYPE_SELF, .definition = resolution.target};
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_BUILTIN
            && !syntax_type->is_capability) {
            if (resolution.target == SOL_TYPE_BUILTIN_INT64) {
                type = (SolType){.kind = SOL_TYPE_INT64};
            } else if (resolution.target == SOL_TYPE_BUILTIN_BOOL) {
                type = (SolType){.kind = SOL_TYPE_BOOL};
            } else if (resolution.target == SOL_TYPE_BUILTIN_TEXT) {
                type = (SolType){.kind = SOL_TYPE_TEXT};
            } else {
                sol_type_error(
                    checker,
                    "SOL-TYPE-009",
                    syntax_type->span,
                    "generic type constructor requires explicit arguments"
                );
            }
        } else if (resolution.kind == SOL_TYPE_RESOLUTION_DEFINITION) {
            const SolSyntaxItem *item = &checker->syntax->items[resolution.target];
            bool capability_matches = syntax_type->is_capability
                == (item->kind == SOL_ITEM_CAPABILITY);
            if (!capability_matches) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-009",
                    syntax_type->span,
                    "capability type qualifier does not match the declaration"
                );
            } else if (expected_count != 0) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-009",
                    syntax_type->span,
                    "generic type constructor requires explicit arguments"
                );
            } else {
                type = (SolType){.kind = SOL_TYPE_NOMINAL, .definition = resolution.target};
            }
        } else {
            sol_type_error(
                checker,
                "SOL-TYPE-009",
                syntax_type->span,
                sol_type_span_equal(checker->source, syntax_type->name, "_")
                    ? "generic wildcard arguments are unsupported"
                    : "unresolved declared type"
            );
        }
    }
    checker->declared_states[type_id] = 2;
    checker->types->declared_types[type_id] = type;
    return type;
}

static bool sol_type_effect_subset(
    const SolTypeChecker *checker,
    const SolEffectSet *actual,
    const SolEffectSet *expected
) {
    for (size_t actual_index = 0; actual_index < actual->count; ++actual_index) {
        bool found = false;
        for (size_t expected_index = 0; expected_index < expected->count; ++expected_index) {
            if (sol_type_effect_atom_equal(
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

static SolType sol_type_substitute(
    SolTypeChecker *checker,
    SolType type,
    SolDefId owner,
    const SolType *arguments,
    size_t argument_count
) {
    if (type.kind == SOL_TYPE_PARAMETER) {
        SolTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t index = 0; index < argument_count && parameter != SOL_AST_NONE; ++index) {
            if (parameter == type.definition) return arguments[index];
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return type;
    }
    if (type.kind == SOL_TYPE_APPLICATION) {
        const SolTypeApplication *stored = sol_type_application(checker->types, type);
        const SolType *stored_arguments = NULL;
        size_t count = 0;
        if (stored == NULL || !sol_type_application_arguments(
            checker->types,
            type,
            &stored_arguments,
            &count
        )) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        SolTypeApplication descriptor = *stored;
        SolType *original = malloc(count * sizeof(*original));
        SolType *substituted = malloc(count * sizeof(*substituted));
        if (original == NULL || substituted == NULL) {
            free(original);
            free(substituted);
            checker->allocation_failed = true;
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        memcpy(original, stored_arguments, count * sizeof(*original));
        bool changed = false;
        for (size_t index = 0; index < count; ++index) {
            substituted[index] = sol_type_substitute(
                checker,
                original[index],
                owner,
                arguments,
                argument_count
            );
            changed = changed || !sol_type_exact_equal(
                substituted[index],
                original[index]
            );
        }
        free(original);
        if (!changed) {
            free(substituted);
            return type;
        }
        return sol_type_intern_application(
            checker,
            descriptor.constructor,
            descriptor.definition,
            substituted,
            count
        );
    }
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolFunctionType *stored = &checker->types->function_types[type.definition];
        SolFunctionType candidate = {
            .parameter_count = stored->parameter_count,
            .result = stored->result,
            .effect_parameter = stored->effect_parameter,
        };
        SolType *original = NULL;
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
                return (SolType){.kind = SOL_TYPE_ERROR};
            }
            memcpy(
                original,
                stored->parameters,
                stored->parameter_count * sizeof(*original)
            );
            memcpy(candidate.accesses, stored->accesses,
                stored->parameter_count * sizeof(*candidate.accesses));
        }
        SolType original_result = stored->result;
        if (stored->effects.count != 0) {
            candidate.effects.atoms = malloc(
                stored->effects.count * sizeof(*candidate.effects.atoms)
            );
            if (candidate.effects.atoms == NULL) {
                free(original);
                free(candidate.parameters);
                free(candidate.accesses);
                checker->allocation_failed = true;
                return (SolType){.kind = SOL_TYPE_ERROR};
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
            candidate.parameters[index] = sol_type_substitute(
                checker,
                original[index],
                owner,
                arguments,
                argument_count
            );
            changed = changed || !sol_type_exact_equal(
                candidate.parameters[index],
                original[index]
            );
        }
        candidate.result = sol_type_substitute(
            checker,
            original_result,
            owner,
            arguments,
            argument_count
        );
        changed = changed || !sol_type_exact_equal(candidate.result, original_result);
        free(original);
        if (!changed) {
            free(candidate.parameters);
            free(candidate.accesses);
            free(candidate.effects.atoms);
            return type;
        }
        return sol_type_intern_function(checker, candidate);
    }
    return type;
}

static bool sol_type_equality_definition_supported(
    SolTypeChecker *checker,
    SolDefId definition,
    const SolType *arguments,
    size_t argument_count,
    unsigned char *active
);

static bool sol_type_equality_supported_recursive(
    SolTypeChecker *checker,
    SolType type,
    unsigned char *active
) {
    switch (type.kind) {
        case SOL_TYPE_INT64:
        case SOL_TYPE_BOOL:
        case SOL_TYPE_TEXT:
        case SOL_TYPE_UNIT:
        case SOL_TYPE_NEVER:
        /* A type parameter stands for data, which is always comparable. */
        case SOL_TYPE_PARAMETER:
            return true;
        case SOL_TYPE_NOMINAL:
            return sol_type_equality_definition_supported(
                checker, type.definition, NULL, 0, active);
        case SOL_TYPE_APPLICATION: {
            const SolTypeApplication *application
                = sol_type_application(checker->types, type);
            const SolType *arguments = NULL;
            size_t argument_count = 0;
            if (application == NULL || !sol_type_application_arguments(
                checker->types, type, &arguments, &argument_count)) {
                sol_type_malformed(checker);
                return false;
            }
            if (application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE) {
                for (size_t index = 0; index < argument_count; ++index) {
                    if (!sol_type_equality_supported_recursive(
                        checker, arguments[index], active)) return false;
                }
                return true;
            }
            return sol_type_equality_definition_supported(checker,
                application->definition, arguments, argument_count, active);
        }
        case SOL_TYPE_UNKNOWN:
        case SOL_TYPE_ERROR:
        case SOL_TYPE_FUNCTION:
        case SOL_TYPE_FUNCTION_SIGNATURE:
        case SOL_TYPE_CAPABILITY_OPERATION:
        case SOL_TYPE_VARIANT:
        case SOL_TYPE_SELF:
        case SOL_TYPE_TRAIT_METHOD:
            return false;
    }
    return false;
}

static bool sol_type_equality_definition_supported(
    SolTypeChecker *checker,
    SolDefId definition,
    const SolType *arguments,
    size_t argument_count,
    unsigned char *active
) {
    if (definition >= checker->syntax->item_count) {
        sol_type_malformed(checker);
        return false;
    }
    if (active[definition] != 0) return true;
    const SolSyntaxItem *item = &checker->syntax->items[definition];
    if (item->kind == SOL_ITEM_CAPABILITY || item->kind == SOL_ITEM_FUNCTION
        || item->kind == SOL_ITEM_TRAIT || item->kind == SOL_ITEM_IMPLEMENTATION) {
        return false;
    }
    active[definition] = 1;
    bool supported = true;
    if (item->kind == SOL_ITEM_RECORD) {
        SolFieldId field = item->first_field;
        size_t traversed = 0;
        while (supported && field != SOL_AST_NONE) {
            if (field >= checker->syntax->field_count
                || traversed++ >= checker->syntax->field_count) {
                sol_type_malformed(checker);
                supported = false;
                break;
            }
            SolType field_type = checker->types->declared_types[
                checker->syntax->fields[field].type
            ];
            if (argument_count != 0) field_type = sol_type_substitute(
                checker, field_type, definition, arguments, argument_count);
            supported = sol_type_equality_supported_recursive(
                checker, field_type, active);
            field = checker->syntax->fields[field].next;
        }
    } else if (item->kind == SOL_ITEM_ENUM) {
        SolVariantId variant = item->first_variant;
        size_t variants = 0;
        while (supported && variant != SOL_AST_NONE) {
            if (variant >= checker->syntax->variant_count
                || variants++ >= checker->syntax->variant_count) {
                sol_type_malformed(checker);
                supported = false;
                break;
            }
            SolFieldId field = checker->syntax->variants[variant].first_field;
            size_t fields = 0;
            while (supported && field != SOL_AST_NONE) {
                if (field >= checker->syntax->field_count
                    || fields++ >= checker->syntax->field_count) {
                    sol_type_malformed(checker);
                    supported = false;
                    break;
                }
                SolType field_type = checker->types->declared_types[
                    checker->syntax->fields[field].type
                ];
                if (argument_count != 0) field_type = sol_type_substitute(
                    checker, field_type, definition, arguments, argument_count);
                supported = sol_type_equality_supported_recursive(
                    checker, field_type, active);
                field = checker->syntax->fields[field].next;
            }
            variant = checker->syntax->variants[variant].next;
        }
    } else if (item->kind == SOL_ITEM_TYPE) {
        SolType representation = checker->types->representations[definition].representation;
        if (argument_count != 0) representation = sol_type_substitute(
            checker, representation, definition, arguments, argument_count);
        supported = sol_type_equality_supported_recursive(
            checker, representation, active);
    }
    active[definition] = 0;
    return supported;
}

static bool sol_type_equality_supported(
    SolTypeChecker *checker,
    SolType type
) {
    unsigned char *active = checker->syntax->item_count == 0 ? NULL
        : calloc(checker->syntax->item_count, 1);
    if (checker->syntax->item_count != 0 && active == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    bool supported = sol_type_equality_supported_recursive(checker, type, active);
    free(active);
    return supported;
}

static bool sol_type_infer_argument(
    SolTypeChecker *checker,
    SolType pattern,
    SolType actual,
    SolDefId owner,
    SolType *arguments,
    size_t argument_count,
    bool *conflict
) {
    if (pattern.kind == SOL_TYPE_PARAMETER) {
        SolTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t index = 0; index < argument_count && parameter != SOL_AST_NONE; ++index) {
            if (parameter == pattern.definition) {
                if (arguments[index].kind == SOL_TYPE_UNKNOWN) {
                    if (actual.kind == SOL_TYPE_UNKNOWN || actual.kind == SOL_TYPE_ERROR
                        || actual.kind == SOL_TYPE_NEVER) return false;
                    arguments[index] = actual;
                    return true;
                }
                if (!sol_type_exact_equal(arguments[index], actual)) *conflict = true;
                return !*conflict;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (pattern.kind == SOL_TYPE_APPLICATION && actual.kind == SOL_TYPE_APPLICATION) {
        const SolTypeApplication *left = sol_type_application(checker->types, pattern);
        const SolTypeApplication *right = sol_type_application(checker->types, actual);
        const SolType *left_arguments = NULL;
        const SolType *right_arguments = NULL;
        size_t left_count = 0;
        size_t right_count = 0;
        if (left == NULL || right == NULL
            || !sol_type_application_arguments(
                checker->types,
                pattern,
                &left_arguments,
                &left_count
            )
            || !sol_type_application_arguments(
                checker->types,
                actual,
                &right_arguments,
                &right_count
            )) {
            sol_type_malformed(checker);
            return false;
        }
        if (left->constructor != right->constructor || left->definition != right->definition
            || left_count != right_count) {
            *conflict = true;
            return false;
        }
        for (size_t index = 0; index < left_count; ++index) {
            if (!sol_type_infer_argument(
                checker,
                left_arguments[index],
                right_arguments[index],
                owner,
                arguments,
                argument_count,
                conflict
            )) return false;
        }
    } else if (pattern.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && actual.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (pattern.definition >= checker->types->function_type_count
            || actual.definition >= checker->types->function_type_count) {
            sol_type_malformed(checker);
            return false;
        }
        const SolFunctionType *left = &checker->types->function_types[pattern.definition];
        const SolFunctionType *right = &checker->types->function_types[actual.definition];
        if (left->parameter_count != right->parameter_count
            || (left->effect_parameter == SOL_AST_NONE
                && (right->effect_parameter != SOL_AST_NONE
                    || !sol_type_effect_set_equal(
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
            if (!sol_type_infer_argument(
                checker,
                left->parameters[index],
                right->parameters[index],
                owner,
                arguments,
                argument_count,
                conflict
            )) return false;
        }
        if (!sol_type_infer_argument(
            checker,
            left->result,
            right->result,
            owner,
            arguments,
            argument_count,
            conflict
        )) return false;
    }
    return true;
}

static bool sol_type_signature_shape_matches_parameters(
    SolTypeChecker *checker,
    size_t expected_id,
    SolParameterId parameter_id,
    SolType result
) {
    if (expected_id >= checker->types->function_type_count) {
        sol_type_malformed(checker);
        return false;
    }
    size_t expected_count
        = checker->types->function_types[expected_id].parameter_count;
    size_t index = 0;
    while (parameter_id != SOL_AST_NONE && index < expected_count) {
        if (parameter_id >= checker->syntax->parameter_count) {
            sol_type_malformed(checker);
            return false;
        }
        SolType parameter = sol_type_from_id(
            checker,
            checker->syntax->parameters[parameter_id].type_id
        );
        if (!sol_type_equal(
            parameter,
            checker->types->function_types[expected_id].parameters[index]
        ) || checker->syntax->parameters[parameter_id].access
            != checker->types->function_types[expected_id].accesses[index]) return false;
        parameter_id = checker->syntax->parameters[parameter_id].next;
        ++index;
    }
    return parameter_id == SOL_AST_NONE && index == expected_count
        && sol_type_equal(
            result,
            checker->types->function_types[expected_id].result
        );
}

static SolType sol_type_closed_function_signature(SolTypeChecker *checker,
    SolType value);

static bool sol_type_record_coercion(
    SolTypeChecker *checker,
    SolExprId expression,
    SolType expected
) {
    SolTypeTable *types = checker->types;
    if (types->function_coercion_count == types->function_coercion_capacity) {
        size_t capacity = types->function_coercion_capacity == 0
            ? 8
            : types->function_coercion_capacity * 2;
        if (capacity < types->function_coercion_capacity
            || capacity > SIZE_MAX / sizeof(*types->function_coercions)) {
            checker->allocation_failed = true;
            return false;
        }
        if (!sol_resource_charge_arena(capacity - types->function_coercion_capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        SolFunctionCoercion *grown = realloc(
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
    types->function_coercions[types->function_coercion_count++] = (SolFunctionCoercion){
        .expression = expression,
        .expected = expected,
    };
    return true;
}

static bool sol_type_assignable(
    SolTypeChecker *checker,
    SolType expected,
    SolType actual,
    SolExprId expression
) {
    if (expected.kind != SOL_TYPE_FUNCTION_SIGNATURE) return sol_type_equal(expected, actual);
    if (expected.definition >= checker->types->function_type_count) {
        sol_type_malformed(checker);
        return false;
    }
    const SolFunctionType *expected_function
        = &checker->types->function_types[expected.definition];
    if (actual.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (actual.definition >= checker->types->function_type_count) {
            sol_type_malformed(checker);
            return false;
        }
        const SolFunctionType *actual_function
            = &checker->types->function_types[actual.definition];
        if (actual_function->parameter_count != expected_function->parameter_count
            || !sol_type_equal(actual_function->result, expected_function->result)) {
            return false;
        }
        for (size_t index = 0; index < actual_function->parameter_count; ++index) {
            if (actual_function->accesses[index] != expected_function->accesses[index]
                || !sol_type_equal(
                actual_function->parameters[index],
                expected_function->parameters[index]
            )) return false;
        }
        return expected_function->effect_parameter != SOL_AST_NONE
            || (actual_function->effect_parameter == SOL_AST_NONE
                && sol_type_effect_subset(checker, &actual_function->effects,
                    &expected_function->effects));
    }
    SolParameterId first_parameter = SOL_AST_NONE;
    SolType result = {.kind = SOL_TYPE_ERROR};
    if (actual.kind == SOL_TYPE_FUNCTION
        && actual.definition < checker->syntax->item_count) {
        if (sol_type_parameter_count(checker, actual.definition) != 0
            || checker->syntax->items[actual.definition].first_effect_parameter
                != SOL_AST_NONE) {
            sol_type_error(
                checker,
                "SOL-TYPE-020",
                checker->syntax->expressions[expression].span,
                "generic functions cannot be coerced to callbacks in this bootstrap"
            );
            return false;
        }
        first_parameter = checker->syntax->items[actual.definition].first_parameter;
        result = checker->types->definitions[actual.definition];
    } else if (actual.kind == SOL_TYPE_CAPABILITY_OPERATION
        && actual.definition < checker->syntax->capability_member_count) {
        const SolCapabilityMember *member
            = &checker->syntax->capability_members[actual.definition];
        first_parameter = member->first_parameter;
        result = sol_type_from_id(checker, member->return_type_id);
    } else {
        return sol_type_equal(expected, actual);
    }
    if (!sol_type_signature_shape_matches_parameters(
        checker,
        expected.definition,
        first_parameter,
        result
    )) return false;
    return sol_type_record_coercion(checker, expression, expected);
}

static bool sol_type_allocate(SolTypeChecker *checker) {
    size_t expression_count = checker->syntax->expression_count;
    size_t local_count = checker->hir->local_count;
    size_t definition_count = checker->hir->definition_count;
    if (expression_count > SIZE_MAX / sizeof(*checker->types->expressions)
        || expression_count > SIZE_MAX
            / sizeof(*checker->types->expression_capability_origins)
        || expression_count > SIZE_MAX
            / sizeof(*checker->types->expression_operation_origins)
        || expression_count > SIZE_MAX / sizeof(*checker->types->handlers)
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
        if (!sol_resource_charge_arena(count)) return false; \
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
    checker->types->handlers = malloc(expression_count * sizeof(*checker->types->handlers));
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
    checker->states = calloc(expression_count, sizeof(*checker->states));
    checker->declared_states = calloc(
        checker->syntax->type_count,
        sizeof(*checker->declared_states)
    );
    if ((expression_count != 0
            && (checker->types->expressions == NULL
                || checker->types->expression_capability_origins == NULL
                || checker->types->expression_operation_origins == NULL
                || checker->types->handlers == NULL
                || checker->types->call_instantiations == NULL
                || checker->types->method_resolutions == NULL
                || checker->types->field_resolutions == NULL
                || checker->types->variant_resolutions == NULL
                || checker->types->tuple_projections == NULL
                || checker->types->value_projections == NULL
                || checker->types->overloads == NULL
                || checker->types->constructions == NULL
                || checker->states == NULL))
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
    checker->types->handler_count = expression_count;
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
        checker->types->field_resolutions[index] = SOL_AST_NONE;
        checker->types->variant_resolutions[index] = SOL_AST_NONE;
        checker->types->tuple_projections[index] = SOL_AST_NONE;
        checker->types->overloads[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->pattern_count; ++index) {
        checker->types->pattern_variant_resolutions[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->pattern_binding_count; ++index) {
        checker->types->pattern_field_resolutions[index] = SOL_AST_NONE;
        checker->types->pattern_tuple_ordinals[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->argument_count; ++index) {
        checker->types->argument_field_resolutions[index] = SOL_AST_NONE;
    }
    checker->types->implementation_target_count = definition_count;
    checker->types->representation_count = definition_count;
    checker->types->construction_count = expression_count;
    checker->types->loop_fact_count = checker->syntax->statement_count;
    for (size_t index = 0; index < expression_count; ++index) {
        checker->types->expression_capability_origins[index] = SOL_PROVENANCE_NONE;
        checker->types->expression_operation_origins[index] = SOL_PROVENANCE_NONE;
        checker->types->handlers[index] = (SolHandler){
            .source_member = SOL_AST_NONE,
            .provider_member = SOL_AST_NONE,
            .root = SOL_AST_NONE,
        };
        checker->types->call_instantiations[index].function = SOL_AST_NONE;
        checker->types->constructions[index].definition = SOL_AST_NONE;
        checker->types->method_resolutions[index] = (SolMethodResolution){
            .kind = SOL_METHOD_RESOLUTION_NONE,
            .call = SOL_AST_NONE,
            .trait = SOL_AST_NONE,
            .requirement = SOL_AST_NONE,
            .implementation = SOL_AST_NONE,
            .method = SOL_AST_NONE,
        };
    }
    for (size_t index = 0; index < local_count; ++index) {
        checker->types->local_capability_origins[index] = SOL_PROVENANCE_NONE;
        checker->types->local_operation_origins[index] = SOL_PROVENANCE_NONE;
    }
    return true;
}

static void sol_type_error(
    SolTypeChecker *checker,
    const char *code,
    SolSpan span,
    const char *message
) {
    sol_diagnostics_add(
        checker->diagnostics,
        code,
        SOL_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static SolType sol_type_expression(SolTypeChecker *checker, SolExprId expression_id);
static SolType sol_type_from_id(SolTypeChecker *checker, SolTypeId type_id);
static SolVariantId sol_type_find_variant(
    SolTypeChecker *checker, SolDefId definition, SolSpan name);

static bool sol_type_mentions_parameter(
    const SolTypeChecker *checker,
    SolType type,
    SolTypeParameterId parameter,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == SOL_TYPE_PARAMETER) return type.definition == parameter;
    if (type.kind == SOL_TYPE_APPLICATION) {
        const SolType *arguments = NULL;
        size_t count = 0;
        if (!sol_type_application_arguments(
                checker->types, type, &arguments, &count)) return false;
        for (size_t index = 0; index < count; ++index) {
            if (sol_type_mentions_parameter(
                    checker, arguments[index], parameter, depth + 1)) return true;
        }
        return false;
    }
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && type.definition < checker->types->function_type_count) {
        const SolFunctionType *function
            = &checker->types->function_types[type.definition];
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (sol_type_mentions_parameter(
                    checker, function->parameters[index], parameter, depth + 1)) {
                return true;
            }
        }
        return sol_type_mentions_parameter(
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
static bool sol_type_expression_needs_context(
    SolTypeChecker *checker, SolExprId expression, size_t depth
) {
    if (expression >= checker->syntax->expression_count || depth >= 256) return false;
    const SolExpr *node = &checker->syntax->expressions[expression];
    SolArgumentId first_argument = SOL_AST_NONE;
    SolExprId head = SOL_AST_NONE;
    SolSpan variant_name = {0};
    bool variant = false;
    if (node->kind == SOL_EXPR_TUPLE) {
        first_argument = node->as.tuple.first_element;
    } else if (node->kind == SOL_EXPR_COLLECTION) {
        /* An empty list or map says nothing about its element types. */
        if (node->as.collection.first_element == SOL_AST_NONE) return true;
        first_argument = node->as.collection.first_element;
    } else if (node->kind == SOL_EXPR_RECORD) {
        head = node->as.record.type;
        first_argument = node->as.record.first_field;
    } else if (node->kind == SOL_EXPR_FIELD) {
        head = node->as.field.base;
        variant_name = node->as.field.name;
        variant = true;
    } else if (node->kind == SOL_EXPR_CALL) {
        SolExprId callee = node->as.call.callee;
        if (callee >= checker->syntax->expression_count) return false;
        if (checker->syntax->expressions[callee].kind != SOL_EXPR_FIELD) return false;
        head = checker->syntax->expressions[callee].as.field.base;
        variant_name = checker->syntax->expressions[callee].as.field.name;
        variant = true;
        first_argument = node->as.call.first_argument;
    } else if (node->kind == SOL_EXPR_BLOCK) {
        SolStatementId statement = node->as.block.first_statement;
        size_t statements = 0;
        while (statement < checker->syntax->statement_count
            && checker->syntax->statements[statement].next != SOL_AST_NONE
            && statements++ < checker->syntax->statement_count) {
            statement = checker->syntax->statements[statement].next;
        }
        return statement < checker->syntax->statement_count
            && checker->syntax->statements[statement].kind == SOL_STATEMENT_EXPRESSION
            && sol_type_expression_needs_context(checker,
                checker->syntax->statements[statement].as.expression, depth + 1);
    } else if (node->kind == SOL_EXPR_IF) {
        return sol_type_expression_needs_context(
                checker, node->as.if_expr.then_branch, depth + 1)
            && sol_type_expression_needs_context(
                checker, node->as.if_expr.else_branch, depth + 1);
    } else if (node->kind == SOL_EXPR_MATCH) {
        SolMatchArmId arm = node->as.match_expr.first_arm;
        size_t arms = 0;
        if (arm == SOL_AST_NONE) return false;
        while (arm < checker->syntax->match_arm_count
            && arms++ < checker->syntax->match_arm_count) {
            if (!sol_type_expression_needs_context(
                    checker, checker->syntax->match_arms[arm].value, depth + 1)) {
                return false;
            }
            arm = checker->syntax->match_arms[arm].next;
        }
        return arm == SOL_AST_NONE;
    } else {
        return false;
    }
    SolFieldId first_field = SOL_AST_NONE;
    SolTypeParameterId first_parameter = SOL_AST_NONE;
    if (node->kind != SOL_EXPR_TUPLE && node->kind != SOL_EXPR_COLLECTION) {
        if (head >= checker->syntax->expression_count
            || head >= checker->hir->resolution_count
            || checker->syntax->expressions[head].kind == SOL_EXPR_TYPE_APPLICATION) {
            return false;
        }
        SolResolution resolution = checker->hir->resolutions[head];
        if (resolution.kind != SOL_RESOLUTION_DEFINITION
            || resolution.target >= checker->syntax->item_count) return false;
        const SolSyntaxItem *item = &checker->syntax->items[resolution.target];
        if (item->first_type_parameter == SOL_AST_NONE
            || item->kind != (variant ? SOL_ITEM_ENUM : SOL_ITEM_RECORD)) return false;
        first_parameter = item->first_type_parameter;
        first_field = item->first_field;
        if (variant) {
            SolVariantId found = sol_type_find_variant(
                checker, resolution.target, variant_name);
            if (found == SOL_AST_NONE) return false;
            first_field = checker->syntax->variants[found].first_field;
        }
    }
    size_t traversed = 0;
    for (SolTypeParameterId parameter = first_parameter;
        parameter != SOL_AST_NONE && parameter < checker->syntax->type_parameter_count
            && traversed++ < checker->syntax->type_parameter_count;
        parameter = checker->syntax->type_parameters[parameter].next) {
        bool mentioned = false;
        size_t fields = 0;
        for (SolFieldId field = first_field;
            !mentioned && field != SOL_AST_NONE && field < checker->syntax->field_count
                && fields++ < checker->syntax->field_count;
            field = checker->syntax->fields[field].next) {
            mentioned = sol_type_mentions_parameter(checker,
                sol_type_from_id(checker, checker->syntax->fields[field].type),
                parameter, 0);
        }
        if (!mentioned) return true;
    }
    traversed = 0;
    while (first_argument != SOL_AST_NONE
        && first_argument < checker->syntax->argument_count
        && traversed++ < checker->syntax->argument_count) {
        if (sol_type_expression_needs_context(checker,
                checker->syntax->arguments[first_argument].value, depth + 1)) return true;
        first_argument = checker->syntax->arguments[first_argument].next;
    }
    return false;
}

static bool sol_type_context_available(
    const SolTypeChecker *checker,
    SolType type,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == SOL_TYPE_PARAMETER) {
        return type.definition < checker->syntax->type_parameter_count
            && checker->syntax->type_parameters[type.definition].owner_item
                == checker->current_definition;
    }
    if (type.kind != SOL_TYPE_APPLICATION) return type.kind != SOL_TYPE_UNKNOWN;
    const SolType *arguments = NULL;
    size_t count = 0;
    if (!sol_type_application_arguments(
            checker->types, type, &arguments, &count)) return false;
    for (size_t index = 0; index < count; ++index) {
        if (!sol_type_context_available(checker, arguments[index], depth + 1)) {
            return false;
        }
    }
    return true;
}
static SolType sol_type_expression_contextual(
    SolTypeChecker *checker, SolExprId expression_id
);
/* Checks an expression in a position that expects the given type. */
static SolType sol_type_expression_expected(
    SolTypeChecker *checker, SolExprId expression_id, SolType expected
) {
    SolType previous = checker->contextual_expected;
    checker->contextual_expected = expected;
    SolType result = sol_type_expression_contextual(checker, expression_id);
    checker->contextual_expected = previous;
    return result;
}
/* Checks an expression in a position that expects no particular type: an
   enclosing expectation never reaches an operand, callee or condition. */
static SolType sol_type_expression(SolTypeChecker *checker, SolExprId expression_id) {
    return sol_type_expression_expected(
        checker, expression_id, (SolType){.kind = SOL_TYPE_UNKNOWN});
}
static SolType sol_type_variant_call(
    SolTypeChecker *checker,
    SolType constructor,
    const SolExpr *call
);

static SolType sol_type_intern_variant_constructor(
    SolTypeChecker *checker,
    SolVariantId variant,
    SolType owner
) {
    for (size_t index = 0; index < checker->types->variant_constructor_count; ++index) {
        const SolVariantConstructor *candidate
            = &checker->types->variant_constructors[index];
        if (candidate->variant == variant
            && sol_type_exact_equal(candidate->owner, owner)) {
            return (SolType){.kind = SOL_TYPE_VARIANT, .definition = index};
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
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        if (!sol_resource_charge_arena(
            capacity - checker->types->variant_constructor_capacity)) {
            checker->allocation_failed = true;
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        SolVariantConstructor *grown = realloc(
            checker->types->variant_constructors,
            capacity * sizeof(*checker->types->variant_constructors)
        );
        if (grown == NULL) {
            checker->allocation_failed = true;
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        checker->types->variant_constructors = grown;
        checker->types->variant_constructor_capacity = capacity;
    }
    size_t id = checker->types->variant_constructor_count++;
    checker->types->variant_constructors[id] = (SolVariantConstructor){
        .variant = variant,
        .owner = owner,
    };
    return (SolType){.kind = SOL_TYPE_VARIANT, .definition = id};
}

static SolDefId sol_type_nominal_definition(
    SolTypeChecker *checker,
    SolType type
) {
    if (type.kind == SOL_TYPE_NOMINAL) return type.definition;
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    return application != NULL && application->constructor == SOL_TYPE_CONSTRUCTOR_USER
        ? application->definition
        : SOL_AST_NONE;
}

static SolType sol_type_member_template(
    SolTypeChecker *checker,
    SolType owner_type,
    SolType template
) {
    const SolTypeApplication *application = sol_type_application(
        checker->types,
        owner_type
    );
    const SolType *stored_arguments = NULL;
    size_t argument_count = 0;
    if (application == NULL || application->constructor != SOL_TYPE_CONSTRUCTOR_USER) {
        return template;
    }
    if (!sol_type_application_arguments(
        checker->types,
        owner_type,
        &stored_arguments,
        &argument_count
    )) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType *arguments = malloc(argument_count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    memcpy(arguments, stored_arguments, argument_count * sizeof(*arguments));
    SolDefId definition = application->definition;
    SolType result = sol_type_substitute(
        checker,
        template,
        definition,
        arguments,
        argument_count
    );
    free(arguments);
    return result;
}

static bool sol_type_representation_has_capability(
    SolTypeChecker *checker,
    SolType type,
    size_t depth,
    SolType *expanded,
    bool unresolved_parameters,
    bool function_shapes
) {
    if (depth >= 256) return true;
    if (type.kind == SOL_TYPE_PARAMETER) return unresolved_parameters;
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE && !function_shapes) return true;
    SolDefId definition = sol_type_nominal_definition(checker, type);
    const SolTypeApplication *application = NULL;
    const SolType *arguments = NULL;
    size_t count = 0;
    if (type.kind == SOL_TYPE_APPLICATION) {
        application = sol_type_application(checker->types, type);
        if (application == NULL || !sol_type_application_arguments(
            checker->types, type, &arguments, &count
        )) return true;
        if (application->constructor != SOL_TYPE_CONSTRUCTOR_USER) {
            for (size_t index = 0; index < count; ++index) {
                if (sol_type_representation_has_capability(
                    checker, arguments[index], depth + 1, expanded,
                    unresolved_parameters, function_shapes
                )) return true;
            }
        }
    }
    if (definition != SOL_AST_NONE) {
        if (definition >= checker->syntax->item_count) return true;
        SolItemKind kind = checker->syntax->items[definition].kind;
        if (kind == SOL_ITEM_CAPABILITY) return true;
        if (kind != SOL_ITEM_TYPE && kind != SOL_ITEM_RECORD && kind != SOL_ITEM_ENUM) {
            return false;
        }
        for (size_t index = 0; index < depth; ++index) {
            if (sol_type_exact_equal(expanded[index], type)) return false;
        }
        expanded[depth] = type;
        if (kind == SOL_ITEM_TYPE) {
            const SolTypeRepresentation *representation = sol_type_representation(
                checker->types, definition
            );
            if (representation == NULL) return true;
            SolType next = type.kind == SOL_TYPE_APPLICATION
                ? sol_type_member_template(checker, type, representation->representation)
                : representation->representation;
            bool result = sol_type_representation_has_capability(
                checker, next, depth + 1, expanded,
                unresolved_parameters, function_shapes
            );
            return result;
        }
        if (kind == SOL_ITEM_RECORD) {
            SolFieldId field = checker->syntax->items[definition].first_field;
            while (field != SOL_AST_NONE) {
                if (field >= checker->syntax->field_count) {
                    sol_type_malformed(checker);
                    return true;
                }
                SolType field_type = sol_type_member_template(
                    checker,
                    type,
                    sol_type_from_id(checker, checker->syntax->fields[field].type)
                );
                if (sol_type_representation_has_capability(
                    checker, field_type, depth + 1, expanded,
                    unresolved_parameters, function_shapes
                )) return true;
                field = checker->syntax->fields[field].next;
            }
        } else {
            SolVariantId variant = checker->syntax->items[definition].first_variant;
            while (variant != SOL_AST_NONE) {
                if (variant >= checker->syntax->variant_count) {
                    sol_type_malformed(checker);
                    return true;
                }
                SolFieldId field = checker->syntax->variants[variant].first_field;
                while (field != SOL_AST_NONE) {
                    if (field >= checker->syntax->field_count) {
                        sol_type_malformed(checker);
                        return true;
                    }
                    SolType field_type = sol_type_member_template(
                        checker,
                        type,
                        sol_type_from_id(checker, checker->syntax->fields[field].type)
                    );
                    if (sol_type_representation_has_capability(
                        checker, field_type, depth + 1, expanded,
                        unresolved_parameters, function_shapes
                    )) return true;
                    field = checker->syntax->fields[field].next;
                }
                variant = checker->syntax->variants[variant].next;
            }
        }
    } else if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE && function_shapes) {
        if (type.definition >= checker->types->function_type_count) return true;
        const SolFunctionType *function = &checker->types->function_types[type.definition];
        if (sol_type_representation_has_capability(
            checker, function->result, depth + 1, expanded,
            unresolved_parameters, function_shapes
        )) {
            return true;
        }
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (sol_type_representation_has_capability(
                checker, function->parameters[index], depth + 1, expanded,
                unresolved_parameters, function_shapes
            )) return true;
        }
    }
    return false;
}

static bool sol_type_representation_reaches(
    SolTypeChecker *checker,
    SolType type,
    SolDefId target,
    size_t depth,
    unsigned char *expanded
) {
    if (depth >= 256) return true;
    SolDefId definition = sol_type_nominal_definition(checker, type);
    if (definition == target) return true;
    const SolType *arguments = NULL;
    size_t count = 0;
    if (type.kind == SOL_TYPE_APPLICATION) {
        if (!sol_type_application_arguments(checker->types, type, &arguments, &count)) {
            return true;
        }
        const SolTypeApplication *application = sol_type_application(checker->types, type);
        if (application == NULL) return true;
        if (application->constructor != SOL_TYPE_CONSTRUCTOR_USER) {
            for (size_t index = 0; index < count; ++index) {
                if (sol_type_representation_reaches(
                    checker, arguments[index], target, depth + 1, expanded
                )) return true;
            }
        }
    }
    if (definition != SOL_AST_NONE) {
        if (definition >= checker->syntax->item_count) return true;
        SolItemKind kind = checker->syntax->items[definition].kind;
        if (kind != SOL_ITEM_TYPE && kind != SOL_ITEM_RECORD && kind != SOL_ITEM_ENUM) {
            return false;
        }
        if (expanded[definition] != 0) return false;
        expanded[definition] = 1;
        if (kind == SOL_ITEM_TYPE) {
            const SolTypeRepresentation *representation = sol_type_representation(
                checker->types, definition
            );
            if (representation == NULL) return true;
            SolType next = type.kind == SOL_TYPE_APPLICATION
                ? sol_type_member_template(checker, type, representation->representation)
                : representation->representation;
            bool result = sol_type_representation_reaches(
                checker, next, target, depth + 1, expanded
            );
            expanded[definition] = 0;
            return result;
        }
        if (kind == SOL_ITEM_RECORD) {
            SolFieldId field = checker->syntax->items[definition].first_field;
            while (field != SOL_AST_NONE) {
                if (field >= checker->syntax->field_count) return true;
                SolType field_type = sol_type_member_template(
                    checker, type,
                    sol_type_from_id(checker, checker->syntax->fields[field].type)
                );
                if (sol_type_representation_reaches(
                    checker, field_type, target, depth + 1, expanded
                )) return true;
                field = checker->syntax->fields[field].next;
            }
        } else {
            SolVariantId variant = checker->syntax->items[definition].first_variant;
            while (variant != SOL_AST_NONE) {
                if (variant >= checker->syntax->variant_count) return true;
                SolFieldId field = checker->syntax->variants[variant].first_field;
                while (field != SOL_AST_NONE) {
                    if (field >= checker->syntax->field_count) return true;
                    SolType field_type = sol_type_member_template(
                        checker, type,
                        sol_type_from_id(checker, checker->syntax->fields[field].type)
                    );
                    if (sol_type_representation_reaches(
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

static bool sol_type_concrete_representation_has_capability(
    SolTypeChecker *checker,
    SolType type
) {
    SolType *expanded = calloc(256, sizeof(*expanded));
    if (expanded == NULL) {
        checker->allocation_failed = true;
        return true;
    }
    bool result = sol_type_representation_has_capability(
        checker, type, 0, expanded, false, true);
    free(expanded);
    return result;
}

/*
 * Type parameters range over data: a type argument is never a capability or
 * a function, nor a type that holds one. Generic code can therefore copy and
 * compare a value of a parameter type, and no authority hides inside one.
 */
static bool sol_type_is_data(SolTypeChecker *checker, SolType type) {
    if (type.kind == SOL_TYPE_FUNCTION || type.kind == SOL_TYPE_FUNCTION_SIGNATURE
        || type.kind == SOL_TYPE_CAPABILITY_OPERATION
        || type.kind == SOL_TYPE_TRAIT_METHOD) return false;
    SolType expanded[256] = {0};
    return !sol_type_representation_has_capability(
        checker, type, 0, expanded, false, false);
}

/* Reports the first inferred type argument that is not data. */
static bool sol_type_arguments_are_data(
    SolTypeChecker *checker, const SolType *arguments, size_t count, SolSpan span
) {
    for (size_t index = 0; index < count; ++index) {
        if (sol_type_is_data(checker, arguments[index])) continue;
        sol_type_error_named(checker, "SOL-TYPE-032", span,
            "a type argument must be data, but ", arguments[index],
            " is or holds a capability or a function");
        return false;
    }
    return true;
}

/* Reports each written type argument in the list that is not data. */
static void sol_type_written_arguments_are_data(
    SolTypeChecker *checker, SolTypeArgumentId argument
) {
    for (size_t traversed = 0; argument < checker->syntax->type_argument_count
        && traversed < checker->syntax->type_argument_count; ++traversed) {
        SolTypeId written = checker->syntax->type_arguments[argument].type;
        if (written < checker->syntax->type_count) {
            SolType type = checker->types->declared_types[written];
            if (type.kind != SOL_TYPE_ERROR && type.kind != SOL_TYPE_UNKNOWN) {
                sol_type_arguments_are_data(checker, &type, 1,
                    checker->syntax->types[written].span);
            }
        }
        argument = checker->syntax->type_arguments[argument].next;
    }
}

static SolType sol_type_replace_self(SolTypeChecker *checker, SolType type, SolType target) {
    if (type.kind == SOL_TYPE_SELF) return target;
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolFunctionType *original = &checker->types->function_types[type.definition];
        SolFunctionType candidate = {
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
            return (SolType){.kind = SOL_TYPE_ERROR};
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
            candidate.parameters[index] = sol_type_replace_self(
                checker, candidate.parameters[index], target
            );
        }
        candidate.result = sol_type_replace_self(checker, candidate.result, target);
        return sol_type_intern_function(checker, candidate);
    }
    if (type.kind != SOL_TYPE_APPLICATION) return type;
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    const SolType *stored = NULL;
    size_t count = 0;
    if (application == NULL || !sol_type_application_arguments(
        checker->types, type, &stored, &count
    )) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolTypeApplication descriptor = *application;
    SolType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    memcpy(arguments, stored, count * sizeof(*arguments));
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = sol_type_replace_self(checker, arguments[index], target);
    }
    return sol_type_intern_application(
        checker, descriptor.constructor, descriptor.definition, arguments, count
    );
}

static bool sol_type_closed_target(SolTypeChecker *checker, SolType type, size_t depth) {
    if (depth >= 256) return false;
    if (type.kind == SOL_TYPE_INT64 || type.kind == SOL_TYPE_BOOL
        || type.kind == SOL_TYPE_TEXT || type.kind == SOL_TYPE_UNIT) return true;
    if (type.kind == SOL_TYPE_NOMINAL) {
        return type.definition < checker->syntax->item_count
            && (checker->syntax->items[type.definition].kind == SOL_ITEM_RECORD
                || checker->syntax->items[type.definition].kind == SOL_ITEM_ENUM
                || checker->syntax->items[type.definition].kind == SOL_ITEM_TYPE)
            && sol_type_parameter_count(checker, type.definition) == 0;
    }
    if (type.kind != SOL_TYPE_APPLICATION) return false;
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    const SolType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || application->constructor != SOL_TYPE_CONSTRUCTOR_USER
        || !sol_type_application_arguments(checker->types, type, &arguments, &count)) {
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        if (!sol_type_closed_target(checker, arguments[index], depth + 1)) return false;
    }
    return true;
}

static SolTraitMethodId sol_type_find_trait_method(
    SolTypeChecker *checker,
    SolDefId owner,
    SolSpan name
) {
    SolTraitMethodId method = checker->syntax->items[owner].first_trait_method;
    size_t traversed = 0;
    while (method != SOL_AST_NONE) {
        if (method >= checker->syntax->trait_method_count
            || traversed++ >= checker->syntax->trait_method_count) {
            sol_type_malformed(checker);
            return SOL_AST_NONE;
        }
        if (sol_type_name_equal(
            checker->source, checker->syntax->trait_methods[method].name, name
        )) return method;
        method = checker->syntax->trait_methods[method].next;
    }
    return SOL_AST_NONE;
}

static SolTraitMethodId sol_type_resolve_method(
    SolTypeChecker *checker,
    SolType receiver,
    SolSpan name,
    SolDefId *trait,
    SolDefId *implementation
) {
    *trait = SOL_AST_NONE;
    *implementation = SOL_AST_NONE;
    if (receiver.kind == SOL_TYPE_SELF) {
        /* Only a trait's own clauses see `Self` unreplaced: it is bounded by
           that trait. */
        if (receiver.definition >= checker->syntax->item_count
            || checker->syntax->items[receiver.definition].kind != SOL_ITEM_TRAIT) {
            return SOL_AST_NONE;
        }
        *trait = receiver.definition;
        return sol_type_find_trait_method(checker, *trait, name);
    }
    if (receiver.kind == SOL_TYPE_PARAMETER) {
        if (receiver.definition >= checker->hir->bound_resolution_count) return SOL_AST_NONE;
        SolResolution bound = checker->hir->bound_resolutions[receiver.definition];
        if (bound.kind != SOL_RESOLUTION_DEFINITION) return SOL_AST_NONE;
        *trait = bound.target;
        return sol_type_find_trait_method(checker, *trait, name);
    }
    SolTraitMethodId found = SOL_AST_NONE;
    for (SolDefId item = 0; item < checker->syntax->item_count; ++item) {
        if (checker->syntax->items[item].kind != SOL_ITEM_IMPLEMENTATION
            || item >= checker->types->implementation_target_count
            || !sol_type_exact_equal(checker->types->implementation_targets[item], receiver)) {
            continue;
        }
        SolTraitMethodId method = sol_type_find_trait_method(checker, item, name);
        if (method != SOL_AST_NONE) {
            if (found != SOL_AST_NONE) {
                sol_type_error(checker, "SOL-TYPE-021", name,
                    "method call is ambiguous across trait implementations");
                *trait = SOL_AST_NONE;
                *implementation = SOL_AST_NONE;
                return SOL_AST_NONE;
            }
            *implementation = item;
            SolResolution resolution = checker->hir->trait_resolutions[item];
            *trait = resolution.kind == SOL_RESOLUTION_DEFINITION
                ? resolution.target : SOL_AST_NONE;
            found = method;
        }
    }
    return found;
}

static bool sol_type_has_implementation(
    SolTypeChecker *checker,
    SolDefId trait,
    SolType target
) {
    if (target.kind == SOL_TYPE_PARAMETER) {
        if (target.definition >= checker->hir->bound_resolution_count) return false;
        SolResolution evidence = checker->hir->bound_resolutions[target.definition];
        return evidence.kind == SOL_RESOLUTION_DEFINITION
            && evidence.target == trait;
    }
    for (SolDefId item = 0; item < checker->syntax->item_count; ++item) {
        if (checker->syntax->items[item].kind == SOL_ITEM_IMPLEMENTATION
            && checker->hir->trait_resolutions[item].kind == SOL_RESOLUTION_DEFINITION
            && checker->hir->trait_resolutions[item].target == trait
            && sol_type_exact_equal(checker->types->implementation_targets[item], target)) {
            return true;
        }
    }
    return false;
}

static SolType sol_type_expression_application(
    SolTypeChecker *checker,
    const SolExpr *expression
) {
    SolType base = sol_type_expression(checker, expression->as.type_application.base);
    SolDefId definition = base.kind == SOL_TYPE_FUNCTION
        ? base.definition
        : sol_type_nominal_definition(checker, base);
    size_t count = 0;
    SolTypeArgumentId argument = expression->as.type_application.first_argument;
    while (argument != SOL_AST_NONE) {
        if (argument >= checker->syntax->type_argument_count
            || count++ >= checker->syntax->type_argument_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        argument = checker->syntax->type_arguments[argument].next;
    }
    if (definition == SOL_AST_NONE || definition >= checker->syntax->item_count) {
        sol_type_error(
            checker,
            "SOL-TYPE-016",
            expression->span,
            "type arguments can only be applied to a generic declaration"
        );
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    size_t expected = sol_type_parameter_count(checker, definition);
    if (expected == 0 || count != expected) {
        sol_type_error(
            checker,
            "SOL-TYPE-016",
            expression->span,
            expected == 0
                ? "type arguments cannot be applied to a nongeneric declaration"
                : "explicit type argument count does not match the declaration"
        );
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (base.kind == SOL_TYPE_FUNCTION) return base;
    SolType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    argument = expression->as.type_application.first_argument;
    bool valid = true;
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = sol_type_from_id(
            checker,
            checker->syntax->type_arguments[argument].type
        );
        valid = valid && arguments[index].kind != SOL_TYPE_ERROR;
        argument = checker->syntax->type_arguments[argument].next;
    }
    if (!valid) {
        free(arguments);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType result = sol_type_intern_application(
        checker,
        SOL_TYPE_CONSTRUCTOR_USER,
        definition,
        arguments,
        count
    );
    return result;
}

static SolLocalId sol_type_find_local(
    SolTypeChecker *checker,
    SolLocalKind kind,
    size_t syntax_id
) {
    for (size_t index = 0; index < checker->hir->local_count; ++index) {
        const SolHirLocal *local = &checker->hir->locals[index];
        if (local->owner == checker->current_definition
            && local->kind == kind
            && local->syntax_id == syntax_id) {
            return index;
        }
    }
    return SOL_AST_NONE;
}

static bool sol_type_is_capability(SolTypeChecker *checker, SolType type) {
    return type.kind == SOL_TYPE_NOMINAL
        && type.definition < checker->syntax->item_count
        && checker->syntax->items[type.definition].kind == SOL_ITEM_CAPABILITY;
}

static SolProvenanceId sol_type_path_origin(
    SolTypeChecker *checker,
    SolExprId expression_id,
    const SolProvenanceId *local_origins
) {
    if (expression_id >= checker->syntax->expression_count) {
        sol_type_malformed(checker);
        return SOL_PROVENANCE_NONE;
    }
    const SolExpr *expression = &checker->syntax->expressions[expression_id];
    SolResolution resolution = checker->hir->resolutions[expression_id];
    if (expression->kind != SOL_EXPR_PATH
        || resolution.kind != SOL_RESOLUTION_LOCAL
        || resolution.target >= checker->hir->local_count) {
        return SOL_PROVENANCE_NONE;
    }
    const SolHirLocal *local = &checker->hir->locals[resolution.target];
    if (local->owner != checker->current_definition
        || resolution.target >= checker->types->local_count) {
        return SOL_PROVENANCE_NONE;
    }
    return local_origins[resolution.target];
}

static SolProvenanceId sol_type_block_origin(
    SolTypeChecker *checker,
    const SolExpr *block,
    const SolProvenanceId *expression_origins
) {
    SolProvenanceId result = SOL_PROVENANCE_NONE;
    bool terminated = false;
    SolStatementId statement_id = block->as.block.first_statement;
    size_t traversed = 0;
    while (statement_id != SOL_AST_NONE && traversed++ < checker->syntax->statement_count) {
        const SolStatement *statement = &checker->syntax->statements[statement_id];
        SolExprId value_id = statement->kind == SOL_STATEMENT_LOOP
                || statement->kind == SOL_STATEMENT_WHILE
            ? statement->as.loop_statement.body
            : statement->kind == SOL_STATEMENT_BREAK
                    || statement->kind == SOL_STATEMENT_CONTINUE
                    || statement->kind == SOL_STATEMENT_UNREACHABLE
                ? SOL_AST_NONE
            : statement->kind == SOL_STATEMENT_LET
                || statement->kind == SOL_STATEMENT_VAR
            ? statement->as.let_statement.value
            : statement->kind == SOL_STATEMENT_ASSIGNMENT
                ? statement->as.assignment.value
            : statement->kind == SOL_STATEMENT_FAIL
                ? statement->as.fail_statement.error
            : statement->kind == SOL_STATEMENT_PANIC
                ? statement->as.panic_statement.message
            : statement->kind == SOL_STATEMENT_REQUIRE
                ? statement->as.require_statement.fallback_block
                : statement->as.expression;
        if (value_id == SOL_AST_NONE) {
            if (!terminated) result = SOL_PROVENANCE_NONE;
            if (statement->kind == SOL_STATEMENT_UNREACHABLE) terminated = true;
            statement_id = statement->next;
            continue;
        }
        SolType value = checker->types->expressions[value_id];
        if (!terminated) {
            if (statement->kind == SOL_STATEMENT_EXPRESSION
                && value.kind != SOL_TYPE_NEVER
                && value.kind != SOL_TYPE_UNKNOWN
                && value.kind != SOL_TYPE_ERROR) {
                result = expression_origins[value_id];
            } else {
                result = SOL_PROVENANCE_NONE;
            }
            terminated = statement->kind == SOL_STATEMENT_RETURN
                || statement->kind == SOL_STATEMENT_BREAK
                || statement->kind == SOL_STATEMENT_CONTINUE
                || statement->kind == SOL_STATEMENT_PANIC
                || statement->kind == SOL_STATEMENT_FAIL
                || (statement->kind != SOL_STATEMENT_REQUIRE
                    && value.kind == SOL_TYPE_NEVER);
        }
        statement_id = statement->next;
    }
    return result;
}

static bool sol_type_join_origin(
    SolTypeChecker *checker,
    SolExprId value_id,
    const SolProvenanceId *expression_origins,
    SolProvenanceId *origin,
    bool *have_value
) {
    SolType value = checker->types->expressions[value_id];
    if (value.kind == SOL_TYPE_NEVER) return true;
    SolProvenanceId value_origin = expression_origins[value_id];
    if (value.kind == SOL_TYPE_UNKNOWN || value.kind == SOL_TYPE_ERROR
        || value_origin == SOL_PROVENANCE_NONE) {
        return false;
    }
    if (!*have_value) {
        *origin = value_origin;
        *have_value = true;
        return true;
    }
    *origin = sol_type_union_provenance(checker, *origin, value_origin);
    return *origin != SOL_PROVENANCE_NONE;
}

static SolProvenanceId sol_type_join_expression_origin(
    SolTypeChecker *checker,
    const SolExpr *expression,
    const SolProvenanceId *expression_origins
) {
    SolProvenanceId origin = SOL_PROVENANCE_NONE;
    bool have_value = false;
    if (expression->kind == SOL_EXPR_IF) {
        if (!sol_type_join_origin(
                checker,
                expression->as.if_expr.then_branch,
                expression_origins,
                &origin,
                &have_value
            )
            || !sol_type_join_origin(
                checker,
                expression->as.if_expr.else_branch,
                expression_origins,
                &origin,
                &have_value
            )) {
            return SOL_PROVENANCE_NONE;
        }
    } else {
        SolMatchArmId arm_id = expression->as.match_expr.first_arm;
        size_t traversed = 0;
        while (arm_id != SOL_AST_NONE && traversed++ < checker->syntax->match_arm_count) {
            const SolMatchArm *arm = &checker->syntax->match_arms[arm_id];
            if (!sol_type_join_origin(
                checker,
                arm->value,
                expression_origins,
                &origin,
                &have_value
            )) {
                return SOL_PROVENANCE_NONE;
            }
            arm_id = arm->next;
        }
    }
    return have_value ? origin : SOL_PROVENANCE_NONE;
}

static SolExprId sol_type_find_authority_actual(
    SolTypeChecker *checker,
    const SolExpr *call,
    SolParameterId first_parameter,
    SolParameterId required
) {
    SolParameterId parameter = first_parameter;
    SolArgumentId argument = call->as.call.first_argument;
    size_t traversed = 0;
    while (argument != SOL_AST_NONE && parameter != SOL_AST_NONE) {
        if (argument >= checker->syntax->argument_count
            || parameter >= checker->syntax->parameter_count
            || traversed++ >= checker->syntax->argument_count) {
            return SOL_AST_NONE;
        }
        const SolArgument *actual = &checker->syntax->arguments[argument];
        if (parameter == required) return actual->value;
        argument = actual->next;
        parameter = checker->syntax->parameters[parameter].next;
    }
    return SOL_AST_NONE;
}

static SolProvenanceId sol_type_expression_origin(
    SolTypeChecker *checker,
    SolExprId expression_id,
    SolType type,
    bool capability
) {
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    bool tuple = application != NULL
        && application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE;
    if (capability ? !sol_type_is_capability(checker, type) && !tuple
                   : type.kind != SOL_TYPE_CAPABILITY_OPERATION && !tuple) {
        return SOL_PROVENANCE_NONE;
    }
    const SolExpr *expression = &checker->syntax->expressions[expression_id];
    const SolProvenanceId *expression_origins = capability
        ? checker->types->expression_capability_origins
        : checker->types->expression_operation_origins;
    const SolProvenanceId *local_origins = capability
        ? checker->types->local_capability_origins
        : checker->types->local_operation_origins;
    if (expression->kind == SOL_EXPR_OLD) {
        return expression_origins[expression->as.old_expression];
    }
    if (capability && expression->kind == SOL_EXPR_RESULT && checker->in_contract) {
        if (checker->current_member != SOL_AST_NONE) {
            const SolCapabilityMember *member
                = &checker->syntax->capability_members[checker->current_member];
            return member->result_authority_from_self
                ? sol_type_singleton_provenance(
                    checker,
                    checker->syntax->items[member->owner_item].capability_source
                )
                : SOL_PROVENANCE_NONE;
        }
        return sol_type_singleton_provenance(
            checker,
            checker->syntax->items[
                checker->current_definition
            ].result_authority_parameter
        );
    }
    if (expression->kind == SOL_EXPR_TUPLE) {
        SolProvenanceId origin = SOL_PROVENANCE_NONE;
        SolArgumentId element = expression->as.tuple.first_element;
        size_t traversed = 0;
        while (element != SOL_AST_NONE
            && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count) {
            SolExprId value = checker->syntax->arguments[element].value;
            if (value >= checker->types->expression_count) return SOL_PROVENANCE_NONE;
            SolProvenanceId value_origin = expression_origins[value];
            if (value_origin != SOL_PROVENANCE_NONE) {
                origin = origin == SOL_PROVENANCE_NONE
                    ? value_origin
                    : sol_type_union_provenance(checker, origin, value_origin);
            }
            element = checker->syntax->arguments[element].next;
        }
        return origin;
    }
    if (expression->kind == SOL_EXPR_FIELD) {
        if (expression_id < checker->types->tuple_projection_count
            && checker->types->tuple_projections[expression_id] != SOL_AST_NONE) {
            return expression_origins[expression->as.field.base];
        }
        if (!capability) {
            return checker->types->expression_capability_origins[
                expression->as.field.base];
        }
    }
    if (capability && expression->kind == SOL_EXPR_CALL) {
        SolExprId callee = expression->as.call.callee;
        if (callee < checker->types->expression_count) {
            SolType callee_type = checker->types->expressions[callee];
            if (callee_type.kind == SOL_TYPE_FUNCTION
                && callee_type.definition < checker->syntax->item_count) {
                const SolSyntaxItem *function
                    = &checker->syntax->items[callee_type.definition];
                if (function->result_authority_parameter != SOL_AST_NONE) {
                    SolExprId actual = sol_type_find_authority_actual(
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
            if (callee_type.kind == SOL_TYPE_CAPABILITY_OPERATION
                && callee_type.definition < checker->syntax->capability_member_count
                && checker->syntax->capability_members[
                    callee_type.definition
                ].result_authority_from_self) {
                return checker->types->expression_operation_origins[callee];
            }
        }
    }
    if (capability && expression->kind == SOL_EXPR_RECORD) {
        SolExprId type_expression = expression->as.record.type;
        SolResolution resolution = checker->hir->resolutions[type_expression];
        if (resolution.kind == SOL_RESOLUTION_DEFINITION
            && resolution.target < checker->syntax->item_count) {
            const SolSyntaxItem *item = &checker->syntax->items[resolution.target];
            if (item->kind == SOL_ITEM_CAPABILITY
                && item->capability_source != SOL_AST_NONE) {
                SolArgumentId field = expression->as.record.first_field;
                if (field < checker->syntax->argument_count) {
                    return checker->types->expression_capability_origins[
                        checker->syntax->arguments[field].value
                    ];
                }
            }
        }
    }
    if (expression->kind == SOL_EXPR_PATH) {
        return sol_type_path_origin(checker, expression_id, local_origins);
    }
    if (expression->kind == SOL_EXPR_HANDLE) {
        SolExprId body = expression->as.handle.body;
        return body < checker->types->expression_count
            ? expression_origins[body]
            : SOL_PROVENANCE_NONE;
    }
    if (expression->kind == SOL_EXPR_BLOCK) {
        return sol_type_block_origin(checker, expression, expression_origins);
    }
    if (expression->kind == SOL_EXPR_IF || expression->kind == SOL_EXPR_MATCH) {
        return sol_type_join_expression_origin(checker, expression, expression_origins);
    }
    return SOL_PROVENANCE_NONE;
}

static SolType sol_type_arguments(SolTypeChecker *checker, SolArgumentId argument_id) {
    SolType last = {.kind = SOL_TYPE_UNIT};
    size_t traversed = 0;
    while (argument_id != SOL_AST_NONE && traversed++ < checker->syntax->argument_count) {
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        last = sol_type_expression(checker, argument->value);
        argument_id = argument->next;
    }
    if (argument_id != SOL_AST_NONE) {
        sol_type_malformed(checker);
    }
    return last;
}

static bool sol_type_assignment_root(SolTypeChecker *checker, SolExprId expression_id,
    SolResolution *resolution, bool *projected) {
    if (expression_id >= checker->syntax->expression_count) return false;
    SolExprId current = expression_id;
    *projected = false;
    for (;;) {
        const SolExpr *node = &checker->syntax->expressions[current];
        if (node->kind == SOL_EXPR_FIELD) {
            if (checker->types->field_resolutions[current] == SOL_AST_NONE
                && checker->types->tuple_projections[current] == SOL_AST_NONE) return false;
            current = node->as.field.base;
        } else if (node->kind == SOL_EXPR_BINARY
            && node->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET) {
            /* `base[index]` is a place when its base is one. */
            current = node->as.binary.left;
        } else {
            break;
        }
        *projected = true;
        if (current >= checker->syntax->expression_count) return false;
    }
    if (checker->syntax->expressions[current].kind != SOL_EXPR_PATH
        || current >= checker->hir->resolution_count) return false;
    *resolution = checker->hir->resolutions[current];
    return resolution->kind == SOL_RESOLUTION_LOCAL
        && resolution->target < checker->hir->local_count;
}

static bool sol_type_projected_assignment_has_authority(
    SolTypeChecker *checker, SolType type
) {
    if (type.kind == SOL_TYPE_SELF || type.kind == SOL_TYPE_CAPABILITY_OPERATION) return true;
    /* A function value that is not a bound operation is data. */
    if (type.kind == SOL_TYPE_FUNCTION || type.kind == SOL_TYPE_FUNCTION_SIGNATURE) return false;
    SolType expanded[256] = {0};
    return sol_type_representation_has_capability(checker, type, 0, expanded, false, true);
}

static SolType sol_type_closed_function_signature(SolTypeChecker *checker,
    SolType value) {
    if (value.kind != SOL_TYPE_FUNCTION || value.definition >= checker->syntax->item_count)
        return value;
    const SolSyntaxItem *item = &checker->syntax->items[value.definition];
    if (item->kind != SOL_ITEM_FUNCTION || sol_type_parameter_count(checker, value.definition)
            != 0 || item->first_effect_parameter != SOL_AST_NONE) return value;
    for (SolEffectId effect = item->first_effect; effect != SOL_AST_NONE;
            effect = checker->syntax->effects[effect].next) {
        if (effect >= checker->syntax->effect_count
            || !checker->syntax->effects[effect].is_pure) return value;
    }
    size_t count = 0; SolParameterId parameter = item->first_parameter;
    while (parameter != SOL_AST_NONE) {
        if (parameter >= checker->syntax->parameter_count || count == SIZE_MAX) {
            sol_type_malformed(checker); return (SolType){.kind = SOL_TYPE_ERROR};
        }
        ++count; parameter = checker->syntax->parameters[parameter].next;
    }
    SolFunctionType candidate = {.parameter_count = count, .effect_parameter = SOL_AST_NONE,
        .result = checker->types->definitions[value.definition]};
    if (count) {
        candidate.parameters = malloc(count * sizeof(*candidate.parameters));
        candidate.accesses = malloc(count * sizeof(*candidate.accesses));
        if (!candidate.parameters || !candidate.accesses) {
            free(candidate.parameters); free(candidate.accesses); checker->allocation_failed = true;
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    parameter = item->first_parameter;
    for (size_t i = 0; i < count; ++i) {
        candidate.parameters[i] = sol_type_from_id(checker,
            checker->syntax->parameters[parameter].type_id);
        candidate.accesses[i] = checker->syntax->parameters[parameter].access;
        parameter = checker->syntax->parameters[parameter].next;
    }
    return sol_type_intern_function(checker, candidate);
}

/* A local exact function remains a direct function unless every call through
 * that binding has callback syntax.  This preserves named-argument direct
 * calls while giving the bounded local callback producer its signature type. */
static bool sol_type_local_needs_callback_signature(const SolTypeChecker *checker,
    SolLocalId local) {
    bool callback_use = false;
    for (size_t expression = 0; expression < checker->syntax->expression_count;
            ++expression) {
        const SolExpr *call = &checker->syntax->expressions[expression];
        if (call->kind != SOL_EXPR_CALL || call->as.call.callee
                >= checker->hir->resolution_count) continue;
        const SolResolution *resolution
            = &checker->hir->resolutions[call->as.call.callee];
        if (resolution->kind != SOL_RESOLUTION_LOCAL || resolution->target != local) continue;
        for (SolArgumentId argument = call->as.call.first_argument;
                argument != SOL_AST_NONE;) {
            if (argument >= checker->syntax->argument_count
                || checker->syntax->arguments[argument].is_named) return false;
            argument = checker->syntax->arguments[argument].next;
        }
        callback_use = true;
    }
    return callback_use;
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

static void sol_type_list_free(SolTypeList *list) {
    free(list->items);
    *list = (SolTypeList){0};
}

static bool sol_type_list_contains(const SolTypeList *list, SolType type) {
    for (size_t index = 0; index < list->count; ++index) {
        if (sol_type_exact_equal(list->items[index], type)) return true;
    }
    return false;
}

/* Adds a type the list lacks; *added tells whether it did. */
static bool sol_type_list_add(
    SolTypeChecker *checker, SolTypeList *list, SolType type, bool *added
) {
    if (added != NULL) *added = false;
    if (sol_type_list_contains(list, type)) return true;
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 4 : list->capacity * 2;
        SolType *grown = capacity < list->capacity
            || capacity > SIZE_MAX / sizeof(*list->items)
            || !sol_resource_charge_arena(capacity - list->capacity)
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

static bool sol_type_list_add_all(
    SolTypeChecker *checker, SolTypeList *list, const SolType *types, size_t count
) {
    for (size_t index = 0; index < count; ++index) {
        if (!sol_type_list_add(checker, list, types[index], NULL)) return false;
    }
    return true;
}

bool sol_type_error_set(
    const SolTypeTable *table,
    SolErrorSet set,
    const SolType **types,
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
static SolErrorSet sol_type_store_errors(
    SolTypeChecker *checker, const SolType *types, size_t count
) {
    SolTypeTable *table = checker->types;
    if (count == 0) return (SolErrorSet){table->error_type_count, 0};
    if (count > table->error_type_capacity - table->error_type_count) {
        size_t capacity = table->error_type_capacity == 0 ? 16 : table->error_type_capacity;
        while (capacity - table->error_type_count < count) {
            if (capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return (SolErrorSet){0, 0};
            }
            capacity *= 2;
        }
        SolType *grown = capacity > SIZE_MAX / sizeof(*table->error_types)
            || !sol_resource_charge_arena(capacity - table->error_type_capacity)
            ? NULL : realloc(table->error_types, capacity * sizeof(*table->error_types));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return (SolErrorSet){0, 0};
        }
        table->error_types = grown;
        table->error_type_capacity = capacity;
    }
    SolErrorSet set = {table->error_type_count, count};
    memcpy(table->error_types + set.offset, types, count * sizeof(*types));
    table->error_type_count += count;
    return set;
}

/* Writes the source spelling of a type, for diagnostics. */
static void sol_type_spell(
    const SolTypeChecker *checker, SolType type, char *buffer, size_t size, size_t depth
) {
    if (size == 0) return;
    buffer[0] = '\0';
    const char *fixed = NULL;
    switch (type.kind) {
        case SOL_TYPE_INT64: fixed = "Int64"; break;
        case SOL_TYPE_BOOL: fixed = "Bool"; break;
        case SOL_TYPE_TEXT: fixed = "Text"; break;
        case SOL_TYPE_UNIT: fixed = "()"; break;
        case SOL_TYPE_NEVER: fixed = "Never"; break;
        default: break;
    }
    if (fixed != NULL) {
        snprintf(buffer, size, "%s", fixed);
        return;
    }
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    SolDefId definition = type.kind == SOL_TYPE_NOMINAL ? type.definition
        : application != NULL && application->constructor == SOL_TYPE_CONSTRUCTOR_USER
            ? application->definition : SOL_AST_NONE;
    size_t length = 0;
    if (definition < checker->syntax->item_count) {
        SolSpan name = checker->syntax->items[definition].name;
        length = (size_t)snprintf(buffer, size, "%.*s",
            (int)(name.end - name.start), checker->source->text + name.start);
    } else if (type.kind == SOL_TYPE_PARAMETER
        && type.definition < checker->syntax->type_parameter_count) {
        SolSpan name = checker->syntax->type_parameters[type.definition].name;
        snprintf(buffer, size, "%.*s",
            (int)(name.end - name.start), checker->source->text + name.start);
        return;
    } else if (application == NULL) {
        snprintf(buffer, size, "%s", sol_type_name(type));
        return;
    }
    const SolType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || depth >= 8 || !sol_type_application_arguments(
            checker->types, type, &arguments, &count)) return;
    bool tuple = application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE;
    for (size_t index = 0; index < count && length < size; ++index) {
        length += (size_t)snprintf(buffer + length, size - length, "%s",
            index != 0 ? ", " : tuple ? "(" : "<");
        if (length >= size) break;
        sol_type_spell(checker, arguments[index], buffer + length, size - length, depth + 1);
        length += strlen(buffer + length);
    }
    if (length < size) snprintf(buffer + length, size - length, "%s", tuple ? ")" : ">");
}

static void sol_type_error_named(
    SolTypeChecker *checker,
    const char *code,
    SolSpan span,
    const char *before,
    SolType type,
    const char *after
) {
    char spelling[96];
    char message[320];
    sol_type_spell(checker, type, spelling, sizeof(spelling), 0);
    snprintf(message, sizeof(message), "%s%s%s", before, spelling, after);
    sol_type_error(checker, code, span, message);
}

/* An error is a concrete data value that can be copied: no function, no
   capability and no type that is still a parameter. */
static bool sol_type_valid_error_type(SolTypeChecker *checker, SolType type) {
    if (type.kind != SOL_TYPE_INT64 && type.kind != SOL_TYPE_BOOL
        && type.kind != SOL_TYPE_TEXT && type.kind != SOL_TYPE_UNIT
        && type.kind != SOL_TYPE_NOMINAL && type.kind != SOL_TYPE_APPLICATION) return false;
    SolType expanded[256] = {0};
    return !sol_type_representation_has_capability(
        checker, type, 0, expanded, true, false);
}

/* The error types a row of effects declares, added to `list`. */
static void sol_type_declared_errors(
    SolTypeChecker *checker, SolEffectId effect_id, SolTypeList *list
) {
    size_t traversed = 0;
    while (effect_id != SOL_AST_NONE) {
        if (effect_id >= checker->syntax->effect_count
            || traversed++ >= checker->syntax->effect_count) {
            sol_type_malformed(checker);
            return;
        }
        const SolEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->is_fails) {
            SolType type = sol_type_from_id(checker, effect->error_type);
            if (type.kind == SOL_TYPE_ERROR) {
                /* Reported where the type was resolved. */
            } else if (!sol_type_valid_error_type(checker, type)) {
                sol_type_error(checker, "SOL-FAIL-009", effect->argument,
                    "an error type must be a concrete data type that can be copied: "
                    "it cannot hold a function, a capability or a type parameter");
            } else {
                sol_type_list_add(checker, list, type, NULL);
            }
        }
        effect_id = effect->next;
    }
}

/* Whether the errors of a function are known: it declares its effects, or
   its body has been checked. */
static bool sol_type_function_errors_known(const SolTypeChecker *checker, SolDefId function) {
    return function < checker->syntax->item_count
        && checker->function_error_states[function] == SOL_FUNCTION_ERRORS_KNOWN;
}

/* What can fail when the current code lets an error propagate. */
static SolFailureOwner sol_type_failure_owner(const SolTypeChecker *checker) {
    SolFailureOwner owner = {
        .kind = SOL_FAILURE_OWNER_FUNCTION,
        .index = checker->current_definition,
    };
    if (checker->pure_context != NULL) {
        owner.kind = SOL_FAILURE_OWNER_PURE;
    } else if (checker->current_member != SOL_AST_NONE) {
        owner.kind = SOL_FAILURE_OWNER_MEMBER;
        owner.index = checker->current_member;
    } else if (checker->current_trait_method != SOL_AST_NONE) {
        owner.kind = SOL_FAILURE_OWNER_TRAIT_METHOD;
        owner.index = checker->current_trait_method;
    } else if (checker->current_definition < checker->syntax->item_count
        && checker->syntax->items[checker->current_definition].kind == SOL_ITEM_TEST) {
        owner.kind = SOL_FAILURE_OWNER_TEST;
    }
    return owner;
}

/* Whether the owner's errors are inferred from its body rather than declared. */
static bool sol_type_failure_owner_inferred(
    const SolTypeChecker *checker, SolFailureOwner owner
) {
    return owner.kind == SOL_FAILURE_OWNER_FUNCTION
        && owner.index < checker->syntax->item_count
        && !checker->syntax->items[owner.index].has_effect_clause;
}

/* The declared error types of a declared owner. */
static bool sol_type_failure_owner_declares(
    const SolTypeChecker *checker, SolFailureOwner owner, SolType type
) {
    const SolTypeList *list = NULL;
    SolErrorSet set = {0, 0};
    if (owner.kind == SOL_FAILURE_OWNER_FUNCTION
        && owner.index < checker->syntax->item_count) {
        list = &checker->function_error_lists[owner.index];
    } else if (owner.kind == SOL_FAILURE_OWNER_MEMBER
        && owner.index < checker->types->member_error_count) {
        set = checker->types->member_errors[owner.index];
    } else if (owner.kind == SOL_FAILURE_OWNER_TRAIT_METHOD
        && owner.index < checker->types->trait_method_error_count) {
        set = checker->types->trait_method_errors[owner.index];
    }
    if (list != NULL) return sol_type_list_contains(list, type);
    for (size_t index = 0; index < set.count; ++index) {
        if (sol_type_exact_equal(checker->types->error_types[set.offset + index], type)) {
            return true;
        }
    }
    return false;
}

static bool sol_type_failure_add_edge(
    SolTypeChecker *checker, SolDefId from, SolDefId to
) {
    for (size_t index = 0; index < checker->failure_edge_count; ++index) {
        if (checker->failure_edges[index].from == from
            && checker->failure_edges[index].to == to) return true;
    }
    if (checker->failure_edge_count == checker->failure_edge_capacity) {
        size_t capacity = checker->failure_edge_capacity == 0
            ? 8 : checker->failure_edge_capacity * 2;
        SolFailureEdge *grown = capacity < checker->failure_edge_capacity
            || capacity > SIZE_MAX / sizeof(*checker->failure_edges)
            || !sol_resource_charge_arena(capacity - checker->failure_edge_capacity)
            ? NULL : realloc(checker->failure_edges, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        checker->failure_edges = grown;
        checker->failure_edge_capacity = capacity;
    }
    checker->failure_edges[checker->failure_edge_count++] = (SolFailureEdge){from, to};
    return true;
}

/* The errors of a function used as a callee or passed as a value: added to
   `known`, or, while they are still being inferred, the function to `pending`. */
static void sol_type_function_failure(
    SolTypeChecker *checker, SolDefId function, SolTypeList *known, SolDefList *pending
) {
    if (function >= checker->syntax->item_count
        || checker->syntax->items[function].kind != SOL_ITEM_FUNCTION) return;
    if (sol_type_function_errors_known(checker, function)) {
        const SolTypeList *errors = &checker->function_error_lists[function];
        sol_type_list_add_all(checker, known, errors->items, errors->count);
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
static void sol_type_value_failure(
    SolTypeChecker *checker, SolType type, SolTypeList *known, SolDefList *pending
) {
    if (type.kind == SOL_TYPE_FUNCTION) {
        sol_type_function_failure(checker, type.definition, known, pending);
    } else if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && type.definition < checker->types->function_type_count) {
        const SolEffectSet *effects
            = &checker->types->function_types[type.definition].effects;
        for (size_t index = 0; index < effects->count; ++index) {
            if (effects->atoms[index].argument_kind == SOL_EFFECT_ATOM_ERROR) {
                sol_type_list_add(checker, known, effects->atoms[index].error, NULL);
            }
        }
    } else if (type.kind == SOL_TYPE_CAPABILITY_OPERATION
        && type.definition < checker->types->member_error_count) {
        SolErrorSet set = checker->types->member_errors[type.definition];
        sol_type_list_add_all(checker, known,
            set.count == 0 ? NULL : checker->types->error_types + set.offset,
            set.count);
    }
}

/*
 * The errors a checked call can fail with: those of what it calls and, when
 * the callee is generic in an effect row, those of each function value passed
 * for a callback parameter whose row is that parameter.
 */
static void sol_type_call_failure(
    SolTypeChecker *checker, SolExprId call_id, bool tried,
    SolTypeList *known, SolDefList *pending
) {
    const SolExpr *call = &checker->syntax->expressions[call_id];
    SolExprId callee = call->as.call.callee;
    if (callee >= checker->syntax->expression_count) return;
    /* Constructing a refined type that names an error fails with it under
       `try`; without `try` a failed predicate is a defect, not a failure. */
    SolDefId constructed = checker->types->constructions[call_id].definition;
    if (constructed != SOL_AST_NONE) {
        if (tried && constructed < checker->types->representation_count
            && checker->types->representations[constructed].error.kind
                != SOL_TYPE_UNKNOWN) {
            sol_type_list_add(checker, known,
                checker->types->representations[constructed].error, NULL);
        }
        return;
    }
    SolType callee_type = checker->types->expressions[callee];
    const SolMethodResolution *method = &checker->types->method_resolutions[call_id];
    if (method->kind != SOL_METHOD_RESOLUTION_NONE) {
        if (method->requirement < checker->types->trait_method_error_count) {
            SolErrorSet set = checker->types->trait_method_errors[method->requirement];
            sol_type_list_add_all(checker, known,
                set.count == 0 ? NULL : checker->types->error_types + set.offset,
            set.count);
        }
        return;
    }
    if (callee_type.kind != SOL_TYPE_FUNCTION) {
        if (callee_type.kind == SOL_TYPE_FUNCTION_SIGNATURE
            || callee_type.kind == SOL_TYPE_CAPABILITY_OPERATION) {
            sol_type_value_failure(checker, callee_type, known, pending);
        }
        return;
    }
    SolDefId target = callee_type.definition;
    if (target >= checker->syntax->item_count
        || checker->syntax->items[target].kind != SOL_ITEM_FUNCTION) return;
    sol_type_function_failure(checker, target, known, pending);
    const SolSyntaxItem *item = &checker->syntax->items[target];
    if (item->first_effect_parameter == SOL_AST_NONE) return;
    /* Argument i supplies parameter i. */
    size_t traversed = 0;
    SolParameterId parameter_id = item->first_parameter;
    for (SolArgumentId argument_id = call->as.call.first_argument;
        argument_id != SOL_AST_NONE && argument_id < checker->syntax->argument_count
            && parameter_id != SOL_AST_NONE
            && parameter_id < checker->syntax->parameter_count
            && traversed++ < checker->syntax->argument_count;
        argument_id = checker->syntax->arguments[argument_id].next,
            parameter_id = checker->syntax->parameters[parameter_id].next) {
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        SolType declared = sol_type_from_id(
            checker, checker->syntax->parameters[parameter_id].type_id);
        if (declared.kind != SOL_TYPE_FUNCTION_SIGNATURE
            || declared.definition >= checker->types->function_type_count
            || checker->types->function_types[declared.definition].effect_parameter
                != item->first_effect_parameter
            || argument->value >= checker->syntax->expression_count) continue;
        sol_type_value_failure(checker,
            checker->types->expressions[argument->value], known, pending);
    }
}

/* Remembers a checked call so that the rules for `try` are applied to it
   once the errors of every function are known. */
static void sol_type_record_failure_site(
    SolTypeChecker *checker, SolExprId call_id, SolExprId try_id
) {
    if (checker->failure_site_count == checker->failure_site_capacity) {
        size_t capacity = checker->failure_site_capacity == 0
            ? 32 : checker->failure_site_capacity * 2;
        SolFailureSite *grown = capacity < checker->failure_site_capacity
            || capacity > SIZE_MAX / sizeof(*checker->failure_sites)
            || !sol_resource_charge_arena(capacity - checker->failure_site_capacity)
            ? NULL : realloc(checker->failure_sites, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return;
        }
        checker->failure_sites = grown;
        checker->failure_site_capacity = capacity;
    }
    checker->failure_sites[checker->failure_site_count++] = (SolFailureSite){
        .call = call_id,
        .try_expression = try_id,
        .owner = sol_type_failure_owner(checker),
        .pure_context = checker->pure_context,
    };
}

/* The current function misuses failure, so what it is inferred to fail with
   says nothing reliable to its callers. */
static void sol_type_failure_doubted(SolTypeChecker *checker) {
    SolFailureOwner owner = sol_type_failure_owner(checker);
    if (checker->function_error_doubts != NULL
        && sol_type_failure_owner_inferred(checker, owner)) {
        checker->function_error_doubts[owner.index] = 1;
    }
}

/* Whether the call names a function whose inferred errors are in doubt. */
static bool sol_type_call_doubted(const SolTypeChecker *checker, SolExprId call_id) {
    const SolExpr *call = &checker->syntax->expressions[call_id];
    if (call->kind != SOL_EXPR_CALL || checker->function_error_doubts == NULL
        || call->as.call.callee >= checker->syntax->expression_count) return false;
    SolType callee = checker->types->expressions[call->as.call.callee];
    return callee.kind == SOL_TYPE_FUNCTION
        && callee.definition < checker->syntax->item_count
        && checker->function_error_doubts[callee.definition] != 0;
}

/* An error leaves the current function: one that infers its errors gains
   it; a declared one is checked against it when every site is settled. */
static void sol_type_failure_propagates(
    SolTypeChecker *checker, const SolTypeList *known, const SolDefList *pending
) {
    SolFailureOwner owner = sol_type_failure_owner(checker);
    if (!sol_type_failure_owner_inferred(checker, owner)) return;
    SolTypeList *errors = &checker->function_error_lists[owner.index];
    sol_type_list_add_all(checker, errors, known->items, known->count);
    for (size_t index = 0; pending != NULL && index < pending->count; ++index) {
        sol_type_failure_add_edge(checker, owner.index, pending->items[index]);
    }
}

/* `fail <expression>`. */
static void sol_type_fail_statement(
    SolTypeChecker *checker, const SolStatement *statement
) {
    SolExprId error_id = statement->as.fail_statement.error;
    SolFailureOwner owner = sol_type_failure_owner(checker);
    /* With one declared error type that type is what the value is expected
       to be, so the type arguments of a generic error can be left out. */
    SolType expected = {.kind = SOL_TYPE_UNKNOWN};
    if (owner.kind == SOL_FAILURE_OWNER_FUNCTION
        && !sol_type_failure_owner_inferred(checker, owner)
        && checker->function_error_lists[owner.index].count == 1) {
        expected = checker->function_error_lists[owner.index].items[0];
    } else if (owner.kind == SOL_FAILURE_OWNER_MEMBER
        && checker->types->member_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->member_errors[owner.index].offset];
    } else if (owner.kind == SOL_FAILURE_OWNER_TRAIT_METHOD
        && checker->types->trait_method_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->trait_method_errors[owner.index].offset];
    }
    SolType error = sol_type_expression_expected(checker, error_id, expected);
    if (error.kind == SOL_TYPE_ERROR || error.kind == SOL_TYPE_UNKNOWN
        || error.kind == SOL_TYPE_NEVER) return;
    SolSpan span = checker->syntax->expressions[error_id].span;
    if (owner.kind == SOL_FAILURE_OWNER_PURE) {
        char message[160];
        snprintf(message, sizeof(message), "%s cannot fail", checker->pure_context);
        sol_type_error(checker, "SOL-FAIL-008", statement->span, message);
    } else if (!sol_type_valid_error_type(checker, error)) {
        sol_type_error(checker, "SOL-FAIL-009", span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
    } else if (owner.kind == SOL_FAILURE_OWNER_TEST) {
        /* A test whose expression fails is a failed test. */
    } else if (sol_type_failure_owner_inferred(checker, owner)) {
        sol_type_list_add(checker, &checker->function_error_lists[owner.index], error, NULL);
    } else if (!sol_type_failure_owner_declares(checker, owner, error)) {
        sol_type_error_named(checker, "SOL-FAIL-004", span,
            "the enclosing function does not declare this error: add fails<",
            error, "> to its effects");
    }
}

/* The element type of a `List<T>`; false for any other type. */
static bool sol_type_list_element(
    const SolTypeChecker *checker, SolType type, SolType *element
) {
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    const SolType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || application->constructor != SOL_TYPE_CONSTRUCTOR_USER
        || checker->list_definition == SOL_AST_NONE
        || application->definition != checker->list_definition
        || !sol_type_application_arguments(checker->types, type, &arguments, &count)
        || count != 1) return false;
    *element = arguments[0];
    return true;
}

/* The key and value types of a `Map<K, V>`; false for any other type. */
static bool sol_type_map_entry(
    const SolTypeChecker *checker, SolType type, SolType *key, SolType *value
) {
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    const SolType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || application->constructor != SOL_TYPE_CONSTRUCTOR_USER
        || checker->map_definition == SOL_AST_NONE
        || application->definition != checker->map_definition
        || !sol_type_application_arguments(checker->types, type, &arguments, &count)
        || count != 2) return false;
    *key = arguments[0];
    *value = arguments[1];
    return true;
}

/* `List<element>`, or `Map<key, value>` when `value` is given. */
static SolType sol_type_collection_of(
    SolTypeChecker *checker, SolType key, const SolType *value
) {
    size_t count = value == NULL ? 1 : 2;
    SolType *arguments = malloc(count * sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    arguments[0] = key;
    if (value != NULL) arguments[1] = *value;
    return sol_type_intern_application(checker, SOL_TYPE_CONSTRUCTOR_USER,
        value == NULL ? checker->list_definition : checker->map_definition,
        arguments, count);
}

/* Whether `+` joins two values of the type rather than adding them. */
static bool sol_type_joinable(const SolTypeChecker *checker, SolType type) {
    SolType element;
    return type.kind == SOL_TYPE_TEXT || sol_type_list_element(checker, type, &element);
}

/* Whether a type declaration is one whose values only the compiler builds. */
static bool sol_type_is_intrinsic(const SolTypeChecker *checker, SolDefId definition) {
    return definition < checker->syntax->item_count
        && checker->syntax->items[definition].intrinsic.start
            != checker->syntax->items[definition].intrinsic.end;
}

static SolType sol_type_block(SolTypeChecker *checker, const SolExpr *block) {
    SolType result = {.kind = SOL_TYPE_UNIT};
    bool terminated = false;
    SolStatementId statement_id = block->as.block.first_statement;
    size_t traversed = 0;
    while (statement_id != SOL_AST_NONE && traversed++ < checker->syntax->statement_count) {
        const SolStatement *statement = &checker->syntax->statements[statement_id];
        bool statement_reachable = !terminated;
        bool unreachable_loop_transfer = terminated && checker->loop_count != 0;
        SolTypeLoopFrame saved_loop = unreachable_loop_transfer
            ? checker->loops[checker->loop_count - 1] : (SolTypeLoopFrame){0};
        if (statement->kind == SOL_STATEMENT_LOOP
            || statement->kind == SOL_STATEMENT_WHILE) {
            bool pushed = checker->loop_overflow == 0 && checker->loop_count < 256;
            if (pushed) {
                checker->loops[checker->loop_count++] = (SolTypeLoopFrame){0};
            } else {
                ++checker->loop_overflow;
                sol_type_error(
                    checker,
                    "SOL-TYPE-007",
                    statement->span,
                    "nested loops exceed the limit of 256"
                );
            }
            SolType condition = {.kind = SOL_TYPE_BOOL};
            if (statement->kind == SOL_STATEMENT_WHILE) {
                condition = sol_type_expression(
                    checker, statement->as.loop_statement.condition
                );
                if (!sol_type_equal(condition, (SolType){.kind = SOL_TYPE_BOOL})) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-003",
                        checker->syntax->expressions[
                            statement->as.loop_statement.condition
                        ].span,
                        "while condition must have type Bool"
                    );
                }
            }
            SolTypeLoopFrame condition_transfers = pushed
                ? checker->loops[checker->loop_count - 1]
                : (SolTypeLoopFrame){0};
            SolLoopInvariantId invariant
                = statement->as.loop_statement.first_invariant;
            size_t invariant_count = 0;
            while (invariant != SOL_AST_NONE) {
                if (invariant >= checker->syntax->loop_invariant_count
                    || invariant_count++ >= checker->syntax->loop_invariant_count) {
                    sol_type_malformed(checker);
                    break;
                }
                const SolLoopInvariant *entry
                    = &checker->syntax->loop_invariants[invariant];
                const char *enclosing_context = checker->pure_context;
                checker->pure_context = "a loop invariant";
                SolType predicate = sol_type_expression(checker, entry->expression);
                checker->pure_context = enclosing_context;
                if (predicate.kind != SOL_TYPE_BOOL
                    && predicate.kind != SOL_TYPE_ERROR) {
                    sol_type_error(checker, "SOL-CONTRACT-001", entry->span,
                        "loop invariant must have type Bool");
                }
                invariant = entry->next;
            }
            if (statement->as.loop_statement.decreases != SOL_AST_NONE) {
                SolExprId decreases = statement->as.loop_statement.decreases;
                const char *enclosing_context = checker->pure_context;
                checker->pure_context = "a loop measure";
                SolType measure = sol_type_expression(checker, decreases);
                checker->pure_context = enclosing_context;
                if (measure.kind != SOL_TYPE_INT64 && measure.kind != SOL_TYPE_ERROR) {
                    sol_type_error(checker, "SOL-CONTRACT-001",
                        checker->syntax->expressions[decreases].span,
                        "loop decreases expression must have type Int64");
                }
            }
            if (pushed) {
                /* Proof-only control forms are diagnosed later and cannot create runtime edges. */
                checker->loops[checker->loop_count - 1] = (SolTypeLoopFrame){0};
            }
            SolType body = sol_type_expression(
                checker, statement->as.loop_statement.body
            );
            SolTypeLoopFrame body_transfers = pushed
                ? checker->loops[checker->loop_count - 1]
                : (SolTypeLoopFrame){0};
            if (pushed) --checker->loop_count;
            else --checker->loop_overflow;
            if (body.kind != SOL_TYPE_UNIT && body.kind != SOL_TYPE_NEVER
                && body.kind != SOL_TYPE_ERROR) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-002",
                    statement->span,
                    statement->kind == SOL_STATEMENT_WHILE
                        ? "a while body must have type Unit"
                        : "a loop body must have type Unit"
                );
            }
            if (statement_id < checker->types->loop_fact_count) {
                bool body_reachable = condition.kind != SOL_TYPE_NEVER;
                checker->types->loop_facts[statement_id] = (SolLoopFact){
                    .is_loop = true,
                    .reachable_backedge = statement_reachable
                        && (condition_transfers.saw_continue
                            || (body_reachable && (body.kind != SOL_TYPE_NEVER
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
                bool falls_through = (statement->kind == SOL_STATEMENT_WHILE
                        && condition.kind != SOL_TYPE_NEVER)
                    || condition_transfers.saw_break
                    || (condition.kind != SOL_TYPE_NEVER
                        && body_transfers.saw_break);
                result = falls_through
                    ? (SolType){.kind = SOL_TYPE_UNIT}
                    : (SolType){.kind = SOL_TYPE_NEVER};
                terminated = !falls_through;
            }
        } else if (statement->kind == SOL_STATEMENT_FOR) {
            /* A `for` loop always ends, and may run no iteration at all, so
               what follows it is reached whatever its body does. */
            SolType loop = sol_type_expression(checker, statement->as.expression);
            if (!terminated) {
                result = loop.kind == SOL_TYPE_NEVER
                    ? loop : (SolType){.kind = SOL_TYPE_UNIT};
                terminated = loop.kind == SOL_TYPE_NEVER;
            }
        } else if (statement->kind == SOL_STATEMENT_BREAK
            || statement->kind == SOL_STATEMENT_CONTINUE) {
            if (checker->loop_count == 0 && checker->loop_overflow == 0) {
                sol_type_malformed(checker);
            } else if (!terminated && checker->loop_overflow == 0) {
                SolTypeLoopFrame *loop = &checker->loops[checker->loop_count - 1];
                if (statement->kind == SOL_STATEMENT_BREAK) {
                    loop->saw_break = true;
                } else {
                    loop->saw_continue = true;
                }
            }
            if (!terminated) {
                result = (SolType){.kind = SOL_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == SOL_STATEMENT_PANIC) {
            SolExprId message_id = statement->as.panic_statement.message;
            SolType message = sol_type_expression(checker, message_id);
            if (message.kind != SOL_TYPE_TEXT && message.kind != SOL_TYPE_ERROR) {
                sol_type_error(checker, "SOL-TYPE-002",
                    checker->syntax->expressions[message_id].span,
                    "panic message must have type Text");
            }
            if (!terminated) {
                result = (SolType){.kind = SOL_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == SOL_STATEMENT_FAIL) {
            sol_type_fail_statement(checker, statement);
            if (!terminated) {
                result = (SolType){.kind = SOL_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == SOL_STATEMENT_UNREACHABLE) {
            if (!terminated) {
                result = (SolType){.kind = SOL_TYPE_NEVER};
                terminated = true;
            }
        } else if (statement->kind == SOL_STATEMENT_REQUIRE) {
            SolExprId condition_id = statement->as.require_statement.condition;
            SolExprId fallback_id = statement->as.require_statement.fallback_block;
            SolType condition = sol_type_expression(checker, condition_id);
            SolType fallback = sol_type_expression(checker, fallback_id);
            if (condition.kind != SOL_TYPE_BOOL && condition.kind != SOL_TYPE_ERROR) {
                sol_type_error(checker, "SOL-TYPE-003",
                    checker->syntax->expressions[condition_id].span,
                    "require condition must have type Bool");
            }
            if (fallback.kind != SOL_TYPE_NEVER && fallback.kind != SOL_TYPE_ERROR) {
                sol_type_error(checker, "SOL-TYPE-002",
                    checker->syntax->expressions[fallback_id].span,
                    "require fallback must have type Never");
            }
            if (!terminated) result = (SolType){.kind = SOL_TYPE_UNIT};
        } else if (statement->kind == SOL_STATEMENT_LET
            || statement->kind == SOL_STATEMENT_VAR) {
            SolExprId initializer = statement->as.let_statement.value;
            SolType declared = statement->as.let_statement.type_id == SOL_AST_NONE
                ? (SolType){.kind = SOL_TYPE_UNKNOWN}
                : sol_type_from_id(checker, statement->as.let_statement.type_id);
            SolType value = sol_type_expression_expected(checker, initializer, declared);
            if (declared.kind != SOL_TYPE_UNKNOWN
                && value.kind != SOL_TYPE_NEVER) {
                /* `let name: Type = value`: the binding has the declared type. */
                if (declared.kind != SOL_TYPE_ERROR
                    && !sol_type_assignable(checker, declared, value, initializer)) {
                    sol_type_error(checker, "SOL-TYPE-002", statement->span,
                        "initializer does not have the binding's declared type");
                }
                value = declared;
            }
            SolLocalId local = sol_type_find_local(
                checker,
                SOL_LOCAL_BINDING,
                statement_id
            );
            /* A generic function has no one type to be a value of. */
            if (value.kind == SOL_TYPE_FUNCTION
                && value.definition < checker->syntax->item_count
                && (sol_type_parameter_count(checker, value.definition) != 0
                    || checker->syntax->items[value.definition].first_effect_parameter
                        != SOL_AST_NONE)) {
                sol_type_error(checker, "SOL-TYPE-020",
                    checker->syntax->expressions[initializer].span,
                    "a generic function is not a value: call it, or wrap the call in "
                    "a function with concrete types");
                value = (SolType){.kind = SOL_TYPE_ERROR};
            }
            /* A `var` initialized with a named function holds any function of
               that signature, so that another one can be assigned to it. */
            if (local != SOL_AST_NONE && (statement->kind == SOL_STATEMENT_VAR
                    || sol_type_local_needs_callback_signature(checker, local)))
                value = sol_type_closed_function_signature(checker, value);
            if (local != SOL_AST_NONE) {
                checker->types->locals[local] = value;
                checker->types->local_capability_origins[local]
                    = checker->types->expression_capability_origins[initializer];
                checker->types->local_operation_origins[local]
                    = checker->types->expression_operation_origins[initializer];
            }
            if (!terminated) {
                result = value.kind == SOL_TYPE_NEVER
                    ? value
                    : (SolType){.kind = SOL_TYPE_UNIT};
                terminated = value.kind == SOL_TYPE_NEVER;
            }
        } else if (statement->kind == SOL_STATEMENT_ASSIGNMENT) {
            SolExprId target_id = statement->as.assignment.target;
            SolExprId value_id = statement->as.assignment.value;
            SolResolution resolution = {.kind = SOL_RESOLUTION_ERROR};
            bool projected = false;
            SolType target_type = sol_type_expression(checker, target_id);
            bool has_root = sol_type_assignment_root(checker, target_id,
                &resolution, &projected);
            const SolHirLocal *root = has_root
                ? &checker->hir->locals[resolution.target] : NULL;
            bool mutable_binding = root != NULL
                && root->kind == SOL_LOCAL_BINDING && root->mutable
                && root->access == SOL_ACCESS_OWNED;
            bool exclusive_parameter = root != NULL
                && root->kind == SOL_LOCAL_PARAMETER
                && root->access == SOL_ACCESS_EXCLUSIVE;
            bool valid_target = root != NULL
                && root->owner == checker->current_definition
                && (mutable_binding || exclusive_parameter);
            if (!valid_target) {
                sol_type_error(checker, "SOL-TYPE-025", statement->span,
                    "assignment target must be a mutable local or inout parameter place");
            }
            bool compound = statement->as.assignment.operator_kind != SOL_TOKEN_EQUAL;
            /* `p op= e` is `p = p op e`: arithmetic on Int64, and for `+=`
               whatever else `+` joins. */
            bool joined = statement->as.assignment.operator_kind == SOL_TOKEN_PLUS_EQUAL
                && sol_type_joinable(checker, target_type);
            SolType expected = compound && !joined
                ? (SolType){.kind = SOL_TYPE_INT64} : target_type;
            SolType value = sol_type_expression_expected(checker, value_id, expected);
            bool assignable = valid_target
                && (!compound || joined || target_type.kind == SOL_TYPE_INT64)
                && (!compound || joined || value.kind == SOL_TYPE_INT64
                    || value.kind == SOL_TYPE_NEVER
                    || value.kind == SOL_TYPE_ERROR)
                && sol_type_assignable(checker, expected, value, value_id);
            if (valid_target && !assignable) {
                sol_type_error(checker, "SOL-TYPE-002", statement->span,
                    "assignment value is not assignable to the mutable local's fixed type");
            }
            if (assignable && !projected
                && value.kind != SOL_TYPE_NEVER
                && (sol_type_projected_assignment_has_authority(checker, target_type)
                    || sol_type_projected_assignment_has_authority(checker, value))
                && checker->types->expression_capability_origins[target_id]
                    == SOL_PROVENANCE_NONE
                && checker->types->expression_operation_origins[target_id]
                    == SOL_PROVENANCE_NONE
                && checker->types->expression_capability_origins[value_id]
                    == SOL_PROVENANCE_NONE
                && checker->types->expression_operation_origins[value_id]
                    == SOL_PROVENANCE_NONE) {
                sol_type_error(checker, "SOL-AUTHORITY-001", statement->span,
                    "whole assignment cannot replace untracked nested authority");
            } else if (assignable && projected && value.kind != SOL_TYPE_NEVER
                && (sol_type_projected_assignment_has_authority(checker, target_type)
                    || sol_type_projected_assignment_has_authority(checker, value)
                    || checker->types->expression_capability_origins[target_id]
                        != SOL_PROVENANCE_NONE
                    || checker->types->expression_capability_origins[value_id]
                        != SOL_PROVENANCE_NONE)) {
                sol_type_error(checker, "SOL-AUTHORITY-001", statement->span,
                    "projected assignment of authority-bearing values is unsupported");
            } else if (assignable && !projected && value.kind != SOL_TYPE_NEVER
                && (checker->types->expression_capability_origins[value_id]
                        != checker->types->local_capability_origins[resolution.target]
                    || checker->types->expression_operation_origins[value_id]
                        != checker->types->local_operation_origins[resolution.target])) {
                sol_type_error(checker, "SOL-AUTHORITY-001", statement->span,
                    "assignment changes the mutable local's authority provenance");
            }
            if (!terminated) {
                result = value.kind == SOL_TYPE_NEVER
                    ? value : (SolType){.kind = SOL_TYPE_UNIT};
                terminated = value.kind == SOL_TYPE_NEVER;
            }
        } else {
            SolType value = statement->kind == SOL_STATEMENT_RETURN
                ? sol_type_expression_expected(
                    checker, statement->as.expression, checker->expected_return
                )
                : (statement->kind == SOL_STATEMENT_EXPRESSION
                        && statement->next == SOL_AST_NONE && !terminated
                        && checker->contextual_expected.kind != SOL_TYPE_UNKNOWN)
                    ? sol_type_expression_expected(checker, statement->as.expression,
                        checker->contextual_expected)
                    : sol_type_expression(checker, statement->as.expression);
            if (statement->kind == SOL_STATEMENT_RETURN) {
                SolParameterId expected_authority = SOL_AST_NONE;
                if (checker->current_member != SOL_AST_NONE) {
                    const SolCapabilityMember *member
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
                if (expected_authority != SOL_AST_NONE
                    && !sol_type_provenance_is_singleton(
                        checker->types,
                        checker->types->expression_capability_origins[
                            statement->as.expression
                        ],
                        expected_authority
                    )) {
                    sol_type_error(
                        checker,
                        "SOL-AUTHORITY-001",
                        statement->span,
                        "returned capability does not derive from the declared authority source"
                    );
                }
                if (!sol_type_assignable(
                    checker,
                    checker->expected_return,
                    value,
                    statement->as.expression
                )) {
                    char message[160];
                    snprintf(
                        message,
                        sizeof(message),
                        "return type mismatch: expected %s, found %s",
                        sol_type_name(checker->expected_return),
                        sol_type_name(value)
                    );
                    sol_type_error(checker, "SOL-TYPE-004", statement->span, message);
                }
                if (!terminated) {
                    result = (SolType){.kind = SOL_TYPE_NEVER};
                    terminated = true;
                }
            } else if (!terminated) {
                result = value;
                terminated = value.kind == SOL_TYPE_NEVER;
            }
        }
        if (unreachable_loop_transfer && checker->loop_count != 0) {
            checker->loops[checker->loop_count - 1] = saved_loop;
        }
        statement_id = statement->next;
    }
    if (statement_id != SOL_AST_NONE) {
        sol_type_malformed(checker);
    }
    return result;
}

typedef struct {
    size_t last;
    bool reported;
} SolArgumentOrder;

/* Named arguments are written in declaration order, so the written order is
   the evaluation order. Reported once per call, at the first argument that
   names a parameter declared before an earlier argument's. */
static void sol_type_argument_order(
    SolTypeChecker *checker,
    SolArgumentOrder *order,
    const SolArgument *argument,
    size_t matched
) {
    if (matched == SIZE_MAX) return;
    if (order->last != SIZE_MAX && matched < order->last) {
        if (!order->reported) {
            sol_type_error(checker, "SOL-TYPE-030", argument->name,
                "named arguments must be written in declaration order");
        }
        order->reported = true;
        return;
    }
    order->last = matched;
}

static SolResolution sol_type_callee_resolution(
    SolTypeChecker *checker,
    SolExprId callee_id
) {
    const SolExpr *callee = &checker->syntax->expressions[callee_id];
    while (callee->kind == SOL_EXPR_TYPE_APPLICATION) {
        callee_id = callee->as.type_application.base;
        callee = &checker->syntax->expressions[callee_id];
    }
    if (callee->kind == SOL_EXPR_PATH) {
        return sol_type_path_resolution(checker->hir, checker->types, callee_id);
    }
    return (SolResolution){.kind = SOL_RESOLUTION_NOT_APPLICABLE};
}

static bool sol_type_record_call_instantiation(
    SolTypeChecker *checker,
    SolExprId expression,
    SolDefId function,
    const SolType *arguments,
    size_t count
) {
    SolTypeTable *table = checker->types;
    if (count == 0 || arguments == NULL
        || count > SIZE_MAX - table->call_instantiation_argument_count) {
        sol_type_malformed(checker);
        return false;
    }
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
        if (!sol_resource_charge_arena(
            capacity - table->call_instantiation_argument_capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        SolType *grown = realloc(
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
    table->call_instantiations[expression] = (SolCallInstantiation){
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

static bool sol_type_marked(SolSpan marker) {
    return marker.end > marker.start;
}

/* An argument is written `inout` exactly when its parameter is inout. The
   parameter is named, or for a function value numbered from 1 by position. */
static void sol_type_argument_marker(
    SolTypeChecker *checker,
    const SolArgument *argument,
    SolAccessMode access,
    SolSpan name,
    size_t position
) {
    bool marked = sol_type_marked(argument->inout_marker);
    if (marked == (access == SOL_ACCESS_EXCLUSIVE)) return;
    char parameter[160];
    if (name.end > name.start) {
        snprintf(parameter, sizeof(parameter), "parameter '%.*s'",
            (int)(name.end - name.start), checker->source->text + name.start);
    } else {
        snprintf(parameter, sizeof(parameter), "parameter %zu", position + 1);
    }
    if (marked) {
        sol_diagnostics_add(checker->diagnostics, "SOL-TYPE-039", SOL_SEVERITY_ERROR,
            argument->inout_marker,
            "%s is not inout, so its argument is not written 'inout'", parameter);
    } else {
        sol_diagnostics_add(checker->diagnostics, "SOL-TYPE-039", SOL_SEVERITY_ERROR,
            checker->syntax->expressions[argument->value].span,
            "the argument to inout %s must be written 'inout'", parameter);
    }
}

/* A constructor has no inout parameters. */
static void sol_type_unmarked_arguments(SolTypeChecker *checker, SolArgumentId argument) {
    size_t traversed = 0;
    while (argument != SOL_AST_NONE && argument < checker->syntax->argument_count
        && traversed++ < checker->syntax->argument_count) {
        const SolArgument *actual = &checker->syntax->arguments[argument];
        if (sol_type_marked(actual->inout_marker)) {
            sol_type_error(checker, "SOL-TYPE-039", actual->inout_marker,
                "a constructor has no inout parameters, so no argument is written 'inout'");
        }
        argument = actual->next;
    }
}

static SolType sol_type_method_call(
    SolTypeChecker *checker,
    SolExprId call_id,
    const SolExpr *call,
    SolTraitMethodId method_id
) {
    SolExprId callee_id = call->as.call.callee;
    const SolExpr *callee = &checker->syntax->expressions[callee_id];
    if (callee->kind != SOL_EXPR_FIELD || method_id >= checker->syntax->trait_method_count) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType receiver = sol_type_expression(checker, callee->as.field.base);
    SolDefId trait = SOL_AST_NONE;
    SolDefId implementation = SOL_AST_NONE;
    SolTraitMethodId selected = sol_type_resolve_method(
        checker, receiver, callee->as.field.name, &trait, &implementation
    );
    if (selected != method_id) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolTraitMethodId requirement_id = sol_type_find_trait_method(
        checker, trait, callee->as.field.name
    );
    if (requirement_id == SOL_AST_NONE) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    const SolTraitMethod *signature = &checker->syntax->trait_methods[requirement_id];
    SolParameterId parameter = signature->first_parameter;
    if (parameter == SOL_AST_NONE) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType self_type = sol_type_replace_self(
        checker, sol_type_from_id(checker, checker->syntax->parameters[parameter].type_id), receiver
    );
    if (!sol_type_equal(self_type, receiver)) {
        sol_type_error(checker, "SOL-TYPE-021", callee->span,
            "method receiver does not match the implementation target");
    }
    bool receiver_inout = checker->syntax->parameters[parameter].access == SOL_ACCESS_EXCLUSIVE;
    if (receiver_inout != sol_type_marked(call->as.call.receiver_marker)) {
        int length = (int)(callee->as.field.name.end - callee->as.field.name.start);
        const char *text = checker->source->text + callee->as.field.name.start;
        if (receiver_inout) {
            sol_diagnostics_add(checker->diagnostics, "SOL-TYPE-039", SOL_SEVERITY_ERROR,
                call->span, "the receiver of '%.*s' is inout: write 'inout' before the call",
                length, text);
        } else {
            sol_diagnostics_add(checker->diagnostics, "SOL-TYPE-039", SOL_SEVERITY_ERROR,
                call->as.call.receiver_marker,
                "the receiver of '%.*s' is not inout, so the call is not written 'inout'",
                length, text);
        }
    }
    parameter = checker->syntax->parameters[parameter].next;
    size_t parameter_count = 0;
    SolParameterId parameter_id = parameter;
    while (parameter_id != SOL_AST_NONE) {
        if (parameter_id >= checker->syntax->parameter_count
            || parameter_count++ >= checker->syntax->parameter_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    SolParameterId *parameter_ids = parameter_count == 0
        ? NULL : malloc(parameter_count * sizeof(*parameter_ids));
    bool *used = parameter_count == 0 ? NULL : calloc(parameter_count, sizeof(*used));
    if (parameter_count != 0 && (parameter_ids == NULL || used == NULL)) {
        free(parameter_ids);
        free(used);
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    parameter_id = parameter;
    for (size_t index = 0; index < parameter_count; ++index) {
        parameter_ids[index] = parameter_id;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    SolArgumentId argument = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional_index = 0;
    bool seen_named = false;
    SolArgumentOrder order = {SIZE_MAX, false};
    while (argument != SOL_AST_NONE) {
        if (argument >= checker->syntax->argument_count
            || argument_count++ >= checker->syntax->argument_count) {
            free(parameter_ids);
            free(used);
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolArgument *actual = &checker->syntax->arguments[argument];
        size_t matched = SIZE_MAX;
        if (actual->is_named) {
            seen_named = true;
            for (size_t index = 0; index < parameter_count; ++index) {
                if (sol_type_name_equal(
                    checker->source,
                    checker->syntax->parameters[parameter_ids[index]].name,
                    actual->name
                )) {
                    matched = index;
                    break;
                }
            }
            if (matched == SIZE_MAX) {
                sol_type_error(checker, "SOL-TYPE-012", actual->name,
                    "named argument does not match a parameter");
            }
            sol_type_argument_order(checker, &order, actual, matched);
        } else if (seen_named) {
            sol_type_error(checker, "SOL-TYPE-012",
                checker->syntax->expressions[actual->value].span,
                "positional arguments cannot follow named arguments");
        } else if (positional_index < parameter_count) {
            matched = positional_index++;
        }
        SolType expected = {.kind = SOL_TYPE_UNKNOWN};
        if (matched != SIZE_MAX) {
            expected = sol_type_replace_self(
                checker,
                sol_type_from_id(checker,
                    checker->syntax->parameters[parameter_ids[matched]].type_id),
                receiver
            );
        }
        SolType actual_type = sol_type_expression_expected(
            checker, actual->value, expected
        );
        if (matched != SIZE_MAX) {
            if (used[matched]) {
                sol_type_error(checker, "SOL-TYPE-012",
                    actual->is_named ? actual->name
                        : checker->syntax->expressions[actual->value].span,
                    "parameter is supplied more than once");
            } else {
                used[matched] = true;
                const SolParameter *formal
                    = &checker->syntax->parameters[parameter_ids[matched]];
                sol_type_argument_marker(checker, actual, formal->access, formal->name, matched);
                if (!sol_type_assignable(checker, expected, actual_type, actual->value)) {
                    sol_type_error(checker, "SOL-TYPE-005",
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
        sol_type_error(checker, "SOL-TYPE-006", call->span,
            "method call has the wrong number of arguments");
    }
    free(parameter_ids);
    free(used);
    checker->types->method_resolutions[call_id] = (SolMethodResolution){
        .kind = implementation == SOL_AST_NONE
            ? SOL_METHOD_RESOLUTION_REQUIREMENT
            : SOL_METHOD_RESOLUTION_IMPLEMENTATION,
        .call = call_id,
        .trait = trait,
        .requirement = requirement_id,
        .implementation = implementation,
        .method = method_id,
    };
    return sol_type_replace_self(checker,
        sol_type_from_id(checker, signature->return_type_id), receiver);
}

static SolType sol_type_declared_constructor_call(
    SolTypeChecker *checker,
    SolExprId call_id,
    const SolExpr *call,
    SolType result,
    SolDefId definition
) {
    const SolTypeRepresentation *metadata = sol_type_representation(
        checker->types, definition
    );
    if (metadata == NULL) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolArgumentId argument = call->as.call.first_argument;
    size_t count = 0;
    SolType actual = {.kind = SOL_TYPE_ERROR};
    SolExprId value = SOL_AST_NONE;
    bool positional = true;
    while (argument != SOL_AST_NONE) {
        if (argument >= checker->syntax->argument_count
            || count++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolArgument *entry = &checker->syntax->arguments[argument];
        value = entry->value;
        positional = positional && !entry->is_named;
        argument = entry->next;
    }
    if (count != 1 || !positional) {
        sol_type_error(
            checker,
            "SOL-TYPE-024",
            call->span,
            "type construction requires exactly one positional argument"
        );
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType representation = result.kind == SOL_TYPE_APPLICATION
        ? sol_type_member_template(checker, result, metadata->representation)
        : metadata->representation;
    actual = sol_type_expression_expected(checker, value, representation);
    if (!sol_type_assignable(checker, representation, actual, value)) {
        sol_type_error(
            checker,
            "SOL-TYPE-024",
            checker->syntax->expressions[value].span,
            "type constructor argument does not match its representation"
        );
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    checker->types->constructions[call_id] = (SolTypeConstruction){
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
static bool sol_type_overloaded(const SolTypeChecker *checker, SolDefId function) {
    const SolSyntaxTree *syntax = checker->syntax;
    if (function >= syntax->item_count || syntax->prelude_item_count > syntax->item_count
        || function < syntax->item_count - syntax->prelude_item_count
        || syntax->items[function].kind != SOL_ITEM_FUNCTION) return false;
    for (size_t other = syntax->item_count - syntax->prelude_item_count;
        other < syntax->item_count; ++other) {
        if (other != function && syntax->items[other].kind == SOL_ITEM_FUNCTION
            && sol_type_name_equal(checker->source, syntax->items[other].name,
                syntax->items[function].name)) return true;
    }
    return false;
}

/* Whether a value of type `actual` can be the first argument of `function`:
   the two types are the same primitive or instances of the same type. */
static bool sol_type_overload_accepts(
    SolTypeChecker *checker, SolDefId function, SolType actual
) {
    SolParameterId parameter = checker->syntax->items[function].first_parameter;
    if (parameter >= checker->syntax->parameter_count) return false;
    SolType declared = sol_type_from_id(
        checker, checker->syntax->parameters[parameter].type_id);
    SolDefId declared_definition = sol_type_nominal_definition(checker, declared);
    if (declared_definition != SOL_AST_NONE) {
        return sol_type_nominal_definition(checker, actual) == declared_definition;
    }
    return declared.kind == actual.kind && sol_type_equal(declared, actual);
}

/*
 * The function a call of an overloaded prelude name means: the one whose
 * first parameter takes the call's first argument. SOL_AST_NONE, with a
 * diagnostic, when there is none.
 */
static SolDefId sol_type_select_overload(
    SolTypeChecker *checker, const SolExpr *call, SolDefId named
) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolSpan callee_span = syntax->expressions[call->as.call.callee].span;
    if (call->as.call.first_argument >= syntax->argument_count) {
        sol_type_error(checker, "SOL-TYPE-006", call->span,
            "function call has the wrong number of arguments");
        return SOL_AST_NONE;
    }
    SolType actual = sol_type_expression(
        checker, syntax->arguments[call->as.call.first_argument].value);
    if (actual.kind == SOL_TYPE_ERROR || actual.kind == SOL_TYPE_UNKNOWN) {
        return SOL_AST_NONE;
    }
    for (size_t other = syntax->item_count - syntax->prelude_item_count;
        other < syntax->item_count; ++other) {
        if (syntax->items[other].kind == SOL_ITEM_FUNCTION
            && sol_type_name_equal(checker->source, syntax->items[other].name,
                syntax->items[named].name)
            && sol_type_overload_accepts(checker, other, actual)) return other;
    }
    sol_type_error_named(checker, "SOL-TYPE-034", callee_span,
        "no function of this name takes a first argument of type ", actual, "");
    return SOL_AST_NONE;
}

static SolType sol_type_call(
    SolTypeChecker *checker,
    SolExprId call_id,
    const SolExpr *call
) {
    SolExprId callee_path = call->as.call.callee;
    while (callee_path < checker->syntax->expression_count
        && checker->syntax->expressions[callee_path].kind == SOL_EXPR_TYPE_APPLICATION) {
        callee_path = checker->syntax->expressions[callee_path].as.type_application.base;
    }
    SolExprId enclosing_callee = checker->callee_path;
    checker->callee_path = callee_path;
    SolType callee_type = sol_type_expression(checker, call->as.call.callee);
    checker->callee_path = enclosing_callee;
    if (callee_path < checker->hir->resolution_count
        && checker->syntax->expressions[callee_path].kind == SOL_EXPR_PATH
        && checker->hir->resolutions[callee_path].kind == SOL_RESOLUTION_DEFINITION
        && sol_type_overloaded(checker, checker->hir->resolutions[callee_path].target)) {
        SolDefId selected = sol_type_select_overload(
            checker, call, checker->hir->resolutions[callee_path].target);
        if (selected == SOL_AST_NONE) {
            sol_type_arguments(checker, call->as.call.first_argument);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        checker->types->overloads[callee_path] = selected;
        callee_type = (SolType){.kind = SOL_TYPE_FUNCTION, .definition = selected};
        checker->types->expressions[callee_path] = callee_type;
        if (callee_path != call->as.call.callee) {
            /* Explicit type arguments are those of the chosen function. */
            checker->states[call->as.call.callee] = 0;
            callee_type = sol_type_expression(checker, call->as.call.callee);
        }
    }
    if (callee_type.kind == SOL_TYPE_TRAIT_METHOD) {
        return sol_type_method_call(checker, call_id, call, callee_type.definition);
    }
    if (sol_type_marked(call->as.call.receiver_marker)
        && callee_type.kind != SOL_TYPE_ERROR && callee_type.kind != SOL_TYPE_UNKNOWN) {
        sol_type_error(checker, "SOL-TYPE-039", call->as.call.receiver_marker,
            "only a trait method call has a receiver to write 'inout'");
    }
    SolResolution resolution = sol_type_callee_resolution(checker, call->as.call.callee);
    SolDefId declared_type = sol_type_nominal_definition(checker, callee_type);
    if (resolution.kind == SOL_RESOLUTION_DEFINITION
        && resolution.target == declared_type
        && declared_type < checker->syntax->item_count
        && checker->syntax->items[declared_type].kind == SOL_ITEM_TYPE) {
        bool generic = sol_type_parameter_count(checker, declared_type) != 0;
        bool explicit_arguments = checker->syntax->expressions[
            call->as.call.callee
        ].kind == SOL_EXPR_TYPE_APPLICATION;
        if (generic && !explicit_arguments) {
            sol_type_arguments(checker, call->as.call.first_argument);
            sol_type_error(
                checker,
                "SOL-TYPE-024",
                checker->syntax->expressions[call->as.call.callee].span,
                "generic type construction requires explicit type arguments"
            );
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        sol_type_unmarked_arguments(checker, call->as.call.first_argument);
        return sol_type_declared_constructor_call(
            checker, call_id, call, callee_type, declared_type
        );
    }
    SolDefId target = SOL_AST_NONE;
    SolCapabilityMemberId operation = SOL_AST_NONE;
    bool invalid_operation_origin = false;
    if (resolution.kind == SOL_RESOLUTION_DEFINITION
        && resolution.target < checker->syntax->item_count
        && checker->syntax->items[resolution.target].kind == SOL_ITEM_FUNCTION) {
        target = resolution.target;
    } else if (callee_type.kind == SOL_TYPE_FUNCTION
        && callee_type.definition < checker->syntax->item_count) {
        target = callee_type.definition;
    } else if (callee_type.kind == SOL_TYPE_CAPABILITY_OPERATION
        && callee_type.definition < checker->syntax->capability_member_count) {
        operation = callee_type.definition;
    }
    if (callee_type.kind == SOL_TYPE_VARIANT) {
        sol_type_unmarked_arguments(checker, call->as.call.first_argument);
        return sol_type_variant_call(checker, callee_type, call);
    }
    if (callee_type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (callee_type.definition >= checker->types->function_type_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolFunctionType *function
            = &checker->types->function_types[callee_type.definition];
        SolArgumentId argument_id = call->as.call.first_argument;
        size_t argument_count = 0;
        while (argument_id != SOL_AST_NONE) {
            if (argument_id >= checker->syntax->argument_count
                || argument_count >= checker->syntax->argument_count) {
                sol_type_malformed(checker);
                return (SolType){.kind = SOL_TYPE_ERROR};
            }
            const SolArgument *argument = &checker->syntax->arguments[argument_id];
            SolType actual = argument_count < function->parameter_count
                ? sol_type_expression_expected(
                    checker, argument->value, function->parameters[argument_count]
                )
                : sol_type_expression(checker, argument->value);
            if (argument->is_named) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-012",
                    argument->name,
                    "calls through function values require positional arguments"
                );
            }
            if (argument_count < function->parameter_count) {
                sol_type_argument_marker(checker, argument,
                    function->accesses[argument_count], (SolSpan){0}, argument_count);
            }
            if (argument_count < function->parameter_count
                && !sol_type_assignable(
                    checker,
                    function->parameters[argument_count],
                    actual,
                    argument->value
                )) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-005",
                    checker->syntax->expressions[argument->value].span,
                    "function argument type does not match parameter type"
                );
            }
            ++argument_count;
            argument_id = argument->next;
        }
        if (argument_count != function->parameter_count) {
            sol_type_error(
                checker,
                "SOL-TYPE-006",
                call->span,
                "function call has the wrong number of arguments"
            );
        }
        return function->result;
    }
    if (operation != SOL_AST_NONE) {
        const SolExpr *callee = &checker->syntax->expressions[call->as.call.callee];
        bool known_authority = checker->types->expression_operation_origins[
            call->as.call.callee
        ] != SOL_PROVENANCE_NONE;
        if (!known_authority) {
            sol_type_error(
                checker,
                "SOL-TYPE-015",
                callee->span,
                "capability operation receiver has no known parameter authority"
            );
            invalid_operation_origin = true;
        }
    }
    if (target == SOL_AST_NONE && operation == SOL_AST_NONE) {
        sol_type_arguments(checker, call->as.call.first_argument);
        if (callee_type.kind != SOL_TYPE_UNKNOWN
            && callee_type.kind != SOL_TYPE_ERROR) {
            sol_type_error(
                checker,
                "SOL-TYPE-010",
                checker->syntax->expressions[call->as.call.callee].span,
                "expression is not callable"
            );
        }
        return (SolType){.kind = SOL_TYPE_UNKNOWN};
    }

    SolParameterId first_parameter;
    SolType result;
    size_t generic_count = target == SOL_AST_NONE
        ? 0
        : sol_type_parameter_count(checker, target);
    SolType *generic_arguments = generic_count == 0
        ? NULL
        : calloc(generic_count, sizeof(*generic_arguments));
    if (generic_count != 0 && generic_arguments == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    bool explicit_arguments = checker->syntax->expressions[
        call->as.call.callee
    ].kind == SOL_EXPR_TYPE_APPLICATION;
    if (explicit_arguments && generic_count != 0) {
        SolTypeArgumentId type_argument = checker->syntax->expressions[
            call->as.call.callee
        ].as.type_application.first_argument;
        for (size_t index = 0; index < generic_count; ++index) {
            if (type_argument == SOL_AST_NONE) break;
            generic_arguments[index] = sol_type_from_id(
                checker,
                checker->syntax->type_arguments[type_argument].type
            );
            type_argument = checker->syntax->type_arguments[type_argument].next;
        }
    }
    if (operation != SOL_AST_NONE) {
        const SolCapabilityMember *member = &checker->syntax->capability_members[operation];
        first_parameter = member->first_parameter;
        result = sol_type_from_id(checker, member->return_type_id);
    } else {
        first_parameter = checker->syntax->items[target].first_parameter;
        result = checker->types->definitions[target];
    }
    size_t parameter_count = 0;
    SolParameterId parameter_id = first_parameter;
    while (parameter_id != SOL_AST_NONE) {
        if (parameter_count++ >= checker->syntax->parameter_count) {
            sol_type_malformed(checker);
            free(generic_arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    SolParameterId *parameter_ids = NULL;
    bool *used = NULL;
    SolType *actual_types = NULL;
    SolExprId *actual_expressions = NULL;
    if (parameter_count != 0) {
        if (parameter_count > SIZE_MAX / sizeof(*parameter_ids)) {
            checker->allocation_failed = true;
            free(generic_arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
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
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    parameter_id = first_parameter;
    for (size_t index = 0; index < parameter_count; ++index) {
        parameter_ids[index] = parameter_id;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }

    SolArgumentId argument_id = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional_index = 0;
    bool seen_named = false;
    SolArgumentOrder order = {SIZE_MAX, false};
    while (argument_id != SOL_AST_NONE) {
        if (argument_count++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            free(parameter_ids);
            free(used);
            free(actual_types);
            free(actual_expressions);
            free(generic_arguments);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        if (argument->is_named) {
            seen_named = true;
            for (size_t index = 0; index < parameter_count; ++index) {
                const SolParameter *parameter = &checker->syntax->parameters[parameter_ids[index]];
                if (sol_type_name_equal(checker->source, parameter->name, argument->name)) {
                    matched = index;
                    break;
                }
            }
            if (matched == SIZE_MAX) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-012",
                    argument->name,
                    "named argument does not match a parameter"
                );
            }
            sol_type_argument_order(checker, &order, argument, matched);
        } else if (seen_named) {
            sol_type_error(
                checker,
                "SOL-TYPE-012",
                checker->syntax->expressions[argument->value].span,
                "positional arguments cannot follow named arguments"
            );
        } else if (positional_index < parameter_count) {
            matched = positional_index++;
        }

        SolType contextual = {.kind = SOL_TYPE_UNKNOWN};
        if (matched != SIZE_MAX) {
            contextual = sol_type_from_id(
                checker, checker->syntax->parameters[parameter_ids[matched]].type_id
            );
            bool known_arguments = generic_count != 0;
            for (size_t index = 0; index < generic_count; ++index) {
                known_arguments = known_arguments
                    && generic_arguments[index].kind != SOL_TYPE_UNKNOWN
                    && generic_arguments[index].kind != SOL_TYPE_ERROR;
            }
            if (generic_count != 0 && (explicit_arguments || known_arguments)) {
                contextual = sol_type_substitute(checker, contextual, target,
                    generic_arguments, generic_count);
            }
        }
        SolType actual = sol_type_expression_expected(
            checker, argument->value, contextual
        );

        if (matched != SIZE_MAX) {
            if (used[matched]) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-012",
                    argument->is_named
                        ? argument->name
                        : checker->syntax->expressions[argument->value].span,
                    "parameter is supplied more than once"
                );
            }
            used[matched] = true;
            const SolParameter *parameter = &checker->syntax->parameters[parameter_ids[matched]];
            sol_type_argument_marker(checker, argument, parameter->access, parameter->name, matched);
            actual_types[matched] = actual;
            actual_expressions[matched] = argument->value;
            if (generic_count != 0 && !explicit_arguments) {
                bool conflict = false;
                sol_type_infer_argument(
                    checker,
                    sol_type_from_id(checker, parameter->type_id),
                    actual,
                    target,
                    generic_arguments,
                    generic_count,
                    &conflict
                );
                if (conflict) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-017",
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
        sol_type_error(
            checker,
            "SOL-TYPE-006",
            call->span,
            "function call has the wrong number of arguments"
        );
    }
    bool complete = true;
    for (size_t index = 0; index < generic_count; ++index) {
        if (generic_arguments[index].kind == SOL_TYPE_UNKNOWN
            || generic_arguments[index].kind == SOL_TYPE_ERROR
            || generic_arguments[index].kind == SOL_TYPE_NEVER) complete = false;
    }
    if (generic_count != 0 && !complete) {
        sol_type_error(
            checker,
            "SOL-TYPE-018",
            call->span,
            "generic call has an uninferred type argument"
        );
    }
    if (complete) {
        SolTypeParameterId bounded = target == SOL_AST_NONE
            ? SOL_AST_NONE : checker->syntax->items[target].first_type_parameter;
        for (size_t index = 0; index < generic_count; ++index) {
            if (bounded == SOL_AST_NONE) break;
            SolResolution bound = checker->hir->bound_resolutions[bounded];
            if (bound.kind == SOL_RESOLUTION_DEFINITION
                && !sol_type_has_implementation(
                    checker, bound.target, generic_arguments[index]
                )) {
                sol_type_error(checker, "SOL-TYPE-022", call->span,
                    "type argument does not satisfy its trait bound");
            }
            bounded = checker->syntax->type_parameters[bounded].next;
        }
        for (size_t index = 0; index < parameter_count; ++index) {
            if (!used[index]) continue;
            const SolParameter *parameter = &checker->syntax->parameters[parameter_ids[index]];
            SolType expected = sol_type_from_id(checker, parameter->type_id);
            if (generic_count != 0) {
                expected = sol_type_substitute(
                    checker,
                    expected,
                    target,
                    generic_arguments,
                    generic_count
                );
            }
            if (!sol_type_assignable(
                checker,
                expected,
                actual_types[index],
                actual_expressions[index]
            )) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-005",
                    checker->syntax->expressions[actual_expressions[index]].span,
                    "function argument type does not match parameter type"
                );
            }
        }
        if (generic_count != 0) {
            result = sol_type_substitute(
                checker,
                result,
                target,
                generic_arguments,
                generic_count
            );
            if (!explicit_arguments && !sol_type_arguments_are_data(
                    checker, generic_arguments, generic_count, call->span)) {
                result = (SolType){.kind = SOL_TYPE_ERROR};
            }
            sol_type_record_call_instantiation(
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
    return invalid_operation_origin ? (SolType){.kind = SOL_TYPE_ERROR} : result;
}

static SolFieldId sol_type_find_field(
    SolTypeChecker *checker,
    SolDefId definition,
    SolSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != SOL_ITEM_RECORD) {
        return SOL_AST_NONE;
    }
    SolFieldId field_id = checker->syntax->items[definition].first_field;
    size_t traversed = 0;
    while (field_id != SOL_AST_NONE) {
        if (traversed++ >= checker->syntax->field_count) {
            sol_type_malformed(checker);
            return SOL_AST_NONE;
        }
        const SolField *field = &checker->syntax->fields[field_id];
        if (sol_type_name_equal(checker->source, field->name, name)) {
            return field_id;
        }
        field_id = field->next;
    }
    return SOL_AST_NONE;
}

static SolVariantId sol_type_find_variant(
    SolTypeChecker *checker,
    SolDefId definition,
    SolSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != SOL_ITEM_ENUM) {
        return SOL_AST_NONE;
    }
    SolVariantId variant_id = checker->syntax->items[definition].first_variant;
    size_t traversed = 0;
    while (variant_id != SOL_AST_NONE) {
        if (traversed++ >= checker->syntax->variant_count) {
            sol_type_malformed(checker);
            return SOL_AST_NONE;
        }
        const SolVariant *variant = &checker->syntax->variants[variant_id];
        if (sol_type_name_equal(checker->source, variant->name, name)) return variant_id;
        variant_id = variant->next;
    }
    return SOL_AST_NONE;
}

static SolCapabilityMemberId sol_type_find_capability_member(
    SolTypeChecker *checker,
    SolDefId definition,
    SolSpan name
) {
    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != SOL_ITEM_CAPABILITY) {
        return SOL_AST_NONE;
    }
    SolCapabilityMemberId member_id = checker->syntax->items[definition].first_member;
    size_t traversed = 0;
    while (member_id != SOL_AST_NONE) {
        if (traversed++ >= checker->syntax->capability_member_count) {
            sol_type_malformed(checker);
            return SOL_AST_NONE;
        }
        const SolCapabilityMember *member = &checker->syntax->capability_members[member_id];
        if (member->owner_item != definition) {
            sol_type_malformed(checker);
            return SOL_AST_NONE;
        }
        if (sol_type_name_equal(checker->source, member->name, name)) return member_id;
        member_id = member->next;
    }
    return SOL_AST_NONE;
}

static bool sol_type_member_is_effect_family(
    SolTypeChecker *checker,
    SolCapabilityMemberId member_id,
    SolSpan effect_name
) {
    if (member_id >= checker->syntax->capability_member_count) {
        sol_type_malformed(checker);
        return false;
    }
    const SolCapabilityMember *member = &checker->syntax->capability_members[member_id];
    SolEffectId effect_id = member->first_effect;
    if (effect_id == SOL_AST_NONE || effect_id >= checker->syntax->effect_count) {
        return false;
    }
    const SolEffect *effect = &checker->syntax->effects[effect_id];
    return effect->owner_kind == SOL_EFFECT_OWNER_CAPABILITY_MEMBER
        && effect->owner == member_id
        && effect->next == SOL_AST_NONE
        && !effect->is_pure
        && effect->has_argument
        && sol_type_effect_span_equal(checker->source, effect->name, effect_name)
        && sol_type_span_equal(checker->source, effect->argument, "Self");
}

static SolCapabilityMemberId sol_type_find_effect_family(
    SolTypeChecker *checker,
    SolSpan effect_name,
    size_t *matches
) {
    SolCapabilityMemberId result = SOL_AST_NONE;
    *matches = 0;
    for (size_t member_id = 0;
        member_id < checker->syntax->capability_member_count;
        ++member_id) {
        const SolCapabilityMember *member
            = &checker->syntax->capability_members[member_id];
        if (member->owner_item >= checker->syntax->item_count) {
            sol_type_malformed(checker);
            break;
        }
        if (sol_type_member_is_effect_family(checker, member_id, effect_name)) {
            result = member_id;
            ++*matches;
        }
    }
    return result;
}

static bool sol_type_member_is_pure(
    SolTypeChecker *checker,
    SolCapabilityMemberId member_id
) {
    const SolCapabilityMember *member = &checker->syntax->capability_members[member_id];
    SolEffectId effect = member->first_effect;
    size_t traversed = 0;
    while (effect != SOL_AST_NONE) {
        if (effect >= checker->syntax->effect_count
            || traversed++ >= checker->syntax->effect_count) {
            sol_type_malformed(checker);
            return false;
        }
        const SolEffect *entry = &checker->syntax->effects[effect];
        if (entry->owner_kind != SOL_EFFECT_OWNER_CAPABILITY_MEMBER
            || entry->owner != member_id || !entry->is_pure || entry->has_argument) {
            return false;
        }
        effect = entry->next;
    }
    return member->has_effect_clause;
}

static bool sol_type_member_signature_equal(
    SolTypeChecker *checker,
    SolCapabilityMemberId left_id,
    SolCapabilityMemberId right_id
) {
    const SolCapabilityMember *left = &checker->syntax->capability_members[left_id];
    const SolCapabilityMember *right = &checker->syntax->capability_members[right_id];
    SolParameterId left_parameter = left->first_parameter;
    SolParameterId right_parameter = right->first_parameter;
    size_t traversed = 0;
    while (left_parameter != SOL_AST_NONE && right_parameter != SOL_AST_NONE) {
        if (left_parameter >= checker->syntax->parameter_count
            || right_parameter >= checker->syntax->parameter_count
            || traversed++ >= checker->syntax->parameter_count) {
            sol_type_malformed(checker);
            return false;
        }
        SolType left_type = sol_type_from_id(
            checker,
            checker->syntax->parameters[left_parameter].type_id
        );
        SolType right_type = sol_type_from_id(
            checker,
            checker->syntax->parameters[right_parameter].type_id
        );
        if (!sol_type_name_equal(
                checker->source,
                checker->syntax->parameters[left_parameter].name,
                checker->syntax->parameters[right_parameter].name
            )
            || checker->syntax->parameters[left_parameter].access
                != checker->syntax->parameters[right_parameter].access
            || !sol_type_equal(left_type, right_type)) return false;
        left_parameter = checker->syntax->parameters[left_parameter].next;
        right_parameter = checker->syntax->parameters[right_parameter].next;
    }
    return left_parameter == SOL_AST_NONE && right_parameter == SOL_AST_NONE
        && sol_type_equal(
            sol_type_from_id(checker, left->return_type_id),
            sol_type_from_id(checker, right->return_type_id)
        );
}

static SolType sol_type_handle(
    SolTypeChecker *checker,
    SolExprId expression_id,
    const SolExpr *expression
) {
    SolType authority = sol_type_expression(checker, expression->as.handle.authority);
    SolType provider = sol_type_expression(checker, expression->as.handle.provider);
    SolType body = sol_type_expression(checker, expression->as.handle.body);
    SolProvenanceId authority_provenance = checker->types->expression_capability_origins[
        expression->as.handle.authority
    ];
    SolProvenanceId provider_provenance = checker->types->expression_capability_origins[
        expression->as.handle.provider
    ];
    SolProvenance authority_roots = {0};
    SolProvenance provider_roots = {0};
    bool known_authority = sol_type_provenance(
        checker->types,
        authority_provenance,
        &authority_roots
    );
    bool known_provider = sol_type_provenance(
        checker->types,
        provider_provenance,
        &provider_roots
    );
    bool valid = true;
    if (!sol_type_is_capability(checker, authority) || !known_authority) {
        sol_type_error(
            checker,
            "SOL-HANDLER-001",
            checker->syntax->expressions[expression->as.handle.authority].span,
            "handled effect authority must be a capability value with a known root"
        );
        valid = false;
    } else if (authority_roots.count != 1) {
        sol_type_error(
            checker,
            "SOL-HANDLER-001",
            checker->syntax->expressions[expression->as.handle.authority].span,
            "handled effect authority has mixed roots; dynamic authority matching is unsupported"
        );
        valid = false;
    }
    if (!sol_type_is_capability(checker, provider) || !known_provider) {
        sol_type_error(
            checker,
            "SOL-HANDLER-001",
            checker->syntax->expressions[expression->as.handle.provider].span,
            "effect handler provider must be a capability value with a known root"
        );
        valid = false;
    }

    size_t matches = 0;
    SolCapabilityMemberId source_member = sol_type_find_effect_family(
        checker,
        expression->as.handle.effect_name,
        &matches
    );
    if (matches != 1) {
        sol_type_error(
            checker,
            "SOL-HANDLER-001",
            expression->as.handle.effect_name,
            matches == 0
                ? "handled effect has no module-local source capability operation"
                : "handled effect family is not unique in this module"
        );
        valid = false;
    }
    SolCapabilityMemberId provider_member = SOL_AST_NONE;
    if (matches == 1) {
        const SolCapabilityMember *source
            = &checker->syntax->capability_members[source_member];
        if (!sol_type_is_capability(checker, authority)
            || authority.definition != source->owner_item) {
            sol_type_error(
                checker,
                "SOL-HANDLER-001",
                checker->syntax->expressions[expression->as.handle.authority].span,
                "handled effect authority does not expose the source operation"
            );
            valid = false;
        }
        if (sol_type_is_capability(checker, provider)) {
            provider_member = sol_type_find_capability_member(
                checker,
                provider.definition,
                source->name
            );
        }
        if (provider_member == SOL_AST_NONE
            || !sol_type_member_signature_equal(checker, source_member, provider_member)) {
            sol_type_error(
                checker,
                "SOL-HANDLER-001",
                checker->syntax->expressions[expression->as.handle.provider].span,
                "effect handler provider must expose a compatible operation"
            );
            valid = false;
        } else if (!sol_type_member_is_pure(checker, provider_member)) {
            sol_type_error(
                checker,
                "SOL-HANDLER-001",
                checker->syntax->capability_members[provider_member].span,
                "effect handler provider operation must have a pure effect row"
            );
            valid = false;
        }
    }
    if (valid) {
        checker->types->handlers[expression_id] = (SolHandler){
            .source_member = source_member,
            .provider_member = provider_member,
            .root = authority_roots.roots[0],
        };
    }
    return body;
}

static SolDefId sol_type_variant_owner(SolTypeChecker *checker, SolVariantId variant_id) {
    if (variant_id >= checker->syntax->variant_count) return SOL_AST_NONE;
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
    SolDefId definition;
    /* One entry per type parameter; SOL_TYPE_UNKNOWN until fixed. NULL when
       the type arguments were written or the type is not generic. */
    SolType *arguments;
    size_t count;
    /* An argument was itself in error, so an unknown is not reported again. */
    bool erroneous;
} SolTypeArgumentInference;

static bool sol_type_inference_begin(
    SolTypeChecker *checker,
    SolType owner,
    SolTypeArgumentInference *inference
) {
    *inference = (SolTypeArgumentInference){.definition = SOL_AST_NONE};
    if (owner.kind != SOL_TYPE_NOMINAL
        || owner.definition >= checker->syntax->item_count) return true;
    size_t count = sol_type_parameter_count(checker, owner.definition);
    if (count == 0) return true;
    SolType *arguments = calloc(count, sizeof(*arguments));
    if (arguments == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    const SolTypeApplication *expected = sol_type_application(
        checker->types, checker->contextual_expected);
    const SolType *expected_arguments = NULL;
    size_t expected_count = 0;
    if (expected != NULL && expected->constructor == SOL_TYPE_CONSTRUCTOR_USER
        && expected->definition == owner.definition
        && sol_type_application_arguments(checker->types,
            checker->contextual_expected, &expected_arguments, &expected_count)
        && expected_count == count) {
        for (size_t index = 0; index < count; ++index) {
            if (sol_type_context_available(checker, expected_arguments[index], 0)) {
                arguments[index] = expected_arguments[index];
            }
        }
    }
    *inference = (SolTypeArgumentInference){owner.definition, arguments, count, false};
    return true;
}

/* Whether every type parameter of the inferred type that `type` mentions is fixed. */
static bool sol_type_inference_determines(
    const SolTypeChecker *checker,
    const SolTypeArgumentInference *inference,
    SolType type,
    size_t depth
) {
    if (depth >= 256) return false;
    if (type.kind == SOL_TYPE_PARAMETER) {
        SolTypeParameterId parameter
            = checker->syntax->items[inference->definition].first_type_parameter;
        for (size_t index = 0;
            index < inference->count && parameter != SOL_AST_NONE; ++index) {
            if (parameter == type.definition) {
                return inference->arguments[index].kind != SOL_TYPE_UNKNOWN;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (type.kind == SOL_TYPE_APPLICATION) {
        const SolType *arguments = NULL;
        size_t count = 0;
        if (!sol_type_application_arguments(
                checker->types, type, &arguments, &count)) return false;
        for (size_t index = 0; index < count; ++index) {
            if (!sol_type_inference_determines(
                    checker, inference, arguments[index], depth + 1)) return false;
        }
        return true;
    }
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) return false;
        const SolFunctionType *function
            = &checker->types->function_types[type.definition];
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (!sol_type_inference_determines(
                    checker, inference, function->parameters[index], depth + 1)) {
                return false;
            }
        }
        return sol_type_inference_determines(
            checker, inference, function->result, depth + 1);
    }
    return true;
}

/* The type expected of a field or payload argument whose declared type is
   `declared`, as far as inference has got. */
static SolType sol_type_inference_expected(
    SolTypeChecker *checker,
    const SolTypeArgumentInference *inference,
    SolType declared
) {
    if (!sol_type_inference_determines(checker, inference, declared, 0)) {
        return (SolType){.kind = SOL_TYPE_UNKNOWN};
    }
    return sol_type_substitute(checker, declared, inference->definition,
        inference->arguments, inference->count);
}

static void sol_type_inference_observe(
    SolTypeChecker *checker,
    SolTypeArgumentInference *inference,
    SolType declared,
    SolType actual
) {
    if (actual.kind == SOL_TYPE_ERROR) inference->erroneous = true;
    /* A conflict surfaces as a type mismatch once the arguments are fixed. */
    bool conflict = false;
    sol_type_infer_argument(checker, declared, actual, inference->definition,
        inference->arguments, inference->count, &conflict);
}

/* Ends inference: the instantiated type, or SOL_TYPE_ERROR after reporting at
   `span` that an argument could not be inferred. Releases the inference. */
static SolType sol_type_inference_finish(
    SolTypeChecker *checker,
    SolTypeArgumentInference *inference,
    SolSpan span
) {
    SolType *arguments = inference->arguments;
    inference->arguments = NULL;
    bool erroneous = inference->erroneous;
    bool unknown = false;
    for (size_t index = 0; index < inference->count; ++index) {
        erroneous = erroneous || arguments[index].kind == SOL_TYPE_ERROR;
        unknown = unknown || arguments[index].kind == SOL_TYPE_UNKNOWN;
    }
    if (erroneous || unknown) {
        free(arguments);
        if (!erroneous) {
            sol_type_error(checker, "SOL-TYPE-016", span,
                "cannot infer the type arguments of this generic type; write them "
                "explicitly or use the value where its type is expected");
        }
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (!sol_type_arguments_are_data(checker, arguments, inference->count, span)) {
        free(arguments);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType result = sol_type_intern_application(checker,
        SOL_TYPE_CONSTRUCTOR_USER, inference->definition, arguments, inference->count);
    return result;
}

static SolType sol_type_variant_call(
    SolTypeChecker *checker,
    SolType constructor_type,
    const SolExpr *call
) {
    const SolVariantConstructor *constructor = sol_type_variant_constructor(
        checker->types,
        constructor_type
    );
    if (constructor == NULL || constructor->variant >= checker->syntax->variant_count) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolVariantId variant_id = constructor->variant;
    SolType owner_type = constructor->owner;
    SolDefId owner = sol_type_variant_owner(checker, variant_id);
    if (owner == SOL_AST_NONE) return (SolType){.kind = SOL_TYPE_ERROR};
    const SolVariant *variant = &checker->syntax->variants[variant_id];
    size_t field_count = 0;
    SolFieldId field_id = variant->first_field;
    while (field_id != SOL_AST_NONE) {
        if (field_count++ >= checker->syntax->field_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        field_id = checker->syntax->fields[field_id].next;
    }
    if (field_count > SIZE_MAX / sizeof(SolFieldId)) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolFieldId *field_ids = field_count == 0
        ? NULL
        : malloc(field_count * sizeof(*field_ids));
    bool *used = field_count == 0 ? NULL : calloc(field_count, sizeof(*used));
    if (field_count != 0 && (field_ids == NULL || used == NULL)) {
        free(field_ids);
        free(used);
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    field_id = variant->first_field;
    for (size_t index = 0; index < field_count; ++index) {
        field_ids[index] = field_id;
        field_id = checker->syntax->fields[field_id].next;
    }
    SolTypeArgumentInference inference;
    if (!sol_type_inference_begin(checker, owner_type, &inference)) {
        free(field_ids);
        free(used);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }

    SolArgumentId argument_id = call->as.call.first_argument;
    size_t argument_count = 0;
    size_t positional = 0;
    bool seen_named = false;
    SolArgumentOrder order = {SIZE_MAX, false};
    while (argument_id != SOL_AST_NONE) {
        if (argument_count++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            break;
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        if (argument->is_named) {
            seen_named = true;
            for (size_t index = 0; index < field_count; ++index) {
                if (sol_type_name_equal(
                    checker->source,
                    checker->syntax->fields[field_ids[index]].name,
                    argument->name
                )) {
                    matched = index;
                    break;
                }
            }
            sol_type_argument_order(checker, &order, argument, matched);
        } else if (seen_named) {
            sol_type_error(
                checker,
                "SOL-TYPE-014",
                checker->syntax->expressions[argument->value].span,
                "positional payload arguments cannot follow named arguments"
            );
        } else if (positional < field_count) {
            matched = positional++;
        }
        if (matched == SIZE_MAX) {
            sol_type_expression(checker, argument->value);
            sol_type_error(
                checker,
                "SOL-TYPE-014",
                argument->is_named
                    ? argument->name
                    : checker->syntax->expressions[argument->value].span,
                "enum constructor has an unknown payload argument"
            );
        } else if (used[matched]) {
            sol_type_expression(checker, argument->value);
            sol_type_error(
                checker,
                "SOL-TYPE-014",
                argument->is_named
                    ? argument->name
                    : checker->syntax->expressions[argument->value].span,
                "enum constructor supplies a payload field more than once"
            );
        } else {
            used[matched] = true;
            checker->types->argument_field_resolutions[argument_id] = field_ids[matched];
            SolType declared = sol_type_from_id(
                checker,
                checker->syntax->fields[field_ids[matched]].type
            );
            SolType expected = inference.arguments != NULL
                ? sol_type_inference_expected(checker, &inference, declared)
                : sol_type_member_template(checker, owner_type, declared);
            SolType actual = sol_type_expression_expected(
                checker, argument->value, expected
            );
            if (inference.arguments != NULL) {
                sol_type_inference_observe(checker, &inference, declared, actual);
            } else if (!sol_type_assignable(checker, expected, actual, argument->value)) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-014",
                    checker->syntax->expressions[argument->value].span,
                    "enum constructor payload has the wrong type"
                );
            }
        }
        argument_id = argument->next;
    }
    if (inference.arguments != NULL) {
        owner_type = sol_type_inference_finish(checker, &inference,
            checker->syntax->expressions[call->as.call.callee].span);
        argument_id = owner_type.kind == SOL_TYPE_ERROR
            ? SOL_AST_NONE : call->as.call.first_argument;
        while (argument_id != SOL_AST_NONE) {
            const SolArgument *argument = &checker->syntax->arguments[argument_id];
            SolFieldId field = checker->types->argument_field_resolutions[argument_id];
            if (field != SOL_AST_NONE) {
                SolType expected = sol_type_member_template(checker, owner_type,
                    sol_type_from_id(checker, checker->syntax->fields[field].type));
                if (!sol_type_assignable(checker, expected,
                        checker->types->expressions[argument->value], argument->value)) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-014",
                        checker->syntax->expressions[argument->value].span,
                        "enum constructor payload has the wrong type"
                    );
                }
            }
            argument_id = argument->next;
        }
        /* The head and the constructor now denote the instantiated type. */
        const SolExpr *callee = &checker->syntax->expressions[call->as.call.callee];
        if (callee->kind == SOL_EXPR_FIELD
            && callee->as.field.base < checker->syntax->expression_count) {
            checker->types->expressions[callee->as.field.base] = owner_type;
        }
        checker->types->expressions[call->as.call.callee]
            = owner_type.kind == SOL_TYPE_ERROR ? owner_type
            : sol_type_intern_variant_constructor(checker, variant_id, owner_type);
    }
    bool missing = false;
    for (size_t index = 0; index < field_count; ++index) missing = missing || !used[index];
    if (missing || argument_count != field_count) {
        sol_type_error(
            checker,
            "SOL-TYPE-014",
            call->span,
            "enum constructor has the wrong number of payload arguments"
        );
    }
    free(field_ids);
    free(used);
    return owner_type.kind == SOL_TYPE_UNKNOWN
        ? (SolType){.kind = SOL_TYPE_NOMINAL, .definition = owner}
        : owner_type;
}

static SolType sol_type_record(SolTypeChecker *checker, const SolExpr *record) {
    SolExprId type_expression = record->as.record.type;
    SolResolution resolution = checker->hir->resolutions[type_expression];
    SolType record_type = sol_type_expression(checker, type_expression);
    SolDefId record_definition = sol_type_nominal_definition(checker, record_type);
    if (resolution.kind == SOL_RESOLUTION_DEFINITION
        && resolution.target < checker->types->definition_count
        && checker->syntax->items[resolution.target].kind == SOL_ITEM_CAPABILITY) {
        const SolSyntaxItem *wrapper = &checker->syntax->items[resolution.target];
        SolArgumentId field_id = record->as.record.first_field;
        if (wrapper->capability_source == SOL_AST_NONE) {
            sol_type_arguments(checker, field_id);
            sol_type_error(
                checker,
                "SOL-TYPE-015",
                record->span,
                "ordinary capabilities cannot be constructed"
            );
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolParameter *source
            = &checker->syntax->parameters[wrapper->capability_source];
        size_t field_count = 0;
        bool valid = true;
        while (field_id != SOL_AST_NONE) {
            const SolArgument *field = &checker->syntax->arguments[field_id];
            SolType actual = sol_type_expression(checker, field->value);
            ++field_count;
            if (!field->is_named
                || !sol_type_name_equal(checker->source, field->name, source->name)) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-015",
                    field->is_named ? field->name : record->span,
                    "derived capability construction only accepts its private source"
                );
                valid = false;
            } else {
                SolType expected = sol_type_from_id(checker, source->type_id);
                if (!sol_type_equal(expected, actual)) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-015",
                        checker->syntax->expressions[field->value].span,
                        "derived capability source has the wrong capability type"
                    );
                    valid = false;
                }
                if (checker->types->expression_capability_origins[field->value]
                    == SOL_PROVENANCE_NONE) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-015",
                        checker->syntax->expressions[field->value].span,
                        "derived capability source has no known root authority"
                    );
                    valid = false;
                }
            }
            field_id = field->next;
        }
        if (field_count != 1) {
            sol_type_error(
                checker,
                "SOL-TYPE-015",
                record->span,
                "derived capability construction requires exactly one source"
            );
            valid = false;
        }
        return valid
            ? (SolType){.kind = SOL_TYPE_NOMINAL, .definition = resolution.target}
            : (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (sol_type_is_intrinsic(checker, record_definition)) {
        sol_type_arguments(checker, record->as.record.first_field);
        sol_type_error(checker, "SOL-TYPE-038", record->span,
            "this type has no fields to give: a list is written '[a, b]' and a map "
            "'[key: value]'");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (record_definition >= checker->types->definition_count
        || checker->syntax->items[record_definition].kind != SOL_ITEM_RECORD) {
        sol_type_arguments(checker, record->as.record.first_field);
        sol_type_error(
            checker,
            "SOL-TYPE-011",
            record->span,
            "record construction requires a record type"
        );
        return (SolType){.kind = SOL_TYPE_ERROR};
    }

    size_t field_count = 0;
    SolFieldId field_id = checker->syntax->items[record_definition].first_field;
    while (field_id != SOL_AST_NONE) {
        if (field_count++ >= checker->syntax->field_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        field_id = checker->syntax->fields[field_id].next;
    }
    if (field_count > SIZE_MAX / sizeof(SolFieldId)) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    bool *used = field_count == 0 ? NULL : calloc(field_count, sizeof(*used));
    SolFieldId *field_ids = field_count == 0
        ? NULL
        : malloc(field_count * sizeof(*field_ids));
    if (field_count != 0 && (used == NULL || field_ids == NULL)) {
        free(used);
        free(field_ids);
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    field_id = checker->syntax->items[record_definition].first_field;
    for (size_t index = 0; index < field_count; ++index) {
        field_ids[index] = field_id;
        field_id = checker->syntax->fields[field_id].next;
    }
    SolTypeArgumentInference inference;
    if (!sol_type_inference_begin(checker, record_type, &inference)) {
        free(used);
        free(field_ids);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }

    SolArgumentId argument_id = record->as.record.first_field;
    size_t traversed = 0;
    while (argument_id != SOL_AST_NONE) {
        if (traversed++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            break;
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        size_t matched = SIZE_MAX;
        for (size_t index = 0; index < field_count; ++index) {
            if (sol_type_name_equal(
                checker->source,
                checker->syntax->fields[field_ids[index]].name,
                argument->name
            )) {
                matched = index;
                break;
            }
        }
        if (matched == SIZE_MAX) {
            sol_type_error(
                checker,
                "SOL-TYPE-013",
                argument->name,
                "record literal contains an unknown field"
            );
        } else if (used[matched]) {
            sol_type_expression(checker, argument->value);
            sol_type_error(
                checker,
                "SOL-TYPE-013",
                argument->name,
                "record literal supplies a field more than once"
            );
        } else {
            used[matched] = true;
            checker->types->argument_field_resolutions[argument_id] = field_ids[matched];
            SolType declared = sol_type_from_id(
                checker,
                checker->syntax->fields[field_ids[matched]].type
            );
            SolType expected = inference.arguments != NULL
                ? sol_type_inference_expected(checker, &inference, declared)
                : sol_type_member_template(checker, record_type, declared);
            SolType actual = sol_type_expression_expected(
                checker, argument->value, expected
            );
            if (inference.arguments != NULL) {
                sol_type_inference_observe(checker, &inference, declared, actual);
            } else if (!sol_type_assignable(checker, expected, actual, argument->value)) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-013",
                    checker->syntax->expressions[argument->value].span,
                    "record field value has the wrong type"
                );
            }
        }
        if (matched == SIZE_MAX || (matched != SIZE_MAX && used[matched]
                && checker->types->argument_field_resolutions[argument_id] == SOL_AST_NONE)) {
            sol_type_expression(checker, argument->value);
        }
        argument_id = argument->next;
    }
    if (inference.arguments != NULL) {
        record_type = sol_type_inference_finish(checker, &inference,
            checker->syntax->expressions[type_expression].span);
        argument_id = record_type.kind == SOL_TYPE_ERROR
            ? SOL_AST_NONE : record->as.record.first_field;
        while (argument_id != SOL_AST_NONE) {
            const SolArgument *argument = &checker->syntax->arguments[argument_id];
            SolFieldId field = checker->types->argument_field_resolutions[argument_id];
            if (field != SOL_AST_NONE) {
                SolType expected = sol_type_member_template(checker, record_type,
                    sol_type_from_id(checker, checker->syntax->fields[field].type));
                if (!sol_type_assignable(checker, expected,
                        checker->types->expressions[argument->value], argument->value)) {
                    sol_type_error(
                        checker,
                        "SOL-TYPE-013",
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
            sol_type_error(
                checker,
                "SOL-TYPE-013",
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
static SolType sol_type_record_update(SolTypeChecker *checker, const SolExpr *update) {
    SolType base_type = sol_type_expression(checker, update->as.record_update.base);
    if (base_type.kind == SOL_TYPE_ERROR) {
        sol_type_arguments(checker, update->as.record_update.first_field);
        return base_type;
    }
    SolType record_type = base_type;
    SolDefId definition = sol_type_nominal_definition(checker, base_type);
    if (definition < checker->types->definition_count
        && checker->syntax->items[definition].kind == SOL_ITEM_TYPE
        && !sol_type_is_intrinsic(checker, definition)) {
        const SolTypeRepresentation *wrapped
            = sol_type_representation(checker->types, definition);
        record_type = wrapped == NULL ? (SolType){.kind = SOL_TYPE_ERROR}
            : base_type.kind == SOL_TYPE_APPLICATION
            ? sol_type_member_template(checker, base_type, wrapped->representation)
            : wrapped->representation;
        definition = sol_type_nominal_definition(checker, record_type);
    }
    if (definition >= checker->types->definition_count
        || checker->syntax->items[definition].kind != SOL_ITEM_RECORD
        || sol_type_is_intrinsic(checker, definition)) {
        sol_type_arguments(checker, update->as.record_update.first_field);
        sol_type_error_named(checker, "SOL-TYPE-011",
            checker->syntax->expressions[update->as.record_update.base].span,
            "'with' updates a record, or a distinct or refined type over one, "
            "but this value has type ", base_type, "");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (!sol_type_is_data(checker, base_type)) {
        sol_type_arguments(checker, update->as.record_update.first_field);
        sol_type_error_named(checker, "SOL-TYPE-011",
            checker->syntax->expressions[update->as.record_update.base].span,
            "'with' updates a record of data, but ", base_type,
            " holds a capability or a function");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    bool valid = true;
    size_t traversed = 0;
    for (SolArgumentId argument_id = update->as.record_update.first_field;
        argument_id != SOL_AST_NONE;
        argument_id = checker->syntax->arguments[argument_id].next) {
        if (argument_id >= checker->syntax->argument_count
            || traversed++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        SolFieldId field = SOL_AST_NONE;
        size_t fields = 0;
        for (SolFieldId current = checker->syntax->items[definition].first_field;
            current != SOL_AST_NONE && current < checker->syntax->field_count
                && fields++ < checker->syntax->field_count;
            current = checker->syntax->fields[current].next) {
            if (sol_type_name_equal(checker->source,
                    checker->syntax->fields[current].name, argument->name)) {
                field = current;
                break;
            }
        }
        bool repeated = false;
        for (SolArgumentId earlier = update->as.record_update.first_field;
            field != SOL_AST_NONE && earlier != argument_id;
            earlier = checker->syntax->arguments[earlier].next) {
            repeated = repeated
                || checker->types->argument_field_resolutions[earlier] == field;
        }
        if (field == SOL_AST_NONE || repeated) {
            sol_type_expression(checker, argument->value);
            sol_type_error(checker, "SOL-TYPE-013", argument->name,
                field == SOL_AST_NONE ? "record update names an unknown field"
                    : "record update names a field more than once");
            valid = false;
            continue;
        }
        checker->types->argument_field_resolutions[argument_id] = field;
        SolType expected = sol_type_member_template(checker, record_type,
            sol_type_from_id(checker, checker->syntax->fields[field].type));
        SolType actual = sol_type_expression_expected(checker, argument->value, expected);
        if (!sol_type_assignable(checker, expected, actual, argument->value)) {
            sol_type_error(checker, "SOL-TYPE-013",
                checker->syntax->expressions[argument->value].span,
                "record field value has the wrong type");
            valid = false;
        }
    }
    return valid ? base_type : (SolType){.kind = SOL_TYPE_ERROR};
}

/* A pattern binding carries no authority provenance, so it may not hold a
   function or capability. A type parameter (or Self) stands for data. */
static bool sol_type_pattern_binding_safe(SolTypeChecker *checker, SolType type) {
    if (type.kind == SOL_TYPE_CAPABILITY_OPERATION) return false;
    /* A function value that is not a bound operation is data. */
    if (type.kind == SOL_TYPE_SELF || type.kind == SOL_TYPE_FUNCTION
        || type.kind == SOL_TYPE_FUNCTION_SIGNATURE) return true;
    SolType expanded[256] = {0};
    return !sol_type_representation_has_capability(
        checker, type, 0, expanded, false, true
    );
}

static size_t sol_type_pattern_child_count(
    SolTypeChecker *checker,
    SolPatternId pattern_id
) {
    size_t count = 0;
    SolPatternBindingId child = checker->syntax->patterns[pattern_id].first_binding;
    while (child != SOL_AST_NONE) {
        if (child >= checker->syntax->pattern_binding_count
            || count++ >= checker->syntax->pattern_binding_count) {
            sol_type_malformed(checker);
            return 0;
        }
        child = checker->syntax->pattern_bindings[child].next;
    }
    return count;
}

static bool sol_type_pattern(
    SolTypeChecker *checker,
    SolPatternId pattern_id,
    SolType expected,
    size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) {
        if (pattern_id < checker->syntax->pattern_count) {
            sol_type_error(checker, "SOL-MATCH-002",
                checker->syntax->patterns[pattern_id].span,
                "pattern structure exceeds the semantic limit of 64");
        } else {
            sol_type_malformed(checker);
        }
        return false;
    }
    checker->types->pattern_types[pattern_id] = expected;
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == SOL_PATTERN_WILDCARD) return true;
    if (pattern->kind == SOL_PATTERN_BINDING) {
        SolLocalId local = sol_type_find_local(
            checker, SOL_LOCAL_PATTERN, pattern_id
        );
        if (local != SOL_AST_NONE) checker->types->locals[local] = expected;
        /* `name: Type` says it binds; a bare name could have meant a variant. */
        SolDefId definition = sol_type_nominal_definition(checker, expected);
        if (!pattern->has_type && definition < checker->syntax->item_count
            && checker->syntax->items[definition].kind == SOL_ITEM_ENUM
            && sol_type_find_variant(checker, definition, pattern->name) != SOL_AST_NONE) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "nested bare enum variant is a binding; write variant() to match the variant, or rename it to bind");
            return false;
        }
        if (!sol_type_pattern_binding_safe(checker, expected)) {
            sol_type_error(checker, "SOL-TYPE-028", pattern->span,
                "a pattern binding requires a concrete authority-free value type");
            return false;
        }
        return true;
    }
    if (pattern->kind == SOL_PATTERN_BOOL) {
        if (expected.kind != SOL_TYPE_BOOL) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "boolean pattern requires an exact Bool value");
            return false;
        }
        return true;
    }
    if (pattern->kind == SOL_PATTERN_INTEGER || pattern->kind == SOL_PATTERN_TEXT) {
        bool integer = pattern->kind == SOL_PATTERN_INTEGER;
        SolTypeKind literal = integer ? SOL_TYPE_INT64 : SOL_TYPE_TEXT;
        if (expected.kind == SOL_TYPE_ERROR) return false;
        if (expected.kind != literal) {
            /* A distinct or refined type is matched through `.value`. */
            SolDefId nominal = sol_type_nominal_definition(checker, expected);
            const SolTypeRepresentation *representation = nominal == SOL_AST_NONE
                ? NULL : sol_type_representation(checker->types, nominal);
            bool over = representation != NULL
                && representation->representation.kind == literal;
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                integer
                    ? (over ? "an integer pattern requires an exact Int64 value; match on '.value'"
                        : "an integer pattern requires an exact Int64 value")
                    : (over ? "a text pattern requires an exact Text value; match on '.value'"
                        : "a text pattern requires an exact Text value"));
            return false;
        }
        int64_t value;
        if (integer && !sol_integer_pattern_value(checker->source, pattern->span, &value)) {
            sol_type_error(checker, "SOL-TYPE-029", pattern->span,
                "integer literal is out of range for Int64");
            return false;
        }
        return true;
    }

    SolDefId definition = sol_type_nominal_definition(checker, expected);
    if (pattern->kind == SOL_PATTERN_VARIANT) {
        if (definition >= checker->syntax->item_count
            || checker->syntax->items[definition].kind != SOL_ITEM_ENUM) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "variant pattern requires an exact enum value");
            return false;
        }
        SolVariantId variant = sol_type_find_variant(checker, definition, pattern->name);
        if (variant == SOL_AST_NONE) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->name,
                "enum has no variant with this name");
            return false;
        }
        checker->types->pattern_variant_resolutions[pattern_id] = variant;
        SolPatternBindingId child = pattern->first_binding;
        SolFieldId payload = checker->syntax->variants[variant].first_field;
        bool valid = true;
        while (child != SOL_AST_NONE && payload != SOL_AST_NONE) {
            SolType child_type = sol_type_member_template(checker, expected,
                sol_type_from_id(checker, checker->syntax->fields[payload].type));
            valid = sol_type_pattern(checker,
                checker->syntax->pattern_bindings[child].pattern,
                child_type, depth + 1) && valid;
            child = checker->syntax->pattern_bindings[child].next;
            payload = checker->syntax->fields[payload].next;
        }
        if (child != SOL_AST_NONE || payload != SOL_AST_NONE) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "variant pattern has the wrong payload arity");
            valid = false;
            while (child != SOL_AST_NONE) {
                SolPatternId nested = checker->syntax->pattern_bindings[child].pattern;
                checker->types->pattern_types[nested] = (SolType){.kind = SOL_TYPE_ERROR};
                child = checker->syntax->pattern_bindings[child].next;
            }
        }
        return valid;
    }
    if (pattern->kind == SOL_PATTERN_TUPLE) {
        const SolType *elements = NULL;
        size_t element_count = 0;
        const SolTypeApplication *tuple = sol_type_application(checker->types, expected);
        if (tuple == NULL || tuple->constructor != SOL_TYPE_CONSTRUCTOR_TUPLE
            || !sol_type_application_arguments(
                checker->types, expected, &elements, &element_count)) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "tuple pattern requires an exact structural tuple value");
            return false;
        }
        size_t child_count = sol_type_pattern_child_count(checker, pattern_id);
        if (child_count != element_count || child_count < 2 || child_count > 16) {
            sol_type_error(checker, "SOL-MATCH-001", pattern->span,
                "tuple pattern has the wrong arity");
            return false;
        }
        SolPatternBindingId child = pattern->first_binding;
        bool valid = true;
        for (size_t ordinal = 0; ordinal < element_count; ++ordinal) {
            checker->types->pattern_tuple_ordinals[child] = ordinal;
            valid = sol_type_pattern(checker,
                checker->syntax->pattern_bindings[child].pattern,
                elements[ordinal], depth + 1) && valid;
            child = checker->syntax->pattern_bindings[child].next;
        }
        return valid;
    }

    if (definition >= checker->syntax->item_count
        || checker->syntax->items[definition].kind != SOL_ITEM_RECORD
        || !sol_type_name_equal(checker->source,
            checker->syntax->items[definition].name, pattern->name)) {
        sol_type_error(checker, "SOL-MATCH-001", pattern->span,
            "record pattern head must name the exact record type");
        return false;
    }
    if (sol_type_is_intrinsic(checker, definition)) {
        sol_type_error(checker, "SOL-TYPE-038", pattern->span,
            "a list or a map has no fields for a pattern to match");
        return false;
    }
    bool valid = true;
    SolPatternBindingId child = pattern->first_binding;
    size_t traversed = 0;
    while (child != SOL_AST_NONE) {
        if (traversed++ >= checker->syntax->pattern_binding_count) {
            sol_type_malformed(checker);
            return false;
        }
        const SolPatternBinding *entry = &checker->syntax->pattern_bindings[child];
        SolFieldId field = sol_type_find_field(checker, definition, entry->field);
        if (field == SOL_AST_NONE) {
            sol_type_error(checker, "SOL-MATCH-001", entry->field,
                "record pattern contains an unknown field");
            valid = false;
        } else {
            for (SolPatternBindingId previous = pattern->first_binding;
                previous != child;
                previous = checker->syntax->pattern_bindings[previous].next) {
                if (checker->types->pattern_field_resolutions[previous] == field) {
                    sol_type_error(checker, "SOL-MATCH-001", entry->field,
                        "record pattern supplies a field more than once");
                    field = SOL_AST_NONE;
                    valid = false;
                    break;
                }
            }
            if (field != SOL_AST_NONE) {
                checker->types->pattern_field_resolutions[child] = field;
                SolType child_type = sol_type_member_template(checker, expected,
                    sol_type_from_id(checker, checker->syntax->fields[field].type));
                valid = sol_type_pattern(checker, entry->pattern,
                    child_type, depth + 1) && valid;
            }
        }
        child = entry->next;
    }
    return valid;
}

typedef struct {
    SolPatternId pattern;
} SolMatchCell;

typedef struct {
    SolMatchCell *cells;
    size_t row_count;
    size_t column_count;
} SolMatchMatrix;

typedef struct {
    unsigned kind;
    size_t id;
} SolMatchConstructor;

static bool sol_type_pattern_constructor(
    const SolTypeChecker *checker,
    SolPatternId pattern_id,
    SolMatchConstructor *constructor
) {
    if (pattern_id == SOL_AST_NONE) return false;
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == SOL_PATTERN_BOOL) {
        *constructor = (SolMatchConstructor){1, pattern->bool_value ? 1 : 0};
        return true;
    }
    /* A literal is a constructor of no fields among infinitely many; it is
       identified by its pattern and compared by value. */
    if (pattern->kind == SOL_PATTERN_INTEGER || pattern->kind == SOL_PATTERN_TEXT) {
        *constructor = (SolMatchConstructor){
            pattern->kind == SOL_PATTERN_INTEGER ? 4 : 5, pattern_id
        };
        return true;
    }
    if (pattern->kind == SOL_PATTERN_VARIANT) {
        *constructor = (SolMatchConstructor){
            2, checker->types->pattern_variant_resolutions[pattern_id]
        };
        return constructor->id != SOL_AST_NONE;
    }
    if (pattern->kind == SOL_PATTERN_TUPLE
        || pattern->kind == SOL_PATTERN_RECORD) {
        *constructor = (SolMatchConstructor){3, 0};
        return true;
    }
    return false;
}

static bool sol_type_match_constructor_same(
    const SolTypeChecker *checker,
    SolMatchConstructor left,
    SolMatchConstructor right
) {
    if (left.kind != right.kind) return false;
    if (left.kind == 4) {
        int64_t left_value = 0;
        int64_t right_value = 0;
        return sol_integer_pattern_value(checker->source,
                checker->syntax->patterns[left.id].span, &left_value)
            && sol_integer_pattern_value(checker->source,
                checker->syntax->patterns[right.id].span, &right_value)
            && left_value == right_value;
    }
    if (left.kind == 5) {
        return sol_text_literals_equal(checker->source,
            checker->syntax->patterns[left.id].span,
            checker->syntax->patterns[right.id].span);
    }
    return left.id == right.id;
}

static bool sol_type_match_constructor_fields(
    SolTypeChecker *checker,
    SolType type,
    SolMatchConstructor constructor,
    SolType **field_types,
    SolFieldId **field_ids,
    size_t *field_count
) {
    *field_types = NULL;
    *field_ids = NULL;
    *field_count = 0;
    if (constructor.kind == 1) return type.kind == SOL_TYPE_BOOL;
    if (constructor.kind == 4) return type.kind == SOL_TYPE_INT64;
    if (constructor.kind == 5) return type.kind == SOL_TYPE_TEXT;
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    if (constructor.kind == 3 && application != NULL
        && application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE) {
        const SolType *arguments = NULL;
        if (!sol_type_application_arguments(
            checker->types, type, &arguments, field_count)) return false;
        *field_types = malloc(*field_count * sizeof(**field_types));
        if (*field_types == NULL) return false;
        memcpy(*field_types, arguments, *field_count * sizeof(**field_types));
        return true;
    }
    SolDefId definition = sol_type_nominal_definition(checker, type);
    SolFieldId field = SOL_AST_NONE;
    if (constructor.kind == 2 && constructor.id < checker->syntax->variant_count
        && checker->syntax->variants[constructor.id].owner_item == definition) {
        field = checker->syntax->variants[constructor.id].first_field;
    } else if (constructor.kind == 3 && definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == SOL_ITEM_RECORD) {
        field = checker->syntax->items[definition].first_field;
    } else {
        return false;
    }
    SolFieldId current = field;
    while (current != SOL_AST_NONE) {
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
        (*field_types)[index] = sol_type_member_template(checker, type,
            sol_type_from_id(checker, checker->syntax->fields[current].type));
        current = checker->syntax->fields[current].next;
    }
    return true;
}

typedef enum {
    SOL_INHABITATION_EMPTY,
    SOL_INHABITATION_INHABITED,
    SOL_INHABITATION_CYCLE,
    SOL_INHABITATION_INDETERMINATE,
} SolInhabitation;

static SolInhabitation sol_type_finite_inhabitation(
    SolTypeChecker *checker,
    SolType type,
    SolType *stack,
    size_t depth,
    size_t *steps
);

static SolInhabitation sol_type_fields_inhabitation(
    SolTypeChecker *checker,
    SolType owner,
    SolFieldId field,
    SolType *stack,
    size_t depth,
    size_t *steps
) {
    SolInhabitation result = SOL_INHABITATION_INHABITED;
    size_t traversed = 0;
    while (field != SOL_AST_NONE) {
        if (field >= checker->syntax->field_count
            || traversed++ >= checker->syntax->field_count) {
            return SOL_INHABITATION_INDETERMINATE;
        }
        SolType field_type = sol_type_member_template(checker, owner,
            sol_type_from_id(checker, checker->syntax->fields[field].type));
        SolInhabitation child = sol_type_finite_inhabitation(
            checker, field_type, stack, depth, steps);
        if (child == SOL_INHABITATION_EMPTY) return child;
        if (child == SOL_INHABITATION_INDETERMINATE) {
            result = SOL_INHABITATION_INDETERMINATE;
        } else if (child == SOL_INHABITATION_CYCLE
            && result == SOL_INHABITATION_INHABITED) {
            result = SOL_INHABITATION_CYCLE;
        }
        field = checker->syntax->fields[field].next;
    }
    return result;
}

static SolInhabitation sol_type_finite_inhabitation(
    SolTypeChecker *checker,
    SolType type,
    SolType *stack,
    size_t depth,
    size_t *steps
) {
    if (depth >= 64 || (*steps)++ >= 1024) {
        return SOL_INHABITATION_INDETERMINATE;
    }
    if (type.kind == SOL_TYPE_NEVER) return SOL_INHABITATION_EMPTY;
    if (type.kind == SOL_TYPE_UNKNOWN || type.kind == SOL_TYPE_ERROR
        || type.kind == SOL_TYPE_PARAMETER || type.kind == SOL_TYPE_SELF) {
        return SOL_INHABITATION_INDETERMINATE;
    }
    for (size_t index = 0; index < depth; ++index) {
        if (sol_type_exact_equal(stack[index], type)) return SOL_INHABITATION_CYCLE;
    }
    stack[depth] = type;

    const SolTypeApplication *application = sol_type_application(checker->types, type);
    if (application != NULL && application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE) {
        const SolType *arguments = NULL;
        size_t count = 0;
        if (!sol_type_application_arguments(
            checker->types, type, &arguments, &count)) {
            return SOL_INHABITATION_INDETERMINATE;
        }
        SolInhabitation result = SOL_INHABITATION_INHABITED;
        for (size_t index = 0; index < count; ++index) {
            SolInhabitation child = sol_type_finite_inhabitation(
                checker, arguments[index], stack, depth + 1, steps);
            if (child == SOL_INHABITATION_EMPTY) return child;
            if (child == SOL_INHABITATION_INDETERMINATE) {
                result = SOL_INHABITATION_INDETERMINATE;
            } else if (child == SOL_INHABITATION_CYCLE
                && result == SOL_INHABITATION_INHABITED) {
                result = SOL_INHABITATION_CYCLE;
            }
        }
        return result;
    }

    SolDefId definition = sol_type_nominal_definition(checker, type);
    if (definition == SOL_AST_NONE) return SOL_INHABITATION_INHABITED;
    if (definition >= checker->syntax->item_count) {
        return SOL_INHABITATION_INDETERMINATE;
    }
    const SolSyntaxItem *item = &checker->syntax->items[definition];
    if (item->kind == SOL_ITEM_RECORD) {
        return sol_type_fields_inhabitation(checker, type, item->first_field,
            stack, depth + 1, steps);
    }
    if (item->kind != SOL_ITEM_ENUM) {
        return SOL_INHABITATION_INHABITED;
    }
    SolInhabitation result = SOL_INHABITATION_EMPTY;
    SolVariantId variant = item->first_variant;
    size_t traversed = 0;
    while (variant != SOL_AST_NONE) {
        if (variant >= checker->syntax->variant_count
            || traversed++ >= checker->syntax->variant_count) {
            return SOL_INHABITATION_INDETERMINATE;
        }
        SolInhabitation constructor = sol_type_fields_inhabitation(checker, type,
            checker->syntax->variants[variant].first_field,
            stack, depth + 1, steps);
        if (constructor == SOL_INHABITATION_INHABITED) return constructor;
        if (constructor == SOL_INHABITATION_INDETERMINATE) {
            result = SOL_INHABITATION_INDETERMINATE;
        } else if (constructor == SOL_INHABITATION_CYCLE
            && result == SOL_INHABITATION_EMPTY) {
            result = SOL_INHABITATION_CYCLE;
        }
        variant = checker->syntax->variants[variant].next;
    }
    return result;
}

static bool sol_type_maybe_finitely_inhabited(
    SolTypeChecker *checker,
    SolType type
) {
    SolType stack[64];
    size_t steps = 0;
    SolInhabitation result = sol_type_finite_inhabitation(
        checker, type, stack, 0, &steps);
    return result != SOL_INHABITATION_EMPTY && result != SOL_INHABITATION_CYCLE;
}

static bool sol_type_match_constructor_inhabited(
    SolTypeChecker *checker,
    SolType type,
    SolMatchConstructor constructor
) {
    SolType *fields = NULL;
    SolFieldId *field_ids = NULL;
    size_t count = 0;
    if (!sol_type_match_constructor_fields(
        checker, type, constructor, &fields, &field_ids, &count)) {
        return true;
    }
    bool inhabited = true;
    for (size_t index = 0; inhabited && index < count; ++index) {
        inhabited = sol_type_maybe_finitely_inhabited(checker, fields[index]);
    }
    free(fields);
    free(field_ids);
    return inhabited;
}

static SolPatternId sol_type_pattern_constructor_child(
    const SolTypeChecker *checker,
    SolPatternId pattern_id,
    size_t ordinal,
    SolFieldId field
) {
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    SolPatternBindingId child = pattern->first_binding;
    size_t index = 0;
    while (child != SOL_AST_NONE) {
        if ((pattern->kind == SOL_PATTERN_RECORD
                && checker->types->pattern_field_resolutions[child] == field)
            || (pattern->kind != SOL_PATTERN_RECORD && index == ordinal)) {
            return checker->syntax->pattern_bindings[child].pattern;
        }
        child = checker->syntax->pattern_bindings[child].next;
        ++index;
    }
    return SOL_AST_NONE;
}

static bool sol_type_match_specialize(
    SolTypeChecker *checker,
    const SolMatchMatrix *source,
    SolMatchConstructor constructor,
    size_t arity,
    const SolFieldId *fields,
    SolMatchMatrix *result,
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
        const SolMatchCell *input = source->cells + row * source->column_count;
        SolMatchConstructor actual;
        bool wildcard = !sol_type_pattern_constructor(
            checker, input[0].pattern, &actual);
        if (!wildcard && !sol_type_match_constructor_same(
                checker, actual, constructor)) continue;
        SolMatchCell *output = result->column_count == 0 ? NULL
            : result->cells + result->row_count * result->column_count;
        ++result->row_count;
        for (size_t index = 0; index < arity; ++index) {
            output[index].pattern = wildcard ? SOL_AST_NONE
                : sol_type_pattern_constructor_child(checker,
                    input[0].pattern, index,
                    fields == NULL ? SOL_AST_NONE : fields[index]);
        }
        if (source->column_count > 1) {
            memcpy(output + arity, input + 1,
                (source->column_count - 1) * sizeof(*output));
        }
    }
    return true;
}

static bool sol_type_match_useful(
    SolTypeChecker *checker,
    const SolMatchMatrix *matrix,
    const SolMatchCell *candidate,
    const SolType *types,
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
    if (!sol_type_maybe_finitely_inhabited(checker, types[0])) return false;
    bool candidate_wildcards = true;
    for (size_t column = 0; column < matrix->column_count; ++column) {
        SolMatchConstructor ignored;
        candidate_wildcards = candidate_wildcards
            && !sol_type_pattern_constructor(checker, candidate[column].pattern, &ignored);
    }
    if (candidate_wildcards) {
        for (size_t row = 0; row < matrix->row_count; ++row) {
            bool row_wildcards = true;
            for (size_t column = 0; column < matrix->column_count; ++column) {
                SolMatchConstructor ignored;
                row_wildcards = row_wildcards && !sol_type_pattern_constructor(checker,
                    matrix->cells[row * matrix->column_count + column].pattern,
                    &ignored);
            }
            if (row_wildcards) return false;
        }
    }
    SolMatchConstructor direct;
    bool has_direct = sol_type_pattern_constructor(
        checker, candidate[0].pattern, &direct);
    SolDefId definition = sol_type_nominal_definition(checker, types[0]);
    bool product = sol_type_application(checker->types, types[0]) != NULL
        && sol_type_application(checker->types, types[0])->constructor
            == SOL_TYPE_CONSTRUCTOR_TUPLE;
    product = product || (definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == SOL_ITEM_RECORD);
    bool closed_enum = definition < checker->syntax->item_count
        && checker->syntax->items[definition].kind == SOL_ITEM_ENUM;
    bool complete = types[0].kind == SOL_TYPE_BOOL || product || closed_enum;

    SolMatchConstructor constructors[2] = {{0}};
    size_t constructor_count = 0;
    SolVariantId enum_constructor = SOL_AST_NONE;
    if (has_direct) {
        constructors[constructor_count++] = direct;
    } else if (types[0].kind == SOL_TYPE_BOOL) {
        constructors[0] = (SolMatchConstructor){1, 0};
        constructors[1] = (SolMatchConstructor){1, 1};
        constructor_count = 2;
    } else if (product) {
        constructors[constructor_count++] = (SolMatchConstructor){3, 0};
    } else if (closed_enum) {
        enum_constructor = checker->syntax->items[definition].first_variant;
    }

    if (has_direct || complete) {
        for (;;) {
            SolMatchConstructor constructor;
            if (enum_constructor != SOL_AST_NONE) {
                constructor = (SolMatchConstructor){2, enum_constructor};
                enum_constructor = checker->syntax->variants[enum_constructor].next;
            } else if (constructor_count != 0) {
                constructor = constructors[--constructor_count];
            } else {
                break;
            }
            if (!sol_type_match_constructor_inhabited(
                checker, types[0], constructor)) continue;
            SolType *fields = NULL;
            SolFieldId *field_ids = NULL;
            size_t arity = 0;
            if (!sol_type_match_constructor_fields(checker, types[0], constructor,
                    &fields, &field_ids, &arity)) {
                checker->allocation_failed = true;
                return false;
            }
            size_t columns = matrix->column_count - 1 + arity;
            SolType *specialized_types = columns == 0 ? NULL
                : malloc(columns * sizeof(*specialized_types));
            SolMatchCell *specialized_candidate = columns == 0 ? NULL
                : malloc(columns * sizeof(*specialized_candidate));
            SolMatchMatrix specialized;
            bool allocated = (columns == 0
                    || (specialized_types != NULL && specialized_candidate != NULL))
                && sol_type_match_specialize(checker, matrix, constructor,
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
                    ? sol_type_pattern_constructor_child(checker,
                        candidate[0].pattern, index,
                        field_ids == NULL ? SOL_AST_NONE : field_ids[index])
                    : SOL_AST_NONE;
            }
            if (matrix->column_count > 1) {
                memcpy(specialized_candidate + arity, candidate + 1,
                    (matrix->column_count - 1) * sizeof(*candidate));
            }
            bool useful = sol_type_match_useful(checker, &specialized,
                specialized_candidate, specialized_types,
                depth + 1, steps, overflow);
            free(fields); free(field_ids); free(specialized_types);
            free(specialized_candidate); free(specialized.cells);
            if (useful) return true;
        }
        return false;
    }

    SolMatchConstructor fallback = {0, 0};
    SolMatchMatrix defaults;
    if (!sol_type_match_specialize(checker, matrix, fallback, 0,
            NULL, &defaults, overflow)) {
        if (!*overflow) checker->allocation_failed = true;
        return false;
    }
    bool useful = sol_type_match_useful(checker, &defaults,
        candidate + 1, types + 1, depth + 1, steps, overflow);
    free(defaults.cells);
    return useful;
}

static bool sol_type_pattern_has_literal(
    const SolTypeChecker *checker, SolPatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return false;
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    if (pattern->kind == SOL_PATTERN_INTEGER || pattern->kind == SOL_PATTERN_TEXT) {
        return true;
    }
    for (SolPatternBindingId child = pattern->first_binding;
        child < checker->syntax->pattern_binding_count;
        child = checker->syntax->pattern_bindings[child].next) {
        if (sol_type_pattern_has_literal(checker,
            checker->syntax->pattern_bindings[child].pattern, depth + 1)) return true;
    }
    return false;
}

static SolType sol_type_match(SolTypeChecker *checker, const SolExpr *match_expression) {
    SolType scrutinee = sol_type_expression(
        checker, match_expression->as.match_expr.scrutinee
    );
    SolPatternId *rows = checker->syntax->match_arm_count == 0 ? NULL
        : malloc(checker->syntax->match_arm_count * sizeof(*rows));
    /* Arms whose value is checked after the others; see below. */
    SolMatchArmId *deferred = checker->syntax->match_arm_count == 0 ? NULL
        : malloc(checker->syntax->match_arm_count * sizeof(*deferred));
    if (checker->syntax->match_arm_count != 0 && (rows == NULL || deferred == NULL)) {
        free(rows);
        free(deferred);
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    size_t row_count = 0;
    size_t deferred_count = 0;
    bool have_result = false;
    bool overflow_reported = false;
    SolType result = {.kind = SOL_TYPE_UNKNOWN};
    SolMatchArmId arm_id = match_expression->as.match_expr.first_arm;
    size_t arm_count = 0;
    while (arm_id != SOL_AST_NONE) {
        if (arm_count++ >= checker->syntax->match_arm_count) {
            sol_type_malformed(checker);
            break;
        }
        const SolMatchArm *arm = &checker->syntax->match_arms[arm_id];
        bool pattern_valid = sol_type_pattern(
            checker, arm->pattern, scrutinee, 0
        );
        if (pattern_valid) {
            SolMatchCell *matrix_cells = row_count == 0 ? NULL
                : malloc(row_count * sizeof(*matrix_cells));
            if (row_count != 0 && matrix_cells == NULL) {
                checker->allocation_failed = true;
            } else {
                for (size_t index = 0; index < row_count; ++index) {
                    matrix_cells[index].pattern = rows[index];
                }
                SolMatchMatrix matrix = {matrix_cells, row_count, 1};
                SolMatchCell candidate = {arm->pattern};
                size_t steps = 0;
                bool overflow = false;
                bool useful = sol_type_match_useful(checker, &matrix,
                    &candidate, &scrutinee, 0, &steps, &overflow);
                if (overflow && !overflow_reported) {
                    sol_type_error(checker, "SOL-MATCH-002",
                        checker->syntax->patterns[arm->pattern].span,
                        "nested match analysis exceeds the deterministic complexity limit");
                    overflow_reported = true;
                } else if (!overflow && !useful && match_expression->as.match_expr.is_test) {
                    /* Only the `_` arm can be unreachable. */
                    sol_type_error(checker, "SOL-MATCH-001", match_expression->span,
                        "'is' test always holds: its pattern matches every value");
                } else if (!overflow && !useful) {
                    sol_type_error(checker, "SOL-MATCH-001",
                        checker->syntax->patterns[arm->pattern].span,
                        "match arm is structurally unreachable");
                }
                free(matrix_cells);
            }
            if (arm->guard == SOL_AST_NONE) rows[row_count++] = arm->pattern;
        }
        if (arm->guard != SOL_AST_NONE) {
            const char *enclosing_context = checker->pure_context;
            checker->pure_context = "a guard";
            SolType guard = sol_type_expression_expected(checker, arm->guard,
                (SolType){.kind = SOL_TYPE_BOOL});
            checker->pure_context = enclosing_context;
            if (guard.kind != SOL_TYPE_BOOL && guard.kind != SOL_TYPE_ERROR) {
                sol_type_error(checker, "SOL-TYPE-003",
                    checker->syntax->expressions[arm->guard].span,
                    "match guard must have exact type Bool");
            }
        }
        /* An arm is expected to have the type the match is expected to
           have, or else the type another arm produced. An arm whose type
           depends on context waits for one that does not. */
        SolType arm_expected = checker->contextual_expected;
        if (arm_expected.kind == SOL_TYPE_UNKNOWN && have_result
            && result.kind != SOL_TYPE_NEVER && result.kind != SOL_TYPE_ERROR) {
            arm_expected = result;
        }
        if (arm_expected.kind == SOL_TYPE_UNKNOWN
            && sol_type_expression_needs_context(checker, arm->value, 0)) {
            deferred[deferred_count++] = arm_id;
            arm_id = arm->next;
            continue;
        }
        SolType arm_type = sol_type_expression_expected(
            checker, arm->value, arm_expected);
        if (!have_result || result.kind == SOL_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != SOL_TYPE_NEVER
            && !sol_type_equal(result, arm_type)) {
            sol_type_error(checker, "SOL-TYPE-008", arm->span,
                "match arms must produce the same type");
            result = (SolType){.kind = SOL_TYPE_ERROR};
        }
        arm_id = arm->next;
    }
    for (size_t index = 0; index < deferred_count; ++index) {
        const SolMatchArm *arm = &checker->syntax->match_arms[deferred[index]];
        SolType arm_expected = have_result && result.kind != SOL_TYPE_NEVER
            && result.kind != SOL_TYPE_ERROR ? result : (SolType){.kind = SOL_TYPE_UNKNOWN};
        SolType arm_type = sol_type_expression_expected(
            checker, arm->value, arm_expected);
        if (!have_result || result.kind == SOL_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != SOL_TYPE_NEVER
            && !sol_type_equal(result, arm_type)) {
            sol_type_error(checker, "SOL-TYPE-008", arm->span,
                "match arms must produce the same type");
            result = (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    bool uninhabited = !sol_type_maybe_finitely_inhabited(checker, scrutinee);
    if (!uninhabited) {
        SolMatchCell *matrix_cells = row_count == 0 ? NULL
            : malloc(row_count * sizeof(*matrix_cells));
        if (row_count != 0 && matrix_cells == NULL) {
            checker->allocation_failed = true;
        } else {
            for (size_t index = 0; index < row_count; ++index) {
                matrix_cells[index].pattern = rows[index];
            }
            SolMatchMatrix matrix = {matrix_cells, row_count, 1};
            SolMatchCell wildcard = {SOL_AST_NONE};
            size_t steps = 0;
            bool overflow = false;
            bool missing = sol_type_match_useful(checker, &matrix,
                &wildcard, &scrutinee, 0, &steps, &overflow);
            if (overflow && !overflow_reported) {
                sol_type_error(checker, "SOL-MATCH-002", match_expression->span,
                    "nested match analysis exceeds the deterministic complexity limit");
            } else if (!overflow && missing) {
                bool literal = false;
                for (size_t index = 0; !literal && index < row_count; ++index) {
                    literal = sol_type_pattern_has_literal(checker, rows[index], 0);
                }
                sol_type_error(checker, "SOL-MATCH-001", match_expression->span,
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
    return uninhabited ? (SolType){.kind = SOL_TYPE_NEVER}
        : (SolType){.kind = SOL_TYPE_ERROR};
}

/* Gives a pattern that could not be typed, and the names it binds, the
   error type so that later uses do not report again. */
static void sol_type_pattern_poison(
    SolTypeChecker *checker, SolPatternId pattern_id, size_t depth
) {
    if (pattern_id >= checker->syntax->pattern_count || depth >= 64) return;
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    checker->types->pattern_types[pattern_id] = (SolType){.kind = SOL_TYPE_ERROR};
    if (pattern->kind == SOL_PATTERN_BINDING) {
        SolLocalId local = sol_type_find_local(checker, SOL_LOCAL_PATTERN, pattern_id);
        if (local != SOL_AST_NONE) {
            checker->types->locals[local] = (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    size_t traversed = 0;
    for (SolPatternBindingId child = pattern->first_binding;
        child != SOL_AST_NONE && child < checker->syntax->pattern_binding_count
            && traversed++ < checker->syntax->pattern_binding_count;
        child = checker->syntax->pattern_bindings[child].next) {
        sol_type_pattern_poison(
            checker, checker->syntax->pattern_bindings[child].pattern, depth + 1);
    }
}

/* Whether a top-level pattern spelled as a bare name names this type. */
static bool sol_type_error_type_named(
    const SolTypeChecker *checker, SolType type, SolSpan name
) {
    if (type.kind == SOL_TYPE_INT64) return sol_type_span_equal(checker->source, name, "Int64");
    if (type.kind == SOL_TYPE_BOOL) return sol_type_span_equal(checker->source, name, "Bool");
    if (type.kind == SOL_TYPE_TEXT) return sol_type_span_equal(checker->source, name, "Text");
    if (type.kind == SOL_TYPE_PARAMETER) {
        return type.definition < checker->syntax->type_parameter_count
            && sol_type_name_equal(checker->source,
                checker->syntax->type_parameters[type.definition].name, name);
    }
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    SolDefId definition = type.kind == SOL_TYPE_NOMINAL ? type.definition
        : application != NULL && application->constructor == SOL_TYPE_CONSTRUCTOR_USER
            ? application->definition : SOL_AST_NONE;
    return definition < checker->syntax->item_count
        && sol_type_name_equal(checker->source,
            checker->syntax->items[definition].name, name);
}

/* Whether a top-level recover pattern names this type: `name: Type` and `()`
   name the type they write, a bare name the type so named. */
static bool sol_type_pattern_names_type(
    SolTypeChecker *checker, SolPatternId pattern_id, SolType type
) {
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    if (type.kind == SOL_TYPE_ERROR || type.kind == SOL_TYPE_UNKNOWN
        || type.kind == SOL_TYPE_NEVER) return false;
    if (pattern->has_type) {
        return sol_type_exact_equal(sol_type_from_id(checker, pattern->type_id), type);
    }
    return pattern->kind == SOL_PATTERN_VARIANT
        && pattern->first_binding == SOL_AST_NONE
        && pattern->span.end == pattern->name.end
        && sol_type_error_type_named(checker, type, pattern->name);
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
static size_t sol_type_error_pattern(
    SolTypeChecker *checker,
    SolPatternId pattern_id,
    const SolType *errors,
    size_t error_count,
    bool of_call,
    SolType result,
    bool *takes_result
) {
    const SolPattern *pattern = &checker->syntax->patterns[pattern_id];
    size_t found = SIZE_MAX;
    size_t candidates = 0;
    bool type_test = false;
    bool bare_name = pattern->kind == SOL_PATTERN_VARIANT
        && pattern->first_binding == SOL_AST_NONE
        && pattern->span.end == pattern->name.end;
    SolType written = pattern->has_type
        ? sol_type_from_id(checker, pattern->type_id) : (SolType){.kind = SOL_TYPE_UNKNOWN};
    if (takes_result != NULL) *takes_result = false;
    if (pattern->has_type && written.kind == SOL_TYPE_ERROR) {
        /* Reported where the type was resolved. */
        sol_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    for (size_t index = 0; index < error_count; ++index) {
        SolType type = errors[index];
        const SolTypeApplication *application = sol_type_application(checker->types, type);
        SolDefId definition = sol_type_nominal_definition(checker, type);
        bool matches = false;
        bool names_type = false;
        if (pattern->has_type) {
            matches = sol_type_exact_equal(written, type);
        } else switch (pattern->kind) {
            case SOL_PATTERN_WILDCARD:
                matches = true;
                break;
            case SOL_PATTERN_BOOL:
                matches = type.kind == SOL_TYPE_BOOL;
                break;
            case SOL_PATTERN_INTEGER:
                matches = type.kind == SOL_TYPE_INT64;
                break;
            case SOL_PATTERN_TEXT:
                matches = type.kind == SOL_TYPE_TEXT;
                break;
            case SOL_PATTERN_TUPLE:
                matches = application != NULL
                    && application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE;
                break;
            case SOL_PATTERN_RECORD:
                matches = definition < checker->syntax->item_count
                    && checker->syntax->items[definition].kind == SOL_ITEM_RECORD
                    && sol_type_name_equal(checker->source,
                        checker->syntax->items[definition].name, pattern->name);
                break;
            case SOL_PATTERN_VARIANT:
                matches = definition < checker->syntax->item_count
                    && checker->syntax->items[definition].kind == SOL_ITEM_ENUM
                    && sol_type_find_variant(checker, definition, pattern->name)
                        != SOL_AST_NONE;
                names_type = bare_name
                    && sol_type_error_type_named(checker, type, pattern->name);
                break;
            case SOL_PATTERN_BINDING:
                break;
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
    if (takes_result != NULL && sol_type_pattern_names_type(checker, pattern_id, result)) {
        if (candidates == 0) {
            /* The arm for the call's result. */
            if (pattern->has_type) {
                if (!sol_type_pattern(checker, pattern_id, result, 0)) {
                    sol_type_pattern_poison(checker, pattern_id, 0);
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
            same_type = same_type || sol_type_exact_equal(errors[index], result);
        }
        if (same_type) {
            sol_type_error_named(checker, "SOL-FAIL-011", pattern->span,
                "this arm is ambiguous: ", result,
                " is both the result type of this call and one of its error types; "
                "give the error a type of its own");
        } else {
            sol_type_error(checker, "SOL-FAIL-007", pattern->span,
                "this name is ambiguous: it names the result type of this call and "
                "also matches one of its error types; write 'name: Type' for a type "
                "or 'variant()' for a variant");
        }
        sol_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    if (candidates == 1) {
        if (type_test) {
            checker->types->pattern_types[pattern_id] = errors[found];
            checker->types->pattern_type_tests[pattern_id] = true;
            return found;
        }
        if (sol_type_pattern(checker, pattern_id, errors[found], 0)) return found;
        sol_type_pattern_poison(checker, pattern_id, 0);
        return SIZE_MAX;
    }
    if (pattern->has_type) {
        sol_type_error_named(checker, "SOL-FAIL-007", pattern->span,
            "", written,
            takes_result != NULL
                ? " is neither the result type of this call nor one of the error "
                    "types it can fail with"
                : " is not one of the error types this function can fail with");
    } else {
        if (candidates == 0) {
            snprintf(message, sizeof(message),
                "this pattern matches none of the error types %s can fail with", source);
        } else if (pattern->kind == SOL_PATTERN_WILDCARD) {
            snprintf(message, sizeof(message),
                "'_' is ambiguous because %s can fail with several error types; "
                "name each error type instead", source);
        } else {
            snprintf(message, sizeof(message),
                "this pattern could match more than one of the error types %s can fail "
                "with; name the error type to handle all of its errors", source);
        }
        sol_type_error(checker, "SOL-FAIL-007", pattern->span, message);
    }
    sol_type_pattern_poison(checker, pattern_id, 0);
    return SIZE_MAX;
}

/* `try call` and `try call recover { arms }`. */
static SolType sol_type_try(
    SolTypeChecker *checker, SolExprId try_id, const SolExpr *expression
) {
    SolExprId call_id = expression->as.try_expr.call;
    checker->try_call = call_id;
    checker->try_expression = try_id;
    SolType call_type = sol_type_expression_expected(
        checker, call_id, checker->contextual_expected);
    checker->try_call = SOL_AST_NONE;
    if (call_id >= checker->syntax->expression_count
        || checker->syntax->expressions[call_id].kind != SOL_EXPR_CALL) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolTypeList known = {0};
    SolDefList pending = {0};
    sol_type_call_failure(checker, call_id, true, &known, &pending);
    /* One mistake is reported once: a call into a function whose own errors
       are in doubt is not judged, and passes the doubt on. */
    bool doubted = sol_type_call_doubted(checker, call_id);
    if (doubted) sol_type_failure_doubted(checker);
    if (!expression->as.try_expr.has_recover) {
        sol_type_failure_propagates(checker, &known, &pending);
        sol_type_list_free(&known);
        return call_type;
    }

    size_t arm_total = checker->syntax->match_arm_count;
    /* For each arm the index of its error type, and whether it is a row of
       the exhaustiveness analysis (a guarded arm is not). */
    size_t *arm_types = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*arm_types));
    SolMatchArmId *arms = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*arms));
    SolMatchArmId *deferred = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*deferred));
    SolMatchCell *cells = arm_total == 0 ? NULL : malloc(arm_total * sizeof(*cells));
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
        sol_type_list_free(&known);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    bool resolvable = pending.count == 0 && !pending.overflow && known.count != 0
        && !doubted;
    /* A recover block that is itself rejected handles nothing reliably. */
    bool rejected = pending.count != 0 || pending.overflow;
    if (pending.count != 0 || pending.overflow) {
        sol_type_error(checker, "SOL-FAIL-010", expression->span,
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
    SolType context = checker->contextual_expected;
    bool takes_result = false;
    size_t scanned = 0;
    for (SolMatchArmId scan = expression->as.try_expr.first_arm;
        resolvable && scan != SOL_AST_NONE && scan < arm_total && scanned++ < arm_total;
        scan = checker->syntax->match_arms[scan].next) {
        takes_result = takes_result || sol_type_pattern_names_type(
            checker, checker->syntax->match_arms[scan].pattern, call_type);
    }
    bool overflow_reported = false;
    bool result_taken = false;
    bool have_result = false;
    SolType result = {.kind = SOL_TYPE_UNKNOWN};
    size_t deferred_count = 0;
    size_t arm_count = 0;
    SolMatchArmId arm_id = expression->as.try_expr.first_arm;
    while (arm_id != SOL_AST_NONE) {
        if (arm_id >= arm_total || arm_count >= arm_total) {
            sol_type_malformed(checker);
            break;
        }
        const SolMatchArm *arm = &checker->syntax->match_arms[arm_id];
        size_t error_index = SIZE_MAX;
        bool result_arm = false;
        if (!resolvable) {
            sol_type_pattern_poison(checker, arm->pattern, 0);
        } else {
            error_index = sol_type_error_pattern(checker, arm->pattern,
                known.items, known.count, true, call_type, &result_arm);
            rejected = rejected || (error_index == SIZE_MAX && !result_arm);
        }
        arms[arm_count] = arm_id;
        arm_types[arm_count] = error_index;
        if (result_arm) {
            /* One arm takes every result, so it has no guard and no second. */
            if (result_taken) {
                sol_type_error(checker, "SOL-MATCH-001",
                    checker->syntax->patterns[arm->pattern].span,
                    "recover arm is structurally unreachable");
            } else if (arm->guard != SOL_AST_NONE) {
                sol_type_error(checker, "SOL-FAIL-012",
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
                const SolMatchArm *earlier = &checker->syntax->match_arms[arms[previous]];
                if (arm_types[previous] != error_index || earlier->guard != SOL_AST_NONE) {
                    continue;
                }
                cells[row_count++].pattern
                    = checker->types->pattern_type_tests[earlier->pattern]
                    ? SOL_AST_NONE : earlier->pattern;
            }
            SolMatchMatrix matrix = {cells, row_count, 1};
            SolMatchCell candidate = {
                checker->types->pattern_type_tests[arm->pattern]
                    ? SOL_AST_NONE : arm->pattern
            };
            size_t steps = 0;
            bool overflow = false;
            bool useful = sol_type_match_useful(checker, &matrix, &candidate,
                &known.items[error_index], 0, &steps, &overflow);
            if (overflow && !overflow_reported) {
                sol_type_error(checker, "SOL-MATCH-002",
                    checker->syntax->patterns[arm->pattern].span,
                    "nested match analysis exceeds the deterministic complexity limit");
                overflow_reported = true;
            } else if (!overflow && !useful) {
                sol_type_error(checker, "SOL-MATCH-001",
                    checker->syntax->patterns[arm->pattern].span,
                    "recover arm is structurally unreachable");
            }
            mentioned[error_index] = true;
        }
        if (arm->guard != SOL_AST_NONE) {
            const char *enclosing = checker->pure_context;
            checker->pure_context = "a guard";
            SolType guard = sol_type_expression_expected(checker, arm->guard,
                (SolType){.kind = SOL_TYPE_BOOL});
            checker->pure_context = enclosing;
            if (guard.kind != SOL_TYPE_BOOL && guard.kind != SOL_TYPE_ERROR) {
                sol_type_error(checker, "SOL-TYPE-003",
                    checker->syntax->expressions[arm->guard].span,
                    "recover guard must have exact type Bool");
            }
        }
        ++arm_count;
        arm_id = arm->next;
        if (!takes_result) {
            /* An arm yields the call's result, or leaves the function. */
            SolType arm_type = sol_type_expression_expected(checker, arm->value, call_type);
            if (arm_type.kind != SOL_TYPE_NEVER && arm_type.kind != SOL_TYPE_ERROR
                && call_type.kind != SOL_TYPE_ERROR && call_type.kind != SOL_TYPE_UNKNOWN
                && !sol_type_assignable(checker, call_type, arm_type, arm->value)) {
                sol_type_error(checker, "SOL-FAIL-006", arm->span,
                    "a recover arm must produce a value of the call's result type "
                    "or leave the function");
            }
            continue;
        }
        /* As in `match`: an arm is expected to have the type the expression
           is expected to have, or else the type another arm produced, and an
           arm whose type depends on context waits for one that does not. */
        SolType arm_expected = context;
        if (arm_expected.kind == SOL_TYPE_UNKNOWN && have_result
            && result.kind != SOL_TYPE_NEVER && result.kind != SOL_TYPE_ERROR) {
            arm_expected = result;
        }
        if (arm_expected.kind == SOL_TYPE_UNKNOWN
            && sol_type_expression_needs_context(checker, arm->value, 0)) {
            deferred[deferred_count++] = arms[arm_count - 1];
            continue;
        }
        SolType arm_type = sol_type_expression_expected(checker, arm->value, arm_expected);
        if (!have_result || result.kind == SOL_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != SOL_TYPE_NEVER && arm_type.kind != SOL_TYPE_ERROR
            && result.kind != SOL_TYPE_ERROR && !sol_type_equal(result, arm_type)) {
            sol_type_error(checker, "SOL-FAIL-006", arm->span,
                "the arms of a recover block that takes the call's result must all "
                "produce the same type or leave the function");
            result = (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    for (size_t index = 0; index < deferred_count; ++index) {
        const SolMatchArm *arm = &checker->syntax->match_arms[deferred[index]];
        SolType arm_expected = have_result && result.kind != SOL_TYPE_NEVER
            && result.kind != SOL_TYPE_ERROR ? result : (SolType){.kind = SOL_TYPE_UNKNOWN};
        SolType arm_type = sol_type_expression_expected(checker, arm->value, arm_expected);
        if (!have_result || result.kind == SOL_TYPE_NEVER) {
            result = arm_type;
            have_result = true;
        } else if (arm_type.kind != SOL_TYPE_NEVER && arm_type.kind != SOL_TYPE_ERROR
            && result.kind != SOL_TYPE_ERROR && !sol_type_equal(result, arm_type)) {
            sol_type_error(checker, "SOL-FAIL-006", arm->span,
                "the arms of a recover block that takes the call's result must all "
                "produce the same type or leave the function");
            result = (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    /* The arms are exhaustive for every error type they mention. */
    for (size_t error_index = 0; error_index < known.count; ++error_index) {
        if (!mentioned[error_index]) continue;
        size_t row_count = 0;
        for (size_t index = 0; index < arm_count; ++index) {
            const SolMatchArm *arm = &checker->syntax->match_arms[arms[index]];
            if (arm_types[index] != error_index || arm->guard != SOL_AST_NONE) continue;
            cells[row_count++].pattern
                = checker->types->pattern_type_tests[arm->pattern]
                ? SOL_AST_NONE : arm->pattern;
        }
        if (!sol_type_maybe_finitely_inhabited(checker, known.items[error_index])) continue;
        SolMatchMatrix matrix = {cells, row_count, 1};
        SolMatchCell wildcard = {SOL_AST_NONE};
        size_t steps = 0;
        bool overflow = false;
        bool missing = sol_type_match_useful(checker, &matrix, &wildcard,
            &known.items[error_index], 0, &steps, &overflow);
        if (overflow && !overflow_reported) {
            sol_type_error(checker, "SOL-MATCH-002", expression->span,
                "nested match analysis exceeds the deterministic complexity limit");
            overflow_reported = true;
        } else if (!overflow && missing) {
            sol_type_error_named(checker, "SOL-FAIL-005", expression->span,
                "recover arms are not exhaustive for the error type ",
                known.items[error_index], "");
            rejected = true;
        }
    }
    if (rejected) sol_type_failure_doubted(checker);
    /* What no arm mentions propagates. */
    SolTypeList propagated = {0};
    for (size_t error_index = 0; !rejected && error_index < known.count; ++error_index) {
        if (!mentioned[error_index]) {
            sol_type_list_add(checker, &propagated, known.items[error_index], NULL);
        }
    }
    sol_type_failure_propagates(checker, &propagated, NULL);
    checker->types->expression_errors[try_id]
        = sol_type_store_errors(checker, propagated.items, propagated.count);
    sol_type_list_free(&propagated);
    free(arm_types);
    free(arms);
    free(deferred);
    free(cells);
    free(mentioned);
    sol_type_list_free(&known);
    if (!takes_result) return call_type;
    return have_result ? result : (SolType){.kind = SOL_TYPE_ERROR};
}

static bool sol_type_expression_is_definition_head(
    const SolTypeChecker *checker,
    SolExprId expression,
    SolDefId definition
) {
    while (expression < checker->syntax->expression_count
        && checker->syntax->expressions[expression].kind == SOL_EXPR_TYPE_APPLICATION) {
        expression = checker->syntax->expressions[expression].as.type_application.base;
    }
    if (expression >= checker->hir->resolution_count) return false;
    SolResolution resolution = checker->hir->resolutions[expression];
    return resolution.kind == SOL_RESOLUTION_DEFINITION
        && resolution.target == definition;
}

static bool sol_type_field_ordinal(
    const SolTypeChecker *checker,
    SolSpan span,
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

static SolType sol_type_tuple_expression(
    SolTypeChecker *checker,
    const SolExpr *expression
) {
    const SolType *expected_elements = NULL;
    SolType expected_copy[16];
    size_t expected_count = 0;
    const SolTypeApplication *expected = sol_type_application(
        checker->types, checker->contextual_expected);
    if (expected == NULL || expected->constructor != SOL_TYPE_CONSTRUCTOR_TUPLE
        || !sol_type_application_arguments(checker->types,
            checker->contextual_expected, &expected_elements, &expected_count)) {
        expected_elements = NULL;
        expected_count = 0;
    } else {
        memcpy(expected_copy, expected_elements, expected_count * sizeof(*expected_copy));
        expected_elements = expected_copy;
    }
    size_t count = 0;
    SolArgumentId element = expression->as.tuple.first_element;
    while (element != SOL_AST_NONE) {
        if (element >= checker->syntax->argument_count
            || count++ >= checker->syntax->argument_count) {
            sol_type_malformed(checker);
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
        element = checker->syntax->arguments[element].next;
    }
    if (count < 2 || count > 16) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    SolType *elements = malloc(count * sizeof(*elements));
    if (elements == NULL) {
        checker->allocation_failed = true;
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    element = expression->as.tuple.first_element;
    bool valid = true;
    for (size_t index = 0; index < count; ++index) {
        const SolArgument *entry = &checker->syntax->arguments[element];
        if (entry->is_named) {
            sol_type_malformed(checker);
            valid = false;
        }
        elements[index] = expected_elements != NULL && expected_count == count
                && sol_type_context_available(checker, expected_elements[index], 0)
            ? sol_type_expression_expected(checker, entry->value, expected_elements[index])
            : sol_type_expression(checker, entry->value);
        valid = valid && elements[index].kind != SOL_TYPE_ERROR;
        element = entry->next;
    }
    if (!valid) {
        free(elements);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    return sol_type_intern_application(checker, SOL_TYPE_CONSTRUCTOR_TUPLE,
        SOL_AST_NONE, elements, count);
}

/*
 * `[a, b]` or `[k: v]`. The element types are those of the expected type when
 * it is a list or a map; otherwise the first element, or the first entry,
 * fixes them, and every other element must have them too. An empty literal
 * needs an expected type.
 */
static SolType sol_type_collection(SolTypeChecker *checker, const SolExpr *expression) {
    bool is_map = expression->as.collection.is_map;
    SolType parts[2] = {{.kind = SOL_TYPE_UNKNOWN}, {.kind = SOL_TYPE_UNKNOWN}};
    size_t part_count = is_map ? 2 : 1;
    if ((is_map ? checker->map_definition : checker->list_definition) == SOL_AST_NONE) {
        sol_type_arguments(checker, expression->as.collection.first_element);
        sol_type_error(checker, "SOL-TYPE-035", expression->span,
            "lists and maps need the standard prelude, which this compilation lacks");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    bool expected = is_map
        ? sol_type_map_entry(checker, checker->contextual_expected, &parts[0], &parts[1])
        : sol_type_list_element(checker, checker->contextual_expected, &parts[0]);
    if (expected) {
        expected = sol_type_context_available(checker, parts[0], 0)
            && (!is_map || sol_type_context_available(checker, parts[1], 0));
    }
    if (!expected) parts[0] = parts[1] = (SolType){.kind = SOL_TYPE_UNKNOWN};
    bool valid = true;
    size_t position = 0;
    size_t traversed = 0;
    /* Without an expected type, the first element whose own type does not
       depend on context fixes it, so `[[], [1]]` is a list of lists of Int64
       as `[[1], []]` is. Elements are still evaluated in written order. */
    for (SolArgumentId element = expression->as.collection.first_element;
        !expected && element != SOL_AST_NONE && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count;
        element = checker->syntax->arguments[element].next, ++position) {
        SolExprId value = checker->syntax->arguments[element].value;
        SolType *part = &parts[position % part_count];
        if (part->kind != SOL_TYPE_UNKNOWN
            || sol_type_expression_needs_context(checker, value, 0)) continue;
        SolType actual = sol_type_expression(checker, value);
        if (actual.kind != SOL_TYPE_ERROR && actual.kind != SOL_TYPE_NEVER) *part = actual;
    }
    position = 0;
    traversed = 0;
    for (SolArgumentId element = expression->as.collection.first_element;
        element != SOL_AST_NONE && element < checker->syntax->argument_count
            && traversed++ < checker->syntax->argument_count;
        element = checker->syntax->arguments[element].next, ++position) {
        SolExprId value = checker->syntax->arguments[element].value;
        SolType *part = &parts[position % part_count];
        SolType actual = sol_type_expression_expected(checker, value, *part);
        if (actual.kind == SOL_TYPE_ERROR || actual.kind == SOL_TYPE_UNKNOWN) {
            valid = false;
        } else if (actual.kind == SOL_TYPE_NEVER) {
            /* An element that does not complete fixes nothing. */
        } else if (part->kind == SOL_TYPE_UNKNOWN) {
            *part = actual;
        } else if (!sol_type_assignable(checker, *part, actual, value)) {
            sol_type_error_named(checker, "SOL-TYPE-035",
                checker->syntax->expressions[value].span,
                is_map ? "the keys of a map have one type and its values have one "
                        "type, but this one does not have type "
                    : "the elements of a list have one type, but this one does not "
                        "have type ",
                *part, "");
            valid = false;
        }
    }
    if (!valid) return (SolType){.kind = SOL_TYPE_ERROR};
    SolType other[2];
    if (expression->as.collection.first_element == SOL_AST_NONE && (is_map
            ? sol_type_list_element(checker, checker->contextual_expected, &other[0])
            : sol_type_map_entry(checker, checker->contextual_expected, &other[0],
                &other[1]))) {
        sol_type_error(checker, "SOL-TYPE-035", expression->span,
            is_map ? "'[:]' is the empty map, but a list is expected here: write '[]'"
                : "'[]' is the empty list, but a map is expected here: write '[:]'");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    for (size_t index = 0; index < part_count; ++index) {
        if (parts[index].kind == SOL_TYPE_UNKNOWN) {
            sol_type_error(checker, "SOL-TYPE-035", expression->span,
                is_map ? "the types of this map's keys and values are unknown: say "
                        "them where the map is used, as in "
                        "'let name: Map<Text, Int64> = [:]'"
                    : "the type of this list's elements is unknown: say it where the "
                        "list is used, as in 'let name: List<Int64> = []'");
            return (SolType){.kind = SOL_TYPE_ERROR};
        }
    }
    if (!sol_type_arguments_are_data(checker, parts, part_count, expression->span)) {
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    return sol_type_collection_of(checker, parts[0], is_map ? &parts[1] : NULL);
}

/* `base[index]`: an element of a list, by position, or the value a map holds
   for a key. */
static SolType sol_type_index(SolTypeChecker *checker, const SolExpr *expression) {
    SolType base = sol_type_expression(checker, expression->as.binary.left);
    SolType key = {.kind = SOL_TYPE_INT64};
    SolType value = {.kind = SOL_TYPE_ERROR};
    bool list = sol_type_list_element(checker, base, &value);
    bool indexable = list || sol_type_map_entry(checker, base, &key, &value);
    SolType index = indexable
        ? sol_type_expression_expected(checker, expression->as.binary.right, key)
        : sol_type_expression(checker, expression->as.binary.right);
    if (base.kind == SOL_TYPE_ERROR || base.kind == SOL_TYPE_UNKNOWN) {
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (!indexable) {
        sol_type_error_named(checker, "SOL-TYPE-036", expression->span,
            "only a list or a map can be indexed, but this value has type ", base, "");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (index.kind == SOL_TYPE_ERROR || index.kind == SOL_TYPE_UNKNOWN) {
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (index.kind != SOL_TYPE_NEVER
        && !sol_type_assignable(checker, key, index, expression->as.binary.right)) {
        sol_type_error_named(checker, "SOL-TYPE-036",
            checker->syntax->expressions[expression->as.binary.right].span,
            list ? "a list is indexed by position, which has type "
                : "this map is indexed by its keys, which have type ",
            key, "");
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    return value;
}

/*
 * A `for` loop or a quantifier: `pattern in source { body }`. What is gone
 * through is a list, a map or a range between two Int64 values and nothing
 * else, which is what makes the number of iterations finite and known before
 * the first one. The pattern always matches: a name or `_` for an element of
 * a list or range, `(key, value)` for an entry of a map; the names it binds
 * are immutable.
 */
static SolType sol_type_iteration(SolTypeChecker *checker, const SolExpr *expression) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolIterationKind kind = expression->as.iteration.kind;
    bool loop = kind == SOL_ITERATION_FOR;
    const char *what = loop ? "a 'for' loop" : "a quantifier";
    SolType source = sol_type_expression(checker, expression->as.iteration.source);
    SolType element = {.kind = SOL_TYPE_ERROR};
    SolType key = {.kind = SOL_TYPE_ERROR};
    SolType value = {.kind = SOL_TYPE_ERROR};
    bool map = false;
    char message[200];
    if (expression->as.iteration.range_end != SOL_AST_NONE) {
        SolType end = sol_type_expression(checker, expression->as.iteration.range_end);
        if ((source.kind != SOL_TYPE_INT64 && source.kind != SOL_TYPE_ERROR
                && source.kind != SOL_TYPE_UNKNOWN)
            || (end.kind != SOL_TYPE_INT64 && end.kind != SOL_TYPE_ERROR
                && end.kind != SOL_TYPE_UNKNOWN)) {
            sol_type_error(checker, "SOL-TYPE-037",
                (SolSpan){syntax->expressions[expression->as.iteration.source].span.start,
                    syntax->expressions[expression->as.iteration.range_end].span.end},
                "the two bounds of a range 'a .. b' have type Int64");
        } else if (source.kind == SOL_TYPE_INT64 && end.kind == SOL_TYPE_INT64) {
            element = (SolType){.kind = SOL_TYPE_INT64};
        }
    } else if (sol_type_list_element(checker, source, &element)) {
        /* The element type is set. */
    } else if (sol_type_map_entry(checker, source, &key, &value)) {
        map = true;
        SolType *entry = malloc(2 * sizeof(*entry));
        if (entry == NULL) {
            checker->allocation_failed = true;
        } else {
            entry[0] = key;
            entry[1] = value;
            element = sol_type_intern_application(
                checker, SOL_TYPE_CONSTRUCTOR_TUPLE, SOL_AST_NONE, entry, 2);
        }
    } else if (source.kind != SOL_TYPE_ERROR && source.kind != SOL_TYPE_UNKNOWN) {
        (void)snprintf(message, sizeof(message),
            "%s goes through a list, a map or a range 'a .. b', but this value has type ",
            what);
        sol_type_error_named(checker, "SOL-TYPE-037",
            syntax->expressions[expression->as.iteration.source].span, message, source, "");
    }

    /* The pattern cannot fail to match, so the body runs once per element. */
    SolPatternId pattern_id = expression->as.iteration.pattern;
    const SolPattern *pattern = &syntax->patterns[pattern_id];
    bool simple = pattern->kind == SOL_PATTERN_BINDING
        || pattern->kind == SOL_PATTERN_WILDCARD;
    bool pair = pattern->kind == SOL_PATTERN_TUPLE;
    size_t children = 0;
    for (SolPatternBindingId child = pattern->first_binding;
        pair && child != SOL_AST_NONE && child < syntax->pattern_binding_count
            && children <= syntax->pattern_binding_count;
        child = syntax->pattern_bindings[child].next, ++children) {
        SolPatternId part = syntax->pattern_bindings[child].pattern;
        pair = part < syntax->pattern_count
            && (syntax->patterns[part].kind == SOL_PATTERN_BINDING
                || syntax->patterns[part].kind == SOL_PATTERN_WILDCARD);
    }
    pair = pair && children == 2;
    bool pattern_valid = element.kind != SOL_TYPE_ERROR;
    if (element.kind != SOL_TYPE_ERROR && (map ? !pair : !simple)) {
        sol_type_error(checker, "SOL-TYPE-037", pattern->span,
            map ? "an entry of a map is named '(key, value)'; either name may be '_'"
                : "an element of a list or a range is named by one name or '_'");
        pattern_valid = false;
    }
    if (pattern_valid) {
        pattern_valid = sol_type_pattern(checker, pattern_id, element, 0);
    } else {
        sol_type_pattern_poison(checker, pattern_id, 0);
    }

    SolTypeLoopFrame outer_frame = {0};
    bool framed = loop && checker->loop_overflow == 0 && checker->loop_count < 256;
    if (framed) {
        checker->loops[checker->loop_count++] = (SolTypeLoopFrame){0};
    } else if (loop) {
        ++checker->loop_overflow;
        sol_type_error(checker, "SOL-TYPE-007", expression->span,
            "nested loops exceed the limit of 256");
    } else if (checker->loop_count != 0) {
        /* `break` and `continue` in a quantifier's body do not parse, so
           nothing it holds can reach the loop around it. */
        outer_frame = checker->loops[checker->loop_count - 1];
    }
    const char *enclosing_context = checker->pure_context;
    if (!loop) checker->pure_context = "the body of a quantifier";
    SolType expected_body = loop ? (SolType){.kind = SOL_TYPE_UNKNOWN}
        : kind == SOL_ITERATION_SUM ? (SolType){.kind = SOL_TYPE_INT64}
        : (SolType){.kind = SOL_TYPE_BOOL};
    SolType body = sol_type_expression_expected(
        checker, expression->as.iteration.body, expected_body);
    checker->pure_context = enclosing_context;
    if (framed) --checker->loop_count;
    else if (loop) --checker->loop_overflow;
    else if (checker->loop_count != 0) checker->loops[checker->loop_count - 1] = outer_frame;

    if (loop) {
        if (body.kind != SOL_TYPE_UNIT && body.kind != SOL_TYPE_NEVER
            && body.kind != SOL_TYPE_ERROR) {
            sol_type_error(checker, "SOL-TYPE-002",
                syntax->expressions[expression->as.iteration.body].span,
                "a for body must have type Unit");
        }
        return (SolType){.kind = SOL_TYPE_UNIT};
    }
    if (body.kind != expected_body.kind && body.kind != SOL_TYPE_ERROR) {
        sol_type_error(checker, "SOL-TYPE-037",
            syntax->expressions[expression->as.iteration.body].span,
            kind == SOL_ITERATION_SUM
                ? "the body of 'sum' is the Int64 value to add for each element"
                : "the body of 'all', 'any' and 'count' is a condition of type Bool");
    }
    return kind == SOL_ITERATION_ALL || kind == SOL_ITERATION_ANY
        ? (SolType){.kind = SOL_TYPE_BOOL} : (SolType){.kind = SOL_TYPE_INT64};
}

static SolType sol_type_expression_contextual(
    SolTypeChecker *checker, SolExprId expression_id
) {
    if (expression_id >= checker->syntax->expression_count) {
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (checker->states[expression_id] == 2) {
        return checker->types->expressions[expression_id];
    }
    if (checker->states[expression_id] == 1) {
        sol_type_malformed(checker);
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (checker->depth >= 256) {
        if (!checker->depth_reported) {
            sol_type_error(
                checker,
                "SOL-TYPE-007",
                checker->syntax->expressions[expression_id].span,
                "expression structure exceeds the type-checking limit of 256"
            );
            checker->depth_reported = true;
        }
        return (SolType){.kind = SOL_TYPE_ERROR};
    }

    checker->states[expression_id] = 1;
    ++checker->depth;
    const SolExpr *expression = &checker->syntax->expressions[expression_id];
    SolType type = {.kind = SOL_TYPE_UNKNOWN};
    switch (expression->kind) {
        case SOL_EXPR_ERROR:
            type = (SolType){.kind = SOL_TYPE_ERROR};
            break;
        case SOL_EXPR_INTEGER: {
            int64_t value;
            const SolExpr *negation = checker->negation == SOL_AST_NONE ? NULL
                : &checker->syntax->expressions[checker->negation];
            if (!sol_integer_literal_value(checker->source, expression->span, &value)
                && (negation == NULL || negation->as.unary.operand != expression_id
                    || !sol_negated_integer_literal_value(checker->source,
                        negation->span, expression->span, &value))) {
                sol_type_error(checker, "SOL-TYPE-029", expression->span,
                    "integer literal is out of range for Int64");
            }
            type = (SolType){.kind = SOL_TYPE_INT64};
            break;
        }
        case SOL_EXPR_STRING:
            type = (SolType){.kind = SOL_TYPE_TEXT};
            break;
        case SOL_EXPR_BOOL:
            type = (SolType){.kind = SOL_TYPE_BOOL};
            break;
        case SOL_EXPR_UNIT:
            type = (SolType){.kind = SOL_TYPE_UNIT};
            break;
        case SOL_EXPR_PATH: {
            SolResolution resolution = checker->hir->resolutions[expression_id];
            if (resolution.kind == SOL_RESOLUTION_REFINEMENT_SELF) {
                if (resolution.target >= checker->types->representation_count
                    || checker->syntax->items[resolution.target].kind != SOL_ITEM_TYPE) {
                    sol_type_malformed(checker);
                    type = (SolType){.kind = SOL_TYPE_ERROR};
                } else {
                    const SolTypeRepresentation *representation = sol_type_representation(
                        checker->types, resolution.target
                    );
                    if (representation == NULL) {
                        sol_type_malformed(checker);
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else {
                        type = representation->representation;
                    }
                }
            } else if (resolution.kind == SOL_RESOLUTION_LOCAL
                && resolution.target < checker->types->local_count) {
                type = checker->types->locals[resolution.target];
            } else if (resolution.kind == SOL_RESOLUTION_DEFINITION
                && resolution.target < checker->types->definition_count) {
                bool function
                    = checker->syntax->items[resolution.target].kind == SOL_ITEM_FUNCTION;
                if (function && expression_id != checker->callee_path
                    && (sol_type_overloaded(checker, resolution.target)
                        || checker->syntax->items[resolution.target].body
                            == SOL_AST_NONE)) {
                    sol_type_error(checker, "SOL-TYPE-034", expression->span,
                        "this function of the standard prelude is not a value: "
                        "it can only be called");
                    type = (SolType){.kind = SOL_TYPE_ERROR};
                    break;
                }
                type = function
                    ? (SolType){
                        .kind = SOL_TYPE_FUNCTION,
                        .definition = resolution.target,
                    }
                    : checker->types->definitions[resolution.target];
            }
            break;
        }
        case SOL_EXPR_UNARY: {
            SolExprId enclosing_negation = checker->negation;
            checker->negation = expression->as.unary.operator_kind == SOL_TOKEN_MINUS
                ? expression_id : SOL_AST_NONE;
            SolType operand = sol_type_expression(checker, expression->as.unary.operand);
            checker->negation = enclosing_negation;
            SolType expected = expression->as.unary.operator_kind == SOL_TOKEN_BANG
                ? (SolType){.kind = SOL_TYPE_BOOL}
                : (SolType){.kind = SOL_TYPE_INT64};
            if (!sol_type_equal(operand, expected)) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-002",
                    expression->span,
                    "invalid operand type for unary operator"
                );
            }
            type = expected;
            break;
        }
        case SOL_EXPR_BINARY: {
            SolTokenKind operator_kind = expression->as.binary.operator_kind;
            if (operator_kind == SOL_TOKEN_LEFT_BRACKET) {
                type = sol_type_index(checker, expression);
                break;
            }
            bool logical = operator_kind == SOL_TOKEN_AMP_AMP
                || operator_kind == SOL_TOKEN_PIPE_PIPE;
            bool equality = operator_kind == SOL_TOKEN_EQUAL_EQUAL
                || operator_kind == SOL_TOKEN_BANG_EQUAL;
            bool comparison = operator_kind == SOL_TOKEN_LESS
                || operator_kind == SOL_TOKEN_LESS_EQUAL
                || operator_kind == SOL_TOKEN_GREATER
                || operator_kind == SOL_TOKEN_GREATER_EQUAL;
            SolType expected = logical
                ? (SolType){.kind = SOL_TYPE_BOOL}
                : (SolType){.kind = SOL_TYPE_INT64};
            /* Each operand of a comparison is the other's expected type; the
               one whose type does not depend on context is checked first. */
            /* The same holds for `+`, which joins two values of one type. */
            bool paired = equality || operator_kind == SOL_TOKEN_PLUS;
            bool left_contextual = paired && sol_type_expression_needs_context(
                checker, expression->as.binary.left, 0
            );
            bool right_contextual = paired && sol_type_expression_needs_context(
                checker, expression->as.binary.right, 0
            );
            SolType left;
            SolType right;
            if (left_contextual && !right_contextual) {
                right = sol_type_expression(checker, expression->as.binary.right);
                left = sol_type_expression_expected(
                    checker, expression->as.binary.left, right
                );
            } else {
                left = sol_type_expression(checker, expression->as.binary.left);
                right = right_contextual
                    ? sol_type_expression_expected(
                        checker, expression->as.binary.right, left
                    )
                    : sol_type_expression(checker, expression->as.binary.right);
            }
            bool equal_types = sol_type_equal(left, right);
            /* `+` also joins two texts, and the ordering operators also
               compare two texts. */
            bool textual = (comparison || operator_kind == SOL_TOKEN_PLUS)
                && left.kind == SOL_TYPE_TEXT && right.kind == SOL_TYPE_TEXT;
            /* `+` also joins two lists of one element type. */
            textual = textual || (operator_kind == SOL_TOKEN_PLUS && equal_types
                && sol_type_joinable(checker, left));
            if (textual) expected = left;
            if ((equality && !equal_types)
                || (!equality
                    && (!sol_type_equal(left, expected) || !sol_type_equal(right, expected)))) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-002",
                    expression->span,
                    "invalid operand types for binary operator"
                );
            } else if (equality && equal_types
                && left.kind != SOL_TYPE_ERROR && left.kind != SOL_TYPE_UNKNOWN
                && !sol_type_equality_supported(checker, left)
                && !checker->allocation_failed && !checker->malformed) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-027",
                    expression->span,
                    "equality is unavailable for values containing runtime-only identity"
                );
            }
            type = logical || equality || comparison
                ? (SolType){.kind = SOL_TYPE_BOOL}
                : textual ? left : (SolType){.kind = SOL_TYPE_INT64};
            break;
        }
        case SOL_EXPR_CALL: {
            /* Only the call a `try` is written before is covered by it. */
            SolExprId covering_try = checker->try_call == expression_id
                ? checker->try_expression : SOL_AST_NONE;
            checker->try_call = SOL_AST_NONE;
            type = sol_type_call(checker, expression_id, expression);
            sol_type_record_failure_site(checker, expression_id, covering_try);
            if (covering_try == SOL_AST_NONE) {
                /* A failing call without `try` is reported when the sites are
                   settled; until it is marked, its function's errors are in
                   doubt. */
                SolTypeList known = {0};
                SolDefList pending = {0};
                sol_type_call_failure(checker, expression_id, false, &known, &pending);
                if (known.count != 0 || sol_type_call_doubted(checker, expression_id)) {
                    sol_type_failure_doubted(checker);
                }
                sol_type_list_free(&known);
            }
            break;
        }
        case SOL_EXPR_TRY:
            type = sol_type_try(checker, expression_id, expression);
            break;
        case SOL_EXPR_TUPLE:
            type = sol_type_tuple_expression(checker, expression);
            break;
        case SOL_EXPR_TYPE_APPLICATION:
            type = sol_type_expression_application(checker, expression);
            break;
        case SOL_EXPR_FIELD:
            {
                SolType base = sol_type_expression(checker, expression->as.field.base);
                const SolTypeApplication *base_application = sol_type_application(
                    checker->types, base);
                size_t ordinal = SOL_AST_NONE;
                bool numeric = sol_type_field_ordinal(
                    checker, expression->as.field.name, &ordinal);
                if (base_application != NULL
                    && base_application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE) {
                    const SolType *elements = NULL;
                    size_t count = 0;
                    if (!numeric || !sol_type_application_arguments(
                            checker->types, base, &elements, &count)) {
                        sol_type_error(checker, "SOL-TYPE-021", expression->as.field.name,
                            "tuple fields require a canonical numeric index");
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else if (ordinal >= count) {
                        sol_type_error(checker, "SOL-TYPE-021", expression->as.field.name,
                            "tuple projection index is out of range");
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else {
                        checker->types->tuple_projections[expression_id] = ordinal;
                        type = elements[ordinal];
                    }
                    break;
                }
                SolDefId base_definition = sol_type_nominal_definition(checker, base);
                if (base_definition < checker->syntax->item_count
                    && checker->syntax->items[base_definition].kind == SOL_ITEM_RECORD) {
                    if (numeric) {
                        sol_type_error(checker, "SOL-TYPE-021", expression->as.field.name,
                            "record fields cannot use numeric tuple indices");
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                        break;
                    }
                    SolFieldId field = sol_type_find_field(
                        checker,
                        base_definition,
                        expression->as.field.name
                    );
                    if (field == SOL_AST_NONE) {
                        SolDefId trait;
                        SolDefId implementation;
                        SolTraitMethodId method = sol_type_resolve_method(
                            checker, base, expression->as.field.name,
                            &trait, &implementation
                        );
                        if (method == SOL_AST_NONE) {
                            sol_type_error(checker, "SOL-TYPE-021",
                                expression->as.field.name,
                                "no trait method candidate for receiver type");
                            type = (SolType){.kind = SOL_TYPE_ERROR};
                        } else {
                            type = (SolType){SOL_TYPE_TRAIT_METHOD, method};
                        }
                    } else {
                        checker->types->field_resolutions[expression_id] = field;
                        type = sol_type_member_template(
                            checker,
                            base,
                            sol_type_from_id(checker, checker->syntax->fields[field].type)
                        );
                    }
                } else if (base_definition < checker->syntax->item_count
                    && checker->syntax->items[base_definition].kind == SOL_ITEM_ENUM) {
                    bool enum_head = sol_type_expression_is_definition_head(
                        checker, expression->as.field.base, base_definition
                    );
                    if (!enum_head) {
                        SolDefId trait;
                        SolDefId implementation;
                        SolTraitMethodId method = sol_type_resolve_method(
                            checker, base, expression->as.field.name,
                            &trait, &implementation
                        );
                        if (method == SOL_AST_NONE) {
                            sol_type_error(checker, "SOL-TYPE-021",
                                expression->as.field.name,
                                "no trait method candidate for receiver type");
                            type = (SolType){.kind = SOL_TYPE_ERROR};
                        } else {
                            type = (SolType){SOL_TYPE_TRAIT_METHOD, method};
                        }
                        break;
                    }
                    SolVariantId variant = sol_type_find_variant(
                        checker,
                        base_definition,
                        expression->as.field.name
                    );
                    if (variant == SOL_AST_NONE) {
                        sol_type_error(
                            checker,
                            "SOL-TYPE-014",
                            expression->as.field.name,
                            "enum type has no variant with this name"
                        );
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else if (checker->syntax->variants[variant].first_field == SOL_AST_NONE) {
                        checker->types->variant_resolutions[expression_id] = variant;
                        SolTypeArgumentInference inference;
                        if (!sol_type_inference_begin(checker, base, &inference)) {
                            type = (SolType){.kind = SOL_TYPE_ERROR};
                        } else if (inference.arguments != NULL) {
                            type = sol_type_inference_finish(
                                checker, &inference, expression->span);
                            checker->types->expressions[expression->as.field.base] = type;
                        } else {
                            type = base;
                        }
                    } else {
                        checker->types->variant_resolutions[expression_id] = variant;
                        type = sol_type_intern_variant_constructor(
                            checker,
                            variant,
                            base
                        );
                    }
                } else if (base.kind == SOL_TYPE_NOMINAL
                    && base.definition < checker->syntax->item_count
                    && checker->syntax->items[base.definition].kind == SOL_ITEM_CAPABILITY) {
                    SolCapabilityMemberId member = sol_type_find_capability_member(
                        checker,
                        base.definition,
                        expression->as.field.name
                    );
                    if (member == SOL_AST_NONE) {
                        sol_type_error(
                            checker,
                            "SOL-TYPE-015",
                            expression->as.field.name,
                            "capability has no operation with this name"
                        );
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else {
                        type = (SolType){
                            .kind = SOL_TYPE_CAPABILITY_OPERATION,
                            .definition = member,
                        };
                    }
                } else if (base.kind != SOL_TYPE_UNKNOWN && base.kind != SOL_TYPE_ERROR) {
                    SolDefId trait;
                    SolDefId implementation;
                    SolTraitMethodId method = sol_type_resolve_method(
                        checker, base, expression->as.field.name, &trait, &implementation
                    );
                    /* `.value` reads the underlying value of a distinct or
                       refined value, unless the type has a trait method of
                       that name. */
                    const SolTypeRepresentation *underlying
                        = method != SOL_AST_NONE || base_definition == SOL_AST_NONE
                            || base_definition >= checker->syntax->item_count
                            || checker->syntax->items[base_definition].kind != SOL_ITEM_TYPE
                            || !sol_type_span_text_equal(checker->source,
                                expression->as.field.name, "value")
                        ? NULL : sol_type_representation(checker->types, base_definition);
                    if (underlying != NULL) {
                        checker->types->value_projections[expression_id] = true;
                        type = base.kind == SOL_TYPE_APPLICATION
                            ? sol_type_member_template(
                                checker, base, underlying->representation)
                            : underlying->representation;
                        break;
                    }
                    if (method == SOL_AST_NONE) {
                        sol_type_error(checker, "SOL-TYPE-021", expression->span,
                            "no trait method candidate for receiver type");
                        type = (SolType){.kind = SOL_TYPE_ERROR};
                    } else {
                        type = (SolType){SOL_TYPE_TRAIT_METHOD, method};
                    }
                }
            }
            break;
        case SOL_EXPR_RECORD:
            type = sol_type_record(checker, expression);
            break;
        case SOL_EXPR_RECORD_UPDATE:
            type = sol_type_record_update(checker, expression);
            break;
        case SOL_EXPR_IF: {
            SolType condition = sol_type_expression(checker, expression->as.if_expr.condition);
            if (!sol_type_equal(condition, (SolType){.kind = SOL_TYPE_BOOL})) {
                sol_type_error(
                    checker,
                    "SOL-TYPE-003",
                    checker->syntax->expressions[expression->as.if_expr.condition].span,
                    "if condition must have type Bool"
                );
            }
            /* When nothing is expected of the `if`, each branch is expected
               to have the other's type; the one whose type does not depend on
               context is checked first. */
            SolType branch_expected = checker->contextual_expected;
            SolExprId first_branch = expression->as.if_expr.then_branch;
            SolExprId second_branch = expression->as.if_expr.else_branch;
            bool swapped = branch_expected.kind == SOL_TYPE_UNKNOWN
                && sol_type_expression_needs_context(checker, first_branch, 0)
                && !sol_type_expression_needs_context(checker, second_branch, 0);
            if (swapped) {
                first_branch = expression->as.if_expr.else_branch;
                second_branch = expression->as.if_expr.then_branch;
            }
            SolType first_type = sol_type_expression_expected(
                checker, first_branch, branch_expected);
            if (branch_expected.kind == SOL_TYPE_UNKNOWN
                && first_type.kind != SOL_TYPE_NEVER && first_type.kind != SOL_TYPE_ERROR) {
                branch_expected = first_type;
            }
            SolType second_type = sol_type_expression_expected(
                checker, second_branch, branch_expected);
            SolType then_type = swapped ? second_type : first_type;
            SolType else_type = swapped ? first_type : second_type;
            if (then_type.kind == SOL_TYPE_NEVER) {
                type = else_type;
            } else if (else_type.kind == SOL_TYPE_NEVER) {
                type = then_type;
            } else if (!sol_type_equal(then_type, else_type)) {
                SolSpan else_span
                    = checker->syntax->expressions[expression->as.if_expr.else_branch].span;
                sol_type_error(
                    checker,
                    "SOL-TYPE-008",
                    expression->span,
                    else_span.start == else_span.end
                        ? "an 'if' without 'else' cannot produce a value; "
                            "add an 'else' branch or end its block with ()"
                        : "if branches must produce the same type"
                );
                type = (SolType){.kind = SOL_TYPE_ERROR};
            } else {
                type = then_type.kind == SOL_TYPE_UNKNOWN ? else_type : then_type;
            }
            break;
        }
        case SOL_EXPR_MATCH:
            type = sol_type_match(checker, expression);
            break;
        case SOL_EXPR_BLOCK:
            type = sol_type_block(checker, expression);
            break;
        case SOL_EXPR_HANDLE:
            type = sol_type_handle(checker, expression_id, expression);
            break;
        case SOL_EXPR_COLLECTION:
            type = sol_type_collection(checker, expression);
            break;
        case SOL_EXPR_ITERATION:
            type = sol_type_iteration(checker, expression);
            break;
        case SOL_EXPR_RESULT:
            if (!checker->in_contract || checker->contract_kind != SOL_CONTRACT_ENSURES) {
                sol_type_error(
                    checker,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "result is unavailable in this contract condition"
                );
                type = (SolType){.kind = SOL_TYPE_ERROR};
            } else if (checker->in_old) {
                sol_type_error(
                    checker,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "old(result) is not a valid entry-state snapshot"
                );
                type = (SolType){.kind = SOL_TYPE_ERROR};
            } else {
                type = checker->contract_result;
            }
            break;
        case SOL_EXPR_OLD: {
            if (!checker->in_contract || checker->contract_kind != SOL_CONTRACT_ENSURES) {
                sol_type_error(
                    checker,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "old is only available in postconditions"
                );
            }
            if (checker->in_old) {
                sol_type_error(
                    checker,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "nested old expressions are not allowed"
                );
            }
            bool previous = checker->in_old;
            checker->in_old = true;
            type = sol_type_expression(checker, expression->as.old_expression);
            checker->in_old = previous;
            break;
        }
    }
    --checker->depth;
    checker->states[expression_id] = 2;
    checker->types->expressions[expression_id] = type;
    checker->types->expression_capability_origins[expression_id]
        = sol_type_expression_origin(checker, expression_id, type, true);
    checker->types->expression_operation_origins[expression_id]
        = sol_type_expression_origin(checker, expression_id, type, false);
    return type;
}

/*
 * The error of a `fails` guard line, `<error> when <condition>`: what would
 * follow `fail`. It is pure, reads the state `requires` sees, and has one of
 * the error types of its function. A function without an effects clause
 * gains the type, as it does from a `fail` in its body.
 */
static void sol_type_fails_guard(
    SolTypeChecker *checker, const SolContractCondition *condition
) {
    SolFailureOwner owner = sol_type_failure_owner(checker);
    SolType expected = {.kind = SOL_TYPE_UNKNOWN};
    if (owner.kind == SOL_FAILURE_OWNER_FUNCTION
        && !sol_type_failure_owner_inferred(checker, owner)
        && checker->function_error_lists[owner.index].count == 1) {
        expected = checker->function_error_lists[owner.index].items[0];
    } else if (owner.kind == SOL_FAILURE_OWNER_MEMBER
        && checker->types->member_errors[owner.index].count == 1) {
        expected = checker->types->error_types[
            checker->types->member_errors[owner.index].offset];
    }
    checker->pure_context = "the error of a fails line";
    SolType error = sol_type_expression_expected(checker, condition->error, expected);
    checker->pure_context = NULL;
    if (error.kind == SOL_TYPE_ERROR || error.kind == SOL_TYPE_UNKNOWN
        || error.kind == SOL_TYPE_NEVER) return;
    SolSpan span = checker->syntax->expressions[condition->error].span;
    if (!sol_type_valid_error_type(checker, error)) {
        sol_type_error(checker, "SOL-FAIL-009", span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
    } else if (sol_type_failure_owner_inferred(checker, owner)) {
        sol_type_list_add(checker, &checker->function_error_lists[owner.index], error, NULL);
    } else if (!sol_type_failure_owner_declares(checker, owner, error)) {
        sol_type_error_named(checker, "SOL-FAIL-004", span,
            "the function does not declare this error: add fails<",
            error, "> to its effects");
    }
}

/*
 * The error a refined type names with `fails`: what `try Type(value)` fails
 * with when the predicate does not hold. It is pure and may read `self`.
 */
static void sol_type_refinement_error(
    SolTypeChecker *checker, SolDefId definition, const SolContractCondition *condition
) {
    checker->pure_context = "the error of a refined type";
    SolType error = sol_type_expression(checker, condition->error);
    checker->pure_context = NULL;
    if (error.kind == SOL_TYPE_ERROR || error.kind == SOL_TYPE_UNKNOWN
        || error.kind == SOL_TYPE_NEVER
        || definition >= checker->types->representation_count) return;
    if (!sol_type_valid_error_type(checker, error)) {
        sol_type_error(checker, "SOL-FAIL-009",
            checker->syntax->expressions[condition->error].span,
            "an error must be a concrete data value that can be copied: "
            "it cannot hold a function, a capability or a type parameter");
        return;
    }
    checker->types->representations[definition].error = error;
}

static void sol_type_contracts(
    SolTypeChecker *checker,
    SolContractClauseId clause_id,
    SolType result
) {
    size_t clause_count = 0;
    while (clause_id != SOL_AST_NONE) {
        if (clause_id >= checker->syntax->contract_clause_count
            || clause_count++ >= checker->syntax->contract_clause_count) {
            sol_type_malformed(checker);
            return;
        }
        const SolContractClause *clause
            = &checker->syntax->contract_clauses[clause_id];
        bool owner_is_type = clause->owner_kind == SOL_CONTRACT_OWNER_TYPE;
        SolContractConditionId condition_id = clause->first_condition;
        size_t condition_count = 0;
        while (condition_id != SOL_AST_NONE) {
            if (condition_id >= checker->syntax->contract_condition_count
                || condition_count++ >= checker->syntax->contract_condition_count) {
                sol_type_malformed(checker);
                return;
            }
            const SolContractCondition *condition
                = &checker->syntax->contract_conditions[condition_id];
            checker->in_contract = true;
            checker->in_old = false;
            checker->contract_kind = clause->kind;
            checker->contract_result = result;
            checker->expected_return = result;
            memset(
                checker->states,
                0,
                checker->syntax->expression_count * sizeof(*checker->states)
            );
            if (condition->error != SOL_AST_NONE && owner_is_type) {
                sol_type_refinement_error(checker, clause->owner, condition);
            } else if (condition->error != SOL_AST_NONE) {
                sol_type_fails_guard(checker, condition);
            }
            /* A `fails` line without `when` has no predicate. */
            bool measure = clause->kind == SOL_CONTRACT_DECREASES;
            checker->pure_context = owner_is_type ? "a refinement predicate"
                : measure ? "a recursion measure" : "a contract predicate";
            SolType predicate = condition->expression == SOL_AST_NONE
                ? (SolType){.kind = SOL_TYPE_BOOL}
                : sol_type_expression(checker, condition->expression);
            checker->pure_context = NULL;
            if (measure) {
                if (predicate.kind != SOL_TYPE_INT64 && predicate.kind != SOL_TYPE_ERROR) {
                    sol_type_error(
                        checker,
                        "SOL-CONTRACT-001",
                        checker->syntax->expressions[condition->expression].span,
                        "decreases expression must have type Int64"
                    );
                }
            } else if (predicate.kind != SOL_TYPE_BOOL && predicate.kind != SOL_TYPE_ERROR) {
                sol_type_error(
                    checker,
                    "SOL-CONTRACT-001",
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

static bool sol_type_method_signature_equal(
    SolTypeChecker *checker,
    const SolTraitMethod *requirement,
    const SolTraitMethod *method,
    SolType target
) {
    SolParameterId left = requirement->first_parameter;
    SolParameterId right = method->first_parameter;
    while (left != SOL_AST_NONE && right != SOL_AST_NONE) {
        const SolParameter *left_parameter = &checker->syntax->parameters[left];
        const SolParameter *right_parameter = &checker->syntax->parameters[right];
        SolType left_type = sol_type_replace_self(
            checker, sol_type_from_id(checker, left_parameter->type_id), target
        );
        SolType right_type = sol_type_replace_self(
            checker, sol_type_from_id(checker, right_parameter->type_id), target
        );
        if (left_parameter->access != right_parameter->access
            || !sol_type_exact_equal(left_type, right_type)) return false;
        left = left_parameter->next;
        right = right_parameter->next;
    }
    SolType left_result = sol_type_replace_self(
        checker, sol_type_from_id(checker, requirement->return_type_id), target
    );
    SolType right_result = sol_type_replace_self(
        checker, sol_type_from_id(checker, method->return_type_id), target
    );
    return left == SOL_AST_NONE && right == SOL_AST_NONE
        && sol_type_exact_equal(left_result, right_result);
}

static void sol_type_validate_traits(SolTypeChecker *checker) {
    for (SolDefId item = 0; item < checker->syntax->item_count; ++item) {
        const SolSyntaxItem *entry = &checker->syntax->items[item];
        if (entry->kind != SOL_ITEM_TRAIT && entry->kind != SOL_ITEM_IMPLEMENTATION) continue;
        SolTraitMethodId method = entry->first_trait_method;
        while (method != SOL_AST_NONE) {
            const SolTraitMethod *current = &checker->syntax->trait_methods[method];
            SolParameterId receiver = current->first_parameter;
            bool valid_receiver = receiver != SOL_AST_NONE
                && sol_type_span_equal(
                    checker->source, checker->syntax->parameters[receiver].name, "self"
                )
                && sol_type_from_id(
                    checker, checker->syntax->parameters[receiver].type_id
                ).kind == SOL_TYPE_SELF;
            if (!valid_receiver) {
                sol_type_error(checker, "SOL-TYPE-021", current->span,
                    "trait methods require first parameter 'self: Self'");
            }
            for (SolTraitMethodId previous = entry->first_trait_method;
                previous != method;
                previous = checker->syntax->trait_methods[previous].next) {
                if (sol_type_name_equal(
                    checker->source,
                    checker->syntax->trait_methods[previous].name,
                    current->name
                )) {
                    sol_type_error(checker, "SOL-TYPE-023", current->name,
                        "method is declared more than once");
                    break;
                }
            }
            method = current->next;
        }
        if (entry->kind != SOL_ITEM_IMPLEMENTATION) continue;
        SolResolution trait_resolution = checker->hir->trait_resolutions[item];
        if (trait_resolution.kind != SOL_RESOLUTION_DEFINITION) continue;
        SolDefId trait = trait_resolution.target;
        SolType target = checker->types->implementation_targets[item];
        for (SolDefId previous = 0; previous < item; ++previous) {
            if (checker->syntax->items[previous].kind == SOL_ITEM_IMPLEMENTATION
                && checker->hir->trait_resolutions[previous].kind
                    == SOL_RESOLUTION_DEFINITION
                && checker->hir->trait_resolutions[previous].target == trait
                && sol_type_exact_equal(
                    checker->types->implementation_targets[previous], target
                )) {
                sol_type_error(checker, "SOL-TYPE-023", entry->span,
                    "duplicate coherent implementation for trait and target");
            }
        }
        SolTraitMethodId requirement = checker->syntax->items[trait].first_trait_method;
        while (requirement != SOL_AST_NONE) {
            const SolTraitMethod *required = &checker->syntax->trait_methods[requirement];
            SolTraitMethodId found = sol_type_find_trait_method(checker, item, required->name);
            if (found == SOL_AST_NONE) {
                sol_type_error(checker, "SOL-TYPE-023", entry->span,
                    "implementation is missing a required trait method");
            } else if (!sol_type_method_signature_equal(
                checker, required, &checker->syntax->trait_methods[found], target
            )) {
                sol_type_error(checker, "SOL-TYPE-023",
                    checker->syntax->trait_methods[found].span,
                    "implementation method signature does not match its requirement");
            }
            requirement = required->next;
        }
        method = entry->first_trait_method;
        while (method != SOL_AST_NONE) {
            if (sol_type_find_trait_method(
                checker, trait, checker->syntax->trait_methods[method].name
            ) == SOL_AST_NONE) {
                sol_type_error(checker, "SOL-TYPE-023",
                    checker->syntax->trait_methods[method].name,
                    "implementation declares a method not present in the trait");
            }
            method = checker->syntax->trait_methods[method].next;
        }
    }
    /* Signature comparison above resolves result types only for methods that
       take part in an implementation.  Resolve the rest so a trait without an
       implementation still reaches IR lowering with declared result types. */
    for (SolDefId item = 0; item < checker->syntax->item_count; ++item) {
        const SolSyntaxItem *entry = &checker->syntax->items[item];
        if (entry->kind != SOL_ITEM_TRAIT && entry->kind != SOL_ITEM_IMPLEMENTATION) continue;
        SolTraitMethodId method = entry->first_trait_method;
        while (method != SOL_AST_NONE) {
            (void)sol_type_from_id(
                checker, checker->syntax->trait_methods[method].return_type_id);
            method = checker->syntax->trait_methods[method].next;
        }
    }
}

/* Allocates the failure tables and records every declared error set. */
static bool sol_type_failure_prepare(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolTypeTable *types = checker->types;
    size_t item_count = syntax->item_count;
    if (!sol_resource_charge_arena(item_count) || !sol_resource_charge_arena(item_count)
        || !sol_resource_charge_arena(syntax->capability_member_count)
        || !sol_resource_charge_arena(syntax->trait_method_count)
        || !sol_resource_charge_arena(syntax->expression_count)
        || !sol_resource_charge_arena(syntax->pattern_count)
        || !sol_resource_charge_arena(syntax->pattern_count)) return false;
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

static void sol_type_declared_failures(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolTypeTable *types = checker->types;
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        if (item->kind != SOL_ITEM_FUNCTION) {
            checker->function_error_states[index] = SOL_FUNCTION_ERRORS_KNOWN;
            continue;
        }
        checker->current_definition = index;
        sol_type_declared_errors(
            checker, item->first_effect, &checker->function_error_lists[index]);
        if (item->has_effect_clause) {
            checker->function_error_states[index] = SOL_FUNCTION_ERRORS_KNOWN;
        }
    }
    SolTypeList declared = {0};
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        declared.count = 0;
        checker->current_definition = syntax->capability_members[member_id].owner_item;
        sol_type_declared_errors(
            checker, syntax->capability_members[member_id].first_effect, &declared);
        types->member_errors[member_id]
            = sol_type_store_errors(checker, declared.items, declared.count);
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        declared.count = 0;
        checker->current_definition = syntax->trait_methods[method_id].owner_item;
        sol_type_declared_errors(
            checker, syntax->trait_methods[method_id].first_effect, &declared);
        types->trait_method_errors[method_id]
            = sol_type_store_errors(checker, declared.items, declared.count);
    }
    sol_type_list_free(&declared);
}

static void sol_type_failure_release(SolTypeChecker *checker) {
    for (size_t index = 0;
        checker->function_error_lists != NULL && index < checker->syntax->item_count;
        ++index) {
        sol_type_list_free(&checker->function_error_lists[index]);
    }
    free(checker->function_error_lists);
    free(checker->function_error_states);
    free(checker->function_error_doubts);
    free(checker->failure_edges);
    free(checker->failure_sites);
}

/* Resolves and checks the error patterns of a callable's `fails` clauses
   against the errors it can fail with. */
static void sol_type_fails_clauses(
    SolTypeChecker *checker,
    SolContractClauseId clause_id,
    const SolType *errors,
    size_t error_count
) {
    size_t clauses = 0;
    while (clause_id != SOL_AST_NONE && clause_id < checker->syntax->contract_clause_count
        && clauses++ < checker->syntax->contract_clause_count) {
        const SolContractClause *clause = &checker->syntax->contract_clauses[clause_id];
        size_t conditions = 0;
        for (SolContractConditionId condition_id = clause->first_condition;
            clause->kind == SOL_CONTRACT_FAILS && condition_id != SOL_AST_NONE
                && condition_id < checker->syntax->contract_condition_count
                && conditions++ < checker->syntax->contract_condition_count;
            condition_id = checker->syntax->contract_conditions[condition_id].next) {
            SolPatternId pattern
                = checker->syntax->contract_conditions[condition_id].pattern;
            /* A guard line has an error expression instead, checked with the
               other contract expressions. */
            if (checker->syntax->contract_conditions[condition_id].error != SOL_AST_NONE) {
                continue;
            }
            if (pattern >= checker->syntax->pattern_count) {
                sol_type_malformed(checker);
                return;
            }
            if (error_count == 0) {
                sol_type_error(checker, "SOL-FAIL-007",
                    checker->syntax->patterns[pattern].span,
                    "this function cannot fail: its effects declare no fails<...>");
                sol_type_pattern_poison(checker, pattern, 0);
            } else {
                sol_type_error_pattern(checker, pattern, errors, error_count, false,
                    (SolType){.kind = SOL_TYPE_UNKNOWN}, NULL);
            }
        }
        clause_id = clause->next;
    }
}

/* Appends the spellings of a set of error types to a message. */
static void sol_type_spell_errors(
    const SolTypeChecker *checker, const SolTypeList *errors, char *buffer, size_t size
) {
    size_t length = 0;
    buffer[0] = '\0';
    for (size_t index = 0; index < errors->count && length + 1 < size; ++index) {
        if (index != 0) {
            length += (size_t)snprintf(buffer + length, size - length, ", ");
            if (length + 1 >= size) break;
        }
        sol_type_spell(checker, errors->items[index], buffer + length, size - length, 0);
        length += strlen(buffer + length);
    }
}

/*
 * Runs once every body has been checked: completes the inferred errors of
 * recursive functions, stores every function's errors, and applies the rules
 * for `try` to each call.
 */
static void sol_type_settle_failures(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolTypeTable *types = checker->types;
    /* errors(from) includes errors(to) for every recorded dependency. */
    bool changed = checker->failure_edge_count != 0;
    while (changed && !checker->allocation_failed) {
        changed = false;
        for (size_t index = 0; index < checker->failure_edge_count; ++index) {
            SolFailureEdge edge = checker->failure_edges[index];
            const SolTypeList *source = &checker->function_error_lists[edge.to];
            for (size_t error = 0; error < source->count; ++error) {
                bool added = false;
                if (!sol_type_list_add(checker, &checker->function_error_lists[edge.from],
                        source->items[error], &added)) break;
                changed = changed || added;
            }
        }
    }
    for (size_t index = 0; index < syntax->item_count; ++index) {
        checker->function_error_states[index] = SOL_FUNCTION_ERRORS_KNOWN;
        const SolTypeList *errors = &checker->function_error_lists[index];
        types->function_errors[index]
            = sol_type_store_errors(checker, errors->items, errors->count);
    }
    for (size_t index = 0; index < checker->failure_site_count; ++index) {
        const SolFailureSite *site = &checker->failure_sites[index];
        const SolExpr *call = &syntax->expressions[site->call];
        SolTypeList known = {0};
        SolDefList pending = {0};
        sol_type_call_failure(checker, site->call,
            site->try_expression != SOL_AST_NONE, &known, &pending);
        types->expression_errors[site->call]
            = sol_type_store_errors(checker, known.items, known.count);
        const SolExpr *try_expression = site->try_expression == SOL_AST_NONE
            ? NULL : &syntax->expressions[site->try_expression];
        char spelled[160];
        char message[400];
        sol_type_spell_errors(checker, &known, spelled, sizeof(spelled));
        if (sol_type_call_doubted(checker, site->call)) {
            /* Reported where the called function goes wrong. */
        } else if (known.count == 0) {
            if (try_expression != NULL) {
                /* A callback with an open effect row fails with whatever the
                   row stands for; that is the enclosing function's own row. */
                SolType callee = call->kind == SOL_EXPR_CALL
                    ? types->expressions[call->as.call.callee]
                    : (SolType){.kind = SOL_TYPE_ERROR};
                bool open_row = callee.kind == SOL_TYPE_FUNCTION_SIGNATURE
                    && callee.definition < types->function_type_count
                    && types->function_types[callee.definition].effect_parameter
                        != SOL_AST_NONE;
                sol_type_error(checker, "SOL-FAIL-002",
                    (SolSpan){try_expression->span.start, try_expression->span.start + 3},
                    open_row
                        ? "this call names no error type: what it can fail with is carried "
                            "by its effect-row parameter and propagates without 'try'"
                        : "this call cannot fail, so it must not be marked with 'try'");
            }
        } else if (site->owner.kind == SOL_FAILURE_OWNER_PURE) {
            snprintf(message, sizeof(message),
                "%s cannot fail, but this call can fail with %s",
                site->pure_context, spelled);
            sol_type_error(checker, "SOL-FAIL-008", call->span, message);
        } else if (try_expression == NULL) {
            snprintf(message, sizeof(message),
                "this call can fail with %s: mark it with 'try'", spelled);
            sol_type_error(checker, "SOL-FAIL-001", call->span, message);
        } else {
            if (!try_expression->as.try_expr.has_recover) {
                types->expression_errors[site->try_expression]
                    = types->expression_errors[site->call];
            }
            SolErrorSet propagated = types->expression_errors[site->try_expression];
            bool declared = site->owner.kind == SOL_FAILURE_OWNER_MEMBER
                || site->owner.kind == SOL_FAILURE_OWNER_TRAIT_METHOD
                || (site->owner.kind == SOL_FAILURE_OWNER_FUNCTION
                    && !sol_type_failure_owner_inferred(checker, site->owner));
            for (size_t error = 0; declared && error < propagated.count; ++error) {
                SolType type = types->error_types[propagated.offset + error];
                if (!sol_type_failure_owner_declares(checker, site->owner, type)) {
                    sol_type_error_named(checker, "SOL-FAIL-003", try_expression->span,
                        "this call's error propagates, but the enclosing function does "
                        "not declare it: add fails<", type,
                        "> to its effects, or recover from it");
                }
            }
        }
        sol_type_list_free(&known);
    }
    /* A `fails` clause describes the errors its function can fail with. */
    for (size_t index = 0; index < syntax->item_count; ++index) {
        if (syntax->items[index].kind != SOL_ITEM_FUNCTION) continue;
        const SolTypeList *errors = &checker->function_error_lists[index];
        checker->current_definition = index;
        checker->current_member = SOL_AST_NONE;
        checker->current_trait_method = SOL_AST_NONE;
        sol_type_fails_clauses(checker, syntax->items[index].first_contract,
            errors->items, errors->count);
    }
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        SolErrorSet errors = types->member_errors[member_id];
        checker->current_definition = syntax->capability_members[member_id].owner_item;
        checker->current_member = member_id;
        checker->current_trait_method = SOL_AST_NONE;
        sol_type_fails_clauses(checker, syntax->capability_members[member_id].first_contract,
            errors.count == 0 ? NULL : types->error_types + errors.offset, errors.count);
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const SolTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->first_contract == SOL_AST_NONE) continue;
        SolErrorSet errors = types->trait_method_errors[method_id];
        checker->current_definition = method->owner_item;
        checker->current_member = SOL_AST_NONE;
        checker->current_trait_method = method_id;
        sol_type_fails_clauses(checker, method->first_contract,
            errors.count == 0 ? NULL : types->error_types + errors.offset, errors.count);
    }
}

/*
 * The order in which function and test bodies are checked: a function whose
 * errors are inferred comes before the functions that mention it, so its
 * errors are known where it is called. Functions of a recursive group keep
 * their source order. Returns item indices, `*count` of them, or NULL.
 */
static SolDefId *sol_type_function_order(SolTypeChecker *checker, size_t *count) {
    const SolSyntaxTree *syntax = checker->syntax;
    const SolHirModule *hir = checker->hir;
    size_t item_count = syntax->item_count;
    *count = 0;
    SolDefId *order = item_count == 0 ? NULL : malloc(item_count * sizeof(*order));
    size_t *first = calloc(item_count + 1, sizeof(*first));
    unsigned char *state = item_count == 0 ? NULL : calloc(item_count, 1);
    SolDefId *stack = item_count == 0 ? NULL : malloc(item_count * sizeof(*stack));
    size_t *cursor = item_count == 0 ? NULL : malloc(item_count * sizeof(*cursor));
    SolDefId *targets = NULL;
    bool ready = first != NULL
        && (item_count == 0 || (order != NULL && state != NULL && stack != NULL
            && cursor != NULL));
    /* An edge runs from the owner of an expression to the function without
       an effects clause that the expression names. */
#define SOL_TYPE_ORDER_EDGE(expression, from, to) \
    (hir->resolutions[expression].kind == SOL_RESOLUTION_DEFINITION \
        && ((to) = hir->resolutions[expression].target) < item_count \
        && syntax->items[to].kind == SOL_ITEM_FUNCTION \
        && !syntax->items[to].has_effect_clause \
        && ((from) = hir->expression_owners[expression]) < item_count \
        && (from) != (to))
    size_t edge_count = 0;
    for (size_t index = 0; ready && index < syntax->expression_count; ++index) {
        SolDefId from;
        SolDefId to;
        if (SOL_TYPE_ORDER_EDGE(index, from, to)) {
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
        SolDefId from;
        SolDefId to;
        if (SOL_TYPE_ORDER_EDGE(index, from, to)) targets[cursor[from]++] = to;
    }
#undef SOL_TYPE_ORDER_EDGE
    for (size_t root = 0; ready && root < item_count; ++root) {
        if (state[root] != 0) continue;
        size_t depth = 0;
        stack[depth] = root;
        cursor[root] = first[root];
        state[root] = 1;
        for (;;) {
            SolDefId node = stack[depth];
            if (cursor[node] < first[node + 1]) {
                SolDefId next = targets[cursor[node]++];
                if (state[next] == 0) {
                    state[next] = 1;
                    cursor[next] = first[next];
                    stack[++depth] = next;
                }
                continue;
            }
            state[node] = 2;
            const SolSyntaxItem *item = &syntax->items[node];
            if ((item->kind == SOL_ITEM_FUNCTION || item->kind == SOL_ITEM_TEST)
                && item->body != SOL_AST_NONE) order[(*count)++] = node;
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
static void sol_type_function_body(SolTypeChecker *checker, SolDefId index) {
    const SolSyntaxItem *item = &checker->syntax->items[index];
    checker->current_definition = index;
    checker->current_member = SOL_AST_NONE;
    checker->current_trait_method = SOL_AST_NONE;
    checker->expected_return = checker->types->definitions[index];
    memset(checker->states, 0,
        checker->syntax->expression_count * sizeof(*checker->states));
    SolType body_type = sol_type_expression_expected(
        checker, item->body, checker->expected_return
    );
    if (item->result_authority_parameter != SOL_AST_NONE
        && body_type.kind != SOL_TYPE_NEVER
        && !sol_type_provenance_is_singleton(
            checker->types,
            checker->types->expression_capability_origins[item->body],
            item->result_authority_parameter
        )) {
        sol_type_error(
            checker,
            "SOL-AUTHORITY-001",
            item->span,
            "function result does not derive from the declared authority parameter"
        );
    }
    if (body_type.kind != SOL_TYPE_NEVER
        && !sol_type_assignable(
            checker,
            checker->expected_return,
            body_type,
            item->body
        )) {
        char message[160];
        snprintf(
            message,
            sizeof(message),
            item->kind == SOL_ITEM_TEST
                ? "test body type mismatch: expected %s, found %s"
                : "function body type mismatch: expected %s, found %s",
            sol_type_name(checker->expected_return),
            sol_type_name(body_type)
        );
        sol_type_error(checker, "SOL-TYPE-004", item->span, message);
    }
}

/*
 * Checks every function and test body, callee first, and leaves their
 * diagnostics in source order after those reported since `phase_start`
 * (the implementation method bodies, which are checked afterwards but
 * reported first).
 */
static void sol_type_function_bodies(SolTypeChecker *checker) {
    size_t item_count = checker->syntax->item_count;
    size_t order_count = 0;
    SolDefId *order = sol_type_function_order(checker, &order_count);
    size_t *starts = item_count == 0 ? NULL : calloc(item_count, sizeof(*starts));
    size_t *ends = item_count == 0 ? NULL : calloc(item_count, sizeof(*ends));
    if (item_count != 0 && (starts == NULL || ends == NULL)) {
        checker->allocation_failed = true;
        order_count = 0;
    }
    size_t phase_start = checker->diagnostics->count;
    for (size_t position = 0; position < order_count; ++position) {
        SolDefId index = order[position];
        if (!checker->syntax->items[index].has_effect_clause) {
            checker->function_error_states[index] = SOL_FUNCTION_ERRORS_INFERRING;
        }
        starts[index] = checker->diagnostics->count;
        sol_type_function_body(checker, index);
        ends[index] = checker->diagnostics->count;
        checker->function_error_states[index] = SOL_FUNCTION_ERRORS_KNOWN;
    }
    size_t phase_end = checker->diagnostics->count;
    if (phase_end > phase_start && order_count != 0) {
        SolDiagnostic *sorted = malloc((phase_end - phase_start) * sizeof(*sorted));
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
    SolDefId definition;
    uint64_t arguments;
    bool has_value;
} SolTypeValueFact;

typedef struct {
    SolTypeValueFact *items;
    size_t count;
    size_t capacity;
} SolTypeValueFacts;

static bool sol_type_declares_values(const SolTypeChecker *checker, SolDefId definition) {
    if (definition >= checker->syntax->item_count) return false;
    SolItemKind kind = checker->syntax->items[definition].kind;
    return kind == SOL_ITEM_RECORD || kind == SOL_ITEM_ENUM || kind == SOL_ITEM_TYPE;
}

/* The current answer for a definition under an argument mask; a fact met for
   the first time starts as "no value" and is settled by the iteration. */
static bool sol_type_value_fact(
    SolTypeChecker *checker, SolTypeValueFacts *facts, SolDefId definition, uint64_t arguments
) {
    for (size_t index = 0; index < facts->count; ++index) {
        if (facts->items[index].definition == definition
            && facts->items[index].arguments == arguments) {
            return facts->items[index].has_value;
        }
    }
    if (facts->count == facts->capacity) {
        size_t capacity = facts->capacity == 0 ? 64 : facts->capacity * 2;
        SolTypeValueFact *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(facts->items, capacity * sizeof(*grown));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return true;
        }
        facts->items = grown;
        facts->capacity = capacity;
    }
    facts->items[facts->count++] = (SolTypeValueFact){definition, arguments, false};
    return false;
}

static bool sol_type_has_value(
    SolTypeChecker *checker,
    SolTypeValueFacts *facts,
    SolType type,
    SolDefId owner,
    uint64_t owner_arguments,
    size_t depth
) {
    if (depth >= 64) return true;
    if (type.kind == SOL_TYPE_PARAMETER) {
        SolTypeParameterId parameter = checker->syntax->items[owner].first_type_parameter;
        for (size_t ordinal = 0; ordinal < 64 && parameter != SOL_AST_NONE
            && parameter < checker->syntax->type_parameter_count; ++ordinal) {
            if (parameter == type.definition) {
                return (owner_arguments >> ordinal & 1u) != 0;
            }
            parameter = checker->syntax->type_parameters[parameter].next;
        }
        return true;
    }
    if (type.kind == SOL_TYPE_NOMINAL) {
        return !sol_type_declares_values(checker, type.definition)
            || sol_type_value_fact(checker, facts, type.definition, UINT64_MAX);
    }
    if (type.kind != SOL_TYPE_APPLICATION) return true;
    const SolTypeApplication *application = sol_type_application(checker->types, type);
    const SolType *arguments = NULL;
    size_t count = 0;
    if (application == NULL || !sol_type_application_arguments(
            checker->types, type, &arguments, &count)) return true;
    bool tuple = application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE;
    uint64_t mask = UINT64_MAX;
    for (size_t index = 0; index < count; ++index) {
        if (sol_type_has_value(checker, facts, arguments[index], owner,
                owner_arguments, depth + 1)) continue;
        if (tuple) return false;
        if (index < 64) mask &= ~((uint64_t)1 << index);
    }
    return tuple || !sol_type_declares_values(checker, application->definition)
        || sol_type_value_fact(checker, facts, application->definition, mask);
}

static bool sol_type_fields_have_values(
    SolTypeChecker *checker, SolTypeValueFacts *facts, SolFieldId field,
    const SolTypeValueFact *fact
) {
    size_t traversed = 0;
    while (field != SOL_AST_NONE) {
        if (field >= checker->syntax->field_count
            || traversed++ >= checker->syntax->field_count) return true;
        SolType type = sol_type_from_id(checker, checker->syntax->fields[field].type);
        if (!sol_type_has_value(checker, facts, type, fact->definition,
                fact->arguments, 0)) return false;
        field = checker->syntax->fields[field].next;
    }
    return true;
}

static bool sol_type_definition_has_value(
    SolTypeChecker *checker, SolTypeValueFacts *facts, SolTypeValueFact fact
) {
    const SolSyntaxItem *item = &checker->syntax->items[fact.definition];
    if (item->kind == SOL_ITEM_RECORD) {
        return sol_type_fields_have_values(checker, facts, item->first_field, &fact);
    }
    if (item->kind == SOL_ITEM_TYPE) {
        const SolTypeRepresentation *representation
            = sol_type_representation(checker->types, fact.definition);
        return representation == NULL || sol_type_has_value(checker, facts,
            representation->representation, fact.definition, fact.arguments, 0);
    }
    SolVariantId variant = item->first_variant;
    size_t traversed = 0;
    while (variant != SOL_AST_NONE) {
        if (variant >= checker->syntax->variant_count
            || traversed++ >= checker->syntax->variant_count) return true;
        if (sol_type_fields_have_values(checker, facts,
                checker->syntax->variants[variant].first_field, &fact)) return true;
        variant = checker->syntax->variants[variant].next;
    }
    return item->first_variant == SOL_AST_NONE;
}

/* Whether a field in the list holds the definition, through any type. */
static bool sol_type_fields_reach(
    SolTypeChecker *checker, SolFieldId field, SolDefId target, unsigned char *expanded
) {
    for (size_t traversed = 0; field < checker->syntax->field_count
        && traversed < checker->syntax->field_count; ++traversed) {
        memset(expanded, 0, checker->syntax->item_count);
        if (sol_type_representation_reaches(checker,
                sol_type_from_id(checker, checker->syntax->fields[field].type),
                target, 0, expanded)) return true;
        field = checker->syntax->fields[field].next;
    }
    return false;
}

/* Rejects a record, or an enum with no base case, that contains itself. */
static void sol_type_reject_valueless_types(SolTypeChecker *checker) {
    const SolSyntaxTree *syntax = checker->syntax;
    SolTypeValueFacts facts = {0};
    for (SolDefId item = 0; item < syntax->item_count; ++item) {
        if (sol_type_declares_values(checker, item)) {
            sol_type_value_fact(checker, &facts, item, UINT64_MAX);
        }
    }
    /* Facts only ever change from "no value" to "has a value", and the facts
       one definition can ask for are bounded by its type parameters. */
    size_t limit = syntax->item_count * 16 + 1024;
    for (bool changed = true; changed && !checker->allocation_failed;) {
        changed = false;
        for (size_t index = 0; index < facts.count && facts.count <= limit; ++index) {
            if (facts.items[index].has_value) continue;
            bool has_value = sol_type_definition_has_value(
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
    for (SolDefId definition = 0; expanded != NULL
        && definition < syntax->item_count; ++definition) {
        const SolSyntaxItem *item = &syntax->items[definition];
        if ((item->kind != SOL_ITEM_RECORD && item->kind != SOL_ITEM_ENUM)
            || sol_type_value_fact(checker, &facts, definition, UINT64_MAX)) continue;
        /* Report the types on the cycle, not those that merely hold one. */
        bool contains_itself = sol_type_fields_reach(
            checker, item->first_field, definition, expanded);
        SolVariantId variant = item->first_variant;
        for (size_t traversed = 0; !contains_itself && variant < syntax->variant_count
            && traversed < syntax->variant_count; ++traversed) {
            contains_itself = sol_type_fields_reach(checker,
                syntax->variants[variant].first_field, definition, expanded);
            variant = syntax->variants[variant].next;
        }
        if (!contains_itself) continue;
        sol_type_error(checker, "SOL-TYPE-031", item->name,
            item->kind == SOL_ITEM_RECORD
                ? "a record cannot contain itself, directly or through other "
                  "types: no value of it could exist; put the recursion in an "
                  "enum variant that has an alternative"
                : "every variant of this enum contains the enum itself, so no "
                  "value of it could exist; add a variant that does not");
    }
    free(expanded);
    free(facts.items);
}

bool sol_type_check(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    SolTypeTable *types,
    SolDiagnostics *diagnostics
) {
    if (diagnostics == NULL) {
        return false;
    }
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL || types == NULL) {
        sol_diagnostics_add(
            diagnostics,
            "SOL-INTERNAL-003",
            SOL_SEVERITY_ERROR,
            (SolSpan){0},
            "null compiler input passed to type checking"
        );
        return false;
    }
    SolTypeChecker checker = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .diagnostics = diagnostics,
        .current_member = SOL_AST_NONE,
        .current_trait_method = SOL_AST_NONE,
        .negation = SOL_AST_NONE,
        .try_call = SOL_AST_NONE,
        .try_expression = SOL_AST_NONE,
        .callee_path = SOL_AST_NONE,
        .list_definition = SOL_AST_NONE,
        .map_definition = SOL_AST_NONE,
    };
    for (size_t index = syntax == NULL || syntax->prelude_item_count > syntax->item_count
            ? SIZE_MAX : syntax->item_count - syntax->prelude_item_count;
        index != SIZE_MAX && index < syntax->item_count; ++index) {
        SolSpan name = syntax->items[index].intrinsic;
        if (name.end < name.start + 2 || name.end > source->length) continue;
        SolIntrinsic intrinsic = sol_intrinsic_named(
            source->text + name.start + 1, name.end - name.start - 2);
        if (intrinsic == SOL_INTRINSIC_LIST) checker.list_definition = index;
        if (intrinsic == SOL_INTRINSIC_MAP) checker.map_definition = index;
    }
    if (types->expressions != NULL || types->error_types != NULL
        || types->function_errors != NULL || types->member_errors != NULL
        || types->trait_method_errors != NULL || types->expression_errors != NULL
        || types->pattern_type_tests != NULL || types->pattern_results != NULL
        || types->expression_capability_origins != NULL
        || types->expression_operation_origins != NULL
        || types->locals != NULL || types->local_capability_origins != NULL
        || types->local_operation_origins != NULL || types->definitions != NULL
        || types->declared_types != NULL || types->function_types != NULL
        || types->type_applications != NULL || types->function_coercions != NULL
        || types->provenances != NULL || types->provenance_roots != NULL
        || types->handlers != NULL
        || types->call_instantiations != NULL
        || types->type_application_arguments != NULL
        || types->call_instantiation_arguments != NULL
        || types->variant_constructors != NULL
        || types->method_resolutions != NULL || types->field_resolutions != NULL
        || types->variant_resolutions != NULL
        || types->tuple_projections != NULL
        || types->pattern_variant_resolutions != NULL
        || types->pattern_types != NULL
        || types->pattern_field_resolutions != NULL
        || types->pattern_tuple_ordinals != NULL
        || types->argument_field_resolutions != NULL
        || types->implementation_targets != NULL
        || types->representations != NULL || types->constructions != NULL
        || types->loop_facts != NULL
        || types->expression_count != 0 || types->local_count != 0
        || types->definition_count != 0 || types->declared_type_count != 0
        || types->type_application_count != 0 || types->type_application_capacity != 0
        || types->type_application_argument_count != 0
        || types->type_application_argument_capacity != 0
        || types->function_type_count != 0 || types->function_type_capacity != 0
        || types->function_coercion_count != 0
        || types->function_coercion_capacity != 0
        || types->provenance_count != 0 || types->provenance_capacity != 0
        || types->provenance_root_count != 0 || types->provenance_root_capacity != 0
        || types->handler_count != 0 || types->call_instantiation_count != 0
        || types->call_instantiation_argument_count != 0
        || types->call_instantiation_argument_capacity != 0
        || types->variant_constructor_count != 0
        || types->variant_constructor_capacity != 0
        || types->method_resolution_count != 0
        || types->member_resolution_count != 0
        || types->tuple_projection_count != 0
        || types->pattern_resolution_count != 0
        || types->pattern_child_resolution_count != 0
        || types->argument_resolution_count != 0
        || types->loop_fact_count != 0
        || types->implementation_target_count != 0
        || types->representation_count != 0 || types->construction_count != 0) {
        sol_type_malformed(&checker);
        return false;
    }
    if (!sol_type_validate(&checker) || !sol_type_allocate(&checker)
        || !sol_type_failure_prepare(&checker)) {
        if (!checker.malformed) {
            sol_type_malformed(&checker);
        }
        free(checker.states);
        free(checker.declared_states);
        sol_type_failure_release(&checker);
        return false;
    }

    for (size_t index = 0; index < hir->definition_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        checker.current_definition = index;
        checker.types->definitions[index] = item->kind == SOL_ITEM_FUNCTION
            ? sol_type_from_id(&checker, item->return_type_id)
            : item->kind == SOL_ITEM_TEST
                ? (SolType){.kind = SOL_TYPE_BOOL}
            : (item->kind == SOL_ITEM_RECORD || item->kind == SOL_ITEM_ENUM
                    || item->kind == SOL_ITEM_TYPE
                    || item->kind == SOL_ITEM_CAPABILITY)
                ? (SolType){.kind = SOL_TYPE_NOMINAL, .definition = index}
                : (SolType){.kind = SOL_TYPE_UNIT};
        if (item->kind == SOL_ITEM_TYPE) {
            checker.types->representations[index] = (SolTypeRepresentation){
                .flavor = item->flavor,
                .representation = sol_type_from_id(&checker, item->representation_type),
            };
        }
        if (item->kind == SOL_ITEM_IMPLEMENTATION) {
            SolType target = sol_type_from_id(&checker, item->implementation_type);
            checker.types->implementation_targets[index] = target;
            if (!sol_type_closed_target(&checker, target, 0)) {
                sol_type_error(&checker, "SOL-TYPE-023", item->span,
                    "implementation target must be an exact closed builtin or nominal type");
            }
        }
        if (item->kind == SOL_ITEM_RECORD) {
            SolFieldId field_id = item->first_field;
            size_t traversed = 0;
            while (field_id != SOL_AST_NONE) {
                if (traversed++ >= syntax->field_count) {
                    sol_type_malformed(&checker);
                    break;
                }
                const SolField *field = &syntax->fields[field_id];
                sol_type_from_id(&checker, field->type);
                SolFieldId previous = item->first_field;
                size_t previous_count = 0;
                while (previous != field_id) {
                    if (previous == SOL_AST_NONE || previous_count++ >= syntax->field_count) {
                        sol_type_malformed(&checker);
                        break;
                    }
                    if (sol_type_name_equal(
                        source,
                        syntax->fields[previous].name,
                        field->name
                    )) {
                        sol_type_error(
                            &checker,
                            "SOL-TYPE-013",
                            field->name,
                            "record declares the same field more than once"
                        );
                        break;
                    }
                    previous = syntax->fields[previous].next;
                }
                field_id = field->next;
            }
        } else if (item->kind == SOL_ITEM_ENUM) {
            SolVariantId variant_id = item->first_variant;
            size_t variant_count = 0;
            while (variant_id != SOL_AST_NONE) {
                if (variant_count++ >= syntax->variant_count) {
                    sol_type_malformed(&checker);
                    break;
                }
                const SolVariant *variant = &syntax->variants[variant_id];
                SolVariantId previous = item->first_variant;
                size_t previous_count = 0;
                while (previous != variant_id) {
                    if (previous == SOL_AST_NONE
                        || previous_count++ >= syntax->variant_count) {
                        sol_type_malformed(&checker);
                        break;
                    }
                    if (sol_type_name_equal(
                        source,
                        syntax->variants[previous].name,
                        variant->name
                    )) {
                        sol_type_error(
                            &checker,
                            "SOL-TYPE-014",
                            variant->name,
                            "enum declares the same variant more than once"
                        );
                        break;
                    }
                    previous = syntax->variants[previous].next;
                }
                SolFieldId payload = variant->first_field;
                size_t payload_count = 0;
                while (payload != SOL_AST_NONE) {
                    if (payload_count++ >= syntax->field_count) {
                        sol_type_malformed(&checker);
                        break;
                    }
                    const SolField *payload_field = &syntax->fields[payload];
                    sol_type_from_id(&checker, payload_field->type);
                    SolFieldId previous_payload = variant->first_field;
                    while (previous_payload != payload) {
                        if (sol_type_name_equal(
                            source,
                            syntax->fields[previous_payload].name,
                            payload_field->name
                        )) {
                            sol_type_error(
                                &checker,
                                "SOL-TYPE-014",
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
        } else if (item->kind == SOL_ITEM_CAPABILITY) {
            if (item->capability_source != SOL_AST_NONE) {
                sol_type_from_id(
                    &checker,
                    syntax->parameters[item->capability_source].type_id
                );
            }
            SolCapabilityMemberId member_id = item->first_member;
            size_t member_count = 0;
            while (member_id != SOL_AST_NONE) {
                if (member_count++ >= syntax->capability_member_count) {
                    sol_type_malformed(&checker);
                    break;
                }
                const SolCapabilityMember *member = &syntax->capability_members[member_id];
                sol_type_from_id(&checker, member->return_type_id);
                SolCapabilityMemberId previous_member = item->first_member;
                size_t previous_member_count = 0;
                while (previous_member != member_id) {
                    if (previous_member == SOL_AST_NONE
                        || previous_member_count++ >= syntax->capability_member_count) {
                        sol_type_malformed(&checker);
                        break;
                    }
                    if (sol_type_name_equal(
                        source,
                        syntax->capability_members[previous_member].name,
                        member->name
                    )) {
                        sol_type_error(
                            &checker,
                            "SOL-TYPE-015",
                            member->name,
                            "capability declares the same operation more than once"
                        );
                        break;
                    }
                    previous_member = syntax->capability_members[previous_member].next;
                }
                SolParameterId parameter_id = member->first_parameter;
                size_t parameter_count = 0;
                while (parameter_id != SOL_AST_NONE) {
                    if (parameter_count++ >= syntax->parameter_count) {
                        sol_type_malformed(&checker);
                        break;
                    }
                    const SolParameter *parameter = &syntax->parameters[parameter_id];
                    sol_type_from_id(&checker, parameter->type_id);
                    SolParameterId previous_parameter = member->first_parameter;
                    size_t previous_parameter_count = 0;
                    while (previous_parameter != parameter_id) {
                        if (previous_parameter == SOL_AST_NONE
                            || previous_parameter_count++ >= syntax->parameter_count) {
                            sol_type_malformed(&checker);
                            break;
                        }
                        if (sol_type_name_equal(
                            source,
                            syntax->parameters[previous_parameter].name,
                            parameter->name
                        )) {
                            sol_type_error(
                                &checker,
                                "SOL-TYPE-015",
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
    for (SolDefId item = 0; item < syntax->item_count; ++item) {
        if (syntax->items[item].kind != SOL_ITEM_TYPE) continue;
        SolType representation = checker.types->representations[item].representation;
        unsigned char *expanded = calloc(syntax->item_count, 1);
        if (syntax->item_count != 0 && expanded == NULL) {
            checker.allocation_failed = true;
            break;
        }
        bool reaches = sol_type_representation_reaches(
            &checker, representation, item, 0, expanded
        );
        free(expanded);
        if (reaches) {
            sol_type_error(
                &checker,
                "SOL-TYPE-024",
                syntax->items[item].name,
                "type representation cycle"
            );
        } else if (sol_type_concrete_representation_has_capability(
            &checker, representation
        )) {
            sol_type_error(
                &checker,
                "SOL-TYPE-024",
                syntax->types[syntax->items[item].representation_type].span,
                "type representations cannot contain capabilities"
            );
        }
    }
    sol_type_reject_valueless_types(&checker);
    sol_type_validate_traits(&checker);
    for (size_t start = 0; start < syntax->item_count; ++start) {
        if (syntax->items[start].kind != SOL_ITEM_CAPABILITY
            || syntax->items[start].capability_source == SOL_AST_NONE) {
            continue;
        }
        SolDefId current = start;
        for (size_t steps = 0; steps < syntax->item_count; ++steps) {
            const SolSyntaxItem *item = &syntax->items[current];
            if (item->capability_source == SOL_AST_NONE) break;
            SolType source_type = sol_type_from_id(
                &checker,
                syntax->parameters[item->capability_source].type_id
            );
            if (!sol_type_is_capability(&checker, source_type)) break;
            current = source_type.definition;
            if (current == start) {
                sol_type_error(
                    &checker,
                    "SOL-TYPE-015",
                    syntax->items[start].name,
                    "derived capability source cycle"
                );
                break;
            }
        }
    }
    for (size_t index = 0; index < hir->local_count; ++index) {
        const SolHirLocal *local = &hir->locals[index];
        if (local->kind == SOL_LOCAL_PARAMETER && local->syntax_id < syntax->parameter_count) {
            checker.types->locals[index] = sol_type_from_id(
                &checker,
                syntax->parameters[local->syntax_id].type_id
            );
            if (local->owner < syntax->item_count
                && syntax->items[local->owner].kind == SOL_ITEM_IMPLEMENTATION) {
                checker.types->locals[index] = sol_type_replace_self(
                    &checker,
                    checker.types->locals[index],
                    checker.types->implementation_targets[local->owner]
                );
            }
            SolType type = checker.types->locals[index];
            if (type.kind == SOL_TYPE_NOMINAL
                && type.definition < syntax->item_count
                && syntax->items[type.definition].kind == SOL_ITEM_CAPABILITY) {
                checker.types->local_capability_origins[index]
                    = sol_type_singleton_provenance(&checker, local->syntax_id);
            }
        }
    }
    sol_type_declared_failures(&checker);
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        if (item->kind == SOL_ITEM_FUNCTION) {
            checker.current_definition = index;
            checker.current_member = SOL_AST_NONE;
            checker.current_trait_method = SOL_AST_NONE;
            sol_type_contracts(
                &checker,
                item->first_contract,
                checker.types->definitions[index]
            );
        }
    }
    for (size_t index = 0; index < syntax->item_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        if (item->kind != SOL_ITEM_TYPE || item->flavor != SOL_TYPE_DECLARATION_REFINED) {
            continue;
        }
        checker.current_definition = index;
        checker.current_member = SOL_AST_NONE;
        checker.current_trait_method = SOL_AST_NONE;
        sol_type_contracts(
            &checker,
            item->first_contract,
            checker.types->representations[index].representation
        );
    }
    for (size_t member_id = 0; member_id < syntax->capability_member_count; ++member_id) {
        const SolCapabilityMember *member = &syntax->capability_members[member_id];
        checker.current_definition = member->owner_item;
        checker.current_member = member_id;
        checker.current_trait_method = SOL_AST_NONE;
        sol_type_contracts(
            &checker,
            member->first_contract,
            sol_type_from_id(&checker, member->return_type_id)
        );
    }
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const SolTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->first_contract == SOL_AST_NONE) continue;
        checker.current_definition = method->owner_item;
        checker.current_member = SOL_AST_NONE;
        checker.current_trait_method = method_id;
        /* A trait's clauses are typed once, with `Self` kept abstract. */
        SolType result = sol_type_from_id(&checker, method->return_type_id);
        if (syntax->items[method->owner_item].kind == SOL_ITEM_IMPLEMENTATION) {
            result = sol_type_replace_self(&checker, result,
                checker.types->implementation_targets[method->owner_item]);
        }
        sol_type_contracts(&checker, method->first_contract, result);
    }
    checker.current_trait_method = SOL_AST_NONE;
    /* Function bodies are checked first, so that the errors a function
       without an effects clause can fail with are known to the method bodies
       that call it; their diagnostics are still reported after the methods'. */
    size_t function_diagnostics = diagnostics->count;
    sol_type_function_bodies(&checker);
    size_t method_diagnostics = diagnostics->count;
    checker.current_member = SOL_AST_NONE;
    for (size_t method_id = 0; method_id < syntax->trait_method_count; ++method_id) {
        const SolTraitMethod *method = &syntax->trait_methods[method_id];
        if (method->body == SOL_AST_NONE) continue;
        checker.current_definition = method->owner_item;
        checker.current_member = SOL_AST_NONE;
        checker.current_trait_method = method_id;
        checker.expected_return = sol_type_replace_self(
            &checker,
            sol_type_from_id(&checker, method->return_type_id),
            checker.types->implementation_targets[method->owner_item]
        );
        memset(checker.states, 0, syntax->expression_count * sizeof(*checker.states));
        SolType body_type = sol_type_expression_expected(
            &checker, method->body, checker.expected_return
        );
        if (body_type.kind != SOL_TYPE_NEVER && !sol_type_assignable(
            &checker, checker.expected_return, body_type, method->body
        )) {
            sol_type_error(&checker, "SOL-TYPE-004", method->span,
                "implementation method body type does not match its result type");
        }
    }
    if (diagnostics->count > method_diagnostics && method_diagnostics > function_diagnostics) {
        size_t moved = diagnostics->count - method_diagnostics;
        size_t kept = method_diagnostics - function_diagnostics;
        SolDiagnostic *functions = malloc(kept * sizeof(*functions));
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
        const SolCapabilityMember *member = &syntax->capability_members[member_id];
        if (member->body == SOL_AST_NONE) continue;
        checker.current_definition = member->owner_item;
        checker.current_member = member_id;
        checker.current_trait_method = SOL_AST_NONE;
        checker.expected_return = sol_type_from_id(&checker, member->return_type_id);
        memset(checker.states, 0, syntax->expression_count * sizeof(*checker.states));
        SolType body_type = sol_type_expression_expected(
            &checker, member->body, checker.expected_return
        );
        SolParameterId expected_authority = member->result_authority_from_self
            ? syntax->items[member->owner_item].capability_source
            : SOL_AST_NONE;
        if (expected_authority != SOL_AST_NONE && body_type.kind != SOL_TYPE_NEVER
            && !sol_type_provenance_is_singleton(
                checker.types,
                checker.types->expression_capability_origins[member->body],
                expected_authority
            )) {
            sol_type_error(
                &checker,
                "SOL-AUTHORITY-001",
                member->span,
                "capability member result does not derive from its source root"
            );
        }
        if (body_type.kind != SOL_TYPE_NEVER
            && !sol_type_assignable(
                &checker,
                checker.expected_return,
                body_type,
                member->body
            )) {
            sol_type_error(
                &checker,
                "SOL-TYPE-004",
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
    for (SolTypeId type_id = 0; type_id < syntax->type_count; ++type_id) {
        if (syntax->types[type_id].kind == SOL_SYNTAX_TYPE_PATH) {
            sol_type_written_arguments_are_data(
                &checker, syntax->types[type_id].first_argument);
        }
    }
    for (SolExprId expression = 0; expression < syntax->expression_count; ++expression) {
        if (syntax->expressions[expression].kind == SOL_EXPR_TYPE_APPLICATION) {
            sol_type_written_arguments_are_data(&checker,
                syntax->expressions[expression].as.type_application.first_argument);
        }
    }
    sol_type_settle_failures(&checker);
    for (size_t index = settled + 1; index < diagnostics->count; ++index) {
        SolDiagnostic moved = diagnostics->items[index];
        size_t slot = index;
        for (; slot > settled
            && diagnostics->items[slot - 1].span.start > moved.span.start; --slot) {
            diagnostics->items[slot] = diagnostics->items[slot - 1];
        }
        diagnostics->items[slot] = moved;
    }
    sol_type_reject_recursive_generics(&checker);
    unsigned char *call_callees = calloc(syntax->expression_count, sizeof(*call_callees));
    if (syntax->expression_count != 0 && call_callees == NULL) {
        checker.allocation_failed = true;
    } else {
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            const SolExpr *expression = &syntax->expressions[index];
            if (expression->kind == SOL_EXPR_CALL) {
                call_callees[expression->as.call.callee] = 1;
            }
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            if (checker.types->expressions[index].kind == SOL_TYPE_TRAIT_METHOD
                && !call_callees[index]) {
                sol_type_error(&checker, "SOL-TYPE-021",
                    syntax->expressions[index].span,
                    "trait methods can only be used as immediate dot calls");
            }
            if (checker.types->expressions[index].kind != SOL_TYPE_CAPABILITY_OPERATION
                || checker.types->expression_operation_origins[index]
                    != SOL_PROVENANCE_NONE
                || call_callees[index]) {
                continue;
            }
            sol_type_error(
                &checker,
                "SOL-TYPE-015",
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
            if (syntax->expressions[index].kind == SOL_EXPR_TYPE_APPLICATION) {
                applied_heads[syntax->expressions[index].as.type_application.base] = 1;
            }
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            SolType type = checker.types->expressions[index];
            if (type.kind != SOL_TYPE_NOMINAL || applied_heads[index]
                || type.definition >= syntax->item_count
                || (syntax->items[type.definition].kind != SOL_ITEM_RECORD
                    && syntax->items[type.definition].kind != SOL_ITEM_ENUM
                    && syntax->items[type.definition].kind != SOL_ITEM_TYPE)
                || sol_type_parameter_count(&checker, type.definition) == 0) continue;
            sol_type_error(
                &checker,
                "SOL-TYPE-016",
                syntax->expressions[index].span,
                "generic type constructors require explicit type arguments"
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
            const SolExpr *expression = &syntax->expressions[index];
            /* The base of a field that reads a value is itself a value. */
            bool reads_value = expression->kind == SOL_EXPR_FIELD
                && (checker.types->field_resolutions[index] != SOL_AST_NONE
                    || checker.types->tuple_projections[index] != SOL_AST_NONE
                    || checker.types->value_projections[index]);
            SolExprId head = reads_value ? SOL_AST_NONE
                : expression->kind == SOL_EXPR_FIELD ? expression->as.field.base
                : expression->kind == SOL_EXPR_CALL ? expression->as.call.callee
                : expression->kind == SOL_EXPR_RECORD ? expression->as.record.type
                : expression->kind == SOL_EXPR_TYPE_APPLICATION
                    ? expression->as.type_application.base
                : SOL_AST_NONE;
            if (head < syntax->expression_count) heads[head] = 1;
        }
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            const SolExpr *expression = &syntax->expressions[index];
            if (heads[index] || checker.types->expressions[index].kind == SOL_TYPE_ERROR
                || (expression->kind != SOL_EXPR_PATH
                    && expression->kind != SOL_EXPR_TYPE_APPLICATION)) continue;
            SolExprId path = index;
            size_t steps = 0;
            while (path < syntax->expression_count
                && syntax->expressions[path].kind == SOL_EXPR_TYPE_APPLICATION
                && steps++ < syntax->expression_count) {
                path = syntax->expressions[path].as.type_application.base;
            }
            if (path >= syntax->expression_count || path >= hir->resolution_count
                || syntax->expressions[path].kind != SOL_EXPR_PATH
                || hir->resolutions[path].kind != SOL_RESOLUTION_DEFINITION
                || hir->resolutions[path].target >= syntax->item_count) continue;
            SolDefId definition = hir->resolutions[path].target;
            SolItemKind kind = syntax->items[definition].kind;
            if (kind != SOL_ITEM_RECORD && kind != SOL_ITEM_ENUM && kind != SOL_ITEM_TYPE
                && kind != SOL_ITEM_TRAIT && kind != SOL_ITEM_CAPABILITY) continue;
            /* A generic type named without arguments is reported above. */
            if (path == index && kind != SOL_ITEM_TRAIT && kind != SOL_ITEM_CAPABILITY
                && sol_type_parameter_count(&checker, definition) != 0) continue;
            sol_type_error(&checker, "SOL-TYPE-033", expression->span,
                "a type name is not a value: write a value of the type, such as "
                "one of its variants or a record with its fields");
        }
    }
    free(heads);

    for (size_t index = 0; index < syntax->item_count; ++index) {
        const SolSyntaxItem *item = &syntax->items[index];
        if (!item->is_entrypoint) continue;
        bool valid = types->definitions[index].kind == SOL_TYPE_UNIT
            || types->definitions[index].kind == SOL_TYPE_INT64;
        SolParameterId parameter = item->first_parameter;
        size_t traversed = 0;
        /* A capability parameter is supplied by the host, so it is a root
           capability; any other parameter is bound to a program argument, so
           it is data. */
        while (parameter != SOL_AST_NONE) {
            if (parameter >= syntax->parameter_count
                || traversed++ >= syntax->parameter_count) {
                checker.malformed = true;
                valid = false;
                break;
            }
            const SolParameter *entry = &syntax->parameters[parameter];
            SolType declared = entry->type_id < syntax->type_count
                ? types->declared_types[entry->type_id] : (SolType){.kind = SOL_TYPE_ERROR};
            if (entry->access != SOL_ACCESS_OWNED || declared.kind == SOL_TYPE_ERROR) {
                valid = false;
            } else if (syntax->types[entry->type_id].is_capability) {
                if (syntax->types[entry->type_id].kind != SOL_SYNTAX_TYPE_PATH
                    || syntax->types[entry->type_id].first_argument != SOL_AST_NONE
                    || declared.kind != SOL_TYPE_NOMINAL
                    || declared.definition >= syntax->item_count
                    || syntax->items[declared.definition].kind != SOL_ITEM_CAPABILITY
                    || syntax->items[declared.definition].capability_source
                        != SOL_AST_NONE) valid = false;
            } else if (!sol_type_is_data(&checker, declared)) {
                valid = false;
            }
            parameter = entry->next;
        }
        if (!valid) {
            sol_type_error(
                &checker,
                "SOL-ENTRY-003",
                item->span,
                "entrypoint must return () or Int64 and take owned parameters: root "
                "capabilities, which the host supplies, and data, which the program "
                "arguments supply"
            );
        }
    }

    free(checker.states);
    free(checker.declared_states);
    sol_type_failure_release(&checker);
    return !checker.allocation_failed
        && !checker.malformed
        && !diagnostics->allocation_failed;
}
