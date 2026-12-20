#include "wasm_emit_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Lowering of Bone constructs to Wasm, one function per construct, mirroring
 * the interpreter's evaluate()/evaluate_block()/invoke() (src/interpreter.c).
 * Every Bone value is one i64, so each expression lowers to a Wasm expression
 * of type i64 (or `unreachable` when it cannot complete) and each statement
 * to one of type none.
 */

#define I64 BinaryenTypeInt64()

static BoneWasmExpr lower_expression(BoneWasmFunction *function, BoneIrExpressionId id);

/* Builders */

static BinaryenModuleRef module_of(const BoneWasmFunction *function) {
    return function->emitter->module;
}

static BoneWasmExpr constant(BoneWasmFunction *function, int64_t value) {
    return bone_wasm_i64(function->emitter, value);
}

static BinaryenIndex new_local(BoneWasmFunction *function) {
    return function->parameter_count + function->local_count++;
}

static BoneWasmExpr get(BoneWasmFunction *function, BinaryenIndex local) {
    return BinaryenLocalGet(module_of(function), local, I64);
}

static BoneWasmExpr set(BoneWasmFunction *function, BinaryenIndex local, BoneWasmExpr value) {
    return BinaryenLocalSet(module_of(function), local, value);
}

static BoneWasmExpr load(BoneWasmFunction *function, BoneWasmExpr object, size_t slot) {
    return bone_wasm_load(function->emitter, object, slot);
}

static BoneWasmExpr store(BoneWasmFunction *function, BoneWasmExpr object, size_t slot,
    BoneWasmExpr value) {
    return bone_wasm_store(function->emitter, object, slot, value);
}

/* Bone Bool (i64 0/1) -> Wasm condition (i32). */
static BoneWasmExpr truthy(BoneWasmFunction *function, BoneWasmExpr boolean) {
    return BinaryenUnary(module_of(function), BinaryenWrapInt64(), boolean);
}

/* Wasm condition (i32 0/1) -> Bone Bool. */
static BoneWasmExpr boolean_of(BoneWasmFunction *function, BoneWasmExpr condition) {
    return BinaryenUnary(module_of(function), BinaryenExtendUInt32(), condition);
}

static BoneWasmExpr negated(BoneWasmFunction *function, BoneWasmExpr condition) {
    return BinaryenUnary(module_of(function), BinaryenEqZInt32(), condition);
}

static BoneWasmExpr unsupported(BoneWasmFunction *function, BoneSpan span, const char *what) {
    return bone_wasm_unsupported(function->emitter, span, what);
}

static BoneWasmExpr fail(BoneWasmFunction *function, BoneInterpreterCode code,
    BoneSpan span, const char *message) {
    return bone_wasm_fail(function->emitter, code, span, message);
}

static BoneWasmExpr sequence(BoneWasmFunction *function, BoneWasmExprList *list,
    BinaryenType type) {
    BoneWasmExpr block = BinaryenBlock(module_of(function), NULL, list->items,
        (BinaryenIndex)list->count, type);
    bone_wasm_list_free(list);
    return block;
}

static void push(BoneWasmFunction *function, BoneWasmExprList *list, BoneWasmExpr item) {
    (void)bone_wasm_list_push(function->emitter, list, item);
}

static void label(BoneWasmFunction *function, const char *prefix, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "%s.%zu", prefix, function->label_count++);
}

/* Locals and types */

static BoneWasmTypeId concrete(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    return bone_wasm_type(function->emitter, &function->env, type, span);
}

/* Text, or Bytes, which is laid out and appended to as text is. */
static bool is_text(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    /* Interning may move the type table, so the id comes first. */
    BoneWasmTypeId id = concrete(function, type, span);
    return function->emitter->types[id].kind == BONE_IR_TYPE_TEXT
        || bone_wasm_type_is_bytes(function->emitter, id);
}

/* Whether a value of the type points to a counted object. */
static bool counted(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    return bone_wasm_type_counted(function->emitter, concrete(function, type, span));
}

static bool expression_counted(BoneWasmFunction *function, BoneIrExpressionId id) {
    const BoneIrExpression *expression = &function->emitter->ir->expressions[id];
    return counted(function, expression->type, expression->span);
}

/*
 * References. Every expression lowers to a value the code it is lowered for
 * owns: one reference to it is that code's to keep or release. A construct
 * that only looks at an operand borrows it instead where it can (see
 * lower_borrowed). Every local holding a counted value owns its reference;
 * a parameter is borrowed from the caller, unless the function moves it on
 * (wasm_emit_moves.c), when the caller passes it a reference of its own. A
 * read of a local that nothing reads after it moves the local's reference.
 */

static void push_index(BoneWasmFunction *function, BinaryenIndex **items, size_t *count,
    size_t *capacity, BinaryenIndex value) {
    if (*count == *capacity) {
        size_t grown_capacity = *capacity == 0 ? 16 : *capacity * 2;
        BinaryenIndex *grown = realloc(*items, grown_capacity * sizeof(*grown));
        if (grown == NULL) {
            (void)bone_wasm_internal_error(function->emitter, "out of memory");
            return;
        }
        *items = grown;
        *capacity = grown_capacity;
    }
    (*items)[(*count)++] = value;
}

/* A new local that holds a reference this activation owns, or 0. */
static BinaryenIndex owned_local(BoneWasmFunction *function) {
    BinaryenIndex local = new_local(function);
    push_index(function, &function->owned, &function->owned_count, &function->owned_capacity,
        local);
    return local;
}

static bool is_live(const BoneWasmFunction *function, BinaryenIndex local) {
    for (size_t index = 0; index < function->live_count; ++index) {
        if (function->live[index] == local) return true;
    }
    return false;
}

static void make_live(BoneWasmFunction *function, BinaryenIndex local) {
    if (is_live(function, local)) return;
    push_index(function, &function->live, &function->live_count, &function->live_capacity,
        local);
}

static void make_dead(BoneWasmFunction *function, BinaryenIndex local) {
    for (size_t index = function->live_count; index != 0; --index) {
        if (function->live[index - 1] != local) continue;
        memmove(&function->live[index - 1], &function->live[index],
            (function->live_count - index) * sizeof(*function->live));
        --function->live_count;
        return;
    }
}

static BoneWasmExpr retain(BoneWasmFunction *function, BoneWasmExpr value) {
    return bone_wasm_retain(function->emitter, value);
}

static BoneWasmExpr release(BoneWasmFunction *function, BoneWasmExpr value) {
    return bone_wasm_release(function->emitter, value);
}

/* Releases the reference a local holds and sets the local to 0. */
static BoneWasmExpr clear(BoneWasmFunction *function, BinaryenIndex local) {
    BoneWasmExpr steps[2] = {
        release(function, get(function, local)), set(function, local, constant(function, 0)),
    };
    return BinaryenBlock(module_of(function), NULL, steps, 2, BinaryenTypeNone());
}

/* Drops the reference a live local holds: clears it, which ends its life. */
static BoneWasmExpr drop(BoneWasmFunction *function, BinaryenIndex local) {
    make_dead(function, local);
    return clear(function, local);
}

/* `value`, of the expression `branch`, as the value of `construct`: a
   construct in statement position drops it and has the value () instead
   (bone_ir_drops_value). */
static BoneWasmExpr branch_value(BoneWasmFunction *function, BoneIrExpressionId construct,
    BoneIrExpressionId branch, BoneWasmExpr value) {
    if (!bone_ir_drops_value(function->emitter->ir, construct, branch)) return value;
    BoneWasmExpr steps[2] = {
        expression_counted(function, branch) ? release(function, value)
            : BinaryenDrop(module_of(function), value),
        constant(function, 0),
    };
    return BinaryenBlock(module_of(function), NULL, steps, 2, I64);
}

/* The reference a live local holds, which it gives up: the local is 0 after. */
static BoneWasmExpr take(BoneWasmFunction *function, BinaryenIndex local) {
    make_dead(function, local);
    BinaryenIndex value = new_local(function);
    BoneWasmExpr steps[3] = {
        set(function, value, get(function, local)), set(function, local, constant(function, 0)),
        get(function, value),
    };
    return BinaryenBlock(module_of(function), NULL, steps, 3, I64);
}

/* Holds an owned value in a new temporary, live until dropped or taken. */
static BinaryenIndex hold(BoneWasmFunction *function, BoneWasmExprList *list,
    BoneWasmExpr value) {
    BinaryenIndex temporary = owned_local(function);
    push(function, list, set(function, temporary, value));
    make_live(function, temporary);
    return temporary;
}

/* Clears every local live since `mark`, for a branch out past them. */
static void clear_live(BoneWasmFunction *function, size_t mark, BoneWasmExprList *list) {
    for (size_t index = function->live_count; index > mark; --index) {
        push(function, list, clear(function, function->live[index - 1]));
    }
}

/* Releases what every owned local holds, at an exit of the function. */
static void release_owned(BoneWasmFunction *function, BoneWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    for (size_t index = 0; index < function->owned_count; ++index) {
        BinaryenIndex local = function->owned[index];
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), get(function, local),
                constant(function, 0)),
            release(function, get(function, local)), NULL));
    }
}

/* Whether a Bone local owns the value it holds: one bound in the body. */
static bool local_owned(BoneWasmFunction *function, BoneIrLocalId local) {
    const BoneIrLocal *entry = &function->emitter->ir->locals[local];
    /* A lambda's captured value is borrowed from its environment. */
    return entry->kind != BONE_IR_LOCAL_PARAMETER && entry->kind != BONE_IR_LOCAL_CAPTURE
        && counted(function, entry->type, (BoneSpan){0, 0});
}

/* Whether the parameter at `index` is passed to this body unit as a
   reference it owns (see wasm_emit_moves.c). */
static bool parameter_owned(BoneWasmFunction *function, size_t index) {
    const BoneIr *ir = function->emitter->ir;
    if (function->instance->kind != BONE_WASM_UNIT_BODY
        || !bone_wasm_parameter_owned(function->emitter, function->instance->callable, index)) {
        return false;
    }
    const BoneIrLocal *entry = &ir->locals[ir->roots[function->callable->parameters.offset
        + index]];
    return counted(function, entry->type, function->callable->span);
}

/* Whether a read of the whole local, at `id`, takes the local's reference:
   the local owns one, and nothing reads the local after `id`. */
static bool moves_local(BoneWasmFunction *function, BoneIrExpressionId id,
    BoneIrLocalId local) {
    const BoneIr *ir = function->emitter->ir;
    if (function->instance->kind != BONE_WASM_UNIT_BODY
        || !bone_wasm_is_move(function->emitter, function->instance->callable, id)) {
        return false;
    }
    if (local_owned(function, local)) return true;
    const BoneIrSlice parameters = function->callable->parameters;
    for (size_t index = 0; index < parameters.count; ++index) {
        if (ir->roots[parameters.offset + index] == local) {
            return parameter_owned(function, index);
        }
    }
    return false;
}

static BinaryenIndex local_slot(BoneWasmFunction *function, BoneIrLocalId local) {
    if (function->local_slots[local] == BONE_WASM_NO_LOCAL) {
        bone_wasm_slot_set(function, &function->local_slots[local],
            local_owned(function, local) ? owned_local(function) : new_local(function));
    }
    return function->local_slots[local];
}

/* Binds a local to an owned value. A local is 0 whenever it is bound: the
   scope that bound it before cleared it on the way out. */
static BoneWasmExpr bind(BoneWasmFunction *function, BoneIrLocalId local, BoneWasmExpr value) {
    BinaryenIndex slot = local_slot(function, local);
    if (local_owned(function, local)) make_live(function, slot);
    return set(function, slot, value);
}

/* Drops the locals a scope bound, on its way out. */
static void release_scope(BoneWasmFunction *function, BoneIrSlice cleanup,
    BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    for (size_t index = 0; index < cleanup.count; ++index) {
        BoneIrLocalId local = ir->cleanup_locals[cleanup.offset + index];
        if (!local_owned(function, local)
            || function->local_slots[local] == BONE_WASM_NO_LOCAL) continue;
        push(function, list, drop(function, function->local_slots[local]));
    }
}

/* `value` followed by the expressions of `after`, with value's value. */
static BoneWasmExpr then(BoneWasmFunction *function, BoneWasmExpr value,
    BoneWasmExprList *after) {
    if (after->count == 0) {
        bone_wasm_list_free(after);
        return value;
    }
    BoneWasmExprList list = {0};
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, value));
    for (size_t index = 0; index < after->count; ++index) {
        push(function, &list, after->items[index]);
    }
    bone_wasm_list_free(after);
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/* Heap values */

/* The shape of the objects a value of the type points to. */
static size_t shape_of(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    return bone_wasm_shape(function->emitter, concrete(function, type, span));
}

/* `[slot 0][slot 1]...`: a fresh object of the shape holding the given
   values, in order, which it takes over. */
static BoneWasmExpr allocate(BoneWasmFunction *function, size_t shape, BoneWasmExpr *slots,
    size_t count) {
    BoneWasmExprList list = {0};
    BinaryenIndex object = new_local(function);
    push(function, &list, set(function, object, bone_wasm_alloc(function->emitter,
        constant(function, (int64_t)(8 * count)), shape)));
    for (size_t index = 0; index < count; ++index) {
        push(function, &list, store(function, get(function, object), index, slots[index]));
    }
    push(function, &list, get(function, object));
    return sequence(function, &list, I64);
}

/*
 * Lowers operands, in order, into locals, and returns the expressions that
 * take them over (the caller frees the array). An owned value something
 * evaluated after it could branch away from is held until then.
 */
static BoneWasmExpr *lower_kept(BoneWasmFunction *function, const BoneIrExpressionId *ids,
    size_t count, BoneWasmExprList *list) {
    BoneWasmExpr *values = malloc((count + 1) * sizeof(*values));
    BinaryenIndex *locals = malloc((count + 1) * sizeof(*locals));
    bool *held = calloc(count + 1, sizeof(*held));
    if (values == NULL || locals == NULL || held == NULL) {
        free(values);
        free(locals);
        free(held);
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < count; ++index) {
        BoneWasmExpr value = lower_expression(function, ids[index]);
        held[index] = index + 1 < count && expression_counted(function, ids[index]);
        if (held[index]) {
            locals[index] = hold(function, list, value);
        } else {
            locals[index] = new_local(function);
            push(function, list, set(function, locals[index], value));
        }
    }
    for (size_t index = 0; index < count; ++index) {
        values[index] = held[index] ? take(function, locals[index])
            : get(function, locals[index]);
    }
    free(locals);
    free(held);
    return values;
}

/* The operand expressions of a slice; the caller frees the array. */
static BoneIrExpressionId *operand_ids(BoneWasmFunction *function, BoneIrSlice operands) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrExpressionId *ids = malloc((operands.count + 1) * sizeof(*ids));
    if (ids == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        ids[index] = ir->operands[operands.offset + index].value;
    }
    return ids;
}

/*
 * A new object of the shape: `leading` constant slots, then the operands'
 * values. The operands are evaluated first, so the object exists only once
 * nothing can branch away from it.
 */
static BoneWasmExpr construct(BoneWasmFunction *function, size_t shape,
    const int64_t *leading, size_t leading_count, const BoneIrExpressionId *ids,
    size_t count) {
    BoneWasmExprList list = {0};
    BoneWasmExpr *values = lower_kept(function, ids, count, &list);
    BoneWasmExpr *slots = malloc((leading_count + count + 1) * sizeof(*slots));
    if (values == NULL || slots == NULL) {
        free(values);
        free(slots);
        bone_wasm_list_free(&list);
        return bone_wasm_internal_error(function->emitter, "out of memory");
    }
    for (size_t index = 0; index < leading_count; ++index) {
        slots[index] = constant(function, leading[index]);
    }
    memcpy(slots + leading_count, values, count * sizeof(*slots));
    push(function, &list, allocate(function, shape, slots, leading_count + count));
    free(values);
    free(slots);
    return sequence(function, &list, I64);
}

/* `[tag][payload...]`; a payload-free value is one shared static object. */
static BoneWasmExpr tagged(BoneWasmFunction *function, size_t shape, size_t tag,
    const BoneIrExpressionId *payload, size_t count) {
    if (count == 0) {
        return constant(function, (int64_t)bone_wasm_static_tag(function->emitter, tag));
    }
    int64_t leading = (int64_t)tag;
    return construct(function, shape, &leading, 1, payload, count);
}

/* Checked arithmetic */

static BoneWasmExpr checked_binary(BoneWasmFunction *function, BoneWasmRuntime routine,
    BoneWasmExpr left, BoneWasmExpr right, BoneSpan span) {
    BoneWasmExpr operands[4] = {
        left, right, bone_wasm_offset(function->emitter, span.start),
        bone_wasm_offset(function->emitter, span.end),
    };
    return BinaryenCall(module_of(function),
        bone_wasm_runtime(function->emitter, routine), operands, 4, I64);
}

/* The routine for `+ - * / %` and their compound-assignment forms. */
static bool arithmetic_routine(BoneTokenKind operator_kind, BoneWasmRuntime *routine) {
    switch (operator_kind) {
        case BONE_TOKEN_PLUS:
        case BONE_TOKEN_PLUS_EQUAL: *routine = BONE_WASM_RUNTIME_ADD; return true;
        case BONE_TOKEN_MINUS:
        case BONE_TOKEN_MINUS_EQUAL: *routine = BONE_WASM_RUNTIME_SUB; return true;
        case BONE_TOKEN_STAR:
        case BONE_TOKEN_STAR_EQUAL: *routine = BONE_WASM_RUNTIME_MUL; return true;
        case BONE_TOKEN_SLASH:
        case BONE_TOKEN_SLASH_EQUAL: *routine = BONE_WASM_RUNTIME_DIV; return true;
        case BONE_TOKEN_PERCENT:
        case BONE_TOKEN_PERCENT_EQUAL: *routine = BONE_WASM_RUNTIME_REM; return true;
        default: return false;
    }
}

static bool comparison_op(BoneTokenKind operator_kind, BinaryenOp *op) {
    switch (operator_kind) {
        case BONE_TOKEN_LESS: *op = BinaryenLtSInt64(); return true;
        case BONE_TOKEN_LESS_EQUAL: *op = BinaryenLeSInt64(); return true;
        case BONE_TOKEN_GREATER: *op = BinaryenGtSInt64(); return true;
        case BONE_TOKEN_GREATER_EQUAL: *op = BinaryenGeSInt64(); return true;
        default: return false;
    }
}

/* Places */

static bool is_list(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    BoneWasmTypeId id = concrete(function, type, span);
    return bone_wasm_type_is_list(function->emitter, id);
}

static BoneWasmExpr data_call(BoneWasmFunction *function, BoneWasmRuntime routine,
    BoneWasmExpr *operands, size_t count) {
    return bone_wasm_data_call(function->emitter, routine, operands, count);
}

/*
 * In-place update. A list, map, record, tuple or text is written in place
 * only through a holder that holds it alone, which its count of one shows;
 * a holder that shares it writes a copy, which it then holds alone. So no
 * other holder ever sees the write. See docs/wasm-backend.md.
 */

/* The slot a field or tuple projection selects in its base object, or SIZE_MAX. */
static size_t projection_slot(BoneWasmFunction *function, const BoneIrProjection *projection) {
    const BoneIr *ir = function->emitter->ir;
    if (projection->kind == BONE_IR_PROJECTION_TUPLE_FIELD) return projection->ordinal;
    if (projection->kind == BONE_IR_PROJECTION_FIELD) {
        return projection->field
            - ir->definitions[ir->fields[projection->field].owner].fields.offset;
    }
    (void)unsupported(function, projection->span, "this projection");
    return SIZE_MAX;
}

