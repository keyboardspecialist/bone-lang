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

static BinaryenIndex local_slot(BoneWasmFunction *function, BoneIrLocalId local) {
    if (function->local_slots[local] == BONE_WASM_NO_LOCAL) {
        bone_wasm_slot_set(function, &function->local_slots[local], new_local(function));
    }
    return function->local_slots[local];
}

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

/* Heap values */

/* `[slot 0][slot 1]...`: a fresh object holding the given values, in order. */
static BoneWasmExpr allocate(BoneWasmFunction *function, BoneWasmExpr *slots, size_t count) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmExprList list = {0};
    BinaryenIndex object = new_local(function);
    BoneWasmExpr size = constant(function, (int64_t)(8 * count));
    push(function, &list, set(function, object, BinaryenCall(module,
        bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_ALLOC), &size, 1, I64)));
    for (size_t index = 0; index < count; ++index) {
        push(function, &list, store(function, get(function, object), index, slots[index]));
    }
    push(function, &list, get(function, object));
    return sequence(function, &list, I64);
}

/* `[tag][payload...]`; a payload-free value is one shared static object. */
static BoneWasmExpr tagged(BoneWasmFunction *function, size_t tag, BoneWasmExpr *payload,
    size_t count) {
    if (count == 0) {
        return constant(function, (int64_t)bone_wasm_static_tag(function->emitter, tag));
    }
    BoneWasmExpr *slots = malloc((count + 1) * sizeof(*slots));
    if (slots == NULL) return bone_wasm_internal_error(function->emitter, "out of memory");
    slots[0] = constant(function, (int64_t)tag);
    memcpy(slots + 1, payload, count * sizeof(*slots));
    BoneWasmExpr object = allocate(function, slots, count + 1);
    free(slots);
    return object;
}

/* Lowers the operands of a slice in order; the caller frees the array. */
static BoneWasmExpr *lower_operands(BoneWasmFunction *function, BoneIrSlice operands) {
    const BoneIr *ir = function->emitter->ir;
    BoneWasmExpr *values = malloc((operands.count + 1) * sizeof(*values));
    if (values == NULL) {
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        values[index] = lower_expression(function, ir->operands[operands.offset + index].value);
    }
    return values;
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

static bool holds(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span,
    BoneWasmHeld held) {
    BoneWasmTypeId id = concrete(function, type, span);
    return bone_wasm_type_holds(function->emitter, id, held);
}

static bool holds_collection(BoneWasmFunction *function, BoneIrTypeId type, BoneSpan span) {
    return holds(function, type, span, BONE_WASM_HELD_COLLECTION);
}

static BoneWasmExpr data_call(BoneWasmFunction *function, BoneWasmRuntime routine,
    BoneWasmExpr *operands, size_t count) {
    return bone_wasm_data_call(function->emitter, routine, operands, count);
}

/*
 * In-place update. Lists and maps are the only heap objects ever written in
 * place, and only through the one `var` or `inout` local that owns them: the
 * local has a token, a number no other local has, and writes an object in
 * place only when the object's owner field is that token, and otherwise a
 * copy it then owns. Whenever a value that can hold a list or map is read
 * out of the local to be kept somewhere else, the local takes a new token,
 * which freezes everything it owned: both holders see the objects they had,
 * and the next write through the local copies. See docs/wasm-backend.md.
 */

/* The Wasm local holding the token of a Bone local that can write a list or
   map in place, or BONE_WASM_NO_LOCAL for every other local. */
static BinaryenIndex token_slot(BoneWasmFunction *function, BoneIrLocalId local) {
    const BoneIrLocal *entry = &function->emitter->ir->locals[local];
    if (function->token_slots[local] != BONE_WASM_NO_LOCAL) {
        return function->token_slots[local];
    }
    bool writable = (entry->kind == BONE_IR_LOCAL_BINDING && entry->mutable)
        || (entry->kind == BONE_IR_LOCAL_PARAMETER && entry->access == BONE_ACCESS_EXCLUSIVE);
    if (!writable || !holds_collection(function, entry->type, (BoneSpan){0, 0})) {
        return BONE_WASM_NO_LOCAL;
    }
    bone_wasm_slot_set(function, &function->token_slots[local], new_local(function));
    return function->token_slots[local];
}

/*
 * A text is written in place in one case only: `name += more` through a
 * `var` or `inout` local that is a text, when an earlier `+=` through the
 * same local allocated the text with room after it and nothing has read the
 * text out of the local since. The local records that as the address its
 * text may grow to; 0 says it may not. So building a text piece by piece
 * copies each byte a bounded number of times instead of once per piece.
 *
 * The Wasm local holding that address, or BONE_WASM_NO_LOCAL for every local
 * that is not such a text.
 */
static BinaryenIndex spare_slot(BoneWasmFunction *function, BoneIrLocalId local) {
    const BoneIrLocal *entry = &function->emitter->ir->locals[local];
    if (function->spare_slots[local] != BONE_WASM_NO_LOCAL) {
        return function->spare_slots[local];
    }
    bool writable = (entry->kind == BONE_IR_LOCAL_BINDING && entry->mutable)
        || (entry->kind == BONE_IR_LOCAL_PARAMETER && entry->access == BONE_ACCESS_EXCLUSIVE);
    if (!writable || !is_text(function, entry->type, (BoneSpan){0, 0})) {
        return BONE_WASM_NO_LOCAL;
    }
    bone_wasm_slot_set(function, &function->spare_slots[local], new_local(function));
    return function->spare_slots[local];
}

/*
 * What a local gives up when the value in it may now be held by something
 * else as well, or is replaced by one that may be: a local that has a token
 * takes a new one, under which nothing is its to write yet, and a text local
 * may no longer grow its text where it is.
 */
static BoneWasmExpr renew_token(BoneWasmFunction *function, BoneIrLocalId local) {
    BinaryenIndex token = token_slot(function, local);
    if (token != BONE_WASM_NO_LOCAL) {
        return set(function, token, bone_wasm_fresh_token(function->emitter));
    }
    BinaryenIndex spare = spare_slot(function, local);
    return spare == BONE_WASM_NO_LOCAL ? BinaryenNop(module_of(function))
        : set(function, spare, constant(function, 0));
}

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
 * The caller frees the array.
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
        keys[index] = new_local(function);
        push(function, list, set(function, keys[index],
            lower_expression(function, projection->index)));
    }
    return keys;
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

/* Reads a place: the root value, then one step per projection. The indexes
   of a place that has any are evaluated first, after a temporary root. */
static BoneWasmExpr read_place(BoneWasmFunction *function, const BoneIrPlace *place) {
    BoneWasmExprList list = {0};
    BoneWasmExpr value;
    BinaryenIndex *keys = NULL;
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL && place_indexed(function, place)) {
        BinaryenIndex root = new_local(function);
        push(function, &list, set(function, root,
            lower_expression(function, place->temporary)));
        keys = lower_place_keys(function, place, &list);
        value = get(function, root);
    } else if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) {
        value = lower_expression(function, place->temporary);
    } else {
        if (place_indexed(function, place)) keys = lower_place_keys(function, place, &list);
        value = get(function, local_slot(function, place->local));
    }
    for (size_t index = 0; index < place->projections.count; ++index) {
        value = read_projection(function, place, index, value,
            keys == NULL ? BONE_WASM_NO_LOCAL : keys[index]);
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

/* How many slots the record or tuple a projection reads from has. */
static size_t projection_base_slots(BoneWasmFunction *function, const BoneIrPlace *place,
    size_t index) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrProjection *projection = place_projection(function, place, index);
    if (projection->kind == BONE_IR_PROJECTION_FIELD) {
        return ir->definitions[ir->fields[projection->field].owner].fields.count;
    }
    return ir->types[projection_base_type(function, place, index)].argument_count;
}

/*
 * A write to a local place, in two halves. `walk_down` goes from the local to
 * the slot: each list on the way becomes one the local owns (a copy when it
 * was not), which is then indexed with its bounds check. `walk_store` puts the
 * new value in the slot and goes back up: an owned list is written in place,
 * and a record or tuple, which is immutable, is replaced by a copy with one
 * slot changed, unless what it holds there is the object it already held.
 */
