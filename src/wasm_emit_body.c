#include "wasm_emit_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Lowering of Sol constructs to Wasm, one function per construct, mirroring
 * the interpreter's evaluate()/evaluate_block()/invoke() (src/interpreter.c).
 * Every Sol value is one i64, so each expression lowers to a Wasm expression
 * of type i64 (or `unreachable` when it cannot complete) and each statement
 * to one of type none.
 */

#define I64 BinaryenTypeInt64()

static SolWasmExpr lower_expression(SolWasmFunction *function, SolIrExpressionId id);

/* Builders */

static BinaryenModuleRef module_of(const SolWasmFunction *function) {
    return function->emitter->module;
}

static SolWasmExpr constant(SolWasmFunction *function, int64_t value) {
    return sol_wasm_i64(function->emitter, value);
}

static BinaryenIndex new_local(SolWasmFunction *function) {
    return function->parameter_count + function->local_count++;
}

static SolWasmExpr get(SolWasmFunction *function, BinaryenIndex local) {
    return BinaryenLocalGet(module_of(function), local, I64);
}

static SolWasmExpr set(SolWasmFunction *function, BinaryenIndex local, SolWasmExpr value) {
    return BinaryenLocalSet(module_of(function), local, value);
}

static SolWasmExpr load(SolWasmFunction *function, SolWasmExpr object, size_t slot) {
    return sol_wasm_load(function->emitter, object, slot);
}

static SolWasmExpr store(SolWasmFunction *function, SolWasmExpr object, size_t slot,
    SolWasmExpr value) {
    return sol_wasm_store(function->emitter, object, slot, value);
}

/* Sol Bool (i64 0/1) -> Wasm condition (i32). */
static SolWasmExpr truthy(SolWasmFunction *function, SolWasmExpr boolean) {
    return BinaryenUnary(module_of(function), BinaryenWrapInt64(), boolean);
}

/* Wasm condition (i32 0/1) -> Sol Bool. */
static SolWasmExpr boolean_of(SolWasmFunction *function, SolWasmExpr condition) {
    return BinaryenUnary(module_of(function), BinaryenExtendUInt32(), condition);
}

static SolWasmExpr negated(SolWasmFunction *function, SolWasmExpr condition) {
    return BinaryenUnary(module_of(function), BinaryenEqZInt32(), condition);
}

static SolWasmExpr unsupported(SolWasmFunction *function, SolSpan span, const char *what) {
    return sol_wasm_unsupported(function->emitter, span, what);
}

static SolWasmExpr fail(SolWasmFunction *function, SolInterpreterCode code,
    SolSpan span, const char *message) {
    return sol_wasm_fail(function->emitter, code, span, message);
}

static SolWasmExpr sequence(SolWasmFunction *function, SolWasmExprList *list,
    BinaryenType type) {
    SolWasmExpr block = BinaryenBlock(module_of(function), NULL, list->items,
        (BinaryenIndex)list->count, type);
    sol_wasm_list_free(list);
    return block;
}

static void push(SolWasmFunction *function, SolWasmExprList *list, SolWasmExpr item) {
    (void)sol_wasm_list_push(function->emitter, list, item);
}

static void label(SolWasmFunction *function, const char *prefix, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "%s.%zu", prefix, function->label_count++);
}

/* Locals and types */

static BinaryenIndex local_slot(SolWasmFunction *function, SolIrLocalId local) {
    if (function->local_slots[local] == SOL_WASM_NO_LOCAL) {
        function->local_slots[local] = new_local(function);
    }
    return function->local_slots[local];
}

static SolWasmTypeId concrete(SolWasmFunction *function, SolIrTypeId type, SolSpan span) {
    return sol_wasm_type(function->emitter, &function->env, type, span);
}

static bool is_text(SolWasmFunction *function, SolIrTypeId type, SolSpan span) {
    /* Interning may move the type table, so the id comes first. */
    SolWasmTypeId id = concrete(function, type, span);
    return function->emitter->types[id].kind == SOL_IR_TYPE_TEXT;
}

/* Heap values */

/* `[slot 0][slot 1]...`: a fresh object holding the given values, in order. */
static SolWasmExpr allocate(SolWasmFunction *function, SolWasmExpr *slots, size_t count) {
    BinaryenModuleRef module = module_of(function);
    SolWasmExprList list = {0};
    BinaryenIndex object = new_local(function);
    SolWasmExpr size = constant(function, (int64_t)(8 * count));
    push(function, &list, set(function, object, BinaryenCall(module,
        sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_ALLOC), &size, 1, I64)));
    for (size_t index = 0; index < count; ++index) {
        push(function, &list, store(function, get(function, object), index, slots[index]));
    }
    push(function, &list, get(function, object));
    return sequence(function, &list, I64);
}

/* `[tag][payload...]`; a payload-free value is one shared static object. */
static SolWasmExpr tagged(SolWasmFunction *function, size_t tag, SolWasmExpr *payload,
    size_t count) {
    if (count == 0) {
        return constant(function, (int64_t)sol_wasm_static_tag(function->emitter, tag));
    }
    SolWasmExpr *slots = malloc((count + 1) * sizeof(*slots));
    if (slots == NULL) return sol_wasm_internal_error(function->emitter, "out of memory");
    slots[0] = constant(function, (int64_t)tag);
    memcpy(slots + 1, payload, count * sizeof(*slots));
    SolWasmExpr object = allocate(function, slots, count + 1);
    free(slots);
    return object;
}

/* Lowers the operands of a slice in order; the caller frees the array. */
static SolWasmExpr *lower_operands(SolWasmFunction *function, SolIrSlice operands) {
    const SolIr *ir = function->emitter->ir;
    SolWasmExpr *values = malloc((operands.count + 1) * sizeof(*values));
    if (values == NULL) {
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        values[index] = lower_expression(function, ir->operands[operands.offset + index].value);
    }
    return values;
}

/* Checked arithmetic */

static SolWasmExpr checked_binary(SolWasmFunction *function, SolWasmRuntime routine,
    SolWasmExpr left, SolWasmExpr right, SolSpan span) {
    SolWasmExpr operands[4] = {
        left, right, sol_wasm_offset(function->emitter, span.start),
        sol_wasm_offset(function->emitter, span.end),
    };
    return BinaryenCall(module_of(function),
        sol_wasm_runtime(function->emitter, routine), operands, 4, I64);
}

/* The routine for `+ - * / %` and their compound-assignment forms. */
static bool arithmetic_routine(SolTokenKind operator_kind, SolWasmRuntime *routine) {
    switch (operator_kind) {
        case SOL_TOKEN_PLUS:
        case SOL_TOKEN_PLUS_EQUAL: *routine = SOL_WASM_RUNTIME_ADD; return true;
        case SOL_TOKEN_MINUS:
        case SOL_TOKEN_MINUS_EQUAL: *routine = SOL_WASM_RUNTIME_SUB; return true;
        case SOL_TOKEN_STAR:
        case SOL_TOKEN_STAR_EQUAL: *routine = SOL_WASM_RUNTIME_MUL; return true;
        case SOL_TOKEN_SLASH:
        case SOL_TOKEN_SLASH_EQUAL: *routine = SOL_WASM_RUNTIME_DIV; return true;
        case SOL_TOKEN_PERCENT:
        case SOL_TOKEN_PERCENT_EQUAL: *routine = SOL_WASM_RUNTIME_REM; return true;
        default: return false;
    }
}

static bool comparison_op(SolTokenKind operator_kind, BinaryenOp *op) {
    switch (operator_kind) {
        case SOL_TOKEN_LESS: *op = BinaryenLtSInt64(); return true;
        case SOL_TOKEN_LESS_EQUAL: *op = BinaryenLeSInt64(); return true;
        case SOL_TOKEN_GREATER: *op = BinaryenGtSInt64(); return true;
        case SOL_TOKEN_GREATER_EQUAL: *op = BinaryenGeSInt64(); return true;
        default: return false;
    }
}

/* Places */

static bool is_list(SolWasmFunction *function, SolIrTypeId type, SolSpan span) {
    SolWasmTypeId id = concrete(function, type, span);
    return sol_wasm_type_is_list(function->emitter, id);
}

static bool holds(SolWasmFunction *function, SolIrTypeId type, SolSpan span,
    SolWasmHeld held) {
    SolWasmTypeId id = concrete(function, type, span);
    return sol_wasm_type_holds(function->emitter, id, held);
}

static bool holds_collection(SolWasmFunction *function, SolIrTypeId type, SolSpan span) {
    return holds(function, type, span, SOL_WASM_HELD_COLLECTION);
}

static SolWasmExpr data_call(SolWasmFunction *function, SolWasmRuntime routine,
    SolWasmExpr *operands, size_t count) {
    return sol_wasm_data_call(function->emitter, routine, operands, count);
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

/* The Wasm local holding the token of a Sol local that can write a list or
   map in place, or SOL_WASM_NO_LOCAL for every other local. */
static BinaryenIndex token_slot(SolWasmFunction *function, SolIrLocalId local) {
    const SolIrLocal *entry = &function->emitter->ir->locals[local];
    if (function->token_slots[local] != SOL_WASM_NO_LOCAL) {
        return function->token_slots[local];
    }
    bool writable = (entry->kind == SOL_IR_LOCAL_BINDING && entry->mutable)
        || (entry->kind == SOL_IR_LOCAL_PARAMETER && entry->access == SOL_ACCESS_EXCLUSIVE);
    if (!writable || !holds_collection(function, entry->type, (SolSpan){0, 0})) {
        return SOL_WASM_NO_LOCAL;
    }
    function->token_slots[local] = new_local(function);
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
 * The Wasm local holding that address, or SOL_WASM_NO_LOCAL for every local
 * that is not such a text.
 */
static BinaryenIndex spare_slot(SolWasmFunction *function, SolIrLocalId local) {
    const SolIrLocal *entry = &function->emitter->ir->locals[local];
    if (function->spare_slots[local] != SOL_WASM_NO_LOCAL) {
        return function->spare_slots[local];
    }
    bool writable = (entry->kind == SOL_IR_LOCAL_BINDING && entry->mutable)
        || (entry->kind == SOL_IR_LOCAL_PARAMETER && entry->access == SOL_ACCESS_EXCLUSIVE);
    if (!writable || !is_text(function, entry->type, (SolSpan){0, 0})) {
        return SOL_WASM_NO_LOCAL;
    }
    function->spare_slots[local] = new_local(function);
    return function->spare_slots[local];
}

/*
 * What a local gives up when the value in it may now be held by something
 * else as well, or is replaced by one that may be: a local that has a token
 * takes a new one, under which nothing is its to write yet, and a text local
 * may no longer grow its text where it is.
 */
static SolWasmExpr renew_token(SolWasmFunction *function, SolIrLocalId local) {
    BinaryenIndex token = token_slot(function, local);
    if (token != SOL_WASM_NO_LOCAL) {
        return set(function, token, sol_wasm_fresh_token(function->emitter));
    }
    BinaryenIndex spare = spare_slot(function, local);
    return spare == SOL_WASM_NO_LOCAL ? BinaryenNop(module_of(function))
        : set(function, spare, constant(function, 0));
}

/* The slot a field or tuple projection selects in its base object, or SIZE_MAX. */
static size_t projection_slot(SolWasmFunction *function, const SolIrProjection *projection) {
    const SolIr *ir = function->emitter->ir;
    if (projection->kind == SOL_IR_PROJECTION_TUPLE_FIELD) return projection->ordinal;
    if (projection->kind == SOL_IR_PROJECTION_FIELD) {
        return projection->field
            - ir->definitions[ir->fields[projection->field].owner].fields.offset;
    }
    (void)unsupported(function, projection->span, "this projection");
    return SIZE_MAX;
}

static const SolIrProjection *place_projection(const SolWasmFunction *function,
    const SolIrPlace *place, size_t index) {
    return &function->emitter->ir->projections[place->projections.offset + index];
}

/* The type of what projection `index` of a place reads from. */
static SolIrTypeId projection_base_type(SolWasmFunction *function, const SolIrPlace *place,
    size_t index) {
    const SolIr *ir = function->emitter->ir;
    if (index != 0) return place_projection(function, place, index - 1)->type;
    return place->root_kind == SOL_IR_PLACE_ROOT_LOCAL ? ir->locals[place->local].type
        : ir->expressions[place->temporary].type;
}

static bool place_indexed(const SolWasmFunction *function, const SolIrPlace *place) {
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (place_projection(function, place, index)->kind == SOL_IR_PROJECTION_INDEX) {
            return true;
        }
    }
    return false;
}

/*
 * Evaluates the index expressions of a place, in written order, into locals:
 * `keys[i]` for projection i, or SOL_WASM_NO_LOCAL when it is not an index.
 * The caller frees the array.
 */
static BinaryenIndex *lower_place_keys(SolWasmFunction *function, const SolIrPlace *place,
    SolWasmExprList *list) {
    BinaryenIndex *keys = malloc((place->projections.count + 1) * sizeof(*keys));
    if (keys == NULL) {
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
        return NULL;
    }
    for (size_t index = 0; index < place->projections.count; ++index) {
        const SolIrProjection *projection = place_projection(function, place, index);
        keys[index] = SOL_WASM_NO_LOCAL;
        if (projection->kind != SOL_IR_PROJECTION_INDEX) continue;
        keys[index] = new_local(function);
        push(function, list, set(function, keys[index],
            lower_expression(function, projection->index)));
    }
    return keys;
}

/* The address of the element a list index selects, after its bounds check. */
static SolWasmExpr list_slot(SolWasmFunction *function, SolWasmExpr list,
    SolWasmExpr index, SolSpan span) {
    SolWasmExpr operands[4] = {
        list, index, constant(function, (int64_t)span.start),
        constant(function, (int64_t)span.end),
    };
    return data_call(function, SOL_WASM_RUNTIME_LIST_SLOT, operands, 4);
}

/* The address of the value a map holds for a key; a failure when it holds none. */
static SolWasmExpr map_slot(SolWasmFunction *function, SolWasmTypeId map,
    SolWasmExpr base, SolWasmExpr key, SolSpan span) {
    SolWasmExpr operands[4] = {
        base, key, constant(function, (int64_t)span.start),
        constant(function, (int64_t)span.end),
    };
    return sol_wasm_map_call(function->emitter, map, SOL_WASM_MAP_SLOT, operands, 4);
}

/* What one projection reads from `base`; `key` holds an index's value. */
static SolWasmExpr read_projection(SolWasmFunction *function, const SolIrPlace *place,
    size_t index, SolWasmExpr base, BinaryenIndex key) {
    const SolIrProjection *projection = place_projection(function, place, index);
    /* A distinct or refined value is its underlying value. */
    if (projection->kind == SOL_IR_PROJECTION_VALUE) return base;
    if (projection->kind == SOL_IR_PROJECTION_INDEX) {
        SolWasmTypeId type = concrete(function,
            projection_base_type(function, place, index), projection->span);
        if (sol_wasm_type_is_list(function->emitter, type)) {
            return load(function,
                list_slot(function, base, get(function, key), projection->span), 0);
        }
        return load(function,
            map_slot(function, type, base, get(function, key), projection->span), 0);
    }
    size_t slot = projection_slot(function, projection);
    return slot == SIZE_MAX ? base : load(function, base, slot);
}

/* Reads a place: the root value, then one step per projection. The indexes
   of a place that has any are evaluated first, after a temporary root. */
static SolWasmExpr read_place(SolWasmFunction *function, const SolIrPlace *place) {
    SolWasmExprList list = {0};
    SolWasmExpr value;
    BinaryenIndex *keys = NULL;
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL && place_indexed(function, place)) {
        BinaryenIndex root = new_local(function);
        push(function, &list, set(function, root,
            lower_expression(function, place->temporary)));
        keys = lower_place_keys(function, place, &list);
        value = get(function, root);
    } else if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL) {
        value = lower_expression(function, place->temporary);
    } else {
        if (place_indexed(function, place)) keys = lower_place_keys(function, place, &list);
        value = get(function, local_slot(function, place->local));
    }
    for (size_t index = 0; index < place->projections.count; ++index) {
        value = read_projection(function, place, index, value,
            keys == NULL ? SOL_WASM_NO_LOCAL : keys[index]);
    }
    free(keys);
    if (list.count == 0) return value;
    push(function, &list, value);
    return sequence(function, &list, I64);
}

