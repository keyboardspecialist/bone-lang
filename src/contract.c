#include "sol/contract.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    const SolSource *source;
    const SolSyntaxTree *syntax;
    const SolHirModule *hir;
    const SolTypeTable *types;
    const SolEffectTable *effects;
    SolContractTable *contracts;
    SolDiagnostics *diagnostics;
    SolObligation *obligation;
    size_t depth;
    bool malformed;
    bool allocation_failed;
    bool depth_reported;
    bool in_loop_specification;
    bool validating_guard;
    /* The quantifiers whose bodies enclose the expression being walked. */
    SolExprId quantifiers[32];
    size_t quantifier_count;
} SolContractLowerer;

void sol_contract_table_init(SolContractTable *table) {
    memset(table, 0, sizeof(*table));
}

void sol_contract_table_free(SolContractTable *table) {
    free(table->obligations);
    free(table->snapshots);
    free(table->expression_snapshots);
    free(table->loop_obligations);
    memset(table, 0, sizeof(*table));
}

static void sol_contract_error(
    SolContractLowerer *lowerer,
    const char *code,
    SolSpan span,
    const char *message
) {
    sol_diagnostics_add(
        lowerer->diagnostics,
        lowerer->validating_guard ? "SOL-EFFECT-010" : code,
        SOL_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static bool sol_contract_span_valid(const SolSource *source, SolSpan span) {
    return span.start <= span.end && span.end <= source->length;
}

static bool sol_contract_span_text_equal(
    const SolSource *source,
    SolSpan span,
    const char *text
) {
    size_t length = span.end - span.start;
    return sol_contract_span_valid(source, span) && strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool sol_contract_append_snapshot(
    SolContractLowerer *lowerer,
    SolExprId old_expression,
    SolExprId operand
) {
    SolContractTable *table = lowerer->contracts;
    if (table->snapshot_count == table->snapshot_capacity) {
        size_t capacity = table->snapshot_capacity == 0
            ? 8
            : table->snapshot_capacity * 2;
        if (capacity < table->snapshot_capacity
            || capacity > SIZE_MAX / sizeof(*table->snapshots)) {
            lowerer->allocation_failed = true;
            return false;
        }
        if (!sol_resource_charge_arena(capacity - table->snapshot_capacity)) {
            lowerer->allocation_failed = true;
            return false;
        }
        SolSnapshot *grown = realloc(
            table->snapshots,
            capacity * sizeof(*table->snapshots)
        );
        if (grown == NULL) {
            lowerer->allocation_failed = true;
            return false;
        }
        table->snapshots = grown;
        table->snapshot_capacity = capacity;
    }
    SolSnapshotId id = table->snapshot_count++;
    table->snapshots[id] = (SolSnapshot){
        .id = id,
        .obligation = lowerer->obligation->id,
        .old_expression = old_expression,
        .operand = operand,
        .type = lowerer->types->expressions[old_expression],
    };
    table->expression_snapshots[old_expression] = id;
    ++lowerer->obligation->snapshot_count;
    return true;
}

static bool sol_contract_append_loop_obligation(
    SolContractLowerer *lowerer,
    SolLoopObligationKind kind,
    SolStatementId statement,
    const SolLoopFact *fact,
    SolExprId expression,
    SolSpan span
) {
    SolContractTable *table = lowerer->contracts;
    if (table->loop_obligation_count == table->loop_obligation_capacity) {
        size_t capacity = table->loop_obligation_capacity == 0
            ? 8 : table->loop_obligation_capacity * 2;
        if (capacity < table->loop_obligation_capacity
            || capacity > SIZE_MAX / sizeof(*table->loop_obligations)) {
            lowerer->allocation_failed = true;
            return false;
        }
        if (!sol_resource_charge_arena(capacity - table->loop_obligation_capacity)) {
            lowerer->allocation_failed = true;
            return false;
        }
        SolLoopObligation *grown = realloc(
            table->loop_obligations,
            capacity * sizeof(*table->loop_obligations));
        if (grown == NULL) {
            lowerer->allocation_failed = true;
            return false;
        }
        table->loop_obligations = grown;
        table->loop_obligation_capacity = capacity;
    }
    size_t id = table->loop_obligation_count++;
    table->loop_obligations[id] = (SolLoopObligation){
        .id = id,
        .kind = kind,
        .loop_statement = statement,
        .owner = fact->owner,
        .owner_member = fact->owner_member,
        .owner_trait_method = fact->owner_trait_method,
        .expression = expression,
        .expression_type = lowerer->types->expressions[expression],
        .span = span,
    };
    return true;
}

static void sol_contract_expression(
    SolContractLowerer *lowerer,
    SolExprId expression_id,
    bool in_old
);

static void sol_contract_arguments(
    SolContractLowerer *lowerer,
    SolArgumentId argument,
    bool in_old
) {
    size_t traversed = 0;
    while (argument != SOL_AST_NONE) {
        if (argument >= lowerer->syntax->argument_count
            || traversed++ >= lowerer->syntax->argument_count) {
            lowerer->malformed = true;
            return;
        }
        const SolArgument *entry = &lowerer->syntax->arguments[argument];
        sol_contract_expression(lowerer, entry->value, in_old);
        argument = entry->next;
    }
}

static bool sol_contract_call_is_pure(
    const SolContractLowerer *lowerer,
    const SolExpr *call
) {
    SolExprId callee_id = call->as.call.callee;
    SolExprId call_id = (SolExprId)(call - lowerer->syntax->expressions);
    if (sol_type_construction(lowerer->types, call_id) != NULL) return true;
    SolType callee = lowerer->types->expressions[callee_id];
    if (callee.kind == SOL_TYPE_FUNCTION
        && callee.definition < lowerer->effects->function_count) {
        if (lowerer->effects->functions[callee.definition].effect_parameter
            != SOL_AST_NONE) {
            const SolEffectCallInstantiation *entry = sol_effect_call_instantiation(
                lowerer->effects,
                (SolExprId)(call - lowerer->syntax->expressions)
            );
            return entry != NULL && entry->function == callee.definition
                && entry->parameter == SOL_AST_NONE && entry->row_count == 0;
        }
        return lowerer->effects->functions[callee.definition].count == 0;
    }
    if (callee.kind == SOL_TYPE_CAPABILITY_OPERATION
        && callee.definition < lowerer->effects->capability_member_count) {
        return lowerer->effects->capability_members[callee.definition].count == 0;
    }
    if (callee.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && callee.definition < lowerer->types->function_type_count) {
        return lowerer->types->function_types[callee.definition].effect_parameter
                == SOL_AST_NONE
            && lowerer->types->function_types[callee.definition].effects.count == 0;
    }
    if (callee.kind == SOL_TYPE_TRAIT_METHOD) {
        const SolMethodResolution *method = sol_type_method_resolution(
            lowerer->types, (SolExprId)(call - lowerer->syntax->expressions)
        );
        size_t target = method != NULL
            && method->kind == SOL_METHOD_RESOLUTION_REQUIREMENT
            ? method->requirement
            : method != NULL ? method->method : SOL_AST_NONE;
        return target < lowerer->effects->trait_method_count
            && lowerer->effects->trait_methods[target].count == 0;
    }
    return callee.kind == SOL_TYPE_VARIANT;
}

/* Whether a parameter list has an `inout` parameter. */
static bool sol_contract_parameters_exclusive(
    const SolContractLowerer *lowerer, SolParameterId parameter
) {
    size_t traversed = 0;
    while (parameter != SOL_AST_NONE && parameter < lowerer->syntax->parameter_count
        && traversed++ < lowerer->syntax->parameter_count) {
        if (lowerer->syntax->parameters[parameter].access == SOL_ACCESS_EXCLUSIVE) {
            return true;
        }
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    return false;
}

/* Whether what the call calls takes an `inout` argument, and so writes to a
   place of its caller. */
static bool sol_contract_call_writes(
    const SolContractLowerer *lowerer,
    const SolExpr *call
) {
    SolExprId call_id = (SolExprId)(call - lowerer->syntax->expressions);
    SolType callee = lowerer->types->expressions[call->as.call.callee];
    if (callee.kind == SOL_TYPE_FUNCTION && callee.definition < lowerer->syntax->item_count) {
        return sol_contract_parameters_exclusive(lowerer,
            lowerer->syntax->items[callee.definition].first_parameter);
    }
    if (callee.kind == SOL_TYPE_CAPABILITY_OPERATION
        && callee.definition < lowerer->syntax->capability_member_count) {
        return sol_contract_parameters_exclusive(lowerer,
            lowerer->syntax->capability_members[callee.definition].first_parameter);
    }
    if (callee.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && callee.definition < lowerer->types->function_type_count) {
        const SolFunctionType *type = &lowerer->types->function_types[callee.definition];
        for (size_t index = 0; index < type->parameter_count; ++index) {
            if (type->accesses[index] == SOL_ACCESS_EXCLUSIVE) return true;
        }
        return false;
    }
    if (callee.kind == SOL_TYPE_TRAIT_METHOD) {
        const SolMethodResolution *method = sol_type_method_resolution(
            lowerer->types, call_id);
        size_t target = method != NULL
            && method->kind == SOL_METHOD_RESOLUTION_REQUIREMENT
            ? method->requirement
            : method != NULL ? method->method : SOL_AST_NONE;
        return target < lowerer->syntax->trait_method_count
            && sol_contract_parameters_exclusive(lowerer,
                lowerer->syntax->trait_methods[target].first_parameter);
    }
    return false;
}

static void sol_contract_statements(
    SolContractLowerer *lowerer,
    SolStatementId statement,
    bool in_old
) {
    size_t traversed = 0;
    while (statement != SOL_AST_NONE) {
        if (statement >= lowerer->syntax->statement_count
            || traversed++ >= lowerer->syntax->statement_count) {
            lowerer->malformed = true;
            return;
        }
        const SolStatement *entry = &lowerer->syntax->statements[statement];
        if ((int)entry->kind < 0 || entry->kind > SOL_STATEMENT_FOR) {
            lowerer->malformed = true;
            return;
        }
        if (entry->kind == SOL_STATEMENT_FOR) {
            sol_contract_error(lowerer, "SOL-CONTRACT-002", entry->span,
                "loops are not allowed in contract or refinement predicates; "
                "'all', 'any', 'count' and 'sum' go through a list, a map or a range");
        }
        if ((entry->kind == SOL_STATEMENT_LOOP
                || entry->kind == SOL_STATEMENT_WHILE)
            && (entry->as.loop_statement.body
                    >= lowerer->syntax->expression_count
                || lowerer->syntax->expressions[
                    entry->as.loop_statement.body
                ].kind != SOL_EXPR_BLOCK
                || (entry->kind == SOL_STATEMENT_LOOP
                    && entry->as.loop_statement.condition != SOL_AST_NONE)
                || (entry->kind == SOL_STATEMENT_WHILE
                    && entry->as.loop_statement.condition
                        >= lowerer->syntax->expression_count))) {
            lowerer->malformed = true;
            return;
        }
        if ((entry->kind == SOL_STATEMENT_BREAK
                || entry->kind == SOL_STATEMENT_CONTINUE)
            && (entry->next != SOL_AST_NONE
                || entry->as.expression != SOL_AST_NONE)) {
            lowerer->malformed = true;
            return;
        }
        if (entry->kind == SOL_STATEMENT_RETURN) {
            sol_contract_error(
                lowerer,
                "SOL-CONTRACT-002",
                entry->span,
                "return is not allowed in a contract predicate"
            );
        }
        if (entry->kind == SOL_STATEMENT_ASSIGNMENT) {
            sol_contract_error(lowerer, "SOL-CONTRACT-002", entry->span,
                entry->as.assignment.operator_kind == SOL_TOKEN_EQUAL
                    ? "assignment is not allowed in contract or refinement predicates"
                    : "compound assignment is not allowed in contract or refinement predicates");
            sol_contract_expression(lowerer, entry->as.assignment.target, in_old);
        }
        if (entry->kind == SOL_STATEMENT_VAR) {
            sol_contract_error(lowerer, "SOL-CONTRACT-002", entry->span,
                "mutable bindings are not allowed in contract or refinement predicates");
        }
        if (entry->kind == SOL_STATEMENT_LOOP
            || entry->kind == SOL_STATEMENT_WHILE
            || entry->kind == SOL_STATEMENT_BREAK
            || entry->kind == SOL_STATEMENT_CONTINUE) {
            sol_contract_error(
                lowerer,
                "SOL-CONTRACT-002",
                entry->span,
                entry->kind == SOL_STATEMENT_LOOP
                    || entry->kind == SOL_STATEMENT_WHILE
                    ? "loops are not allowed in contract or refinement predicates"
                    : "loop exits are not allowed in contract or refinement predicates"
            );
        }
        if (entry->kind == SOL_STATEMENT_PANIC
            || entry->kind == SOL_STATEMENT_FAIL
            || entry->kind == SOL_STATEMENT_UNREACHABLE
            || entry->kind == SOL_STATEMENT_REQUIRE) {
            sol_contract_error(lowerer, "SOL-CONTRACT-002", entry->span,
                "termination statements are not allowed in contract, refinement, or proof predicates");
        }
        SolExprId value = entry->kind == SOL_STATEMENT_LOOP
                || entry->kind == SOL_STATEMENT_WHILE
            ? entry->as.loop_statement.body
            : entry->kind == SOL_STATEMENT_BREAK
                    || entry->kind == SOL_STATEMENT_CONTINUE
                    || entry->kind == SOL_STATEMENT_UNREACHABLE
                ? SOL_AST_NONE
            : entry->kind == SOL_STATEMENT_LET
                || entry->kind == SOL_STATEMENT_VAR
            ? entry->as.let_statement.value
            : entry->kind == SOL_STATEMENT_ASSIGNMENT
                ? entry->as.assignment.value
            : entry->kind == SOL_STATEMENT_FAIL
                ? entry->as.fail_statement.error
            : entry->kind == SOL_STATEMENT_PANIC
                ? entry->as.panic_statement.message
            : entry->kind == SOL_STATEMENT_REQUIRE
                ? entry->as.require_statement.fallback_block
                : entry->as.expression;
        if (entry->kind == SOL_STATEMENT_WHILE) {
            sol_contract_expression(
                lowerer, entry->as.loop_statement.condition, in_old
            );
        } else if (entry->kind == SOL_STATEMENT_REQUIRE) {
            sol_contract_expression(
                lowerer, entry->as.require_statement.condition, in_old
            );
        }
        if (value != SOL_AST_NONE) sol_contract_expression(lowerer, value, in_old);
        statement = entry->next;
    }
}

/*
 * Whether `old(operand)` reads a name bound by a quantifier it is written
 * in. The snapshot is taken once, on entry, when no such name exists yet.
 */
static bool sol_contract_old_reads_quantifier(
    const SolContractLowerer *lowerer, SolExprId operand
) {
    const SolSyntaxTree *syntax = lowerer->syntax;
    SolSpan within = syntax->expressions[operand].span;
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const SolExpr *path = &syntax->expressions[index];
        if (path->kind != SOL_EXPR_PATH || path->span.start < within.start
            || path->span.end > within.end || index >= lowerer->hir->resolution_count) {
            continue;
        }
        SolResolution resolution = lowerer->hir->resolutions[index];
        if (resolution.kind != SOL_RESOLUTION_LOCAL
            || resolution.target >= lowerer->hir->local_count
            || lowerer->hir->locals[resolution.target].kind != SOL_LOCAL_PATTERN
            || lowerer->hir->locals[resolution.target].syntax_id >= syntax->pattern_count) {
            continue;
        }
        SolSpan bound = syntax->patterns[
            lowerer->hir->locals[resolution.target].syntax_id].span;
        for (size_t depth = 0; depth < lowerer->quantifier_count; ++depth) {
            SolSpan pattern = syntax->patterns[syntax->expressions[
                lowerer->quantifiers[depth]].as.iteration.pattern].span;
            if (bound.start >= pattern.start && bound.end <= pattern.end) return true;
        }
    }
    return false;
}

static void sol_contract_expression(
    SolContractLowerer *lowerer,
    SolExprId expression_id,
    bool in_old
) {
    if (expression_id >= lowerer->syntax->expression_count) {
        lowerer->malformed = true;
        return;
    }
    if (lowerer->depth >= 256) {
        if (!lowerer->depth_reported) {
            sol_contract_error(
                lowerer,
                "SOL-CONTRACT-004",
                lowerer->syntax->expressions[expression_id].span,
                "contract expression exceeds the lowering limit of 256"
            );
            lowerer->depth_reported = true;
        }
        return;
    }
    ++lowerer->depth;
    const SolExpr *expression = &lowerer->syntax->expressions[expression_id];
    switch (expression->kind) {
        case SOL_EXPR_UNARY:
            sol_contract_expression(lowerer, expression->as.unary.operand, in_old);
            break;
        case SOL_EXPR_BINARY:
            sol_contract_expression(lowerer, expression->as.binary.left, in_old);
            sol_contract_expression(lowerer, expression->as.binary.right, in_old);
            break;
        case SOL_EXPR_CALL:
            if (!sol_contract_call_is_pure(lowerer, expression)) {
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-002",
                    expression->span,
                    "contract predicates may only call pure functions or operations"
                );
            } else if (sol_contract_call_writes(lowerer, expression)) {
                /* A contract reads the state it describes; it does not
                   change it. */
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-002",
                    expression->span,
                    "contract predicates cannot call a function or operation that "
                    "takes an inout argument"
                );
            }
            sol_contract_expression(lowerer, expression->as.call.callee, in_old);
            sol_contract_arguments(lowerer, expression->as.call.first_argument, in_old);
            break;
        case SOL_EXPR_TYPE_APPLICATION:
            sol_contract_expression(
                lowerer,
                expression->as.type_application.base,
                in_old
            );
            break;
        case SOL_EXPR_TUPLE:
            sol_contract_arguments(lowerer, expression->as.tuple.first_element, in_old);
            break;
        case SOL_EXPR_FIELD:
            sol_contract_expression(lowerer, expression->as.field.base, in_old);
            break;
        case SOL_EXPR_RECORD:
            sol_contract_expression(lowerer, expression->as.record.type, in_old);
            sol_contract_arguments(lowerer, expression->as.record.first_field, in_old);
            break;
        case SOL_EXPR_RECORD_UPDATE:
            sol_contract_expression(lowerer, expression->as.record_update.base, in_old);
            sol_contract_arguments(
                lowerer, expression->as.record_update.first_field, in_old);
            break;
        case SOL_EXPR_IF:
            sol_contract_expression(lowerer, expression->as.if_expr.condition, in_old);
            sol_contract_expression(lowerer, expression->as.if_expr.then_branch, in_old);
            sol_contract_expression(lowerer, expression->as.if_expr.else_branch, in_old);
            break;
        case SOL_EXPR_MATCH: {
            sol_contract_expression(lowerer, expression->as.match_expr.scrutinee, in_old);
            SolMatchArmId arm = expression->as.match_expr.first_arm;
            size_t traversed = 0;
            while (arm != SOL_AST_NONE) {
                if (arm >= lowerer->syntax->match_arm_count
                    || traversed++ >= lowerer->syntax->match_arm_count) {
                    lowerer->malformed = true;
                    break;
                }
                const SolMatchArm *entry = &lowerer->syntax->match_arms[arm];
                if (entry->guard != SOL_AST_NONE) {
                    sol_contract_expression(lowerer, entry->guard, in_old);
                }
                sol_contract_expression(
                    lowerer,
                    entry->value,
                    in_old
                );
                arm = entry->next;
            }
            break;
        }
        case SOL_EXPR_BLOCK:
            sol_contract_statements(lowerer, expression->as.block.first_statement, in_old);
            break;
        case SOL_EXPR_TRY: {
            /* A predicate cannot fail, so there is nothing to try. */
            sol_contract_error(
                lowerer,
                "SOL-CONTRACT-002",
                expression->span,
                "'try' is not allowed in a contract predicate"
            );
            sol_contract_expression(lowerer, expression->as.try_expr.call, in_old);
            SolMatchArmId arm = expression->as.try_expr.first_arm;
            size_t traversed = 0;
            while (arm != SOL_AST_NONE) {
                if (arm >= lowerer->syntax->match_arm_count
                    || traversed++ >= lowerer->syntax->match_arm_count) {
                    lowerer->malformed = true;
                    break;
                }
                const SolMatchArm *entry = &lowerer->syntax->match_arms[arm];
                if (entry->guard != SOL_AST_NONE) {
                    sol_contract_expression(lowerer, entry->guard, in_old);
                }
                sol_contract_expression(lowerer, entry->value, in_old);
                arm = entry->next;
            }
            break;
        }
        case SOL_EXPR_RESULT:
            if (lowerer->validating_guard) {
                break;
            }
            if (lowerer->in_loop_specification) {
                sol_contract_error(lowerer, "SOL-CONTRACT-003", expression->span,
                    "result is unavailable in a loop specification");
            } else if (lowerer->obligation->owner_kind == SOL_CONTRACT_OWNER_TYPE) {
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "result is unavailable in a refinement predicate"
                );
            } else if (in_old) {
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "old(result) is not a valid entry-state snapshot"
                );
            }
            break;
        case SOL_EXPR_OLD:
            if (lowerer->validating_guard) {
                sol_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (lowerer->in_loop_specification) {
                sol_contract_error(lowerer, "SOL-CONTRACT-003", expression->span,
                    "old is unavailable in a loop specification");
                sol_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (lowerer->obligation->owner_kind == SOL_CONTRACT_OWNER_TYPE) {
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "old is unavailable in a refinement predicate"
                );
                sol_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (in_old) {
                sol_contract_error(
                    lowerer,
                    "SOL-CONTRACT-003",
                    expression->span,
                    "nested old expressions are not allowed"
                );
            }
            if (lowerer->quantifier_count != 0 && sol_contract_old_reads_quantifier(
                    lowerer, expression->as.old_expression)) {
                sol_contract_error(lowerer, "SOL-CONTRACT-003", expression->span,
                    "old(...) is taken once, on entry, so it cannot read a name a "
                    "quantifier binds; take the whole value, as in old(items)[index]");
            }
            sol_contract_append_snapshot(
                lowerer,
                expression_id,
                expression->as.old_expression
            );
            sol_contract_expression(lowerer, expression->as.old_expression, true);
            break;
        case SOL_EXPR_COLLECTION:
            sol_contract_arguments(lowerer, expression->as.collection.first_element, in_old);
            break;
        case SOL_EXPR_ITERATION: {
            sol_contract_expression(lowerer, expression->as.iteration.source, in_old);
            if (expression->as.iteration.range_end != SOL_AST_NONE) {
                sol_contract_expression(lowerer, expression->as.iteration.range_end, in_old);
            }
            bool counted = lowerer->quantifier_count
                < sizeof(lowerer->quantifiers) / sizeof(lowerer->quantifiers[0]);
            if (counted) lowerer->quantifiers[lowerer->quantifier_count++] = expression_id;
            sol_contract_expression(lowerer, expression->as.iteration.body, in_old);
            if (counted) --lowerer->quantifier_count;
            break;
        }
        default:
            break;
    }
    --lowerer->depth;
}

bool sol_contract_validate_guard(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    const SolEffectTable *effects,
    SolExprId guard,
    SolDiagnostics *diagnostics
) {
    if (source == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL || diagnostics == NULL || guard >= syntax->expression_count) {
        return false;
    }
    SolContractLowerer lowerer = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .diagnostics = diagnostics,
        .validating_guard = true,
    };
    sol_contract_expression(&lowerer, guard, false);
    return !lowerer.malformed && !lowerer.allocation_failed
        && !diagnostics->allocation_failed;
}