typedef struct {
    const BoneIrPlace *place;
    BinaryenIndex root;
    /* What each projection reads from; for a list index, the owned list. */
    BinaryenIndex *bases;
    /* What each projection selected when the walk went down. */
    BinaryenIndex *parts;
    /* The address of the element a list index selects. */
    BinaryenIndex *addresses;
    /* What the place holds when the walk reaches it. */
    BinaryenIndex current;
} PlaceWalk;

static bool walk_down(BoneWasmFunction *function, PlaceWalk *walk, const BoneIrPlace *place,
    const BinaryenIndex *keys, bool insert, BoneWasmExprList *list) {
    size_t depth = place->projections.count;
    walk->place = place;
    walk->root = local_slot(function, place->local);
    walk->bases = malloc((depth + 1) * sizeof(*walk->bases));
    walk->parts = malloc((depth + 1) * sizeof(*walk->parts));
    walk->addresses = malloc((depth + 1) * sizeof(*walk->addresses));
    if (walk->bases == NULL || walk->parts == NULL || walk->addresses == NULL) {
        free(walk->bases);
        free(walk->parts);
        free(walk->addresses);
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    BinaryenIndex token = token_slot(function, place->local);
    BinaryenIndex value = walk->root;
    for (size_t index = 0; index < depth; ++index) {
        const BoneIrProjection *projection = place_projection(function, place, index);
        walk->bases[index] = value;
        walk->parts[index] = value;
        walk->addresses[index] = BONE_WASM_NO_LOCAL;
        BoneWasmExpr part;
        if (projection->kind == BONE_IR_PROJECTION_VALUE) continue;
        if (projection->kind == BONE_IR_PROJECTION_INDEX) {
            if (token == BONE_WASM_NO_LOCAL || keys == NULL) {
                push(function, list, bone_wasm_internal_error(function->emitter,
                    "an element is assigned through a local without a token"));
                continue;
            }
            BoneWasmTypeId type = concrete(function,
                projection_base_type(function, place, index), projection->span);
            bool map = bone_wasm_type_is_map(function->emitter, type);
            BoneWasmExpr own[2] = {get(function, value), get(function, token)};
            walk->bases[index] = new_local(function);
            push(function, list, set(function, walk->bases[index], data_call(function,
                map ? BONE_WASM_RUNTIME_MAP_OWN : BONE_WASM_RUNTIME_LIST_OWN, own, 2)));
            if (map && insert && index + 1 == depth) {
                /* `map[key] = value` gives a key the map lacks an entry. */
                BoneWasmExpr entry[3] = {
                    get(function, walk->bases[index]), get(function, token),
                    get(function, keys[index]),
                };
                push(function, list, set(function, walk->bases[index],
                    bone_wasm_map_call(function->emitter, type, BONE_WASM_MAP_INSERT,
                        entry, 3)));
            }
            walk->addresses[index] = new_local(function);
            push(function, list, set(function, walk->addresses[index], map
                ? map_slot(function, type, get(function, walk->bases[index]),
                    get(function, keys[index]), projection->span)
                : list_slot(function, get(function, walk->bases[index]),
                    get(function, keys[index]), projection->span)));
            part = load(function, get(function, walk->addresses[index]), 0);
        } else {
            size_t slot = projection_slot(function, projection);
            part = load(function, get(function, value), slot == SIZE_MAX ? 0 : slot);
        }
        value = new_local(function);
        walk->parts[index] = value;
        push(function, list, set(function, value, part));
    }
    walk->current = value;
    return true;
}

static void walk_store(BoneWasmFunction *function, PlaceWalk *walk, BoneWasmExpr value,
    BoneWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    const BoneIrPlace *place = walk->place;
    BinaryenIndex rebuilt = new_local(function);
    push(function, list, set(function, rebuilt, value));
    for (size_t index = place->projections.count; index != 0; --index) {
        const BoneIrProjection *projection = place_projection(function, place, index - 1);
        BinaryenIndex base = walk->bases[index - 1];
        if (projection->kind == BONE_IR_PROJECTION_VALUE) continue;
        if (projection->kind == BONE_IR_PROJECTION_INDEX) {
            if (walk->addresses[index - 1] == BONE_WASM_NO_LOCAL) continue;
            push(function, list, store(function,
                get(function, walk->addresses[index - 1]), 0, get(function, rebuilt)));
            push(function, list, set(function, rebuilt, get(function, base)));
            continue;
        }
        size_t slot = projection_slot(function, projection);
        BoneWasmExpr operands[4] = {
            get(function, base),
            constant(function, (int64_t)projection_base_slots(function, place, index - 1)),
            constant(function, slot == SIZE_MAX ? 0 : (int64_t)slot),
            get(function, rebuilt),
        };
        /* Holding what it already held, the record is the one it was. */
        push(function, list, set(function, rebuilt, BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), get(function, rebuilt),
                get(function, walk->parts[index - 1])),
            get(function, base),
            BinaryenCall(module,
                bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_WITH_SLOT),
                operands, 4, I64))));
    }
    push(function, list, set(function, walk->root, get(function, rebuilt)));
    free(walk->bases);
    free(walk->parts);
    free(walk->addresses);
}

/*
 * Assigns to a local place whose indexes, if it has any, are in `keys`. The
 * value is computed before the place is walked. With `insert`, a key that the
 * map the place ends in has no entry for gets one; otherwise it is a failure.
 */
static BoneWasmExpr assign_place(BoneWasmFunction *function, const BoneIrPlace *place,
    const BinaryenIndex *keys, bool insert, BoneWasmExpr value, BoneSpan span) {
    if (place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) {
        return unsupported(function, span, "assignment to a temporary place");
    }
    if (place->projections.count == 0) {
        if (spare_slot(function, place->local) == BONE_WASM_NO_LOCAL) {
            return set(function, local_slot(function, place->local), value);
        }
        /* The text now in the local came from somewhere else. */
        BoneWasmExpr children[2] = {
            set(function, local_slot(function, place->local), value),
            renew_token(function, place->local),
        };
        return BinaryenBlock(module_of(function), NULL, children, 2, BinaryenTypeNone());
    }
    BoneWasmExprList list = {0};
    BinaryenIndex computed = new_local(function);
    push(function, &list, set(function, computed, value));
    PlaceWalk walk;
    if (walk_down(function, &walk, place, keys, insert, &list)) {
        walk_store(function, &walk, get(function, computed), &list);
    }
    return sequence(function, &list, BinaryenTypeNone());
}

/* Expressions */

/*
 * Lowers an operand. When the construct only looks at its operands (`looks`)
 * and this one is a place in a local, the read lends the value instead of
 * handing it over: the local keeps its token, and so the right to go on
 * writing the lists and maps it owns in place, and a text local the right to
 * go on growing its text. That is sound only if no
 * operand evaluated alongside (`together`) can write through the local while
 * the lent value is still in use.
 */
static BoneWasmExpr lower_operand(BoneWasmFunction *function, BoneIrExpressionId id,
    bool looks, const BoneIrExpressionId *together, size_t count) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrExpression *operand = &ir->expressions[id];
    bool lend = looks && operand->kind == BONE_IR_EXPR_PLACE
        && ir->places[operand->as.place].root_kind == BONE_IR_PLACE_ROOT_LOCAL;
    for (size_t index = 0; lend && index < count; ++index) {
        lend = !bone_ir_expression_assigns(ir, together[index],
            ir->places[operand->as.place].local);
    }
    function->lend = lend;
    BoneWasmExpr value = lower_expression(function, id);
    function->lend = false;
    return value;
}

/*
 * Reads a place as a value. A value that can hold a list or map, read out of
 * a local that has a token, may now be kept by someone else: unless the read
 * only lends it, the local takes a new token, so that it copies before it
 * next writes what both now hold. A text read out of a text local likewise.
 */
static BoneWasmExpr lower_place(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIrPlace *place = &function->emitter->ir->places[expression->as.place];
    bool lent = function->lend;
    function->lend = false;
    BoneWasmExpr value = read_place(function, place);
    if (lent || place->root_kind != BONE_IR_PLACE_ROOT_LOCAL) return value;
    if (token_slot(function, place->local) == BONE_WASM_NO_LOCAL
        ? spare_slot(function, place->local) == BONE_WASM_NO_LOCAL
        : !holds_collection(function, expression->type, expression->span)) return value;
    BinaryenIndex read = new_local(function);
    BoneWasmExpr children[3] = {
        set(function, read, value),
        renew_token(function, place->local),
        get(function, read),
    };
    return BinaryenBlock(module_of(function), NULL, children, 3, I64);
}