/* As read_place for a local place whose indexes are already in `keys`. */
static SolWasmExpr read_place_keyed(SolWasmFunction *function, const SolIrPlace *place,
    const BinaryenIndex *keys) {
    SolWasmExpr value = get(function, local_slot(function, place->local));
    for (size_t index = 0; index < place->projections.count; ++index) {
        value = read_projection(function, place, index, value, keys[index]);
    }
    return value;
}

/* How many slots the record or tuple a projection reads from has. */
static size_t projection_base_slots(SolWasmFunction *function, const SolIrPlace *place,
    size_t index) {
    const SolIr *ir = function->emitter->ir;
    const SolIrProjection *projection = place_projection(function, place, index);
    if (projection->kind == SOL_IR_PROJECTION_FIELD) {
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
    const SolIrPlace *place;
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

static bool walk_down(SolWasmFunction *function, PlaceWalk *walk, const SolIrPlace *place,
    const BinaryenIndex *keys, bool insert, SolWasmExprList *list) {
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
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    BinaryenIndex token = token_slot(function, place->local);
    BinaryenIndex value = walk->root;
    for (size_t index = 0; index < depth; ++index) {
        const SolIrProjection *projection = place_projection(function, place, index);
        walk->bases[index] = value;
        walk->parts[index] = value;
        walk->addresses[index] = SOL_WASM_NO_LOCAL;
        SolWasmExpr part;
        if (projection->kind == SOL_IR_PROJECTION_VALUE) continue;
        if (projection->kind == SOL_IR_PROJECTION_INDEX) {
            if (token == SOL_WASM_NO_LOCAL || keys == NULL) {
                push(function, list, sol_wasm_internal_error(function->emitter,
                    "an element is assigned through a local without a token"));
                continue;
            }
            SolWasmTypeId type = concrete(function,
                projection_base_type(function, place, index), projection->span);
            bool map = sol_wasm_type_is_map(function->emitter, type);
            SolWasmExpr own[2] = {get(function, value), get(function, token)};
            walk->bases[index] = new_local(function);
            push(function, list, set(function, walk->bases[index], data_call(function,
                map ? SOL_WASM_RUNTIME_MAP_OWN : SOL_WASM_RUNTIME_LIST_OWN, own, 2)));
            if (map && insert && index + 1 == depth) {
                /* `map[key] = value` gives a key the map lacks an entry. */
                SolWasmExpr entry[3] = {
                    get(function, walk->bases[index]), get(function, token),
                    get(function, keys[index]),
                };
                push(function, list, set(function, walk->bases[index],
                    sol_wasm_map_call(function->emitter, type, SOL_WASM_MAP_INSERT,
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

static void walk_store(SolWasmFunction *function, PlaceWalk *walk, SolWasmExpr value,
    SolWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    const SolIrPlace *place = walk->place;
    BinaryenIndex rebuilt = new_local(function);
    push(function, list, set(function, rebuilt, value));
    for (size_t index = place->projections.count; index != 0; --index) {
        const SolIrProjection *projection = place_projection(function, place, index - 1);
        BinaryenIndex base = walk->bases[index - 1];
        if (projection->kind == SOL_IR_PROJECTION_VALUE) continue;
        if (projection->kind == SOL_IR_PROJECTION_INDEX) {
            if (walk->addresses[index - 1] == SOL_WASM_NO_LOCAL) continue;
            push(function, list, store(function,
                get(function, walk->addresses[index - 1]), 0, get(function, rebuilt)));
            push(function, list, set(function, rebuilt, get(function, base)));
            continue;
        }
        size_t slot = projection_slot(function, projection);
        SolWasmExpr operands[4] = {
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
                sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_WITH_SLOT),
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
static SolWasmExpr assign_place(SolWasmFunction *function, const SolIrPlace *place,
    const BinaryenIndex *keys, bool insert, SolWasmExpr value, SolSpan span) {
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL) {
        return unsupported(function, span, "assignment to a temporary place");
    }
    if (place->projections.count == 0) {
        if (spare_slot(function, place->local) == SOL_WASM_NO_LOCAL) {
            return set(function, local_slot(function, place->local), value);
        }
        /* The text now in the local came from somewhere else. */
        SolWasmExpr children[2] = {
            set(function, local_slot(function, place->local), value),
            renew_token(function, place->local),
        };
        return BinaryenBlock(module_of(function), NULL, children, 2, BinaryenTypeNone());
    }
    SolWasmExprList list = {0};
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
static SolWasmExpr lower_operand(SolWasmFunction *function, SolIrExpressionId id,
    bool looks, const SolIrExpressionId *together, size_t count) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *operand = &ir->expressions[id];
    bool lend = looks && operand->kind == SOL_IR_EXPR_PLACE
        && ir->places[operand->as.place].root_kind == SOL_IR_PLACE_ROOT_LOCAL;
    for (size_t index = 0; lend && index < count; ++index) {
        lend = !sol_ir_expression_assigns(ir, together[index],
            ir->places[operand->as.place].local);
    }
    function->lend = lend;
    SolWasmExpr value = lower_expression(function, id);
    function->lend = false;
    return value;
}

/*
 * Reads a place as a value. A value that can hold a list or map, read out of
 * a local that has a token, may now be kept by someone else: unless the read
 * only lends it, the local takes a new token, so that it copies before it
 * next writes what both now hold. A text read out of a text local likewise.
 */
static SolWasmExpr lower_place(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIrPlace *place = &function->emitter->ir->places[expression->as.place];
    bool lent = function->lend;
    function->lend = false;
    SolWasmExpr value = read_place(function, place);
    if (lent || place->root_kind != SOL_IR_PLACE_ROOT_LOCAL) return value;
    if (token_slot(function, place->local) == SOL_WASM_NO_LOCAL
        ? spare_slot(function, place->local) == SOL_WASM_NO_LOCAL
        : !holds_collection(function, expression->type, expression->span)) return value;
    BinaryenIndex read = new_local(function);
    SolWasmExpr children[3] = {
        set(function, read, value),
        renew_token(function, place->local),
        get(function, read),
    };
    return BinaryenBlock(module_of(function), NULL, children, 3, I64);
}

/* `[a, b]`: a new list that no variable owns yet, with no room to spare. */
static SolWasmExpr lower_collection(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice operands = expression->as.collection.operands;
    if (expression->as.collection.is_map) {
        /* An empty map with room for every entry, then one insertion per
           entry: a key written twice keeps its place and its last value. */
        SolWasmTypeId type = concrete(function, expression->type, expression->span);
        SolWasmExprList list = {0};
        BinaryenIndex map = new_local(function);
        BinaryenIndex key = new_local(function);
        BinaryenIndex value = new_local(function);
        SolWasmExpr size = constant(function,
            (int64_t)(8 * (SOL_WASM_COLLECTION_HEADER + operands.count)));
        push(function, &list, set(function, map, BinaryenCall(module_of(function),
            sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_ALLOC), &size, 1, I64)));
        push(function, &list, store(function, get(function, map),
            SOL_WASM_COLLECTION_OWNER, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            SOL_WASM_COLLECTION_COUNT, constant(function, 0)));
        push(function, &list, store(function, get(function, map),
            SOL_WASM_COLLECTION_CAPACITY, constant(function, (int64_t)(operands.count / 2))));
        for (size_t index = 0; index + 1 < operands.count; index += 2) {
            push(function, &list, set(function, key, lower_expression(function,
                ir->operands[operands.offset + index].value)));
            push(function, &list, set(function, value, lower_expression(function,
                ir->operands[operands.offset + index + 1].value)));
            SolWasmExpr entry[3] = {
                get(function, map), constant(function, 0), get(function, key),
            };
            push(function, &list, set(function, map, sol_wasm_map_call(function->emitter,
                type, SOL_WASM_MAP_INSERT, entry, 3)));
            push(function, &list, store(function,
                map_slot(function, type, get(function, map), get(function, key),
                    expression->span), 0, get(function, value)));
        }
        push(function, &list, get(function, map));
        return sequence(function, &list, I64);
    }
    SolWasmExpr *slots = malloc((operands.count + SOL_WASM_COLLECTION_HEADER)
        * sizeof(*slots));
    if (slots == NULL) return sol_wasm_internal_error(function->emitter, "out of memory");
    slots[SOL_WASM_COLLECTION_OWNER] = constant(function, 0);
    slots[SOL_WASM_COLLECTION_COUNT] = constant(function, (int64_t)operands.count);
    slots[SOL_WASM_COLLECTION_CAPACITY] = constant(function, (int64_t)operands.count);
    for (size_t index = 0; index < operands.count; ++index) {
        slots[SOL_WASM_COLLECTION_HEADER + index] = lower_expression(function,
            ir->operands[operands.offset + index].value);
    }
    SolWasmExpr object = allocate(function, slots,
        operands.count + SOL_WASM_COLLECTION_HEADER);
    free(slots);
    return object;
}

static void lower_pattern(SolWasmFunction *function, SolIrPatternId id,
    BinaryenIndex subject, const char *miss, SolWasmExprList *tests,
    SolWasmExprList *bindings);
static SolWasmExpr leave(SolWasmFunction *function, const SolWasmHandler *boundary,
    const char *target, SolWasmExpr value);

/*
 * A `for` loop or a quantifier. What is gone through is evaluated once, into
 * locals, before the first iteration, which fixes the number of iterations: a
 * list's length, or `end - start` for a range that is not empty. A `for` loop
 * keeps the list it goes through, so the variable it came from copies before
 * the body writes to it. `all` and `any` leave at the first element that
 * decides them.
 */
static SolWasmExpr lower_iteration(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    SolIterationKind kind = expression->as.iteration.kind;
    bool loop_statement = kind == SOL_ITERATION_FOR;
    bool range = expression->as.iteration.range_end != SOL_IR_NONE;
    bool map = false;
    SolWasmExprList list = {0};
    BinaryenIndex source = new_local(function);
    BinaryenIndex limit = new_local(function);
    BinaryenIndex position = new_local(function);
    BinaryenIndex element = new_local(function);
    BinaryenIndex result = new_local(function);
    SolIrExpressionId operands[2] = {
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
            load(function, get(function, source), SOL_WASM_COLLECTION_COUNT)));
        push(function, &list, set(function, position, constant(function, 0)));
    } else {
        map = true;
        push(function, &list, set(function, limit,
            load(function, get(function, source), SOL_WASM_COLLECTION_COUNT)));
        push(function, &list, set(function, position, constant(function, 0)));
    }
    push(function, &list, set(function, result,
        constant(function, kind == SOL_ITERATION_ALL ? 1 : 0)));

    SolWasmLoop loop = {.outer = function->loop, .handler = function->handler};
    char top[24];
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    label(function, "each", top, sizeof(top));
    SolWasmExprList step = {0};
    /* A range compares signed, a position in a list unsigned. */
    push(function, &step, BinaryenBreak(module, loop.break_label,
        BinaryenBinary(module, range ? BinaryenGeSInt64() : BinaryenGeUInt64(),
            get(function, position), get(function, limit)), NULL));
    /* An element is one slot; an entry of a map is two, its key first. */
    SolWasmExpr slots = BinaryenBinary(module, BinaryenAddInt64(), get(function, source),
        BinaryenBinary(module, BinaryenShlInt64(), get(function, position),
            constant(function, map ? 4 : 3)));
    push(function, &step, set(function, element, range ? get(function, position)
        : load(function, slots, SOL_WASM_COLLECTION_HEADER)));
    SolWasmExprList bindings = {0};
    const SolIrPattern *pattern = &ir->patterns[expression->as.iteration.pattern];
    if (map && pattern->kind == SOL_IR_PATTERN_TUPLE && pattern->children.count == 2) {
        /* `(key, value)` names the two parts; no tuple is built. */
        BinaryenIndex value = new_local(function);
        push(function, &step, set(function, value, load(function,
            BinaryenExpressionCopy(slots, module), SOL_WASM_COLLECTION_HEADER + 1)));
        lower_pattern(function, ir->pattern_children[pattern->children.offset].pattern,
            element, loop.break_label, &step, &bindings);
        lower_pattern(function, ir->pattern_children[pattern->children.offset + 1].pattern,
            value, loop.break_label, &step, &bindings);
    } else if (map) {
        push(function, &step, sol_wasm_internal_error(function->emitter,
            "the entries of a map are not named as a pair"));
    } else {
        lower_pattern(function, expression->as.iteration.pattern, element,
            loop.break_label, &step, &bindings);
    }
    for (size_t binding = 0; binding < bindings.count; ++binding) {
        push(function, &step, bindings.items[binding]);
    }
    sol_wasm_list_free(&bindings);
    if (loop_statement) function->loop = &loop;
    SolWasmLoop *outer_loop = function->loop;
    if (!loop_statement) function->loop = NULL;
    SolWasmExpr body = lower_expression(function, expression->as.iteration.body);
    function->loop = loop_statement ? loop.outer : outer_loop;
    if (loop_statement) {
        /* `continue` leaves the body's block and goes on to the next element. */
        SolWasmExpr dropped = BinaryenDrop(module, body);
        push(function, &step, BinaryenBlock(module, loop.continue_label, &dropped, 1,
            BinaryenTypeNone()));
    } else {
        BinaryenIndex value = new_local(function);
        push(function, &step, set(function, value, body));
        if (kind == SOL_ITERATION_SUM) {
            push(function, &step, set(function, result, checked_binary(function,
                SOL_WASM_RUNTIME_ADD, get(function, result), get(function, value),
                expression->span)));
        } else if (kind == SOL_ITERATION_COUNT) {
            push(function, &step, set(function, result, BinaryenBinary(module,
                BinaryenAddInt64(), get(function, result), get(function, value))));
        } else {
            /* The first element that decides the answer ends the iteration. */
            SolWasmExpr decided[2] = {
                set(function, result, constant(function, kind == SOL_ITERATION_ANY ? 1 : 0)),
                BinaryenBreak(module, loop.break_label, NULL, NULL),
            };
            SolWasmExpr holds = truthy(function, get(function, value));
            push(function, &step, BinaryenIf(module,
                kind == SOL_ITERATION_ANY ? holds : negated(function, holds),
                BinaryenBlock(module, NULL, decided, 2, BinaryenTypeUnreachable()), NULL));
        }
    }
    push(function, &step, set(function, position, BinaryenBinary(module,
        BinaryenAddInt64(), get(function, position), constant(function, 1))));
    push(function, &step, BinaryenBreak(module, top, NULL, NULL));
    SolWasmExpr repeat = BinaryenLoop(module, top,
        sequence(function, &step, BinaryenTypeUnreachable()));
    push(function, &list, BinaryenBlock(module, loop.break_label, &repeat, 1,
        BinaryenTypeNone()));
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

static SolWasmExpr lower_unary(SolWasmFunction *function, const SolIrExpression *expression) {
    SolWasmExpr operand = lower_expression(function, expression->as.unary.operand);
    if (expression->as.unary.operator_kind == SOL_TOKEN_BANG) {
        return boolean_of(function,
            BinaryenUnary(module_of(function), BinaryenEqZInt64(), operand));
    }
    SolWasmExpr operands[3] = {
        operand, sol_wasm_offset(function->emitter, expression->span.start),
        sol_wasm_offset(function->emitter, expression->span.end),
    };
    return BinaryenCall(module_of(function),
        sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_NEG), operands, 3, I64);
}

static SolWasmExpr lower_binary(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    SolTokenKind operator_kind = expression->as.binary.operator_kind;
    SolIrExpressionId sides[2] = {expression->as.binary.left, expression->as.binary.right};
    /* Comparisons and the `+` of lists look at their operands and keep
       neither. The `+` of texts can give back an operand: joining with an
       empty text copies nothing. */
    bool joins = operator_kind == SOL_TOKEN_PLUS
        && is_list(function, ir->expressions[sides[0]].type, expression->span);
    BinaryenOp compares;
    bool looks = joins || operator_kind == SOL_TOKEN_EQUAL_EQUAL
        || operator_kind == SOL_TOKEN_BANG_EQUAL || comparison_op(operator_kind, &compares);
    SolWasmExpr left = lower_operand(function, sides[0], looks, sides, 2);
    SolWasmExpr right = lower_operand(function, sides[1], looks, sides, 2);
    if (joins) {
        SolWasmExpr operands[2] = {left, right};
        return data_call(function, SOL_WASM_RUNTIME_LIST_CONCAT, operands, 2);
    }
    /* The right operand is only evaluated when the left one does not decide. */
    if (operator_kind == SOL_TOKEN_AMP_AMP) {
        return BinaryenIf(module, truthy(function, left), right, constant(function, 0));
    }
    if (operator_kind == SOL_TOKEN_PIPE_PIPE) {
        return BinaryenIf(module, truthy(function, left), constant(function, 1), right);
    }
    if (operator_kind != SOL_TOKEN_EQUAL_EQUAL && operator_kind != SOL_TOKEN_BANG_EQUAL
        && is_text(function, ir->expressions[expression->as.binary.left].type,
            expression->span)) {
        return sol_wasm_text_binary(function->emitter, operator_kind, left, right);
    }
    SolWasmRuntime routine;
    if (arithmetic_routine(operator_kind, &routine)) {
        return checked_binary(function, routine, left, right, expression->span);
    }
    BinaryenOp comparison;
    if (comparison_op(operator_kind, &comparison)) {
        return boolean_of(function, BinaryenBinary(module, comparison, left, right));
    }
    if (operator_kind == SOL_TOKEN_EQUAL_EQUAL || operator_kind == SOL_TOKEN_BANG_EQUAL) {
        SolWasmExpr equal = sol_wasm_equal(function->emitter,
            concrete(function, ir->expressions[expression->as.binary.left].type,
                expression->span),
            left, right, expression->span);
        if (operator_kind == SOL_TOKEN_BANG_EQUAL) equal = negated(function, equal);
        return boolean_of(function, equal);
    }
    return unsupported(function, expression->span, "this binary operator");
}

/* The interpreter's call-depth check for a call at `span`; see sol:enter. */
static SolWasmExpr enter(SolWasmFunction *function, SolWasmExpr start, SolWasmExpr end) {
    SolWasmExpr operands[2] = {start, end};
    return BinaryenCall(module_of(function),
        sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_ENTER), operands, 2,
        BinaryenTypeNone());
}

/*
 * Calls a body unit the way invoke() does: arguments first, then the depth
 * check at the call's span, then the body. The check is spliced in after the
 * last argument so no argument has to be spilled to make room for it.
 */
static SolWasmExpr call_body(SolWasmFunction *function, const char *name,
    SolWasmExpr *arguments, size_t count, SolSpan span) {
    BinaryenModuleRef module = module_of(function);
    SolWasmExpr check = enter(function, sol_wasm_offset(function->emitter, span.start),
        sol_wasm_offset(function->emitter, span.end));
    if (count == 0) {
        SolWasmExpr children[2] = {check, BinaryenCall(module, name, NULL, 0, I64)};
        return BinaryenBlock(module, NULL, children, 2, I64);
    }
    BinaryenIndex last = new_local(function);
    SolWasmExpr children[3] = {
        set(function, last, arguments[count - 1]), check, get(function, last),
    };
    arguments[count - 1] = BinaryenBlock(module, NULL, children, 3, I64);
    return BinaryenCall(module, name, arguments, (BinaryenIndex)count, I64);
}

/* Address of the cell the next `inout` argument of this activation uses. */
static size_t reserve_cell(SolWasmFunction *function) {
    if (function->cells == SOL_WASM_NO_LOCAL) function->cells = new_local(function);
    return function->cell_count++;
}

static SolWasmExpr cell_address(SolWasmFunction *function, size_t cell) {
    return BinaryenBinary(module_of(function), BinaryenAddInt64(),
        get(function, function->cells), constant(function, (int64_t)(8 * cell)));
}

/*
 * The operands of a call, lowered in order into `values[leading...]`. An
 * `inout` argument is passed as the address of a cell holding the argument
 * place's current value; `cells` records which operands have one.
 */
typedef struct {
    SolIrSlice operands;
    SolWasmExpr *values;
    size_t *cells;
    /* Total entries in values: leading slots, operands, trailing slots. */
    size_t count;
} CallArguments;

static bool lower_arguments(SolWasmFunction *function, SolIrSlice operands,
    size_t leading, size_t trailing, CallArguments *arguments) {
    const SolIr *ir = function->emitter->ir;
    arguments->operands = operands;
    arguments->count = leading + operands.count + trailing;
    arguments->values = malloc((arguments->count + 1) * sizeof(*arguments->values));
    arguments->cells = malloc((operands.count + 1) * sizeof(*arguments->cells));
    if (arguments->values == NULL || arguments->cells == NULL) {
        free(arguments->values);
        free(arguments->cells);
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    if (arguments->count > function->max_call_operands) {
        function->max_call_operands = arguments->count;
    }
    bool lends[2] = {function->call_lends[0], function->call_lends[1]};
    function->call_lends[0] = function->call_lends[1] = false;
    SolIrExpressionId *together = malloc((operands.count + 1) * sizeof(*together));
    if (together == NULL) {
        free(arguments->values);
        free(arguments->cells);
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
        return false;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        together[index] = ir->operands[operands.offset + index].value;
    }
    for (size_t index = 0; index < operands.count; ++index) {
        const SolIrOperand *operand = &ir->operands[operands.offset + index];
        /* A text argument is lent when the call keeps no text, and any other
           when it keeps no list or map. */
        SolWasmHeld held = is_text(function, ir->expressions[operand->value].type,
            ir->expressions[operand->value].span)
            ? SOL_WASM_HELD_TEXT : SOL_WASM_HELD_COLLECTION;
        SolWasmExpr value = lower_operand(function, operand->value,
            lends[held] && operand->access != SOL_ACCESS_EXCLUSIVE, together, operands.count);
        arguments->cells[index] = SIZE_MAX;
        if (operand->access == SOL_ACCESS_EXCLUSIVE) {
            size_t cell = reserve_cell(function);
            SolWasmExpr children[2] = {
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
static void span_arguments(SolWasmFunction *function, CallArguments *arguments,
    SolSpan span) {
    arguments->values[arguments->count - 2] = sol_wasm_offset(function->emitter, span.start);
    arguments->values[arguments->count - 1] = sol_wasm_offset(function->emitter, span.end);
}

/* Failure: see SOL_WASM_GLOBAL_PENDING. */

static SolWasmExpr leave(SolWasmFunction *function, const SolWasmHandler *boundary,
    const char *target, SolWasmExpr value);

static SolWasmExpr pending(SolWasmFunction *function) {
    function->emitter->failure_used = true;
    return BinaryenGlobalGet(module_of(function), SOL_WASM_GLOBAL_PENDING, I64);
}

static SolWasmExpr set_pending(SolWasmFunction *function, SolWasmExpr tag) {
    function->emitter->failure_used = true;
    return BinaryenGlobalSet(module_of(function), SOL_WASM_GLOBAL_PENDING, tag);
}

static SolWasmExpr is_pending(SolWasmFunction *function) {
    return BinaryenBinary(module_of(function), BinaryenNeInt64(), pending(function),
        constant(function, 0));
}

/* Ends the function with the pending failure, as `return` ends it with a value. */
static SolWasmExpr leave_failed(SolWasmFunction *function) {
    function->fails = true;
    return leave(function, NULL, SOL_WASM_FAILED_LABEL, NULL);
}

/*
 * What follows the call being lowered when it can fail: a failure goes to
 * the `recover` arms of the `try` covering the call, or else ends this
 * function too. It is tested before anything is written back, so a failed
 * call leaves its `inout` arguments as they were.
 */
static void check_call_failure(SolWasmFunction *function, SolWasmExprList *list) {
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
static SolWasmExpr finish_call(SolWasmFunction *function, SolWasmExpr call,
    CallArguments *arguments, SolSpan span) {
    const SolIr *ir = function->emitter->ir;
    SolWasmExprList list = {0};
    BinaryenIndex result = SOL_WASM_NO_LOCAL;
    if (function->call_may_fail) {
        result = new_local(function);
        push(function, &list, set(function, result, call));
        check_call_failure(function, &list);
    }
    for (size_t index = 0; index < arguments->operands.count; ++index) {
        if (arguments->cells[index] == SIZE_MAX) continue;
        if (result == SOL_WASM_NO_LOCAL) {
            result = new_local(function);
            push(function, &list, set(function, result, call));
        }
        const SolIrExpression *actual = &ir->expressions[
            ir->operands[arguments->operands.offset + index].value];
        if (actual->kind != SOL_IR_EXPR_PLACE) {
            push(function, &list, sol_wasm_internal_error(function->emitter,
                "an inout argument is not a place"));
            continue;
        }
        push(function, &list, assign_place(function, &ir->places[actual->as.place], NULL, false,
            load(function, cell_address(function, arguments->cells[index]), 0), span));
    }
    free(arguments->values);
    free(arguments->cells);
    if (result == SOL_WASM_NO_LOCAL) return call;
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/*
 * The implementation method a piece of call-site evidence selects. Evidence
 * forwarded from one of the current function's own type parameters was
 * resolved when this instance was requested.
 */
static SolIrCallableId resolve_evidence(const SolWasmFunction *function,
    const SolIrDispatchEvidence *evidence) {
    if (!evidence->forwarded) return evidence->method;
    /* `Self` in a trait's clauses: the implementation they are checked for. */
    if (evidence->parameter == SOL_IR_NONE) {
        return sol_ir_self_method(function->emitter->ir, function->instance->callable,
            evidence->requirement);
    }
    for (size_t index = 0; index < function->instance->evidence_count; ++index) {
        const SolWasmEvidence *known = &function->instance->evidence[index];
        if (known->binding == evidence->parameter
            && known->requirement == evidence->requirement) return known->method;
    }
    return SOL_IR_NONE;
}

/*
 * The body unit a call to a function names. A generic callee is instantiated
 * for the call's type arguments, made concrete in the caller's environment,
 * together with the trait methods its bounds resolve to.
 */
static const char *callee_unit(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice type_arguments = expression->as.call.type_arguments;
    SolIrSlice evidence = expression->as.call.evidence;
    if (type_arguments.count == 0 && evidence.count == 0) {
        return sol_wasm_unit(function->emitter, SOL_WASM_UNIT_BODY,
            expression->as.call.callable);
    }
    SolWasmTypeId *types = malloc((type_arguments.count + 1) * sizeof(*types));
    SolWasmEvidence *methods = malloc((evidence.count + 1) * sizeof(*methods));
    const char *name = "sol:missing";
    if (types == NULL || methods == NULL) {
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
    } else {
        for (size_t index = 0; index < type_arguments.count; ++index) {
            types[index] = concrete(function, ir->type_ids[type_arguments.offset + index],
                expression->span);
        }
        for (size_t index = 0; index < evidence.count; ++index) {
            const SolIrDispatchEvidence *entry = &ir->evidence[evidence.offset + index];
            methods[index] = (SolWasmEvidence){
                .binding = entry->binding,
                .requirement = entry->requirement,
                .method = resolve_evidence(function, entry),
            };
            if (methods[index].method == SOL_IR_NONE) {
                (void)sol_wasm_internal_error(function->emitter,
                    "forwarded trait evidence has no binding in the calling instance");
            }
        }
        name = sol_wasm_generic_unit(function->emitter, expression->as.call.callable,
            types, type_arguments.count, methods, evidence.count);
    }
    free(types);
    free(methods);
    return name;
}

static SolWasmExpr lower_function_call(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    const SolIrCallable *callee = &ir->callables[expression->as.call.callable];
    if (callee->generic_parameters.count != expression->as.call.type_arguments.count) {
        return sol_wasm_internal_error(function->emitter,
            "a generic call does not supply every type argument");
    }
    if (callee->body == SOL_IR_NONE
        && ir->definitions[callee->owner].intrinsic == SOL_INTRINSIC_NONE) {
        return unsupported(function, expression->span, "a call to a bodyless callable");
    }
    CallArguments arguments;
    if (!lower_arguments(function, expression->as.call.operands, 0, 0, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    SolWasmExpr call = call_body(function, callee_unit(function, expression),
        arguments.values, arguments.count, expression->span);
    return finish_call(function, call, &arguments, expression->span);
}

/*
 * `receiver.method(operands)` on a trait: the implementation is chosen
 * statically from the call's evidence. The receiver is the method's first
 * parameter; an `inout` receiver is passed and written back like any other
 * `inout` argument.
 */
static SolWasmExpr lower_method_call(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrCallableId method = SOL_IR_NONE;
    for (size_t index = 0; index < expression->as.call.evidence.count; ++index) {
        const SolIrDispatchEvidence *candidate
            = &ir->evidence[expression->as.call.evidence.offset + index];
        if (candidate->requirement == expression->as.call.callable) {
            method = resolve_evidence(function, candidate);
            break;
        }
    }
    if (method == SOL_IR_NONE || ir->callables[method].body == SOL_IR_NONE) {
        return sol_wasm_internal_error(function->emitter,
            "a trait method call has no implementation evidence");
    }
    SolWasmExpr receiver = lower_expression(function, expression->as.call.receiver);
    size_t cell = SIZE_MAX;
    if (expression->as.call.receiver_access == SOL_ACCESS_EXCLUSIVE) {
        cell = reserve_cell(function);
        SolWasmExpr children[2] = {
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
    SolWasmExpr call = call_body(function,
        sol_wasm_unit(function->emitter, SOL_WASM_UNIT_BODY, method),
        arguments.values, arguments.count, expression->span);
    if (cell == SIZE_MAX) return finish_call(function, call, &arguments, expression->span);

    /* The receiver is written back before the other inout arguments. */
    const SolIrExpression *place = &ir->expressions[expression->as.call.receiver];
    SolWasmExprList list = {0};
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, call));
    check_call_failure(function, &list);
    push(function, &list, place->kind != SOL_IR_EXPR_PLACE
        ? sol_wasm_internal_error(function->emitter, "an inout receiver is not a place")
        : assign_place(function, &ir->places[place->as.place], NULL, false,
            load(function, cell_address(function, cell), 0), expression->span));
    push(function, &list, get(function, result));
    SolWasmExpr sequenced = sequence(function, &list, I64);
    return finish_call(function, sequenced, &arguments, expression->span);
}

/* Capabilities and function values */

/*
 * A root capability is the handle the host passed to the entry point. A
 * derived one wraps another capability as `[root handle][source capability]`.
 */
static SolWasmExpr capability_root(SolWasmFunction *function, SolWasmExpr capability,
    SolIrDefinitionId definition) {
    return function->emitter->ir->definitions[definition].capability_source == SOL_IR_NONE
        ? capability : load(function, capability, 0);
}

/* Calls a function value `[table index][receiver or 0]` held in a local. */
static SolWasmExpr call_function_value(SolWasmFunction *function, BinaryenIndex value,
    CallArguments *arguments) {
    BinaryenModuleRef module = module_of(function);
    BinaryenType *types = malloc(arguments->count * sizeof(*types));
    if (types == NULL) return sol_wasm_internal_error(function->emitter, "out of memory");
    for (size_t index = 0; index < arguments->count; ++index) {
        types[index] = index + 2 < arguments->count ? I64 : BinaryenTypeInt32();
    }
    SolWasmExpr call = BinaryenCallIndirect(module, SOL_WASM_TABLE,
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
static SolWasmExpr lower_value_call(SolWasmFunction *function,
    const SolIrExpression *expression) {
    CallArguments arguments;
    BinaryenIndex callee = new_local(function);
    SolWasmExpr evaluate = set(function, callee,
        lower_expression(function, expression->as.call.callee));
    if (!lower_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    SolWasmExpr children[2] = {evaluate, load(function, get(function, callee), 1)};
    arguments.values[0] = BinaryenBlock(module_of(function), NULL, children, 2, I64);
    span_arguments(function, &arguments, expression->span);
    return finish_call(function, call_function_value(function, callee, &arguments),
        &arguments, expression->span);
}

/* `receiver.operation(operands)`: straight to the operation's dispatch unit. */
static SolWasmExpr lower_operation_call(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *callee = &ir->expressions[expression->as.call.callee];
    if (callee->kind != SOL_IR_EXPR_BOUND_OPERATION
        || callee->as.operation.callable != expression->as.call.callable) {
        return lower_value_call(function, expression);
    }
    CallArguments arguments;
    SolWasmExpr receiver = lower_expression(function, callee->as.operation.receiver);
    if (!lower_arguments(function, expression->as.call.operands, 1, 2, &arguments)) {
        return BinaryenUnreachable(module_of(function));
    }
    arguments.values[0] = receiver;
    span_arguments(function, &arguments, expression->span);
    SolWasmExpr call = BinaryenCall(module_of(function),
        sol_wasm_unit(function->emitter, SOL_WASM_UNIT_OPERATION,
            expression->as.call.callable),
        arguments.values, (BinaryenIndex)arguments.count, I64);
    return finish_call(function, call, &arguments, expression->span);
}

/* A function used as a value: one shared static object per function. */
static SolWasmExpr lower_definition(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrCallableId callable = ir->definitions[expression->as.definition].callable;
    if (ir->definitions[expression->as.definition].kind != SOL_IR_DEFINITION_FUNCTION
        || ir->callables[callable].generic_parameters.count != 0) {
        return unsupported(function, expression->span, "a generic function used as a value");
    }
    size_t index = sol_wasm_table_index(function->emitter,
        sol_wasm_unit(function->emitter, SOL_WASM_UNIT_VALUE, callable));
    return constant(function,
        (int64_t)sol_wasm_static_function(function->emitter, index));
}

/* `receiver.operation` as a value: the operation's dispatch unit plus its receiver. */
static SolWasmExpr lower_bound_operation(SolWasmFunction *function,
    const SolIrExpression *expression) {
    size_t index = sol_wasm_table_index(function->emitter,
        sol_wasm_unit(function->emitter, SOL_WASM_UNIT_OPERATION,
            expression->as.operation.callable));
    SolWasmExpr slots[2] = {
        constant(function, (int64_t)index),
        lower_expression(function, expression->as.operation.receiver),
    };
    return allocate(function, slots, 2);
}

/* `Wrapper { source }` for a capability that derives from another one. */
static SolWasmExpr lower_capability_wrapper(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    const SolIrDefinition *definition = &ir->definitions[expression->as.record.definition];
    if (expression->as.record.fields.count != 1
        || definition->capability_source == SOL_IR_NONE) {
        return sol_wasm_internal_error(function->emitter,
            "a capability wrapper does not wrap exactly one capability");
    }
    SolIrDefinitionId source_definition
        = ir->types[ir->locals[definition->capability_source].type].definition;
    BinaryenIndex source = new_local(function);
    SolWasmExpr slots[2] = {
        capability_root(function, get(function, source), source_definition),
        get(function, source),
    };
    SolWasmExpr children[2] = {
        set(function, source, lower_expression(function,
            ir->operands[expression->as.record.fields.offset].value)),
        allocate(function, slots, 2),
    };
    return BinaryenBlock(module_of(function), NULL, children, 2, I64);
}

static SolWasmExpr handler_list(SolWasmFunction *function) {
    return BinaryenGlobalGet(module_of(function), SOL_WASM_GLOBAL_HANDLER, I64);
}

static SolWasmExpr set_handler_list(SolWasmFunction *function, SolWasmExpr list) {
    return BinaryenGlobalSet(module_of(function), SOL_WASM_GLOBAL_HANDLER, list);
}

/* Slots of a handler node on the installed-handler list. */
enum { HANDLER_OUTER, HANDLER_SOURCE, HANDLER_ROOT, HANDLER_PROVIDER, HANDLER_DISPATCH };

/*
 * `handle effect<authority> with provider { body }`: for the dynamic extent
 * of the body, calls of the source operation on the authority's root go to
 * the provider's operation instead. The node is pushed on the handler list
 * and popped however the body is left.
 */
static SolWasmExpr lower_handle(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    const SolIrCallable *source = &ir->callables[expression->as.handler.source];
    const SolIrCallable *provider = &ir->callables[expression->as.handler.provider_callable];
    if (source->parameters.count != provider->parameters.count) {
        return unsupported(function, expression->span,
            "a handler whose provider takes different parameters");
    }
    /* A node only ever matches calls of an operation that has its effect. */
    bool effective = false;
    for (size_t index = 0; index < source->effects.count; ++index) {
        effective = effective || strcmp(ir->effects[source->effects.offset + index].name,
            expression->as.handler.effect_name) == 0;
    }
    SolWasmHandler handler = {.outer = function->handler, .saved = new_local(function)};
    SolWasmExpr node[5];
    node[HANDLER_OUTER] = get(function, handler.saved);
    node[HANDLER_SOURCE] = constant(function,
        effective ? (int64_t)expression->as.handler.source : -1);
    node[HANDLER_ROOT] = capability_root(function,
        lower_expression(function, expression->as.handler.authority), source->owner);
    node[HANDLER_PROVIDER] = lower_expression(function, expression->as.handler.provider);
    node[HANDLER_DISPATCH] = constant(function, (int64_t)sol_wasm_table_index(
        function->emitter, sol_wasm_unit(function->emitter, SOL_WASM_UNIT_OPERATION,
            expression->as.handler.provider_callable)));
    SolWasmExprList list = {0};
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, handler.saved, handler_list(function)));
    push(function, &list, set_handler_list(function, allocate(function, node, 5)));
    function->handler = &handler;
    if (++function->handler_depth > function->emitter->handler_nesting) {
        function->emitter->handler_nesting = function->handler_depth;
    }
    push(function, &list, set(function, result,
        lower_expression(function, expression->as.handler.body)));
    --function->handler_depth;
    function->handler = handler.outer;
    push(function, &list, set_handler_list(function, get(function, handler.saved)));
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/*
 * A branch that leaves every handler opened inside `boundary` (NULL: the whole
 * function) first restores the handler list those handlers found.
 */
static SolWasmExpr leave(SolWasmFunction *function, const SolWasmHandler *boundary,
    const char *target, SolWasmExpr value) {
    BinaryenModuleRef module = module_of(function);
    const SolWasmHandler *outermost = NULL;
    for (const SolWasmHandler *handler = function->handler; handler != boundary;
        handler = handler->outer) outermost = handler;
    if (outermost == NULL) return BinaryenBreak(module, target, NULL, value);
    SolWasmExprList list = {0};
    BinaryenIndex carried = SOL_WASM_NO_LOCAL;
    if (value != NULL) {
        /* The value is computed while the handlers are still installed. */
        carried = new_local(function);
        push(function, &list, set(function, carried, value));
    }
    push(function, &list, set_handler_list(function, get(function, outermost->saved)));
    push(function, &list, BinaryenBreak(module, target, NULL,
        value == NULL ? NULL : get(function, carried)));
    return sequence(function, &list, BinaryenTypeUnreachable());
}

static bool refinement_owned(const SolIrObligation *obligation,
    SolIrDefinitionId definition) {
    return obligation->owner_kind == SOL_CONTRACT_OWNER_TYPE
        && obligation->owner == definition;
}

static SolWasmExpr check_predicate(SolWasmFunction *function,
    const SolIrObligation *obligation, SolInterpreterCode code, const char *message) {
    BinaryenModuleRef module = module_of(function);
    return BinaryenIf(module,
        negated(function, truthy(function, lower_expression(function, obligation->predicate))),
        fail(function, code, function->emitter->ir->expressions[obligation->predicate].span,
            message),
        NULL);
}

static void raise_failure(SolWasmFunction *function, SolWasmExprList *list,
    SolIrExpressionId error, SolSpan span);

/*
 * A distinct or refined value is its underlying value. Making a refined one
 * first checks the type's predicate with `self` bound to that value. A
 * predicate that does not hold is a defect, unless `tried` (a construction
 * marked with `try`) and the type names an error: then it fails with that
 * error, as a call whose guard held does.
 */
static SolWasmExpr refined_value(SolWasmFunction *function, SolIrDefinitionId definition,
    SolIrTypeId type, SolSpan span, SolWasmExpr value, bool tried) {
    const SolIr *ir = function->emitter->ir;
    if (ir->definitions[definition].kind != SOL_IR_DEFINITION_REFINED) return value;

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
    SolWasmExprList list = {0};
    BinaryenIndex self = new_local(function);
    push(function, &list, set(function, self, value));
    /* The predicate is written against the refined type's own parameters. */
    SolWasmTypeEnv outer_env = function->env;
    BinaryenIndex outer_self = function->refinement_self;
    function->env = sol_wasm_nominal_env(function->emitter, concrete(function, type, span));
    function->refinement_self = self;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const SolIrObligation *obligation = &ir->obligations[index];
        if (!refinement_owned(obligation, definition)) continue;
        if (!tried || obligation->error == SOL_IR_NONE) {
            push(function, &list, check_predicate(function, obligation,
                SOL_INTERPRETER_REFINEMENT_VIOLATION,
                "refined type predicate was not satisfied"));
            continue;
        }
        SolWasmExpr holds = truthy(function,
            lower_expression(function, obligation->predicate));
        SolWasmExprList raised = {0};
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

static SolWasmExpr lower_distinct_constructor(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    if (expression->as.call.operands.count != 1) {
        return sol_wasm_internal_error(function->emitter,
            "a distinct constructor does not take exactly one operand");
    }
    SolWasmExpr value = lower_expression(function,
        ir->operands[expression->as.call.operands.offset].value);
    return refined_value(function, expression->as.call.definition, expression->type,
        expression->span, value, function->call_may_fail);
}

static SolWasmExpr lower_called(SolWasmFunction *function,
    const SolIrExpression *expression);

/*
 * Whether a call only looks at the arguments it takes by value, as far as
 * the lists and maps in them go, or the texts: nothing it returns, fails
 * with, or writes back through an `inout` argument can hold one, so none
 * outlives the call. Functions have no state of their own to keep one in.
 */
static bool call_lends(SolWasmFunction *function, const SolIrExpression *expression,
    SolWasmHeld held) {
    const SolIr *ir = function->emitter->ir;
    if (expression->as.call.kind == SOL_IR_CALL_ENUM_CONSTRUCTOR
        || expression->as.call.kind == SOL_IR_CALL_DISTINCT_CONSTRUCTOR
        || expression->as.call.effect_parameter != SOL_IR_NONE
        || holds(function, expression->type, expression->span, held)) return false;
    for (size_t index = 0; index < expression->as.call.effects.count; ++index) {
        SolIrTypeId error = ir->effects[expression->as.call.effects.offset + index].error_type;
        if (error != SOL_IR_NONE && holds(function, error, expression->span, held)) {
            return false;
        }
    }
    for (size_t index = 0; index < expression->as.call.operands.count; ++index) {
        const SolIrOperand *operand
            = &ir->operands[expression->as.call.operands.offset + index];
        if (operand->access == SOL_ACCESS_EXCLUSIVE && holds(function,
                ir->expressions[operand->value].type, expression->span, held)) return false;
    }
    return expression->as.call.kind != SOL_IR_CALL_METHOD
        || expression->as.call.receiver_access != SOL_ACCESS_EXCLUSIVE
        || !holds(function, ir->expressions[expression->as.call.receiver].type,
            expression->span, held);
}

static SolWasmExpr lower_call(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolWasmExpr result;
    /* A call can fail when a `try` marks it, when its effect row has a
       `fails<E>`, or when that row is open: an effect-row parameter of the
       enclosing function may stand for one. A `try` covers only this call,
       not the calls among its operands. */
    bool outer_may_fail = function->call_may_fail;
    const char *outer_label = function->call_failure_label;
    function->call_failure_label = function->try_label;
    function->call_may_fail = function->try_call
        || expression->as.call.effect_parameter != SOL_IR_NONE;
    function->try_call = false;
    function->try_label = NULL;
    for (size_t index = 0; index < expression->as.call.effects.count; ++index) {
        function->call_may_fail = function->call_may_fail
            || ir->effects[expression->as.call.effects.offset + index].error_type
                != SOL_IR_NONE;
    }
    bool lends[2] = {
        call_lends(function, expression, SOL_WASM_HELD_COLLECTION),
        call_lends(function, expression, SOL_WASM_HELD_TEXT),
    };
    function->call_lends[SOL_WASM_HELD_COLLECTION] = lends[SOL_WASM_HELD_COLLECTION];
    function->call_lends[SOL_WASM_HELD_TEXT] = lends[SOL_WASM_HELD_TEXT];
    result = lower_called(function, expression);
    function->call_lends[0] = function->call_lends[1] = false;
    function->call_may_fail = outer_may_fail;
    function->call_failure_label = outer_label;
    return result;
}

static SolWasmExpr lower_called(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice operands = expression->as.call.operands;
    SolWasmExpr *values;
    SolWasmExpr result;
    switch (expression->as.call.kind) {
        case SOL_IR_CALL_FUNCTION:
            return lower_function_call(function, expression);
        case SOL_IR_CALL_DISTINCT_CONSTRUCTOR:
            return lower_distinct_constructor(function, expression);
        case SOL_IR_CALL_ENUM_CONSTRUCTOR:
            if ((values = lower_operands(function, operands)) == NULL) break;
            result = tagged(function, expression->as.call.variant
                - ir->definitions[expression->as.call.definition].variants.offset,
                values, operands.count);
            free(values);
            return result;
        case SOL_IR_CALL_METHOD:
            return lower_method_call(function, expression);
        case SOL_IR_CALL_CALLBACK:
            return lower_value_call(function, expression);
        case SOL_IR_CALL_CAPABILITY:
            return lower_operation_call(function, expression);
    }
    return BinaryenUnreachable(module_of(function));
}

/* `base with { ... }`: the base, then the new values in declaration order,
   then a fresh record holding each new value or the base's field. */
static SolWasmExpr lower_record_update(SolWasmFunction *function,
    const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice fields = ir->definitions[expression->as.record.definition].fields;
    SolIrSlice operands = expression->as.record.fields;
    SolWasmExpr *slots = calloc(fields.count + 1, sizeof(*slots));
    if (slots == NULL) return sol_wasm_internal_error(function->emitter, "out of memory");
    SolWasmExprList list = {0};
    BinaryenIndex base = new_local(function);
    push(function, &list, set(function, base,
        lower_expression(function, expression->as.record.base)));
    for (size_t index = 0; index < operands.count; ++index) {
        const SolIrOperand *operand = &ir->operands[operands.offset + index];
        BinaryenIndex value = new_local(function);
        push(function, &list, set(function, value, lower_expression(function, operand->value)));
        slots[operand->formal - fields.offset] = get(function, value);
    }
    for (size_t index = 0; index < fields.count; ++index) {
        if (slots[index] == NULL) slots[index] = load(function, get(function, base), index);
    }
    SolWasmExpr record = allocate(function, slots, fields.count);
    free(slots);
    /* A distinct or refined value is the record it wraps. */
    push(function, &list, expression->as.record.wrapper == SOL_IR_NONE ? record
        : refined_value(function, expression->as.record.wrapper, expression->type,
            expression->span, record, false));
    return sequence(function, &list, I64);
}

static SolWasmExpr lower_record(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    if (ir->definitions[expression->as.record.definition].kind
        == SOL_IR_DEFINITION_CAPABILITY) {
        return lower_capability_wrapper(function, expression);
    }
    if (expression->as.record.base != SOL_IR_NONE) {
        return lower_record_update(function, expression);
    }
    /* Field operands are already in declaration order. */
    SolWasmExpr *values = lower_operands(function, expression->as.record.fields);
    if (values == NULL) return BinaryenUnreachable(module_of(function));
    SolWasmExpr object = allocate(function, values, expression->as.record.fields.count);
    free(values);
    return object;
}

static SolWasmExpr lower_tuple(SolWasmFunction *function, const SolIrExpression *expression) {
    SolWasmExpr *values = lower_operands(function, expression->as.tuple.operands);
    if (values == NULL) return BinaryenUnreachable(module_of(function));
    SolWasmExpr object = allocate(function, values, expression->as.tuple.operands.count);
    free(values);
    return object;
}

static SolWasmExpr lower_if(SolWasmFunction *function, const SolIrExpression *expression) {
    SolWasmExpr condition = lower_expression(function, expression->as.if_expr.condition);
    SolWasmExpr then_branch = lower_expression(function, expression->as.if_expr.then_branch);
    SolWasmExpr else_branch = expression->as.if_expr.else_branch == SOL_IR_NONE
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
static void lower_pattern(SolWasmFunction *function, SolIrPatternId id,
    BinaryenIndex subject, const char *miss, SolWasmExprList *tests,
    SolWasmExprList *bindings) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    const SolIrPattern *pattern = &ir->patterns[id];
    size_t first_slot = 0;
    switch (pattern->kind) {
        case SOL_IR_PATTERN_WILDCARD:
            return;
        case SOL_IR_PATTERN_BINDING:
            push(function, bindings, set(function, local_slot(function, pattern->binding),
                get(function, subject)));
            return;
        case SOL_IR_PATTERN_BOOL:
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(), get(function, subject),
                    constant(function, pattern->boolean ? 1 : 0)), NULL));
            return;
        case SOL_IR_PATTERN_INTEGER:
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(), get(function, subject),
                    constant(function, pattern->integer)), NULL));
            return;
        case SOL_IR_PATTERN_TEXT: {
            SolWasmExpr operands[2] = {
                get(function, subject),
                constant(function, (int64_t)sol_wasm_static_text(function->emitter,
                    pattern->text, strlen(pattern->text))),
            };
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenUnary(module, BinaryenEqZInt32(), BinaryenCall(module,
                    sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_TEXT_EQUAL),
                    operands, 2, BinaryenTypeInt32())), NULL));
            return;
        }
        case SOL_IR_PATTERN_VARIANT: {
            size_t tag = pattern->variant
                - ir->definitions[ir->variants[pattern->variant].owner].variants.offset;
            push(function, tests, BinaryenBreak(module, miss,
                BinaryenBinary(module, BinaryenNeInt64(),
                    load(function, get(function, subject), 0),
                    constant(function, (int64_t)tag)), NULL));
            first_slot = 1;
            break;
        }
        case SOL_IR_PATTERN_RECORD:
        case SOL_IR_PATTERN_TUPLE:
            break;
    }
    for (size_t index = 0; index < pattern->children.count; ++index) {
        const SolIrPatternChild *child = &ir->pattern_children[pattern->children.offset + index];
        size_t slot = child->field != SOL_IR_NONE
            ? child->field - ir->definitions[pattern->definition].fields.offset
            : child->ordinal;
        SolIrPatternKind kind = ir->patterns[child->pattern].kind;
        if (kind == SOL_IR_PATTERN_WILDCARD) continue;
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
static SolWasmExpr lower_match(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    char done[24];
    label(function, "match", done, sizeof(done));
    SolWasmExprList list = {0};
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, subject,
        lower_expression(function, expression->as.match_expr.scrutinee)));
    for (size_t index = 0; index < expression->as.match_expr.arms.count; ++index) {
        const SolIrArm *arm = &ir->arms[ir->arm_ids[
            expression->as.match_expr.arms.offset + index]];
        char miss[24];
        label(function, "arm", miss, sizeof(miss));
        SolWasmExprList tests = {0};
        SolWasmExprList bindings = {0};
        lower_pattern(function, arm->pattern, subject, miss, &tests, &bindings);
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &tests, bindings.items[binding]);
        }
        sol_wasm_list_free(&bindings);
        if (arm->guard != SOL_IR_NONE) {
            push(function, &tests, BinaryenBreak(module, miss,
                negated(function, truthy(function, lower_expression(function, arm->guard))),
                NULL));
        }
        push(function, &tests, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
        SolWasmExpr attempt = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        sol_wasm_list_free(&tests);
        push(function, &list, attempt);
    }
    push(function, &list, fail(function, SOL_INTERPRETER_NO_MATCH, expression->span,
        "match has no runtime arm"));
    SolWasmExpr block = BinaryenBlock(module, done, list.items,
        (BinaryenIndex)list.count, I64);
    sol_wasm_list_free(&list);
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
static SolWasmExpr lower_try(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    SolIrSlice arms = expression->as.try_expr.arms;
    char done[24];
    char caught[24];
    label(function, "try", done, sizeof(done));
    label(function, "caught", caught, sizeof(caught));
    SolIrArmId success = expression->as.try_expr.success;
    function->try_call = true;
    function->try_label = arms.count == 0 ? NULL : caught;
    SolWasmExpr call = lower_expression(function, expression->as.try_expr.call);
    function->try_call = false;
    function->try_label = NULL;
    if (arms.count == 0) return call;

    SolWasmExprList list = {0};
    SolWasmExpr returned;
    if (success == SOL_IR_NONE) {
        returned = BinaryenBreak(module, done, NULL, call);
    } else {
        /* The arm for the call's result: its pattern binds the value or
           ignores it, and its body is the value of the expression. A failure
           of the call has already branched to `caught`. */
        const SolIrArm *arm = &ir->arms[success];
        SolWasmExprList taken = {0};
        SolWasmExprList bindings = {0};
        BinaryenIndex value = new_local(function);
        push(function, &taken, set(function, value, call));
        lower_pattern(function, arm->pattern, value, caught, &taken, &bindings);
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &taken, bindings.items[binding]);
        }
        sol_wasm_list_free(&bindings);
        push(function, &taken, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
        returned = sequence(function, &taken, BinaryenTypeUnreachable());
    }
    push(function, &list, BinaryenBlock(module, caught, &returned, 1, BinaryenTypeNone()));
    BinaryenIndex tag = new_local(function);
    BinaryenIndex subject = new_local(function);
    push(function, &list, set(function, tag, pending(function)));
    push(function, &list, set(function, subject,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_VALUE, I64)));
    push(function, &list, set_pending(function, constant(function, 0)));
    for (size_t index = 0; index < arms.count; ++index) {
        if (ir->arm_ids[arms.offset + index] == success) continue;
        const SolIrArm *arm = &ir->arms[ir->arm_ids[arms.offset + index]];
        const SolIrPattern *pattern = &ir->patterns[arm->pattern];
        char miss[24];
        label(function, "arm", miss, sizeof(miss));
        SolWasmExprList tests = {0};
        SolWasmExprList bindings = {0};
        push(function, &tests, BinaryenBreak(module, miss,
            BinaryenBinary(module, BinaryenNeInt64(), get(function, tag),
                constant(function, sol_wasm_error_tag(function->emitter,
                    concrete(function, pattern->type, pattern->span)))), NULL));
        lower_pattern(function, arm->pattern, subject, miss, &tests, &bindings);
        for (size_t binding = 0; binding < bindings.count; ++binding) {
            push(function, &tests, bindings.items[binding]);
        }
        sol_wasm_list_free(&bindings);
        if (arm->guard != SOL_IR_NONE) {
            push(function, &tests, BinaryenBreak(module, miss,
                negated(function, truthy(function, lower_expression(function, arm->guard))),
                NULL));
        }
        push(function, &tests, BinaryenBreak(module, done, NULL,
            lower_expression(function, arm->body)));
        SolWasmExpr attempt = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        sol_wasm_list_free(&tests);
        push(function, &list, attempt);
    }
    push(function, &list, set_pending(function, get(function, tag)));
    push(function, &list, leave_failed(function));
    SolWasmExpr block = BinaryenBlock(module, done, list.items,
        (BinaryenIndex)list.count, I64);
    sol_wasm_list_free(&list);
    return block;
}

/* Makes the value of the expression `error` the pending failure, raised at
   `span`. What leaves the function afterwards is the caller's to add. */
static void raise_failure(SolWasmFunction *function, SolWasmExprList *list,
    SolIrExpressionId error, SolSpan span) {
    BinaryenModuleRef module = module_of(function);
    SolWasmEmitter *emitter = function->emitter;
    BinaryenIndex value = new_local(function);
    /* Evaluating the error may itself raise and recover from failures. */
    push(function, list, set(function, value, lower_expression(function, error)));
    push(function, list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_PENDING_VALUE,
        get(function, value)));
    push(function, list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_PENDING_START,
        sol_wasm_offset(emitter, span.start)));
    push(function, list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_PENDING_END,
        sol_wasm_offset(emitter, span.end)));
    push(function, list, set_pending(function, constant(function,
        sol_wasm_error_tag(emitter, concrete(function,
            emitter->ir->expressions[error].type, span)))));
}

/* `fail error`: makes the error the pending failure and ends the function. */
static SolWasmExpr lower_fail(SolWasmFunction *function, const SolIrStatement *statement) {
    SolWasmExprList list = {0};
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
static void check_loop_invariants(SolWasmFunction *function, const SolIrStatement *statement,
    SolWasmExprList *list) {
    const SolIr *ir = function->emitter->ir;
    for (size_t index = 0; index < statement->loop_obligations.count; ++index) {
        const SolIrLoopObligation *obligation
            = &ir->loop_obligations[statement->loop_obligations.offset + index];
        if (obligation->kind != SOL_LOOP_OBLIGATION_INVARIANT_ENTRY) continue;
        push(function, list, BinaryenIf(module_of(function),
            negated(function, truthy(function, lower_expression(function, obligation->expression))),
            fail(function, SOL_INTERPRETER_LOOP_INVARIANT_VIOLATION, obligation->span,
                "loop invariant was not satisfied"),
            NULL));
    }
}

static void check_loop_measure(SolWasmFunction *function, const SolIrStatement *statement,
    BinaryenIndex previous, BinaryenIndex begun, SolWasmExprList *list) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    for (size_t index = 0; index < statement->loop_obligations.count; ++index) {
        const SolIrLoopObligation *obligation
            = &ir->loop_obligations[statement->loop_obligations.offset + index];
        if (obligation->kind != SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE) continue;
        BinaryenIndex measure = new_local(function);
        push(function, list, set(function, measure,
            lower_expression(function, obligation->expression)));
        SolWasmExpr again = BinaryenUnary(module, BinaryenEqZInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, begun)));
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenAndInt32(), again,
                BinaryenBinary(module, BinaryenLtSInt64(), get(function, previous),
                    constant(function, 0))),
            fail(function, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION, obligation->span,
                "decreases measure was negative"),
            NULL));
        again = BinaryenUnary(module, BinaryenEqZInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, begun)));
        push(function, list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenAndInt32(), again,
                BinaryenBinary(module, BinaryenGeSInt64(), get(function, measure),
                    get(function, previous))),
            fail(function, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION, obligation->span,
                "decreases measure did not get smaller"),
            NULL));
        push(function, list, set(function, previous, get(function, measure)));
        push(function, list, set(function, begun, constant(function, 1)));
    }
}