static const BoneIrProjection *place_projection(const BoneWasmFunction *function,
    const BoneIrPlace *place, size_t index) {
    return &function->emitter->ir->projections[place->projections.offset + index];
}

/* The type of what projection `index` of a place reads from. */
static BoneIrTypeId projection_base_type(BoneWasmFunction *function, const BoneIrPlace *place,
    size_t index) {
    const BoneIr *ir = function->emitter->ir;
    if (index != 0) return place_projection(function, place, index - 1)->type;
    return place->root_kind == BONE_IR_PLACE_ROOT_LOCAL ? ir->locals[place->local].type
        : ir->expressions[place->temporary].type;
}

static bool place_indexed(const BoneWasmFunction *function, const BoneIrPlace *place) {
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (place_projection(function, place, index)->kind == BONE_IR_PROJECTION_INDEX) {
            return true;
        }
    }
    return false;
}

/*
 * Evaluates the index expressions of a place, in written order, into locals:
 * `keys[i]` for projection i, or BONE_WASM_NO_LOCAL when it is not an index.
 * A counted key is held until drop_keys. The caller frees the array.
 */
static BinaryenIndex *lower_place_keys(BoneWasmFunction *function, const BoneIrPlace *place,
    BoneWasmExprList *list) {
    BinaryenIndex *keys = malloc((place->projections.count + 1) * sizeof(*keys));
    if (keys == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < place->projections.count; ++index) {
        const BoneIrProjection *projection = place_projection(function, place, index);
        keys[index] = BONE_WASM_NO_LOCAL;
        if (projection->kind != BONE_IR_PROJECTION_INDEX) continue;
        BoneWasmExpr key = lower_expression(function, projection->index);
        if (expression_counted(function, projection->index)) {
            keys[index] = hold(function, list, key);
        } else {
            keys[index] = new_local(function);
            push(function, list, set(function, keys[index], key));
        }
    }
    return keys;
}

static void drop_keys(BoneWasmFunction *function, const BoneIrPlace *place,
    const BinaryenIndex *keys, BoneWasmExprList *list) {
    for (size_t index = place->projections.count; index != 0; --index) {
        const BoneIrProjection *projection = place_projection(function, place, index - 1);
        if (projection->kind == BONE_IR_PROJECTION_INDEX
            && expression_counted(function, projection->index)) {
            push(function, list, drop(function, keys[index - 1]));
        }
    }
}

/* The address of the element a list index selects, after its bounds check. */
static BoneWasmExpr list_slot(BoneWasmFunction *function, BoneWasmExpr list,
    BoneWasmExpr index, BoneSpan span) {
    BoneWasmExpr operands[4] = {
        list, index, constant(function, (int64_t)span.start),
        constant(function, (int64_t)span.end),
    };
    return data_call(function, BONE_WASM_RUNTIME_LIST_SLOT, operands, 4);
}

/* The address of the value a map holds for a key; a failure when it holds none. */
static BoneWasmExpr map_slot(BoneWasmFunction *function, BoneWasmTypeId map,
    BoneWasmExpr base, BoneWasmExpr key, BoneSpan span) {
    BoneWasmExpr operands[4] = {
        base, key, constant(function, (int64_t)span.start),
        constant(function, (int64_t)span.end),
    };
    return bone_wasm_map_call(function->emitter, map, BONE_WASM_MAP_SLOT, operands, 4);
}

/* What one projection reads from `base`; `key` holds an index's value. */
static BoneWasmExpr read_projection(BoneWasmFunction *function, const BoneIrPlace *place,
    size_t index, BoneWasmExpr base, BinaryenIndex key) {
    const BoneIrProjection *projection = place_projection(function, place, index);
    /* A distinct or refined value is its underlying value. */
    if (projection->kind == BONE_IR_PROJECTION_VALUE) return base;
    if (projection->kind == BONE_IR_PROJECTION_INDEX) {
        BoneWasmTypeId type = concrete(function,
            projection_base_type(function, place, index), projection->span);
        if (bone_wasm_type_is_list(function->emitter, type)) {
            return load(function,
                list_slot(function, base, get(function, key), projection->span), 0);
        }
        if (bone_wasm_type_is_bytes(function->emitter, type)) {
            BoneWasmExpr operands[4] = {
                base, get(function, key), constant(function, (int64_t)projection->span.start),
                constant(function, (int64_t)projection->span.end),
            };
            return data_call(function, BONE_WASM_RUNTIME_BYTES_AT, operands, 4);
        }
        return load(function,
            map_slot(function, type, base, get(function, key), projection->span), 0);
    }
    size_t slot = projection_slot(function, projection);
    return slot == SIZE_MAX ? base : load(function, base, slot);
}

/*
 * Reads a place, borrowing the value: the root value, then one step per
 * projection. The indexes of a place that has any are evaluated first, after
 * a temporary root. A temporary root that is counted is held in `*root`,
 * which the caller drops once done with the value; else that is
 * BONE_WASM_NO_LOCAL.
 */
static BoneWasmExpr read_place(BoneWasmFunction *function, const BoneIrPlace *place,
    BinaryenIndex *root) {
    BoneWasmExprList list = {0};
    BoneWasmExpr value;
    *root = BONE_WASM_NO_LOCAL;
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) {
        BoneWasmExpr temporary = lower_expression(function, place->temporary);
        if (expression_counted(function, place->temporary)) {
            *root = hold(function, &list, temporary);
        } else {
            *root = new_local(function);
            push(function, &list, set(function, *root, temporary));
        }
        value = get(function, *root);
        if (!expression_counted(function, place->temporary)) *root = BONE_WASM_NO_LOCAL;
    } else {
        value = get(function, local_slot(function, place->local));
    }
    BinaryenIndex *keys = NULL;
    if (place_indexed(function, place)) keys = lower_place_keys(function, place, &list);
    for (size_t index = 0; index < place->projections.count; ++index) {
        value = read_projection(function, place, index, value,
            keys == NULL ? BONE_WASM_NO_LOCAL : keys[index]);
    }
    if (keys != NULL) {
        /* The value outlives the keys that found it. */
        BoneWasmExprList after = {0};
        drop_keys(function, place, keys, &after);
        value = then(function, value, &after);
    }
    free(keys);
    if (list.count == 0) return value;
    push(function, &list, value);
    return sequence(function, &list, I64);
}

/* As read_place for a local place whose indexes are already in `keys`. */
static BoneWasmExpr read_place_keyed(BoneWasmFunction *function, const BoneIrPlace *place,
    const BinaryenIndex *keys) {
    BoneWasmExpr value = get(function, local_slot(function, place->local));
    for (size_t index = 0; index < place->projections.count; ++index) {
        value = read_projection(function, place, index, value, keys[index]);
    }
    return value;
}

/*
 * Walks a local place for a write, top down: each object on the path is
 * made one its holder holds alone (bone:own, a copy when it was shared), and
 * a list index is bounds-checked. With `insert`, a map the place ends in
 * gets an entry for a key it has none for; otherwise that is a failure.
 * Returns the local holding the address of the place's slot, or
 * BONE_WASM_NO_LOCAL when the place is the local itself.
 */
static BinaryenIndex walk_to_slot(BoneWasmFunction *function, const BoneIrPlace *place,
    const BinaryenIndex *keys, bool insert, BoneWasmExprList *list) {
    BinaryenIndex root = local_slot(function, place->local);
    BinaryenIndex address = BONE_WASM_NO_LOCAL;
    size_t last = SIZE_MAX;
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (place_projection(function, place, index)->kind != BONE_IR_PROJECTION_VALUE) {
            last = index;
        }
    }
    for (size_t index = 0; index < place->projections.count; ++index) {
        const BoneIrProjection *projection = place_projection(function, place, index);
        if (projection->kind == BONE_IR_PROJECTION_VALUE) continue;
        BoneWasmTypeId type = concrete(function, projection_base_type(function, place, index),
            projection->span);
        BinaryenIndex object = new_local(function);
        BoneWasmExpr held = address == BONE_WASM_NO_LOCAL ? get(function, root)
            : load(function, get(function, address), 0);
        push(function, list, set(function, object,
            bone_wasm_own(function->emitter, held, bone_wasm_shape(function->emitter, type))));
        bool map = bone_wasm_type_is_map(function->emitter, type);
        if (projection->kind == BONE_IR_PROJECTION_INDEX && map && insert && index == last) {
            /* `map[key] = value` gives a key the map lacks an entry. */
            BoneWasmExpr entry[2] = {get(function, object), get(function, keys[index])};
            push(function, list, set(function, object,
                bone_wasm_map_call(function->emitter, type, BONE_WASM_MAP_INSERT, entry, 2)));
        }
        push(function, list, address == BONE_WASM_NO_LOCAL
            ? set(function, root, get(function, object))
            : store(function, get(function, address), 0, get(function, object)));
        BoneWasmExpr slot;
        if (projection->kind == BONE_IR_PROJECTION_INDEX) {
            if (keys == NULL || (!map && !bone_wasm_type_is_list(function->emitter, type))) {
                push(function, list, unsupported(function, projection->span,
                    "assignment to this element"));
                return BONE_WASM_NO_LOCAL;
            }
            slot = map ? map_slot(function, type, get(function, object),
                    get(function, keys[index]), projection->span)
                : list_slot(function, get(function, object), get(function, keys[index]),
                    projection->span);
        } else {
            size_t field = projection_slot(function, projection);
            slot = BinaryenBinary(module_of(function), BinaryenAddInt64(), get(function, object),
                constant(function, (int64_t)(8 * (field == SIZE_MAX ? 0 : field))));
        }
        address = new_local(function);
        push(function, list, set(function, address, slot));
    }
    return address;
}

/* What the slot walk_to_slot found holds. */
static BoneWasmExpr slot_value(BoneWasmFunction *function, const BoneIrPlace *place,
    BinaryenIndex address) {
    return address == BONE_WASM_NO_LOCAL ? get(function, local_slot(function, place->local))
        : load(function, get(function, address), 0);
}

/* Puts a value in the slot walk_to_slot found, which takes it over. */
static BoneWasmExpr set_slot(BoneWasmFunction *function, const BoneIrPlace *place,
    BinaryenIndex address, BoneWasmExpr value) {
    return address == BONE_WASM_NO_LOCAL ? set(function, local_slot(function, place->local), value)
        : store(function, get(function, address), 0, value);
}

/*
 * Assigns an owned value to a local place whose indexes, if it has any, are
 * in `keys`: the value is computed first, then the place is walked, and what
 * the slot held before is released.
 */
static BoneWasmExpr assign_place(BoneWasmFunction *function, const BoneIrPlace *place,
    const BinaryenIndex *keys, bool insert, BoneWasmExpr value, BoneIrTypeId type,
    BoneSpan span) {
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) {
        return unsupported(function, span, "assignment to a temporary place");
    }
    BoneWasmExprList list = {0};
    BinaryenIndex computed = new_local(function);
    push(function, &list, set(function, computed, value));
    BinaryenIndex address = walk_to_slot(function, place, keys, insert, &list);
    if (counted(function, type, span)) {
        BinaryenIndex old = new_local(function);
        push(function, &list, set(function, old, slot_value(function, place, address)));
        push(function, &list, set_slot(function, place, address, get(function, computed)));
        push(function, &list, release(function, get(function, old)));
    } else {
        push(function, &list, set_slot(function, place, address, get(function, computed)));
    }
    return sequence(function, &list, BinaryenTypeNone());
}

/* Expressions */

/* An operand a construct only looks at, valid until `temporary`, when that
   is not BONE_WASM_NO_LOCAL, is dropped. */
typedef struct {
    BoneWasmExpr value;
    BinaryenIndex temporary;
} Borrowed;

/*
 * Lowers an operand that the construct `scope` only looks at, evaluating it
 * into a local at the end of `list`. A place in a local is read without a
 * reference of its own when nothing in the construct can assign to the
 * local, which keeps the value alive; so are `result`, `old(...)` and
 * `self`, which live as long as the clause reading them. Anything else
 * counted is held as an owned value until drop_borrowed.
 */
static Borrowed lower_borrowed(BoneWasmFunction *function, BoneIrExpressionId id,
    BoneIrExpressionId scope, BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    Borrowed borrowed = {.temporary = BONE_WASM_NO_LOCAL};
    BoneWasmExpr value = NULL;
    if (!expression_counted(function, id)) {
        value = lower_expression(function, id);
    } else if (expression->kind == BONE_IR_EXPR_PLACE) {
        const BoneIrPlace *place = &ir->places[expression->as.place];
        if (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL
            && !bone_ir_expression_assigns(ir, scope, place->local, NULL)) {
            BinaryenIndex root;
            value = read_place(function, place, &root);
        }
    } else if (expression->kind == BONE_IR_EXPR_RESULT) {
        value = get(function, function->contract_result);
    } else if (expression->kind == BONE_IR_EXPR_SNAPSHOT_READ) {
        value = get(function, function->snapshot_slots[expression->as.snapshot]);
    } else if (expression->kind == BONE_IR_EXPR_REFINEMENT_SELF) {
        value = get(function, function->refinement_self);
    }
    if (value == NULL) {
        borrowed.temporary = hold(function, list, lower_expression(function, id));
        borrowed.value = get(function, borrowed.temporary);
        return borrowed;
    }
    BinaryenIndex local = new_local(function);
    push(function, list, set(function, local, value));
    borrowed.value = get(function, local);
    return borrowed;
}

static void drop_borrowed(BoneWasmFunction *function, Borrowed borrowed,
    BoneWasmExprList *list) {
    if (borrowed.temporary != BONE_WASM_NO_LOCAL) {
        push(function, list, drop(function, borrowed.temporary));
    }
}

/* Reads a place as an owned value: one more reference to what it holds, or
   the local's own on its last use, which leaves 0 in the local. */
static BoneWasmExpr lower_place(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrPlace *place = &ir->places[expression->as.place];
    if (place->root_kind == BONE_IR_PLACE_ROOT_LOCAL && place->projections.count == 0
        && moves_local(function, (BoneIrExpressionId)(expression - ir->expressions),
            place->local)) {
        /* Still live for a `break` on a path that did not move it. */
        BinaryenIndex slot = local_slot(function, place->local);
        BinaryenIndex value = new_local(function);
        BoneWasmExpr steps[3] = {
            set(function, value, get(function, slot)), set(function, slot, constant(function, 0)),
            get(function, value),
        };
        return BinaryenBlock(module_of(function), NULL, steps, 3, I64);
    }
    BinaryenIndex root;
    BoneWasmExpr value = read_place(function, place, &root);
    if (counted(function, expression->type, expression->span)) value = retain(function, value);
    if (root == BONE_WASM_NO_LOCAL) return value;
    BoneWasmExprList after = {0};
    push(function, &after, drop(function, root));
    return then(function, value, &after);
}

/* `[a, b]`: a new list with no room to spare. */
static BoneWasmExpr lower_collection(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneIrSlice operands = expression->as.collection.operands;
    if (bone_wasm_type_is_bytes(function->emitter,
            concrete(function, expression->type, expression->span))) {
        /* `[length][bytes...]`, each element checked to be a byte as it is
           evaluated. */
        BoneWasmExprList list = {0};
        BinaryenIndex *bytes = malloc((operands.count + 1) * sizeof(*bytes));
        if (bytes == NULL) return bone_wasm_internal_error(function->emitter, "out of memory");
        for (size_t index = 0; index < operands.count; ++index) {
            BoneIrExpressionId element = ir->operands[operands.offset + index].value;
            BoneSpan span = ir->expressions[element].span;
            BoneWasmExpr checked[3] = {
                lower_expression(function, element),
                constant(function, (int64_t)span.start), constant(function, (int64_t)span.end),
            };
            bytes[index] = new_local(function);
            push(function, &list, set(function, bytes[index],
                data_call(function, BONE_WASM_RUNTIME_BYTE_CHECK, checked, 3)));
        }
        BinaryenIndex result = new_local(function);
        push(function, &list, set(function, result, bone_wasm_alloc(function->emitter,
            constant(function, (int64_t)(8 + operands.count)), 0)));
        push(function, &list, store(function, get(function, result), 0,
            constant(function, (int64_t)operands.count)));
        for (size_t index = 0; index < operands.count; ++index) {
            push(function, &list, BinaryenStore(module, 1, (uint32_t)(8 + index), 0,
                BinaryenUnary(module, BinaryenWrapInt64(), get(function, result)),
                get(function, bytes[index]), I64, BONE_WASM_MEMORY));
        }
        free(bytes);
        push(function, &list, get(function, result));
        return sequence(function, &list, I64);
    }
    if (expression->as.collection.is_map) {
        /* An empty map with room for every entry, then one insertion per
           entry: a key written twice keeps its place and its last value. */
        BoneWasmTypeId type = concrete(function, expression->type, expression->span);
        bool keys_counted = bone_wasm_type_counted(function->emitter,
            function->emitter->types[type].arguments[0]);
        bool values_counted = bone_wasm_type_counted(function->emitter,
            function->emitter->types[type].arguments[1]);
        BoneWasmExprList list = {0};
        BinaryenIndex map = new_local(function);
        BinaryenIndex value = new_local(function);
        BinaryenIndex old = new_local(function);
        push(function, &list, set(function, map, bone_wasm_alloc(function->emitter,
            constant(function, (int64_t)(8 * (BONE_WASM_COLLECTION_HEADER + operands.count))),
            bone_wasm_shape(function->emitter, type))));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_RESERVED, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_COUNT, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_CAPACITY, constant(function, (int64_t)(operands.count / 2))));
        /* Held while the entries are evaluated. */
        BinaryenIndex held = hold(function, &list, get(function, map));
        for (size_t index = 0; index + 1 < operands.count; index += 2) {
            BoneWasmExpr key_value = lower_expression(function,
                ir->operands[operands.offset + index].value);
            BinaryenIndex key;
            if (keys_counted) {
                key = hold(function, &list, key_value);
            } else {
                key = new_local(function);
                push(function, &list, set(function, key, key_value));
            }
            push(function, &list, set(function, value, lower_expression(function,
                ir->operands[operands.offset + index + 1].value)));
            BoneWasmExpr entry[2] = {get(function, held), get(function, key)};
            push(function, &list, set(function, held, bone_wasm_map_call(function->emitter,
                type, BONE_WASM_MAP_INSERT, entry, 2)));
            BinaryenIndex slot = new_local(function);
            push(function, &list, set(function, slot,
                map_slot(function, type, get(function, held), get(function, key),
                    expression->span)));
            if (values_counted) {
                push(function, &list, set(function, old, load(function, get(function, slot), 0)));
            }
            push(function, &list, store(function, get(function, slot), 0, get(function, value)));
            if (values_counted) push(function, &list, release(function, get(function, old)));
            if (keys_counted) push(function, &list, drop(function, key));
        }
        push(function, &list, take(function, held));
        return sequence(function, &list, I64);
    }
    BoneIrExpressionId *ids = operand_ids(function, operands);
    if (ids == NULL) return BinaryenUnreachable(module);
    int64_t header[BONE_WASM_COLLECTION_HEADER] = {
        [BONE_WASM_COLLECTION_RESERVED] = 0,
        [BONE_WASM_COLLECTION_COUNT] = (int64_t)operands.count,
        [BONE_WASM_COLLECTION_CAPACITY] = (int64_t)operands.count,
    };
    BoneWasmExpr object = construct(function, shape_of(function, expression->type,
        expression->span), header, BONE_WASM_COLLECTION_HEADER, ids, operands.count);
    free(ids);
    return object;
}

static void lower_pattern(BoneWasmFunction *function, BoneIrPatternId id,
    BinaryenIndex subject, const char *miss, BoneWasmExprList *tests,
    BoneWasmExprList *bindings);

