#include "interpreter_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The interpreter's data layer: text operations and the intrinsic functions
 * of the standard prelude. It is the reference for what the Wasm backend's
 * runtime (src/wasm_emit_data.c) does.
 *
 * Text is a sequence of bytes that is UTF-8 whenever it comes from source
 * text or from operations on such text. Every operation is defined on the
 * bytes, in a way that agrees with Unicode for valid UTF-8, so text the host
 * supplies that is not valid UTF-8 is handled the same way in both back ends:
 * equality and ordering compare bytes, and the length counts the bytes that
 * do not continue a character (those not of the form 10xxxxxx).
 */

/* Budgets */

static bool charge(Interpreter *interpreter, size_t *used, size_t limit, size_t amount,
    SolInterpreterCode code, SolSpan span, const char *name) {
    if (*used > limit || amount > limit - *used) {
        sol_interpreter_fail(interpreter, code, span, "%s limit exceeded", name);
        return false;
    }
    *used += amount;
    return true;
}

bool sol_interpreter_charge_steps(Interpreter *interpreter, SolSpan span, size_t steps) {
    return charge(interpreter, &interpreter->result->used.steps,
        interpreter->request->limits.steps, steps, SOL_INTERPRETER_STEP_LIMIT, span, "step");
}

bool sol_interpreter_charge_values(Interpreter *interpreter, SolSpan span, size_t nodes) {
    return charge(interpreter, &interpreter->result->used.value_nodes,
        interpreter->request->limits.value_nodes, nodes, SOL_INTERPRETER_VALUE_LIMIT, span,
        "value node");
}

bool sol_interpreter_charge_text(Interpreter *interpreter, SolSpan span, size_t bytes) {
    return charge(interpreter, &interpreter->result->used.text_bytes,
        interpreter->request->limits.text_bytes, bytes, SOL_INTERPRETER_TEXT_LIMIT, span,
        "text byte");
}

/* Text */

/* A text value that takes ownership of `bytes`, which holds `length` bytes
   and a terminating NUL. */
static void text_adopt(SolInterpreterValue *value, char *bytes, size_t length) {
    sol_interpreter_value_init(value);
    value->kind = SOL_INTERPRETER_VALUE_TEXT;
    value->as.text.bytes = bytes;
    value->as.text.length = length;
}

static bool allocation_failed(Interpreter *interpreter, SolSpan span) {
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT, span,
        "runtime value allocation failed");
    return false;
}

/* Bytewise order of two texts: negative, zero or positive. For valid UTF-8
   this is the order of their Unicode code points. */
static int text_compare(const SolInterpreterText *left, const SolInterpreterText *right) {
    size_t shared = left->length < right->length ? left->length : right->length;
    int order = shared == 0 ? 0 : memcmp(left->bytes, right->bytes, shared);
    if (order != 0) return order;
    return left->length < right->length ? -1 : left->length > right->length ? 1 : 0;
}

bool sol_interpreter_text_binary(Interpreter *interpreter, SolTokenKind operator_kind,
    const SolInterpreterText *left, const SolInterpreterText *right, SolSpan span,
    SolInterpreterValue *output) {
    if (operator_kind == SOL_TOKEN_PLUS) {
        if (left->length >= SIZE_MAX - right->length
            || !sol_interpreter_charge_text(interpreter, span,
                left->length + right->length)) return false;
        char *bytes = malloc(left->length + right->length + 1);
        if (bytes == NULL) return allocation_failed(interpreter, span);
        if (left->length != 0) memcpy(bytes, left->bytes, left->length);
        if (right->length != 0) memcpy(bytes + left->length, right->bytes, right->length);
        bytes[left->length + right->length] = '\0';
        text_adopt(output, bytes, left->length + right->length);
        return true;
    }
    int order = text_compare(left, right);
    switch (operator_kind) {
        case SOL_TOKEN_LESS: return sol_interpreter_value_bool(output, order < 0);
        case SOL_TOKEN_LESS_EQUAL: return sol_interpreter_value_bool(output, order <= 0);
        case SOL_TOKEN_GREATER: return sol_interpreter_value_bool(output, order > 0);
        case SOL_TOKEN_GREATER_EQUAL: return sol_interpreter_value_bool(output, order >= 0);
        default: break;
    }
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
        "binary operand runtime types are invalid");
    return false;
}

/*
 * Extends a text with the bytes of another where it is, for `place += more`
 * when nothing else can hold or change what the place holds. The allocation
 * grows by doubling, so building a text piece by piece copies each byte a
 * bounded number of times. Only the bytes added are charged.
 */
static bool text_append(Interpreter *interpreter, SolInterpreterText *text,
    const SolInterpreterText *more, SolSpan span) {
    if (more->length >= SIZE_MAX / 2 - text->length - 1
        || !sol_interpreter_charge_text(interpreter, span, more->length)) return false;
    size_t needed = text->length + more->length + 1;
    if (needed > text->capacity) {
        size_t capacity = needed < 16 ? 16 : needed * 2;
        char *bytes = realloc(text->bytes, capacity);
        if (bytes == NULL) return allocation_failed(interpreter, span);
        text->bytes = bytes;
        text->capacity = capacity;
    }
    if (more->length != 0) memcpy(text->bytes + text->length, more->bytes, more->length);
    text->length += more->length;
    text->bytes[text->length] = '\0';
    return true;
}