static SolWasmExpr lower_loop(SolWasmFunction *function, const SolIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    SolWasmLoop loop = {.outer = function->loop, .handler = function->handler};
    label(function, "break", loop.break_label, sizeof(loop.break_label));
    label(function, "continue", loop.continue_label, sizeof(loop.continue_label));
    BinaryenIndex previous = new_local(function);
    BinaryenIndex begun = new_local(function);
    function->loop = &loop;
    SolWasmExprList body = {0};
    check_loop_invariants(function, statement, &body);
    /* `break`/`continue` inside the condition target this loop too. */
    if (statement->kind == SOL_IR_STATEMENT_WHILE) {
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
    SolWasmExpr parts[2] = {
        set(function, begun, constant(function, 0)),
        BinaryenLoop(module, loop.continue_label, sequence(function, &body, BinaryenTypeNone())),
    };
    SolWasmExpr inside = BinaryenBlock(module, NULL, parts, 2, BinaryenTypeNone());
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
static void lower_append(SolWasmFunction *function, const SolIrStatement *statement,
    const SolIrPlace *place, const BinaryenIndex *keys, SolWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex token = token_slot(function, place->local);
    if (token == SOL_WASM_NO_LOCAL) {
        push(function, list, sol_wasm_internal_error(function->emitter,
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
    push(function, list, set(function, marker, sol_wasm_fresh_token(function->emitter)));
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
    SolWasmExpr append[3] = {
        get(function, walk.current), get(function, token), get(function, more),
    };
    SolWasmExpr concat[2] = {get(function, before), get(function, more)};
    push(function, list, set(function, result, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(),
            BinaryenUnary(module, BinaryenEqZInt64(), get(function, kept)),
            BinaryenBinary(module, BinaryenEqInt64(), get(function, walk.current),
                get(function, before))),
        data_call(function, SOL_WASM_RUNTIME_LIST_APPEND, append, 3),
        data_call(function, SOL_WASM_RUNTIME_LIST_CONCAT, concat, 2))));
    walk_store(function, &walk, get(function, result), list);
}

/*
 * `name += more` for a text local. The text is read before the right-hand
 * side runs. If that can assign to the local, nothing is done in place, here
 * or in there: the text read must stay as it was. Otherwise whatever in the
 * right-hand side reads the text to keep it takes the room away, and the
 * routine then builds a new text.
 */
static void lower_text_append(SolWasmFunction *function, const SolIrStatement *statement,
    const SolIrPlace *place, SolWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex spare = spare_slot(function, place->local);
    BinaryenIndex slot = local_slot(function, place->local);
    BinaryenIndex current = new_local(function);
    push(function, list, set(function, current, get(function, slot)));
    if (sol_ir_expression_assigns(function->emitter->ir, statement->expression,
            place->local)) {
        push(function, list, renew_token(function, place->local));
        push(function, list, assign_place(function, place, NULL, false,
            sol_wasm_text_binary(function->emitter, statement->operator_kind,
                get(function, current), lower_expression(function, statement->expression)),
            statement->span));
        return;
    }
    BinaryenIndex more = new_local(function);
    push(function, list, set(function, more,
        lower_expression(function, statement->expression)));
    SolWasmExpr operands[3] = {
        get(function, current), get(function, more), get(function, spare),
    };
    push(function, list, set(function, slot,
        data_call(function, SOL_WASM_RUNTIME_TEXT_APPEND, operands, 3)));
    push(function, list, set(function, spare,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_SPARE, I64)));
}

/*
 * `place = value` and `place op= value`. The indexes of the place are
 * evaluated first, then the right-hand side, and only then is the place
 * walked and written; a compound assignment reads the place in between.
 */
static SolWasmExpr lower_assignment(SolWasmFunction *function,
    const SolIrStatement *statement) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *target = &ir->expressions[statement->target];
    const SolIrPlace *place = &ir->places[target->as.place];
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL) {
        return unsupported(function, statement->span, "assignment to a temporary place");
    }
    SolWasmExprList list = {0};
    BinaryenIndex *keys = lower_place_keys(function, place, &list);
    if (keys == NULL) return sequence(function, &list, BinaryenTypeNone());
    SolWasmRuntime routine;
    if (statement->operator_kind == SOL_TOKEN_EQUAL) {
        push(function, &list, assign_place(function, place, keys, true,
            lower_expression(function, statement->expression), statement->span));
    } else if (!arithmetic_routine(statement->operator_kind, &routine)) {
        push(function, &list,
            unsupported(function, statement->span, "this assignment operator"));
    } else if (is_list(function, target->type, statement->span)) {
        lower_append(function, statement, place, keys, &list);
    } else if (statement->operator_kind == SOL_TOKEN_PLUS_EQUAL
        && place->projections.count == 0
        && spare_slot(function, place->local) != SOL_WASM_NO_LOCAL) {
        lower_text_append(function, statement, place, &list);
    } else {
        /* The target is read before the right-hand side runs. */
        BinaryenIndex current = new_local(function);
        push(function, &list, set(function, current,
            read_place_keyed(function, place, keys)));
        SolWasmExpr value = lower_expression(function, statement->expression);
        push(function, &list, assign_place(function, place, keys, false,
            is_text(function, target->type, statement->span)
                ? sol_wasm_text_binary(function->emitter, statement->operator_kind,
                    get(function, current), value)
                : checked_binary(function, routine, get(function, current), value,
                    statement->span),
            statement->span));
    }
    free(keys);
    return sequence(function, &list, BinaryenTypeNone());
}