/*
 * A `for` loop or a quantifier. What is gone through is evaluated once, into
 * locals, before the first iteration, which fixes the number of iterations: a
 * list's or bytes' length, or `end - start` for a range that is not empty. The
 * list, bytes or map is borrowed, or held when the body can assign to where it
 * came from.
 * `all` and `any` leave at the first element that decides them.
 */
static BoneWasmExpr lower_iteration(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneIterationKind kind = expression->as.iteration.kind;
    bool loop_statement = kind == BONE_ITERATION_FOR;
    bool range = expression->as.iteration.range_end != BONE_IR_NONE;
    bool map = false;
    bool bytes = false;
    BoneWasmExprList list = {0};
    BinaryenIndex source = new_local(function);
    BinaryenIndex limit = new_local(function);
    BinaryenIndex position = new_local(function);
    BinaryenIndex element = new_local(function);
    BinaryenIndex result = new_local(function);
    Borrowed gone_through = lower_borrowed(function, expression->as.iteration.source,
        (BoneIrExpressionId)(expression - ir->expressions), &list);
    push(function, &list, set(function, source, gone_through.value));
    if (range) {
        push(function, &list, set(function, limit,
            lower_expression(function, expression->as.iteration.range_end)));
        push(function, &list, set(function, position, get(function, source)));
    } else if (bone_wasm_type_is_bytes(function->emitter, concrete(function,
                   ir->expressions[expression->as.iteration.source].type, expression->span))) {
        /* `[length: i64][bytes...]`. */
        bytes = true;
        push(function, &list, set(function, limit, load(function, get(function, source), 0)));
        push(function, &list, set(function, position, constant(function, 0)));
    } else if (is_list(function, ir->expressions[expression->as.iteration.source].type,
            expression->span)) {
        push(function, &list, set(function, limit,
            load(function, get(function, source), BONE_WASM_COLLECTION_COUNT)));
        push(function, &list, set(function, position, constant(function, 0)));
    } else {
        map = true;
        push(function, &list, set(function, limit,
            load(function, get(function, source), BONE_WASM_COLLECTION_COUNT)));
        push(function, &list, set(function, position, constant(function, 0)));
    }
    push(function, &list, set(function, result,
        constant(function, kind == BONE_ITERATION_ALL ? 1 : 0)));

    BoneWasmLoop loop = {.outer = function->loop, .live = function->live_count};
    char top[24];
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    label(function, "each", top, sizeof(top));
    BoneWasmExprList step = {0};
    /* A range compares signed, a position in a list unsigned. */
    push(function, &step, BinaryenBreak(module, loop.break_label,
        BinaryenBinary(module, range ? BinaryenGeSInt64() : BinaryenGeUInt64(),
            get(function, position), get(function, limit)), NULL));
    /* An element is one slot; an entry of a map is two, its key first. A
       byte is loaded unsigned, so 0xFF is 255. */
    BoneWasmExpr slots = BinaryenBinary(module, BinaryenAddInt64(), get(function, source),
        BinaryenBinary(module, BinaryenShlInt64(), get(function, position),
            constant(function, map ? 4 : 3)));
    if (range) {
        push(function, &step, set(function, element, get(function, position)));
    } else if (bytes) {
        push(function, &step, set(function, element, BinaryenLoad(module, 1, false, 8, 0, I64,
            BinaryenUnary(module, BinaryenWrapInt64(), BinaryenBinary(module,
                BinaryenAddInt64(), get(function, source), get(function, position))),
            BONE_WASM_MEMORY)));
    } else {
        push(function, &step, set(function, element,
            load(function, slots, BONE_WASM_COLLECTION_HEADER)));
    }
    BoneWasmExprList bindings = {0};
    const BoneIrPattern *pattern = &ir->patterns[expression->as.iteration.pattern];
    if (map) {
        /* `(key, value)` names the two parts; no tuple is built. */
        BinaryenIndex value = new_local(function);
        push(function, &step, set(function, value, load(function,
            BinaryenExpressionCopy(slots, module), BONE_WASM_COLLECTION_HEADER + 1)));
        lower_pattern(function, ir->pattern_children[pattern->children.offset].pattern,
            element, loop.break_label, &step, &bindings);
        lower_pattern(function, ir->pattern_children[pattern->children.offset + 1].pattern,
            value, loop.break_label, &step, &bindings);
    } else {
        lower_pattern(function, expression->as.iteration.pattern, element,
            loop.break_label, &step, &bindings);
    }
    for (size_t binding = 0; binding < bindings.count; ++binding) {
        push(function, &step, bindings.items[binding]);
    }
    bone_wasm_list_free(&bindings);
    if (loop_statement) function->loop = &loop;
    BoneWasmLoop *outer_loop = function->loop;
    if (!loop_statement) function->loop = NULL;
    BoneWasmExpr body = lower_expression(function, expression->as.iteration.body);
    function->loop = loop_statement ? loop.outer : outer_loop;
    if (loop_statement) {
        /* `continue` leaves the body's block and goes on to the next element. */
        BoneWasmExpr dropped = BinaryenDrop(module, body);
        push(function, &step, BinaryenBlock(module, loop.continue_label, &dropped, 1,
            BinaryenTypeNone()));
    } else {
        BinaryenIndex value = new_local(function);
        push(function, &step, set(function, value, body));
        if (kind == BONE_ITERATION_SUM) {
            push(function, &step, set(function, result, checked_binary(function,
                BONE_WASM_RUNTIME_ADD, get(function, result), get(function, value),
                expression->span)));
        } else if (kind == BONE_ITERATION_COUNT) {
            push(function, &step, set(function, result, BinaryenBinary(module,
                BinaryenAddInt64(), get(function, result), get(function, value))));
        } else {
            /* The first element that decides the answer ends the iteration. */
            BoneWasmExprList decided = {0};
            push(function, &decided, set(function, result,
                constant(function, kind == BONE_ITERATION_ANY ? 1 : 0)));
            clear_live(function, loop.live, &decided);
            push(function, &decided, BinaryenBreak(module, loop.break_label, NULL, NULL));
            BoneWasmExpr holds = truthy(function, get(function, value));
            push(function, &step, BinaryenIf(module,
                kind == BONE_ITERATION_ANY ? holds : negated(function, holds),
                sequence(function, &decided, BinaryenTypeUnreachable()), NULL));
        }
    }
    /* The element's names are bound afresh for the next one. */
    release_scope(function, expression->as.iteration.cleanup, &step);
    push(function, &step, set(function, position, BinaryenBinary(module,
        BinaryenAddInt64(), get(function, position), constant(function, 1))));
    push(function, &step, BinaryenBreak(module, top, NULL, NULL));
    BoneWasmExpr repeat = BinaryenLoop(module, top,
        sequence(function, &step, BinaryenTypeUnreachable()));
    push(function, &list, BinaryenBlock(module, loop.break_label, &repeat, 1,
        BinaryenTypeNone()));
    drop_borrowed(function, gone_through, &list);
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

static BoneWasmExpr lower_unary(BoneWasmFunction *function, const BoneIrExpression *expression) {
    BoneWasmExpr operand = lower_expression(function, expression->as.unary.operand);
    if (expression->as.unary.operator_kind == BONE_TOKEN_BANG) {
        return boolean_of(function,
            BinaryenUnary(module_of(function), BinaryenEqZInt64(), operand));
    }
    BoneWasmExpr operands[3] = {
        operand, bone_wasm_offset(function->emitter, expression->span.start),
        bone_wasm_offset(function->emitter, expression->span.end),
    };
    return BinaryenCall(module_of(function),
        bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_NEG), operands, 3, I64);
}

/* Operators look at their operands and keep neither. */
static BoneWasmExpr lower_binary(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneTokenKind operator_kind = expression->as.binary.operator_kind;
    BoneIrExpressionId left_id = expression->as.binary.left;
    /* The right operand is only evaluated when the left one does not decide. */
    if (operator_kind == BONE_TOKEN_AMP_AMP) {
        return BinaryenIf(module, truthy(function, lower_expression(function, left_id)),
            lower_expression(function, expression->as.binary.right), constant(function, 0));
    }
    if (operator_kind == BONE_TOKEN_PIPE_PIPE) {
        return BinaryenIf(module, truthy(function, lower_expression(function, left_id)),
            constant(function, 1), lower_expression(function, expression->as.binary.right));
    }
    BoneIrExpressionId scope = (BoneIrExpressionId)(expression - ir->expressions);
    BoneWasmExprList list = {0};
    Borrowed left = lower_borrowed(function, left_id, scope, &list);
    Borrowed right = lower_borrowed(function, expression->as.binary.right, scope, &list);
    BoneWasmExpr result;
    BoneWasmRuntime routine;
    BinaryenOp comparison;
    if (operator_kind == BONE_TOKEN_PLUS
        && is_list(function, ir->expressions[left_id].type, expression->span)) {
        BoneWasmExpr operands[3] = {
            left.value, right.value,
            constant(function, (int64_t)shape_of(function, expression->type, expression->span)),
        };
        result = data_call(function, BONE_WASM_RUNTIME_LIST_CONCAT, operands, 3);
    } else if (operator_kind != BONE_TOKEN_EQUAL_EQUAL && operator_kind != BONE_TOKEN_BANG_EQUAL
        && is_text(function, ir->expressions[left_id].type, expression->span)) {
        result = bone_wasm_text_binary(function->emitter, operator_kind, left.value, right.value);
    } else if (arithmetic_routine(operator_kind, &routine)) {
        result = checked_binary(function, routine, left.value, right.value, expression->span);
    } else if (comparison_op(operator_kind, &comparison)) {
        result = boolean_of(function, BinaryenBinary(module, comparison, left.value,
            right.value));
    } else if (operator_kind == BONE_TOKEN_EQUAL_EQUAL || operator_kind == BONE_TOKEN_BANG_EQUAL) {
        BoneWasmExpr equal = bone_wasm_equal(function->emitter,
            concrete(function, ir->expressions[left_id].type, expression->span),
            left.value, right.value, expression->span);
        if (operator_kind == BONE_TOKEN_BANG_EQUAL) equal = negated(function, equal);
        result = boolean_of(function, equal);
    } else {
        result = unsupported(function, expression->span, "this binary operator");
    }
    BoneWasmExprList after = {0};
    drop_borrowed(function, right, &after);
    drop_borrowed(function, left, &after);
    push(function, &list, then(function, result, &after));
    return sequence(function, &list, I64);
}

/* The interpreter's call-depth check for a call at `span`; see bone:enter. */
static BoneWasmExpr enter(BoneWasmFunction *function, BoneWasmExpr start, BoneWasmExpr end) {
    BoneWasmExpr operands[2] = {start, end};
    return BinaryenCall(module_of(function),
        bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_ENTER), operands, 2,
        BinaryenTypeNone());
}

/*
 * Calls a body unit the way invoke() does: arguments first, then the depth
 * check at the call's span, then the body. The check is spliced in after the
 * last argument so no argument has to be spilled to make room for it.
 */
static BoneWasmExpr call_body(BoneWasmFunction *function, const char *name,
    BoneWasmExpr *arguments, size_t count, BoneSpan span) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmExpr check = enter(function, bone_wasm_offset(function->emitter, span.start),
        bone_wasm_offset(function->emitter, span.end));
    if (count == 0) {
        BoneWasmExpr children[2] = {check, BinaryenCall(module, name, NULL, 0, I64)};
        return BinaryenBlock(module, NULL, children, 2, I64);
    }
    BinaryenIndex last = new_local(function);
    BoneWasmExpr children[3] = {
        set(function, last, arguments[count - 1]), check, get(function, last),
    };
    arguments[count - 1] = BinaryenBlock(module, NULL, children, 3, I64);
    return BinaryenCall(module, name, arguments, (BinaryenIndex)count, I64);
}

/* Address of the cell the next `inout` argument of this activation uses. */
static size_t reserve_cell(BoneWasmFunction *function, bool holds_counted) {
    /* Owned too, but only from the function's start to its exits: see
       bone_wasm_lower_function. */
    if (function->cells == BONE_WASM_NO_LOCAL) function->cells = new_local(function);
    bool *grown = realloc(function->cell_counted,
        (function->cell_count + 1) * sizeof(*grown));
    if (grown == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
    } else {
        function->cell_counted = grown;
        grown[function->cell_count] = holds_counted;
    }
    return function->cell_count++;
}

static BoneWasmExpr cell_address(BoneWasmFunction *function, size_t cell) {
    return BinaryenBinary(module_of(function), BinaryenAddInt64(),
        get(function, function->cells), constant(function, (int64_t)(8 * cell)));
}

/*
 * An `inout` argument: the address of a cell holding the argument place's
 * current value, one more reference to it. The callee takes the reference
 * over and, when it returns, leaves the one to write back. A cell a failed
 * call left a value in is released before it is used again.
 */
static BoneWasmExpr pass_inout(BoneWasmFunction *function, BoneIrExpressionId place) {
    bool holds_counted = expression_counted(function, place);
    size_t cell = reserve_cell(function, holds_counted);
    BoneWasmExprList list = {0};
    BinaryenIndex value = new_local(function);
    push(function, &list, set(function, value, lower_expression(function, place)));
    if (holds_counted) {
        push(function, &list, release(function, load(function, cell_address(function, cell), 0)));
    }
    push(function, &list, store(function, cell_address(function, cell), 0, get(function, value)));
    push(function, &list, cell_address(function, cell));
    return sequence(function, &list, I64);
}

/* Assigns what the callee left in a cell back to the argument place,
   which takes the reference over. */
static BoneWasmExpr write_back(BoneWasmFunction *function, const BoneIrExpression *place,
    size_t cell, BoneSpan span) {
    BoneWasmExpr value = load(function, cell_address(function, cell), 0);
    if (function->cell_counted[cell]) {
        BinaryenIndex taken = new_local(function);
        BoneWasmExpr steps[3] = {
            set(function, taken, value),
            store(function, cell_address(function, cell), 0, constant(function, 0)),
            get(function, taken),
        };
        value = BinaryenBlock(module_of(function), NULL, steps, 3, I64);
    }
    return assign_place(function, &function->emitter->ir->places[place->as.place], NULL, false,
        value, place->type, span);
}

/*
 * The operands of a call, lowered in order into `values[leading...]`. An
 * argument is borrowed for the call (see lower_borrowed); an `inout` one is
 * passed in a cell, and `cells` records which operands have one.
 */
typedef struct {
    BoneIrSlice operands;
    BoneWasmExpr *values;
    size_t *cells;
    /* Total entries in values: leading slots, operands, trailing slots. */
    size_t count;
    /* What evaluates the arguments, in order, before the call. */
    BoneWasmExprList setup;
    /* What the call drops after it returns. */
    Borrowed *borrowed;
    size_t borrowed_count;
} CallArguments;

static bool start_arguments(BoneWasmFunction *function, BoneIrSlice operands,
    size_t leading, size_t trailing, CallArguments *arguments) {
    *arguments = (CallArguments){.operands = operands,
        .count = leading + operands.count + trailing};
    arguments->values = malloc((arguments->count + 1) * sizeof(*arguments->values));
    arguments->cells = malloc((operands.count + 1) * sizeof(*arguments->cells));
    arguments->borrowed = malloc((operands.count + 2) * sizeof(*arguments->borrowed));
    if (arguments->values == NULL || arguments->cells == NULL || arguments->borrowed == NULL) {
        free(arguments->values);
        free(arguments->cells);
        free(arguments->borrowed);
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    if (arguments->count > function->max_call_operands) {
        function->max_call_operands = arguments->count;
    }
    return true;
}

/* A value the call borrows, evaluated now. */
static BoneWasmExpr borrow_argument(BoneWasmFunction *function, CallArguments *arguments,
    BoneIrExpressionId id, BoneIrExpressionId scope) {
    Borrowed borrowed = lower_borrowed(function, id, scope, &arguments->setup);
    arguments->borrowed[arguments->borrowed_count++] = borrowed;
    return borrowed.value;
}

/* A value passed in a cell, evaluated now. */
static BoneWasmExpr cell_argument(BoneWasmFunction *function, CallArguments *arguments,
    BoneIrExpressionId place, size_t *cell) {
    BinaryenIndex address = new_local(function);
    push(function, &arguments->setup, set(function, address, pass_inout(function, place)));
    *cell = function->cell_count - 1;
    return get(function, address);
}

/*
 * The operands, in order. A parameter `callee` owns (BONE_IR_NONE: none) is
 * passed a reference of its own, held until the call takes it, so a failure
 * of a later operand releases it.
 */
static void lower_arguments(BoneWasmFunction *function, CallArguments *arguments,
    size_t leading, BoneIrExpressionId scope, BoneIrCallableId callee) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenIndex *held = malloc((arguments->operands.count + 1) * sizeof(*held));
    if (held == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return;
    }
    for (size_t index = 0; index < arguments->operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[arguments->operands.offset + index];
        arguments->cells[index] = SIZE_MAX;
        held[index] = BONE_WASM_NO_LOCAL;
        if (operand->access == BONE_ACCESS_EXCLUSIVE) {
            arguments->values[leading + index] = cell_argument(function, arguments,
                operand->value, &arguments->cells[index]);
        } else if (callee != BONE_IR_NONE
            && bone_wasm_parameter_owned(function->emitter, callee, operand->formal)
            && expression_counted(function, operand->value)) {
            held[index] = hold(function, &arguments->setup,
                lower_expression(function, operand->value));
        } else {
            arguments->values[leading + index] = borrow_argument(function, arguments,
                operand->value, scope);
        }
    }
    /* Taken only now, so a `break` in a later operand drops them. */
    for (size_t index = 0; index < arguments->operands.count; ++index) {
        if (held[index] != BONE_WASM_NO_LOCAL) {
            arguments->values[leading + index] = take(function, held[index]);
        }
    }
    /* A call that cannot fail writes every `inout` argument back, so a whole
       local passed `inout` gives its reference up once every operand is
       evaluated: the cell holds the only one, the callee changes the value
       in place, and the write-back stores it in the local again. A call that
       can fail leaves its `inout` arguments as they were, so they keep it. */
    for (size_t index = 0; !function->call_may_fail && index < arguments->operands.count;
        ++index) {
        if (arguments->cells[index] == SIZE_MAX
            || !function->cell_counted[arguments->cells[index]]) continue;
        const BoneIrExpression *actual = &ir->expressions[
            ir->operands[arguments->operands.offset + index].value];
        const BoneIrPlace *place = &ir->places[actual->as.place];
        if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL || place->projections.count != 0) {
            continue;
        }
        push(function, &arguments->setup, clear(function, local_slot(function, place->local)));
    }
    free(held);
}

/* The call's two trailing span arguments, for callees that check depth themselves. */
static void span_arguments(BoneWasmFunction *function, CallArguments *arguments,
    BoneSpan span) {
    arguments->values[arguments->count - 2] = bone_wasm_offset(function->emitter, span.start);
    arguments->values[arguments->count - 1] = bone_wasm_offset(function->emitter, span.end);
}

/* Failure: see BONE_WASM_GLOBAL_PENDING. */

static BoneWasmExpr pending(BoneWasmFunction *function) {
    function->emitter->failure_used = true;
    return BinaryenGlobalGet(module_of(function), BONE_WASM_GLOBAL_PENDING, I64);
}

static BoneWasmExpr set_pending(BoneWasmFunction *function, BoneWasmExpr tag) {
    function->emitter->failure_used = true;
    return BinaryenGlobalSet(module_of(function), BONE_WASM_GLOBAL_PENDING, tag);
}

static BoneWasmExpr is_pending(BoneWasmFunction *function) {
    return BinaryenBinary(module_of(function), BinaryenNeInt64(), pending(function),
        constant(function, 0));
}