/* The number of characters: bytes that do not continue one. */
static int64_t text_length(const SolInterpreterText *text) {
    int64_t count = 0;
    for (size_t index = 0; index < text->length; ++index) {
        if (((unsigned char)text->bytes[index] & 0xC0) != 0x80) ++count;
    }
    return count;
}

static bool int_to_text(Interpreter *interpreter, int64_t value, SolSpan span,
    SolInterpreterValue *result) {
    char digits[24];
    int length = snprintf(digits, sizeof(digits), "%lld", (long long)value);
    if (length < 0 || !sol_interpreter_charge_text(interpreter, span, (size_t)length)) {
        return false;
    }
    if (!sol_interpreter_value_text(result, digits, (size_t)length)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * An optional `-`, then one or more decimal digits and nothing else, naming
 * a value of Int64: that value, else none.
 */
static bool text_to_int(Interpreter *interpreter, const SolInterpreterText *text,
    SolSpan span, SolInterpreterValue *result) {
    const SolIr *ir = interpreter->request->ir;
    bool negative = text->length != 0 && text->bytes[0] == '-';
    size_t index = negative ? 1 : 0;
    bool valid = index < text->length;
    /* Accumulated as a non-positive number, whose range includes -2^63. */
    int64_t value = 0;
    for (; valid && index < text->length; ++index) {
        char byte = text->bytes[index];
        if (byte < '0' || byte > '9') {
            valid = false;
            break;
        }
        int64_t digit = byte - '0';
        if (value < (INT64_MIN + digit) / 10) valid = false;
        else value = value * 10 - digit;
    }
    if (valid && !negative && value == INT64_MIN) valid = false;
    SolInterpreterValue payload;
    sol_interpreter_value_int64(&payload, !valid ? 0 : negative ? value : -value);
    if (!sol_interpreter_charge_values(interpreter, span, valid ? 2 : 1)) return false;
    if (!sol_interpreter_value_option(result, ir, valid ? &payload : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * Lists and maps
 *
 * A list or map value points at a storage that other values may share (see
 * SolInterpreterCollection). Reading never copies. Writing through a `var`
 * or `inout` place first makes every list and map on the way to the written
 * slot the only holder of its storage, copying a shared one once, and then
 * writes in place; so a loop that assigns to elements or appends takes time
 * linear in the number of operations, and no holder of the old storage ever
 * sees the change.
 *
 * Budgets: a storage counts one value node, building or copying one counts a
 * node and a step per item, and looking a key up in a map, which compares it
 * with the keys in insertion order, counts a step per key compared.
 */

static size_t collection_items(const SolInterpreterCollection *collection, bool map) {
    return map ? 2 * collection->count : collection->count;
}

/* A storage with room for `capacity` items, held once. */
static SolInterpreterCollection *collection_new(size_t capacity) {
    SolInterpreterCollection *collection = calloc(1, sizeof(*collection));
    if (collection == NULL || capacity > SIZE_MAX / sizeof(*collection->items)) {
        free(collection);
        return NULL;
    }
    collection->items = capacity == 0 ? NULL : calloc(capacity, sizeof(*collection->items));
    if (capacity != 0 && collection->items == NULL) {
        free(collection);
        return NULL;
    }
    collection->references = 1;
    collection->capacity = capacity;
    return collection;
}

void sol_interpreter_collection_release(SolInterpreterCollection *collection, bool map) {
    if (collection == NULL || collection->references == 0
        || --collection->references != 0) return;
    size_t items = collection_items(collection, map);
    for (size_t index = 0; index < items; ++index) {
        sol_interpreter_value_free(&collection->items[index]);
    }
    free(collection->items);
    free(collection);
}

static void collection_adopt(SolInterpreterValue *value, SolInterpreterCollection *collection,
    bool map) {
    sol_interpreter_value_init(value);
    value->kind = map ? SOL_INTERPRETER_VALUE_MAP : SOL_INTERPRETER_VALUE_LIST;
    value->as.collection = collection;
}

/* Room for `items` items in a storage held once, growing by doubling. */
static bool collection_reserve(Interpreter *interpreter, SolInterpreterCollection *collection,
    size_t items, SolSpan span) {
    if (items <= collection->capacity) return true;
    size_t capacity = collection->capacity < 4 ? 4 : collection->capacity;
    while (capacity < items) {
        if (capacity > SIZE_MAX / 2 / sizeof(*collection->items)) {
            return allocation_failed(interpreter, span);
        }
        capacity *= 2;
    }
    SolInterpreterValue *grown = realloc(collection->items,
        capacity * sizeof(*collection->items));
    if (grown == NULL) return allocation_failed(interpreter, span);
    memset(grown + collection->capacity, 0,
        (capacity - collection->capacity) * sizeof(*grown));
    collection->items = grown;
    collection->capacity = capacity;
    return true;
}

/* Where item `offset` of a storage is, or would go. A storage with no room
   has no items, and then no item to point at either. */
static SolInterpreterValue *items_at(const SolInterpreterCollection *collection,
    size_t offset) {
    return collection->items == NULL ? NULL : collection->items + offset;
}

/* Copies `count` items for the program to hold, charged as built values. */
static bool items_copy(Interpreter *interpreter, SolInterpreterValue *destination,
    const SolInterpreterValue *source, size_t count, SolSpan span) {
    if (!sol_interpreter_charge_values(interpreter, span, count)
        || !sol_interpreter_charge_steps(interpreter, span, count)) return false;
    for (size_t index = 0; index < count; ++index) {
        if (!sol_interpreter_value_clone(&destination[index], &source[index])) {
            return allocation_failed(interpreter, span);
        }
    }
    return true;
}

/* Makes a list or map value the only holder of its storage. */
static bool collection_own(Interpreter *interpreter, SolInterpreterValue *value,
    SolSpan span) {
    SolInterpreterCollection *shared = value->as.collection;
    if (shared->references == 1) return true;
    bool map = value->kind == SOL_INTERPRETER_VALUE_MAP;
    size_t items = collection_items(shared, map);
    SolInterpreterCollection *own = collection_new(items);
    if (own == NULL) return allocation_failed(interpreter, span);
    own->count = shared->count;
    if (!sol_interpreter_charge_values(interpreter, span, 1)
        || !items_copy(interpreter, own->items, shared->items, items, span)) {
        sol_interpreter_collection_release(own, map);
        return false;
    }
    --shared->references;
    value->as.collection = own;
    return true;
}

/* Finds the entry of a map with a key equal to `key`. */
static bool map_find(Interpreter *interpreter, const SolInterpreterCollection *map,
    const SolInterpreterValue *key, SolSpan span, size_t *entry, bool *found) {
    *found = false;
    for (size_t index = 0; index < map->count; ++index) {
        bool supported = true;
        bool equal = sol_interpreter_values_equal(&map->items[2 * index], key, &supported);
        if (!supported) {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
                "runtime-only values do not support structural equality");
            return false;
        }
        if (equal) {
            *entry = index;
            *found = true;
            return sol_interpreter_charge_steps(interpreter, span, index + 1);
        }
    }
    return sol_interpreter_charge_steps(interpreter, span, map->count);
}

bool sol_interpreter_collections_equal(const SolInterpreterValue *left,
    const SolInterpreterValue *right, bool *supported) {
    const SolInterpreterCollection *a = left->as.collection;
    const SolInterpreterCollection *b = right->as.collection;
    if (a == b) return true;
    if (a->count != b->count) return false;
    if (left->kind == SOL_INTERPRETER_VALUE_LIST) {
        for (size_t index = 0; index < a->count; ++index) {
            if (!sol_interpreter_values_equal(&a->items[index], &b->items[index], supported)
                || !*supported) return false;
        }
        return true;
    }
    /* Keys are distinct, so equal sizes and every entry of one found in the
       other mean the same associations. The entry at the same position is
       tried first, which makes maps built in the same order cheap to compare. */
    for (size_t index = 0; index < a->count; ++index) {
        bool found = false;
        for (size_t probe = 0; !found && probe < b->count; ++probe) {
            size_t other = (index + probe) % b->count;
            bool same_key = sol_interpreter_values_equal(
                &a->items[2 * index], &b->items[2 * other], supported);
            if (!*supported) return false;
            if (!same_key) continue;
            if (!sol_interpreter_values_equal(&a->items[2 * index + 1],
                    &b->items[2 * other + 1], supported) || !*supported) return false;
            found = true;
        }
        if (!found) return false;
    }
    return true;
}

bool sol_interpreter_list_concat(Interpreter *interpreter, const SolInterpreterValue *left,
    const SolInterpreterValue *right, SolSpan span, SolInterpreterValue *output) {
    const SolInterpreterCollection *a = left->as.collection;
    const SolInterpreterCollection *b = right->as.collection;
    if (a->count > SIZE_MAX - b->count) return allocation_failed(interpreter, span);
    SolInterpreterCollection *joined = collection_new(a->count + b->count);
    if (joined == NULL) return allocation_failed(interpreter, span);
    if (!items_copy(interpreter, joined->items, a->items, a->count, span)
        || !items_copy(interpreter, items_at(joined, a->count), b->items, b->count, span)) {
        joined->count = a->count + b->count;
        sol_interpreter_collection_release(joined, false);
        return false;
    }
    joined->count = a->count + b->count;
    collection_adopt(output, joined, false);
    return true;
}

/* Appends the items of `more` to a list, in place when the list is held once.
   The items are moved out of `more` when nothing else holds it. */
static bool list_append(Interpreter *interpreter, SolInterpreterValue *list,
    SolInterpreterValue *more, SolSpan span) {
    SolInterpreterCollection *source = more->as.collection;
    size_t added = source->count;
    if (!collection_own(interpreter, list, span)) return false;
    SolInterpreterCollection *target = list->as.collection;
    if (target->count > SIZE_MAX - added
        || !collection_reserve(interpreter, target, target->count + added, span)) {
        return false;
    }
    if (source->references == 1) {
        if (!sol_interpreter_charge_steps(interpreter, span, added)) return false;
        if (added != 0) {
            memcpy(target->items + target->count, source->items,
                added * sizeof(*source->items));
            memset(source->items, 0, added * sizeof(*source->items));
        }
        source->count = 0;
    } else if (!items_copy(interpreter, items_at(target, target->count), source->items,
            added, span)) {
        return false;
    }
    target->count += added;
    return true;
}

Flow sol_interpreter_collection(Interpreter *interpreter, const SolIrExpression *expression) {
    const SolIr *ir = interpreter->request->ir;
    bool map = expression->as.collection.is_map;
    SolIrSlice operands = expression->as.collection.operands;
    SolInterpreterCollection *collection = collection_new(operands.count);
    if (collection == NULL) {
        (void)allocation_failed(interpreter, expression->span);
        return sol_interpreter_flow(FLOW_ERROR);
    }
    Flow output = sol_interpreter_flow(FLOW_VALUE);
    collection_adopt(&output.value, collection, map);
    SolInterpreterValue key;
    sol_interpreter_value_init(&key);
    for (size_t index = 0; index < operands.count; ++index) {
        Flow item = sol_interpreter_evaluate(interpreter,
            ir->operands[operands.offset + index].value);
        if (item.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&key);
            sol_interpreter_value_free(&output.value);
            return item;
        }
        if (!map) {
            collection->items[collection->count++] = item.value;
        } else if (index % 2 == 0) {
            key = item.value;
        } else {
            /* A key written twice keeps its first place and its last value. */
            size_t entry = 0;
            bool found = false;
            if (!map_find(interpreter, collection, &key, expression->span, &entry, &found)) {
                sol_interpreter_value_free(&key);
                sol_interpreter_value_free(&item.value);
                sol_interpreter_value_free(&output.value);
                return sol_interpreter_flow(FLOW_ERROR);
            }
            if (found) {
                sol_interpreter_value_free(&key);
                sol_interpreter_value_free(&collection->items[2 * entry + 1]);
                collection->items[2 * entry + 1] = item.value;
            } else {
                collection->items[2 * collection->count] = key;
                collection->items[2 * collection->count + 1] = item.value;
                ++collection->count;
            }
            sol_interpreter_value_init(&key);
        }
    }
    if (!sol_interpreter_charge_values(interpreter, expression->span, 1)) {
        sol_interpreter_value_free(&output.value);
        return sol_interpreter_flow(FLOW_ERROR);
    }
    return output;
}

/* Places with `base[index]` steps */

bool sol_interpreter_place_indexed(const SolIr *ir, const SolIrPlace *place) {
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (ir->projections[place->projections.offset + index].kind
            == SOL_IR_PROJECTION_INDEX) return true;
    }
    return false;
}

/* The index or key of each `base[index]` step of a place, by projection. */
typedef struct {
    SolInterpreterValue *values;
    size_t count;
} PlaceKeys;

static void keys_free(PlaceKeys *keys) {
    for (size_t index = 0; index < keys->count; ++index) {
        sol_interpreter_value_free(&keys->values[index]);
    }
    free(keys->values);
    keys->values = NULL;
    keys->count = 0;
}

/* Evaluates the index expressions of a place once, in written order. */
static Flow keys_evaluate(Interpreter *interpreter, const SolIrPlace *place,
    PlaceKeys *keys) {
    const SolIr *ir = interpreter->request->ir;
    keys->count = place->projections.count;
    keys->values = keys->count == 0 ? NULL : calloc(keys->count, sizeof(*keys->values));
    if (keys->count != 0 && keys->values == NULL) {
        keys->count = 0;
        (void)allocation_failed(interpreter, place->root_span);
        return sol_interpreter_flow(FLOW_ERROR);
    }
    for (size_t index = 0; index < keys->count; ++index) {
        const SolIrProjection *projection
            = &ir->projections[place->projections.offset + index];
        if (projection->kind != SOL_IR_PROJECTION_INDEX) continue;
        Flow key = sol_interpreter_evaluate(interpreter, projection->index);
        if (key.kind != FLOW_VALUE) {
            keys_free(keys);
            return key;
        }
        keys->values[index] = key.value;
    }
    Flow done = sol_interpreter_flow(FLOW_VALUE);
    (void)sol_interpreter_value_unit(&done.value);
    return done;
}

typedef enum {
    PLACE_READ,
    /* The slot is about to be written: storages on the way are made owned. */
    PLACE_WRITE,
    /* As PLACE_WRITE, and a key the last step's map lacks gets a new entry. */
    PLACE_INSERT,
} PlaceUse;

/*
 * The slot a place selects under `root`. An index outside a list, or a key a
 * map has no entry for, is a defect; NULL is returned once it is recorded.
 */
static SolInterpreterValue *place_slot(Interpreter *interpreter, SolInterpreterValue *root,
    const SolIrPlace *place, const PlaceKeys *keys, PlaceUse use) {
    const SolIr *ir = interpreter->request->ir;
    SolInterpreterValue *slot = root;
    for (size_t index = 0; slot != NULL && index < place->projections.count; ++index) {
        const SolIrProjection *projection
            = &ir->projections[place->projections.offset + index];
        if (projection->kind != SOL_IR_PROJECTION_INDEX) {
            slot = slot->kind == SOL_INTERPRETER_VALUE_INVALID ? NULL
                : sol_interpreter_place_part(interpreter, slot, projection);
            continue;
        }
        const SolInterpreterValue *key = &keys->values[index];
        if ((slot->kind != SOL_INTERPRETER_VALUE_LIST
                && slot->kind != SOL_INTERPRETER_VALUE_MAP)
            || (use != PLACE_READ && !collection_own(interpreter, slot, projection->span))) {
            slot = NULL;
            break;
        }
        SolInterpreterCollection *collection = slot->as.collection;
        if (slot->kind == SOL_INTERPRETER_VALUE_LIST) {
            if (key->kind != SOL_INTERPRETER_VALUE_INT64) {
                slot = NULL;
                break;
            }
            if (key->as.integer < 0 || (uint64_t)key->as.integer >= collection->count) {
                sol_interpreter_fail(interpreter, SOL_INTERPRETER_INDEX_OUT_OF_RANGE,
                    projection->span, "index %lld is out of range for a list of length %zu",
                    (long long)key->as.integer, collection->count);
                return NULL;
            }
            slot = &collection->items[key->as.integer];
            continue;
        }
        size_t entry = 0;
        bool found = false;
        if (!map_find(interpreter, collection, key, projection->span, &entry, &found)) {
            return NULL;
        }
        if (found) {
            slot = &collection->items[2 * entry + 1];
        } else if (use == PLACE_INSERT && index + 1 == place->projections.count) {
            if (!collection_reserve(interpreter, collection, 2 * collection->count + 2,
                    projection->span)
                || !sol_interpreter_clone(interpreter, projection->span,
                    &collection->items[2 * collection->count], key)) return NULL;
            slot = &collection->items[2 * collection->count + 1];
            sol_interpreter_value_init(slot);
            ++collection->count;
            return slot;
        } else {
            sol_interpreter_fail(interpreter, SOL_INTERPRETER_KEY_NOT_FOUND,
                projection->span, "the map has no entry for this key");
            return NULL;
        }
    }
    if (slot == NULL || slot->kind == SOL_INTERPRETER_VALUE_INVALID) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
            place->root_span, "place does not select a value");
        return NULL;
    }
    return slot;
}

