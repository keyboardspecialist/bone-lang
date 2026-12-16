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
    BoneInterpreterCode code, BoneSpan span, const char *name) {
    if (*used > limit || amount > limit - *used) {
        bone_interpreter_fail(interpreter, code, span, "%s limit exceeded", name);
        return false;
    }
    *used += amount;
    return true;
}

bool bone_interpreter_charge_steps(Interpreter *interpreter, BoneSpan span, size_t steps) {
    return charge(interpreter, &interpreter->result->used.steps,
        interpreter->request->limits.steps, steps, BONE_INTERPRETER_STEP_LIMIT, span, "step");
}

bool bone_interpreter_charge_values(Interpreter *interpreter, BoneSpan span, size_t nodes) {
    return charge(interpreter, &interpreter->result->used.value_nodes,
        interpreter->request->limits.value_nodes, nodes, BONE_INTERPRETER_VALUE_LIMIT, span,
        "value node") && bone_interpreter_within_memory(interpreter);
}

bool bone_interpreter_charge_text(Interpreter *interpreter, BoneSpan span, size_t bytes) {
    return charge(interpreter, &interpreter->result->used.text_bytes,
        interpreter->request->limits.text_bytes, bytes, BONE_INTERPRETER_TEXT_LIMIT, span,
        "text byte") && bone_interpreter_within_memory(interpreter);
}

/* Text */

/* A text value that takes ownership of `bytes`, a text block that holds
   `length` bytes and a terminating NUL. */
static void text_adopt(BoneInterpreterValue *value, char *bytes, size_t length) {
    bone_interpreter_value_init(value);
    value->kind = BONE_INTERPRETER_VALUE_TEXT;
    value->as.text.bytes = bytes;
    value->as.text.length = length;
}

static bool allocation_failed(Interpreter *interpreter, BoneSpan span) {
    bone_interpreter_fail(interpreter, BONE_INTERPRETER_INTERNAL_INVARIANT, span,
        "runtime value allocation failed");
    return false;
}

/* Bytewise order of two texts: negative, zero or positive. For valid UTF-8
   this is the order of their Unicode code points. */
static int text_compare(const BoneInterpreterText *left, const BoneInterpreterText *right) {
    size_t shared = left->length < right->length ? left->length : right->length;
    int order = shared == 0 ? 0 : memcmp(left->bytes, right->bytes, shared);
    if (order != 0) return order;
    return left->length < right->length ? -1 : left->length > right->length ? 1 : 0;
}

bool bone_interpreter_text_binary(Interpreter *interpreter, BoneTokenKind operator_kind,
    const BoneInterpreterText *left, const BoneInterpreterText *right, BoneSpan span,
    BoneInterpreterValue *output) {
    if (operator_kind == BONE_TOKEN_PLUS) {
        if (left->length >= SIZE_MAX - right->length
            || !bone_interpreter_charge_text(interpreter, span,
                left->length + right->length)) return false;
        char *bytes = bone_interpreter_text_block(left->length + right->length + 1);
        if (bytes == NULL) return allocation_failed(interpreter, span);
        if (left->length != 0) memcpy(bytes, left->bytes, left->length);
        if (right->length != 0) memcpy(bytes + left->length, right->bytes, right->length);
        bytes[left->length + right->length] = '\0';
        text_adopt(output, bytes, left->length + right->length);
        return true;
    }
    int order = text_compare(left, right);
    switch (operator_kind) {
        case BONE_TOKEN_LESS: return bone_interpreter_value_bool(output, order < 0);
        case BONE_TOKEN_LESS_EQUAL: return bone_interpreter_value_bool(output, order <= 0);
        case BONE_TOKEN_GREATER: return bone_interpreter_value_bool(output, order > 0);
        default: return bone_interpreter_value_bool(output, order >= 0);
    }
}

/*
 * Extends a text with the bytes of another, for `place += more` when nothing
 * can change what the place holds meanwhile. A text no other value shares is
 * extended where it is, its block growing by doubling, so building a text
 * piece by piece copies each byte a bounded number of times; a shared one is
 * copied first. The bytes added are charged, and those of a copy.
 */
static bool text_append(Interpreter *interpreter, BoneInterpreterText *text,
    const BoneInterpreterText *more, BoneSpan span) {
    bool shared = bone_interpreter_text_shared(text);
    if (more->length >= SIZE_MAX / 2 - text->length - 1
        || !bone_interpreter_charge_text(interpreter, span,
            more->length + (shared ? text->length : 0))) return false;
    size_t needed = text->length + more->length + 1;
    if (shared || needed > text->capacity) {
        size_t capacity = needed < 16 ? 16 : needed * 2;
        char *bytes = shared ? bone_interpreter_text_block(capacity)
            : bone_interpreter_text_block_resize(text->bytes, capacity);
        if (bytes == NULL) return allocation_failed(interpreter, span);
        if (shared) {
            memcpy(bytes, text->bytes, text->length);
            bone_interpreter_text_drop(text);
        }
        text->bytes = bytes;
        text->capacity = capacity;
    }
    if (more->length != 0) memcpy(text->bytes + text->length, more->bytes, more->length);
    text->length += more->length;
    text->bytes[text->length] = '\0';
    return true;
}

/* The number of characters: bytes that do not continue one. */
static int64_t text_length(const BoneInterpreterText *text) {
    int64_t count = 0;
    for (size_t index = 0; index < text->length; ++index) {
        if (((unsigned char)text->bytes[index] & 0xC0) != 0x80) ++count;
    }
    return count;
}