static SolWasmExpr lower_statement(SolWasmFunction *function,
    const SolIrStatement *statement) {
    BinaryenModuleRef module = module_of(function);
    switch (statement->kind) {
        case SOL_IR_STATEMENT_LET: {
            /* A `var` that can hold a list or map starts with a token of
               its own, under which nothing is its to write yet, and a text
               `var` with no room to grow its text. */
            SolWasmExpr children[2] = {
                set(function, local_slot(function, statement->local),
                    lower_expression(function, statement->expression)),
                renew_token(function, statement->local),
            };
            return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
        }
        case SOL_IR_STATEMENT_FOR:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_ASSIGNMENT:
            return lower_assignment(function, statement);
        case SOL_IR_STATEMENT_RETURN:
            return leave(function, NULL, SOL_WASM_RETURN_LABEL,
                statement->expression == SOL_IR_NONE ? constant(function, 0)
                    : lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_EXPRESSION:
            return BinaryenDrop(module, lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_LOOP:
        case SOL_IR_STATEMENT_WHILE:
            return lower_loop(function, statement);
        case SOL_IR_STATEMENT_BREAK:
        case SOL_IR_STATEMENT_CONTINUE:
            if (function->loop == NULL) {
                return sol_wasm_internal_error(function->emitter,
                    "break or continue outside a loop");
            }
            return leave(function, function->loop->handler,
                statement->kind == SOL_IR_STATEMENT_BREAK
                    ? function->loop->break_label : function->loop->continue_label, NULL);
        case SOL_IR_STATEMENT_FAIL:
            return lower_fail(function, statement);
        case SOL_IR_STATEMENT_PANIC:
            return sol_wasm_fail_text(function->emitter, SOL_INTERPRETER_PANIC,
                statement->span, lower_expression(function, statement->expression));
        case SOL_IR_STATEMENT_UNREACHABLE:
            return fail(function, SOL_INTERPRETER_REACHED_UNREACHABLE, statement->span,
                "execution reached an unreachable statement");
        case SOL_IR_STATEMENT_REQUIRE: {
            /* A fallback that completes instead of leaving is itself a failure. */
            SolWasmExpr fallback[2] = {
                BinaryenDrop(module, lower_expression(function, statement->expression)),
                fail(function, SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED, statement->span,
                    "require fallback returned a value instead of terminating"),
            };
            return BinaryenIf(module,
                negated(function,
                    truthy(function, lower_expression(function, statement->condition))),
                BinaryenBlock(module, NULL, fallback, 2, BinaryenTypeUnreachable()), NULL);
        }
    }
    return sol_wasm_internal_error(function->emitter, "unknown statement kind");
}

static bool statement_yields_value(const SolIrStatement *statement) {
    return statement->kind == SOL_IR_STATEMENT_EXPRESSION;
}

/* A block's value is that of its final expression statement, else unit. */
static SolWasmExpr lower_block(SolWasmFunction *function, const SolIrExpression *expression) {
    const SolIr *ir = function->emitter->ir;
    SolIrSlice statements = expression->as.block.statements;
    SolWasmExprList list = {0};
    SolWasmExpr value = NULL;
    for (size_t index = 0; index < statements.count; ++index) {
        const SolIrStatement *statement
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

static SolWasmExpr lower_expression(SolWasmFunction *function, SolIrExpressionId id) {
    const SolIr *ir = function->emitter->ir;
    const SolIrExpression *expression = &ir->expressions[id];
    if (++function->expression_depth > function->max_expression_depth) {
        function->max_expression_depth = function->expression_depth;
    }
    SolWasmExpr result;
    switch (expression->kind) {
        case SOL_IR_EXPR_INTEGER:
            result = constant(function, expression->as.integer);
            break;
        case SOL_IR_EXPR_BOOL:
            result = constant(function, expression->as.boolean ? 1 : 0);
            break;
        case SOL_IR_EXPR_UNIT:
            result = constant(function, 0);
            break;
        case SOL_IR_EXPR_STRING:
            result = constant(function, (int64_t)sol_wasm_static_text(function->emitter,
                expression->as.string, strlen(expression->as.string)));
            break;
        case SOL_IR_EXPR_PLACE:
            result = lower_place(function, expression);
            break;
        case SOL_IR_EXPR_COLLECTION:
            result = lower_collection(function, expression);
            break;
        case SOL_IR_EXPR_ITERATION:
            result = lower_iteration(function, expression);
            break;
        case SOL_IR_EXPR_UNARY: result = lower_unary(function, expression); break;
        case SOL_IR_EXPR_BINARY: result = lower_binary(function, expression); break;
        case SOL_IR_EXPR_CALL: result = lower_call(function, expression); break;
        case SOL_IR_EXPR_RECORD: result = lower_record(function, expression); break;
        case SOL_IR_EXPR_TUPLE: result = lower_tuple(function, expression); break;
        case SOL_IR_EXPR_VARIANT:
            result = tagged(function, expression->as.variant.variant
                - ir->definitions[ir->variants[expression->as.variant.variant].owner]
                    .variants.offset, NULL, 0);
            break;
        case SOL_IR_EXPR_IF: result = lower_if(function, expression); break;
        case SOL_IR_EXPR_MATCH: result = lower_match(function, expression); break;
        case SOL_IR_EXPR_TRY: result = lower_try(function, expression); break;
        case SOL_IR_EXPR_BLOCK: result = lower_block(function, expression); break;
        case SOL_IR_EXPR_RESULT:
            result = function->contract_result == SOL_WASM_NO_LOCAL
                ? sol_wasm_internal_error(function->emitter,
                    "`result` used outside an ensures clause")
                : get(function, function->contract_result);
            break;
        case SOL_IR_EXPR_SNAPSHOT_READ:
            result = function->snapshot_slots[expression->as.snapshot] == SOL_WASM_NO_LOCAL
                ? sol_wasm_internal_error(function->emitter,
                    "`old` snapshot read before it was captured")
                : get(function, function->snapshot_slots[expression->as.snapshot]);
            break;
        case SOL_IR_EXPR_REFINEMENT_SELF:
            result = function->refinement_self == SOL_WASM_NO_LOCAL
                ? sol_wasm_internal_error(function->emitter,
                    "`self` used outside a refinement predicate")
                : get(function, function->refinement_self);
            break;
        case SOL_IR_EXPR_HANDLE: result = lower_handle(function, expression); break;
        case SOL_IR_EXPR_DEFINITION: result = lower_definition(function, expression); break;
        case SOL_IR_EXPR_BOUND_OPERATION:
            result = lower_bound_operation(function, expression);
            break;
        case SOL_IR_EXPR_COMPILE_TIME_HEAD:
        default:
            result = sol_wasm_internal_error(function->emitter,
                "a compile-time expression reached code generation");
            break;
    }
    --function->expression_depth;
    return result;
}

/* Contracts and the function frame */

/* The index-th obligation a call to this function checks, in checking order. */
static const SolIrObligation *contract_at(const SolWasmFunction *function, size_t index) {
    const SolIr *ir = function->emitter->ir;
    return &ir->obligations[ir->obligation_ids[
        ir->callables[function->instance->callable].contracts.offset + index]];
}

static size_t contract_count(const SolWasmFunction *function) {
    return function->emitter->ir->callables[function->instance->callable].contracts.count;
}

static bool owns_ensures(const SolWasmFunction *function) {
    for (size_t index = 0; index < contract_count(function); ++index) {
        if (contract_at(function, index)->kind == SOL_CONTRACT_ENSURES) return true;
    }
    return false;
}

/*
 * A trait method's clauses read the trait method's own parameters: checked
 * for an implementation method, they read the method's receiver and
 * parameters by position, wherever those are held at this point.
 */
static void alias_requirement_inputs(SolWasmFunction *function) {
    const SolIr *ir = function->emitter->ir;
    const SolIrCallable *callable = function->callable;
    if (callable->requirement == SOL_IR_NONE) return;
    const SolIrCallable *requirement = &ir->callables[callable->requirement];
    if (callable->receiver != SOL_IR_NONE && requirement->receiver != SOL_IR_NONE) {
        function->local_slots[requirement->receiver] = function->local_slots[callable->receiver];
    }
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        function->local_slots[ir->roots[requirement->parameters.offset + index]]
            = function->local_slots[ir->roots[callable->parameters.offset + index]];
    }
}

/* One ensures clause, with `result` naming what the callable returned. */
static SolWasmExpr check_ensures(SolWasmFunction *function,
    const SolIrObligation *obligation, BinaryenIndex result) {
    function->contract_result = obligation->result_available ? result : SOL_WASM_NO_LOCAL;
    return check_predicate(function, obligation, SOL_INTERPRETER_ENSURE_VIOLATION,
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
static void lower_preconditions(SolWasmFunction *function, SolWasmExprList *list,
    bool body) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    alias_requirement_inputs(function);
    for (size_t index = 0; index < contract_count(function); ++index) {
        const SolIrObligation *obligation = contract_at(function, index);
        if (obligation->kind == SOL_CONTRACT_REQUIRES) {
            push(function, list, check_predicate(function, obligation,
                SOL_INTERPRETER_REQUIRE_VIOLATION, "requires contract was not satisfied"));
        }
    }
    for (size_t index = 0; index < contract_count(function); ++index) {
        const SolIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != SOL_CONTRACT_FAILS || obligation->error == SOL_IR_NONE) continue;
        SolWasmExpr condition = truthy(function,
            lower_expression(function, obligation->predicate));
        SolWasmExprList raised = {0};
        raise_failure(function, &raised, obligation->error, obligation->span);
        if (body) function->guarded = true;
        push(function, &raised, body
            ? BinaryenBreak(module, SOL_WASM_GUARDED_LABEL, NULL, NULL)
            : BinaryenReturn(module, constant(function, 0)));
        push(function, list, BinaryenIf(module, condition,
            sequence(function, &raised, BinaryenTypeUnreachable()), NULL));
    }
    for (size_t clause = 0; clause < contract_count(function); ++clause) {
        const SolIrObligation *obligation = contract_at(function, clause);
        if (obligation->kind != SOL_CONTRACT_ENSURES) continue;
        for (size_t entry = 0; entry < obligation->snapshots.count; ++entry) {
            size_t index = obligation->snapshots.offset + entry;
            SolWasmExpr value = lower_expression(function, ir->snapshots[index].operand);
            function->snapshot_slots[index] = new_local(function);
            push(function, list, set(function, function->snapshot_slots[index], value));
        }
    }
}

/* ensures, on every normal return. */
static void lower_postconditions(SolWasmFunction *function, SolWasmExprList *list,
    BinaryenIndex result) {
    alias_requirement_inputs(function);
    for (size_t index = 0; index < contract_count(function); ++index) {
        const SolIrObligation *obligation = contract_at(function, index);
        if (obligation->kind == SOL_CONTRACT_ENSURES) {
            push(function, list, check_ensures(function, obligation, result));
        }
    }
    function->contract_result = SOL_WASM_NO_LOCAL;
}

/*
 * The body of the callable failed: when the callable has a `fails` clause,
 * the pending error must match one of its error patterns, the lines without
 * `when`. The names a pattern binds are never read. A guard's own failure
 * does not come here.
 */
static void lower_failure_conditions(SolWasmFunction *function, SolWasmExprList *list) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    BinaryenIndex matched = SOL_WASM_NO_LOCAL;
    BinaryenIndex subject = SOL_WASM_NO_LOCAL;
    bool described = false;
    for (size_t index = 0; index < contract_count(function); ++index) {
        const SolIrObligation *obligation = contract_at(function, index);
        if (obligation->kind != SOL_CONTRACT_FAILS) continue;
        described = true;
        if (obligation->error != SOL_IR_NONE) continue;
        if (obligation->pattern >= ir->pattern_count) {
            push(function, list, sol_wasm_internal_error(function->emitter,
                "a fails line has neither an error nor a pattern"));
            continue;
        }
        if (matched == SOL_WASM_NO_LOCAL) {
            matched = new_local(function);
            subject = new_local(function);
            push(function, list, set(function, matched, constant(function, 0)));
            push(function, list, set(function, subject,
                BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_VALUE, I64)));
        }
        const SolIrPattern *pattern = &ir->patterns[obligation->pattern];
        char miss[24];
        label(function, "line", miss, sizeof(miss));
        SolWasmExprList tests = {0};
        SolWasmExprList bindings = {0};
        push(function, &tests, BinaryenBreak(module, miss,
            BinaryenBinary(module, BinaryenNeInt64(), pending(function),
                constant(function, sol_wasm_error_tag(function->emitter,
                    concrete(function, pattern->type, pattern->span)))), NULL));
        lower_pattern(function, obligation->pattern, subject, miss, &tests, &bindings);
        sol_wasm_list_free(&bindings);
        push(function, &tests, set(function, matched, constant(function, 1)));
        SolWasmExpr line = BinaryenBlock(module, miss, tests.items,
            (BinaryenIndex)tests.count, BinaryenTypeNone());
        sol_wasm_list_free(&tests);
        push(function, list, line);
    }
    if (!described) return;
    /* With only guards in the clause the body may not fail at all. */
    push(function, list, BinaryenIf(module,
        matched == SOL_WASM_NO_LOCAL ? sol_wasm_i32(function->emitter, 1)
            : negated(function, truthy(function, get(function, matched))),
        sol_wasm_fail_at(function->emitter, SOL_INTERPRETER_FAILS_VIOLATION,
            BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32()),
            BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32()),
            "fails contract was not satisfied: the function failed with an error "
            "that no line of its fails clause allows"),
        NULL));
}