Flow sol_interpreter_read_indexed(Interpreter *interpreter,
    const SolIrExpression *expression, const SolIrPlace *place) {
    const SolIr *ir = interpreter->request->ir;
    Flow error = sol_interpreter_flow(FLOW_ERROR);
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (!sol_interpreter_charge_steps(interpreter,
                ir->projections[place->projections.offset + index].span, 1)) return error;
    }
    /* The base is evaluated first, then the indexes in written order. */
    Flow base = sol_interpreter_flow(FLOW_VALUE);
    if (place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY) {
        base = sol_interpreter_evaluate(interpreter, place->temporary);
        if (base.kind != FLOW_VALUE) return base;
    }
    PlaceKeys keys = {0};
    Flow evaluated = keys_evaluate(interpreter, place, &keys);
    if (evaluated.kind != FLOW_VALUE) {
        sol_interpreter_value_free(&base.value);
        return evaluated;
    }
    SolInterpreterValue *root = place->root_kind == SOL_IR_PLACE_ROOT_TEMPORARY
        ? &base.value : sol_interpreter_local(interpreter, place->local);
    Flow output = sol_interpreter_flow(FLOW_VALUE);
    SolInterpreterValue *slot = NULL;
    if (root == NULL) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INTERNAL_INVARIANT,
            place->root_span, "local is not bound in the active frame");
    } else {
        slot = place_slot(interpreter, root, place, &keys, PLACE_READ);
    }
    if (slot == NULL
        || !sol_interpreter_clone(interpreter, expression->span, &output.value, slot)) {
        output.kind = FLOW_ERROR;
    }
    keys_free(&keys);
    sol_interpreter_value_free(&base.value);
    return output;
}

