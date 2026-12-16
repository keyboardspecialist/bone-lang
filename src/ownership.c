#include "bone/ownership.h"

#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

/*
 * Value semantics: data is copied, so only two things are checked here.
 * Capabilities, and the records, enums and tuples that hold one in a field
 * declared with such a type, are move-only, and so is a bound capability
 * operation (`console.write` taken as a value), which carries the authority
 * of its receiver: using one by value moves it out of its local, and the
 * local cannot be used again. A function value that is not bound to a
 * capability is data like any other. And the places passed to one call must
 * not overlap when one of them is `inout`. An `inout` argument must be a
 * place; a `borrow` argument may be any value, and is a place the call takes
 * only when it is a place in a local that is not an element of a list or map.
 */

typedef struct OwnershipLoop OwnershipLoop;

struct OwnershipLoop {
    OwnershipLoop *parent;
    bool *break_moved;
    bool *back_moved;
    bool has_break;
    bool has_back;
};

typedef struct {
    const BoneIr *ir;
    BoneDiagnostics *diagnostics;
    BoneIrLocalUse *uses;
    /* Indexed by BoneIrTypeId. */
    bool *move_only;
    BoneIrExpressionId *loan_places;
    BoneAccessMode *loan_modes;
    size_t loan_count;
    /* The loans from call_loans on are those of the call whose arguments
       are being analyzed; the ones before, of the calls around it. */
    size_t call_loans;
    BoneIrDefinitionId owner;
    /* The moved states cover the locals of the callable being analyzed:
       slots[local] is the local's index among the locals of its owner, and
       local_count is how many locals the owner has. */
    size_t *slots;
    size_t local_count;
    OwnershipLoop *loop;
} Ownership;

/* Where a local's moved state is, or NULL for a local of another callable. */
static bool *moved_state(Ownership *analysis, bool *moved, BoneIrLocalId local) {
    if (local >= analysis->ir->local_count
        || analysis->ir->locals[local].owner != analysis->owner) return NULL;
    return &moved[analysis->slots[local]];
}

static bool was_moved(Ownership *analysis, bool *moved, BoneIrLocalId local) {
    const bool *state = moved_state(analysis, moved, local);
    return state != NULL && *state;
}

/* What is not a place in a local, such as a call's result, passed inout. */
#define TEMPORARY_AS_INOUT \
    "a temporary value cannot be passed as inout: store it in a var first"
#define TEMPORARY_AS_INOUT_RECEIVER \
    "a temporary value cannot be passed as an inout receiver: store it in a var first"

static bool ownership_error_code(Ownership *analysis, BoneSpan span,
    const char *code, const char *message) {
    if (analysis->diagnostics != NULL) {
        bone_diagnostics_add(analysis->diagnostics,
            code, BONE_SEVERITY_ERROR, span, "%s", message);
    }
    return false;
}

static bool ownership_error(Ownership *analysis, BoneSpan span,
    const char *message) {
    return ownership_error_code(analysis, span, "BONE-OWNERSHIP-001", message);
}

static bool ownership_internal(Ownership *analysis, BoneSpan span,
    const char *message) {
    if (analysis->diagnostics != NULL) {
        bone_diagnostics_add(analysis->diagnostics, "BONE-INTERNAL-006",
            BONE_SEVERITY_ERROR, span, "%s", message);
    }
    return false;
}

static bool ownership_allocation_error(Ownership *analysis, BoneSpan span,
    const char *message) {
    if (analysis->diagnostics != NULL)
        analysis->diagnostics->allocation_failed = true;
    return ownership_internal(analysis, span, message);
}

/* Whether a type is move-only, given which types and definitions are known
   to be. A type parameter stands for data, so a generic type is judged by its
   declared fields alone. */
static bool type_move_only(const BoneIr *ir, BoneIrTypeId id, const bool *types,
    const bool *definitions) {
    if (id >= ir->type_count) return true;
    const BoneIrType *type = &ir->types[id];
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
        case BONE_IR_TYPE_BOOL:
        case BONE_IR_TYPE_TEXT:
        case BONE_IR_TYPE_UNIT:
        case BONE_IR_TYPE_NEVER:
        case BONE_IR_TYPE_PARAMETER:
        case BONE_IR_TYPE_SELF:
        /* Whether a function value is a bound operation is a fact about the
           value, not its type; see value_is_move_only. */
        case BONE_IR_TYPE_FUNCTION:
            return false;
        case BONE_IR_TYPE_TUPLE:
            if (type->argument_offset > ir->type_id_count
                || type->argument_count > ir->type_id_count - type->argument_offset) {
                return true;
            }
            for (size_t index = 0; index < type->argument_count; ++index) {
                BoneIrTypeId element = ir->type_ids[type->argument_offset + index];
                if (element >= ir->type_count || types[element]) return true;
            }
            return false;
        case BONE_IR_TYPE_NOMINAL:
            return type->definition >= ir->definition_count
                || definitions[type->definition];
    }
    return true;
}

static bool field_move_only(const BoneIr *ir, BoneIrTypeId id, const bool *types) {
    return id >= ir->type_count || types[id];
}

static bool definition_move_only(const BoneIr *ir, const BoneIrDefinition *definition,
    const bool *types) {
    switch (definition->kind) {
        case BONE_IR_DEFINITION_RECORD:
            for (size_t index = 0; index < definition->fields.count; ++index) {
                if (field_move_only(ir, ir->fields[definition->fields.offset + index].type,
                        types)) return true;
            }
            return false;
        case BONE_IR_DEFINITION_ENUM:
            for (size_t variant = 0; variant < definition->variants.count; ++variant) {
                BoneIrSlice fields
                    = ir->variants[definition->variants.offset + variant].fields;
                for (size_t field = 0; field < fields.count; ++field) {
                    if (field_move_only(ir, ir->fields[fields.offset + field].type,
                            types)) return true;
                }
            }
            return false;
        case BONE_IR_DEFINITION_DISTINCT:
        case BONE_IR_DEFINITION_REFINED:
            return field_move_only(ir, definition->representation, types);
        default:
            /* A capability; nothing else is the definition of a value's type. */
            return true;
    }
}