/* `[a, b]`: a new list that no variable owns yet, with no room to spare. */
static BoneWasmExpr lower_collection(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice operands = expression->as.collection.operands;
    if (bone_wasm_type_is_bytes(function->emitter,
            concrete(function, expression->type, expression->span))) {
        /* `[length][bytes...]`, each element checked to be a byte as it is
           evaluated. */
        BoneWasmExprList list = {0};
        BinaryenIndex bytes = new_local(function);
        BoneWasmExpr size = constant(function, (int64_t)(8 + operands.count));
        push(function, &list, set(function, bytes, BinaryenCall(module_of(function),
            bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_ALLOC), &size, 1, I64)));
        push(function, &list, store(function, get(function, bytes), 0,
            constant(function, (int64_t)operands.count)));
        for (size_t index = 0; index < operands.count; ++index) {
            BoneIrExpressionId element = ir->operands[operands.offset + index].value;
            BoneSpan span = ir->expressions[element].span;
            BoneWasmExpr checked[3] = {
                lower_expression(function, element),
                constant(function, (int64_t)span.start), constant(function, (int64_t)span.end),
            };
            push(function, &list, BinaryenStore(module_of(function), 1,
                (uint32_t)(8 + index), 0,
                BinaryenUnary(module_of(function), BinaryenWrapInt64(), get(function, bytes)),
                data_call(function, BONE_WASM_RUNTIME_BYTE_CHECK, checked, 3), I64,
                BONE_WASM_MEMORY));
        }
        push(function, &list, get(function, bytes));
        return sequence(function, &list, I64);
    }
    if (expression->as.collection.is_map) {
        /* An empty map with room for every entry, then one insertion per
           entry: a key written twice keeps its place and its last value. */
        BoneWasmTypeId type = concrete(function, expression->type, expression->span);
        BoneWasmExprList list = {0};
        BinaryenIndex map = new_local(function);
        BinaryenIndex key = new_local(function);
        BinaryenIndex value = new_local(function);
        BoneWasmExpr size = constant(function,
            (int64_t)(8 * (BONE_WASM_COLLECTION_HEADER + operands.count)));
        push(function, &list, set(function, map, BinaryenCall(module_of(function),
            bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_ALLOC), &size, 1, I64)));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_OWNER, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_COUNT, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            BONE_WASM_COLLECTION_CAPACITY, constant(function, (int64_t)(operands.count / 2))));
        for (size_t index = 0; index + 1 < operands.count; index += 2) {
            push(function, &list, set(function, key, lower_expression(function,
                ir->operands[operands.offset + index].value)));
            push(function, &list, set(function, value, lower_expression(function,
                ir->operands[operands.offset + index + 1].value)));
            BoneWasmExpr entry[3] = {
                get(function, map), constant(function, 0), get(function, key),
            };
            push(function, &list, set(function, map, bone_wasm_map_call(function->emitter,
                type, BONE_WASM_MAP_INSERT, entry, 3)));
            push(function, &list, store(function,
                map_slot(function, type, get(function, map), get(function, key),
                    expression->span), 0, get(function, value)));
        }
        push(function, &list, get(function, map));
        return sequence(function, &list, I64);
    }
    BoneWasmExpr *slots = malloc((operands.count + BONE_WASM_COLLECTION_HEADER)
        * sizeof(*slots));
    if (slots == NULL) return bone_wasm_internal_error(function->emitter, "out of memory");
    slots[BONE_WASM_COLLECTION_OWNER] = constant(function, 0);
    slots[BONE_WASM_COLLECTION_COUNT] = constant(function, (int64_t)operands.count);
    slots[BONE_WASM_COLLECTION_CAPACITY] = constant(function, (int64_t)operands.count);
    for (size_t index = 0; index < operands.count; ++index) {
        slots[BONE_WASM_COLLECTION_HEADER + index] = lower_expression(function,
            ir->operands[operands.offset + index].value);
    }
    BoneWasmExpr object = allocate(function, slots,
        operands.count + BONE_WASM_COLLECTION_HEADER);
    free(slots);
    return object;
}

static void lower_pattern(BoneWasmFunction *function, BoneIrPatternId id,
    BinaryenIndex subject, const char *miss, BoneWasmExprList *tests,
    BoneWasmExprList *bindings);

/*
 * A `for` loop or a quantifier. What is gone through is evaluated once, into
 * locals, before the first iteration, which fixes the number of iterations: a
 * list's length, or `end - start` for a range that is not empty. A `for` loop
 * keeps the list it goes through, so the variable it came from copies before
 * the body writes to it. `all` and `any` leave at the first element that
 * decides them.
 */
static BoneWasmExpr lower_iteration(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneIterationKind kind = expression->as.iteration.kind;
    bool loop_statement = kind == BONE_ITERATION_FOR;
    bool range = expression->as.iteration.range_end != BONE_IR_NONE;
    bool map = false;
    BoneWasmExprList list = {0};
    BinaryenIndex source = new_local(function);
    BinaryenIndex limit = new_local(function);
    BinaryenIndex position = new_local(function);
    BinaryenIndex element = new_local(function);
    BinaryenIndex result = new_local(function);
    BoneIrExpressionId operands[2] = {
        expression->as.iteration.source, expression->as.iteration.body,
    };
    /* The body of a quantifier is pure, so it only looks at what it visits. */
    push(function, &list, set(function, source, lower_operand(function,
        expression->as.iteration.source, !loop_statement, operands, 2)));
    if (range) {
        push(function, &list, set(function, limit,
            lower_expression(function, expression->as.iteration.range_end)));
        push(function, &list, set(function, position, get(function, source)));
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

    BoneWasmLoop loop = {.outer = function->loop};
    char top[24];
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    label(function, "each", top, sizeof(top));
    BoneWasmExprList step = {0};
    /* A range compares signed, a position in a list unsigned. */
    push(function, &step, BinaryenBreak(module, loop.break_label,
        BinaryenBinary(module, range ? BinaryenGeSInt64() : BinaryenGeUInt64(),
            get(function, position), get(function, limit)), NULL));
    /* An element is one slot; an entry of a map is two, its key first. */
    BoneWasmExpr slots = BinaryenBinary(module, BinaryenAddInt64(), get(function, source),
        BinaryenBinary(module, BinaryenShlInt64(), get(function, position),
            constant(function, map ? 4 : 3)));
    push(function, &step, set(function, element, range ? get(function, position)
        : load(function, slots, BONE_WASM_COLLECTION_HEADER)));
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
            BoneWasmExpr decided[2] = {
                set(function, result, constant(function, kind == BONE_ITERATION_ANY ? 1 : 0)),
                BinaryenBreak(module, loop.break_label, NULL, NULL),
            };
            BoneWasmExpr holds = truthy(function, get(function, value));
            push(function, &step, BinaryenIf(module,
                kind == BONE_ITERATION_ANY ? holds : negated(function, holds),
                BinaryenBlock(module, NULL, decided, 2, BinaryenTypeUnreachable()), NULL));
        }
    }
    push(function, &step, set(function, position, BinaryenBinary(module,
        BinaryenAddInt64(), get(function, position), constant(function, 1))));
    push(function, &step, BinaryenBreak(module, top, NULL, NULL));
    BoneWasmExpr repeat = BinaryenLoop(module, top,
        sequence(function, &step, BinaryenTypeUnreachable()));
    push(function, &list, BinaryenBlock(module, loop.break_label, &repeat, 1,
        BinaryenTypeNone()));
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