/* Replaces what a slot holds, taking `value`. */
static void slot_store(SolInterpreterValue *slot, SolInterpreterValue *value) {
    sol_interpreter_value_free(slot);
    *slot = *value;
    sol_interpreter_value_init(value);
}

/*
 * `place += right` for a text place whose right-hand side cannot change what
 * the local holds: the text the place holds when the right-hand side has run
 * is the text it held before, and is extended where it is.
 */
static bool assign_text_append(Interpreter *interpreter, const SolIrStatement *statement,
    const SolIrPlace *place, const PlaceKeys *keys, Flow *interrupted) {
    SolSpan span = statement->span;
    Flow right = sol_interpreter_evaluate(interpreter, statement->expression);
    if (right.kind != FLOW_VALUE) {
        *interrupted = right;
        return false;
    }
    SolInterpreterValue *root = sol_interpreter_local(interpreter, place->local);
    SolInterpreterValue *slot = root == NULL
            || !sol_interpreter_charge_place(interpreter, place, span) ? NULL
        : place_slot(interpreter, root, place, keys, PLACE_WRITE);
    bool stored = slot != NULL;
    if (stored && (slot->kind != SOL_INTERPRETER_VALUE_TEXT
            || right.value.kind != SOL_INTERPRETER_VALUE_TEXT)) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "compound assignment operand runtime types are invalid");
        stored = false;
    }
    stored = stored && text_append(interpreter, &slot->as.text, &right.value.as.text, span);
    sol_interpreter_value_free(&right.value);
    return stored;
}