/* Ends the function with the pending failure, as `return` ends it with a value. */
static BoneWasmExpr leave_failed(BoneWasmFunction *function) {
    function->fails = true;
    return BinaryenBreak(module_of(function), BONE_WASM_FAILED_LABEL, NULL, NULL);
}

/*
 * What follows the call being lowered when it can fail: a failure goes to
 * the `recover` arms of the `try` covering the call, or else ends this
 * function too. It is tested before anything is written back, so a failed
 * call leaves its `inout` arguments as they were.
 */
static void check_call_failure(BoneWasmFunction *function, BoneWasmExprList *list) {
    if (!function->call_may_fail) return;
    push(function, list, BinaryenIf(module_of(function), is_pending(function),
        function->call_failure_label != NULL
            ? BinaryenBreak(module_of(function), function->call_failure_label, NULL, NULL)
            : leave_failed(function),
        NULL));
    function->call_may_fail = false;
}

/*
 * After the call returns, each cell's value is assigned back to its argument
 * place, in parameter order, and what the call borrowed is dropped. The
 * arguments' setup comes first. Releases the argument arrays.
 */
static BoneWasmExpr finish_call(BoneWasmFunction *function, BoneWasmExpr call,
    CallArguments *arguments, BoneSpan span, BoneIrCallableId callee) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneWasmExprList list = arguments->setup;
    BinaryenIndex result = new_local(function);
    if (!bone_ir_offset_in_prelude(ir, span.start)
        && (callee == BONE_IR_NONE || bone_ir_callable_in_prelude(ir, callee))) {
        /* A call from the program's code that can run the prelude's (a
           function value's callee is not known here): while it runs, a
           runtime error in the prelude is reported at it (see bone:fail). */
        BinaryenIndex saved = new_local(function);
        push(function, &list, set(function, saved,
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_CALL_SPAN, I64)));
        push(function, &list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_CALL_SPAN,
            constant(function, (int64_t)(((uint64_t)span.start << 32) | (uint64_t)span.end))));
        push(function, &list, set(function, result, call));
        push(function, &list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_CALL_SPAN,
            get(function, saved)));
    } else {
        push(function, &list, set(function, result, call));
    }
    check_call_failure(function, &list);
    for (size_t index = 0; index < arguments->operands.count; ++index) {
        if (arguments->cells[index] == SIZE_MAX) continue;
        const BoneIrExpression *actual = &ir->expressions[
            ir->operands[arguments->operands.offset + index].value];
        push(function, &list, write_back(function, actual, arguments->cells[index], span));
    }
    for (size_t index = arguments->borrowed_count; index != 0; --index) {
        drop_borrowed(function, arguments->borrowed[index - 1], &list);
    }
    free(arguments->values);
    free(arguments->cells);
    free(arguments->borrowed);
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/*
 * The implementation method a piece of call-site evidence selects. Evidence
 * forwarded from one of the current function's own type parameters was
 * resolved when this instance was requested.
 */
static BoneIrCallableId resolve_evidence(const BoneWasmFunction *function,
    const BoneIrDispatchEvidence *evidence) {
    if (!evidence->forwarded) return evidence->method;
    /* `Self` in a trait's clauses: the implementation they are checked for. */
    if (evidence->parameter == BONE_IR_NONE) {
        return bone_ir_self_method(function->emitter->ir, function->instance->callable,
            evidence->requirement);
    }
    for (size_t index = 0; index < function->instance->evidence_count; ++index) {
        const BoneWasmEvidence *known = &function->instance->evidence[index];
        if (known->binding == evidence->parameter
            && known->requirement == evidence->requirement) return known->method;
    }
    return BONE_IR_NONE;
}

/*
 * The body unit a call to a function names. A generic callee is instantiated
 * for the call's type arguments, made concrete in the caller's environment,
 * together with the trait methods its bounds resolve to.
 */
static const char *callee_unit(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice type_arguments = expression->as.call.type_arguments;
    BoneIrSlice evidence = expression->as.call.evidence;
    if (type_arguments.count == 0 && evidence.count == 0) {
        return bone_wasm_unit(function->emitter, BONE_WASM_UNIT_BODY,
            expression->as.call.callable);
    }
    BoneWasmTypeId *types = malloc((type_arguments.count + 1) * sizeof(*types));
    BoneWasmEvidence *methods = malloc((evidence.count + 1) * sizeof(*methods));
    const char *name = "bone:missing";
    if (types == NULL || methods == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
    } else {
        for (size_t index = 0; index < type_arguments.count; ++index) {
            types[index] = concrete(function, ir->type_ids[type_arguments.offset + index],
                expression->span);
        }
        for (size_t index = 0; index < evidence.count; ++index) {
            const BoneIrDispatchEvidence *entry = &ir->evidence[evidence.offset + index];
            methods[index] = (BoneWasmEvidence){
                .binding = entry->binding,
                .requirement = entry->requirement,
                .method = resolve_evidence(function, entry),
            };
            if (methods[index].method == BONE_IR_NONE) {
                (void)bone_wasm_internal_error(function->emitter,
                    "forwarded trait evidence has no binding in the calling instance");
            }
        }
        name = bone_wasm_generic_unit(function->emitter, expression->as.call.callable,
            types, type_arguments.count, methods, evidence.count);
    }
    free(types);
    free(methods);
    return name;
}

static BoneWasmExpr lower_function_call(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrCallable *callee = &ir->callables[expression->as.call.callable];
    if (callee->body == BONE_IR_NONE
        && ir->definitions[callee->owner].intrinsic == BONE_INTRINSIC_NONE) {
        return unsupported(function, expression->span, "a call to a bodyless callable");
    }
    CallArguments arguments;
    if (!start_arguments(function, expression->as.call.operands, 0, 0, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    lower_arguments(function, &arguments, 0, (BoneIrExpressionId)(expression - ir->expressions),
        expression->as.call.callable);
    BoneWasmExpr call = call_body(function, callee_unit(function, expression),
        arguments.values, arguments.count, expression->span);
    return finish_call(function, call, &arguments, expression->span,
        expression->as.call.callable);
}

/*
 * `receiver.method(operands)` on a trait: the implementation is chosen
 * statically from the call's evidence. The receiver is the method's first
 * parameter; an `inout` receiver is passed and written back like any other
 * `inout` argument, before them.
 */
static BoneWasmExpr lower_method_call(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrCallableId method = BONE_IR_NONE;
    for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
        const BoneIrDispatchEvidence *candidate
            = &ir->evidence[expression->as.call.evidence.offset + index];
        if (candidate->requirement == expression->as.call.callable) {
            method = resolve_evidence(function, candidate);
            break;
        }
    }
    if (method == BONE_IR_NONE || ir->callables[method].body == BONE_IR_NONE) {
        return bone_wasm_internal_error(function->emitter,
            "a trait method call has no implementation evidence");
    }
    BoneIrExpressionId scope = (BoneIrExpressionId)(expression - ir->expressions);
    CallArguments arguments;
    if (!start_arguments(function, expression->as.call.operands, 1, 0, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    size_t cell = SIZE_MAX;
    arguments.values[0] = expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE
        ? cell_argument(function, &arguments, expression->as.call.receiver, &cell)
        : borrow_argument(function, &arguments, expression->as.call.receiver, scope);
    lower_arguments(function, &arguments, 1, scope, BONE_IR_NONE);
    BoneWasmExpr call = call_body(function,
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_BODY, method),
        arguments.values, arguments.count, expression->span);
    if (cell == SIZE_MAX) {
        return finish_call(function, call, &arguments, expression->span, method);
    }

    /* The receiver is written back before the other inout arguments. */
    BoneWasmExprList list = {0};
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, call));
    check_call_failure(function, &list);
    push(function, &list, write_back(function, &ir->expressions[expression->as.call.receiver],
        cell, expression->span));
    push(function, &list, get(function, result));
    BoneWasmExpr sequenced = sequence(function, &list, I64);
    return finish_call(function, sequenced, &arguments, expression->span, method);
}

/* Capabilities and function values */

/*
 * A capability is `[definition][payload]`: the payload is the handle the host
 * passed to the entry point for a capability the host provides, the source
 * capability of one built on a source, and 0 for one built from nothing. The
 * definition tells a call through an interface which operation runs.
 */
enum { CAPABILITY_DEFINITION, CAPABILITY_PAYLOAD };

/* Calls a function value `[table index][receiver or 0]` held in a local. */
static BoneWasmExpr call_function_value(BoneWasmFunction *function, BinaryenIndex value,
    CallArguments *arguments) {
    BinaryenModuleRef module = module_of(function);
    BinaryenType *types = malloc(arguments->count * sizeof(*types));
    if (types == NULL) return bone_wasm_internal_error(function->emitter, "out of memory");
    for (size_t index = 0; index < arguments->count; ++index) {
        types[index] = index + 2 < arguments->count ? I64 : BinaryenTypeInt32();
    }
    BoneWasmExpr call = BinaryenCallIndirect(module, BONE_WASM_TABLE,
        BinaryenUnary(module, BinaryenWrapInt64(), load(function, get(function, value), 0)),
        arguments->values, (BinaryenIndex)arguments->count,
        BinaryenTypeCreate(types, (BinaryenIndex)arguments->count), I64);
    free(types);
    return call;
}

/*
 * `callee(operands)` where the callee is a function value. The callee is
 * evaluated before the operands; the function it names does its own depth
 * check with the span passed along.
 */
static BoneWasmExpr lower_value_call(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    BoneIrExpressionId scope = (BoneIrExpressionId)(expression - function->emitter->ir->expressions);
    CallArguments arguments;
    if (!start_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    BinaryenIndex callee = new_local(function);
    push(function, &arguments.setup, set(function, callee,
        borrow_argument(function, &arguments, expression->as.call.callee, scope)));
    lower_arguments(function, &arguments, 1, scope, BONE_IR_NONE);
    arguments.values[0] = load(function, get(function, callee), 1);
    span_arguments(function, &arguments, expression->span);
    return finish_call(function, call_function_value(function, callee, &arguments),
        &arguments, expression->span, BONE_IR_NONE);
}

/* `receiver.operation(operands)`: straight to the operation's dispatch unit. */
static BoneWasmExpr lower_operation_call(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrExpression *callee = &ir->expressions[expression->as.call.callee];
    if (callee->kind != BONE_IR_EXPR_BOUND_OPERATION
        || callee->as.operation.callable != expression->as.call.callable) {
        return lower_value_call(function, expression);
    }
    CallArguments arguments;
    if (!start_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    BoneIrExpressionId scope = (BoneIrExpressionId)(expression - ir->expressions);
    arguments.values[0] = borrow_argument(function, &arguments, callee->as.operation.receiver,
        scope);
    lower_arguments(function, &arguments, 1, scope, BONE_IR_NONE);
    span_arguments(function, &arguments, expression->span);
    BoneWasmExpr call = BinaryenCall(module_of(function),
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_OPERATION,
            expression->as.call.callable),
        arguments.values, (BinaryenIndex)arguments.count, I64);
    return finish_call(function, call, &arguments, expression->span,
        expression->as.call.callable);
}

/* A function used as a value: one shared static object per function. */
static BoneWasmExpr lower_definition(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrCallableId callable = ir->definitions[expression->as.definition].callable;
    if (ir->definitions[expression->as.definition].kind != BONE_IR_DEFINITION_FUNCTION
        || ir->callables[callable].generic_parameters.count != 0) {
        return unsupported(function, expression->span, "a generic function used as a value");
    }
    size_t index = bone_wasm_table_index(function->emitter,
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_VALUE, callable));
    return constant(function,
        (int64_t)bone_wasm_static_function(function->emitter, index));
}

/*
 * A lambda: `[table index][environment]`, the environment `[captured
 * values...]`. A lambda that captures nothing is one shared static object,
 * as a named function's value is. Its function is this instance's: it has
 * this function's type arguments and evidence.
 */
static BoneWasmExpr lower_lambda(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    BoneWasmEmitter *emitter = function->emitter;
    const BoneIr *ir = emitter->ir;
    BoneIrCallableId callable = expression->as.lambda.callable;
    const BoneWasmInstance *instance = function->instance;
    size_t index = bone_wasm_table_index(emitter, bone_wasm_value_unit(emitter, callable,
        instance->type_arguments, instance->type_argument_count, instance->evidence,
        instance->evidence_count));
    BoneIrSlice captures = expression->as.lambda.captures;
    if (captures.count == 0) {
        return constant(function, (int64_t)bone_wasm_static_function(emitter, index));
    }
    size_t count = captures.count;
    bool *held = calloc(count + 1, sizeof(*held));
    BoneWasmExpr *slots = malloc((count + 1) * sizeof(*slots));
    if (held == NULL || slots == NULL) {
        free(held);
        free(slots);
        return bone_wasm_internal_error(emitter, "out of memory");
    }
    for (size_t capture = 0; capture < captures.count; ++capture) {
        BoneIrLocalId local = ir->roots[captures.offset + capture];
        held[capture] = counted(function, ir->locals[local].type, expression->span);
        slots[capture] = get(function, local_slot(function, local));
        if (held[capture]) slots[capture] = retain(function, slots[capture]);
    }
    BoneWasmExpr object[2] = {
        constant(function, (int64_t)index),
        allocate(function, bone_wasm_slots_shape(emitter, held, count), slots, count),
    };
    free(held);
    free(slots);
    return allocate(function, shape_of(function, expression->type, expression->span),
        object, 2);
}

/* `receiver.operation` as a value: the operation's dispatch unit plus its receiver. */
static BoneWasmExpr lower_bound_operation(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    size_t index = bone_wasm_table_index(function->emitter,
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_OPERATION,
            expression->as.operation.callable));
    int64_t leading = (int64_t)index;
    return construct(function, shape_of(function, expression->type, expression->span),
        &leading, 1, &expression->as.operation.receiver, 1);
}

/* `Capability { source }`, or `Capability {}` for one built on no source. */
static BoneWasmExpr lower_capability(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice fields = expression->as.record.fields;
    int64_t definition = (int64_t)expression->as.record.definition;
    if (fields.count == 0) {
        BoneWasmExpr slots[2] = {constant(function, definition), constant(function, 0)};
        return allocate(function, 0, slots, 2);
    }
    /* The payload of one built on a source is that capability. */
    static const bool counted_slots[2] = {false, true};
    BoneIrExpressionId source = ir->operands[fields.offset].value;
    return construct(function, bone_wasm_slots_shape(function->emitter, counted_slots, 2),
        &definition, 1, &source, 1);
}

static bool refinement_owned(const BoneIrObligation *obligation,
    BoneIrDefinitionId definition) {
    return obligation->owner_kind == BONE_CONTRACT_OWNER_TYPE
        && obligation->owner == definition;
}

static BoneWasmExpr check_predicate(BoneWasmFunction *function,
    const BoneIrObligation *obligation, BoneInterpreterCode code, const char *message) {
    BinaryenModuleRef module = module_of(function);
    return BinaryenIf(module,
        negated(function, truthy(function, lower_expression(function, obligation->predicate))),
        fail(function, code, function->emitter->ir->expressions[obligation->predicate].span,
            message),
        NULL);
}

static void raise_failure(BoneWasmFunction *function, BoneWasmExprList *list,
    BoneIrExpressionId error, BoneSpan span);

/*
 * A distinct or refined value is its underlying value. Making a refined one
 * first checks the type's predicate with `self` bound to that value, which
 * is held meanwhile. A predicate that does not hold is a defect, unless
 * `tried` (a construction marked with `try`) and the type names an error:
 * then it fails with that error, as a call whose guard held does.
 */
static BoneWasmExpr refined_value(BoneWasmFunction *function, BoneIrDefinitionId definition,
    BoneIrTypeId type, BoneSpan span, BoneWasmExpr value, bool tried) {
    const BoneIr *ir = function->emitter->ir;
    if (ir->definitions[definition].kind != BONE_IR_DEFINITION_REFINED) return value;

    /* A predicate is compiled in place. The recursion check rejects one
       that constructs its own type, directly or through other refined
       types, so the nesting ends; past 16 levels it is not compiled. */
    if (function->refinement_depth >= 16) {
        return unsupported(function, span,
            "refinement predicates that construct refined values more than 16 deep");
    }
    ++function->refinement_depth;
    BoneWasmExprList list = {0};
    bool held = counted(function, type, span);
    BinaryenIndex self;
    if (held) {
        self = hold(function, &list, value);
    } else {
        self = new_local(function);
        push(function, &list, set(function, self, value));
    }
    /* The predicate is written against the refined type's own parameters. */
    BoneWasmTypeEnv outer_env = function->env;
    BinaryenIndex outer_self = function->refinement_self;
    function->env = bone_wasm_nominal_env(function->emitter, concrete(function, type, span));
    function->refinement_self = self;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (!refinement_owned(obligation, definition)) continue;
        if (!tried || obligation->error == BONE_IR_NONE) {
            push(function, &list, check_predicate(function, obligation,
                BONE_INTERPRETER_REFINEMENT_VIOLATION,
                "refined type predicate was not satisfied"));
            continue;
        }
        BoneWasmExpr holds = truthy(function,
            lower_expression(function, obligation->predicate));
        BoneWasmExprList raised = {0};
        raise_failure(function, &raised, obligation->error, obligation->span);
        push(function, &raised, function->call_failure_label != NULL
            ? BinaryenBreak(module_of(function), function->call_failure_label, NULL, NULL)
            : leave_failed(function));
        push(function, &list, BinaryenIf(module_of(function), negated(function, holds),
            sequence(function, &raised, BinaryenTypeUnreachable()), NULL));
    }
    function->refinement_self = outer_self;
    function->env = outer_env;
    --function->refinement_depth;
    push(function, &list, held ? take(function, self) : get(function, self));
    return sequence(function, &list, I64);
}

static BoneWasmExpr lower_distinct_constructor(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneWasmExpr value = lower_expression(function,
        ir->operands[expression->as.call.operands.offset].value);
    return refined_value(function, expression->as.call.definition, expression->type,
        expression->span, value, function->call_may_fail);
}

static BoneWasmExpr lower_called(BoneWasmFunction *function,
    const BoneIrExpression *expression);

static BoneWasmExpr lower_call(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneWasmExpr result;
    /* A call can fail when a `try` marks it, when its effect row has a
       `fails<E>`, or when that row is open: an effect-row parameter of the
       enclosing function may stand for one. A `try` covers only this call,
       not the calls among its operands. */
    bool outer_may_fail = function->call_may_fail;
    const char *outer_label = function->call_failure_label;
    function->call_failure_label = function->try_label;
    function->call_may_fail = function->try_call
        || expression->as.call.effect_parameter != BONE_IR_NONE;
    function->try_call = false;
    function->try_label = NULL;
    for (size_t index = 0; index < expression->as.call.effects.count; ++index) {
        function->call_may_fail = function->call_may_fail
            || ir->effects[expression->as.call.effects.offset + index].error_type
                != BONE_IR_NONE;
    }
    result = lower_called(function, expression);
    function->call_may_fail = outer_may_fail;
    function->call_failure_label = outer_label;
    return result;
}

static BoneWasmExpr lower_called(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice operands = expression->as.call.operands;
    BoneIrExpressionId *ids;
    BoneWasmExpr result;
    switch (expression->as.call.kind) {
        case BONE_IR_CALL_FUNCTION:
            return lower_function_call(function, expression);
        case BONE_IR_CALL_DISTINCT_CONSTRUCTOR:
            return lower_distinct_constructor(function, expression);
        case BONE_IR_CALL_ENUM_CONSTRUCTOR:
            if ((ids = operand_ids(function, operands)) == NULL) break;
            result = tagged(function, shape_of(function, expression->type, expression->span),
                expression->as.call.variant
                - ir->definitions[expression->as.call.definition].variants.offset,
                ids, operands.count);
            free(ids);
            return result;
        case BONE_IR_CALL_METHOD:
            return lower_method_call(function, expression);
        case BONE_IR_CALL_CALLBACK:
            return lower_value_call(function, expression);
        case BONE_IR_CALL_CAPABILITY:
            return lower_operation_call(function, expression);
    }
    return BinaryenUnreachable(module_of(function));
}