static BoneWasmExpr lower_binary(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneTokenKind operator_kind = expression->as.binary.operator_kind;
    BoneIrExpressionId sides[2] = {expression->as.binary.left, expression->as.binary.right};
    /* Comparisons and the `+` of lists look at their operands and keep
       neither. The `+` of texts can give back an operand: joining with an
       empty text copies nothing. */
    bool joins = operator_kind == BONE_TOKEN_PLUS
        && is_list(function, ir->expressions[sides[0]].type, expression->span);
    BinaryenOp compares;
    bool looks = joins || operator_kind == BONE_TOKEN_EQUAL_EQUAL
        || operator_kind == BONE_TOKEN_BANG_EQUAL || comparison_op(operator_kind, &compares);
    BoneWasmExpr left = lower_operand(function, sides[0], looks, sides, 2);
    BoneWasmExpr right = lower_operand(function, sides[1], looks, sides, 2);
    if (joins) {
        BoneWasmExpr operands[2] = {left, right};
        return data_call(function, BONE_WASM_RUNTIME_LIST_CONCAT, operands, 2);
    }
    /* The right operand is only evaluated when the left one does not decide. */
    if (operator_kind == BONE_TOKEN_AMP_AMP) {
        return BinaryenIf(module, truthy(function, left), right, constant(function, 0));
    }
    if (operator_kind == BONE_TOKEN_PIPE_PIPE) {
        return BinaryenIf(module, truthy(function, left), constant(function, 1), right);
    }
    if (operator_kind != BONE_TOKEN_EQUAL_EQUAL && operator_kind != BONE_TOKEN_BANG_EQUAL
        && is_text(function, ir->expressions[expression->as.binary.left].type,
            expression->span)) {
        return bone_wasm_text_binary(function->emitter, operator_kind, left, right);
    }
    BoneWasmRuntime routine;
    if (arithmetic_routine(operator_kind, &routine)) {
        return checked_binary(function, routine, left, right, expression->span);
    }
    BinaryenOp comparison;
    if (comparison_op(operator_kind, &comparison)) {
        return boolean_of(function, BinaryenBinary(module, comparison, left, right));
    }
    if (operator_kind == BONE_TOKEN_EQUAL_EQUAL || operator_kind == BONE_TOKEN_BANG_EQUAL) {
        BoneWasmExpr equal = bone_wasm_equal(function->emitter,
            concrete(function, ir->expressions[expression->as.binary.left].type,
                expression->span),
            left, right, expression->span);
        if (operator_kind == BONE_TOKEN_BANG_EQUAL) equal = negated(function, equal);
        return boolean_of(function, equal);
    }
    return unsupported(function, expression->span, "this binary operator");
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
    BoneWasmExpr *arguments, size_t count, BoneSpan span, BoneIrCallableId callee) {
    BinaryenModuleRef module = module_of(function);
    BoneWasmExpr check = enter(function, bone_wasm_offset(function->emitter, span.start),
        bone_wasm_offset(function->emitter, span.end));
    if (bone_ir_requires_located_at_call(function->emitter->ir, callee)) {
        /* Where the callee reports a violated `requires`. */
        function->emitter->call_span_used = true;
        BoneWasmExpr children[2] = {
            BinaryenGlobalSet(module, BONE_WASM_GLOBAL_CALL_SPAN, constant(function,
                (int64_t)(((uint64_t)span.start << 32) | (uint64_t)span.end))),
            check,
        };
        check = BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
    }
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
static size_t reserve_cell(BoneWasmFunction *function) {
    if (function->cells == BONE_WASM_NO_LOCAL) function->cells = new_local(function);
    return function->cell_count++;
}

static BoneWasmExpr cell_address(BoneWasmFunction *function, size_t cell) {
    return BinaryenBinary(module_of(function), BinaryenAddInt64(),
        get(function, function->cells), constant(function, (int64_t)(8 * cell)));
}

/*
 * The operands of a call, lowered in order into `values[leading...]`. An
 * `inout` argument is passed as the address of a cell holding the argument
 * place's current value; `cells` records which operands have one.
 */
typedef struct {
    BoneIrSlice operands;
    BoneWasmExpr *values;
    size_t *cells;
    /* Total entries in values: leading slots, operands, trailing slots. */
    size_t count;
} CallArguments;

static bool lower_arguments(BoneWasmFunction *function, BoneIrSlice operands,
    size_t leading, size_t trailing, CallArguments *arguments) {
    const BoneIr *ir = function->emitter->ir;
    arguments->operands = operands;
    arguments->count = leading + operands.count + trailing;
    arguments->values = malloc((arguments->count + 1) * sizeof(*arguments->values));
    arguments->cells = malloc((operands.count + 1) * sizeof(*arguments->cells));
    if (arguments->values == NULL || arguments->cells == NULL) {
        free(arguments->values);
        free(arguments->cells);
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    if (arguments->count > function->max_call_operands) {
        function->max_call_operands = arguments->count;
    }
    bool lends[2] = {function->call_lends[0], function->call_lends[1]};
    function->call_lends[0] = function->call_lends[1] = false;
    BoneIrExpressionId *together = malloc((operands.count + 1) * sizeof(*together));
    if (together == NULL) {
        free(arguments->values);
        free(arguments->cells);
        (void)bone_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        together[index] = ir->operands[operands.offset + index].value;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[operands.offset + index];
        /* A text argument is lent when the call keeps no text, and any other
           when it keeps no list or map. */
        BoneWasmHeld held = is_text(function, ir->expressions[operand->value].type,
            ir->expressions[operand->value].span)
            ? BONE_WASM_HELD_TEXT : BONE_WASM_HELD_COLLECTION;
        BoneWasmExpr value = lower_operand(function, operand->value,
            lends[held] && operand->access != BONE_ACCESS_EXCLUSIVE, together, operands.count);
        arguments->cells[index] = SIZE_MAX;
        if (operand->access == BONE_ACCESS_EXCLUSIVE) {
            size_t cell = reserve_cell(function);
            BoneWasmExpr children[2] = {
                store(function, cell_address(function, cell), 0, value),
                cell_address(function, cell),
            };
            value = BinaryenBlock(module_of(function), NULL, children, 2, I64);
            arguments->cells[index] = cell;
        }
        arguments->values[leading + index] = value;
    }
    free(together);
    return true;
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
 * place, in parameter order. Releases the argument arrays.
 */
static BoneWasmExpr finish_call(BoneWasmFunction *function, BoneWasmExpr call,
    CallArguments *arguments, BoneSpan span) {
    const BoneIr *ir = function->emitter->ir;
    BoneWasmExprList list = {0};
    BinaryenIndex result = BONE_WASM_NO_LOCAL;
    if (function->call_may_fail) {
        result = new_local(function);
        push(function, &list, set(function, result, call));
        check_call_failure(function, &list);
    }
    for (size_t index = 0; index < arguments->operands.count; ++index) {
        if (arguments->cells[index] == SIZE_MAX) continue;
        if (result == BONE_WASM_NO_LOCAL) {
            result = new_local(function);
            push(function, &list, set(function, result, call));
        }
        const BoneIrExpression *actual = &ir->expressions[
            ir->operands[arguments->operands.offset + index].value];
        push(function, &list, assign_place(function, &ir->places[actual->as.place], NULL, false,
            load(function, cell_address(function, arguments->cells[index]), 0), span));
    }
    free(arguments->values);
    free(arguments->cells);
    if (result == BONE_WASM_NO_LOCAL) return call;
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
    if (!lower_arguments(function, expression->as.call.operands, 0, 0, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    BoneWasmExpr call = call_body(function, callee_unit(function, expression),
        arguments.values, arguments.count, expression->span, expression->as.call.callable);
    return finish_call(function, call, &arguments, expression->span);
}

/*
 * `receiver.method(operands)` on a trait: the implementation is chosen
 * statically from the call's evidence. The receiver is the method's first
 * parameter; an `inout` receiver is passed and written back like any other
 * `inout` argument.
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
    BoneWasmExpr receiver = lower_expression(function, expression->as.call.receiver);
    size_t cell = SIZE_MAX;
    if (expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE) {
        cell = reserve_cell(function);
        BoneWasmExpr children[2] = {
            store(function, cell_address(function, cell), 0, receiver),
            cell_address(function, cell),
        };
        receiver = BinaryenBlock(module_of(function), NULL, children, 2, I64);
    }
    CallArguments arguments;
    if (!lower_arguments(function, expression->as.call.operands, 1, 0, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    arguments.values[0] = receiver;
    BoneWasmExpr call = call_body(function,
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_BODY, method),
        arguments.values, arguments.count, expression->span, method);
    if (cell == SIZE_MAX) return finish_call(function, call, &arguments, expression->span);

    /* The receiver is written back before the other inout arguments. */
    const BoneIrExpression *place = &ir->expressions[expression->as.call.receiver];
    BoneWasmExprList list = {0};
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, call));
    check_call_failure(function, &list);
    push(function, &list, assign_place(function, &ir->places[place->as.place], NULL, false,
        load(function, cell_address(function, cell), 0), expression->span));
    push(function, &list, get(function, result));
    BoneWasmExpr sequenced = sequence(function, &list, I64);
    return finish_call(function, sequenced, &arguments, expression->span);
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
    CallArguments arguments;
    BinaryenIndex callee = new_local(function);
    BoneWasmExpr evaluate = set(function, callee,
        lower_expression(function, expression->as.call.callee));
    if (!lower_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    BoneWasmExpr children[2] = {evaluate, load(function, get(function, callee), 1)};
    arguments.values[0] = BinaryenBlock(module_of(function), NULL, children, 2, I64);
    span_arguments(function, &arguments, expression->span);
    return finish_call(function, call_function_value(function, callee, &arguments),
        &arguments, expression->span);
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
    BoneWasmExpr receiver = lower_expression(function, callee->as.operation.receiver);
    if (!lower_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    arguments.values[0] = receiver;
    span_arguments(function, &arguments, expression->span);
    BoneWasmExpr call = BinaryenCall(module_of(function),
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_OPERATION,
            expression->as.call.callable),
        arguments.values, (BinaryenIndex)arguments.count, I64);
    return finish_call(function, call, &arguments, expression->span);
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

/* `receiver.operation` as a value: the operation's dispatch unit plus its receiver. */
static BoneWasmExpr lower_bound_operation(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    size_t index = bone_wasm_table_index(function->emitter,
        bone_wasm_unit(function->emitter, BONE_WASM_UNIT_OPERATION,
            expression->as.operation.callable));
    BoneWasmExpr slots[2] = {
        constant(function, (int64_t)index),
        lower_expression(function, expression->as.operation.receiver),
    };
    return allocate(function, slots, 2);
}

/* `Capability { source }`, or `Capability {}` for one built on no source. */
static BoneWasmExpr lower_capability(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice fields = expression->as.record.fields;
    BoneWasmExpr slots[2] = {
        constant(function, (int64_t)expression->as.record.definition),
        fields.count == 0 ? constant(function, 0)
            : lower_expression(function, ir->operands[fields.offset].value),
    };
    return allocate(function, slots, 2);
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
 * first checks the type's predicate with `self` bound to that value. A
 * predicate that does not hold is a defect, unless `tried` (a construction
 * marked with `try`) and the type names an error: then it fails with that
 * error, as a call whose guard held does.
 */
static BoneWasmExpr refined_value(BoneWasmFunction *function, BoneIrDefinitionId definition,
    BoneIrTypeId type, BoneSpan span, BoneWasmExpr value, bool tried) {
    const BoneIr *ir = function->emitter->ir;
    if (ir->definitions[definition].kind != BONE_IR_DEFINITION_REFINED) return value;

    /* A predicate is compiled in place, so one that constructs its own type,
       directly or through another refined type, has no finite code. */
    bool cyclic = function->refinement_depth >= 16;
    for (size_t index = 0; index < function->refinement_depth && !cyclic; ++index) {
        cyclic = function->refinements[index] == definition;
    }
    if (cyclic) {
        return unsupported(function, span,
            "a refinement predicate that constructs its own type");
    }
    function->refinements[function->refinement_depth++] = definition;
    BoneWasmExprList list = {0};
    BinaryenIndex self = new_local(function);
    push(function, &list, set(function, self, value));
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
    push(function, &list, get(function, self));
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

/*
 * Whether a call only looks at the arguments it takes by value, as far as
 * the lists and maps in them go, or the texts: nothing it returns, fails
 * with, or writes back through an `inout` argument can hold one, so none
 * outlives the call. Functions have no state of their own to keep one in.
 */
static bool call_lends(BoneWasmFunction *function, const BoneIrExpression *expression,
    BoneWasmHeld held) {
    const BoneIr *ir = function->emitter->ir;
    if (expression->as.call.kind == BONE_IR_CALL_ENUM_CONSTRUCTOR
        || expression->as.call.kind == BONE_IR_CALL_DISTINCT_CONSTRUCTOR
        || expression->as.call.effect_parameter != BONE_IR_NONE
        || holds(function, expression->type, expression->span, held)) return false;
    for (size_t index = 0; index < expression->as.call.effects.count; ++index) {
        BoneIrTypeId error = ir->effects[expression->as.call.effects.offset + index].error_type;
        if (error != BONE_IR_NONE && holds(function, error, expression->span, held)) {
            return false;
        }
    }
    for (size_t index = 0; index < expression->as.call.operands.count; ++index) {
        const BoneIrOperand *operand
            = &ir->operands[expression->as.call.operands.offset + index];
        if (operand->access == BONE_ACCESS_EXCLUSIVE && holds(function,
                ir->expressions[operand->value].type, expression->span, held)) return false;
    }
    return expression->as.call.kind != BONE_IR_CALL_METHOD
        || expression->as.call.receiver_access != BONE_ACCESS_EXCLUSIVE
        || !holds(function, ir->expressions[expression->as.call.receiver].type,
            expression->span, held);
}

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
    bool lends[2] = {
        call_lends(function, expression, BONE_WASM_HELD_COLLECTION),
        call_lends(function, expression, BONE_WASM_HELD_TEXT),
    };
    function->call_lends[BONE_WASM_HELD_COLLECTION] = lends[BONE_WASM_HELD_COLLECTION];
    function->call_lends[BONE_WASM_HELD_TEXT] = lends[BONE_WASM_HELD_TEXT];
    result = lower_called(function, expression);
    function->call_lends[0] = function->call_lends[1] = false;
    function->call_may_fail = outer_may_fail;
    function->call_failure_label = outer_label;
    return result;
}

static BoneWasmExpr lower_called(BoneWasmFunction *function,
    const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice operands = expression->as.call.operands;
    BoneWasmExpr *values;
    BoneWasmExpr result;
    switch (expression->as.call.kind) {
        case BONE_IR_CALL_FUNCTION:
            return lower_function_call(function, expression);
        case BONE_IR_CALL_DISTINCT_CONSTRUCTOR:
            return lower_distinct_constructor(function, expression);
        case BONE_IR_CALL_ENUM_CONSTRUCTOR:
            if ((values = lower_operands(function, operands)) == NULL) break;
            result = tagged(function, expression->as.call.variant
                - ir->definitions[expression->as.call.definition].variants.offset,
                values, operands.count);
            free(values);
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

/* `base with { ... }`: the base, then the new values in declaration order,
   then a fresh record holding each new value or the base's field. A refined
   one is checked as its construction is, under `try` as well. */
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
    if (slots == NULL) return bone_wasm_internal_error(function->emitter, "out of memory");
    BoneWasmExprList list = {0};
    BinaryenIndex base = new_local(function);
    push(function, &list, set(function, base,
        lower_expression(function, expression->as.record.base)));
    for (size_t index = 0; index < operands.count; ++index) {
        const BoneIrOperand *operand = &ir->operands[operands.offset + index];
        BinaryenIndex value = new_local(function);
        push(function, &list, set(function, value, lower_expression(function, operand->value)));
        slots[operand->formal - fields.offset] = get(function, value);
    }
    for (size_t index = 0; index < fields.count; ++index) {
        if (slots[index] == NULL) slots[index] = load(function, get(function, base), index);
    }
    BoneWasmExpr record = allocate(function, slots, fields.count);
    free(slots);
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
    BoneWasmExpr *values = lower_operands(function, expression->as.record.fields);
    if (values == NULL) return BinaryenUnreachable(module_of(function));
    BoneWasmExpr object = allocate(function, values, expression->as.record.fields.count);
    free(values);
    return object;
}

static BoneWasmExpr lower_tuple(BoneWasmFunction *function, const BoneIrExpression *expression) {
    BoneWasmExpr *values = lower_operands(function, expression->as.tuple.operands);
    if (values == NULL) return BinaryenUnreachable(module_of(function));
    BoneWasmExpr object = allocate(function, values, expression->as.tuple.operands.count);
    free(values);
    return object;
}

static BoneWasmExpr lower_if(BoneWasmFunction *function, const BoneIrExpression *expression) {
    BoneWasmExpr condition = lower_expression(function, expression->as.if_expr.condition);
    BoneWasmExpr then_branch = lower_expression(function, expression->as.if_expr.then_branch);
    BoneWasmExpr else_branch = expression->as.if_expr.else_branch == BONE_IR_NONE
        ? constant(function, 0)
        : lower_expression(function, expression->as.if_expr.else_branch);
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
        case BONE_IR_PATTERN_BINDING:
            push(function, bindings, set(function, local_slot(function, pattern->binding),
                get(function, subject)));
            return;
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
                BinaryenBinary(module, BinaryenGeSInt64(), get(function, subject),
                    constant(function, ir->patterns[bounds[1].pattern].integer)), NULL));
            return;
        }
        case BONE_IR_PATTERN_TEXT: {
            BoneWasmExpr operands[2] = {
                get(function, subject),
                constant(function, (int64_t)bone_wasm_static_text(function->emitter,
                    pattern->text, strlen(pattern->text))),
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
 * Arms are tried in order: pattern, then bindings, then guard. A false guard
 * falls through to the next arm; no arm at all is a NO_MATCH failure.
 */
static BoneWasmExpr lower_match(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    char done[24];
    label(function, "match", done, sizeof(done));
    BoneWasmExprList list = {0};
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, subject,
        lower_expression(function, expression->as.match_expr.scrutinee)));
    for (size_t index = 0; index < expression->as.match_expr.arms.count; ++index) {
        const BoneIrArm *arm = &ir->arms[ir->arm_ids[
            expression->as.match_expr.arms.offset + index]];
        char miss[24];
        label(function, "arm", miss, sizeof(miss));
        BoneWasmExprList tests = {0};
        BoneWasmExprList bindings = {0};
        lower_pattern(function, arm->pattern, subject, miss, &tests, &bindings);
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &tests, bindings.items[binding]);
        }
        bone_wasm_list_free(&bindings);
        if (arm->guard != BONE_IR_NONE) {
            push(function, &tests, BinaryenBreak(module, miss,
                negated(function, truthy(function, lower_expression(function, arm->guard))),
                NULL));
        }
        push(function, &tests, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
        BoneWasmExpr attempt = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        bone_wasm_list_free(&tests);
        push(function, &list, attempt);
    }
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
 * has one. A call that fails branches out with the failure pending: it is
 * taken off, and the arms for its error type are tried in order as in
 * `match`, with the error value as the subject. An error no arm is for is
 * made pending again and ends this function as well.
 */
static BoneWasmExpr lower_try(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BoneIrSlice arms = expression->as.try_expr.arms;
    char done[24];
    char caught[24];
    label(function, "try", done, sizeof(done));
    label(function, "caught", caught, sizeof(caught));
    BoneIrArmId success = expression->as.try_expr.success;
    function->try_call = true;
    function->try_label = arms.count == 0 ? NULL : caught;
    BoneWasmExpr call = lower_expression(function, expression->as.try_expr.call);
    function->try_call = false;
    function->try_label = NULL;
    if (arms.count == 0) return call;

    BoneWasmExprList list = {0};
    BoneWasmExpr returned;
    if (success == BONE_IR_NONE) {
        returned = BinaryenBreak(module, done, NULL, call);
    } else {
        /* The arm for the call's result: its pattern binds the value or
           ignores it, and its body is the value of the expression. A failure
           of the call has already branched to `caught`. */
        const BoneIrArm *arm = &ir->arms[success];
        BoneWasmExprList taken = {0};
        BoneWasmExprList bindings = {0};
        BinaryenIndex value = new_local(function);
        push(function, &taken, set(function, value, call));
        lower_pattern(function, arm->pattern, value, caught, &taken, &bindings);
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &taken, bindings.items[binding]);
        }
        bone_wasm_list_free(&bindings);
        push(function, &taken, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
        returned = sequence(function, &taken, BinaryenTypeUnreachable());
    }
    push(function, &list, BinaryenBlock(module, caught, &returned, 1, BinaryenTypeNone()));
    BinaryenIndex tag = new_local(function);
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, tag, pending(function)));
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
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &tests, bindings.items[binding]);
        }
        bone_wasm_list_free(&bindings);
        if (arm->guard != BONE_IR_NONE) {
            push(function, &tests, BinaryenBreak(module, miss,
                negated(function, truthy(function, lower_expression(function, arm->guard))),
                NULL));
        }
        push(function, &tests, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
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
   `span`. What leaves the function afterwards is the caller's to add. */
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
    BoneWasmLoop loop = {.outer = function->loop};
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    BinaryenIndex previous = new_local(function);
    BinaryenIndex begun = new_local(function);
    function->loop = &loop;
    BoneWasmExprList body = {0};
    check_loop_invariants(function, statement, &body);
    /* `break`/`continue` inside the condition target this loop too. */
    if (statement->kind == BONE_IR_STATEMENT_WHILE) {
        push(function, &body, BinaryenBreak(module, loop.break_label,
            negated(function,
                truthy(function, lower_expression(function, statement->condition))),
            NULL));
    }
    check_loop_measure(function, statement, previous, begun, &body);
    push(function, &body, BinaryenDrop(module,
        lower_expression(function, statement->expression)));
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
 * `list += more`. The list is read before the right-hand side runs, so if
 * running it changed the place, or let the list be kept somewhere else, the
 * result is a new list of the old elements and the new ones. Otherwise the
 * list is still the local's alone and is extended where it is.
 *
 * Both are detected with the token: the local takes a fresh one while the
 * right-hand side runs, so a write through the local in that time copies and
 * leaves the place holding another object, and a read that keeps the list
 * changes the token again.
 */
static void lower_append(BoneWasmFunction *function, const BoneIrStatement *statement,
    const BoneIrPlace *place, const BinaryenIndex *keys, BoneWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex token = token_slot(function, place->local);
    if (token == BONE_WASM_NO_LOCAL) {
        push(function, list, bone_wasm_internal_error(function->emitter,
            "a list is appended to through a local without a token"));
        return;
    }
    BinaryenIndex before = new_local(function);
    BinaryenIndex saved = new_local(function);
    BinaryenIndex marker = new_local(function);
    BinaryenIndex more = new_local(function);
    BinaryenIndex result = new_local(function);
    push(function, list, set(function, before, read_place_keyed(function, place, keys)));
    push(function, list, set(function, saved, get(function, token)));
    push(function, list, set(function, marker, bone_wasm_fresh_token(function->emitter)));
    push(function, list, set(function, token, get(function, marker)));
    push(function, list, set(function, more,
        lower_expression(function, statement->expression)));
    /* The marker still being the token means nothing kept the list. */
    BinaryenIndex kept = new_local(function);
    push(function, list, set(function, kept, boolean_of(function,
        BinaryenBinary(module, BinaryenNeInt64(), get(function, token),
            get(function, marker)))));
    push(function, list, BinaryenIf(module,
        BinaryenUnary(module, BinaryenEqZInt64(), get(function, kept)),
        set(function, token, get(function, saved)), NULL));
    PlaceWalk walk;
    if (!walk_down(function, &walk, place, keys, false, list)) return;
    BoneWasmExpr append[3] = {
        get(function, walk.current), get(function, token), get(function, more),
    };
    BoneWasmExpr concat[2] = {get(function, before), get(function, more)};
    push(function, list, set(function, result, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, kept)),
            BinaryenBinary(module, BinaryenEqInt64(), get(function, walk.current),
                get(function, before))),
        data_call(function, BONE_WASM_RUNTIME_LIST_APPEND, append, 3),
        data_call(function, BONE_WASM_RUNTIME_LIST_CONCAT, concat, 2))));
    walk_store(function, &walk, get(function, result), list);
}