/*
 * `place op= right`, which means `place = place op right` with the place read
 * before the right-hand side runs. `+=` on a list appends in place when the
 * right-hand side left the list as it was read, and on a text when the
 * right-hand side cannot change the place.
 */
static bool assign_compound(Interpreter *interpreter, const SolIrStatement *statement,
    const SolIrPlace *place, const PlaceKeys *keys, Flow *interrupted) {
    SolSpan span = statement->span;
    SolInterpreterValue *root = sol_interpreter_local(interpreter, place->local);
    SolInterpreterValue *slot = root == NULL ? NULL
        : place_slot(interpreter, root, place, keys, PLACE_READ);
    if (slot != NULL && slot->kind == SOL_INTERPRETER_VALUE_TEXT
        && !sol_ir_expression_assigns(interpreter->request->ir, statement->expression,
            place->local)) {
        return assign_text_append(interpreter, statement, place, keys, interrupted);
    }
    SolInterpreterValue before;
    sol_interpreter_value_init(&before);
    if (slot == NULL || !sol_interpreter_value_clone(&before, slot)) return false;
    Flow right = sol_interpreter_evaluate(interpreter, statement->expression);
    if (right.kind != FLOW_VALUE) {
        sol_interpreter_value_free(&before);
        *interrupted = right;
        return false;
    }
    SolInterpreterValue result;
    sol_interpreter_value_init(&result);
    bool computed = false;
    bool append = false;
    int64_t integer = 0;
    if (before.kind != right.value.kind) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "compound assignment operand runtime types are invalid");
    } else if (before.kind == SOL_INTERPRETER_VALUE_INT64) {
        computed = sol_interpreter_compound_integer(interpreter, statement->operator_kind,
                before.as.integer, right.value.as.integer, span, &integer)
            && sol_interpreter_value_int64(&result, integer);
    } else if (before.kind == SOL_INTERPRETER_VALUE_TEXT) {
        computed = sol_interpreter_text_binary(interpreter, SOL_TOKEN_PLUS,
            &before.as.text, &right.value.as.text, span, &result);
    } else if (before.kind == SOL_INTERPRETER_VALUE_LIST) {
        computed = append = true;
    } else {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
            "compound assignment operand runtime types are invalid");
    }
    root = sol_interpreter_local(interpreter, place->local);
    slot = !computed || root == NULL
            || !sol_interpreter_charge_place(interpreter, place, span) ? NULL
        : place_slot(interpreter, root, place, keys, PLACE_WRITE);
    bool stored = slot != NULL;
    if (stored && append && slot->kind == SOL_INTERPRETER_VALUE_LIST
        && slot->as.collection == before.as.collection) {
        /* Nothing but the place and what was read of it need hold the list. */
        sol_interpreter_value_free(&before);
        stored = list_append(interpreter, slot, &right.value, span);
    } else if (stored && append) {
        stored = sol_interpreter_list_concat(interpreter, &before, &right.value, span, &result)
            && sol_interpreter_charge_values(interpreter, span, 1);
        if (stored) slot_store(slot, &result);
    } else if (stored) {
        slot_store(slot, &result);
    }
    sol_interpreter_value_free(&result);
    sol_interpreter_value_free(&before);
    sol_interpreter_value_free(&right.value);
    return stored;
}