/* `base with { ... }`: the base, borrowed, then the new values in
   declaration order, then a fresh record holding each new value or the
   base's field. A refined one is checked as its construction is, under
   `try` as well. */
static BoneWasmExpr lower_record_update(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    /* A `try` covers the update alone, not its base or new values. */
    bool tried = function->try_call;
    const char *failure_label = function->try_label;
    function->try_call = false;
    function->try_label = NULL;
    BoneIrSlice fields = ir->definitions[expression->as.record.definition].fields;
    BoneIrSlice operands = expression->as.record.fields;
    BoneWasmExpr *slots = calloc(fields.count + 1, sizeof(*slots));
    BoneIrExpressionId *ids = operand_ids(function, operands);
    if (slots == NULL || ids == NULL) {
        free(slots);
        free(ids);
        return bone_wasm_internal_error(function->emitter, "out of memory");
    }
    BoneWasmExprList list = {0};
    Borrowed base = lower_borrowed(function, expression->as.record.base,
        (BoneIrExpressionId)(expression - ir->expressions), &list);
    BinaryenIndex base_value = new_local(function);
    push(function, &list, set(function, base_value, base.value));
    BoneWasmExpr *values = lower_kept(function, ids, operands.count, &list);
    if (values == NULL) {
        free(slots);
        free(ids);
        bone_wasm_list_free(&list);
        return BinaryenUnreachable(module_of(function));
    }
    for (size_t index = 0; index < operands.count; ++index) {
        slots[ir->operands[operands.offset + index].formal - fields.offset] = values[index];
    }
    /* The fields are the wrapped record's, typed by its own type arguments
       even under a distinct or refined type (specification, Record update). */
    BoneWasmTypeEnv env = bone_wasm_nominal_env(function->emitter,
        bone_wasm_type_underlying(function->emitter,
            concrete(function, expression->type, expression->span)));
    for (size_t index = 0; index < fields.count; ++index) {
        if (slots[index] != NULL) continue;
        slots[index] = load(function, get(function, base_value), index);
        /* Shared with the base. */
        if (bone_wasm_type_counted(function->emitter, bone_wasm_type(function->emitter, &env,
                ir->fields[fields.offset + index].type, expression->span))) {
            slots[index] = retain(function, slots[index]);
        }
    }
    BoneWasmExpr record = allocate(function, shape_of(function, expression->type,
        expression->span), slots, fields.count);
    free(slots);
    free(values);
    free(ids);
    BoneWasmExprList after = {0};
    drop_borrowed(function, base, &after);
    record = then(function, record, &after);
    /* A distinct or refined value is the record it wraps. */
    const char *outer_label = function->call_failure_label;
    function->call_failure_label = failure_label;
    push(function, &list, expression->as.record.wrapper == BONE_IR_NONE ? record
        : refined_value(function, expression->as.record.wrapper, expression->type,
            expression->span, record, tried));
    function->call_failure_label = outer_label;
    return sequence(function, &list, I64);
}

static BoneWasmExpr lower_record(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    if (ir->definitions[expression->as.record.definition].kind
        == BONE_IR_DEFINITION_CAPABILITY) {
        return lower_capability(function, expression);
    }
    if (expression->as.record.base != BONE_IR_NONE) {
        return lower_record_update(function, expression);
    }
    /* Field operands are already in declaration order. */
    BoneIrExpressionId *ids = operand_ids(function, expression->as.record.fields);
    if (ids == NULL) return BinaryenUnreachable(module_of(function));
    BoneWasmExpr object = construct(function, shape_of(function, expression->type,
        expression->span), NULL, 0, ids, expression->as.record.fields.count);
    free(ids);
    return object;
}

static BoneWasmExpr lower_tuple(BoneWasmFunction *function, const BoneIrExpression *expression) {
    BoneIrExpressionId *ids = operand_ids(function, expression->as.tuple.operands);
    if (ids == NULL) return BinaryenUnreachable(module_of(function));
    BoneWasmExpr object = construct(function, shape_of(function, expression->type,
        expression->span), NULL, 0, ids, expression->as.tuple.operands.count);
    free(ids);
    return object;
}

/* Makes the names a scope binds live again, for code that runs while they
   are bound after code that released them was lowered. */
static void relive_scope(BoneWasmFunction *function, BoneIrSlice cleanup) {
    const BoneIr *ir = function->emitter->ir;
    for (size_t index = 0; index < cleanup.count; ++index) {
        BoneIrLocalId local = ir->cleanup_locals[cleanup.offset + index];
        if (local_owned(function, local)) make_live(function, local_slot(function, local));
    }
}

/* The names the condition's binding tests bound are released after the
   then-branch, and before the else-branch for those bound before the
   condition turned out false. */
static BoneWasmExpr lower_if(BoneWasmFunction *function, const BoneIrExpression *expression) {
    BoneIrExpressionId id = (BoneIrExpressionId)(expression - function->emitter->ir->expressions);
    BoneIrSlice cleanup = expression->as.if_expr.cleanup;
    BoneWasmExpr condition = lower_expression(function, expression->as.if_expr.condition);
    BoneWasmExpr then_branch = branch_value(function, id, expression->as.if_expr.then_branch,
        lower_expression(function, expression->as.if_expr.then_branch));
    BoneWasmExprList after = {0};
    release_scope(function, cleanup, &after);
    then_branch = then(function, then_branch, &after);
    BoneWasmExprList before = {0};
    release_scope(function, cleanup, &before);
    BoneWasmExpr else_branch = expression->as.if_expr.else_branch == BONE_IR_NONE
        ? constant(function, 0)
        : branch_value(function, id, expression->as.if_expr.else_branch,
            lower_expression(function, expression->as.if_expr.else_branch));
    if (before.count != 0) {
        push(function, &before, else_branch);
        else_branch = sequence(function, &before, I64);
    } else {
        bone_wasm_list_free(&before);
    }
    return BinaryenIf(module_of(function), truthy(function, condition),
        then_branch, else_branch);
}

/*
 * Tests the value in `subject` against a pattern. Tests branch to `miss` as
 * soon as one fails, so a payload is only read once its tag is known to match;
 * bindings are collected separately and take effect only after every test of
 * the arm has passed.
 */
static void lower_pattern(BoneWasmFunction *function, BoneIrPatternId id,
    BinaryenIndex subject, const char *miss, BoneWasmExprList *tests,
    BoneWasmExprList *bindings) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    const BoneIrPattern *pattern = &ir->patterns[id];
    size_t first_slot = 0;
    switch (pattern->kind) {
        case BONE_IR_PATTERN_WILDCARD:
            return;
        case BONE_IR_PATTERN_BINDING: {
            /* The name holds a reference of its own. */
            BoneWasmExpr value = get(function, subject);
            if (local_owned(function, pattern->binding)) value = retain(function, value);
            push(function, bindings, bind(function, pattern->binding, value));
            return;
        }
        case BONE_IR_PATTERN_BOOL:
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(), get(function, subject),
                    constant(function, pattern->boolean ? 1 : 0)), NULL));
            return;
        case BONE_IR_PATTERN_INTEGER:
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(), get(function, subject),
                    constant(function, pattern->integer)), NULL));
            return;
        case BONE_IR_PATTERN_RANGE: {
            const BoneIrPatternChild *bounds = &ir->pattern_children[pattern->children.offset];
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenLtSInt64(), get(function, subject),
                    constant(function, ir->patterns[bounds[0].pattern].integer)), NULL));
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenGtSInt64(), get(function, subject),
                    constant(function, ir->patterns[bounds[1].pattern].integer)), NULL));
            return;
        }
        case BONE_IR_PATTERN_TEXT: {
            BoneWasmExpr operands[2] = {
                get(function, subject),
                constant(function, (int64_t)bone_wasm_static_text(function->emitter,
                    pattern->text.bytes, pattern->text.length)),
            };
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenUnary(module, BinaryenEqZInt32(), BinaryenCall(module,
                    bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_TEXT_EQUAL),
                    operands, 2, BinaryenTypeInt32())), NULL));
            return;
        }
        case BONE_IR_PATTERN_VARIANT: {
            size_t tag = pattern->variant
                - ir->definitions[ir->variants[pattern->variant].owner].variants.offset;
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(),
                    load(function, get(function, subject), 0),
                    constant(function, (int64_t)tag)), NULL));
            first_slot = 1;
            break;
        }
        case BONE_IR_PATTERN_OR: {
            /* Each alternative is a block its tests leave for the next one;
               the one that matches sets its bindings and leaves them all.
               Every alternative binds the same locals. */
            char matched[24];
            label(function, "or", matched, sizeof(matched));
            BoneWasmExprList alternatives = {0};
            for (size_t index = 0; index < pattern->children.count; ++index) {
                char next[24];
                label(function, "alternative", next, sizeof(next));
                BoneWasmExprList steps = {0};
                BoneWasmExprList bound = {0};
                lower_pattern(function, ir->pattern_children[pattern->children.offset + index]
                    .pattern, subject, next, &steps, &bound);
                for (size_t binding = 0; binding < bound.count; ++binding) {
                    push(function, &steps, bound.items[binding]);
                }
                bone_wasm_list_free(&bound);
                push(function, &steps, BinaryenBreak(module, matched, NULL, NULL));
                push(function, &alternatives, BinaryenBlock(module, next, steps.items,
                    (BinaryenIndex)steps.count, BinaryenTypeNone()));
                bone_wasm_list_free(&steps);
            }
            push(function, &alternatives, BinaryenBreak(module, miss, NULL, NULL));
            push(function, tests, BinaryenBlock(module, matched, alternatives.items,
                (BinaryenIndex)alternatives.count, BinaryenTypeNone()));
            bone_wasm_list_free(&alternatives);
            return;
        }
        case BONE_IR_PATTERN_RECORD:
        case BONE_IR_PATTERN_TUPLE:
            break;
    }
    for (size_t index = 0; index < pattern->children.count; ++index) {
        const BoneIrPatternChild *child = &ir->pattern_children[pattern->children.offset + index];
        size_t slot = child->field != BONE_IR_NONE
            ? child->field - ir->definitions[pattern->definition].fields.offset
            : child->ordinal;
        BoneIrPatternKind kind = ir->patterns[child->pattern].kind;
        if (kind == BONE_IR_PATTERN_WILDCARD) continue;
        BinaryenIndex part = new_local(function);
        push(function, tests, set(function, part,
            load(function, get(function, subject), first_slot + slot)));
        lower_pattern(function, child->pattern, part, miss, tests, bindings);
    }
}

/*
 * One arm of a `match` or `try`, after its own tests: binds the names its
 * pattern found, then tries the guard; a false guard gives the names back
 * and falls through to `miss`. Then the subject, when it is held, is
 * dropped (or `released`, when that is not BONE_WASM_NO_LOCAL, is
 * released), and the body's value leaves for `done`, the arm's names
 * released. The subject is live again afterwards for the next arm.
 */
static void lower_arm(BoneWasmFunction *function, BoneIrExpressionId construct,
    const BoneIrArm *arm, const char *miss, const char *done, BinaryenIndex held,
    BinaryenIndex released, BoneWasmExprList *tests, BoneWasmExprList *bindings) {
    BinaryenModuleRef module = module_of(function);
    for (size_t binding = 0; binding < bindings->count; ++binding) {
        push(function, tests, bindings->items[binding]);
    }
    bone_wasm_list_free(bindings);
    if (arm->guard != BONE_IR_NONE) {
        BoneWasmExpr guard = lower_expression(function, arm->guard);
        BoneWasmExprList refused = {0};
        release_scope(function, arm->cleanup, &refused);
        push(function, &refused, BinaryenBreak(module, miss, NULL, NULL));
        push(function, tests, BinaryenIf(module, negated(function, truthy(function, guard)),
            sequence(function, &refused, BinaryenTypeUnreachable()), NULL));
        /* The names are bound again for the body. */
        relive_scope(function, arm->cleanup);
    }
    if (held != BONE_WASM_NO_LOCAL) push(function, tests, drop(function, held));
    if (released != BONE_WASM_NO_LOCAL) {
        push(function, tests, release(function, get(function, released)));
    }
    BoneWasmExpr body = branch_value(function, construct, arm->body,
        lower_expression(function, arm->body));
    BoneWasmExprList after = {0};
    release_scope(function, arm->cleanup, &after);
    push(function, tests, BinaryenBreak(module, done, NULL, then(function, body, &after)));
    if (held != BONE_WASM_NO_LOCAL) make_live(function, held);
}

/*
 * Arms are tried in order: pattern, then bindings, then guard. A false guard
 * falls through to the next arm; no arm at all is a NO_MATCH failure.
 */
static BoneWasmExpr lower_match(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    char done[24];
    label(function, "match", done, sizeof(done));
    BoneWasmExprList list = {0};
    Borrowed scrutinee = lower_borrowed(function, expression->as.match_expr.scrutinee,
        (BoneIrExpressionId)(expression - ir->expressions), &list);
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, subject, scrutinee.value));
    for (size_t index = 0; index < expression->as.match_expr.arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[
            expression->as.match_expr.arms.offset + index]];
        char miss[24];
        label(function, "arm", miss, sizeof(miss));
        BoneWasmExprList tests = {0};
        BoneWasmExprList bindings = {0};
        lower_pattern(function, arm->pattern, subject, miss, &tests, &bindings);
        lower_arm(function, (BoneIrExpressionId)(expression - ir->expressions), arm, miss,
            done, scrutinee.temporary, BONE_WASM_NO_LOCAL, &tests, &bindings);
        BoneWasmExpr attempt = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        bone_wasm_list_free(&tests);
        push(function, &list, attempt);
    }
    if (scrutinee.temporary != BONE_WASM_NO_LOCAL) make_dead(function, scrutinee.temporary);
    push(function, &list, fail(function, BONE_INTERPRETER_NO_MATCH, expression->span,
        "match has no runtime arm"));
    BoneWasmExpr block = BinaryenBlock(module, done, list.items,
        (BinaryenIndex)list.count, I64);
    bone_wasm_list_free(&list);
    return block;
}

/*
 * `try call recover { arms }`. A call that returns is the value of the whole
 * expression, or goes to the arm that takes the call's result when the block
 * has one. A call that fails branches out with the failure pending: what
 * was held for evaluating the call is released, the failure is taken off,
 * and the arms for its error type are tried in order as in `match`, with
 * the error value as the subject. The arm that takes the error releases
 * it, once its names hold their own references; an error no arm is for is
 * made pending again and ends this function as well.
 */
static BoneWasmExpr lower_try(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrExpressionId id = (BoneIrExpressionId)(expression - ir->expressions);
    BinaryenModuleRef module = module_of(function);
    BoneIrSlice arms = expression->as.try_expr.arms;
    char done[24];
    char caught[24];
    label(function, "try", done, sizeof(done));
    label(function, "caught", caught, sizeof(caught));
    BoneIrArmId success = expression->as.try_expr.success;
    size_t owned_before = function->owned_count;
    function->try_call = true;
    function->try_label = arms.count == 0 ? NULL : caught;
    BoneWasmExpr call = lower_expression(function, expression->as.try_expr.call);
    function->try_call = false;
    function->try_label = NULL;
    if (arms.count == 0) return call;

    BoneWasmExprList list = {0};
    BoneWasmExpr returned;
    if (success == BONE_IR_NONE) {
        returned = BinaryenBreak(module, done, NULL,
            branch_value(function, id, expression->as.try_expr.call, call));
    } else {
        /* The arm for the call's result: its pattern binds the value or
           ignores it, and its body is the value of the expression. A failure
           of the call has already branched to `caught`. */
        const BoneIrArm *arm = &ir->arms[success];
        BoneWasmExprList taken = {0};
        BoneWasmExprList bindings = {0};
        BinaryenIndex value;
        BinaryenIndex held = BONE_WASM_NO_LOCAL;
        if (expression_counted(function, expression->as.try_expr.call)) {
            held = value = hold(function, &taken, call);
        } else {
            value = new_local(function);
            push(function, &taken, set(function, value, call));
        }
        lower_pattern(function, arm->pattern, value, caught, &taken, &bindings);
        lower_arm(function, id, arm, caught, done, held, BONE_WASM_NO_LOCAL, &taken,
            &bindings);
        if (held != BONE_WASM_NO_LOCAL) make_dead(function, held);
        returned = sequence(function, &taken, BinaryenTypeUnreachable());
    }
    push(function, &list, BinaryenBlock(module, caught, &returned, 1, BinaryenTypeNone()));
    /* Everything set while evaluating the call is dead now. */
    for (size_t index = owned_before; index < function->owned_count; ++index) {
        push(function, &list, clear(function, function->owned[index]));
    }
    BinaryenIndex tag = new_local(function);
    push(function, &list, set(function, tag, pending(function)));
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, subject,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_VALUE, I64)));
    push(function, &list, set_pending(function, constant(function, 0)));
    for (size_t index = 0; index < arms.count; ++index) {
        if (ir->arm_ids[arms.offset + index] == success) continue;
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        const BoneIrPattern *pattern = &ir->patterns[arm->pattern];
        char miss[24];
        label(function, "arm", miss, sizeof(miss));
        BoneWasmExprList tests = {0};
        BoneWasmExprList bindings = {0};
        push(function, &tests, BinaryenBreak(module, miss,
            BinaryenBinary(module, BinaryenNeInt64(), get(function, tag),
                constant(function, bone_wasm_error_tag(function->emitter,
                    concrete(function, pattern->type, pattern->span)))), NULL));
        lower_pattern(function, arm->pattern, subject, miss, &tests, &bindings);
        lower_arm(function, id, arm, miss, done, BONE_WASM_NO_LOCAL,
            counted(function, pattern->type, pattern->span) ? subject : BONE_WASM_NO_LOCAL,
            &tests, &bindings);
        BoneWasmExpr attempt = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        bone_wasm_list_free(&tests);
        push(function, &list, attempt);
    }
    push(function, &list, set_pending(function, get(function, tag)));
    push(function, &list, leave_failed(function));
    BoneWasmExpr block = BinaryenBlock(module, done, list.items,
        (BinaryenIndex)list.count, I64);
    bone_wasm_list_free(&list);
    return block;
}

/* Makes the value of the expression `error` the pending failure, raised at
   `span`; the failure takes the value over. What leaves the function
   afterwards is the caller's to add. */

static void raise_failure(BoneWasmFunction *function, BoneWasmExprList *list,
    BoneIrExpressionId error, BoneSpan span) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmEmitter *emitter = function->emitter;
    BinaryenIndex value = new_local(function);
    /* Evaluating the error may itself raise and recover from failures. */
    push(function, list, set(function, value, lower_expression(function, error)));
    push(function, list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_VALUE,
        get(function, value)));
    push(function, list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_START,
        bone_wasm_offset(emitter, span.start)));
    push(function, list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_END,
        bone_wasm_offset(emitter, span.end)));
    push(function, list, set_pending(function, constant(function,
        bone_wasm_error_tag(emitter, concrete(function,
            emitter->ir->expressions[error].type, span)))));
}

/* `fail error`: makes the error the pending failure and ends the function. */
static BoneWasmExpr lower_fail(BoneWasmFunction *function, const BoneIrStatement *statement) {
    BoneWasmExprList list = {0};
    raise_failure(function, &list, statement->expression, statement->span);
    push(function, &list, leave_failed(function));
    return sequence(function, &list, BinaryenTypeUnreachable());
}