static SolType sol_contract_owner_result(
    const SolContractLowerer *lowerer,
    const SolContractClause *clause
) {
    if (clause->owner_kind == SOL_CONTRACT_OWNER_ITEM) {
        return lowerer->types->definitions[clause->owner];
    }
    if (clause->owner_kind == SOL_CONTRACT_OWNER_TYPE) {
        return (SolType){.kind = SOL_TYPE_ERROR};
    }
    if (clause->owner_kind == SOL_CONTRACT_OWNER_TRAIT_METHOD) {
        /* A trait's clauses keep `Self` abstract. */
        const SolTraitMethod *method = &lowerer->syntax->trait_methods[clause->owner];
        SolType declared = lowerer->types->declared_types[method->return_type_id];
        return declared.kind == SOL_TYPE_SELF
            && lowerer->syntax->items[method->owner_item].kind == SOL_ITEM_IMPLEMENTATION
            ? lowerer->types->implementation_targets[method->owner_item] : declared;
    }
    const SolCapabilityMember *member
        = &lowerer->syntax->capability_members[clause->owner];
    return lowerer->types->declared_types[member->return_type_id];
}

static SolResultBinding sol_contract_result_binding(
    const SolContractLowerer *lowerer,
    const SolContractClause *clause
) {
    SolResultBinding binding = {0};
    if (clause->owner_kind == SOL_CONTRACT_OWNER_TYPE
        || clause->kind != SOL_CONTRACT_ENSURES) {
        return binding;
    }
    binding.available = true;
    binding.type = sol_contract_owner_result(lowerer, clause);
    return binding;
}