/* The least fixed point over types and definitions together, so a recursive
   type is decided by its other members and a type nested to any depth is
   decided exactly. Each round that changes anything marks one more type or
   definition, so this ends. */
static bool compute_move_only(const BoneIr *ir, bool *types) {
    bool *definitions = ir->definition_count == 0 ? NULL
        : calloc(ir->definition_count, sizeof(*definitions));
    if (ir->definition_count != 0 && definitions == NULL) return false;
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t id = 0; id < ir->type_count; ++id) {
            if (types[id] || !type_move_only(ir, id, types, definitions)) continue;
            types[id] = true;
            changed = true;
        }
        for (size_t index = 0; index < ir->definition_count; ++index) {
            if (definitions[index]
                || !definition_move_only(ir, &ir->definitions[index], types)) continue;
            definitions[index] = true;
            changed = true;
        }
    }
    free(definitions);
    return true;
}

/* A value is move-only when its type is, or when it is a bound operation:
   one whose receiver the compiler tracks. */
static bool value_is_move_only(Ownership *analysis, const BoneIrExpression *expression) {
    return expression->type >= analysis->ir->type_count
        || analysis->move_only[expression->type]
        || expression->operation_roots.count != 0;
}

static bool analyze_expression_inner(Ownership *analysis, BoneIrExpressionId id,
    bool *moved, BoneAccessMode access, bool *reachable);

static bool analyze_expression(Ownership *analysis, BoneIrExpressionId id,
    bool *moved, BoneAccessMode access, bool *reachable) {
    bool valid = analyze_expression_inner(analysis, id, moved, access, reachable);
    if (valid && *reachable && id < analysis->ir->expression_count
        && analysis->ir->expressions[id].type < analysis->ir->type_count
        && analysis->ir->types[analysis->ir->expressions[id].type].kind
            == BONE_IR_TYPE_NEVER) {
        *reachable = false;
    }
    return valid;
}

static const BoneIrPlace *expression_place(
    const BoneIr *ir, BoneIrExpressionId id
) {
    if (id >= ir->expression_count || ir->expressions[id].kind != BONE_IR_EXPR_PLACE
        || ir->expressions[id].as.place >= ir->place_count) return NULL;
    return &ir->places[ir->expressions[id].as.place];
}

static bool local_place(
    const BoneIr *ir, BoneIrExpressionId id, BoneIrLocalId *local
) {
    const BoneIrPlace *place = expression_place(ir, id);
    if (place == NULL || place->root_kind != BONE_IR_PLACE_ROOT_LOCAL
        || place->local >= ir->local_count) return false;
    if (local != NULL) *local = place->local;
    return true;
}

static bool path_prefix(const BoneIr *ir, const BoneIrPlace *prefix,
    const BoneIrPlace *path) {
    if (prefix->local != path->local
        || prefix->projections.count > path->projections.count) return false;
    for (size_t index = 0; index < prefix->projections.count; ++index) {
        const BoneIrProjection *left
            = &ir->projections[prefix->projections.offset + index];
        const BoneIrProjection *right
            = &ir->projections[path->projections.offset + index];
        if (left->kind != right->kind
            || (left->kind == BONE_IR_PROJECTION_FIELD && left->field != right->field)
            || (left->kind == BONE_IR_PROJECTION_TUPLE_FIELD
                && left->ordinal != right->ordinal)) return false;
    }
    return true;
}

static bool paths_overlap(const BoneIr *ir, BoneIrExpressionId left,
    BoneIrExpressionId right) {
    const BoneIrPlace *a = expression_place(ir, left);
    const BoneIrPlace *b = expression_place(ir, right);
    return a != NULL && b != NULL && a->root_kind == BONE_IR_PLACE_ROOT_LOCAL
        && b->root_kind == BONE_IR_PLACE_ROOT_LOCAL
        && (path_prefix(ir, a, b) || path_prefix(ir, b, a));
}

/* Whether the place overlaps one that a call being evaluated takes. */
static bool loaned(Ownership *analysis, BoneIrExpressionId id) {
    for (size_t index = 0; index < analysis->loan_count; ++index) {
        if (paths_overlap(analysis->ir, id, analysis->loan_places[index])) return true;
    }
    return false;
}

static bool used_after_move(Ownership *analysis, BoneIrLocalId local, BoneSpan span) {
    char message[256];
    snprintf(message, sizeof(message), "'%s' is used after it was moved",
        analysis->ir->locals[local].name);
    return ownership_error(analysis, span, message);
}

static bool analyze_assignment(Ownership *analysis, const BoneIrStatement *statement,
    bool *moved, bool *reachable) {
    BoneIrLocalId target_local = BONE_IR_NONE;
    if (!local_place(analysis->ir, statement->target, &target_local)) {
        return ownership_internal(analysis, statement->span,
            "assignment target metadata is out of range");
    }
    /* The type checker has made sure the target is rooted in a `var` or an
       `inout` parameter of this body (BONE-TYPE-025). */
    const BoneIrExpression *target = &analysis->ir->expressions[statement->target];
    /* The indexes of the target are evaluated before the right-hand side. */
    const BoneIrPlace *place = expression_place(analysis->ir, statement->target);
    for (size_t index = 0; *reachable && index < place->projections.count; ++index) {
        const BoneIrProjection *projection
            = &analysis->ir->projections[place->projections.offset + index];
        if (projection->kind == BONE_IR_PROJECTION_INDEX
            && !analyze_expression(analysis, projection->index, moved,
                BONE_ACCESS_OWNED, reachable)) return false;
    }
    if (!*reachable) return true;
    if (!analyze_expression(analysis, statement->expression, moved,
            BONE_ACCESS_OWNED, reachable)) return false;
    if (!*reachable) return true;
    /* The type checker lets no assignment replace a capability or function
       value, so a moved local never gets a value again. */
    if (was_moved(analysis, moved, target_local)) {
        return used_after_move(analysis, target_local, target->span);
    }
    if (loaned(analysis, statement->target)) {
        return ownership_error_code(analysis, statement->span, "BONE-OWNERSHIP-003",
            "an argument assigns to a place its call takes as inout or borrow");
    }
    analysis->uses[statement->target] = BONE_IR_LOCAL_USE_UPDATE;
    return true;
}