/* Statements */

/*
 * The clauses of a `while` or `loop`, as the interpreter checks them: the
 * invariants at the head of the loop, on entry and after every iteration
 * that goes round again; the measure each time the body begins, which, when
 * the body begins again, must have been non-negative the last time and be
 * smaller now. `previous` holds the measure when the body last began, and
 * `begun` is 1 once it has.
 */
static void check_loop_invariants(BoneWasmFunction *function, const BoneIrStatement *statement,
    BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    for (size_t index = 0; index < statement->loop_obligations.count; ++index) {
        const BoneIrLoopObligation *obligation
            = &ir->loop_obligations[statement->loop_obligations.offset + index];
        if (obligation->kind != BONE_LOOP_OBLIGATION_INVARIANT_ENTRY) continue;
        push(function, list, BinaryenIf(module_of(function),
            negated(function, truthy(function, lower_expression(function, obligation->expression))),
            fail(function, BONE_INTERPRETER_LOOP_INVARIANT_VIOLATION, obligation->span,
                "loop invariant was not satisfied"),
            NULL));
    }
}

static void check_loop_measure(BoneWasmFunction *function, const BoneIrStatement *statement,
    BinaryenIndex previous, BinaryenIndex begun, BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    for (size_t index = 0; index < statement->loop_obligations.count; ++index) {
        const BoneIrLoopObligation *obligation
            = &ir->loop_obligations[statement->loop_obligations.offset + index];
        if (obligation->kind != BONE_LOOP_OBLIGATION_DECREASES_NONNEGATIVE) continue;
        BinaryenIndex measure = new_local(function);
        push(function, list, set(function, measure,
            lower_expression(function, obligation->expression)));
        BoneWasmExpr again = BinaryenUnary(module, BinaryenEqZInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, begun)));
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenAndInt32(), again,
                BinaryenBinary(module, BinaryenLtSInt64(), get(function, previous),
                    constant(function, 0))),
            fail(function, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION, obligation->span,
                "decreases measure was negative"),
            NULL));
        again = BinaryenUnary(module, BinaryenEqZInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, begun)));
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenAndInt32(), again,
                BinaryenBinary(module, BinaryenGeSInt64(), get(function, measure),
                    get(function, previous))),
            fail(function, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION, obligation->span,
                "decreases measure did not get smaller"),
            NULL));
        push(function, list, set(function, previous, get(function, measure)));
        push(function, list, set(function, begun, constant(function, 1)));
    }
}

static BoneWasmExpr lower_loop(BoneWasmFunction *function, const BoneIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmLoop loop = {.outer = function->loop, .live = function->live_count};
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    BinaryenIndex previous = new_local(function);
    BinaryenIndex begun = new_local(function);
    function->loop = &loop;
    BoneWasmExprList body = {0};
    check_loop_invariants(function, statement, &body);
    /* `break`/`continue` inside the condition target this loop too. What
       the condition's binding tests bound is released when it is false and
       after each run of the body. */
    if (statement->kind == BONE_IR_STATEMENT_WHILE) {
        BoneWasmExpr holds = truthy(function, lower_expression(function, statement->condition));
        BoneWasmExprList leave = {0};
        release_scope(function, statement->cleanup, &leave);
        relive_scope(function, statement->cleanup);
        push(function, &leave, BinaryenBreak(module, loop.break_label, NULL, NULL));
        push(function, &body, BinaryenIf(module, negated(function, holds),
            sequence(function, &leave, BinaryenTypeUnreachable()), NULL));
    }
    check_loop_measure(function, statement, previous, begun, &body);
    push(function, &body, BinaryenDrop(module,
        lower_expression(function, statement->expression)));
    release_scope(function, statement->cleanup, &body);
    push(function, &body, BinaryenBreak(module, loop.continue_label, NULL, NULL));
    function->loop = loop.outer;
    BoneWasmExpr parts[2] = {
        set(function, begun, constant(function, 0)),
        BinaryenLoop(module, loop.continue_label, sequence(function, &body, BinaryenTypeNone())),
    };
    BoneWasmExpr inside = BinaryenBlock(module, NULL, parts, 2, BinaryenTypeNone());
    return BinaryenBlock(module, loop.break_label, &inside, 1, BinaryenTypeNone());
}

/*
 * `place += more` for a list, text or bytes place: the old value followed by
 * more's elements or bytes. When the right-hand side can assign to the
 * place's local, the place is read first and kept, and the result is a new
 * value. Otherwise the right-hand side is evaluated first and then the
 * place is walked, which leaves the value one the place holds alone, and
 * extended in place when its block has room: so building a list, map or
 * text piece by piece copies each piece a bounded number of times.
 */
static void lower_extend(BoneWasmFunction *function, const BoneIrStatement *statement,
    const BoneIrPlace *place, const BinaryenIndex *keys, BoneIrTypeId type,
    BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    bool list_place = is_list(function, type, statement->span);
    BoneWasmExpr shape = constant(function, (int64_t)shape_of(function, type, statement->span));
    if (bone_ir_expression_assigns(ir, statement->expression, place->local, NULL)) {
        BinaryenIndex current = hold(function, list,
            retain(function, read_place_keyed(function, place, keys)));
        BinaryenIndex more = hold(function, list,
            lower_expression(function, statement->expression));
        BoneWasmExpr operands[3] = {get(function, current), get(function, more), shape};
        BoneWasmExpr joined = list_place
            ? data_call(function, BONE_WASM_RUNTIME_LIST_CONCAT, operands, 3)
            : bone_wasm_text_binary(function->emitter, BONE_TOKEN_PLUS, operands[0],
                operands[1]);
        push(function, list, assign_place(function, place, keys, false, joined, type,
            statement->span));
        push(function, list, drop(function, more));
        push(function, list, drop(function, current));
        return;
    }
    const BoneIrExpression *right = &ir->expressions[statement->expression];
    if (!list_place && right->kind == BONE_IR_EXPR_COLLECTION
        && bone_wasm_type_is_bytes(function->emitter, concrete(function, right->type,
            right->span))) {
        /* `bytes += [a, b]`: each byte is evaluated and checked, then all are
           written after the old ones, without building the literal. */
        BoneIrSlice operands = right->as.collection.operands;
        BinaryenIndex *bytes = malloc((operands.count + 1) * sizeof(*bytes));
        if (bytes == NULL) {
            (void)bone_wasm_internal_error(function->emitter, "out of memory");
            return;
        }
        for (size_t index = 0; index < operands.count; ++index) {
            BoneIrExpressionId element = ir->operands[operands.offset + index].value;
            BoneSpan span = ir->expressions[element].span;
            BoneWasmExpr checked[3] = {
                lower_expression(function, element),
                constant(function, (int64_t)span.start), constant(function, (int64_t)span.end),
            };
            bytes[index] = new_local(function);
            push(function, list, set(function, bytes[index],
                data_call(function, BONE_WASM_RUNTIME_BYTE_CHECK, checked, 3)));
        }
        BinaryenIndex address = walk_to_slot(function, place, keys, false, list);
        BinaryenIndex old = new_local(function);
        BinaryenIndex extended = new_local(function);
        push(function, list, set(function, old, slot_value(function, place, address)));
        BoneWasmExpr reserve[2] = {
            get(function, old), constant(function, (int64_t)operands.count),
        };
        push(function, list, set(function, extended,
            data_call(function, BONE_WASM_RUNTIME_TEXT_RESERVE, reserve, 2)));
        push(function, list, set_slot(function, place, address, get(function, extended)));
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), get(function, extended),
                get(function, old)),
            release(function, get(function, old)), NULL));
        /* The address of the first new byte, less the header. */
        BinaryenIndex end = new_local(function);
        push(function, list, set(function, end, BinaryenBinary(module, BinaryenSubInt64(),
            BinaryenBinary(module, BinaryenAddInt64(), get(function, extended),
                load(function, get(function, extended), 0)),
            constant(function, (int64_t)operands.count))));
        for (size_t index = 0; index < operands.count; ++index) {
            push(function, list, BinaryenStore(module, 1, (uint32_t)(8 + index), 0,
                BinaryenUnary(module, BinaryenWrapInt64(), get(function, end)),
                get(function, bytes[index]), I64, BONE_WASM_MEMORY));
        }
        free(bytes);
        return;
    }
    Borrowed more = lower_borrowed(function, statement->expression, statement->expression, list);
    BinaryenIndex address = walk_to_slot(function, place, keys, false, list);
    BoneWasmExpr operands[3] = {slot_value(function, place, address), more.value, shape};
    push(function, list, set_slot(function, place, address, list_place
        ? data_call(function, BONE_WASM_RUNTIME_LIST_APPEND, operands, 3)
        : data_call(function, BONE_WASM_RUNTIME_TEXT_APPEND, operands, 2)));
    drop_borrowed(function, more, list);
}

/*
 * `place = value` and `place op= value`. The indexes of the place are
 * evaluated first, then the right-hand side, and only then is the place
 * walked and written; a compound assignment reads the place in between.
 */
static BoneWasmExpr lower_assignment(BoneWasmFunction *function,
    const BoneIrStatement *statement) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrExpression *target = &ir->expressions[statement->target];
    const BoneIrPlace *place = &ir->places[target->as.place];
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) {
        return unsupported(function, statement->span, "assignment to a temporary place");
    }
    BoneWasmExprList list = {0};
    BinaryenIndex *keys = lower_place_keys(function, place, &list);
    if (keys == NULL) return sequence(function, &list, BinaryenTypeNone());
    BoneWasmRuntime routine;
    if (statement->operator_kind == BONE_TOKEN_EQUAL) {
        push(function, &list, assign_place(function, place, keys, true,
            lower_expression(function, statement->expression), target->type, statement->span));
    } else if (!arithmetic_routine(statement->operator_kind, &routine)) {
        push(function, &list,
            unsupported(function, statement->span, "this assignment operator"));
    } else if (statement->operator_kind == BONE_TOKEN_PLUS_EQUAL
        && (is_list(function, target->type, statement->span)
            || is_text(function, target->type, statement->span))) {
        lower_extend(function, statement, place, keys, target->type, &list);
    } else {
        /* The target, a number, is read before the right-hand side runs. */
        BinaryenIndex current = new_local(function);
        push(function, &list, set(function, current,
            read_place_keyed(function, place, keys)));
        BoneWasmExpr value = lower_expression(function, statement->expression);
        push(function, &list, assign_place(function, place, keys, false,
            checked_binary(function, routine, get(function, current), value, statement->span),
            target->type, statement->span));
    }
    drop_keys(function, place, keys, &list);
    free(keys);
    return sequence(function, &list, BinaryenTypeNone());
}

/*
 * A destructuring `let`: the value is evaluated once, borrowed, and matched
 * against the pattern, whose bindings are set once every test has passed.
 */
static BoneWasmExpr lower_let_pattern(BoneWasmFunction *function,
    const BoneIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    char done[24];
    char miss[24];
    label(function, "let", done, sizeof(done));
    label(function, "miss", miss, sizeof(miss));
    BinaryenIndex subject = new_local(function);
    BoneWasmExprList tests = {0};
    BoneWasmExprList bindings = {0};
    Borrowed value = lower_borrowed(function, statement->expression, statement->expression,
        &tests);
    push(function, &tests, set(function, subject, value.value));
    lower_pattern(function, statement->pattern, subject, miss, &tests, &bindings);
    for (size_t binding = 0; binding < bindings.count; ++binding) {
        push(function, &tests, bindings.items[binding]);
    }
    bone_wasm_list_free(&bindings);
    drop_borrowed(function, value, &tests);
    push(function, &tests, BinaryenBreak(module, done, NULL, NULL));
    BoneWasmExpr matched = BinaryenBlock(module, miss, tests.items,
        (BinaryenIndex)tests.count, BinaryenTypeNone());
    bone_wasm_list_free(&tests);
    /* A miss runs the else block, which leaves. */
    if (value.temporary != BONE_WASM_NO_LOCAL) make_live(function, value.temporary);
    BoneWasmExpr children[3] = {matched};
    BinaryenIndex count = 1;
    if (statement->else_block != BONE_IR_NONE) {
        children[count++] = BinaryenDrop(module,
            lower_expression(function, statement->else_block));
    }
    if (value.temporary != BONE_WASM_NO_LOCAL) make_dead(function, value.temporary);
    children[count++] = fail(function, BONE_INTERPRETER_NO_MATCH, statement->span,
        "let pattern did not match");
    return BinaryenBlock(module, done, children, count, BinaryenTypeNone());
}

/* Evaluates an expression for its effects: an owned result is released. */
static BoneWasmExpr discard(BoneWasmFunction *function, BoneIrExpressionId id) {
    BoneWasmExpr value = lower_expression(function, id);
    return expression_counted(function, id) ? release(function, value)
        : BinaryenDrop(module_of(function), value);
}

static BoneWasmExpr lower_statement(BoneWasmFunction *function,
    const BoneIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    switch (statement->kind) {
        case BONE_IR_STATEMENT_LET:
            if (statement->pattern != BONE_IR_NONE) return lower_let_pattern(function, statement);
            return bind(function, statement->local,
                lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_FOR:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_ASSIGNMENT:
            return lower_assignment(function, statement);
        case BONE_IR_STATEMENT_RETURN:
            return BinaryenBreak(module, BONE_WASM_RETURN_LABEL, NULL,
                statement->expression == BONE_IR_NONE ? constant(function, 0)
                    : lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_EXPRESSION:
            return discard(function, statement->expression);
        case BONE_IR_STATEMENT_LOOP:
        case BONE_IR_STATEMENT_WHILE:
            return lower_loop(function, statement);
        case BONE_IR_STATEMENT_BREAK:
        case BONE_IR_STATEMENT_CONTINUE: {
            /* What the loop's body has live is dropped on the way out. */
            BoneWasmExprList list = {0};
            clear_live(function, function->loop->live, &list);
            push(function, &list, BinaryenBreak(module,
                statement->kind == BONE_IR_STATEMENT_BREAK
                    ? function->loop->break_label : function->loop->continue_label, NULL, NULL));
            return sequence(function, &list, BinaryenTypeUnreachable());
        }
        case BONE_IR_STATEMENT_FAIL:
            return lower_fail(function, statement);
        case BONE_IR_STATEMENT_PANIC:
            return bone_wasm_fail_text(function->emitter, BONE_INTERPRETER_PANIC,
                statement->span, lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_UNREACHABLE:
            return fail(function, BONE_INTERPRETER_REACHED_UNREACHABLE, statement->span,
                "execution reached an unreachable statement");
        case BONE_IR_STATEMENT_REQUIRE: {
            /* A fallback that completes instead of leaving is itself a failure. */
            BoneWasmExpr fallback[2] = {
                discard(function, statement->expression),
                fail(function, BONE_INTERPRETER_REQUIRE_FALLBACK_RETURNED, statement->span,
                    "require fallback returned a value instead of terminating"),
            };
            return BinaryenIf(module,
                negated(function,
                    truthy(function, lower_expression(function, statement->condition))),
                BinaryenBlock(module, NULL, fallback, 2, BinaryenTypeUnreachable()), NULL);
        }
    }
    return bone_wasm_internal_error(function->emitter, "unknown statement kind");
}

static bool statement_yields_value(const BoneIrStatement *statement) {
    return statement->kind == BONE_IR_STATEMENT_EXPRESSION;
}

/* A block's value is that of its final expression statement, else unit. The
   names the block bound are released when it completes. */
static BoneWasmExpr lower_block(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice statements = expression->as.block.statements;
    BoneWasmExprList list = {0};
    BoneWasmExpr value = NULL;
    for (size_t index = 0; index < statements.count; ++index) {
        const BoneIrStatement *statement
            = &ir->statements[ir->statement_ids[statements.offset + index]];
        if (index + 1 == statements.count && statement_yields_value(statement)) {
            value = branch_value(function, (BoneIrExpressionId)(expression - ir->expressions),
                statement->expression, lower_expression(function, statement->expression));
        } else {
            push(function, &list, lower_statement(function, statement));
        }
    }
    BoneWasmExprList after = {0};
    release_scope(function, expression->as.block.cleanup, &after);
    push(function, &list, then(function, value != NULL ? value : constant(function, 0), &after));
    return sequence(function, &list, I64);
}

static BoneWasmExpr lower_expression(BoneWasmFunction *function, BoneIrExpressionId id) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (++function->expression_depth > function->max_expression_depth) {
        function->max_expression_depth = function->expression_depth;
    }
    BoneWasmExpr result;
    switch (expression->kind) {
        case BONE_IR_EXPR_INTEGER:
            result = constant(function, expression->as.integer);
            break;
        case BONE_IR_EXPR_BOOL:
            result = constant(function, expression->as.boolean ? 1 : 0);
            break;
        case BONE_IR_EXPR_UNIT:
            result = constant(function, 0);
            break;
        case BONE_IR_EXPR_STRING:
            /* Static, so never counted: no reference to take. */
            result = constant(function, (int64_t)bone_wasm_static_text(function->emitter,
                expression->as.string.bytes, expression->as.string.length));
            break;
        case BONE_IR_EXPR_PLACE:
            result = lower_place(function, expression);
            break;
        case BONE_IR_EXPR_COLLECTION:
            result = lower_collection(function, expression);
            break;
        case BONE_IR_EXPR_ITERATION:
            result = lower_iteration(function, expression);
            break;
        case BONE_IR_EXPR_UNARY: result = lower_unary(function, expression); break;
        case BONE_IR_EXPR_BINARY: result = lower_binary(function, expression); break;
        case BONE_IR_EXPR_CALL: result = lower_call(function, expression); break;
        case BONE_IR_EXPR_RECORD: result = lower_record(function, expression); break;
        case BONE_IR_EXPR_TUPLE: result = lower_tuple(function, expression); break;
        case BONE_IR_EXPR_VARIANT:
            result = tagged(function, 0, expression->as.variant.variant
                - ir->definitions[ir->variants[expression->as.variant.variant].owner]
                    .variants.offset, NULL, 0);
            break;
        case BONE_IR_EXPR_IF: result = lower_if(function, expression); break;
        case BONE_IR_EXPR_MATCH: result = lower_match(function, expression); break;
        case BONE_IR_EXPR_TRY: result = lower_try(function, expression); break;
        case BONE_IR_EXPR_BLOCK: result = lower_block(function, expression); break;
        case BONE_IR_EXPR_RESULT: result = get(function, function->contract_result); break;
        case BONE_IR_EXPR_SNAPSHOT_READ:
            result = get(function, function->snapshot_slots[expression->as.snapshot]);
            break;
        case BONE_IR_EXPR_REFINEMENT_SELF: result = get(function, function->refinement_self); break;
        case BONE_IR_EXPR_DEFINITION: result = lower_definition(function, expression); break;
        case BONE_IR_EXPR_LAMBDA: result = lower_lambda(function, expression); break;
        case BONE_IR_EXPR_BOUND_OPERATION:
            result = lower_bound_operation(function, expression);
            break;
        case BONE_IR_EXPR_COMPILE_TIME_HEAD:
        default:
            result = bone_wasm_internal_error(function->emitter,
                "a compile-time expression reached code generation");
            break;
    }
    /* Values a clause or predicate reads are its own: one more reference. */
    if ((expression->kind == BONE_IR_EXPR_RESULT || expression->kind == BONE_IR_EXPR_SNAPSHOT_READ
            || expression->kind == BONE_IR_EXPR_REFINEMENT_SELF)
        && counted(function, expression->type, expression->span)) {
        result = retain(function, result);
    }
    --function->expression_depth;
    return result;
}

/* Contracts and the function frame */

/* The index-th obligation a call to this function checks, in checking order. */
static const BoneIrObligation *contract_at(const BoneWasmFunction *function, size_t index) {
    const BoneIr *ir = function->emitter->ir;
    return &ir->obligations[ir->obligation_ids[
        ir->callables[function->instance->callable].contracts.offset + index]];
}

static size_t contract_count(const BoneWasmFunction *function) {
    return function->emitter->ir->callables[function->instance->callable].contracts.count;
}

static bool owns_ensures(const BoneWasmFunction *function) {
    for (size_t index = 0; index < contract_count(function); ++index) {
        if (contract_at(function, index)->kind == BONE_CONTRACT_ENSURES) return true;
    }
    return false;
}

/*
 * A trait method's clauses read the trait method's own parameters: checked
 * for an implementation method, they read the method's receiver and
 * parameters by position, wherever those are held at this point.
 */
static void alias_requirement_inputs(BoneWasmFunction *function) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrCallable *callable = function->callable;
    if (callable->requirement == BONE_IR_NONE) return;
    const BoneIrCallable *requirement = &ir->callables[callable->requirement];
    if (callable->receiver != BONE_IR_NONE && requirement->receiver != BONE_IR_NONE) {
        bone_wasm_slot_set(function, &function->local_slots[requirement->receiver],
            function->local_slots[callable->receiver]);
    }
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        bone_wasm_slot_set(function,
            &function->local_slots[ir->roots[requirement->parameters.offset + index]],
            function->local_slots[ir->roots[callable->parameters.offset + index]]);
    }
}