static bool int_to_text(Interpreter *interpreter, int64_t value, BoneSpan span,
    BoneInterpreterValue *result) {
    char digits[24];
    int length = snprintf(digits, sizeof(digits), "%lld", (long long)value);
    if (length < 0 || !bone_interpreter_charge_text(interpreter, span, (size_t)length)) {
        return false;
    }
    if (!bone_interpreter_value_text(result, digits, (size_t)length)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * An optional `-`, then one or more decimal digits and nothing else, naming
 * a value of Int64: that value, else none.
 */
static bool text_to_int(Interpreter *interpreter, const BoneInterpreterText *text,
    BoneSpan span, BoneInterpreterValue *result) {
    const BoneIr *ir = interpreter->request->ir;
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
    BoneInterpreterValue payload;
    bone_interpreter_value_int64(&payload, !valid ? 0 : negative ? value : -value);
    if (!bone_interpreter_charge_values(interpreter, span, valid ? 2 : 1)) return false;
    if (!bone_interpreter_value_option(result, ir, valid ? &payload : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * Byte offsets. A boundary of a text is 0, its length, or the offset of a
 * byte that does not continue a character; for valid UTF-8 that is a
 * position between two characters. The prelude's `requires` clauses keep
 * every offset the functions below are given in range.
 */
static bool text_is_boundary(const BoneInterpreterText *text, int64_t offset) {
    if (offset < 0 || (uint64_t)offset > text->length) return false;
    return (size_t)offset == text->length
        || ((unsigned char)text->bytes[offset] & 0xC0) != 0x80;
}

static bool text_matches_at(const BoneInterpreterText *text, size_t offset,
    const BoneInterpreterText *needle) {
    return needle->length <= text->length - offset
        && (needle->length == 0 || memcmp(text->bytes + offset, needle->bytes,
            needle->length) == 0);
}

/* The bytes from start up to end, which are offsets in the text. */
static bool text_slice(Interpreter *interpreter, const BoneInterpreterText *text,
    int64_t start, int64_t end, BoneSpan span, BoneInterpreterValue *result) {
    size_t length = (size_t)(end - start);
    if (!bone_interpreter_charge_values(interpreter, span, 1)
        || !bone_interpreter_charge_text(interpreter, span, length)) return false;
    if (!bone_interpreter_value_text(result, text->bytes + start, length)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * The least position at or after start where the needle's bytes occur, or
 * none; in a text (`boundaries`) the occurrence must start and end on a
 * boundary. A step is charged for each position the needle is compared at.
 */
static bool text_find_from(Interpreter *interpreter, const BoneInterpreterText *text,
    const BoneInterpreterText *needle, int64_t start, bool boundaries, BoneSpan span,
    BoneInterpreterValue *result) {
    const BoneIr *ir = interpreter->request->ir;
    bool found = false;
    size_t position = (size_t)start;
    for (; needle->length <= text->length - position; ++position) {
        if (boundaries && !text_is_boundary(text, (int64_t)position)) continue;
        if (!bone_interpreter_charge_steps(interpreter, span, 1)) return false;
        found = text_matches_at(text, position, needle)
            && (!boundaries || text_is_boundary(text, (int64_t)(position + needle->length)));
        if (found) break;
    }
    BoneInterpreterValue payload;
    bone_interpreter_value_int64(&payload, found ? (int64_t)position : 0);
    if (!bone_interpreter_charge_values(interpreter, span, found ? 2 : 1)) return false;
    if (!bone_interpreter_value_option(result, ir, found ? &payload : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/* Whether the bytes are well-formed UTF-8: shortest encodings of scalar
   values, no surrogates, nothing above U+10FFFF. */
static bool utf8_valid(const BoneInterpreterText *bytes) {
    const unsigned char *at = (const unsigned char *)bytes->bytes;
    size_t index = 0;
    while (index < bytes->length) {
        unsigned char lead = at[index];
        size_t follow = 0;
        unsigned char low = 0x80;
        unsigned char high = 0xBF;
        if (lead < 0x80) {
            follow = 0;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            follow = 1;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            follow = 2;
            if (lead == 0xE0) low = 0xA0;
            if (lead == 0xED) high = 0x9F;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            follow = 3;
            if (lead == 0xF0) low = 0x90;
            if (lead == 0xF4) high = 0x8F;
        } else {
            return false;
        }
        if (follow >= bytes->length - index) return false;
        for (size_t next = 1; next <= follow; ++next) {
            unsigned char byte = at[index + next];
            if (byte < (next == 1 ? low : 0x80) || byte > (next == 1 ? high : 0xBF)) {
                return false;
            }
        }
        index += follow + 1;
    }
    return true;
}

/* `to_text(bytes)`: the same bytes as a text when they are valid UTF-8, else
   none. A step is charged per 64 bytes validated. */
static bool bytes_to_text(Interpreter *interpreter, const BoneInterpreterValue *bytes,
    BoneSpan span, BoneInterpreterValue *result) {
    const BoneIr *ir = interpreter->request->ir;
    if (!bone_interpreter_charge_steps(interpreter, span, (bytes->as.text.length + 63) / 64)) {
        return false;
    }
    bool valid = utf8_valid(&bytes->as.text);
    BoneInterpreterValue payload = *bytes;
    payload.kind = BONE_INTERPRETER_VALUE_TEXT;
    if (!bone_interpreter_charge_values(interpreter, span, valid ? 2 : 1)) return false;
    if (!bone_interpreter_value_option(result, ir, valid ? &payload : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/*
 * Lists and maps
 *
 * A list or map value points at a storage that other values may share (see
 * BoneInterpreterCollection). Reading never copies. Writing through a `var`
 * or `inout` place first makes every list and map on the way to the written
 * slot the only holder of its storage, copying a shared one once, and then
 * writes in place; so a loop that assigns to elements or appends takes time
 * linear in the number of operations, and no holder of the old storage ever
 * sees the change.
 *
 * A map keeps its entries in insertion order and finds a key through its
 * index, a hash table of entry positions with linear probing that is built
 * on the first lookup and kept at most half full: an entry added to a map
 * goes into the index, or drops it when it would be fuller, to be built
 * again twice as large. A copy or a map `remove` builds has no index yet.
 *
 * Budgets: a storage counts one value node, building or copying one counts a
 * node and a step per item, and looking a key up in a map counts a step per
 * key it is compared with.
 */

static size_t collection_items(const BoneInterpreterCollection *collection, bool map) {
    return map ? 2 * collection->count : collection->count;
}

/* A storage with room for `capacity` items, held once. */
static BoneInterpreterCollection *collection_new(size_t capacity) {
    BoneInterpreterCollection *collection = calloc(1, sizeof(*collection));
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

void bone_interpreter_collection_release(BoneInterpreterCollection *collection, bool map) {
    if (collection == NULL || collection->references == 0
        || --collection->references != 0) return;
    size_t items = collection_items(collection, map);
    for (size_t index = 0; index < items; ++index) {
        bone_interpreter_value_free(&collection->items[index]);
    }
    free(collection->items);
    free(collection->index);
    free(collection);
}

static void collection_adopt(BoneInterpreterValue *value, BoneInterpreterCollection *collection,
    bool map) {
    bone_interpreter_value_init(value);
    value->kind = map ? BONE_INTERPRETER_VALUE_MAP : BONE_INTERPRETER_VALUE_LIST;
    value->as.collection = collection;
}

/* Room for `items` items in a storage held once, growing by doubling. */
static bool collection_reserve(Interpreter *interpreter, BoneInterpreterCollection *collection,
    size_t items, BoneSpan span) {
    if (items <= collection->capacity) return true;
    size_t capacity = collection->capacity < 4 ? 4 : collection->capacity;
    while (capacity < items) {
        if (capacity > SIZE_MAX / 2 / sizeof(*collection->items)) {
            return allocation_failed(interpreter, span);
        }
        capacity *= 2;
    }
    BoneInterpreterValue *grown = realloc(collection->items,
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
static BoneInterpreterValue *items_at(const BoneInterpreterCollection *collection,
    size_t offset) {
    return collection->items == NULL ? NULL : collection->items + offset;
}

/* Copies `count` items for the program to hold, charged as built values. */
static bool items_copy(Interpreter *interpreter, BoneInterpreterValue *destination,
    const BoneInterpreterValue *source, size_t count, BoneSpan span) {
    if (!bone_interpreter_charge_values(interpreter, span, count)
        || !bone_interpreter_charge_steps(interpreter, span, count)) return false;
    for (size_t index = 0; index < count; ++index) {
        if (!bone_interpreter_value_clone(&destination[index], &source[index])) {
            return allocation_failed(interpreter, span);
        }
    }
    return true;
}

/* Makes a list or map value the only holder of its storage. */
static bool collection_own(Interpreter *interpreter, BoneInterpreterValue *value,
    BoneSpan span) {
    BoneInterpreterCollection *shared = value->as.collection;
    if (shared->references == 1) return true;
    bool map = value->kind == BONE_INTERPRETER_VALUE_MAP;
    size_t items = collection_items(shared, map);
    BoneInterpreterCollection *own = collection_new(items);
    if (own == NULL) return allocation_failed(interpreter, span);
    own->count = shared->count;
    if (!bone_interpreter_charge_values(interpreter, span, 1)
        || !items_copy(interpreter, own->items, shared->items, items, span)) {
        bone_interpreter_collection_release(own, map);
        return false;
    }
    --shared->references;
    value->as.collection = own;
    return true;
}

bool bone_interpreter_map_index(BoneInterpreterCollection *map) {
    if (map->index != NULL) return true;
    size_t size = 8;
    while (size / 4 < map->count) {
        if (size > SIZE_MAX / 2 / sizeof(*map->index)) return false;
        size *= 2;
    }
    size_t *index = calloc(size, sizeof(*index));
    if (index == NULL) return false;
    for (size_t entry = 0; entry < map->count; ++entry) {
        uint64_t hash = 0;
        if (!bone_interpreter_value_hash(&map->items[2 * entry], &hash)) {
            free(index);
            return false;
        }
        size_t slot = (size_t)hash & (size - 1);
        while (index[slot] != 0) slot = (slot + 1) & (size - 1);
        index[slot] = entry + 1;
    }
    map->index = index;
    map->index_size = size;
    return true;
}

/* Finds the entry of a map with a key equal to `key`. `slot`, when given, is
   set to the slot of the index that holds the entry, or that an entry for
   the key would take. */
static bool map_find(Interpreter *interpreter, BoneInterpreterCollection *map,
    const BoneInterpreterValue *key, BoneSpan span, size_t *entry, bool *found,
    size_t **slot) {
    uint64_t hash = 0;
    if (!bone_interpreter_map_index(map) || !bone_interpreter_value_hash(key, &hash)) {
        return allocation_failed(interpreter, span);
    }
    size_t mask = map->index_size - 1;
    size_t at = (size_t)hash & mask;
    size_t compared = 0;
    *found = false;
    for (; map->index[at] != 0; at = (at + 1) & mask) {
        bool supported = true;
        ++compared;
        if (bone_interpreter_values_equal(&map->items[2 * (map->index[at] - 1)], key,
                &supported)) {
            *entry = map->index[at] - 1;
            *found = true;
            break;
        }
    }
    if (slot != NULL) *slot = &map->index[at];
    return bone_interpreter_charge_steps(interpreter, span, compared);
}

/* Records in the index the entry just added at the end of a map, whose key
   map_find gave `slot` for. */
static void map_indexed(BoneInterpreterCollection *map, size_t *slot) {
    if (2 * map->count <= map->index_size) {
        *slot = map->count;
        return;
    }
    free(map->index);
    map->index = NULL;
    map->index_size = 0;
}

bool bone_interpreter_list_concat(Interpreter *interpreter, const BoneInterpreterValue *left,
    const BoneInterpreterValue *right, BoneSpan span, BoneInterpreterValue *output) {
    const BoneInterpreterCollection *a = left->as.collection;
    const BoneInterpreterCollection *b = right->as.collection;
    if (a->count > SIZE_MAX - b->count) return allocation_failed(interpreter, span);
    BoneInterpreterCollection *joined = collection_new(a->count + b->count);
    if (joined == NULL) return allocation_failed(interpreter, span);
    if (!items_copy(interpreter, joined->items, a->items, a->count, span)
        || !items_copy(interpreter, items_at(joined, a->count), b->items, b->count, span)) {
        joined->count = a->count + b->count;
        bone_interpreter_collection_release(joined, false);
        return false;
    }
    joined->count = a->count + b->count;
    collection_adopt(output, joined, false);
    return true;
}

/* Appends the items of `more` to a list, in place when the list is held once.
   The items are moved out of `more` when nothing else holds it. */
static bool list_append(Interpreter *interpreter, BoneInterpreterValue *list,
    BoneInterpreterValue *more, BoneSpan span) {
    BoneInterpreterCollection *source = more->as.collection;
    size_t added = source->count;
    if (!collection_own(interpreter, list, span)) return false;
    BoneInterpreterCollection *target = list->as.collection;
    if (target->count > SIZE_MAX - added
        || !collection_reserve(interpreter, target, target->count + added, span)) {
        return false;
    }
    if (source->references == 1) {
        if (!bone_interpreter_charge_steps(interpreter, span, added)) return false;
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

/*
 * A bytes literal: the elements in order, each a byte, or the run stops at
 * the first that is not one with BONE-RUNTIME-BYTE-OUT-OF-RANGE.
 */
static Flow bytes_literal(Interpreter *interpreter, const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    BoneIrSlice operands = expression->as.collection.operands;
    if (!bone_interpreter_charge_values(interpreter, expression->span, 1)
        || !bone_interpreter_charge_text(interpreter, expression->span, operands.count)) {
        return bone_interpreter_flow(FLOW_ERROR);
    }
    char *bytes = bone_interpreter_text_block(operands.count + 1);
    if (bytes == NULL) {
        (void)allocation_failed(interpreter, expression->span);
        return bone_interpreter_flow(FLOW_ERROR);
    }
    Flow output = bone_interpreter_flow(FLOW_VALUE);
    text_adopt(&output.value, bytes, 0);
    output.value.kind = BONE_INTERPRETER_VALUE_BYTES;
    for (size_t index = 0; index < operands.count; ++index) {
        BoneIrExpressionId element = ir->operands[operands.offset + index].value;
        Flow item = bone_interpreter_evaluate(interpreter, element);
        if (item.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&output.value);
            return item;
        }
        int64_t byte = item.value.as.integer;
        if (byte < 0 || byte > 255) {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_BYTE_OUT_OF_RANGE,
                ir->expressions[element].span, "%lld is not a byte (0 to 255)",
                (long long)byte);
            bone_interpreter_value_free(&output.value);
            return bone_interpreter_flow(FLOW_ERROR);
        }
        bytes[output.value.as.text.length++] = (char)byte;
    }
    bytes[output.value.as.text.length] = '\0';
    return output;
}

Flow bone_interpreter_collection(Interpreter *interpreter, const BoneIrExpression *expression) {
    const BoneIr *ir = interpreter->request->ir;
    if (bone_ir_type_is_bytes(ir, expression->type)) return bytes_literal(interpreter, expression);
    bool map = expression->as.collection.is_map;
    BoneIrSlice operands = expression->as.collection.operands;
    BoneInterpreterCollection *collection = collection_new(operands.count);
    if (collection == NULL) {
        (void)allocation_failed(interpreter, expression->span);
        return bone_interpreter_flow(FLOW_ERROR);
    }
    Flow output = bone_interpreter_flow(FLOW_VALUE);
    collection_adopt(&output.value, collection, map);
    BoneInterpreterValue key;
    bone_interpreter_value_init(&key);
    for (size_t index = 0; index < operands.count; ++index) {
        Flow item = bone_interpreter_evaluate(interpreter,
            ir->operands[operands.offset + index].value);
        if (item.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&key);
            bone_interpreter_value_free(&output.value);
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
            size_t *slot = NULL;
            if (!map_find(interpreter, collection, &key, expression->span, &entry, &found,
                    &slot)) {
                bone_interpreter_value_free(&key);
                bone_interpreter_value_free(&item.value);
                bone_interpreter_value_free(&output.value);
                return bone_interpreter_flow(FLOW_ERROR);
            }
            if (found) {
                bone_interpreter_value_free(&key);
                bone_interpreter_value_free(&collection->items[2 * entry + 1]);
                collection->items[2 * entry + 1] = item.value;
            } else {
                collection->items[2 * collection->count] = key;
                collection->items[2 * collection->count + 1] = item.value;
                ++collection->count;
                map_indexed(collection, slot);
            }
            bone_interpreter_value_init(&key);
        }
    }
    if (!bone_interpreter_charge_values(interpreter, expression->span, 1)) {
        bone_interpreter_value_free(&output.value);
        return bone_interpreter_flow(FLOW_ERROR);
    }
    return output;
}

/* Places with `base[index]` steps */

bool bone_interpreter_place_indexed(const BoneIr *ir, const BoneIrPlace *place) {
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (ir->projections[place->projections.offset + index].kind
            == BONE_IR_PROJECTION_INDEX) return true;
    }
    return false;
}

/* The index or key of each `base[index]` step of a place, by projection;
   and the byte a read of `bytes[index]` gives, which no value holds. */
typedef struct {
    BoneInterpreterValue *values;
    size_t count;
    BoneInterpreterValue byte;
} PlaceKeys;

static void keys_free(PlaceKeys *keys) {
    for (size_t index = 0; index < keys->count; ++index) {
        bone_interpreter_value_free(&keys->values[index]);
    }
    free(keys->values);
    keys->values = NULL;
    keys->count = 0;
}

/* Evaluates the index expressions of a place once, in written order. */
static Flow keys_evaluate(Interpreter *interpreter, const BoneIrPlace *place,
    PlaceKeys *keys) {
    const BoneIr *ir = interpreter->request->ir;
    keys->count = place->projections.count;
    keys->values = keys->count == 0 ? NULL : calloc(keys->count, sizeof(*keys->values));
    if (keys->count != 0 && keys->values == NULL) {
        keys->count = 0;
        (void)allocation_failed(interpreter, place->root_span);
        return bone_interpreter_flow(FLOW_ERROR);
    }
    for (size_t index = 0; index < keys->count; ++index) {
        const BoneIrProjection *projection
            = &ir->projections[place->projections.offset + index];
        if (projection->kind != BONE_IR_PROJECTION_INDEX) continue;
        Flow key = bone_interpreter_evaluate(interpreter, projection->index);
        if (key.kind != FLOW_VALUE) {
            keys_free(keys);
            return key;
        }
        keys->values[index] = key.value;
    }
    Flow done = bone_interpreter_flow(FLOW_VALUE);
    (void)bone_interpreter_value_unit(&done.value);
    return done;
}

typedef enum {
    PLACE_READ,
    /* The slot is about to be written: every value on the way is made the only
       holder of its parts and storage. */
    PLACE_WRITE,
    /* As PLACE_WRITE, and a key the last step's map lacks gets a new entry. */
    PLACE_INSERT,
} PlaceUse;

/*
 * The slot a place selects under `root`. An index outside a list, or a key a
 * map has no entry for, is a defect; NULL is returned once it is recorded.
 */
static BoneInterpreterValue *place_slot(Interpreter *interpreter, BoneInterpreterValue *root,
    const BoneIrPlace *place, PlaceKeys *keys, PlaceUse use) {
    const BoneIr *ir = interpreter->request->ir;
    BoneInterpreterValue *slot = root;
    for (size_t index = 0; slot != NULL && index < place->projections.count; ++index) {
        const BoneIrProjection *projection
            = &ir->projections[place->projections.offset + index];
        if (projection->kind != BONE_IR_PROJECTION_INDEX) {
            if (slot->kind == BONE_INTERPRETER_VALUE_INVALID) return NULL;
            if (use != PLACE_READ && !bone_interpreter_value_own(slot)) {
                (void)allocation_failed(interpreter, projection->span);
                return NULL;
            }
            slot = bone_interpreter_place_part(interpreter, slot, projection);
            continue;
        }
        const BoneInterpreterValue *key = &keys->values[index];
        if (slot->kind == BONE_INTERPRETER_VALUE_BYTES && use == PLACE_READ
            && key->kind == BONE_INTERPRETER_VALUE_INT64) {
            /* Bytes are read only: `bytes[index]` is never written. */
            const BoneInterpreterText *bytes = &slot->as.text;
            if (key->as.integer < 0 || (uint64_t)key->as.integer >= bytes->length) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_INDEX_OUT_OF_RANGE,
                    projection->span, "index %lld is out of range for bytes of length %zu",
                    (long long)key->as.integer, bytes->length);
                return NULL;
            }
            bone_interpreter_value_int64(&keys->byte,
                (unsigned char)bytes->bytes[key->as.integer]);
            slot = &keys->byte;
            continue;
        }
        if ((slot->kind != BONE_INTERPRETER_VALUE_LIST
                && slot->kind != BONE_INTERPRETER_VALUE_MAP)
            || (use != PLACE_READ && !collection_own(interpreter, slot, projection->span))) {
            slot = NULL;
            break;
        }
        BoneInterpreterCollection *collection = slot->as.collection;
        if (slot->kind == BONE_INTERPRETER_VALUE_LIST) {
            if (key->kind != BONE_INTERPRETER_VALUE_INT64) {
                slot = NULL;
                break;
            }
            if (key->as.integer < 0 || (uint64_t)key->as.integer >= collection->count) {
                bone_interpreter_fail(interpreter, BONE_INTERPRETER_INDEX_OUT_OF_RANGE,
                    projection->span, "index %lld is out of range for a list of length %zu",
                    (long long)key->as.integer, collection->count);
                return NULL;
            }
            slot = &collection->items[key->as.integer];
            continue;
        }
        size_t entry = 0;
        bool found = false;
        size_t *index_slot = NULL;
        if (!map_find(interpreter, collection, key, projection->span, &entry, &found,
                use == PLACE_INSERT ? &index_slot : NULL)) {
            return NULL;
        }
        if (found) {
            slot = &collection->items[2 * entry + 1];
        } else if (use == PLACE_INSERT && index + 1 == place->projections.count) {
            if (!collection_reserve(interpreter, collection, 2 * collection->count + 2,
                    projection->span)
                || !bone_interpreter_clone(interpreter, projection->span,
                    &collection->items[2 * collection->count], key)) return NULL;
            slot = &collection->items[2 * collection->count + 1];
            bone_interpreter_value_init(slot);
            ++collection->count;
            map_indexed(collection, index_slot);
            return slot;
        } else {
            bone_interpreter_fail(interpreter, BONE_INTERPRETER_KEY_NOT_FOUND,
                projection->span, "the map has no entry for this key");
            return NULL;
        }
    }
    return slot;
}

Flow bone_interpreter_read_indexed(Interpreter *interpreter,
    const BoneIrExpression *expression, const BoneIrPlace *place) {
    const BoneIr *ir = interpreter->request->ir;
    Flow error = bone_interpreter_flow(FLOW_ERROR);
    for (size_t index = 0; index < place->projections.count; ++index) {
        if (!bone_interpreter_charge_steps(interpreter,
                ir->projections[place->projections.offset + index].span, 1)) return error;
    }
    /* The base is evaluated first, then the indexes in written order. */
    Flow base = bone_interpreter_flow(FLOW_VALUE);
    if (place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
        base = bone_interpreter_evaluate(interpreter, place->temporary);
        if (base.kind != FLOW_VALUE) return base;
    }
    PlaceKeys keys = {0};
    Flow evaluated = keys_evaluate(interpreter, place, &keys);
    if (evaluated.kind != FLOW_VALUE) {
        bone_interpreter_value_free(&base.value);
        return evaluated;
    }
    BoneInterpreterValue *root = place->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY
        ? &base.value : bone_interpreter_local(interpreter, place->local);
    Flow output = bone_interpreter_flow(FLOW_VALUE);
    BoneInterpreterValue *slot = place_slot(interpreter, root, place, &keys, PLACE_READ);
    if (slot == NULL
        || !bone_interpreter_clone(interpreter, expression->span, &output.value, slot)) {
        output.kind = FLOW_ERROR;
    }
    keys_free(&keys);
    bone_interpreter_value_free(&base.value);
    return output;
}

/* Replaces what a slot holds, taking `value`. */
static void slot_store(BoneInterpreterValue *slot, BoneInterpreterValue *value) {
    bone_interpreter_value_free(slot);
    *slot = *value;
    bone_interpreter_value_init(value);
}

/*
 * `place += right` for a text place whose right-hand side cannot change what
 * the local holds: the text the place holds when the right-hand side has run
 * is the text it held before, and is extended where it is.
 */
static bool assign_text_append(Interpreter *interpreter, const BoneIrStatement *statement,
    const BoneIrPlace *place, PlaceKeys *keys, Flow *interrupted) {
    BoneSpan span = statement->span;
    Flow right = bone_interpreter_evaluate(interpreter, statement->expression);
    if (right.kind != FLOW_VALUE) {
        *interrupted = right;
        return false;
    }
    BoneInterpreterValue *root = bone_interpreter_local(interpreter, place->local);
    BoneInterpreterValue *slot = !bone_interpreter_charge_place(interpreter, place, span) ? NULL
        : place_slot(interpreter, root, place, keys, PLACE_WRITE);
    bool stored = slot != NULL
        && text_append(interpreter, &slot->as.text, &right.value.as.text, span);
    bone_interpreter_value_free(&right.value);
    return stored;
}

/*
 * `place op= right`, which means `place = place op right` with the place read
 * before the right-hand side runs. `+=` on a list appends in place when the
 * right-hand side left the list as it was read, and on a text when the
 * right-hand side cannot change the place.
 */
static bool assign_compound(Interpreter *interpreter, const BoneIrStatement *statement,
    const BoneIrPlace *place, PlaceKeys *keys, Flow *interrupted) {
    BoneSpan span = statement->span;
    BoneInterpreterValue *root = bone_interpreter_local(interpreter, place->local);
    BoneInterpreterValue *slot = place_slot(interpreter, root, place, keys, PLACE_READ);
    if (slot != NULL && (slot->kind == BONE_INTERPRETER_VALUE_TEXT
            || slot->kind == BONE_INTERPRETER_VALUE_BYTES)
        && !bone_ir_expression_assigns(interpreter->request->ir, statement->expression,
            place->local, NULL)) {
        return assign_text_append(interpreter, statement, place, keys, interrupted);
    }
    BoneInterpreterValue before;
    bone_interpreter_value_init(&before);
    if (slot == NULL || !bone_interpreter_value_clone(&before, slot)) return false;
    Flow right = bone_interpreter_evaluate(interpreter, statement->expression);
    if (right.kind != FLOW_VALUE) {
        bone_interpreter_value_free(&before);
        *interrupted = right;
        return false;
    }
    BoneInterpreterValue result;
    bone_interpreter_value_init(&result);
    bool computed = false;
    bool append = false;
    int64_t integer = 0;
    if (before.kind == BONE_INTERPRETER_VALUE_INT64) {
        computed = bone_interpreter_compound_integer(interpreter, statement->operator_kind,
                before.as.integer, right.value.as.integer, span, &integer)
            && bone_interpreter_value_int64(&result, integer);
    } else if (before.kind == BONE_INTERPRETER_VALUE_TEXT
        || before.kind == BONE_INTERPRETER_VALUE_BYTES) {
        computed = bone_interpreter_text_binary(interpreter, BONE_TOKEN_PLUS,
            &before.as.text, &right.value.as.text, span, &result);
        if (computed) result.kind = before.kind;
    } else {
        computed = append = true;
    }
    root = bone_interpreter_local(interpreter, place->local);
    slot = !computed
            || !bone_interpreter_charge_place(interpreter, place, span) ? NULL
        : place_slot(interpreter, root, place, keys, PLACE_WRITE);
    bool stored = slot != NULL;
    if (stored && append && slot->kind == BONE_INTERPRETER_VALUE_LIST
        && slot->as.collection == before.as.collection) {
        /* Nothing but the place and what was read of it need hold the list. */
        bone_interpreter_value_free(&before);
        stored = list_append(interpreter, slot, &right.value, span);
    } else if (stored && append) {
        stored = bone_interpreter_list_concat(interpreter, &before, &right.value, span, &result)
            && bone_interpreter_charge_values(interpreter, span, 1);
        if (stored) slot_store(slot, &result);
    } else if (stored) {
        slot_store(slot, &result);
    }
    bone_interpreter_value_free(&result);
    bone_interpreter_value_free(&before);
    bone_interpreter_value_free(&right.value);
    return stored;
}

Flow bone_interpreter_assign(Interpreter *interpreter, const BoneIrStatement *statement) {
    const BoneIr *ir = interpreter->request->ir;
    Flow error = bone_interpreter_flow(FLOW_ERROR);
    const BoneIrPlace *place = &ir->places[ir->expressions[statement->target].as.place];
    /* The indexes of the target are evaluated before the right-hand side. */
    PlaceKeys keys = {0};
    Flow evaluated = keys_evaluate(interpreter, place, &keys);
    if (evaluated.kind != FLOW_VALUE) return evaluated;
    Flow interrupted = error;
    bool stored = false;
    if (statement->operator_kind != BONE_TOKEN_EQUAL) {
        stored = bone_interpreter_charge_place(interpreter, place, statement->span)
            && assign_compound(interpreter, statement, place, &keys, &interrupted);
    } else {
        Flow value = bone_interpreter_evaluate(interpreter, statement->expression);
        if (value.kind != FLOW_VALUE) {
            interrupted = value;
        } else if (!bone_interpreter_charge_place(interpreter, place, statement->span)) {
            bone_interpreter_value_free(&value.value);
        } else if (!bone_interpreter_place_indexed(ir, place)) {
            /* A local or a part of one that no list or map lies on the way to. */
            stored = bone_interpreter_update_place(interpreter, place, &value.value);
        } else {
            BoneInterpreterValue *root = bone_interpreter_local(interpreter, place->local);
            BoneInterpreterValue *slot
                = place_slot(interpreter, root, place, &keys, PLACE_INSERT);
            stored = slot != NULL;
            if (stored) slot_store(slot, &value.value);
            bone_interpreter_value_free(&value.value);
        }
    }
    keys_free(&keys);
    if (!stored) return interrupted;
    Flow done = bone_interpreter_flow(FLOW_VALUE);
    (void)bone_interpreter_value_unit(&done.value);
    return done;
}

/* Iteration */

/* Binds what the iteration's pattern takes from one element. A map entry is
   matched as its key and its value, without building the tuple. */
static bool iteration_bind(Interpreter *interpreter, const BoneIrExpression *expression,
    const BoneInterpreterValue *element, const BoneInterpreterValue *value) {
    const BoneIr *ir = interpreter->request->ir;
    BoneIrSlice bindings = expression->as.iteration.bindings;
    const BoneIrPattern *pattern = &ir->patterns[expression->as.iteration.pattern];
    const BoneInterpreterValue *few[4] = {NULL, NULL, NULL, NULL};
    const BoneInterpreterValue **leaves = bindings.count <= 4 ? few
        : calloc(bindings.count, sizeof(*leaves));
    if (leaves == NULL) return false;
    size_t leaf_count = 0;
    bool matched = true;
    if (value == NULL) {
        matched = bone_interpreter_match(interpreter, expression->as.iteration.pattern,
            element, leaves, &leaf_count, bindings.count) >= 0;
    } else {
        /* A map entry's pattern is always a pair, `(key, value)`. */
        for (size_t part = 0; matched && part < 2; ++part) {
            matched = bone_interpreter_match(interpreter,
                ir->pattern_children[pattern->children.offset + part].pattern,
                part == 0 ? element : value, leaves, &leaf_count, bindings.count) >= 0;
        }
    }
    for (size_t index = 0; matched && index < bindings.count; ++index) {
        if (!bone_interpreter_bind(interpreter, ir->roots[bindings.offset + index],
                leaves[index], pattern->span)) {
            bone_interpreter_unbind(interpreter, expression->as.iteration.cleanup);
            matched = false;
        }
    }
    if (leaves != few) free(leaves);
    return matched;
}

/*
 * What is gone through is evaluated once and held for the whole iteration,
 * so nothing the body does to the variable it came from changes what is
 * visited; the number of iterations is fixed here.
 */
Flow bone_interpreter_iteration(Interpreter *interpreter, const BoneIrExpression *expression) {
    BoneIterationKind kind = expression->as.iteration.kind;
    Flow source = bone_interpreter_evaluate(interpreter, expression->as.iteration.source);
    if (source.kind != FLOW_VALUE) return source;
    bool range = expression->as.iteration.range_end != BONE_IR_NONE;
    int64_t first = 0;
    int64_t count = 0;
    bool map = source.value.kind == BONE_INTERPRETER_VALUE_MAP;
    bool bytes = source.value.kind == BONE_INTERPRETER_VALUE_BYTES;
    if (range) {
        Flow end = bone_interpreter_evaluate(interpreter, expression->as.iteration.range_end);
        if (end.kind != FLOW_VALUE) {
            bone_interpreter_value_free(&source.value);
            return end;
        }
        first = source.value.as.integer;
        /* Counted unsigned: the distance between two Int64 values always
           fits. One beyond Int64 is more iterations than any budget allows,
           and the step limit ends such a loop long before the count does. */
        uint64_t distance = end.value.as.integer > first
            ? (uint64_t)end.value.as.integer - (uint64_t)first : 0;
        count = distance > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)distance;
        bone_interpreter_value_free(&end.value);
    } else if (bytes) {
        count = (int64_t)source.value.as.text.length;
    } else {
        count = (int64_t)source.value.as.collection->count;
    }
    Flow output = bone_interpreter_flow(FLOW_VALUE);
    bool decided = kind == BONE_ITERATION_ALL;
    int64_t total = 0;
    bool complete = true;
    for (int64_t index = 0; complete && index < count; ++index) {
        BoneInterpreterValue number;
        const BoneInterpreterValue *element = &number;
        const BoneInterpreterValue *value = NULL;
        if (range) {
            (void)bone_interpreter_value_int64(&number, (int64_t)((uint64_t)first
                + (uint64_t)index));
        } else if (bytes) {
            /* Each byte is an Int64 from 0 to 255. */
            (void)bone_interpreter_value_int64(&number,
                (unsigned char)source.value.as.text.bytes[index]);
        } else if (map) {
            element = &source.value.as.collection->items[2 * index];
            value = &source.value.as.collection->items[2 * index + 1];
        } else {
            element = &source.value.as.collection->items[index];
        }
        if (!bone_interpreter_charge_steps(interpreter, expression->span, 1)
            || !iteration_bind(interpreter, expression, element, value)) {
            output.kind = FLOW_ERROR;
            break;
        }
        Flow body = bone_interpreter_evaluate(interpreter, expression->as.iteration.body);
        bone_interpreter_unbind(interpreter, expression->as.iteration.cleanup);
        if (kind == BONE_ITERATION_FOR) {
            if (body.kind == FLOW_BREAK) complete = false;
            if (body.kind == FLOW_VALUE || body.kind == FLOW_CONTINUE
                || body.kind == FLOW_BREAK) {
                bone_interpreter_value_free(&body.value);
                continue;
            }
            /* A return, a failure or a defect leaves the loop with it. */
            output = body;
            bone_interpreter_value_free(&source.value);
            return output;
        }
        if (body.kind != FLOW_VALUE) {
            output = body;
            bone_interpreter_value_free(&source.value);
            return output;
        }
        if (kind == BONE_ITERATION_SUM) {
            if (!bone_interpreter_compound_integer(interpreter, BONE_TOKEN_PLUS_EQUAL, total,
                    body.value.as.integer, expression->span, &total)) {
                output.kind = FLOW_ERROR;
                complete = false;
            }
        } else if (kind == BONE_ITERATION_COUNT) {
            total += body.value.as.boolean ? 1 : 0;
        } else if (body.value.as.boolean != (kind == BONE_ITERATION_ALL)) {
            /* The first element that decides `all` or `any` ends it. */
            decided = kind == BONE_ITERATION_ANY;
            complete = false;
        }
        bone_interpreter_value_free(&body.value);
    }
    bone_interpreter_value_free(&source.value);
    if (output.kind != FLOW_VALUE) return output;
    if (!bone_interpreter_charge_values(interpreter, expression->span, 1)) {
        return bone_interpreter_flow(FLOW_ERROR);
    }
    if (kind == BONE_ITERATION_FOR) (void)bone_interpreter_value_unit(&output.value);
    else if (kind == BONE_ITERATION_ALL || kind == BONE_ITERATION_ANY) {
        (void)bone_interpreter_value_bool(&output.value, decided);
    } else (void)bone_interpreter_value_int64(&output.value, total);
    return output;
}

/* Intrinsics */

/* `get(map, key)`: some(value) when the map has an entry for the key. */
static bool map_get(Interpreter *interpreter, BoneInterpreterCollection *map,
    const BoneInterpreterValue *key, BoneSpan span, BoneInterpreterValue *result) {
    size_t entry = 0;
    bool found = false;
    if (!map_find(interpreter, map, key, span, &entry, &found, NULL)
        || !bone_interpreter_charge_values(interpreter, span, 1)) return false;
    if (!bone_interpreter_value_option(result, interpreter->request->ir,
            found ? &map->items[2 * entry + 1] : NULL)) {
        return allocation_failed(interpreter, span);
    }
    return true;
}

/* `remove(map, key)`: the map without the key's entry, the others in their
   order; the map itself when it has no such entry. */
static bool map_remove(Interpreter *interpreter, const BoneInterpreterValue *map,
    const BoneInterpreterValue *key, BoneSpan span, BoneInterpreterValue *result) {
    BoneInterpreterCollection *source = map->as.collection;
    size_t entry = 0;
    bool found = false;
    if (!map_find(interpreter, source, key, span, &entry, &found, NULL)) return false;
    if (!found) {
        if (!bone_interpreter_value_clone(result, map)) {
            return allocation_failed(interpreter, span);
        }
        return bone_interpreter_charge_values(interpreter, span, 1);
    }
    BoneInterpreterCollection *rest = collection_new(2 * (source->count - 1));
    if (rest == NULL) return allocation_failed(interpreter, span);
    collection_adopt(result, rest, true);
    if (!bone_interpreter_charge_values(interpreter, span, 1)
        || !items_copy(interpreter, rest->items, source->items, 2 * entry, span)) {
        bone_interpreter_value_free(result);
        return false;
    }
    rest->count = entry;
    if (!items_copy(interpreter, items_at(rest, 2 * entry), source->items + 2 * entry + 2,
            2 * (source->count - 1 - entry), span)) {
        bone_interpreter_value_free(result);
        return false;
    }
    rest->count = source->count - 1;
    return true;
}

/* The bit operations act on the 64-bit two's complement pattern, so they are
   done on uint64_t; a shift amount is 0 to 63 by the prelude's `requires`. */
static int64_t int_bits(BoneIntrinsic intrinsic, int64_t left, int64_t right) {
    uint64_t a = (uint64_t)left;
    uint64_t b = (uint64_t)right;
    switch (intrinsic) {
        case BONE_INTRINSIC_INT_BIT_AND: return (int64_t)(a & b);
        case BONE_INTRINSIC_INT_BIT_OR: return (int64_t)(a | b);
        case BONE_INTRINSIC_INT_BIT_XOR: return (int64_t)(a ^ b);
        case BONE_INTRINSIC_INT_BIT_NOT: return (int64_t)~a;
        case BONE_INTRINSIC_INT_SHIFT_LEFT: return (int64_t)(a << b);
        case BONE_INTRINSIC_INT_SHIFT_RIGHT_LOGICAL: return (int64_t)(a >> b);
        default:
            /* Arithmetic: copies of the sign bit enter from the left. */
            return (int64_t)(left < 0 ? ~(~a >> b) : a >> b);
    }
}

bool bone_interpreter_intrinsic(Interpreter *interpreter, BoneIntrinsic intrinsic,
    const BoneInterpreterValue *arguments, BoneSpan span,
    BoneInterpreterValue *result) {
    switch (intrinsic) {
        case BONE_INTRINSIC_INT_BIT_AND:
        case BONE_INTRINSIC_INT_BIT_OR:
        case BONE_INTRINSIC_INT_BIT_XOR:
        case BONE_INTRINSIC_INT_BIT_NOT:
        case BONE_INTRINSIC_INT_SHIFT_LEFT:
        case BONE_INTRINSIC_INT_SHIFT_RIGHT:
        case BONE_INTRINSIC_INT_SHIFT_RIGHT_LOGICAL:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_int64(result, int_bits(intrinsic,
                    arguments[0].as.integer,
                    intrinsic == BONE_INTRINSIC_INT_BIT_NOT ? 0 : arguments[1].as.integer));
        case BONE_INTRINSIC_TEXT_LENGTH:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_int64(result, text_length(&arguments[0].as.text));
        case BONE_INTRINSIC_INT_TO_TEXT:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && int_to_text(interpreter, arguments[0].as.integer, span, result);
        case BONE_INTRINSIC_TEXT_TO_INT:
            return text_to_int(interpreter, &arguments[0].as.text, span, result);
        case BONE_INTRINSIC_TEXT_BYTE_LENGTH:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_int64(result,
                    (int64_t)arguments[0].as.text.length);
        case BONE_INTRINSIC_TEXT_IS_BOUNDARY:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_bool(result, text_is_boundary(
                    &arguments[0].as.text, arguments[1].as.integer));
        case BONE_INTRINSIC_TEXT_MATCHES_AT:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_charge_steps(interpreter, span, 1)
                && bone_interpreter_value_bool(result, text_matches_at(
                    &arguments[0].as.text, (size_t)arguments[1].as.integer,
                    &arguments[2].as.text));
        case BONE_INTRINSIC_TEXT_SLICE:
            return text_slice(interpreter, &arguments[0].as.text, arguments[1].as.integer,
                arguments[2].as.integer, span, result);
        case BONE_INTRINSIC_TEXT_FIND_FROM:
        case BONE_INTRINSIC_BYTES_FIND_FROM:
            return text_find_from(interpreter, &arguments[0].as.text,
                &arguments[1].as.text, arguments[2].as.integer,
                intrinsic == BONE_INTRINSIC_TEXT_FIND_FROM, span, result);
        case BONE_INTRINSIC_TEXT_TO_BYTES:
            /* The same bytes, shared. */
            if (!bone_interpreter_charge_values(interpreter, span, 1)) return false;
            if (!bone_interpreter_value_clone(result, &arguments[0])) {
                return allocation_failed(interpreter, span);
            }
            result->kind = BONE_INTERPRETER_VALUE_BYTES;
            return true;
        case BONE_INTRINSIC_BYTES_SLICE:
            if (!text_slice(interpreter, &arguments[0].as.text, arguments[1].as.integer,
                    arguments[2].as.integer, span, result)) return false;
            result->kind = BONE_INTERPRETER_VALUE_BYTES;
            return true;
        case BONE_INTRINSIC_BYTES_TO_TEXT:
            return bytes_to_text(interpreter, &arguments[0], span, result);
        case BONE_INTRINSIC_BYTES_LENGTH:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_int64(result,
                    (int64_t)arguments[0].as.text.length);
        case BONE_INTRINSIC_LIST_LENGTH:
        case BONE_INTRINSIC_MAP_LENGTH:
            return bone_interpreter_charge_values(interpreter, span, 1)
                && bone_interpreter_value_int64(result,
                    (int64_t)arguments[0].as.collection->count);
        case BONE_INTRINSIC_MAP_GET:
            return map_get(interpreter, arguments[0].as.collection, &arguments[1], span,
                result);
        default:
            return map_remove(interpreter, &arguments[0], &arguments[1], span, result);
    }
}