/*
 * `name += more` for a text local. The text is read before the right-hand
 * side runs. If that can assign to the local, nothing is done in place, here
 * or in there: the text read must stay as it was. Otherwise whatever in the
 * right-hand side reads the text to keep it takes the room away, and the
 * routine then builds a new text.
 */
static void lower_text_append(BoneWasmFunction *function, const BoneIrStatement *statement,
    const BoneIrPlace *place, BoneWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex spare = spare_slot(function, place->local);
    BinaryenIndex slot = local_slot(function, place->local);
    BinaryenIndex current = new_local(function);
    push(function, list, set(function, current, get(function, slot)));
    if (bone_ir_expression_assigns(function->emitter->ir, statement->expression,
            place->local)) {
        push(function, list, renew_token(function, place->local));
        push(function, list, assign_place(function, place, NULL, false,
            bone_wasm_text_binary(function->emitter, statement->operator_kind,
                get(function, current), lower_expression(function, statement->expression)),
            statement->span));
        return;
    }
    const BoneIrExpression *right = &function->emitter->ir->expressions[statement->expression];
    if (right->kind == BONE_IR_EXPR_COLLECTION && bone_wasm_type_is_bytes(function->emitter,
            concrete(function, right->type, right->span))) {
        /* `bytes += [a, b]`: each byte is evaluated and checked, then all are
           written after the old ones, without building the literal. */
        BoneIrSlice operands = right->as.collection.operands;
        BinaryenIndex *bytes = malloc((operands.count + 1) * sizeof(*bytes));
        if (bytes == NULL) {
            (void)bone_wasm_internal_error(function->emitter, "out of memory");
            return;
        }
        for (size_t index = 0; index < operands.count; ++index) {
            BoneIrExpressionId element
                = function->emitter->ir->operands[operands.offset + index].value;
            BoneSpan span = function->emitter->ir->expressions[element].span;
            BoneWasmExpr checked[3] = {
                lower_expression(function, element),
                constant(function, (int64_t)span.start), constant(function, (int64_t)span.end),
            };
            bytes[index] = new_local(function);
            push(function, list, set(function, bytes[index],
                data_call(function, BONE_WASM_RUNTIME_BYTE_CHECK, checked, 3)));
        }
        BoneWasmExpr reserve[3] = {
            get(function, current), constant(function, (int64_t)operands.count),
            get(function, spare),
        };
        push(function, list, set(function, slot,
            data_call(function, BONE_WASM_RUNTIME_TEXT_RESERVE, reserve, 3)));
        push(function, list, set(function, spare,
            BinaryenGlobalGet(module, BONE_WASM_GLOBAL_SPARE, I64)));
        /* The address of the first new byte, less the header. */
        BinaryenIndex end = new_local(function);
        push(function, list, set(function, end, BinaryenBinary(module, BinaryenSubInt64(),
            BinaryenBinary(module, BinaryenAddInt64(), get(function, slot),
                load(function, get(function, slot), 0)),
            constant(function, (int64_t)operands.count))));
        for (size_t index = 0; index < operands.count; ++index) {
            push(function, list, BinaryenStore(module, 1, (uint32_t)(8 + index), 0,
                BinaryenUnary(module, BinaryenWrapInt64(), get(function, end)),
                get(function, bytes[index]), I64, BONE_WASM_MEMORY));
        }
        free(bytes);
        return;
    }
    BinaryenIndex more = new_local(function);
    push(function, list, set(function, more,
        lower_expression(function, statement->expression)));
    BoneWasmExpr operands[3] = {
        get(function, current), get(function, more), get(function, spare),
    };
    push(function, list, set(function, slot,
        data_call(function, BONE_WASM_RUNTIME_TEXT_APPEND, operands, 3)));
    push(function, list, set(function, spare,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_SPARE, I64)));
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
            lower_expression(function, statement->expression), statement->span));
    } else if (!arithmetic_routine(statement->operator_kind, &routine)) {
        push(function, &list,
            unsupported(function, statement->span, "this assignment operator"));
    } else if (is_list(function, target->type, statement->span)) {
        lower_append(function, statement, place, keys, &list);
    } else if (statement->operator_kind == BONE_TOKEN_PLUS_EQUAL
        && place->projections.count == 0
        && spare_slot(function, place->local) != BONE_WASM_NO_LOCAL) {
        lower_text_append(function, statement, place, &list);
    } else {
        /* The target is read before the right-hand side runs. */
        BinaryenIndex current = new_local(function);
        push(function, &list, set(function, current,
            read_place_keyed(function, place, keys)));
        BoneWasmExpr value = lower_expression(function, statement->expression);
        push(function, &list, assign_place(function, place, keys, false,
            is_text(function, target->type, statement->span)
                ? bone_wasm_text_binary(function->emitter, statement->operator_kind,
                    get(function, current), value)
                : checked_binary(function, routine, get(function, current), value,
                    statement->span),
            statement->span));
    }
    free(keys);
    return sequence(function, &list, BinaryenTypeNone());
}