/* An argument passed `inout` whose root is a local that cannot be written:
   BONE-OWNERSHIP-004, naming the kind of local. */
static bool inout_not_writable(Ownership *analysis, BoneSpan span, BoneIrLocalId local) {
    const BoneIrLocal *root = &analysis->ir->locals[local];
    const char *kind = "a name bound by a pattern";
    const char *before = "copy '";
    const char *after = "' into a var";
    if (root->kind == BONE_IR_LOCAL_CAPTURE) {
        kind = "a name a lambda captures";
        before = "the lambda holds a copy of '";
        after = "'";
    } else if (root->kind == BONE_IR_LOCAL_BINDING) {
        kind = "a let binding";
        before = "declare '";
        after = "' with var";
    } else if (root->kind == BONE_IR_LOCAL_PARAMETER) {
        kind = root->access == BONE_ACCESS_SHARED
            ? "a borrow parameter" : "a by-value parameter";
        after = "' into a var, or make it an inout parameter";
    }
    if (analysis->diagnostics != NULL) {
        bone_diagnostics_add(analysis->diagnostics, "BONE-OWNERSHIP-004",
            BONE_SEVERITY_ERROR, span, "%s cannot be passed as inout: %s%s%s",
            kind, before, root->name, after);
    }
    return false;
}

static bool begin_loan(Ownership *analysis, BoneIrExpressionId id,
    bool *moved, BoneAccessMode access) {
    BoneIrLocalId local = BONE_IR_NONE;
    if (!local_place(analysis->ir, id, &local)) {
        return ownership_error_code(analysis, id < analysis->ir->expression_count
            ? analysis->ir->expressions[id].span : (BoneSpan){0},
            "BONE-OWNERSHIP-004", TEMPORARY_AS_INOUT);
    }
    const BoneIrExpression *expression = &analysis->ir->expressions[id];
    if (was_moved(analysis, moved, local)) {
        return used_after_move(analysis, local, expression->span);
    }
    /* An element of a list or map cannot be passed `inout`: its index would
       be evaluated for the call and again for the write-back. One passed by
       `borrow` is copied, and never reaches here. */
    const BoneIrPlace *borrowed = expression_place(analysis->ir, id);
    for (size_t index = 0; index < borrowed->projections.count; ++index) {
        if (analysis->ir->projections[borrowed->projections.offset + index].kind
            == BONE_IR_PROJECTION_INDEX) {
            return ownership_error_code(analysis, expression->span, "BONE-OWNERSHIP-004",
                "an element of a list or map cannot be passed as inout: pass the "
                "list or map, or assign the element afterwards");
        }
    }
    BoneAccessMode source = analysis->ir->locals[local].access;
    if (source == BONE_ACCESS_SHARED && access == BONE_ACCESS_EXCLUSIVE) {
        return inout_not_writable(analysis, expression->span, local);
    }
    if (source != BONE_ACCESS_OWNED && access == BONE_ACCESS_OWNED) {
        return ownership_error_code(analysis, expression->span,
            "BONE-OWNERSHIP-004", "invalid reborrow of borrowed parameter");
    }
    if (access == BONE_ACCESS_EXCLUSIVE) {
        /* Writing the underlying value of a distinct or refined value would
           go around its constructor, and for a refined type its predicate. */
        const BoneIrPlace *place = expression_place(analysis->ir, id);
        for (size_t index = 0; index < place->projections.count; ++index) {
            if (analysis->ir->projections[place->projections.offset + index].kind
                == BONE_IR_PROJECTION_VALUE) {
                return ownership_error_code(analysis, expression->span,
                    "BONE-OWNERSHIP-004",
                    "the underlying value of a distinct or refined value cannot be "
                    "passed as inout: construct a new value instead");
            }
        }
        const BoneIrLocal *root = &analysis->ir->locals[local];
        bool writable = (root->kind == BONE_IR_LOCAL_BINDING && root->mutable
                && root->access == BONE_ACCESS_OWNED)
            || (root->kind == BONE_IR_LOCAL_PARAMETER
                && root->access == BONE_ACCESS_EXCLUSIVE);
        if (!writable) return inout_not_writable(analysis, expression->span, local);
    }
    /* Two arguments of one call may not overlap when either is `inout`. A
       call inside an argument may read a place a call around it takes, by
       `borrow` as by value, but not take it `inout`. */
    for (size_t index = 0; index < analysis->loan_count; ++index) {
        bool own = index >= analysis->call_loans;
        if (paths_overlap(analysis->ir, id, analysis->loan_places[index])
            && (access == BONE_ACCESS_EXCLUSIVE
                || (own && analysis->loan_modes[index] == BONE_ACCESS_EXCLUSIVE))) {
            return ownership_error_code(analysis, expression->span,
                "BONE-OWNERSHIP-002", "borrow conflicts with an overlapping loan");
        }
    }
    analysis->uses[id] = access == BONE_ACCESS_SHARED
        ? BONE_IR_LOCAL_USE_SHARED : BONE_IR_LOCAL_USE_EXCLUSIVE;
    if (analysis->loan_count >= analysis->ir->expression_count) {
        return ownership_internal(analysis, expression->span,
            "ownership loan metadata capacity was exceeded");
    }
    analysis->loan_places[analysis->loan_count] = id;
    analysis->loan_modes[analysis->loan_count++] = access;
    return true;
}