static bool sol_contract_effect_row_total(
    const SolContractLowerer *lowerer,
    const SolEffectRow *row
) {
    if (row == NULL) return false;
    for (size_t index = 0; index < row->count; ++index) {
        const SolEffectAtom *atom = &row->atoms[index];
        if (atom->argument_kind == SOL_EFFECT_ATOM_NO_ARGUMENT
            && sol_contract_span_text_equal(lowerer->source, atom->name, "diverge")) {
            return false;
        }
    }
    return true;
}

static bool sol_contract_loop_owner_total(
    const SolContractLowerer *lowerer,
    const SolLoopFact *fact
) {
    if (fact->owner_member != SOL_AST_NONE) {
        return sol_contract_effect_row_total(
            lowerer, &lowerer->effects->capability_members[fact->owner_member]);
    }
    if (fact->owner_trait_method != SOL_AST_NONE) {
        return sol_contract_effect_row_total(
            lowerer, &lowerer->effects->trait_methods[fact->owner_trait_method]);
    }
    return sol_contract_effect_row_total(
        lowerer, &lowerer->effects->functions[fact->owner]);
}

static int sol_contract_loop_obligation_compare(const void *left, const void *right) {
    const SolLoopObligation *a = left;
    const SolLoopObligation *b = right;
    if (a->span.start != b->span.start) return a->span.start < b->span.start ? -1 : 1;
    if (a->span.end != b->span.end) return a->span.end < b->span.end ? -1 : 1;
    if (a->loop_statement != b->loop_statement) {
        return a->loop_statement < b->loop_statement ? -1 : 1;
    }
    return (int)a->kind - (int)b->kind;
}