/* One ensures clause, with `result` naming what the callable returned. */
static BoneWasmExpr check_ensures(BoneWasmFunction *function,
    const BoneIrObligation *obligation, BinaryenIndex result) {
    function->contract_result = obligation->result_available ? result : BONE_WASM_NO_LOCAL;
    return check_predicate(function, obligation, BONE_INTERPRETER_ENSURE_VIOLATION,
        "ensures contract was not satisfied");
}

/*
 * requires, then the `fails` guards, then the old(...) snapshots the ensures
 * clauses read. The guards are tried in written order: the first whose
 * condition holds makes the error of its line the pending failure and leaves
 * through `guarded`, so no later condition and no snapshot is evaluated and
 * the body does not run. `guarded` is a branch out of a function body, or a
 * return from a dispatch unit, which has entered no call depth of its own.
 */
static void lower_preconditions(BoneWasmFunction *function, BoneWasmExprList *list,
    bool body) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    alias_requirement_inputs(function);
    for (size_t index = 0; index < contract_count(function); ++index) {
        const BoneIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != BONE_CONTRACT_REQUIRES) continue;
        push(function, list, check_predicate(function, obligation,
            BONE_INTERPRETER_REQUIRE_VIOLATION, "requires contract was not satisfied"));
    }
    for (size_t index = 0; index < contract_count(function); ++index) {
        const BoneIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != BONE_CONTRACT_FAILS || obligation->error == BONE_IR_NONE) continue;
        BoneWasmExpr condition = truthy(function,
            lower_expression(function, obligation->predicate));
        BoneWasmExprList raised = {0};
        raise_failure(function, &raised, obligation->error, obligation->span);
        if (body) function->guarded = true;
        push(function, &raised, body
            ? BinaryenBreak(module, BONE_WASM_GUARDED_LABEL, NULL, NULL)
            : BinaryenReturn(module, constant(function, 0)));
        push(function, list, BinaryenIf(module, condition,
            sequence(function, &raised, BinaryenTypeUnreachable()), NULL));
    }
    for (size_t clause = 0; clause < contract_count(function); ++clause) {
        const BoneIrObligation *obligation = contract_at(function, clause);
        if (obligation->kind != BONE_CONTRACT_ENSURES) continue;
        for (size_t entry = 0; entry < obligation->snapshots.count; ++entry) {
            size_t index = obligation->snapshots.offset + entry;
            BoneWasmExpr value = lower_expression(function, ir->snapshots[index].operand);
            bone_wasm_slot_set(function, &function->snapshot_slots[index],
                expression_counted(function, ir->snapshots[index].operand)
                    ? owned_local(function) : new_local(function));
            push(function, list, set(function, function->snapshot_slots[index], value));
        }
    }
}

/* ensures, on every normal return. */
static void lower_postconditions(BoneWasmFunction *function, BoneWasmExprList *list,
    BinaryenIndex result) {
    alias_requirement_inputs(function);
    for (size_t index = 0; index < contract_count(function); ++index) {
        const BoneIrObligation *obligation = contract_at(function, index);
        if (obligation->kind == BONE_CONTRACT_ENSURES) {
            push(function, list, check_ensures(function, obligation, result));
        }
    }
    function->contract_result = BONE_WASM_NO_LOCAL;
}

/*
 * The body of the callable failed: when the callable has a `fails` clause,
 * the pending error must match one of its error patterns, the lines without
 * `when`. The names a pattern binds are never read. A guard's own failure
 * does not come here.
 */
static void lower_failure_conditions(BoneWasmFunction *function, BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex matched = BONE_WASM_NO_LOCAL;
    BinaryenIndex subject = BONE_WASM_NO_LOCAL;
    bool described = false;
    for (size_t index = 0; index < contract_count(function); ++index) {
        const BoneIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != BONE_CONTRACT_FAILS) continue;
        described = true;
        if (obligation->error != BONE_IR_NONE) continue;
        if (matched == BONE_WASM_NO_LOCAL) {
            matched = new_local(function);
            subject = new_local(function);
            push(function, list, set(function, matched, constant(function, 0)));
            push(function, list, set(function, subject,
                BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_VALUE, I64)));
        }
        const BoneIrPattern *pattern = &ir->patterns[obligation->pattern];
        char miss[24];
        label(function, "line", miss, sizeof(miss));
        BoneWasmExprList tests = {0};
        BoneWasmExprList bindings = {0};
        push(function, &tests, BinaryenBreak(module, miss,
            BinaryenBinary(module, BinaryenNeInt64(), pending(function),
                constant(function, bone_wasm_error_tag(function->emitter,
                    concrete(function, pattern->type, pattern->span)))), NULL));
        lower_pattern(function, obligation->pattern, subject, miss, &tests, &bindings);
        bone_wasm_list_free(&bindings);
        push(function, &tests, set(function, matched, constant(function, 1)));
        BoneWasmExpr line = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        bone_wasm_list_free(&tests);
        push(function, list, line);
    }
    if (!described) return;
    /* With only guards in the clause the body may not fail at all. */
    push(function, list, BinaryenIf(module,
        matched == BONE_WASM_NO_LOCAL ? bone_wasm_i32(function->emitter, 1)
            : negated(function, truthy(function, get(function, matched))),
        bone_wasm_fail_at(function->emitter, BONE_INTERPRETER_FAILS_VIOLATION,
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32()),
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32()),
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows"),
        NULL));
}

/*
 * The values a callable receives, numbered as its Wasm parameters are: the
 * receiver first when it has one, then its declared parameters.
 */
static size_t input_count(const BoneWasmFunction *function) {
    return function->first_parameter + function->callable->parameters.count;
}

static BoneIrLocalId input_local(const BoneWasmFunction *function, size_t index) {
    if (index < function->first_parameter) return function->callable->receiver;
    return function->emitter->ir->roots[function->callable->parameters.offset
        + index - function->first_parameter];
}

/* Whether the input is `inout`: passed as a cell address, written back on return. */
static bool input_exclusive(const BoneWasmFunction *function, size_t index) {
    if (index < function->first_parameter) {
        return function->callable->receiver != BONE_IR_NONE
            && function->callable->receiver_access == BONE_ACCESS_EXCLUSIVE;
    }
    return function->emitter->ir->locals[input_local(function, index)].access
        == BONE_ACCESS_EXCLUSIVE;
}

static BinaryenIndex parameter_index(const BoneWasmFunction *function, size_t index) {
    return function->first_parameter + (BinaryenIndex)index;
}

/*
 * Binds what a callable's contracts and body read besides its plain
 * parameters: the capability a derived capability's operation wraps,
 * borrowed from the receiver, and, with `inouts`, a local holding each
 * `inout` parameter (which arrives as a cell address), taking over the
 * reference the cell holds.
 */
static void bind_frame(BoneWasmFunction *function, BoneWasmExprList *list, bool inouts) {
    const BoneIrCallable *callable = function->callable;
    if (callable->capability_source != BONE_IR_NONE) {
        push(function, list, set(function, local_slot(function, callable->capability_source),
            load(function, get(function, 0), CAPABILITY_PAYLOAD)));
    }
    /* A lambda's captured values, borrowed from its environment. */
    for (size_t index = 0; index < callable->captures.count; ++index) {
        BoneIrLocalId local = function->emitter->ir->roots[callable->captures.offset + index];
        push(function, list, set(function, local_slot(function, local),
            load(function, get(function, 0), index)));
    }
    for (size_t index = 0; inouts && index < input_count(function); ++index) {
        if (!input_exclusive(function, index)) continue;
        BoneIrLocalId local = input_local(function, index);
        bool held = counted(function, function->emitter->ir->locals[local].type,
            function->callable->span);
        bone_wasm_slot_set(function, &function->local_slots[local],
            held ? owned_local(function) : new_local(function));
        push(function, list, set(function, function->local_slots[local],
            load(function, get(function, (BinaryenIndex)index), 0)));
        if (held) {
            push(function, list, store(function, get(function, (BinaryenIndex)index), 0,
                constant(function, 0)));
        }
    }
}

/*
 * requires -> fails guards -> old(...) snapshots -> body -> ensures ->
 * inout write-back -> result, as invoke() orders them. `return` leaves the
 * body by branching to its block, so every normal exit runs the
 * postconditions.
 *
 * A failure leaves by branching past all of that instead: what the body
 * failed with is checked against the error patterns of the `fails` clause,
 * nothing is written back, and the function returns a value its caller
 * ignores, with the failure still pending. A guard that held on entry leaves
 * the same way, past that check as well.
 *
 * The interpreter checks contracts against a copy of the arguments taken on
 * entry, refreshed for `inout` parameters after the body. So an ensures clause
 * sees an owned or borrowed parameter as it was passed, and an `inout`
 * parameter as the body left it.
 */
static BoneWasmExpr leave_depth(BoneWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    return BinaryenGlobalSet(module, BONE_WASM_GLOBAL_DEPTH,
        BinaryenBinary(module, BinaryenSubInt64(),
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_DEPTH, I64), constant(function, 1)));
}

/*
 * A recursive function (one on a cycle of calls) keeps, as invoke() does,
 * the measure of the body that called it, and runs its contracts with no
 * measure: its own `decreases`, evaluated after requires and the guards,
 * must be non-negative where the caller's was, and smaller, when the caller
 * is a measured body on the same cycle. Its body then runs with its own
 * measure, and every exit restores the caller's. A callable on no cycle
 * leaves the globals alone: nothing it calls is on the cycle of the body
 * that called it, since then it would be on that cycle too.
 *
 * On a cycle that a lambda is on, the function is also the cycle's most
 * recent activation: it keeps the cycle's globals in `latest`,
 * `latest_measure` and `latest_lambda`, marks itself as a function, clears
 * the measure while its contracts run, sets it to its own around its body,
 * and restores all three on every exit. On a cycle with a lambda on a cycle
 * of lambdas alone it also keeps `base` in `latest_base` and sets it to the
 * call depth.
 */
typedef struct {
    BinaryenIndex cycle;
    BinaryenIndex measure;
    BinaryenIndex latest;
    BinaryenIndex latest_measure;
    BinaryenIndex latest_lambda;
    BinaryenIndex latest_base;
} CallerMeasure;

/* Sets a tracked cycle's globals: measured or not, and the measure. */
static BoneWasmExpr set_cycle_measure(BoneWasmFunction *function, size_t cycle,
    BoneWasmExpr measured, BoneWasmExpr measure) {
    BinaryenModuleRef module = module_of(function);
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    BoneWasmExpr children[2] = {
        BinaryenGlobalSet(module, bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_MEASURED),
            measured),
        measure == NULL ? BinaryenNop(module)
            : BinaryenGlobalSet(module,
                bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_MEASURE), measure),
    };
    return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
}

static BoneWasmExpr get_cycle_measure(BoneWasmFunction *function, size_t cycle,
    bool measured) {
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    return BinaryenGlobalGet(module_of(function), bone_wasm_cycle_global(name, cycle,
        measured ? BONE_WASM_CYCLE_MEASURED : BONE_WASM_CYCLE_MEASURE), I64);
}

static BoneWasmExpr get_cycle_lambda(BoneWasmFunction *function, size_t cycle) {
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    return BinaryenGlobalGet(module_of(function),
        bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_LAMBDA), I64);
}

static BoneWasmExpr set_cycle_lambda(BoneWasmFunction *function, size_t cycle,
    BoneWasmExpr lambda) {
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    return BinaryenGlobalSet(module_of(function),
        bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_LAMBDA), lambda);
}

static BoneWasmExpr get_cycle_base(BoneWasmFunction *function, size_t cycle) {
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    return BinaryenGlobalGet(module_of(function),
        bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_BASE), I64);
}

static BoneWasmExpr set_cycle_base(BoneWasmFunction *function, size_t cycle,
    BoneWasmExpr base) {
    char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    return BinaryenGlobalSet(module_of(function),
        bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_BASE), base);
}

static BoneWasmExpr set_measure(BoneWasmFunction *function, BoneWasmExpr cycle,
    BoneWasmExpr measure) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmExpr children[2] = {
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_MEASURE_CYCLE, cycle),
        measure == NULL ? BinaryenNop(module)
            : BinaryenGlobalSet(module, BONE_WASM_GLOBAL_MEASURE, measure),
    };
    return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
}

/* `cycle` is the function's own, 0 for a lambda. */
static CallerMeasure enter_measure(BoneWasmFunction *function, BoneWasmExprList *list,
    size_t cycle) {
    BinaryenModuleRef module = module_of(function);
    CallerMeasure caller = {.cycle = new_local(function), .measure = new_local(function),
        .latest = BONE_WASM_NO_LOCAL, .latest_measure = BONE_WASM_NO_LOCAL,
        .latest_lambda = BONE_WASM_NO_LOCAL, .latest_base = BONE_WASM_NO_LOCAL};
    push(function, list, set(function, caller.cycle,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_MEASURE_CYCLE, I64)));
    push(function, list, set(function, caller.measure,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_MEASURE, I64)));
    push(function, list, set_measure(function, constant(function, 0), NULL));
    if (bone_wasm_cycle_tracked(function->emitter->ir, cycle)) {
        caller.latest = new_local(function);
        caller.latest_measure = new_local(function);
        push(function, list, set(function, caller.latest,
            get_cycle_measure(function, cycle, true)));
        push(function, list, set(function, caller.latest_measure,
            get_cycle_measure(function, cycle, false)));
        caller.latest_lambda = new_local(function);
        push(function, list, set(function, caller.latest_lambda, get_cycle_lambda(function, cycle)));
        push(function, list, set_cycle_measure(function, cycle, constant(function, 0), NULL));
        push(function, list, set_cycle_lambda(function, cycle, constant(function, 0)));
    }
    if (bone_wasm_cycle_reenters(function->emitter->ir, cycle)) {
        caller.latest_base = new_local(function);
        push(function, list, set(function, caller.latest_base, get_cycle_base(function, cycle)));
        push(function, list, set_cycle_base(function, cycle,
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_DEPTH, I64)));
    }
    return caller;
}

static BoneWasmExpr restore_measure(BoneWasmFunction *function, CallerMeasure caller) {
    BoneWasmExpr restored = set_measure(function, get(function, caller.cycle),
        get(function, caller.measure));
    if (caller.latest == BONE_WASM_NO_LOCAL) return restored;
    size_t cycle = function->callable->cycle;
    BoneWasmExpr children[4] = {
        restored,
        set_cycle_measure(function, cycle, get(function, caller.latest),
            get(function, caller.latest_measure)),
        set_cycle_lambda(function, cycle, get(function, caller.latest_lambda)),
        caller.latest_base == BONE_WASM_NO_LOCAL ? BinaryenNop(module_of(function))
            : set_cycle_base(function, cycle, get(function, caller.latest_base)),
    };
    return BinaryenBlock(module_of(function), NULL, children, 4, BinaryenTypeNone());
}

/* Checks the callable's measure; true when the body runs with it. */
static bool check_recursion_measure(BoneWasmFunction *function, CallerMeasure caller,
    BoneWasmExprList *list) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    const BoneIrObligation *obligation = bone_ir_callable_measure(ir, function->instance->callable);
    if (obligation == NULL) return false;
    int64_t cycle = (int64_t)function->callable->cycle;
    BoneSpan span = ir->expressions[obligation->predicate].span;
    BinaryenIndex measure = new_local(function);
    push(function, list, set(function, measure, lower_expression(function, obligation->predicate)));
    BoneWasmExpr same = BinaryenBinary(module, BinaryenEqInt64(), get(function, caller.cycle),
        constant(function, cycle));
    push(function, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(), same,
            BinaryenBinary(module, BinaryenLtSInt64(), get(function, caller.measure),
                constant(function, 0))),
        fail(function, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION, span,
            "decreases measure was negative"),
        NULL));
    same = BinaryenBinary(module, BinaryenEqInt64(), get(function, caller.cycle),
        constant(function, cycle));
    push(function, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(), same,
            BinaryenBinary(module, BinaryenGeSInt64(), get(function, measure),
                get(function, caller.measure))),
        fail(function, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION, span,
            "decreases measure did not get smaller"),
        NULL));
    push(function, list, set_measure(function, constant(function, cycle),
        get(function, measure)));
    if (caller.latest != BONE_WASM_NO_LOCAL) {
        push(function, list, set_cycle_measure(function, (size_t)cycle, constant(function, 1),
            get(function, measure)));
    }
    return true;
}