/*
 * The values a callable receives, numbered as its Wasm parameters are: the
 * receiver first when it has one, then its declared parameters.
 */
static size_t input_count(const SolWasmFunction *function) {
    return function->first_parameter + function->callable->parameters.count;
}

static SolIrLocalId input_local(const SolWasmFunction *function, size_t index) {
    if (index < function->first_parameter) return function->callable->receiver;
    return function->emitter->ir->roots[function->callable->parameters.offset
        + index - function->first_parameter];
}

/* Whether the input is `inout`: passed as a cell address, written back on return. */
static bool input_exclusive(const SolWasmFunction *function, size_t index) {
    if (index < function->first_parameter) {
        return function->callable->receiver != SOL_IR_NONE
            && function->callable->receiver_access == SOL_ACCESS_EXCLUSIVE;
    }
    return function->emitter->ir->locals[input_local(function, index)].access
        == SOL_ACCESS_EXCLUSIVE;
}

static BinaryenIndex parameter_index(const SolWasmFunction *function, size_t index) {
    return function->first_parameter + (BinaryenIndex)index;
}

/*
 * Binds what a callable's contracts and body read besides its plain
 * parameters: the capability a derived capability's operation wraps, and a
 * local copy of each `inout` parameter (which arrives as a cell address).
 */