static void sol_contract_lower_loops(SolContractLowerer *lowerer) {
    lowerer->in_loop_specification = true;
    lowerer->obligation = NULL;
    for (SolStatementId statement = 0;
        statement < lowerer->syntax->statement_count;
        ++statement) {
        const SolStatement *loop = &lowerer->syntax->statements[statement];
        if (loop->kind != SOL_STATEMENT_LOOP && loop->kind != SOL_STATEMENT_WHILE) continue;
        bool in_predicate = false;
        for (size_t condition = 0; !in_predicate
            && condition < lowerer->syntax->contract_condition_count; ++condition) {
            SolExprId parts[2] = {
                lowerer->syntax->contract_conditions[condition].expression,
                lowerer->syntax->contract_conditions[condition].error,
            };
            for (size_t part = 0; part < 2; ++part) {
                in_predicate = in_predicate
                    || (parts[part] < lowerer->syntax->expression_count
                        && lowerer->syntax->expressions[parts[part]].span.start
                            <= loop->span.start
                        && lowerer->syntax->expressions[parts[part]].span.end
                            >= loop->span.end);
            }
        }
        if (in_predicate) continue;
        const SolLoopFact *fact = &lowerer->types->loop_facts[statement];
        if (fact->reachable_backedge
            && loop->as.loop_statement.decreases == SOL_AST_NONE
            && sol_contract_loop_owner_total(lowerer, fact)) {
            sol_contract_error(lowerer, "SOL-CONTRACT-006", loop->span,
                "a loop that can repeat needs 'decreases' unless its function declares the 'diverge' effect");
        }
        SolLoopInvariantId invariant = loop->as.loop_statement.first_invariant;
        size_t traversed = 0;
        while (invariant != SOL_AST_NONE) {
            if (invariant >= lowerer->syntax->loop_invariant_count
                || traversed++ >= lowerer->syntax->loop_invariant_count) {
                lowerer->malformed = true;
                break;
            }
            const SolLoopInvariant *entry
                = &lowerer->syntax->loop_invariants[invariant];
            SolSpan span = lowerer->syntax->expressions[entry->expression].span;
            lowerer->depth = 0;
            lowerer->depth_reported = false;
            sol_contract_expression(lowerer, entry->expression, false);
            sol_contract_append_loop_obligation(lowerer,
                SOL_LOOP_OBLIGATION_INVARIANT_ENTRY,
                statement, fact, entry->expression, span);
            sol_contract_append_loop_obligation(lowerer,
                SOL_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
                statement, fact, entry->expression, span);
            invariant = entry->next;
        }
        SolExprId decreases = loop->as.loop_statement.decreases;
        if (decreases != SOL_AST_NONE) {
            SolSpan span = lowerer->syntax->expressions[decreases].span;
            lowerer->depth = 0;
            lowerer->depth_reported = false;
            sol_contract_expression(lowerer, decreases, false);
            sol_contract_append_loop_obligation(lowerer,
                SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
                statement, fact, decreases, span);
            sol_contract_append_loop_obligation(lowerer,
                SOL_LOOP_OBLIGATION_DECREASES_STRICT,
                statement, fact, decreases, span);
        }
        if (lowerer->malformed || lowerer->allocation_failed) break;
    }
    if (!lowerer->allocation_failed && lowerer->contracts->loop_obligation_count > 1) {
        qsort(lowerer->contracts->loop_obligations,
            lowerer->contracts->loop_obligation_count,
            sizeof(*lowerer->contracts->loop_obligations),
            sol_contract_loop_obligation_compare);
        for (size_t index = 0;
            index < lowerer->contracts->loop_obligation_count;
            ++index) lowerer->contracts->loop_obligations[index].id = index;
    }
    lowerer->in_loop_specification = false;
}