Flow sol_interpreter_assign(Interpreter *interpreter, const SolIrStatement *statement) {
    const SolIr *ir = interpreter->request->ir;
    const SolIrExpression *target = &ir->expressions[statement->target];
    Flow error = sol_interpreter_flow(FLOW_ERROR);
    if (target->kind != SOL_IR_EXPR_PLACE || target->as.place >= ir->place_count
        || ir->places[target->as.place].root_kind != SOL_IR_PLACE_ROOT_LOCAL) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, statement->span,
            "assignment target is not a local place");
        return error;
    }
    const SolIrPlace *place = &ir->places[target->as.place];
    /* The indexes of the target are evaluated before the right-hand side. */
    PlaceKeys keys = {0};
    Flow evaluated = keys_evaluate(interpreter, place, &keys);
    if (evaluated.kind != FLOW_VALUE) return evaluated;
    Flow interrupted = error;
    bool stored = false;
    if (statement->operator_kind != SOL_TOKEN_EQUAL) {
        stored = sol_interpreter_charge_place(interpreter, place, statement->span)
            && assign_compound(interpreter, statement, place, &keys, &interrupted);
    } else {
        Flow value = sol_interpreter_evaluate(interpreter, statement->expression);
        if (value.kind != FLOW_VALUE) {
            interrupted = value;
        } else if (!sol_interpreter_charge_place(interpreter, place, statement->span)) {
            sol_interpreter_value_free(&value.value);
        } else if (!sol_interpreter_place_indexed(ir, place)) {
            /* A local or a part of one that no list or map lies on the way to. */
            stored = sol_interpreter_update_place(interpreter, place, &value.value,
                statement->span);
            sol_interpreter_value_free(&value.value);
        } else {
            SolInterpreterValue *root = sol_interpreter_local(interpreter, place->local);
            SolInterpreterValue *slot = root == NULL ? NULL
                : place_slot(interpreter, root, place, &keys, PLACE_INSERT);
            stored = slot != NULL;
            if (stored) slot_store(slot, &value.value);
            sol_interpreter_value_free(&value.value);
        }
    }
    keys_free(&keys);
    if (!stored) return interrupted;
    Flow done = sol_interpreter_flow(FLOW_VALUE);
    (void)sol_interpreter_value_unit(&done.value);
    return done;
}