static void bind_frame(SolWasmFunction *function, SolWasmExprList *list) {
    const SolIrCallable *callable = function->callable;
    if (callable->capability_source != SOL_IR_NONE) {
        push(function, list, set(function, local_slot(function, callable->capability_source),
            load(function, get(function, 0), 1)));
    }
    for (size_t index = 0; index < input_count(function); ++index) {
        if (!input_exclusive(function, index)) continue;
        SolIrLocalId local = input_local(function, index);
        function->local_slots[local] = new_local(function);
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
static SolWasmExpr leave_depth(SolWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    return BinaryenGlobalSet(module, SOL_WASM_GLOBAL_DEPTH,
        BinaryenBinary(module, BinaryenSubInt64(),
            BinaryenGlobalGet(module, SOL_WASM_GLOBAL_DEPTH, I64), constant(function, 1)));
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

static SolWasmExpr set_measure(SolWasmFunction *function, SolWasmExpr cycle,
    SolWasmExpr measure) {
    BinaryenModuleRef module = module_of(function);
    SolWasmExpr children[2] = {
        BinaryenGlobalSet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE, cycle),
        measure == NULL ? BinaryenNop(module)
            : BinaryenGlobalSet(module, SOL_WASM_GLOBAL_MEASURE, measure),
    };
    return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
}

static CallerMeasure enter_measure(SolWasmFunction *function, SolWasmExprList *list) {
    BinaryenModuleRef module = module_of(function);
    CallerMeasure caller = {.cycle = new_local(function), .measure = new_local(function)};
    push(function, list, set(function, caller.cycle,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE, I64)));
    push(function, list, set(function, caller.measure,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_MEASURE, I64)));
    push(function, list, set_measure(function, constant(function, 0), NULL));
    return caller;
}