BoneWasmExpr bone_wasm_lower_function(BoneWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const BoneIrCallable *callable = function->callable;
    BoneWasmExprList list = {0};
    bool ensures = owns_ensures(function);
    size_t inputs = input_count(function);
    BinaryenIndex *entry_values = inputs == 0 ? NULL : malloc(inputs * sizeof(*entry_values));
    if (inputs != 0 && entry_values == NULL) {
        return bone_wasm_internal_error(function->emitter, "out of memory");
    }

    /* A lambda's measure is handled where it is called through its value. */
    bool recursive = callable->cycle != 0 && callable->kind != BONE_IR_CALLABLE_LAMBDA;
    CallerMeasure caller = {0};
    if (recursive) caller = enter_measure(function, &list, callable->cycle);
    bind_frame(function, &list, true);
    /* A parameter the caller passed a reference of its own is released on
       exit, unless the body moved it on. */
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        if (!parameter_owned(function, index)) continue;
        push_index(function, &function->owned, &function->owned_count,
            &function->owned_capacity, parameter_index(function, index));
    }
    for (size_t index = 0; index < inputs; ++index) {
        entry_values[index] = BONE_WASM_NO_LOCAL;
        if (!ensures || input_exclusive(function, index)
            || input_local(function, index) == BONE_IR_NONE) continue;
        entry_values[index] = new_local(function);
        push(function, &list, set(function, entry_values[index],
            get(function, (BinaryenIndex)index)));
    }
    lower_preconditions(function, &list, true);
    bool measured = recursive && check_recursion_measure(function, caller, &list);

    BinaryenIndex result = new_local(function);
    /* An intrinsic's body is the compiler's; everything around it is not. */
    BoneWasmExpr body = callable->body == BONE_IR_NONE
        ? bone_wasm_lower_intrinsic(function)
        : lower_expression(function, callable->body);
    push(function, &list, set(function, result,
        BinaryenBlock(module, BONE_WASM_RETURN_LABEL, &body, 1, I64)));
    if (measured) push(function, &list, set_measure(function, constant(function, 0), NULL));
    if (measured && caller.latest != BONE_WASM_NO_LOCAL) {
        push(function, &list, set_cycle_measure(function, callable->cycle,
            constant(function, 0), NULL));
    }

    for (size_t index = 0; index < inputs; ++index) {
        if (entry_values[index] == BONE_WASM_NO_LOCAL) continue;
        bone_wasm_slot_set(function, &function->local_slots[input_local(function, index)],
            entry_values[index]);
    }
    lower_postconditions(function, &list, result);

    /* Each inout local's reference goes back to its cell. */
    for (size_t index = 0; index < inputs; ++index) {
        if (!input_exclusive(function, index)) continue;
        BinaryenIndex local = function->local_slots[input_local(function, index)];
        push(function, &list, store(function, get(function, (BinaryenIndex)index), 0,
            get(function, local)));
        push(function, &list, set(function, local, constant(function, 0)));
    }
    free(entry_values);
    BoneWasmExprList failed = {0};
    if (function->fails) lower_failure_conditions(function, &failed);
    /* Every exit releases what the activation holds, its inout cells too. */
    if (function->cells != BONE_WASM_NO_LOCAL) {
        push_index(function, &function->owned, &function->owned_count,
            &function->owned_capacity, function->cells);
    }
    release_owned(function, &list);
    /* Leave the call depth this function's caller entered. */
    push(function, &list, leave_depth(function));
    if (recursive) push(function, &list, restore_measure(function, caller));
    if (function->fails || function->guarded) {
        push(function, &list, BinaryenReturn(module, get(function, result)));
        if (function->fails) {
            BoneWasmExpr returned = BinaryenBlock(module, BONE_WASM_FAILED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            bone_wasm_list_free(&list);
            push(function, &list, returned);
            for (size_t index = 0; index < failed.count; ++index) {
                push(function, &list, failed.items[index]);
            }
        }
        if (function->guarded) {
            BoneWasmExpr checked = BinaryenBlock(module, BONE_WASM_GUARDED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            bone_wasm_list_free(&list);
            push(function, &list, checked);
        }
        release_owned(function, &list);
        push(function, &list, leave_depth(function));
        if (recursive) push(function, &list, restore_measure(function, caller));
        push(function, &list, constant(function, 0));
    } else {
        push(function, &list, get(function, result));
    }
    bone_wasm_list_free(&failed);

    BoneWasmExpr frame = sequence(function, &list, I64);
    if (function->cells == BONE_WASM_NO_LOCAL) return frame;
    /* The inout cells, allocated once however often they are used. */
    BoneWasmExprList start = {0};
    push(function, &start, set(function, function->cells, bone_wasm_alloc(function->emitter,
        constant(function, (int64_t)(8 * function->cell_count)),
        bone_wasm_slots_shape(function->emitter, function->cell_counted,
            function->cell_count))));
    for (size_t cell = 0; cell < function->cell_count; ++cell) {
        push(function, &start, store(function, get(function, function->cells), cell,
            constant(function, 0)));
    }
    push(function, &start, frame);
    return sequence(function, &start, I64);
}

/* Dispatch units */

static BoneWasmExpr span_parameter(BoneWasmFunction *function, BinaryenIndex which) {
    return BinaryenLocalGet(module_of(function), function->span_parameter + which,
        BinaryenTypeInt32());
}

/* The unit's own value parameters, forwarded unchanged after `first`. */
static BoneWasmExpr *forward_parameters(BoneWasmFunction *function, BoneWasmExpr first,
    size_t trailing, size_t *count) {
    size_t parameters = function->callable->parameters.count;
    BoneWasmExpr *values = malloc((parameters + trailing + 2) * sizeof(*values));
    if (values == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    size_t used = 0;
    if (first != NULL) values[used++] = first;
    for (size_t index = 0; index < parameters; ++index) {
        values[used++] = get(function, parameter_index(function, index));
    }
    for (size_t index = 0; index < trailing; ++index) {
        values[used++] = span_parameter(function, (BinaryenIndex)index);
    }
    *count = used;
    return values;
}

/* The capability a host operation mints, a result that derives from Self,
   or BONE_IR_NONE when it returns data. */
static BoneIrDefinitionId minted_capability(const BoneIr *ir, const BoneIrCallable *callable) {
    if (callable->body != BONE_IR_NONE
        || callable->result_authority_kind != BONE_IR_AUTHORITY_SELF
        || callable->result >= ir->type_count
        || ir->types[callable->result].kind != BONE_IR_TYPE_NOMINAL) return BONE_IR_NONE;
    BoneIrDefinitionId definition = ir->types[callable->result].definition;
    return definition < ir->definition_count
        && ir->definitions[definition].kind == BONE_IR_DEFINITION_CAPABILITY
        ? definition : BONE_IR_NONE;
}

/* Whether the operation's row has a `fails<E>`. */
static bool host_operation_fails(const BoneIr *ir, const BoneIrCallable *callable) {
    for (size_t index = 0; index < callable->effects.count; ++index) {
        if (ir->effects[callable->effects.offset + index].error_type != BONE_IR_NONE) return true;
    }
    return false;
}

/*
 * The import of an operation that can fail returns `[tag][value]`: tag 0
 * with the result, which replaces the outcome in `result`, or k with an error
 * of the k-th error type of its row. An error becomes the pending failure at
 * the call's span, as a `fail` there would make it, and is checked against
 * the operation's `fails` block.
 */
static void lower_host_outcome(BoneWasmFunction *function, BoneWasmExprList *list,
    BinaryenIndex result) {
    BinaryenModuleRef module = module_of(function);
    const BoneIr *ir = function->emitter->ir;
    const BoneIrCallable *callable = function->callable;
    BinaryenIndex tag = new_local(function);
    push(function, list, set(function, tag, load(function, get(function, result), 0)));
    BoneWasmExprList failed = {0};
    push(function, &failed, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_VALUE,
        load(function, get(function, result), 1)));
    push(function, &failed, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_START,
        span_parameter(function, 0)));
    push(function, &failed, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING_END,
        span_parameter(function, 1)));
    /* The error's type, by its tag; a tag of no type is the host's mistake. */
    BoneWasmExpr chosen = bone_wasm_fail_at(function->emitter, BONE_INTERPRETER_TYPE_INVARIANT,
        span_parameter(function, 0), span_parameter(function, 1),
        "host operation error is not of a type the operation fails with");
    for (size_t index = callable->effects.count; index-- > 0;) {
        const BoneIrEffect *effect = &ir->effects[callable->effects.offset + index];
        if (effect->error_type == BONE_IR_NONE) continue;
        size_t position = 0;
        for (size_t before = 0; before <= index; ++before) {
            if (ir->effects[callable->effects.offset + before].error_type != BONE_IR_NONE) {
                ++position;
            }
        }
        chosen = BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), get(function, tag),
                constant(function, (int64_t)position)),
            set_pending(function, constant(function, bone_wasm_error_tag(function->emitter,
                concrete(function, effect->error_type, callable->span)))),
            chosen);
    }
    push(function, &failed, chosen);
    lower_failure_conditions(function, &failed);
    push(function, &failed, BinaryenReturn(module, constant(function, 0)));
    push(function, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenNeInt64(), get(function, tag), constant(function, 0)),
        sequence(function, &failed, BinaryenTypeUnreachable()), NULL));
    push(function, list, set(function, result, load(function, get(function, result), 1)));
}

/* The operation has no body: the host provides it. */
static BoneWasmExpr lower_host_operation(BoneWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const BoneIrCallable *callable = function->callable;
    BoneWasmExprList list = {0};
    for (size_t index = function->first_parameter; index < input_count(function); ++index) {
        if (!input_exclusive(function, index)) continue;
        push(function, &list, bone_wasm_fail_at(function->emitter,
            BONE_INTERPRETER_UNBOUND_OPERATION, span_parameter(function, 0),
            span_parameter(function, 1),
            "bodyless capability operations do not support inout writeback"));
        return sequence(function, &list, BinaryenTypeUnreachable());
    }
    lower_preconditions(function, &list, false);
    /* A failing host call has no code of its own to say where it was made. */
    push(function, &list, BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_START,
        span_parameter(function, 0)));
    push(function, &list, BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_END,
        span_parameter(function, 1)));
    size_t count;
    BoneWasmExpr *values = forward_parameters(function,
        load(function, get(function, 0), CAPABILITY_PAYLOAD), 0, &count);
    if (values == NULL) return sequence(function, &list, BinaryenTypeUnreachable());
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, BinaryenCall(module,
        bone_wasm_import(function->emitter, function->instance->callable, callable->span),
        values, (BinaryenIndex)count, I64)));
    free(values);
    if (host_operation_fails(function->emitter->ir, callable)) {
        lower_host_outcome(function, &list, result);
    }
    BoneIrDefinitionId minted = minted_capability(function->emitter->ir, callable);
    if (minted != BONE_IR_NONE) {
        /* The host returned the handle it chose; the module boxes it. */
        BoneWasmExpr slots[2] = {constant(function, (int64_t)minted), get(function, result)};
        /* The handle is a number, not an object: shape 0 has no children. */
        push(function, &list, set(function, result, allocate(function, 0, slots, 2)));
    }
    lower_postconditions(function, &list, result);
    release_owned(function, &list);
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/* Whether the entry point takes a capability of this definition. */
static bool entry_takes(const BoneIr *ir, BoneIrDefinitionId capability) {
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (!ir->definitions[index].is_entrypoint
            || ir->definitions[index].callable >= ir->callable_count) continue;
        BoneIrSlice parameters = ir->callables[ir->definitions[index].callable].parameters;
        for (size_t parameter = 0; parameter < parameters.count; ++parameter) {
            BoneIrTypeId type = ir->locals[ir->roots[parameters.offset + parameter]].type;
            if (type < ir->type_count && ir->types[type].kind == BONE_IR_TYPE_NOMINAL
                && ir->types[type].definition == capability) return true;
        }
    }
    return false;
}

/*
 * Whether the host supplies capabilities of this definition: the entry point
 * takes one, or an operation of a capability the host supplies mints one.
 * Capabilities come into a program only there.
 */
static bool host_supplies(const BoneIr *ir, BoneIrDefinitionId capability) {
    bool *supplied = calloc(ir->definition_count + 1, sizeof(*supplied));
    if (supplied == NULL) return entry_takes(ir, capability);
    for (BoneIrDefinitionId index = 0; index < ir->definition_count; ++index) {
        supplied[index] = ir->definitions[index].kind == BONE_IR_DEFINITION_CAPABILITY
            && entry_takes(ir, index);
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (BoneIrCallableId index = 0; index < ir->callable_count; ++index) {
            const BoneIrCallable *callable = &ir->callables[index];
            BoneIrDefinitionId minted = minted_capability(ir, callable);
            if (callable->kind != BONE_IR_CALLABLE_CAPABILITY || minted == BONE_IR_NONE
                || callable->owner >= ir->definition_count || !supplied[callable->owner]
                || supplied[minted]) continue;
            supplied[minted] = true;
            grew = true;
        }
    }
    bool result = capability < ir->definition_count && supplied[capability];
    free(supplied);
    return result;
}

/*
 * Dispatch of a capability operation, as invoke_operation() does it. An
 * interface's operation runs the operation of the capability the receiver
 * is, or calls the host import when the host supplied the receiver; any
 * other operation's body runs as an ordinary call.
 */
BoneWasmExpr bone_wasm_lower_operation(BoneWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const BoneIr *ir = function->emitter->ir;
    const BoneIrCallable *callable = function->callable;
    BoneWasmExprList list = {0};
    if (callable->body == BONE_IR_NONE) {
        for (BoneIrCallableId index = 0; index < ir->callable_count; ++index) {
            if (ir->callables[index].kind != BONE_IR_CALLABLE_CAPABILITY
                || ir->callables[index].requirement != function->instance->callable) continue;
            size_t count;
            BoneWasmExpr *values = forward_parameters(function, get(function, 0), 2, &count);
            if (values == NULL) return BinaryenUnreachable(module);
            push(function, &list, BinaryenIf(module,
                BinaryenBinary(module, BinaryenEqInt64(),
                    load(function, get(function, 0), CAPABILITY_DEFINITION),
                    constant(function, (int64_t)ir->callables[index].owner)),
                BinaryenReturn(module, BinaryenCall(module,
                    bone_wasm_unit(function->emitter, BONE_WASM_UNIT_OPERATION, index),
                    values, (BinaryenIndex)count, I64)), NULL));
            free(values);
        }
    }
    /* An operation with a body binds its own frame. */
    bind_frame(function, &list, false);
    if (callable->body == BONE_IR_NONE) {
        push(function, &list, host_supplies(ir, callable->owner)
            ? lower_host_operation(function) : BinaryenUnreachable(module));
    } else {
        size_t count;
        BoneWasmExpr *values = forward_parameters(function, get(function, 0), 0, &count);
        push(function, &list, enter(function, span_parameter(function, 0),
            span_parameter(function, 1)));
            push(function, &list, values == NULL ? BinaryenUnreachable(module)
            : BinaryenCall(module, bone_wasm_unit(function->emitter, BONE_WASM_UNIT_BODY,
                function->instance->callable), values, (BinaryenIndex)count, I64));
        free(values);
    }
    return sequence(function, &list, I64);
}

/*
 * A function reached through a value: the depth check the direct caller
 * would have made, with the span it passed, then the body.
 */
BoneWasmExpr bone_wasm_lower_function_value(BoneWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const BoneIr *ir = function->emitter->ir;
    const BoneWasmInstance *instance = function->instance;
    /* A lambda's body takes its environment first. */
    bool lambda = function->callable->kind == BONE_IR_CALLABLE_LAMBDA;
    size_t first = lambda ? 1 : 0;
    size_t count;
    BoneWasmExpr *values = forward_parameters(function, lambda ? get(function, 0) : NULL, 0,
        &count);
    if (values == NULL) return BinaryenUnreachable(module);
    /* The caller lends what the body may own. */
    for (size_t index = 0; index < function->callable->parameters.count; ++index) {
        if (bone_wasm_parameter_owned(function->emitter, instance->callable, index)
            && counted(function, ir->locals[ir->roots[
                function->callable->parameters.offset + index]].type, function->callable->span)) {
            values[first + index] = retain(function, values[first + index]);
        }
    }
    BoneWasmExpr call = BinaryenCall(module, bone_wasm_generic_unit(function->emitter,
        instance->callable, instance->type_arguments, instance->type_argument_count,
        instance->evidence, instance->evidence_count), values, (BinaryenIndex)count, I64);
    free(values);
    BoneWasmExprList list = {0};
    push(function, &list, enter(function, span_parameter(function, 0),
        span_parameter(function, 1)));
    size_t cycle = lambda ? function->callable->cycle : 0;
    if (cycle == 0) {
        push(function, &list, call);
        return sequence(function, &list, I64);
    }
    /* A lambda on a cycle, as invoke() does: it is the cycle's most recent
       activation, which may follow a lambda of the cycle only when the graph
       has a path from that lambda to it through lambdas alone (the list is
       fixed when the module is built), and which, when it lies on a cycle
       of lambdas alone, may not be entered again before a function of its
       cycle is. Its calls into the cycle are compared with the measure of
       the activation it was entered on, when that one is running its body
       with one or passing one on. On exit the caller's measure, the cycle's
       lambda and the lambda's mark are restored. A lambda on no cycle
       leaves the measure alone, as a function on none does. */
    CallerMeasure caller = enter_measure(function, &list, 0);
    BinaryenIndex below = new_local(function);
    push(function, &list, set(function, below, get_cycle_lambda(function, cycle)));
    BoneWasmExpr allowed = BinaryenBinary(module, BinaryenEqInt64(), get(function, below),
        constant(function, 0));
    BoneIrCallableId self = instance->callable;
    const BoneIrCallable *own = &ir->callables[self];
    for (size_t index = 0; index < own->lambda_predecessors.count; ++index) {
        BoneIrCallableId other = ir->lambda_predecessors[own->lambda_predecessors.offset + index];
        allowed = BinaryenBinary(module, BinaryenOrInt32(), allowed,
            BinaryenBinary(module, BinaryenEqInt64(), get(function, below),
                constant(function, (int64_t)other + 1)));
    }
    char mark_name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
    const char *mark = own->lambda_reenters ? bone_wasm_lambda_mark(mark_name, self) : NULL;
    BinaryenIndex enclosing_mark = BONE_WASM_NO_LOCAL;
    if (mark != NULL) {
        /* Not running since the cycle's most recent function activation. */
        allowed = BinaryenBinary(module, BinaryenAndInt32(), allowed,
            BinaryenBinary(module, BinaryenNeInt64(), BinaryenGlobalGet(module, mark, I64),
                BinaryenBinary(module, BinaryenAddInt64(), get_cycle_base(function, cycle),
                    constant(function, 1))));
    }
    push(function, &list, BinaryenIf(module, BinaryenUnary(module, BinaryenEqZInt32(), allowed),
        fail(function, BONE_INTERPRETER_LOOP_MEASURE_VIOLATION, own->span,
            "decreases measure did not get smaller"),
        NULL));
    if (mark != NULL) {
        enclosing_mark = new_local(function);
        push(function, &list, set(function, enclosing_mark, BinaryenGlobalGet(module, mark, I64)));
        push(function, &list, BinaryenGlobalSet(module, mark,
            BinaryenBinary(module, BinaryenAddInt64(), get_cycle_base(function, cycle),
                constant(function, 1))));
    }
    push(function, &list, set_cycle_lambda(function, cycle, constant(function, (int64_t)self + 1)));
    push(function, &list, BinaryenIf(module, BinaryenUnary(module, BinaryenWrapInt64(),
            get_cycle_measure(function, cycle, true)),
        set_measure(function, constant(function, (int64_t)cycle),
            get_cycle_measure(function, cycle, false)), NULL));
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, call));
    push(function, &list, restore_measure(function, caller));
    push(function, &list, set_cycle_lambda(function, cycle, get(function, below)));
    if (mark != NULL) {
        push(function, &list, BinaryenGlobalSet(module, mark, get(function, enclosing_mark)));
    }
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/*
 * Whether a value of a refined type that is not generic satisfies the type's
 * predicate: 1 or 0. A predicate that fails is that failure.
 */
BoneWasmExpr bone_wasm_lower_refinement(BoneWasmFunction *function,
    BoneIrDefinitionId definition) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrDefinition *refined = &ir->definitions[definition];
    ++function->refinement_depth;
    function->env = bone_wasm_nominal_env(function->emitter,
        concrete(function, refined->declared_type, refined->span));
    function->refinement_self = 0;
    BinaryenModuleRef module = module_of(function);
    BoneWasmExprList checks = {0};
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (!refinement_owned(obligation, definition)) continue;
        push(function, &checks, BinaryenDrop(module, BinaryenBreak(module, "refuted",
            negated(function, truthy(function, lower_expression(function,
                obligation->predicate))), constant(function, 0))));
    }
    push(function, &checks, constant(function, 1));
    BoneWasmExprList list = {0};
    BinaryenIndex holds = new_local(function);
    BoneWasmExpr checked = BinaryenBlock(module, "refuted", checks.items,
        (BinaryenIndex)checks.count, I64);
    bone_wasm_list_free(&checks);
    push(function, &list, set(function, holds, checked));
    release_owned(function, &list);
    push(function, &list, get(function, holds));
    return sequence(function, &list, I64);
}