/* An `inout` argument or receiver must be a place: a local, or a path of
   fields, elements and keys in one. A `borrow` argument or receiver may be
   any value: for data it is the same as by value (specification, Parameter
   modes), and a value that is not a place is evaluated as one passed by
   value is. */
static bool validate_inout_places(Ownership *analysis) {
    for (size_t index = 0; index < analysis->ir->expression_count; ++index) {
        const BoneIrExpression *expression = &analysis->ir->expressions[index];
        if (expression->kind != BONE_IR_EXPR_CALL) continue;
        if (expression->as.call.kind == BONE_IR_CALL_METHOD
            && expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE
            && !local_place(analysis->ir, expression->as.call.receiver, NULL)) {
            return ownership_error_code(analysis, expression->span,
                "BONE-OWNERSHIP-004", TEMPORARY_AS_INOUT_RECEIVER);
        }
        for (size_t operand = 0; operand < expression->as.call.operands.count; ++operand) {
            const BoneIrOperand *entry
                = &analysis->ir->operands[expression->as.call.operands.offset + operand];
            if (entry->access == BONE_ACCESS_EXCLUSIVE
                && !local_place(analysis->ir, entry->value, NULL)) {
                return ownership_error_code(analysis, expression->span,
                    "BONE-OWNERSHIP-004", TEMPORARY_AS_INOUT);
            }
        }
    }
    return true;
}


static void join_states(bool *destination, const bool *left, const bool *right,
    size_t count) {
    for (size_t index = 0; index < count; ++index) {
        destination[index] = left[index] || right[index];
    }
}

static void join_edge(bool *joined, bool *has_edge, const bool *moved, size_t count) {
    if (*has_edge) join_states(joined, joined, moved, count);
    else if (count != 0) memcpy(joined, moved, count * sizeof(*joined));
    *has_edge = true;
}

/* One pass over a loop from the state in `moved`. A `while` loop evaluates
   its condition, whose being false is a way out recorded in `exit_moved`,
   then its body. An iteration (`statement` is NULL) can end before any pass
   over `body`, and after every one. */
static bool loop_pass(Ownership *analysis, const BoneIrStatement *statement,
    BoneIrExpressionId body, bool *moved, OwnershipLoop *loop, bool *exit_moved,
    bool *has_exit) {
    size_t count = analysis->local_count;
    bool reachable = true;
    loop->parent = analysis->loop;
    analysis->loop = loop;
    bool valid = true;
    if (statement == NULL) {
        join_edge(exit_moved, has_exit, moved, count);
    } else if (statement->kind == BONE_IR_STATEMENT_WHILE) {
        valid = analyze_expression(analysis, statement->condition, moved,
            BONE_ACCESS_OWNED, &reachable);
        if (valid && reachable) join_edge(exit_moved, has_exit, moved, count);
    }
    if (valid && reachable) {
        valid = analyze_expression(analysis, body, moved,
            BONE_ACCESS_OWNED, &reachable);
    }
    if (valid && reachable) {
        join_edge(loop->back_moved, &loop->has_back, moved, count);
    }
    analysis->loop = loop->parent;
    return valid;
}

static bool analyze_loop(Ownership *analysis, const BoneIrStatement *statement,
    BoneIrExpressionId body, bool *moved, bool *reachable) {
    size_t count = analysis->local_count;
    bool *states = count == 0 ? NULL : malloc(5 * count * sizeof(*states));
    if (count != 0 && states == NULL) {
        return ownership_allocation_error(analysis, analysis->ir->expressions[body].span,
            "ownership loop allocation failed");
    }
    bool *entry = states;
    bool *header = count == 0 ? NULL : states + count;
    bool *broken = count == 0 ? NULL : states + 2 * count;
    bool *back = count == 0 ? NULL : states + 3 * count;
    bool *exit_moved = count == 0 ? NULL : states + 4 * count;
    if (count != 0) {
        memcpy(entry, moved, count * sizeof(*moved));
        memcpy(header, moved, count * sizeof(*moved));
    }
    /* Find what may have been moved when an iteration starts. A pass can only
       add locals, so the state settles within count + 1 passes. Diagnostics
       wait for the pass that starts from the settled state. */
    BoneDiagnostics *diagnostics = analysis->diagnostics;
    analysis->diagnostics = NULL;
    bool settled = false;
    for (size_t pass = 0; !settled && pass <= count; ++pass) {
        OwnershipLoop loop = {.break_moved = broken, .back_moved = back};
        bool has_exit = false;
        if (count != 0) memcpy(moved, header, count * sizeof(*moved));
        if (!loop_pass(analysis, statement, body, moved, &loop, exit_moved, &has_exit)) {
            break;
        }
        settled = true;
        for (size_t local = 0; local < count; ++local) {
            bool next = entry[local] || (loop.has_back && back[local]);
            settled = settled && next == header[local];
            header[local] = next;
        }
    }
    analysis->diagnostics = diagnostics;
    OwnershipLoop loop = {.break_moved = broken, .back_moved = back};
    bool has_exit = false;
    if (count != 0) memcpy(moved, header, count * sizeof(*moved));
    bool valid = loop_pass(analysis, statement, body, moved, &loop, exit_moved, &has_exit);
    if (valid) {
        if (loop.has_break) join_edge(exit_moved, &has_exit, broken, count);
        if (has_exit && count != 0) memcpy(moved, exit_moved, count * sizeof(*moved));
        *reachable = has_exit;
    }
    free(states);
    return valid;
}