static SolWasmExpr restore_measure(SolWasmFunction *function, CallerMeasure caller) {
    return set_measure(function, get(function, caller.cycle), get(function, caller.measure));
}

/* Checks the callable's measure; true when the body runs with it. */
static bool check_recursion_measure(SolWasmFunction *function, CallerMeasure caller,
    SolWasmExprList *list) {
    const SolIr *ir = function->emitter->ir;
    BinaryenModuleRef module = module_of(function);
    const SolIrObligation *obligation = sol_ir_callable_measure(ir, function->instance->callable);
    if (obligation == NULL) return false;
    int64_t cycle = (int64_t)function->callable->cycle;
    SolSpan span = ir->expressions[obligation->predicate].span;
    BinaryenIndex measure = new_local(function);
    push(function, list, set(function, measure, lower_expression(function, obligation->predicate)));
    SolWasmExpr same = BinaryenBinary(module, BinaryenEqInt64(), get(function, caller.cycle),
        constant(function, cycle));
    push(function, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(), same,
            BinaryenBinary(module, BinaryenLtSInt64(), get(function, caller.measure),
                constant(function, 0))),
        fail(function, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION, span,
            "decreases measure was negative"),
        NULL));
    same = BinaryenBinary(module, BinaryenEqInt64(), get(function, caller.cycle),
        constant(function, cycle));
    push(function, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenAndInt32(), same,
            BinaryenBinary(module, BinaryenGeSInt64(), get(function, measure),
                get(function, caller.measure))),
        fail(function, SOL_INTERPRETER_LOOP_MEASURE_VIOLATION, span,
            "decreases measure did not get smaller"),
        NULL));
    push(function, list, set_measure(function, constant(function, cycle),
        get(function, measure)));
    return true;
}