/* Iteration */

/* Binds what the iteration's pattern takes from one element. A map entry is
   matched as its key and its value, without building the tuple. */
static bool iteration_bind(Interpreter *interpreter, const SolIrExpression *expression,
    const SolInterpreterValue *element, const SolInterpreterValue *value) {
    const SolIr *ir = interpreter->request->ir;
    SolIrSlice bindings = expression->as.iteration.bindings;
    const SolIrPattern *pattern = &ir->patterns[expression->as.iteration.pattern];
    const SolInterpreterValue *leaves[2] = {NULL, NULL};
    size_t leaf_count = 0;
    bool matched = bindings.count <= 2;
    if (matched && value == NULL) {
        matched = sol_interpreter_match(interpreter, expression->as.iteration.pattern,
            element, leaves, &leaf_count, 2) == 1;
    } else if (matched) {
        matched = pattern->kind == SOL_IR_PATTERN_TUPLE && pattern->children.count == 2;
        for (size_t part = 0; matched && part < 2; ++part) {
            matched = sol_interpreter_match(interpreter,
                ir->pattern_children[pattern->children.offset + part].pattern,
                part == 0 ? element : value, leaves, &leaf_count, 2) == 1;
        }
    }
    if (!matched || leaf_count != bindings.count) {
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_INVALID_IR, pattern->span,
            "the pattern of an iteration did not match its element");
        return false;
    }
    for (size_t index = 0; index < leaf_count; ++index) {
        if (!sol_interpreter_bind(interpreter, ir->roots[bindings.offset + index],
                leaves[index], pattern->span)) {
            sol_interpreter_unbind(interpreter, expression->as.iteration.cleanup);
            return false;
        }
    }
    return true;
}

/*
 * What is gone through is evaluated once and held for the whole iteration,
 * so nothing the body does to the variable it came from changes what is
 * visited; the number of iterations is fixed here.
 */
Flow sol_interpreter_iteration(Interpreter *interpreter, const SolIrExpression *expression) {
    SolIterationKind kind = expression->as.iteration.kind;
    Flow source = sol_interpreter_evaluate(interpreter, expression->as.iteration.source);
    if (source.kind != FLOW_VALUE) return source;
    bool range = expression->as.iteration.range_end != SOL_IR_NONE;
    int64_t first = 0;
    int64_t count = 0;
    bool map = source.value.kind == SOL_INTERPRETER_VALUE_MAP;
    if (range) {
        Flow end = sol_interpreter_evaluate(interpreter, expression->as.iteration.range_end);
        if (end.kind != FLOW_VALUE) {
            sol_interpreter_value_free(&source.value);
            return end;
        }
        first = source.value.as.integer;
        /* Counted unsigned: the distance between two Int64 values always
           fits. One beyond Int64 is more iterations than any budget allows,
           and the step limit ends such a loop long before the count does. */
        uint64_t distance = end.value.as.integer > first
            ? (uint64_t)end.value.as.integer - (uint64_t)first : 0;
        count = distance > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)distance;
        sol_interpreter_value_free(&end.value);
    } else if (source.value.kind == SOL_INTERPRETER_VALUE_LIST || map) {
        count = (int64_t)source.value.as.collection->count;
    } else {
        sol_interpreter_value_free(&source.value);
        sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, expression->span,
            "iteration source is not a list, a map or a range");
        return sol_interpreter_flow(FLOW_ERROR);
    }
    Flow output = sol_interpreter_flow(FLOW_VALUE);
    bool decided = kind == SOL_ITERATION_ALL;
    int64_t total = 0;
    bool complete = true;
    for (int64_t index = 0; complete && index < count; ++index) {
        SolInterpreterValue number;
        const SolInterpreterValue *element = &number;
        const SolInterpreterValue *value = NULL;
        if (range) {
            (void)sol_interpreter_value_int64(&number, (int64_t)((uint64_t)first
                + (uint64_t)index));
        } else if (map) {
            element = &source.value.as.collection->items[2 * index];
            value = &source.value.as.collection->items[2 * index + 1];
        } else {
            element = &source.value.as.collection->items[index];
        }
        if (!sol_interpreter_charge_steps(interpreter, expression->span, 1)
            || !iteration_bind(interpreter, expression, element, value)) {
            output.kind = FLOW_ERROR;
            break;
        }
        Flow body = sol_interpreter_evaluate(interpreter, expression->as.iteration.body);
        sol_interpreter_unbind(interpreter, expression->as.iteration.cleanup);
        if (kind == SOL_ITERATION_FOR) {
            if (body.kind == FLOW_BREAK) complete = false;
            if (body.kind == FLOW_VALUE || body.kind == FLOW_CONTINUE
                || body.kind == FLOW_BREAK) {
                sol_interpreter_value_free(&body.value);
                continue;
            }
            /* A return, a failure or a defect leaves the loop with it. */
            output = body;
            sol_interpreter_value_free(&source.value);
            return output;
        }
        if (body.kind != FLOW_VALUE) {
            output = body;
            sol_interpreter_value_free(&source.value);
            return output;
        }
        if (kind == SOL_ITERATION_SUM) {
            if (!sol_interpreter_compound_integer(interpreter, SOL_TOKEN_PLUS_EQUAL, total,
                    body.value.as.integer, expression->span, &total)) {
                output.kind = FLOW_ERROR;
                complete = false;
            }
        } else if (kind == SOL_ITERATION_COUNT) {
            total += body.value.as.boolean ? 1 : 0;
        } else if (body.value.as.boolean != (kind == SOL_ITERATION_ALL)) {
            /* The first element that decides `all` or `any` ends it. */
            decided = kind == SOL_ITERATION_ANY;
            complete = false;
        }
        sol_interpreter_value_free(&body.value);
    }
    sol_interpreter_value_free(&source.value);
    if (output.kind != FLOW_VALUE) return output;
    if (!sol_interpreter_charge_values(interpreter, expression->span, 1)) {
        return sol_interpreter_flow(FLOW_ERROR);
    }
    if (kind == SOL_ITERATION_FOR) (void)sol_interpreter_value_unit(&output.value);
    else if (kind == SOL_ITERATION_ALL || kind == SOL_ITERATION_ANY) {
        (void)sol_interpreter_value_bool(&output.value, decided);
    } else (void)sol_interpreter_value_int64(&output.value, total);
    return output;
}