static bool analyze_branches(Ownership *analysis, BoneIrExpressionId left_id,
    BoneIrExpressionId right_id, bool *moved, bool *reachable) {
    size_t count = analysis->local_count;
    bool *right = count == 0 ? NULL : malloc(count * sizeof(*right));
    if (count != 0 && right == NULL) {
        return ownership_allocation_error(analysis, (BoneSpan){0},
            "ownership branch allocation failed");
    }
    if (count != 0) memcpy(right, moved, count * sizeof(*right));
    bool left_reachable = true;
    bool right_reachable = true;
    bool valid = analyze_expression(analysis, left_id, moved, BONE_ACCESS_OWNED,
            &left_reachable)
        && analyze_expression(analysis, right_id, right, BONE_ACCESS_OWNED,
            &right_reachable);
    if (valid) {
        if (left_reachable && right_reachable) join_states(moved, moved, right, count);
        else if (right_reachable && count != 0) memcpy(moved, right, count * sizeof(*right));
        *reachable = left_reachable || right_reachable;
    }
    free(right);
    return valid;
}

/*
 * A subject followed by arms of which at most one runs: a `match` on its
 * scrutinee, or a `try` on its call. For a `try` the subject completing
 * without failure is itself a way through, with no arm run.
 */
static bool analyze_arms(Ownership *analysis, const BoneIrExpression *expression,
    BoneIrExpressionId subject, BoneIrSlice arms, bool subject_falls_through,
    bool *moved, bool *reachable) {
    if (!analyze_expression(analysis, subject,
        moved, BONE_ACCESS_OWNED, reachable) || !*reachable) return *reachable == false;
    size_t count = analysis->local_count;
    bool *states = count == 0 ? NULL : malloc(3 * count * sizeof(*states));
    if (count != 0 && states == NULL) {
        return ownership_allocation_error(analysis, expression->span,
            "ownership match allocation failed");
    }
    bool *baseline = states;
    bool *branch = count == 0 ? NULL : states + count;
    bool *joined = count == 0 ? NULL : states + 2 * count;
    if (count != 0) memcpy(baseline, moved, count * sizeof(*baseline));
    bool has_join = false;
    if (subject_falls_through) join_edge(joined, &has_join, baseline, count);
    bool valid = true;
    for (size_t index = 0; valid && index < arms.count; ++index) {
        const BoneIrArm *arm = &analysis->ir->arms[analysis->ir->arm_ids[
            arms.offset + index]];
        if (count != 0) memcpy(branch, baseline, count * sizeof(*branch));
        for (size_t binding = 0; binding < arm->bindings.count; ++binding) {
            bool *state = moved_state(analysis, branch,
                analysis->ir->roots[arm->bindings.offset + binding]);
            if (state != NULL) *state = false;
        }
        bool branch_reachable = true;
        if (arm->guard != BONE_IR_NONE) {
            /* The guard may be false, so it must leave everything in place. */
            valid = analyze_expression(analysis, arm->guard, branch,
                BONE_ACCESS_OWNED, &branch_reachable);
            for (size_t local = 0; valid && local < count; ++local) {
                if (branch[local] && !baseline[local]) {
                    valid = ownership_error_code(analysis,
                        analysis->ir->expressions[arm->guard].span,
                        "BONE-OWNERSHIP-005",
                        "a capability or bound operation cannot be moved in a guard");
                }
            }
            branch_reachable = true;
        }
        valid = valid && analyze_expression(analysis, arm->body, branch,
            BONE_ACCESS_OWNED, &branch_reachable);
        if (valid && branch_reachable) join_edge(joined, &has_join, branch, count);
    }
    if (valid && has_join && count != 0) memcpy(moved, joined, count * sizeof(*joined));
    *reachable = valid && has_join;
    free(states);
    return valid;
}

/* Whether a `borrow` argument or receiver is a place the call takes: a
   place in a local that is not, at any depth, an element of a list or map.
   An element is copied, as a value that is not a place is (specification,
   Parameter modes). */
static bool borrowed_place(const BoneIr *ir, BoneIrExpressionId id) {
    if (!local_place(ir, id, NULL)) return false;
    const BoneIrPlace *place = expression_place(ir, id);
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (ir->projections[place->projections.offset + index].kind
            == BONE_IR_PROJECTION_INDEX) return false;
    }
    return true;
}

/* Whether the call takes the argument's place: it is `inout`, or `borrow`
   and a place borrowed_place accepts. */
static bool loaned_operand(const BoneIr *ir, const BoneIrOperand *operand) {
    return operand->access == BONE_ACCESS_EXCLUSIVE
        || (operand->access == BONE_ACCESS_SHARED && borrowed_place(ir, operand->value));
}

/*
 * A call evaluates its arguments, then takes the places of its `inout` and
 * `borrow` arguments and receiver. The other arguments may read those places
 * but not change or move them, wherever they are written: so the loans begin
 * first, and what the other arguments do is checked against them.
 */