SolWasmExpr sol_wasm_lower_function(SolWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const SolIrCallable *callable = function->callable;
    SolWasmExprList list = {0};
    bool ensures = owns_ensures(function);
    size_t inputs = input_count(function);
    BinaryenIndex *entry_values = inputs == 0 ? NULL : malloc(inputs * sizeof(*entry_values));
    if (inputs != 0 && entry_values == NULL) {
        return sol_wasm_internal_error(function->emitter, "out of memory");
    }

    bool recursive = callable->cycle != 0;
    CallerMeasure caller = {0};
    if (recursive) caller = enter_measure(function, &list);
    bind_frame(function, &list);
    for (size_t index = 0; index < inputs; ++index) {
        entry_values[index] = SOL_WASM_NO_LOCAL;
        if (!ensures || input_exclusive(function, index)
            || input_local(function, index) == SOL_IR_NONE) continue;
        entry_values[index] = new_local(function);
        push(function, &list, set(function, entry_values[index],
            get(function, (BinaryenIndex)index)));
    }
    lower_preconditions(function, &list, true);
    bool measured = recursive && check_recursion_measure(function, caller, &list);

    BinaryenIndex result = new_local(function);
    /* An intrinsic's body is the compiler's; everything around it is not. */
    SolWasmExpr body = callable->body == SOL_IR_NONE
        ? sol_wasm_lower_intrinsic(function)
        : lower_expression(function, callable->body);
    push(function, &list, set(function, result,
        BinaryenBlock(module, SOL_WASM_RETURN_LABEL, &body, 1, I64)));
    if (measured) push(function, &list, set_measure(function, constant(function, 0), NULL));

    for (size_t index = 0; index < inputs; ++index) {
        if (entry_values[index] == SOL_WASM_NO_LOCAL) continue;
        function->local_slots[input_local(function, index)] = entry_values[index];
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
            SolWasmExpr returned = BinaryenBlock(module, SOL_WASM_FAILED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            sol_wasm_list_free(&list);
            push(function, &list, returned);
            lower_failure_conditions(function, &list);
        }
        if (function->guarded) {
            SolWasmExpr checked = BinaryenBlock(module, SOL_WASM_GUARDED_LABEL, list.items,
                (BinaryenIndex)list.count, BinaryenTypeNone());
            sol_wasm_list_free(&list);
            push(function, &list, checked);
        }
        push(function, &list, leave_depth(function));
        if (recursive) push(function, &list, restore_measure(function, caller));
        push(function, &list, constant(function, 0));
    } else {
        push(function, &list, get(function, result));
    }

    SolWasmExpr frame = sequence(function, &list, I64);
    if (function->cells == SOL_WASM_NO_LOCAL) return frame;
    /* This activation's inout cells, allocated once however often they are used. */
    SolWasmExpr size = constant(function, (int64_t)(8 * function->cell_count));
    SolWasmExpr children[2] = {
        set(function, function->cells, BinaryenCall(module,
            sol_wasm_runtime(function->emitter, SOL_WASM_RUNTIME_ALLOC), &size, 1, I64)),
        frame,
    };
    return BinaryenBlock(module, NULL, children, 2, I64);
}

/* Dispatch units */

static SolWasmExpr span_parameter(SolWasmFunction *function, BinaryenIndex which) {
    return BinaryenLocalGet(module_of(function), function->span_parameter + which,
        BinaryenTypeInt32());
}

/* The unit's own value parameters, forwarded unchanged after `first`. */
static SolWasmExpr *forward_parameters(SolWasmFunction *function, SolWasmExpr first,
    size_t trailing, size_t *count) {
    size_t parameters = function->callable->parameters.count;
    SolWasmExpr *values = malloc((parameters + trailing + 2) * sizeof(*values));
    if (values == NULL) {
        (void)sol_wasm_internal_error(function->emitter, "out of memory");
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

/* The call a handler redirects this operation to; see lower_handle. */
static SolWasmExpr call_provider(SolWasmFunction *function, BinaryenIndex node) {
    BinaryenModuleRef module = module_of(function);
    size_t count;
    SolWasmExpr *values = forward_parameters(function,
        load(function, get(function, node), HANDLER_PROVIDER), 2, &count);
    BinaryenType *types = values == NULL ? NULL : malloc(count * sizeof(*types));
    if (types == NULL) {
        free(values);
        return sol_wasm_internal_error(function->emitter, "out of memory");
    }
    for (size_t index = 0; index < count; ++index) {
        types[index] = index + 2 < count ? I64 : BinaryenTypeInt32();
    }
    SolWasmExpr call = BinaryenCallIndirect(module, SOL_WASM_TABLE,
        BinaryenUnary(module, BinaryenWrapInt64(),
            load(function, get(function, node), HANDLER_DISPATCH)),
        values, (BinaryenIndex)count, BinaryenTypeCreate(types, (BinaryenIndex)count), I64);
    free(types);
    free(values);
    return call;
}

/*
 * The operation was called while a handler for it is installed: check the
 * operation's own contracts around the provider's operation, which runs with
 * only the handlers outside the matching one installed.
 */
static SolWasmExpr lower_handled(SolWasmFunction *function, BinaryenIndex node) {
    BinaryenModuleRef module = module_of(function);
    SolWasmExprList list = {0};
    BinaryenIndex installed = new_local(function);
    BinaryenIndex result = new_local(function);
    lower_preconditions(function, &list, false);
    push(function, &list, set(function, installed, handler_list(function)));
    push(function, &list, set_handler_list(function,
        load(function, get(function, node), HANDLER_OUTER)));
    /* The provider runs, as any operation does, with no measure of the body
       that called the operation (see enter_measure); nothing ties it to that
       body's cycle. */
    BinaryenIndex measure_cycle = new_local(function);
    push(function, &list, set(function, measure_cycle,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE, I64)));
    push(function, &list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE,
        constant(function, 0)));
    push(function, &list, set(function, result, call_provider(function, node)));
    push(function, &list, BinaryenGlobalSet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE,
        get(function, measure_cycle)));
    push(function, &list, set_handler_list(function, get(function, installed)));
    lower_postconditions(function, &list, result);
    push(function, &list, BinaryenReturn(module, get(function, result)));
    return sequence(function, &list, BinaryenTypeUnreachable());
}

/* No handler applies and the operation has no body: the host provides it. */
static SolWasmExpr lower_host_operation(SolWasmFunction *function, BinaryenIndex root) {
    BinaryenModuleRef module = module_of(function);
    const SolIrCallable *callable = function->callable;
    SolWasmExprList list = {0};
    for (size_t index = function->first_parameter; index < input_count(function); ++index) {
        if (!input_exclusive(function, index)) continue;
        push(function, &list, sol_wasm_fail_at(function->emitter,
            SOL_INTERPRETER_UNBOUND_OPERATION, span_parameter(function, 0),
            span_parameter(function, 1),
            "bodyless capability operations do not support inout writeback"));
        return sequence(function, &list, BinaryenTypeUnreachable());
    }
    lower_preconditions(function, &list, false);
    /* A failing host call has no code of its own to say where it was made. */
    push(function, &list, BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_START,
        span_parameter(function, 0)));
    push(function, &list, BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_END,
        span_parameter(function, 1)));
    size_t count;
    SolWasmExpr *values = forward_parameters(function, get(function, root), 0, &count);
    if (values == NULL) return sequence(function, &list, BinaryenTypeUnreachable());
    BinaryenIndex result = new_local(function);
    push(function, &list, set(function, result, BinaryenCall(module,
        sol_wasm_import(function->emitter, function->instance->callable, callable->span),
        values, (BinaryenIndex)count, I64)));
    free(values);
    lower_postconditions(function, &list, result);
    push(function, &list, get(function, result));
    return sequence(function, &list, I64);
}

/*
 * Dispatch of a capability operation, as invoke_operation() does it: the
 * innermost installed handler for this operation and this receiver's root
 * wins; otherwise the operation's body runs as an ordinary call, or the host
 * import is called.
 */
SolWasmExpr sol_wasm_lower_operation(SolWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    const SolIrCallable *callable = function->callable;
    SolWasmExprList list = {0};
    BinaryenIndex root = new_local(function);
    BinaryenIndex node = new_local(function);
    bind_frame(function, &list);
    push(function, &list, set(function, root,
        capability_root(function, get(function, 0), callable->owner)));
    push(function, &list, set(function, node, handler_list(function)));

    SolWasmExpr matches = BinaryenIf(module,
        BinaryenBinary(module, BinaryenEqInt64(),
            load(function, get(function, node), HANDLER_SOURCE),
            constant(function, (int64_t)function->instance->callable)),
        BinaryenBinary(module, BinaryenEqInt64(),
            load(function, get(function, node), HANDLER_ROOT), get(function, root)),
        sol_wasm_i32(function->emitter, 0));
    SolWasmExpr step[3] = {
        BinaryenIf(module, matches, lower_handled(function, node), NULL),
        set(function, node, load(function, get(function, node), HANDLER_OUTER)),
        BinaryenBreak(module, "handlers", NULL, NULL),
    };
    push(function, &list, BinaryenLoop(module, "handlers",
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), get(function, node),
                constant(function, 0)),
            BinaryenBlock(module, NULL, step, 3, BinaryenTypeUnreachable()), NULL)));

    if (callable->body == SOL_IR_NONE) {
        push(function, &list, lower_host_operation(function, root));
    } else {
        size_t count;
        SolWasmExpr *values = forward_parameters(function, get(function, 0), 0, &count);
        push(function, &list, enter(function, span_parameter(function, 0),
            span_parameter(function, 1)));
        push(function, &list, values == NULL ? BinaryenUnreachable(module)
            : BinaryenCall(module, sol_wasm_unit(function->emitter, SOL_WASM_UNIT_BODY,
                function->instance->callable), values, (BinaryenIndex)count, I64));
        free(values);
    }
    return sequence(function, &list, I64);
}

/*
 * A function reached through a value: the depth check the direct caller
 * would have made, with the span it passed, then the body.
 */
SolWasmExpr sol_wasm_lower_function_value(SolWasmFunction *function) {
    BinaryenModuleRef module = module_of(function);
    size_t count;
    SolWasmExpr *values = forward_parameters(function, NULL, 0, &count);
    if (values == NULL) return BinaryenUnreachable(module);
    SolWasmExpr children[2] = {
        enter(function, span_parameter(function, 0), span_parameter(function, 1)),
        BinaryenCall(module, sol_wasm_unit(function->emitter, SOL_WASM_UNIT_BODY,
            function->instance->callable), values, (BinaryenIndex)count, I64),
    };
    free(values);
    return BinaryenBlock(module, NULL, children, 2, I64);
}