bool sol_contract_lower(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    const SolEffectTable *effects,
    SolContractTable *contracts,
    SolDiagnostics *diagnostics
) {
    if (diagnostics == NULL) return false;
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL
        || types == NULL || effects == NULL || contracts == NULL) {
        sol_diagnostics_add(
            diagnostics,
            "SOL-INTERNAL-005",
            SOL_SEVERITY_ERROR,
            (SolSpan){0},
            "null compiler input passed to contract lowering"
        );
        return false;
    }
    SolContractLowerer lowerer = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .contracts = contracts,
        .diagnostics = diagnostics,
    };
    if (contracts->obligations != NULL || contracts->obligation_count != 0
        || contracts->snapshots != NULL || contracts->snapshot_count != 0
        || contracts->snapshot_capacity != 0 || contracts->expression_snapshots != NULL
        || contracts->expression_count != 0 || contracts->loop_obligations != NULL
        || contracts->loop_obligation_count != 0
        || contracts->loop_obligation_capacity != 0) {
        sol_contract_error(
            &lowerer,
            "SOL-INTERNAL-005",
            (SolSpan){0},
            "non-empty output table passed to contract lowering"
        );
        return false;
    }
    size_t count = syntax->contract_condition_count;
    if (count > SIZE_MAX / sizeof(*contracts->obligations)
        || syntax->expression_count > SIZE_MAX / sizeof(*contracts->expression_snapshots)) {
        return false;
    }
    if (!sol_resource_charge_arena(count)
        || !sol_resource_charge_arena(syntax->expression_count)) {
        lowerer.allocation_failed = true;
        return false;
    }
    contracts->obligations = calloc(count, sizeof(*contracts->obligations));
    contracts->expression_snapshots = malloc(
        syntax->expression_count * sizeof(*contracts->expression_snapshots)
    );
    if ((count != 0 && contracts->obligations == NULL)
        || (syntax->expression_count != 0 && contracts->expression_snapshots == NULL)) {
        lowerer.allocation_failed = true;
    }
    if (!lowerer.allocation_failed) {
        contracts->obligation_count = count;
        contracts->expression_count = syntax->expression_count;
        for (size_t index = 0; index < syntax->expression_count; ++index) {
            contracts->expression_snapshots[index] = SOL_AST_NONE;
        }
        for (size_t condition_id = 0; condition_id < count; ++condition_id) {
            const SolContractCondition *condition
                = &syntax->contract_conditions[condition_id];
            if (condition->owner_clause >= syntax->contract_clause_count) {
                lowerer.malformed = true;
                break;
            }
            const SolContractClause *clause
                = &syntax->contract_clauses[condition->owner_clause];
            SolObligation *obligation = &contracts->obligations[condition_id];
            *obligation = (SolObligation){
                .id = (SolObligationId)condition_id,
                .condition = condition_id,
                .owner_kind = clause->owner_kind,
                .owner = clause->owner,
                .kind = clause->kind,
                .predicate = condition->expression,
                .predicate_type = condition->expression == SOL_AST_NONE
                    ? (SolType){.kind = SOL_TYPE_BOOL}
                    : types->expressions[condition->expression],
                .pattern = condition->pattern,
                .error = condition->error,
                .span = condition->span,
                .result = sol_contract_result_binding(&lowerer, clause),
                .first_snapshot = contracts->snapshot_count,
            };
            lowerer.obligation = obligation;
            lowerer.depth = 0;
            lowerer.depth_reported = false;
            /* A `fails` line without `when` states no condition. */
            if (obligation->predicate == SOL_AST_NONE) continue;
            /* The error of a guard line is as pure as its condition. */
            if (obligation->error != SOL_AST_NONE) {
                sol_contract_expression(&lowerer, obligation->error, false);
                lowerer.depth = 0;
                lowerer.depth_reported = false;
                if (lowerer.malformed || lowerer.allocation_failed) break;
            }
            /* A measure is an Int64, checked by the type checker. */
            if (obligation->kind != SOL_CONTRACT_DECREASES
                && obligation->predicate_type.kind != SOL_TYPE_BOOL
                && obligation->predicate_type.kind != SOL_TYPE_ERROR) {
                sol_contract_error(
                    &lowerer,
                    "SOL-CONTRACT-001",
                    syntax->expressions[obligation->predicate].span,
                    "contract predicate must have type Bool"
                );
            }
            sol_contract_expression(&lowerer, obligation->predicate, false);
            if (lowerer.malformed || lowerer.allocation_failed) break;
        }
        if (!lowerer.malformed && !lowerer.allocation_failed) {
            sol_contract_lower_loops(&lowerer);
        }
    }
    if (lowerer.allocation_failed) diagnostics->allocation_failed = true;
    if (lowerer.malformed) {
        sol_contract_error(
            &lowerer,
            "SOL-INTERNAL-005",
            (SolSpan){0},
            "malformed semantic input encountered during contract lowering"
        );
    }
    return !lowerer.malformed && !lowerer.allocation_failed
        && !diagnostics->allocation_failed;
}