/* Intrinsics */

/* `get(map, key)`: some(value) when the map has an entry for the key. */
static bool map_get(Interpreter *interpreter, const SolInterpreterCollection *map,
    const SolInterpreterValue *key, SolSpan span, SolInterpreterValue *result) {
    size_t entry = 0;
    bool found = false;
    if (!map_find(interpreter, map, key, span, &entry, &found)
        || !sol_interpreter_charge_values(interpreter, span, 1)) return false;
    if (!sol_interpreter_value_option(result, interpreter->request->ir,
            found ? &map->items[2 * entry + 1] : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/* `remove(map, key)`: the map without the key's entry, the others in their
   order; the map itself when it has no such entry. */
static bool map_remove(Interpreter *interpreter, const SolInterpreterValue *map,
    const SolInterpreterValue *key, SolSpan span, SolInterpreterValue *result) {
    const SolInterpreterCollection *source = map->as.collection;
    size_t entry = 0;
    bool found = false;
    if (!map_find(interpreter, source, key, span, &entry, &found)) return false;
    if (!found) {
        if (!sol_interpreter_value_clone(result, map)) {
            return allocation_failed(interpreter, span);
        }
        return sol_interpreter_charge_values(interpreter, span, 1);
    }
    SolInterpreterCollection *rest = collection_new(2 * (source->count - 1));
    if (rest == NULL) return allocation_failed(interpreter, span);
    collection_adopt(result, rest, true);
    if (!sol_interpreter_charge_values(interpreter, span, 1)
        || !items_copy(interpreter, rest->items, source->items, 2 * entry, span)) {
        sol_interpreter_value_free(result);
        return false;
    }
    rest->count = entry;
    if (!items_copy(interpreter, items_at(rest, 2 * entry), source->items + 2 * entry + 2,
            2 * (source->count - 1 - entry), span)) {
        sol_interpreter_value_free(result);
        return false;
    }
    rest->count = source->count - 1;
    return true;
}

bool sol_interpreter_intrinsic(Interpreter *interpreter, SolIntrinsic intrinsic,
    const SolInterpreterValue *arguments, size_t argument_count, SolSpan span,
    SolInterpreterValue *result) {
    switch (intrinsic) {
        case SOL_INTRINSIC_TEXT_LENGTH:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_TEXT) break;
            return sol_interpreter_charge_values(interpreter, span, 1)
                && sol_interpreter_value_int64(result, text_length(&arguments[0].as.text));
        case SOL_INTRINSIC_INT_TO_TEXT:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_INT64) break;
            return sol_interpreter_charge_values(interpreter, span, 1)
                && int_to_text(interpreter, arguments[0].as.integer, span, result);
        case SOL_INTRINSIC_TEXT_TO_INT:
            if (argument_count != 1 || arguments[0].kind != SOL_INTERPRETER_VALUE_TEXT) break;
            return text_to_int(interpreter, &arguments[0].as.text, span, result);
        case SOL_INTRINSIC_LIST_LENGTH:
        case SOL_INTRINSIC_MAP_LENGTH:
            if (argument_count != 1 || arguments[0].kind
                != (intrinsic == SOL_INTRINSIC_LIST_LENGTH
                    ? SOL_INTERPRETER_VALUE_LIST : SOL_INTERPRETER_VALUE_MAP)) break;
            return sol_interpreter_charge_values(interpreter, span, 1)
                && sol_interpreter_value_int64(result,
                    (int64_t)arguments[0].as.collection->count);
        case SOL_INTRINSIC_MAP_GET:
            if (argument_count != 2 || arguments[0].kind != SOL_INTERPRETER_VALUE_MAP) break;
            return map_get(interpreter, arguments[0].as.collection, &arguments[1], span,
                result);
        case SOL_INTRINSIC_MAP_REMOVE:
            if (argument_count != 2 || arguments[0].kind != SOL_INTERPRETER_VALUE_MAP) break;
            return map_remove(interpreter, &arguments[0], &arguments[1], span, result);
        default: break;
    }
    sol_interpreter_fail(interpreter, SOL_INTERPRETER_TYPE_INVARIANT, span,
        "intrinsic arguments do not match its declaration");
    return false;
}
