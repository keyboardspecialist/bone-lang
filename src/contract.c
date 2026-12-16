#include "bone/contract.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    const BoneTypeTable *types;
    const BoneEffectTable *effects;
    BoneContractTable *contracts;
    BoneDiagnostics *diagnostics;
    BoneObligation *obligation;
    size_t depth;
    bool allocation_failed;
    bool depth_reported;
    bool in_loop_specification;
    bool validating_guard;
} BoneContractLowerer;

void bone_contract_table_init(BoneContractTable *table) {
    memset(table, 0, sizeof(*table));
}

void bone_contract_table_free(BoneContractTable *table) {
    free(table->obligations);
    free(table->snapshots);
    free(table->expression_snapshots);
    free(table->loop_obligations);
    memset(table, 0, sizeof(*table));
}

static void bone_contract_error(
    BoneContractLowerer *lowerer,
    const char *code,
    BoneSpan span,
    const char *message
) {
    bone_diagnostics_add(
        lowerer->diagnostics,
        lowerer->validating_guard ? "BONE-EFFECT-010" : code,
        BONE_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static bool bone_contract_span_valid(const BoneSource *source, BoneSpan span) {
    return span.start <= span.end && span.end <= source->length;
}

static bool bone_contract_span_text_equal(
    const BoneSource *source,
    BoneSpan span,
    const char *text
) {
    size_t length = span.end - span.start;
    return bone_contract_span_valid(source, span) && strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool bone_contract_append_snapshot(
    BoneContractLowerer *lowerer,
    BoneExprId old_expression,
    BoneExprId operand
) {
    BoneContractTable *table = lowerer->contracts;
    if (table->snapshot_count == table->snapshot_capacity) {
        size_t capacity = table->snapshot_capacity == 0
            ? 8
            : table->snapshot_capacity * 2;
        if (capacity < table->snapshot_capacity
            || capacity > SIZE_MAX / sizeof(*table->snapshots)) {
            lowerer->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(capacity - table->snapshot_capacity)) {
            lowerer->allocation_failed = true;
            return false;
        }
        BoneSnapshot *grown = realloc(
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
    BoneSnapshotId id = table->snapshot_count++;
    table->snapshots[id] = (BoneSnapshot){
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

static bool bone_contract_append_loop_obligation(
    BoneContractLowerer *lowerer,
    BoneLoopObligationKind kind,
    BoneStatementId statement,
    const BoneLoopFact *fact,
    BoneExprId expression,
    BoneSpan span
) {
    BoneContractTable *table = lowerer->contracts;
    if (table->loop_obligation_count == table->loop_obligation_capacity) {
        size_t capacity = table->loop_obligation_capacity == 0
            ? 8 : table->loop_obligation_capacity * 2;
        if (capacity < table->loop_obligation_capacity
            || capacity > SIZE_MAX / sizeof(*table->loop_obligations)) {
            lowerer->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(capacity - table->loop_obligation_capacity)) {
            lowerer->allocation_failed = true;
            return false;
        }
        BoneLoopObligation *grown = realloc(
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
    table->loop_obligations[id] = (BoneLoopObligation){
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

static void bone_contract_expression(
    BoneContractLowerer *lowerer,
    BoneExprId expression_id,
    bool in_old
);

static void bone_contract_arguments(
    BoneContractLowerer *lowerer,
    BoneArgumentId argument,
    bool in_old
) {
    while (argument != BONE_AST_NONE) {
        const BoneArgument *entry = &lowerer->syntax->arguments[argument];
        bone_contract_expression(lowerer, entry->value, in_old);
        argument = entry->next;
    }
}

static bool bone_contract_call_is_pure(
    const BoneContractLowerer *lowerer,
    const BoneExpr *call
) {
    BoneExprId callee_id = call->as.call.callee;
    BoneExprId call_id = (BoneExprId)(call - lowerer->syntax->expressions);
    if (bone_type_construction(lowerer->types, call_id) != NULL) return true;
    BoneType callee = lowerer->types->expressions[callee_id];
    if (callee.kind == BONE_TYPE_FUNCTION
        && callee.definition < lowerer->effects->function_count) {
        if (lowerer->effects->functions[callee.definition].effect_parameter
            != BONE_AST_NONE) {
            const BoneEffectCallInstantiation *entry = bone_effect_call_instantiation(
                lowerer->effects,
                (BoneExprId)(call - lowerer->syntax->expressions)
            );
            return entry != NULL && entry->function == callee.definition
                && entry->parameter == BONE_AST_NONE && entry->row_count == 0;
        }
        return lowerer->effects->functions[callee.definition].count == 0;
    }
    if (callee.kind == BONE_TYPE_CAPABILITY_OPERATION
        && callee.definition < lowerer->effects->capability_member_count) {
        return lowerer->effects->capability_members[callee.definition].count == 0;
    }
    if (callee.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && callee.definition < lowerer->types->function_type_count) {
        return lowerer->types->function_types[callee.definition].effect_parameter
                == BONE_AST_NONE
            && lowerer->types->function_types[callee.definition].effects.count == 0;
    }
    if (callee.kind == BONE_TYPE_TRAIT_METHOD) {
        const BoneMethodResolution *method = bone_type_method_resolution(
            lowerer->types, (BoneExprId)(call - lowerer->syntax->expressions)
        );
        size_t target = method != NULL
            && method->kind == BONE_METHOD_RESOLUTION_REQUIREMENT
            ? method->requirement
            : method != NULL ? method->method : BONE_AST_NONE;
        return target < lowerer->effects->trait_method_count
            && lowerer->effects->trait_methods[target].count == 0;
    }
    return callee.kind == BONE_TYPE_VARIANT;
}

/* Whether a parameter list has an `inout` parameter. */
static bool bone_contract_parameters_exclusive(
    const BoneContractLowerer *lowerer, BoneParameterId parameter
) {
    size_t traversed = 0;
    while (parameter != BONE_AST_NONE && parameter < lowerer->syntax->parameter_count
        && traversed++ < lowerer->syntax->parameter_count) {
        if (lowerer->syntax->parameters[parameter].access == BONE_ACCESS_EXCLUSIVE) {
            return true;
        }
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    return false;
}

/* Whether what the call calls takes an `inout` argument, and so writes to a
   place of its caller. */
static bool bone_contract_call_writes(
    const BoneContractLowerer *lowerer,
    const BoneExpr *call
) {
    BoneExprId call_id = (BoneExprId)(call - lowerer->syntax->expressions);
    BoneType callee = lowerer->types->expressions[call->as.call.callee];
    if (callee.kind == BONE_TYPE_FUNCTION && callee.definition < lowerer->syntax->item_count) {
        return bone_contract_parameters_exclusive(lowerer,
            lowerer->syntax->items[callee.definition].first_parameter);
    }
    if (callee.kind == BONE_TYPE_CAPABILITY_OPERATION
        && callee.definition < lowerer->syntax->capability_member_count) {
        return bone_contract_parameters_exclusive(lowerer,
            lowerer->syntax->capability_members[callee.definition].first_parameter);
    }
    if (callee.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && callee.definition < lowerer->types->function_type_count) {
        const BoneFunctionType *type = &lowerer->types->function_types[callee.definition];
        for (size_t index = 0; index < type->parameter_count; ++index) {
            if (type->accesses[index] == BONE_ACCESS_EXCLUSIVE) return true;
        }
        return false;
    }
    if (callee.kind == BONE_TYPE_TRAIT_METHOD) {
        const BoneMethodResolution *method = bone_type_method_resolution(
            lowerer->types, call_id);
        size_t target = method != NULL
            && method->kind == BONE_METHOD_RESOLUTION_REQUIREMENT
            ? method->requirement
            : method != NULL ? method->method : BONE_AST_NONE;
        return target < lowerer->syntax->trait_method_count
            && bone_contract_parameters_exclusive(lowerer,
                lowerer->syntax->trait_methods[target].first_parameter);
    }
    return false;
}

static void bone_contract_statements(
    BoneContractLowerer *lowerer,
    BoneStatementId statement,
    bool in_old
) {
    while (statement != BONE_AST_NONE) {
        const BoneStatement *entry = &lowerer->syntax->statements[statement];
        if (entry->kind == BONE_STATEMENT_FOR) {
            bone_contract_error(lowerer, "BONE-CONTRACT-002", entry->span,
                "loops are not allowed in contract or refinement predicates; "
                "'all', 'any', 'count' and 'sum' go through a list, a map or a range");
        }
        if (entry->kind == BONE_STATEMENT_RETURN) {
            bone_contract_error(
                lowerer,
                "BONE-CONTRACT-002",
                entry->span,
                "return is not allowed in a contract predicate"
            );
        }
        if (entry->kind == BONE_STATEMENT_ASSIGNMENT) {
            bone_contract_error(lowerer, "BONE-CONTRACT-002", entry->span,
                entry->as.assignment.operator_kind == BONE_TOKEN_EQUAL
                    ? "assignment is not allowed in contract or refinement predicates"
                    : "compound assignment is not allowed in contract or refinement predicates");
            bone_contract_expression(lowerer, entry->as.assignment.target, in_old);
        }
        if (entry->kind == BONE_STATEMENT_VAR) {
            bone_contract_error(lowerer, "BONE-CONTRACT-002", entry->span,
                "mutable bindings are not allowed in contract or refinement predicates");
        }
        if (entry->kind == BONE_STATEMENT_LOOP
            || entry->kind == BONE_STATEMENT_WHILE
            || entry->kind == BONE_STATEMENT_BREAK
            || entry->kind == BONE_STATEMENT_CONTINUE) {
            bone_contract_error(
                lowerer,
                "BONE-CONTRACT-002",
                entry->span,
                entry->kind == BONE_STATEMENT_LOOP
                    || entry->kind == BONE_STATEMENT_WHILE
                    ? "loops are not allowed in contract or refinement predicates"
                    : "loop exits are not allowed in contract or refinement predicates"
            );
        }
        if (entry->kind == BONE_STATEMENT_PANIC
            || entry->kind == BONE_STATEMENT_FAIL
            || entry->kind == BONE_STATEMENT_UNREACHABLE
            || entry->kind == BONE_STATEMENT_REQUIRE
            || (entry->kind == BONE_STATEMENT_LET
                && entry->as.let_statement.else_block != BONE_AST_NONE)) {
            bone_contract_error(lowerer, "BONE-CONTRACT-002", entry->span,
                "termination statements are not allowed in contract, refinement, or proof predicates");
        }
        BoneExprId value = entry->kind == BONE_STATEMENT_LOOP
                || entry->kind == BONE_STATEMENT_WHILE
            ? entry->as.loop_statement.body
            : entry->kind == BONE_STATEMENT_BREAK
                    || entry->kind == BONE_STATEMENT_CONTINUE
                    || entry->kind == BONE_STATEMENT_UNREACHABLE
                ? BONE_AST_NONE
            : entry->kind == BONE_STATEMENT_LET
                || entry->kind == BONE_STATEMENT_VAR
            ? entry->as.let_statement.value
            : entry->kind == BONE_STATEMENT_ASSIGNMENT
                ? entry->as.assignment.value
            : entry->kind == BONE_STATEMENT_FAIL
                ? entry->as.fail_statement.error
            : entry->kind == BONE_STATEMENT_PANIC
                ? entry->as.panic_statement.message
            : entry->kind == BONE_STATEMENT_REQUIRE
                ? entry->as.require_statement.fallback_block
                : entry->as.expression;
        if (entry->kind == BONE_STATEMENT_WHILE) {
            bone_contract_expression(
                lowerer, entry->as.loop_statement.condition, in_old
            );
        } else if (entry->kind == BONE_STATEMENT_REQUIRE) {
            bone_contract_expression(
                lowerer, entry->as.require_statement.condition, in_old
            );
        }
        if (value != BONE_AST_NONE) bone_contract_expression(lowerer, value, in_old);
        if (entry->kind == BONE_STATEMENT_LET
            && entry->as.let_statement.else_block != BONE_AST_NONE) {
            bone_contract_expression(lowerer, entry->as.let_statement.else_block, in_old);
        }
        statement = entry->next;
    }
}

/*
 * The first name `old(operand)` reads that does not exist on entry: a local
 * other than a parameter, bound in the contract outside the operand (by a
 * quantifier, a block's `let` or a `match` arm). The snapshot is taken once,
 * on entry, before any such name has a value. Names the operand binds itself
 * are evaluated with it and are fine.
 */
static const BoneHirLocal *bone_contract_old_reads_later_name(
    const BoneContractLowerer *lowerer, BoneExprId operand
) {
    const BoneSyntaxTree *syntax = lowerer->syntax;
    const BoneHirModule *hir = lowerer->hir;
    BoneSpan within = syntax->expressions[operand].span;
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const BoneExpr *path = &syntax->expressions[index];
        if (path->kind != BONE_EXPR_PATH || path->span.start < within.start
            || path->span.end > within.end || index >= hir->resolution_count) {
            continue;
        }
        BoneResolution resolution = hir->resolutions[index];
        if (resolution.kind != BONE_RESOLUTION_LOCAL || resolution.target >= hir->local_count) {
            continue;
        }
        const BoneHirLocal *local = &hir->locals[resolution.target];
        if (local->kind != BONE_LOCAL_PARAMETER
            && (local->name.start < within.start || local->name.end > within.end)) {
            return local;
        }
    }
    return NULL;
}

static void bone_contract_expression(
    BoneContractLowerer *lowerer,
    BoneExprId expression_id,
    bool in_old
) {
    if (lowerer->depth >= 256) {
        if (!lowerer->depth_reported) {
            bone_contract_error(
                lowerer,
                "BONE-CONTRACT-004",
                lowerer->syntax->expressions[expression_id].span,
                "contract expression exceeds the lowering limit of 256"
            );
            lowerer->depth_reported = true;
        }
        return;
    }
    ++lowerer->depth;
    const BoneExpr *expression = &lowerer->syntax->expressions[expression_id];
    switch (expression->kind) {
        case BONE_EXPR_UNARY:
            bone_contract_expression(lowerer, expression->as.unary.operand, in_old);
            break;
        case BONE_EXPR_BINARY:
            bone_contract_expression(lowerer, expression->as.binary.left, in_old);
            bone_contract_expression(lowerer, expression->as.binary.right, in_old);
            break;
        case BONE_EXPR_CALL:
            if (!bone_contract_call_is_pure(lowerer, expression)) {
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-002",
                    expression->span,
                    "contract predicates may only call pure functions or operations"
                );
            } else if (bone_contract_call_writes(lowerer, expression)) {
                /* A contract reads the state it describes; it does not
                   change it. */
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-002",
                    expression->span,
                    "contract predicates cannot call a function or operation that "
                    "takes an inout argument"
                );
            }
            bone_contract_expression(lowerer, expression->as.call.callee, in_old);
            bone_contract_arguments(lowerer, expression->as.call.first_argument, in_old);
            break;
        case BONE_EXPR_TYPE_APPLICATION:
            bone_contract_expression(
                lowerer,
                expression->as.type_application.base,
                in_old
            );
            break;
        case BONE_EXPR_TUPLE:
            bone_contract_arguments(lowerer, expression->as.tuple.first_element, in_old);
            break;
        case BONE_EXPR_FIELD:
            bone_contract_expression(lowerer, expression->as.field.base, in_old);
            break;
        case BONE_EXPR_RECORD:
            bone_contract_expression(lowerer, expression->as.record.type, in_old);
            bone_contract_arguments(lowerer, expression->as.record.first_field, in_old);
            break;
        case BONE_EXPR_RECORD_UPDATE:
            bone_contract_expression(lowerer, expression->as.record_update.base, in_old);
            bone_contract_arguments(
                lowerer, expression->as.record_update.first_field, in_old);
            break;
        case BONE_EXPR_IF:
            bone_contract_expression(lowerer, expression->as.if_expr.condition, in_old);
            bone_contract_expression(lowerer, expression->as.if_expr.then_branch, in_old);
            bone_contract_expression(lowerer, expression->as.if_expr.else_branch, in_old);
            break;
        case BONE_EXPR_MATCH: {
            bone_contract_expression(lowerer, expression->as.match_expr.scrutinee, in_old);
            BoneMatchArmId arm = expression->as.match_expr.first_arm;
            while (arm != BONE_AST_NONE) {
                const BoneMatchArm *entry = &lowerer->syntax->match_arms[arm];
                if (entry->guard != BONE_AST_NONE) {
                    bone_contract_expression(lowerer, entry->guard, in_old);
                }
                bone_contract_expression(
                    lowerer,
                    entry->value,
                    in_old
                );
                arm = entry->next;
            }
            break;
        }
        case BONE_EXPR_BLOCK:
            bone_contract_statements(lowerer, expression->as.block.first_statement, in_old);
            break;
        case BONE_EXPR_TRY: {
            /* A predicate cannot fail, so there is nothing to try. */
            bone_contract_error(
                lowerer,
                "BONE-CONTRACT-002",
                expression->span,
                "'try' is not allowed in a contract predicate"
            );
            bone_contract_expression(lowerer, expression->as.try_expr.call, in_old);
            BoneMatchArmId arm = expression->as.try_expr.first_arm;
            while (arm != BONE_AST_NONE) {
                const BoneMatchArm *entry = &lowerer->syntax->match_arms[arm];
                if (entry->guard != BONE_AST_NONE) {
                    bone_contract_expression(lowerer, entry->guard, in_old);
                }
                bone_contract_expression(lowerer, entry->value, in_old);
                arm = entry->next;
            }
            break;
        }
        case BONE_EXPR_RESULT:
            if (lowerer->validating_guard) {
                break;
            }
            if (lowerer->in_loop_specification) {
                bone_contract_error(lowerer, "BONE-CONTRACT-003", expression->span,
                    "result is unavailable in a loop specification");
            } else if (lowerer->obligation->owner_kind == BONE_CONTRACT_OWNER_TYPE) {
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "result is unavailable in a refinement predicate"
                );
            } else if (in_old) {
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "old(result) is not a valid entry-state snapshot"
                );
            }
            break;
        case BONE_EXPR_OLD:
            if (lowerer->validating_guard) {
                bone_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (lowerer->in_loop_specification) {
                bone_contract_error(lowerer, "BONE-CONTRACT-003", expression->span,
                    "old is unavailable in a loop specification");
                bone_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (lowerer->obligation->owner_kind == BONE_CONTRACT_OWNER_TYPE) {
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "old is unavailable in a refinement predicate"
                );
                bone_contract_expression(lowerer, expression->as.old_expression, true);
                break;
            }
            if (in_old) {
                bone_contract_error(
                    lowerer,
                    "BONE-CONTRACT-003",
                    expression->span,
                    "nested old expressions are not allowed"
                );
            }
            const BoneHirLocal *later = bone_contract_old_reads_later_name(
                lowerer, expression->as.old_expression);
            if (later != NULL) {
                bone_diagnostics_add(lowerer->diagnostics, "BONE-CONTRACT-003",
                    BONE_SEVERITY_ERROR, expression->span,
                    "old(...) is taken once, on entry, so it can read parameters "
                    "but not '%.*s', which the contract binds; take old of the "
                    "whole parameter, as in old(items)[index]",
                    (int)(later->name.end - later->name.start),
                    lowerer->source->text + later->name.start);
            }
            bone_contract_append_snapshot(
                lowerer,
                expression_id,
                expression->as.old_expression
            );
            bone_contract_expression(lowerer, expression->as.old_expression, true);
            break;
        case BONE_EXPR_COLLECTION:
            bone_contract_arguments(lowerer, expression->as.collection.first_element, in_old);
            break;
        case BONE_EXPR_ITERATION: {
            bone_contract_expression(lowerer, expression->as.iteration.source, in_old);
            if (expression->as.iteration.range_end != BONE_AST_NONE) {
                bone_contract_expression(lowerer, expression->as.iteration.range_end, in_old);
            }
            bone_contract_expression(lowerer, expression->as.iteration.body, in_old);
            break;
        }
        default:
            break;
    }
    --lowerer->depth;
}

static bool bone_contract_span_within(BoneSpan inner, BoneSpan outer) {
    return inner.start >= outer.start && inner.end <= outer.end;
}

/* Whether span lies in the predicate at outer, and not in a lambda written
   in it. */
static bool bone_contract_span_in(
    const BoneSyntaxTree *syntax, BoneSpan span, BoneSpan outer
) {
    if (!bone_contract_span_within(span, outer)) return false;
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const BoneExpr *lambda = &syntax->expressions[index];
        if (lambda->kind == BONE_EXPR_LAMBDA
            && bone_contract_span_within(lambda->span, outer)
            && bone_contract_span_within(span, lambda->span)) return false;
    }
    return true;
}

bool bone_contract_in_predicate(
    const BoneSyntaxTree *syntax,
    BoneSpan span,
    BoneExprId own
) {
    for (size_t arm = 0; arm < syntax->match_arm_count; ++arm) {
        BoneExprId guard = syntax->match_arms[arm].guard;
        if (guard < syntax->expression_count && guard != own
            && bone_contract_span_in(syntax, span, syntax->expressions[guard].span)) return true;
    }
    for (size_t index = 0; index < syntax->contract_condition_count; ++index) {
        BoneExprId parts[2] = {
            syntax->contract_conditions[index].expression,
            syntax->contract_conditions[index].error,
        };
        for (size_t part = 0; part < 2; ++part) {
            if (parts[part] < syntax->expression_count && bone_contract_span_in(
                    syntax, span, syntax->expressions[parts[part]].span)) return true;
        }
    }
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const BoneExpr *outer = &syntax->expressions[index];
        if (outer->kind == BONE_EXPR_ITERATION
            && outer->as.iteration.kind != BONE_ITERATION_FOR
            && outer->as.iteration.body < syntax->expression_count
            && outer->as.iteration.body != own
            && bone_contract_span_in(syntax, span,
                syntax->expressions[outer->as.iteration.body].span)) return true;
    }
    for (size_t index = 0; index < syntax->statement_count; ++index) {
        const BoneStatement *loop = &syntax->statements[index];
        if (loop->kind != BONE_STATEMENT_LOOP && loop->kind != BONE_STATEMENT_WHILE) continue;
        if (loop->as.loop_statement.decreases < syntax->expression_count
            && bone_contract_span_in(syntax, span,
                syntax->expressions[loop->as.loop_statement.decreases].span)) return true;
        if (loop->as.loop_statement.invariant_span.end > loop->as.loop_statement.invariant_span.start
            && bone_contract_span_in(syntax, span, loop->as.loop_statement.invariant_span)) {
            return true;
        }
    }
    return false;
}

bool bone_contract_validate_guard(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    BoneExprId guard,
    BoneDiagnostics *diagnostics
) {
    if (source == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL || diagnostics == NULL || guard >= syntax->expression_count) {
        return false;
    }
    BoneContractLowerer lowerer = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .diagnostics = diagnostics,
        .validating_guard = true,
    };
    bone_contract_expression(&lowerer, guard, false);
    return !lowerer.allocation_failed && !diagnostics->allocation_failed;
}

static BoneType bone_contract_owner_result(
    const BoneContractLowerer *lowerer,
    const BoneContractClause *clause
) {
    if (clause->owner_kind == BONE_CONTRACT_OWNER_ITEM) {
        return lowerer->types->definitions[clause->owner];
    }
    if (clause->owner_kind == BONE_CONTRACT_OWNER_TYPE) {
        return (BoneType){.kind = BONE_TYPE_ERROR};
    }
    if (clause->owner_kind == BONE_CONTRACT_OWNER_TRAIT_METHOD) {
        /* A trait's clauses keep `Self` abstract. */
        const BoneTraitMethod *method = &lowerer->syntax->trait_methods[clause->owner];
        BoneType declared = lowerer->types->declared_types[method->return_type_id];
        return declared.kind == BONE_TYPE_SELF
            && lowerer->syntax->items[method->owner_item].kind == BONE_ITEM_IMPLEMENTATION
            ? lowerer->types->implementation_targets[method->owner_item] : declared;
    }
    const BoneCapabilityMember *member
        = &lowerer->syntax->capability_members[clause->owner];
    return lowerer->types->declared_types[member->return_type_id];
}

static BoneResultBinding bone_contract_result_binding(
    const BoneContractLowerer *lowerer,
    const BoneContractClause *clause
) {
    BoneResultBinding binding = {0};
    if (clause->owner_kind == BONE_CONTRACT_OWNER_TYPE
        || clause->kind != BONE_CONTRACT_ENSURES) {
        return binding;
    }
    binding.available = true;
    binding.type = bone_contract_owner_result(lowerer, clause);
    return binding;
}

static bool bone_contract_effect_row_total(
    const BoneContractLowerer *lowerer,
    const BoneEffectRow *row
) {
    if (row == NULL) return false;
    for (size_t index = 0; index < row->count; ++index) {
        const BoneEffectAtom *atom = &row->atoms[index];
        if (atom->argument_kind == BONE_EFFECT_ATOM_NO_ARGUMENT
            && bone_contract_span_text_equal(lowerer->source, atom->name, "diverge")) {
            return false;
        }
    }
    return true;
}

static bool bone_contract_loop_owner_total(
    const BoneContractLowerer *lowerer,
    const BoneLoopFact *fact
) {
    if (fact->owner_member != BONE_AST_NONE) {
        return bone_contract_effect_row_total(
            lowerer, &lowerer->effects->capability_members[fact->owner_member]);
    }
    if (fact->owner_trait_method != BONE_AST_NONE) {
        return bone_contract_effect_row_total(
            lowerer, &lowerer->effects->trait_methods[fact->owner_trait_method]);
    }
    return bone_contract_effect_row_total(
        lowerer, &lowerer->effects->functions[fact->owner]);
}

static int bone_contract_loop_obligation_compare(const void *left, const void *right) {
    const BoneLoopObligation *a = left;
    const BoneLoopObligation *b = right;
    if (a->span.start != b->span.start) return a->span.start < b->span.start ? -1 : 1;
    if (a->span.end != b->span.end) return a->span.end < b->span.end ? -1 : 1;
    if (a->loop_statement != b->loop_statement) {
        return a->loop_statement < b->loop_statement ? -1 : 1;
    }
    return (int)a->kind - (int)b->kind;
}

static void bone_contract_lower_loops(BoneContractLowerer *lowerer) {
    lowerer->in_loop_specification = true;
    lowerer->obligation = NULL;
    for (BoneStatementId statement = 0;
        statement < lowerer->syntax->statement_count;
        ++statement) {
        const BoneStatement *loop = &lowerer->syntax->statements[statement];
        if (loop->kind != BONE_STATEMENT_LOOP && loop->kind != BONE_STATEMENT_WHILE) continue;
        /* A loop in a predicate is reported as one. */
        if (bone_contract_in_predicate(lowerer->syntax, loop->span, BONE_AST_NONE)) continue;
        const BoneLoopFact *fact = &lowerer->types->loop_facts[statement];
        if (fact->reachable_backedge
            && loop->as.loop_statement.decreases == BONE_AST_NONE
            && bone_contract_loop_owner_total(lowerer, fact)) {
            bone_contract_error(lowerer, "BONE-CONTRACT-006", loop->span,
                "a loop that can repeat needs 'decreases' unless its function declares the 'diverge' effect");
        }
        BoneLoopInvariantId invariant = loop->as.loop_statement.first_invariant;
        while (invariant != BONE_AST_NONE) {
            const BoneLoopInvariant *entry
                = &lowerer->syntax->loop_invariants[invariant];
            BoneSpan span = lowerer->syntax->expressions[entry->expression].span;
            lowerer->depth = 0;
            lowerer->depth_reported = false;
            bone_contract_expression(lowerer, entry->expression, false);
            bone_contract_append_loop_obligation(lowerer,
                BONE_LOOP_OBLIGATION_INVARIANT_ENTRY,
                statement, fact, entry->expression, span);
            bone_contract_append_loop_obligation(lowerer,
                BONE_LOOP_OBLIGATION_INVARIANT_PRESERVATION,
                statement, fact, entry->expression, span);
            invariant = entry->next;
        }
        BoneExprId decreases = loop->as.loop_statement.decreases;
        if (decreases != BONE_AST_NONE) {
            BoneSpan span = lowerer->syntax->expressions[decreases].span;
            lowerer->depth = 0;
            lowerer->depth_reported = false;
            bone_contract_expression(lowerer, decreases, false);
            bone_contract_append_loop_obligation(lowerer,
                BONE_LOOP_OBLIGATION_DECREASES_NONNEGATIVE,
                statement, fact, decreases, span);
            bone_contract_append_loop_obligation(lowerer,
                BONE_LOOP_OBLIGATION_DECREASES_STRICT,
                statement, fact, decreases, span);
        }
        if (lowerer->allocation_failed) break;
    }
    if (!lowerer->allocation_failed && lowerer->contracts->loop_obligation_count > 1) {
        qsort(lowerer->contracts->loop_obligations,
            lowerer->contracts->loop_obligation_count,
            sizeof(*lowerer->contracts->loop_obligations),
            bone_contract_loop_obligation_compare);
        for (size_t index = 0;
            index < lowerer->contracts->loop_obligation_count;
            ++index) lowerer->contracts->loop_obligations[index].id = index;
    }
    lowerer->in_loop_specification = false;
}

bool bone_contract_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    BoneContractTable *contracts,
    BoneDiagnostics *diagnostics
) {
    if (diagnostics == NULL) return false;
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL
        || types == NULL || effects == NULL || contracts == NULL) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-INTERNAL-005",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "null compiler input passed to contract lowering"
        );
        return false;
    }
    BoneContractLowerer lowerer = {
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
        bone_contract_error(
            &lowerer,
            "BONE-INTERNAL-005",
            (BoneSpan){0},
            "non-empty output table passed to contract lowering"
        );
        return false;
    }
    size_t count = syntax->contract_condition_count;
    if (count > SIZE_MAX / sizeof(*contracts->obligations)
        || syntax->expression_count > SIZE_MAX / sizeof(*contracts->expression_snapshots)) {
        return false;
    }
    if (!bone_resource_charge_arena(count)
        || !bone_resource_charge_arena(syntax->expression_count)) {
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
            contracts->expression_snapshots[index] = BONE_AST_NONE;
        }
        for (size_t condition_id = 0; condition_id < count; ++condition_id) {
            const BoneContractCondition *condition
                = &syntax->contract_conditions[condition_id];
            const BoneContractClause *clause
                = &syntax->contract_clauses[condition->owner_clause];
            BoneObligation *obligation = &contracts->obligations[condition_id];
            *obligation = (BoneObligation){
                .id = (BoneObligationId)condition_id,
                .condition = condition_id,
                .owner_kind = clause->owner_kind,
                .owner = clause->owner,
                .kind = clause->kind,
                .predicate = condition->expression,
                .predicate_type = condition->expression == BONE_AST_NONE
                    ? (BoneType){.kind = BONE_TYPE_BOOL}
                    : types->expressions[condition->expression],
                .pattern = condition->pattern,
                .error = condition->error,
                .span = condition->span,
                .result = bone_contract_result_binding(&lowerer, clause),
                .first_snapshot = contracts->snapshot_count,
            };
            lowerer.obligation = obligation;
            lowerer.depth = 0;
            lowerer.depth_reported = false;
            /* A `fails` line without `when` states no condition. */
            if (obligation->predicate == BONE_AST_NONE) continue;
            /* The error of a guard line is as pure as its condition. */
            if (obligation->error != BONE_AST_NONE) {
                bone_contract_expression(&lowerer, obligation->error, false);
                lowerer.depth = 0;
                lowerer.depth_reported = false;
                if (lowerer.allocation_failed) break;
            }
            /* A measure is an Int64, checked by the type checker. */
            if (obligation->kind != BONE_CONTRACT_DECREASES
                && obligation->predicate_type.kind != BONE_TYPE_BOOL
                && obligation->predicate_type.kind != BONE_TYPE_ERROR) {
                bone_contract_error(
                    &lowerer,
                    "BONE-CONTRACT-001",
                    syntax->expressions[obligation->predicate].span,
                    "contract predicate must have type Bool"
                );
            }
            bone_contract_expression(&lowerer, obligation->predicate, false);
            if (lowerer.allocation_failed) break;
        }
        if (!lowerer.allocation_failed) {
            bone_contract_lower_loops(&lowerer);
        }
    }
    if (lowerer.allocation_failed) diagnostics->allocation_failed = true;
    return !lowerer.allocation_failed && !diagnostics->allocation_failed;
}