static bool analyze_call(Ownership *analysis, const BoneIrExpression *expression,
    bool *moved, bool *reachable) {
    const BoneIr *ir = analysis->ir;
    bool direct_operation = (expression->as.call.kind == BONE_IR_CALL_CAPABILITY
            || expression->as.call.kind == BONE_IR_CALL_CALLBACK)
        && expression->as.call.callee < ir->expression_count
        && ir->expressions[expression->as.call.callee].kind == BONE_IR_EXPR_BOUND_OPERATION;
    BoneIrExpressionId operation_receiver = direct_operation
        ? ir->expressions[expression->as.call.callee].as.operation.receiver : BONE_IR_NONE;
    /* A receiver or argument taken by `borrow` that is not a place in a local,
       or is an element of a list or map, is a value, evaluated with the
       arguments passed by value. */
    bool loaned_operation = direct_operation && borrowed_place(ir, operation_receiver);
    bool loaned_receiver = expression->as.call.kind == BONE_IR_CALL_METHOD
        && expression->as.call.receiver_access != BONE_ACCESS_OWNED
        && (expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE
            || borrowed_place(ir, expression->as.call.receiver));
    if (loaned_operation && !begin_loan(analysis, operation_receiver, moved,
            expression->as.call.kind == BONE_IR_CALL_CAPABILITY
                ? expression->as.call.receiver_access : BONE_ACCESS_SHARED)) return false;
    if (loaned_receiver && !begin_loan(analysis, expression->as.call.receiver, moved,
            expression->as.call.receiver_access)) return false;
    for (size_t index = 0; index < expression->as.call.operands.count; ++index) {
        const BoneIrOperand *operand
            = &ir->operands[expression->as.call.operands.offset + index];
        if (loaned_operand(ir, operand)
            && !begin_loan(analysis, operand->value, moved, operand->access)) return false;
    }
    if (direct_operation && !loaned_operation
        && !analyze_expression(analysis, operation_receiver,
            moved, BONE_ACCESS_OWNED, reachable)) return false;
    if (!direct_operation && (expression->as.call.kind == BONE_IR_CALL_CALLBACK
            || expression->as.call.kind == BONE_IR_CALL_CAPABILITY)
        && !analyze_expression(analysis, expression->as.call.callee,
            moved, BONE_ACCESS_OWNED, reachable)) return false;
    if (expression->as.call.kind == BONE_IR_CALL_METHOD && !loaned_receiver
        && !analyze_expression(analysis, expression->as.call.receiver,
            moved, BONE_ACCESS_OWNED, reachable)) return false;
    for (size_t index = 0; *reachable
        && index < expression->as.call.operands.count; ++index) {
        const BoneIrOperand *operand
            = &ir->operands[expression->as.call.operands.offset + index];
        if (!loaned_operand(ir, operand)
            && !analyze_expression(analysis, operand->value, moved,
                BONE_ACCESS_OWNED, reachable)) return false;
    }
    return true;
}

static bool analyze_statement(Ownership *analysis, const BoneIrStatement *statement,
    bool *moved, bool *reachable) {
    switch (statement->kind) {
        case BONE_IR_STATEMENT_ASSIGNMENT:
            return analyze_assignment(analysis, statement, moved, reachable);
        case BONE_IR_STATEMENT_LOOP:
        case BONE_IR_STATEMENT_WHILE:
            return analyze_loop(analysis, statement, statement->expression, moved,
                reachable);
        case BONE_IR_STATEMENT_UNREACHABLE:
            *reachable = false;
            return true;
        case BONE_IR_STATEMENT_PANIC:
        case BONE_IR_STATEMENT_FAIL:
        case BONE_IR_STATEMENT_RETURN:
            if (!analyze_expression(analysis, statement->expression, moved,
                    BONE_ACCESS_OWNED, reachable)) return false;
            *reachable = false;
            return true;
        case BONE_IR_STATEMENT_REQUIRE: {
            if (!analyze_expression(analysis, statement->condition, moved,
                    BONE_ACCESS_OWNED, reachable) || !*reachable) {
                return *reachable == false;
            }
            /* The fallback leaves the function or the loop, so what it moves
               does not reach the statements after the `require`. */
            size_t count = analysis->local_count;
            bool *fallback = count == 0 ? NULL : malloc(count * sizeof(*fallback));
            if (count != 0 && fallback == NULL) {
                return ownership_allocation_error(analysis, statement->span,
                    "ownership require branch allocation failed");
            }
            if (count != 0) memcpy(fallback, moved, count * sizeof(*fallback));
            bool fallback_reachable = true;
            bool valid = analyze_expression(analysis, statement->expression,
                fallback, BONE_ACCESS_OWNED, &fallback_reachable);
            free(fallback);
            return valid;
        }
        case BONE_IR_STATEMENT_BREAK:
        case BONE_IR_STATEMENT_CONTINUE:
            if (analysis->loop == NULL) {
                return ownership_internal(analysis, statement->span,
                    "loop exit appears outside a loop");
            }
            if (statement->kind == BONE_IR_STATEMENT_BREAK) {
                join_edge(analysis->loop->break_moved, &analysis->loop->has_break,
                    moved, analysis->local_count);
            } else {
                join_edge(analysis->loop->back_moved, &analysis->loop->has_back,
                    moved, analysis->local_count);
            }
            *reachable = false;
            return true;
        case BONE_IR_STATEMENT_LET:
            if (!analyze_expression(analysis, statement->expression, moved,
                    BONE_ACCESS_OWNED, reachable)) return false;
            if (statement->else_block != BONE_IR_NONE && *reachable) {
                /* The else block leaves, as a require fallback does. */
                size_t count = analysis->local_count;
                bool *otherwise = count == 0 ? NULL : malloc(count * sizeof(*otherwise));
                if (count != 0 && otherwise == NULL) {
                    return ownership_allocation_error(analysis, statement->span,
                        "ownership let-else branch allocation failed");
                }
                if (count != 0) memcpy(otherwise, moved, count * sizeof(*otherwise));
                bool otherwise_reachable = true;
                bool valid = analyze_expression(analysis, statement->else_block,
                    otherwise, BONE_ACCESS_OWNED, &otherwise_reachable);
                free(otherwise);
                if (!valid) return false;
            }
            if (statement->pattern == BONE_IR_NONE) {
                bool *state = *reachable
                    ? moved_state(analysis, moved, statement->local) : NULL;
                if (state != NULL) *state = false;
                return true;
            }
            for (size_t index = 0; *reachable && index < statement->bindings.count;
                ++index) {
                bool *state = moved_state(analysis, moved,
                    analysis->ir->roots[statement->bindings.offset + index]);
                if (state != NULL) *state = false;
            }
            return true;
        default:
            return analyze_expression(analysis, statement->expression, moved,
                BONE_ACCESS_OWNED, reachable);
    }
}