/*
 * A destructuring `let`: the value is evaluated once into a local and matched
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
    push(function, &tests, set(function, subject,
        lower_expression(function, statement->expression)));
    lower_pattern(function, statement->pattern, subject, miss, &tests, &bindings);
    for (size_t binding = 0; binding < bindings.count; ++binding) {
        push(function, &tests, bindings.items[binding]);
    }
    bone_wasm_list_free(&bindings);
    push(function, &tests, BinaryenBreak(module, done, NULL, NULL));
    BoneWasmExpr matched = BinaryenBlock(module, miss, tests.items,
        (BinaryenIndex)tests.count, BinaryenTypeNone());
    bone_wasm_list_free(&tests);
    /* A miss runs the else block, which leaves. */
    BoneWasmExpr children[3] = {matched};
    BinaryenIndex count = 1;
    if (statement->else_block != BONE_IR_NONE) {
        children[count++] = BinaryenDrop(module,
            lower_expression(function, statement->else_block));
    }
    children[count++] = fail(function, BONE_INTERPRETER_NO_MATCH, statement->span,
        "let pattern did not match");
    return BinaryenBlock(module, done, children, count, BinaryenTypeNone());
}

static BoneWasmExpr lower_statement(BoneWasmFunction *function,
    const BoneIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    switch (statement->kind) {
        case BONE_IR_STATEMENT_LET: {
            if (statement->pattern != BONE_IR_NONE) return lower_let_pattern(function, statement);
            /* A `var` that can hold a list or map starts with a token of
               its own, under which nothing is its to write yet, and a text
               `var` with no room to grow its text. */
            BoneWasmExpr children[2] = {
                set(function, local_slot(function, statement->local),
                    lower_expression(function, statement->expression)),
                renew_token(function, statement->local),
            };
            return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
        }
        case BONE_IR_STATEMENT_FOR:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_ASSIGNMENT:
            return lower_assignment(function, statement);
        case BONE_IR_STATEMENT_RETURN:
            return BinaryenBreak(module, BONE_WASM_RETURN_LABEL, NULL,
                statement->expression == BONE_IR_NONE ? constant(function, 0)
                    : lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_EXPRESSION:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case BONE_IR_STATEMENT_LOOP:
        case BONE_IR_STATEMENT_WHILE:
            return lower_loop(function, statement);
        case BONE_IR_STATEMENT_BREAK:
        case BONE_IR_STATEMENT_CONTINUE:
            return BinaryenBreak(module,
                statement->kind == BONE_IR_STATEMENT_BREAK
                    ? function->loop->break_label : function->loop->continue_label, NULL, NULL);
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
                BinaryenDrop(module, lower_expression(function, statement->expression)),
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

/* A block's value is that of its final expression statement, else unit. */
static BoneWasmExpr lower_block(BoneWasmFunction *function, const BoneIrExpression *expression) {
    const BoneIr *ir = function->emitter->ir;
    BoneIrSlice statements = expression->as.block.statements;
    BoneWasmExprList list = {0};
    BoneWasmExpr value = NULL;
    for (size_t index = 0; index < statements.count; ++index) {
        const BoneIrStatement *statement
            = &ir->statements[ir->statement_ids[statements.offset + index]];
        if (index + 1 == statements.count && statement_yields_value(statement)) {
            value = lower_expression(function, statement->expression);
        } else {
            push(function, &list, lower_statement(function, statement));
        }
    }
    push(function, &list, value != NULL ? value : constant(function, 0));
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
            result = constant(function, (int64_t)bone_wasm_static_text(function->emitter,
                expression->as.string, strlen(expression->as.string)));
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
            result = tagged(function, expression->as.variant.variant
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
        case BONE_IR_EXPR_BOUND_OPERATION:
            result = lower_bound_operation(function, expression);
            break;
        case BONE_IR_EXPR_COMPILE_TIME_HEAD:
        default:
            result = bone_wasm_internal_error(function->emitter,
                "a compile-time expression reached code generation");
            break;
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
    /* A prelude function's clauses are reported at its call, whose span is
       taken before a clause can call anything. */
    BinaryenIndex call_span = BONE_WASM_NO_LOCAL;
    for (size_t index = 0; index < contract_count(function); ++index) {
        const BoneIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != BONE_CONTRACT_REQUIRES) continue;
        if (!bone_ir_requires_located_at_call(ir, function->instance->callable)) {
            push(function, list, check_predicate(function, obligation,
                BONE_INTERPRETER_REQUIRE_VIOLATION, "requires contract was not satisfied"));
            continue;
        }
        if (call_span == BONE_WASM_NO_LOCAL) {
            function->emitter->call_span_used = true;
            call_span = new_local(function);
            push(function, list, set(function, call_span,
                BinaryenGlobalGet(module, BONE_WASM_GLOBAL_CALL_SPAN, I64)));
        }
        static const char message[] = "requires contract was not satisfied";
        push(function, list, BinaryenIf(module,
            negated(function, truthy(function, lower_expression(function, obligation->predicate))),
            bone_wasm_fail_at(function->emitter, BONE_INTERPRETER_REQUIRE_VIOLATION,
                BinaryenUnary(module, BinaryenWrapInt64(), BinaryenBinary(module,
                    BinaryenShrUInt64(), get(function, call_span), constant(function, 32))),
                BinaryenUnary(module, BinaryenWrapInt64(), get(function, call_span)),
                message),
            NULL));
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
                new_local(function));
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
 * parameters: the capability a derived capability's operation wraps, and a
 * local copy of each `inout` parameter (which arrives as a cell address).
 */
static void bind_frame(BoneWasmFunction *function, BoneWasmExprList *list) {
    const BoneIrCallable *callable = function->callable;
    if (callable->capability_source != BONE_IR_NONE) {
        push(function, list, set(function, local_slot(function, callable->capability_source),
            load(function, get(function, 0), CAPABILITY_PAYLOAD)));
    }
    for (size_t index = 0; index < input_count(function); ++index) {
        if (!input_exclusive(function, index)) continue;
        BoneIrLocalId local = input_local(function, index);
        bone_wasm_slot_set(function, &function->local_slots[local], new_local(function));
        push(function, list, set(function, function->local_slots[local],
            load(function, get(function, (BinaryenIndex)index), 0)));
        /* What the caller passed is not this activation's to write. */
        push(function, list, renew_token(function, local));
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
 * A recursive callable (one on a cycle of calls) keeps, as invoke() does,
 * the measure of the body that called it, and runs its contracts with no
 * measure: its own `decreases`, evaluated after requires and the guards,
 * must be non-negative where the caller's was, and smaller, when the caller
 * is a measured body on the same cycle. Its body then runs with its own
 * measure, and every exit restores the caller's. A callable on no cycle
 * leaves the globals alone: nothing it calls is on the cycle of the body
 * that called it, since then it would be on that cycle too.
 */
typedef struct {
    BinaryenIndex cycle;
    BinaryenIndex measure;
} CallerMeasure;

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

static CallerMeasure enter_measure(BoneWasmFunction *function, BoneWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    CallerMeasure caller = {.cycle = new_local(function), .measure = new_local(function)};
    push(function, list, set(function, caller.cycle,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_MEASURE_CYCLE, I64)));
    push(function, list, set(function, caller.measure,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_MEASURE, I64)));
    push(function, list, set_measure(function, constant(function, 0), NULL));
    return caller;
}

static BoneWasmExpr restore_measure(BoneWasmFunction *function, CallerMeasure caller) {
    return set_measure(function, get(function, caller.cycle), get(function, caller.measure));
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

    bool recursive = callable->cycle != 0;
    CallerMeasure caller = {0};
    if (recursive) caller = enter_measure(function, &list);
    bind_frame(function, &list);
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

    for (size_t index = 0; index < inputs; ++index) {
        if (entry_values[index] == BONE_WASM_NO_LOCAL) continue;
        bone_wasm_slot_set(function, &function->local_slots[input_local(function, index)],
            entry_values[index]);
    }
    lower_postconditions(function, &list, result);

    for (size_t index = 0; index < inputs; ++index) {
        if (!input_exclusive(function, index)) continue;
        push(function, &list, store(function, get(function, (BinaryenIndex)index), 0,
            get(function, function->local_slots[input_local(function, index)])));
    }
    /* Leave the call depth this function's caller entered. */
    push(function, &list, leave_depth(function));
    if (recursive) push(function, &list, restore_measure(function, caller));
    free(entry_values);
    if (function->fails || function->guarded) {
        push(function, &list, BinaryenReturn(module, get(function, result)));
        if (function->fails) {
            BoneWasmExpr returned = BinaryenBlock(module, BONE_WASM_FAILED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            bone_wasm_list_free(&list);
            push(function, &list, returned);
            lower_failure_conditions(function, &list);
        }
        if (function->guarded) {
            BoneWasmExpr checked = BinaryenBlock(module, BONE_WASM_GUARDED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            bone_wasm_list_free(&list);
            push(function, &list, checked);
        }
        push(function, &list, leave_depth(function));
        if (recursive) push(function, &list, restore_measure(function, caller));
        push(function, &list, constant(function, 0));
    } else {
        push(function, &list, get(function, result));
    }

    BoneWasmExpr frame = sequence(function, &list, I64);
    if (function->cells == BONE_WASM_NO_LOCAL) return frame;
    /* This activation's inout cells, allocated once however often they are used. */
    BoneWasmExpr size = constant(function, (int64_t)(8 * function->cell_count));
    BoneWasmExpr children[2] = {
        set(function, function->cells, BinaryenCall(module,
            bone_wasm_runtime(function->emitter, BONE_WASM_RUNTIME_ALLOC), &size, 1, I64)),
        frame,
    };
    return BinaryenBlock(module, NULL, children, 2, I64);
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

/* Where the operation's clauses report a violated `requires`, when that is
   at the call (see lower_preconditions): the span the caller passed. */
static void pass_call_span(BoneWasmFunction *function, BoneWasmExprList *list) {
    if (!bone_ir_requires_located_at_call(function->emitter->ir,
        function->instance->callable)) return;
    BinaryenModuleRef module = module_of(function);
    function->emitter->call_span_used = true;
    push(function, list, BinaryenGlobalSet(module, BONE_WASM_GLOBAL_CALL_SPAN,
        BinaryenBinary(module, BinaryenOrInt64(),
            BinaryenBinary(module, BinaryenShlInt64(),
                BinaryenUnary(module, BinaryenExtendUInt32(), span_parameter(function, 0)),
                constant(function, 32)),
            BinaryenUnary(module, BinaryenExtendUInt32(), span_parameter(function, 1)))));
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
    pass_call_span(function, &list);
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
        push(function, &list, set(function, result, allocate(function, slots, 2)));
    }
    lower_postconditions(function, &list, result);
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
    bind_frame(function, &list);
    if (callable->body == BONE_IR_NONE) {
        push(function, &list, host_supplies(ir, callable->owner)
            ? lower_host_operation(function) : BinaryenUnreachable(module));
    } else {
        size_t count;
        BoneWasmExpr *values = forward_parameters(function, get(function, 0), 0, &count);
        push(function, &list, enter(function, span_parameter(function, 0),
            span_parameter(function, 1)));
        pass_call_span(function, &list);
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
    size_t count;
    BoneWasmExpr *values = forward_parameters(function, NULL, 0, &count);
    if (values == NULL) return BinaryenUnreachable(module);
    BoneWasmExpr children[2] = {
        enter(function, span_parameter(function, 0), span_parameter(function, 1)),
        BinaryenCall(module, bone_wasm_unit(function->emitter, BONE_WASM_UNIT_BODY,
            function->instance->callable), values, (BinaryenIndex)count, I64),
    };
    free(values);
    return BinaryenBlock(module, NULL, children, 2, I64);
}

/*
 * Whether a value of a refined type that is not generic satisfies the type's
 * predicate: 1 or 0. A predicate that fails is that failure.
 */
BoneWasmExpr bone_wasm_lower_refinement(BoneWasmFunction *function,
    BoneIrDefinitionId definition) {
    const BoneIr *ir = function->emitter->ir;
    const BoneIrDefinition *refined = &ir->definitions[definition];
    function->refinements[function->refinement_depth++] = definition;
    function->env = bone_wasm_nominal_env(function->emitter,
        concrete(function, refined->declared_type, refined->span));
    function->refinement_self = 0;
    BoneWasmExprList list = {0};
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (!refinement_owned(obligation, definition)) continue;
        push(function, &list, BinaryenIf(module_of(function),
            negated(function, truthy(function, lower_expression(function,
                obligation->predicate))),
            BinaryenReturn(module_of(function), bone_wasm_i64(function->emitter, 0)), NULL));
    }
    push(function, &list, bone_wasm_i64(function->emitter, 1));
    return sequence(function, &list, I64);
}