static bool analyze_expression_inner(Ownership *analysis, BoneIrExpressionId id,
    bool *moved, BoneAccessMode access, bool *reachable) {
    if (id >= analysis->ir->expression_count) {
        return ownership_internal(analysis, (BoneSpan){0},
            "ownership expression is out of range");
    }
    if (!*reachable) return true;
    const BoneIrExpression *expression = &analysis->ir->expressions[id];
    switch (expression->kind) {
        case BONE_IR_EXPR_PLACE: {
            const BoneIrPlace *place = expression_place(analysis->ir, id);
            if (place == NULL) return ownership_internal(analysis, expression->span,
                "place ownership metadata is malformed");
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY
                && !analyze_expression(analysis, place->temporary, moved,
                    BONE_ACCESS_OWNED, reachable)) return false;
            for (size_t index = 0; *reachable && index < place->projections.count;
                ++index) {
                const BoneIrProjection *projection = &analysis->ir->projections[
                    place->projections.offset + index];
                if (projection->kind == BONE_IR_PROJECTION_INDEX
                    && !analyze_expression(analysis, projection->index, moved,
                        BONE_ACCESS_OWNED, reachable)) return false;
            }
            if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY || !*reachable) {
                return true;
            }
            BoneIrLocalId local = place->local;
            if (local >= analysis->ir->local_count
                || analysis->ir->locals[local].owner != analysis->owner) {
                return ownership_internal(analysis, place->root_span,
                    "local ownership is inconsistent with its callable");
            }
            if (access != BONE_ACCESS_OWNED) {
                return begin_loan(analysis, id, moved, access);
            }
            if (was_moved(analysis, moved, local)) {
                return used_after_move(analysis, local, place->root_span);
            }
            /* Moving a field out moves the whole local: there are no partly
               moved values. */
            bool move = value_is_move_only(analysis, expression);
            analysis->uses[id] = move ? BONE_IR_LOCAL_USE_MOVE : BONE_IR_LOCAL_USE_COPY;
            /* A copy reads the value from before the call that holds the
               loan; a move would take it away. */
            if (move && loaned(analysis, id)) {
                return ownership_error_code(analysis, place->root_span, "BONE-OWNERSHIP-003",
                    "a capability is moved out of a place its call takes as inout or borrow");
            }
            if (move && analysis->ir->locals[local].access != BONE_ACCESS_OWNED) {
                return ownership_error_code(analysis, place->root_span,
                    "BONE-OWNERSHIP-006",
                    "a capability or bound operation cannot be moved out of a "
                    "borrow or inout parameter");
            }
            if (move) *moved_state(analysis, moved, local) = true;
            return true;
        }
        case BONE_IR_EXPR_BOUND_OPERATION:
            return analyze_expression(analysis, expression->as.operation.receiver,
                moved, BONE_ACCESS_OWNED, reachable);
        case BONE_IR_EXPR_UNARY:
            return analyze_expression(analysis, expression->as.unary.operand,
                moved, BONE_ACCESS_OWNED, reachable);
        case BONE_IR_EXPR_BINARY:
            if (!analyze_expression(analysis, expression->as.binary.left,
                moved, BONE_ACCESS_OWNED, reachable) || !*reachable) return *reachable == false;
            if (expression->as.binary.operator_kind == BONE_TOKEN_AMP_AMP
                || expression->as.binary.operator_kind == BONE_TOKEN_PIPE_PIPE) {
                /* The right operand may not run. */
                size_t count = analysis->local_count;
                bool *skipped = count == 0 ? NULL : malloc(count * sizeof(*skipped));
                if (count != 0 && skipped == NULL) {
                    return ownership_allocation_error(
                        analysis, expression->span, "ownership join allocation failed");
                }
                if (count != 0) memcpy(skipped, moved, count * sizeof(*skipped));
                bool right_reachable = true;
                bool valid = analyze_expression(analysis, expression->as.binary.right,
                    moved, BONE_ACCESS_OWNED, &right_reachable);
                if (valid && right_reachable) join_states(moved, skipped, moved, count);
                else if (valid && count != 0) memcpy(moved, skipped,
                    count * sizeof(*skipped));
                free(skipped);
                return valid;
            }
            return analyze_expression(analysis, expression->as.binary.right,
                moved, BONE_ACCESS_OWNED, reachable);
        case BONE_IR_EXPR_CALL: {
            /* Loans last for the call's own arguments. */
            size_t loan_base = analysis->loan_count;
            size_t enclosing = analysis->call_loans;
            analysis->call_loans = loan_base;
            bool valid = analyze_call(analysis, expression, moved, reachable);
            analysis->call_loans = enclosing;
            analysis->loan_count = loan_base;
            return valid;
        }
        case BONE_IR_EXPR_RECORD:
            if (expression->as.record.base != BONE_IR_NONE
                && !analyze_expression(analysis, expression->as.record.base,
                    moved, BONE_ACCESS_OWNED, reachable)) return false;
            for (size_t index = 0; *reachable
                && index < expression->as.record.fields.count; ++index) {
                if (!analyze_expression(analysis, analysis->ir->operands[
                    expression->as.record.fields.offset + index].value,
                    moved, BONE_ACCESS_OWNED, reachable)) return false;
            }
            return true;
        case BONE_IR_EXPR_TUPLE:
            for (size_t index = 0; *reachable
                && index < expression->as.tuple.operands.count; ++index) {
                if (!analyze_expression(analysis, analysis->ir->operands[
                    expression->as.tuple.operands.offset + index].value,
                    moved, BONE_ACCESS_OWNED, reachable)) return false;
            }
            return true;
        case BONE_IR_EXPR_COLLECTION:
            for (size_t index = 0; *reachable
                && index < expression->as.collection.operands.count; ++index) {
                if (!analyze_expression(analysis, analysis->ir->operands[
                    expression->as.collection.operands.offset + index].value,
                    moved, BONE_ACCESS_OWNED, reachable)) return false;
            }
            return true;
        case BONE_IR_EXPR_ITERATION:
            if (!analyze_expression(analysis, expression->as.iteration.source, moved,
                    BONE_ACCESS_OWNED, reachable) || !*reachable) return *reachable == false;
            if (expression->as.iteration.range_end != BONE_IR_NONE
                && (!analyze_expression(analysis, expression->as.iteration.range_end,
                    moved, BONE_ACCESS_OWNED, reachable) || !*reachable)) {
                return *reachable == false;
            }
            return analyze_loop(analysis, NULL, expression->as.iteration.body, moved,
                reachable);
        case BONE_IR_EXPR_IF:
            if (!analyze_expression(analysis, expression->as.if_expr.condition,
                moved, BONE_ACCESS_OWNED, reachable) || !*reachable) return *reachable == false;
            return analyze_branches(analysis, expression->as.if_expr.then_branch,
                expression->as.if_expr.else_branch, moved, reachable);
        case BONE_IR_EXPR_MATCH:
            return analyze_arms(analysis, expression,
                expression->as.match_expr.scrutinee, expression->as.match_expr.arms,
                false, moved, reachable);
        case BONE_IR_EXPR_TRY:
            return analyze_arms(analysis, expression,
                expression->as.try_expr.call, expression->as.try_expr.arms,
                true, moved, reachable);
        case BONE_IR_EXPR_BLOCK:
            for (size_t index = 0; *reachable
                && index < expression->as.block.statements.count; ++index) {
                if (!analyze_statement(analysis, &analysis->ir->statements[
                        analysis->ir->statement_ids[
                            expression->as.block.statements.offset + index]],
                        moved, reachable)) return false;
            }
            return true;
        default:
            return true;
    }
}

static bool run_ownership(Ownership *analysis) {
    const BoneIr *ir = analysis->ir;
    size_t *owner_counts = calloc(ir->definition_count + 1, sizeof(*owner_counts));
    analysis->slots = ir->local_count == 0 ? NULL
        : malloc(ir->local_count * sizeof(*analysis->slots));
    if (owner_counts == NULL || (ir->local_count != 0 && analysis->slots == NULL)) {
        free(owner_counts);
        return ownership_allocation_error(analysis, (BoneSpan){0},
            "ownership state allocation failed");
    }
    size_t widest = 0;
    for (size_t local = 0; local < ir->local_count; ++local) {
        size_t owner = ir->locals[local].owner < ir->definition_count
            ? ir->locals[local].owner : ir->definition_count;
        analysis->slots[local] = owner_counts[owner]++;
        if (owner_counts[owner] > widest) widest = owner_counts[owner];
    }
    bool *moved = widest == 0 ? NULL : malloc(widest * sizeof(*moved));
    if (widest != 0 && moved == NULL) {
        free(owner_counts);
        return ownership_allocation_error(analysis, (BoneSpan){0},
            "ownership state allocation failed");
    }
    bool valid = validate_inout_places(analysis);
    for (size_t index = 0; valid && index < ir->callable_count; ++index) {
        const BoneIrCallable *callable = &ir->callables[index];
        if (callable->body == BONE_IR_NONE) continue;
        analysis->local_count = owner_counts[callable->owner < ir->definition_count
            ? callable->owner : ir->definition_count];
        if (analysis->local_count != 0) {
            memset(moved, 0, analysis->local_count * sizeof(*moved));
        }
        analysis->loan_count = 0;
        analysis->call_loans = 0;
        analysis->owner = callable->owner;
        bool reachable = true;
        valid = analyze_expression(analysis, callable->body, moved, BONE_ACCESS_OWNED,
            &reachable);
    }
    free(moved);
    free(owner_counts);
    return valid;
}

static void ownership_release(Ownership *analysis) {
    free(analysis->slots);
    free(analysis->uses);
    free(analysis->move_only);
    free(analysis->loan_places);
    free(analysis->loan_modes);
}

static bool ownership_prepare(const BoneIr *ir, BoneDiagnostics *diagnostics,
    Ownership *analysis) {
    memset(analysis, 0, sizeof(*analysis));
    analysis->ir = ir;
    analysis->diagnostics = diagnostics;
    analysis->uses = ir->expression_count == 0 ? NULL
        : calloc(ir->expression_count, sizeof(*analysis->uses));
    analysis->move_only = ir->type_count == 0 ? NULL
        : calloc(ir->type_count, sizeof(*analysis->move_only));
    analysis->loan_places = ir->expression_count == 0 ? NULL
        : calloc(ir->expression_count, sizeof(*analysis->loan_places));
    analysis->loan_modes = ir->expression_count == 0 ? NULL
        : calloc(ir->expression_count, sizeof(*analysis->loan_modes));
    if ((ir->expression_count != 0 && (analysis->uses == NULL
            || analysis->loan_places == NULL || analysis->loan_modes == NULL))
        || (ir->type_count != 0 && analysis->move_only == NULL)
        || !compute_move_only(ir, analysis->move_only)) {
        ownership_release(analysis);
        return ownership_allocation_error(analysis, (BoneSpan){0},
            "ownership metadata allocation failed");
    }
    return true;
}

bool bone_ir_analyze_ownership(BoneIr *ir, BoneDiagnostics *diagnostics) {
    if (ir == NULL) return false;
    Ownership analysis;
    if (!ownership_prepare(ir, diagnostics, &analysis)) return false;
    bool valid = run_ownership(&analysis);
    if (valid) {
        for (size_t index = 0; index < ir->expression_count; ++index) {
            ir->expressions[index].local_use = analysis.uses[index];
        }
    }
    ownership_release(&analysis);
    return valid;
}
