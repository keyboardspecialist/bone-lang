#include "wasm_emit_internal.h"

#include "program_description.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Concrete types and the structural equality the interpreter's value_equal()
 * implements. Values carry no type at run time, so `==` is compiled from the
 * operands' static type: scalars compare inline and every other type gets one
 * helper function, defined the first time an equality on that type is lowered.
 */

/* Concrete types */

static uint64_t type_hash(BoneIrTypeKind kind, BoneIrDefinitionId definition,
    const BoneWasmTypeId *arguments, size_t count) {
    uint64_t hash = bone_wasm_hash_bytes(BONE_WASM_HASH_SEED, &kind, sizeof(kind));
    hash = bone_wasm_hash_bytes(hash, &definition, sizeof(definition));
    return count == 0 ? hash : bone_wasm_hash_bytes(hash, arguments, count * sizeof(*arguments));
}

static uint64_t stored_type_hash(const BoneWasmEmitter *emitter, size_t id) {
    const BoneWasmType *type = &emitter->types[id];
    return type_hash(type->kind, type->definition, type->arguments, type->argument_count);
}

typedef struct {
    BoneIrTypeKind kind;
    BoneIrDefinitionId definition;
    const BoneWasmTypeId *arguments;
    size_t count;
} TypeKey;

static bool type_matches(const BoneWasmEmitter *emitter, size_t id, const void *key) {
    const TypeKey *wanted = key;
    const BoneWasmType *type = &emitter->types[id];
    return type->kind == wanted->kind && type->definition == wanted->definition
        && type->argument_count == wanted->count
        && (wanted->count == 0 || memcmp(type->arguments, wanted->arguments,
            wanted->count * sizeof(*wanted->arguments)) == 0);
}

static BoneWasmTypeId intern(BoneWasmEmitter *emitter, BoneIrTypeKind kind,
    BoneIrDefinitionId definition, const BoneWasmTypeId *arguments, size_t count) {
    if (!bone_wasm_index_table_reserve(emitter, &emitter->type_slots,
            &emitter->type_slot_count, emitter->type_count, stored_type_hash)) return 0;
    TypeKey key = {kind, definition, arguments, count};
    size_t *found = bone_wasm_index_table_find(emitter->type_slots, emitter->type_slot_count,
        type_hash(kind, definition, arguments, count), type_matches, emitter, &key);
    if (*found != SIZE_MAX) return *found;
    if (emitter->type_count == emitter->type_capacity) {
        size_t capacity = emitter->type_capacity == 0 ? 16 : emitter->type_capacity * 2;
        BoneWasmType *types = capacity > SIZE_MAX / sizeof(*types) ? NULL
            : realloc(emitter->types, capacity * sizeof(*types));
        if (types == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->types = types;
        emitter->type_capacity = capacity;
    }
    BoneWasmTypeId *copy = count == 0 ? NULL : malloc(count * sizeof(*copy));
    if (count != 0 && copy == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return 0;
    }
    if (count != 0) memcpy(copy, arguments, count * sizeof(*copy));
    emitter->types[emitter->type_count] = (BoneWasmType){
        .kind = kind, .definition = definition, .arguments = copy, .argument_count = count,
    };
    *found = emitter->type_count;
    return emitter->type_count++;
}

BoneWasmTypeId bone_wasm_type(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrTypeId type_id, BoneSpan span) {
    const BoneIr *ir = emitter->ir;
    const BoneIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case BONE_IR_TYPE_PARAMETER:
            if (env != NULL && type->definition >= env->offset
                && type->definition - env->offset < env->count) {
                return env->arguments[type->definition - env->offset];
            }
            (void)bone_wasm_unsupported(emitter, span, "a generic type parameter");
            return intern(emitter, BONE_IR_TYPE_NEVER, BONE_IR_NONE, NULL, 0);
        case BONE_IR_TYPE_SELF:
            if (env != NULL && env->has_self) return env->self;
            (void)bone_wasm_unsupported(emitter, span, "Self outside a trait implementation");
            return intern(emitter, BONE_IR_TYPE_NEVER, BONE_IR_NONE, NULL, 0);
        case BONE_IR_TYPE_NOMINAL:
        case BONE_IR_TYPE_TUPLE: {
            size_t count = type->argument_count;
            BoneWasmTypeId *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
            if (count != 0 && arguments == NULL) {
                (void)bone_wasm_internal_error(emitter, "out of memory");
                return 0;
            }
            for (size_t index = 0; index < count; ++index) {
                arguments[index] = bone_wasm_type(emitter, env,
                    ir->type_ids[type->argument_offset + index], span);
            }
            BoneWasmTypeId result = intern(emitter, type->kind,
                type->kind == BONE_IR_TYPE_NOMINAL ? type->definition : BONE_IR_NONE,
                arguments, count);
            free(arguments);
            return result;
        }
        default:
            /* Scalars, and function types, which have no structure the backend uses. */
            return intern(emitter, type->kind, BONE_IR_NONE, NULL, 0);
    }
}

BoneWasmTypeEnv bone_wasm_nominal_env(const BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneWasmType *type = &emitter->types[id];
    return (BoneWasmTypeEnv){
        .offset = emitter->ir->definitions[type->definition].generic_parameters.offset,
        .arguments = type->arguments,
        .count = type->argument_count,
    };
}

static bool type_is_intrinsic(const BoneWasmEmitter *emitter, BoneWasmTypeId id,
    BoneIntrinsic intrinsic) {
    const BoneWasmType *type = &emitter->types[id];
    return type->kind == BONE_IR_TYPE_NOMINAL
        && type->definition < emitter->ir->definition_count
        && emitter->ir->definitions[type->definition].intrinsic == intrinsic;
}

bool bone_wasm_type_is_list(const BoneWasmEmitter *emitter, BoneWasmTypeId type) {
    return type_is_intrinsic(emitter, type, BONE_INTRINSIC_LIST);
}

bool bone_wasm_type_is_map(const BoneWasmEmitter *emitter, BoneWasmTypeId type) {
    return type_is_intrinsic(emitter, type, BONE_INTRINSIC_MAP);
}

bool bone_wasm_type_is_bytes(const BoneWasmEmitter *emitter, BoneWasmTypeId type) {
    return type_is_intrinsic(emitter, type, BONE_INTRINSIC_BYTES);
}

bool bone_wasm_type_counted(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneWasmType *type = &emitter->types[id];
    switch (type->kind) {
        case BONE_IR_TYPE_TEXT:
        case BONE_IR_TYPE_TUPLE:
        case BONE_IR_TYPE_FUNCTION:
            return true;
        case BONE_IR_TYPE_NOMINAL: {
            const BoneIrDefinition *definition = &emitter->ir->definitions[type->definition];
            if (definition->kind != BONE_IR_DEFINITION_DISTINCT
                && definition->kind != BONE_IR_DEFINITION_REFINED) return true;
            /* The representation of the underlying type. */
            BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
            return bone_wasm_type_counted(emitter, bone_wasm_type(emitter, &env,
                definition->representation, definition->span));
        }
        default:
            return false;
    }
}

size_t bone_wasm_slots_shape(BoneWasmEmitter *emitter, const bool *counted, size_t count) {
    size_t mask_words = (count + 63) / 64;
    uint64_t *words = calloc(mask_words + 1, sizeof(*words));
    if (words == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return 0;
    }
    bool any = false;
    for (size_t slot = 0; slot < count; ++slot) {
        if (!counted[slot]) continue;
        words[1 + slot / 64] |= UINT64_C(1) << (slot % 64);
        any = true;
    }
    words[0] = BONE_WASM_SHAPE_SLOTS | (uint64_t)mask_words << 8;
    size_t shape = any ? bone_wasm_static_shape(emitter, words, mask_words + 1) : 0;
    free(words);
    return shape;
}

/* The shape of a record, or of an enum variant, whose fields begin at slot `first`. */
static size_t fields_shape(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrSlice fields, size_t first) {
    bool *counted = calloc(first + fields.count + 1, sizeof(*counted));
    if (counted == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return 0;
    }
    for (size_t index = 0; index < fields.count; ++index) {
        const BoneIrField *field = &emitter->ir->fields[fields.offset + index];
        counted[first + index] = bone_wasm_type_counted(emitter,
            bone_wasm_type(emitter, env, field->type, emitter->ir->definitions[field->owner].span));
    }
    size_t shape = bone_wasm_slots_shape(emitter, counted, first + fields.count);
    free(counted);
    return shape;
}

static size_t compute_shape(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    /* Copied: looking at nested types may move the type table. */
    BoneWasmType type = emitter->types[id];
    if (!bone_wasm_type_counted(emitter, id) || type.kind == BONE_IR_TYPE_TEXT
        || bone_wasm_type_is_bytes(emitter, id)) return 0;
    if (bone_wasm_type_is_list(emitter, id)) {
        uint64_t word = BONE_WASM_SHAPE_LIST
            | (uint64_t)bone_wasm_type_counted(emitter, type.arguments[0]) << 8;
        return bone_wasm_static_shape(emitter, &word, 1);
    }
    if (bone_wasm_type_is_map(emitter, id)) {
        uint64_t word = BONE_WASM_SHAPE_MAP
            | (uint64_t)bone_wasm_type_counted(emitter, type.arguments[0]) << 8
            | (uint64_t)bone_wasm_type_counted(emitter, type.arguments[1]) << 9;
        return bone_wasm_static_shape(emitter, &word, 1);
    }
    if (type.kind == BONE_IR_TYPE_FUNCTION) {
        /* `[table index][bound receiver, or 0]`. */
        static const bool slots[2] = {false, true};
        return bone_wasm_slots_shape(emitter, slots, 2);
    }
    if (type.kind == BONE_IR_TYPE_TUPLE) {
        bool *counted = calloc(type.argument_count + 1, sizeof(*counted));
        if (counted == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        for (size_t index = 0; index < type.argument_count; ++index) {
            counted[index] = bone_wasm_type_counted(emitter, emitter->types[id].arguments[index]);
        }
        size_t shape = bone_wasm_slots_shape(emitter, counted, type.argument_count);
        free(counted);
        return shape;
    }
    const BoneIrDefinition *definition = &emitter->ir->definitions[type.definition];
    BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
    switch (definition->kind) {
        case BONE_IR_DEFINITION_RECORD:
            return fields_shape(emitter, &env, definition->fields, 0);
        case BONE_IR_DEFINITION_ENUM: {
            size_t tags = definition->variants.count;
            uint64_t *words = calloc(tags + 1, sizeof(*words));
            if (words == NULL) {
                (void)bone_wasm_internal_error(emitter, "out of memory");
                return 0;
            }
            bool any = false;
            words[0] = BONE_WASM_SHAPE_ENUM | (uint64_t)tags << 8;
            for (size_t tag = 0; tag < tags; ++tag) {
                words[1 + tag] = fields_shape(emitter, &env,
                    emitter->ir->variants[definition->variants.offset + tag].fields, 1);
                any = any || words[1 + tag] != 0;
            }
            size_t shape = any ? bone_wasm_static_shape(emitter, words, tags + 1) : 0;
            free(words);
            return shape;
        }
        case BONE_IR_DEFINITION_DISTINCT:
        case BONE_IR_DEFINITION_REFINED:
            return bone_wasm_shape(emitter, bone_wasm_type(emitter, &env,
                definition->representation, definition->span));
        default:
            /* A capability's payload is a handle or a source capability; the
               emitter says which where it builds one. */
            return 0;
    }
}

size_t bone_wasm_shape(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    if (emitter->types[id].shape_known) return emitter->types[id].shape;
    size_t shape = compute_shape(emitter, id);
    emitter->types[id].shape = shape;
    emitter->types[id].shape_known = true;
    return shape;
}

void bone_wasm_types_free(BoneWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->type_count; ++index) {
        free(emitter->types[index].arguments);
    }
    free(emitter->types);
    free(emitter->type_slots);
    emitter->types = NULL;
    emitter->type_count = 0;
    emitter->type_slots = NULL;
    emitter->type_slot_count = 0;
}

/* Equality */

static void equality_name(BoneWasmTypeId type, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "bone:equal:%zu", type);
}

BoneWasmExpr bone_wasm_equal(BoneWasmEmitter *emitter, BoneWasmTypeId id,
    BoneWasmExpr left, BoneWasmExpr right, BoneSpan span) {
    BinaryenModuleRef module = emitter->module;
    BoneWasmType *type = &emitter->types[id];
    BoneWasmExpr operands[2] = {left, right};
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
        case BONE_IR_TYPE_BOOL:
        case BONE_IR_TYPE_UNIT:
        case BONE_IR_TYPE_NEVER:
            return BinaryenBinary(module, BinaryenEqInt64(), left, right);
        case BONE_IR_TYPE_TEXT:
            return BinaryenCall(module,
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_TEXT_EQUAL), operands, 2,
                BinaryenTypeInt32());
        case BONE_IR_TYPE_NOMINAL: {
            const BoneIrDefinition *definition = &emitter->ir->definitions[type->definition];
            if (bone_wasm_type_is_bytes(emitter, id)) {
                return BinaryenCall(module,
                    bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_TEXT_EQUAL), operands, 2,
                    BinaryenTypeInt32());
            }
            if (definition->kind == BONE_IR_DEFINITION_DISTINCT
                || definition->kind == BONE_IR_DEFINITION_REFINED) {
                /* Same representation as the underlying type, so the same test. */
                BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
                return bone_wasm_equal(emitter,
                    bone_wasm_type(emitter, &env, definition->representation, span),
                    left, right, span);
            }
            if (definition->kind != BONE_IR_DEFINITION_RECORD
                && definition->kind != BONE_IR_DEFINITION_ENUM) break;
        }
        /* fall through */
        case BONE_IR_TYPE_TUPLE: {
            char name[40];
            equality_name(id, name, sizeof(name));
            if (!type->equality_requested) {
                type->equality_requested = true;
                type->equality_span = span;
            }
            return BinaryenCall(module, name, operands, 2, BinaryenTypeInt32());
        }
        default: break;
    }
    return bone_wasm_unsupported(emitter, span,
        "equality on capabilities and function values");
}

enum { LEFT, RIGHT };

static BoneWasmExpr operand(BoneWasmEmitter *emitter, BinaryenIndex which) {
    return BinaryenLocalGet(emitter->module, which, BinaryenTypeInt64());
}

/* `condition && rest` on i32 conditions, evaluating rest only when needed. */
static BoneWasmExpr both(BoneWasmEmitter *emitter, BoneWasmExpr condition, BoneWasmExpr rest) {
    return BinaryenIf(emitter->module, condition, rest, bone_wasm_i32(emitter, 0));
}

static BoneWasmExpr slots_equal(BoneWasmEmitter *emitter, BoneWasmTypeId type,
    size_t slot, BoneSpan span) {
    return bone_wasm_equal(emitter, type,
        bone_wasm_load(emitter, operand(emitter, LEFT), slot),
        bone_wasm_load(emitter, operand(emitter, RIGHT), slot), span);
}

/* Whether the IR fields in the slice, stored from first_slot on, are all equal. */
static BoneWasmExpr fields_equal(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrSlice fields, size_t first_slot, BoneSpan span) {
    BoneWasmExpr equal = bone_wasm_i32(emitter, 1);
    for (size_t index = fields.count; index != 0; --index) {
        BoneWasmTypeId field = bone_wasm_type(emitter, env,
            emitter->ir->fields[fields.offset + index - 1].type, span);
        equal = both(emitter,
            slots_equal(emitter, field, first_slot + index - 1, span), equal);
    }
    return equal;
}

static BoneWasmExpr tag_is(BoneWasmEmitter *emitter, size_t tag) {
    return BinaryenBinary(emitter->module, BinaryenEqInt64(),
        bone_wasm_load(emitter, operand(emitter, LEFT), 0),
        bone_wasm_i64(emitter, (int64_t)tag));
}

/* The helper's body once both tags are known to be equal. */
static BoneWasmExpr payloads_equal(BoneWasmEmitter *emitter, BoneWasmTypeId id, BoneSpan span) {
    const BoneIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    /* Copied: defining nested equalities may move the type table. */
    BoneWasmType type = emitter->types[id];
    BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
    BoneIrSlice variants = ir->definitions[type.definition].variants;
    BoneWasmExpr equal = bone_wasm_i32(emitter, 1);
    for (size_t index = variants.count; index != 0; --index) {
        BoneIrSlice fields = ir->variants[variants.offset + index - 1].fields;
        if (fields.count == 0) continue;
        equal = BinaryenIf(module, tag_is(emitter, index - 1),
            fields_equal(emitter, &env, fields, 1, span), equal);
    }
    return equal;
}

/* The element `index` (a local) of the list in local `list`. */
static BoneWasmExpr list_element(BoneWasmEmitter *emitter, BinaryenIndex list,
    BinaryenIndex index) {
    BinaryenModuleRef module = emitter->module;
    return bone_wasm_load(emitter,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, list),
            BinaryenBinary(module, BinaryenShlInt64(), operand(emitter, index),
                bone_wasm_i64(emitter, 3))),
        BONE_WASM_COLLECTION_HEADER);
}

/* Two lists are equal when they have the same length and equal elements at
   every position. */
static void define_list_equality(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { COUNT = 2, INDEX };
    BoneSpan span = emitter->types[id].equality_span;
    BoneWasmTypeId element = emitter->types[id].arguments[0];
    BoneWasmExpr step[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                operand(emitter, COUNT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 1)), NULL),
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt32(), bone_wasm_equal(emitter, element,
                list_element(emitter, LEFT, INDEX), list_element(emitter, RIGHT, INDEX),
                span)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
            operand(emitter, INDEX), bone_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "elements", NULL, NULL),
    };
    BoneWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), operand(emitter, LEFT),
                operand(emitter, RIGHT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, COUNT,
            bone_wasm_load(emitter, operand(emitter, LEFT), BONE_WASM_COLLECTION_COUNT)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, COUNT),
                bone_wasm_load(emitter, operand(emitter, RIGHT), BONE_WASM_COLLECTION_COUNT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLoop(module, "elements",
            BinaryenBlock(module, NULL, step, 4, BinaryenTypeUnreachable())),
    };
    char name[40];
    equality_name(id, name, sizeof(name));
    BinaryenType parameters[2] = {i64, i64};
    BinaryenType locals[2] = {i64, i64};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(parameters, 2),
        BinaryenTypeInt32(), locals, 2,
        BinaryenBlock(module, NULL, body, 4, BinaryenTypeUnreachable()));
}

/* The key (`part` 0) or value (1) of entry `index` (a local) of a map. */
static BoneWasmExpr map_entry_part(BoneWasmEmitter *emitter, BinaryenIndex map,
    BinaryenIndex index, size_t part) {
    BinaryenModuleRef module = emitter->module;
    return bone_wasm_load(emitter,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, map),
            BinaryenBinary(module, BinaryenShlInt64(), operand(emitter, index),
                bone_wasm_i64(emitter, 4))),
        BONE_WASM_COLLECTION_HEADER + part);
}

/*
 * Two maps are equal when they hold the same keys with equal values, in
 * whatever order: they have as many entries, and every entry of the left one
 * has a key the right one holds an equal value for.
 */
static void define_map_equality(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { COUNT = 2, INDEX, OTHER };
    BoneSpan span = emitter->types[id].equality_span;
    BoneWasmTypeId value = emitter->types[id].arguments[1];
    BoneWasmExpr find[2] = {operand(emitter, RIGHT), map_entry_part(emitter, LEFT, INDEX, 0)};
    BoneWasmExpr step[6] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                operand(emitter, COUNT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, OTHER,
            bone_wasm_map_call(emitter, id, BONE_WASM_MAP_FIND, find, 2)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenLtSInt64(), operand(emitter, OTHER),
                bone_wasm_i64(emitter, 0)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt32(), bone_wasm_equal(emitter, value,
                map_entry_part(emitter, LEFT, INDEX, 1),
                map_entry_part(emitter, RIGHT, OTHER, 1), span)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
            operand(emitter, INDEX), bone_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "entries", NULL, NULL),
    };
    BoneWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), operand(emitter, LEFT),
                operand(emitter, RIGHT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, COUNT,
            bone_wasm_load(emitter, operand(emitter, LEFT), BONE_WASM_COLLECTION_COUNT)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, COUNT),
                bone_wasm_load(emitter, operand(emitter, RIGHT), BONE_WASM_COLLECTION_COUNT)),
            BinaryenReturn(module, bone_wasm_i32(emitter, 0)), NULL),
        BinaryenLoop(module, "entries",
            BinaryenBlock(module, NULL, step, 6, BinaryenTypeUnreachable())),
    };
    char name[40];
    equality_name(id, name, sizeof(name));
    BinaryenType parameters[2] = {i64, i64};
    BinaryenType locals[3] = {i64, i64, i64};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(parameters, 2),
        BinaryenTypeInt32(), locals, 3,
        BinaryenBlock(module, NULL, body, 4, BinaryenTypeUnreachable()));
}

static void define_equality(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    BoneWasmType type = emitter->types[id];
    BoneSpan span = type.equality_span;
    BoneWasmExpr body;
    if (bone_wasm_type_is_list(emitter, id)) {
        define_list_equality(emitter, id);
        return;
    }
    if (bone_wasm_type_is_map(emitter, id)) {
        define_map_equality(emitter, id);
        return;
    }
    if (type.kind == BONE_IR_TYPE_TUPLE) {
        body = bone_wasm_i32(emitter, 1);
        for (size_t index = type.argument_count; index != 0; --index) {
            body = both(emitter,
                slots_equal(emitter, type.arguments[index - 1], index - 1, span), body);
        }
    } else if (type.kind == BONE_IR_TYPE_NOMINAL
        && ir->definitions[type.definition].kind == BONE_IR_DEFINITION_RECORD) {
        BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
        body = fields_equal(emitter, &env, ir->definitions[type.definition].fields, 0, span);
    } else {
        /* An enum value: `[tag][payload...]`. */
        body = both(emitter,
            BinaryenBinary(module, BinaryenEqInt64(),
                bone_wasm_load(emitter, operand(emitter, LEFT), 0),
                bone_wasm_load(emitter, operand(emitter, RIGHT), 0)),
            payloads_equal(emitter, id, span));
    }
    char name[40];
    equality_name(id, name, sizeof(name));
    BinaryenType parameters[2] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(parameters, 2),
        BinaryenTypeInt32(), NULL, 0, body);
}

/* Hashes */

static void hash_name(BoneWasmTypeId type, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "bone:hash:%zu", type);
}

BoneWasmExpr bone_wasm_hash(BoneWasmEmitter *emitter, BoneWasmTypeId id,
    BoneWasmExpr value, BoneSpan span) {
    BinaryenModuleRef module = emitter->module;
    BoneWasmType *type = &emitter->types[id];
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
        case BONE_IR_TYPE_BOOL:
        case BONE_IR_TYPE_UNIT:
        case BONE_IR_TYPE_NEVER:
            return value;
        case BONE_IR_TYPE_TEXT:
            return BinaryenCall(module, bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_TEXT_HASH),
                &value, 1, BinaryenTypeInt64());
        case BONE_IR_TYPE_NOMINAL: {
            const BoneIrDefinition *definition = &emitter->ir->definitions[type->definition];
            if (bone_wasm_type_is_bytes(emitter, id)) {
                return BinaryenCall(module,
                    bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_TEXT_HASH), &value, 1,
                    BinaryenTypeInt64());
            }
            if (definition->kind == BONE_IR_DEFINITION_DISTINCT
                || definition->kind == BONE_IR_DEFINITION_REFINED) {
                BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
                return bone_wasm_hash(emitter,
                    bone_wasm_type(emitter, &env, definition->representation, span),
                    value, span);
            }
            if (definition->kind != BONE_IR_DEFINITION_RECORD
                && definition->kind != BONE_IR_DEFINITION_ENUM) break;
        }
        /* fall through */
        case BONE_IR_TYPE_TUPLE: {
            char name[40];
            hash_name(id, name, sizeof(name));
            if (!type->hash_requested) {
                type->hash_requested = true;
                type->hash_span = span;
            }
            return BinaryenCall(module, name, &value, 1, BinaryenTypeInt64());
        }
        default: break;
    }
    return bone_wasm_unsupported(emitter, span,
        "hashing capabilities and function values");
}

/* The locals of a hash helper, after its parameter. */
enum { HASHED, HASH, HASH_COUNT, HASH_INDEX };

/* hash = mix(hash, part): two statements. */
static BoneWasmExpr hash_into(BoneWasmEmitter *emitter, BoneWasmExpr part) {
    BinaryenModuleRef module = emitter->module;
    BoneWasmExpr steps[2] = {
        BinaryenLocalSet(module, HASH, BinaryenBinary(module, BinaryenMulInt64(),
            BinaryenBinary(module, BinaryenXorInt64(), operand(emitter, HASH), part),
            bone_wasm_i64(emitter, (int64_t)UINT64_C(0x9E3779B97F4A7C15)))),
        BinaryenLocalSet(module, HASH, BinaryenBinary(module, BinaryenXorInt64(),
            operand(emitter, HASH), BinaryenBinary(module, BinaryenShrUInt64(),
                operand(emitter, HASH), bone_wasm_i64(emitter, 32)))),
    };
    return BinaryenBlock(module, NULL, steps, 2, BinaryenTypeNone());
}

static BoneWasmExpr hash_slot(BoneWasmEmitter *emitter, BoneWasmTypeId type, size_t slot,
    BoneSpan span) {
    return hash_into(emitter, bone_wasm_hash(emitter, type,
        bone_wasm_load(emitter, operand(emitter, HASHED), slot), span));
}

/* Mixes in the IR fields in the slice, stored from first_slot on. */
static BoneWasmExpr hash_fields(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrSlice fields, size_t first_slot, BoneSpan span) {
    BoneWasmExprList steps = {0};
    for (size_t index = 0; index < fields.count; ++index) {
        BoneWasmTypeId field = bone_wasm_type(emitter, env,
            emitter->ir->fields[fields.offset + index].type, span);
        (void)bone_wasm_list_push(emitter, &steps, hash_slot(emitter, field,
            first_slot + index, span));
    }
    BoneWasmExpr block = BinaryenBlock(emitter->module, NULL, steps.items,
        (BinaryenIndex)steps.count, BinaryenTypeNone());
    bone_wasm_list_free(&steps);
    return block;
}

/*
 * A list mixes in its length and then its elements in order. A map adds up
 * the hashes of its keys, which does not depend on their order, as equality
 * does not; equal maps hold equal keys.
 */
static BoneWasmExpr hash_items(BoneWasmEmitter *emitter, BoneWasmTypeId id, BoneSpan span) {
    BinaryenModuleRef module = emitter->module;
    bool map = bone_wasm_type_is_map(emitter, id);
    BoneWasmTypeId item = emitter->types[id].arguments[0];
    BoneWasmExpr part = bone_wasm_hash(emitter, item,
        map ? map_entry_part(emitter, HASHED, HASH_INDEX, 0)
            : list_element(emitter, HASHED, HASH_INDEX),
        span);
    BoneWasmExpr step[4] = {
        BinaryenBreak(module, "items.done", BinaryenBinary(module, BinaryenGeUInt64(),
            operand(emitter, HASH_INDEX), operand(emitter, HASH_COUNT)), NULL),
        map ? BinaryenLocalSet(module, HASH, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, HASH), part))
            : hash_into(emitter, part),
        BinaryenLocalSet(module, HASH_INDEX, BinaryenBinary(module, BinaryenAddInt64(),
            operand(emitter, HASH_INDEX), bone_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "items", NULL, NULL),
    };
    BoneWasmExpr loop = BinaryenLoop(module, "items",
        BinaryenBlock(module, NULL, step, 4, BinaryenTypeUnreachable()));
    BoneWasmExpr body[4] = {
        BinaryenLocalSet(module, HASH_COUNT,
            bone_wasm_load(emitter, operand(emitter, HASHED), BONE_WASM_COLLECTION_COUNT)),
        map ? BinaryenNop(module) : hash_into(emitter, operand(emitter, HASH_COUNT)),
        BinaryenBlock(module, "items.done", &loop, 1, BinaryenTypeNone()),
        map ? hash_into(emitter, operand(emitter, HASH_COUNT)) : BinaryenNop(module),
    };
    return BinaryenBlock(module, NULL, body, 4, BinaryenTypeNone());
}

static void define_hash(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    /* Copied: defining nested hashes may move the type table. */
    BoneWasmType type = emitter->types[id];
    BoneSpan span = type.hash_span;
    BoneWasmExpr body;
    if (bone_wasm_type_is_list(emitter, id) || bone_wasm_type_is_map(emitter, id)) {
        body = hash_items(emitter, id, span);
    } else if (type.kind == BONE_IR_TYPE_TUPLE) {
        BoneWasmExprList steps = {0};
        for (size_t index = 0; index < type.argument_count; ++index) {
            (void)bone_wasm_list_push(emitter, &steps,
                hash_slot(emitter, emitter->types[id].arguments[index], index, span));
        }
        body = BinaryenBlock(module, NULL, steps.items, (BinaryenIndex)steps.count,
            BinaryenTypeNone());
        bone_wasm_list_free(&steps);
    } else if (ir->definitions[type.definition].kind == BONE_IR_DEFINITION_RECORD) {
        BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
        body = hash_fields(emitter, &env, ir->definitions[type.definition].fields, 0, span);
    } else {
        /* An enum value: its tag, then the payload of that tag. */
        BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
        BoneIrSlice variants = ir->definitions[type.definition].variants;
        BoneWasmExprList steps = {0};
        (void)bone_wasm_list_push(emitter, &steps,
            hash_into(emitter, bone_wasm_load(emitter, operand(emitter, HASHED), 0)));
        for (size_t index = 0; index < variants.count; ++index) {
            BoneIrSlice fields = ir->variants[variants.offset + index].fields;
            if (fields.count == 0) continue;
            (void)bone_wasm_list_push(emitter, &steps, BinaryenIf(module,
                BinaryenBinary(module, BinaryenEqInt64(),
                    bone_wasm_load(emitter, operand(emitter, HASHED), 0),
                    bone_wasm_i64(emitter, (int64_t)index)),
                hash_fields(emitter, &env, fields, 1, span), NULL));
        }
        body = BinaryenBlock(module, NULL, steps.items, (BinaryenIndex)steps.count,
            BinaryenTypeNone());
        bone_wasm_list_free(&steps);
    }
    BoneWasmExpr all[2] = {body, operand(emitter, HASH)};
    char name[40];
    hash_name(id, name, sizeof(name));
    BinaryenType parameter = BinaryenTypeInt64();
    BinaryenType locals[3] = {BinaryenTypeInt64(), BinaryenTypeInt64(), BinaryenTypeInt64()};
    (void)BinaryenAddFunction(module, name, parameter, BinaryenTypeInt64(), locals, 3,
        BinaryenBlock(module, NULL, all, 2, BinaryenTypeInt64()));
}

bool bone_wasm_define_equalities(BoneWasmEmitter *emitter) {
    /* A map type's helpers compare and hash its keys, so they feed each other. */
    bool defined = bone_wasm_define_map_helpers(emitter);
    /* Defining one helper can request more, which extend the table. */
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (emitter->types[id].equality_requested && !emitter->types[id].equality_defined) {
            emitter->types[id].equality_defined = true;
            define_equality(emitter, id);
            defined = true;
        }
        if (emitter->types[id].hash_requested && !emitter->types[id].hash_defined) {
            emitter->types[id].hash_defined = true;
            define_hash(emitter, id);
            defined = true;
        }
    }
    return defined;
}

/* Argument checks */

typedef struct {
    BoneWasmTypeId *items;
    size_t count;
    size_t capacity;
} TypeList;

static bool type_list_add(BoneWasmEmitter *emitter, TypeList *list, BoneWasmTypeId id) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : 2 * list->capacity;
        BoneWasmTypeId *items = realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return false;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = id;
    return true;
}

/* A refined type whose values are checked: one that is not generic, since no
   argument can give a value of a generic one. */
static bool checked_refined(const BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneWasmType *type = &emitter->types[id];
    return type->kind == BONE_IR_TYPE_NOMINAL && type->argument_count == 0
        && type->definition < emitter->ir->definition_count
        && emitter->ir->definitions[type->definition].kind == BONE_IR_DEFINITION_REFINED;
}

static void field_types(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrSlice fields, TypeList *out) {
    BoneSpan nowhere = {0, 0};
    for (size_t index = 0; index < fields.count; ++index) {
        (void)type_list_add(emitter, out, bone_wasm_type(emitter, env,
            emitter->ir->fields[fields.offset + index].type, nowhere));
    }
}

/* The types of the values a value of the type holds directly. */
static void type_parts(BoneWasmEmitter *emitter, BoneWasmTypeId id, TypeList *out) {
    const BoneIr *ir = emitter->ir;
    /* Copied: looking at nested types may move the type table. */
    BoneWasmType type = emitter->types[id];
    if (type.kind == BONE_IR_TYPE_TUPLE || bone_wasm_type_is_list(emitter, id)
        || bone_wasm_type_is_map(emitter, id)) {
        for (size_t index = 0; index < type.argument_count; ++index) {
            (void)type_list_add(emitter, out, type.arguments[index]);
        }
        return;
    }
    if (type.kind != BONE_IR_TYPE_NOMINAL || type.definition >= ir->definition_count) return;
    const BoneIrDefinition *definition = &ir->definitions[type.definition];
    BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
    if (definition->kind == BONE_IR_DEFINITION_RECORD) {
        field_types(emitter, &env, definition->fields, out);
    } else if (definition->kind == BONE_IR_DEFINITION_ENUM) {
        for (size_t index = 0; index < definition->variants.count; ++index) {
            field_types(emitter, &env, ir->variants[definition->variants.offset + index].fields,
                out);
        }
    } else if (definition->kind == BONE_IR_DEFINITION_DISTINCT || checked_refined(emitter, id)) {
        BoneSpan nowhere = {0, 0};
        (void)type_list_add(emitter, out,
            bone_wasm_type(emitter, &env, definition->representation, nowhere));
    }
}

/* Whether a value of the type can hold a refined value that is checked. */
static bool holds_refined(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    TypeList seen = {0};
    TypeList pending = {0};
    bool holds = false;
    (void)type_list_add(emitter, &pending, id);
    while (!holds && pending.count != 0) {
        BoneWasmTypeId next = pending.items[--pending.count];
        bool known = false;
        for (size_t index = 0; !known && index < seen.count; ++index) {
            known = seen.items[index] == next;
        }
        if (known || !type_list_add(emitter, &seen, next)) continue;
        holds = checked_refined(emitter, next);
        type_parts(emitter, next, &pending);
    }
    free(seen.items);
    free(pending.items);
    return holds;
}

bool bone_wasm_refinements_check(BoneWasmEmitter *emitter, BoneWasmTypeId id, char *name,
    size_t capacity) {
    if (!holds_refined(emitter, id)) return false;
    emitter->types[id].refinements_requested = true;
    (void)snprintf(name, capacity, "bone:refinements:%zu", id);
    return true;
}

enum { CHECKED, FOUND, ITEM, ITEMS };

/* Checks the part, of the type, that `value` reads, if it can hold a refined
   value; the function returns what that check found, if anything. */
static void check_part(BoneWasmEmitter *emitter, BoneWasmExprList *list, BoneWasmTypeId part,
    BoneWasmExpr value) {
    BinaryenModuleRef module = emitter->module;
    char name[48];
    if (!bone_wasm_refinements_check(emitter, part, name, sizeof(name))) return;
    (void)bone_wasm_list_push(emitter, list, BinaryenLocalSet(module, FOUND,
        BinaryenCall(module, name, &value, 1, BinaryenTypeInt64())));
    (void)bone_wasm_list_push(emitter, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, FOUND),
            bone_wasm_i64(emitter, 0)),
        BinaryenReturn(module, operand(emitter, FOUND)), NULL));
}

/* Checks the fields, of the types in `parts` from `first` on, stored from slot `slot`. */
static void check_slots(BoneWasmEmitter *emitter, BoneWasmExprList *list,
    const TypeList *parts, size_t first, size_t count, size_t slot) {
    for (size_t index = 0; index < count; ++index) {
        check_part(emitter, list, parts->items[first + index],
            bone_wasm_load(emitter, operand(emitter, CHECKED), slot + index));
    }
}

/* Checks each item of a list or entry of a map, in order. */
static BoneWasmExpr check_items(BoneWasmEmitter *emitter, const TypeList *parts, bool map) {
    BinaryenModuleRef module = emitter->module;
    BoneWasmExprList step = {0};
    (void)bone_wasm_list_push(emitter, &step, BinaryenBreak(module, "items.done",
        BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, ITEM),
            operand(emitter, ITEMS)), NULL));
    for (size_t part = 0; part < parts->count; ++part) {
        check_part(emitter, &step, parts->items[part], map
            ? map_entry_part(emitter, CHECKED, ITEM, part)
            : list_element(emitter, CHECKED, ITEM));
    }
    (void)bone_wasm_list_push(emitter, &step, BinaryenLocalSet(module, ITEM,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, ITEM),
            bone_wasm_i64(emitter, 1))));
    (void)bone_wasm_list_push(emitter, &step, BinaryenBreak(module, "items", NULL, NULL));
    BoneWasmExpr loop[2] = {
        BinaryenLocalSet(module, ITEMS,
            bone_wasm_load(emitter, operand(emitter, CHECKED), BONE_WASM_COLLECTION_COUNT)),
        BinaryenLoop(module, "items", BinaryenBlock(module, NULL, step.items,
            (BinaryenIndex)step.count, BinaryenTypeNone())),
    };
    bone_wasm_list_free(&step);
    return BinaryenBlock(module, "items.done", loop, 2, BinaryenTypeNone());
}

static void define_refinements_check(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    BoneWasmType type = emitter->types[id];
    TypeList parts = {0};
    type_parts(emitter, id, &parts);
    BoneWasmExprList body = {0};
    if (bone_wasm_type_is_list(emitter, id) || bone_wasm_type_is_map(emitter, id)) {
        (void)bone_wasm_list_push(emitter, &body,
            check_items(emitter, &parts, bone_wasm_type_is_map(emitter, id)));
    } else if (type.kind == BONE_IR_TYPE_NOMINAL
        && ir->definitions[type.definition].kind == BONE_IR_DEFINITION_ENUM) {
        /* `[tag][payload...]`: the payload of the value's variant. */
        BoneIrSlice variants = ir->definitions[type.definition].variants;
        size_t first = 0;
        for (size_t variant = 0; variant < variants.count; ++variant) {
            size_t count = ir->variants[variants.offset + variant].fields.count;
            BoneWasmExprList payload = {0};
            check_slots(emitter, &payload, &parts, first, count, 1);
            first += count;
            if (payload.count == 0) continue;
            (void)bone_wasm_list_push(emitter, &body, BinaryenIf(module,
                BinaryenBinary(module, BinaryenEqInt64(),
                    bone_wasm_load(emitter, operand(emitter, CHECKED), 0),
                    bone_wasm_i64(emitter, (int64_t)variant)),
                BinaryenBlock(module, NULL, payload.items, (BinaryenIndex)payload.count,
                    BinaryenTypeNone()), NULL));
            bone_wasm_list_free(&payload);
        }
    } else if (type.kind == BONE_IR_TYPE_NOMINAL
        && (ir->definitions[type.definition].kind == BONE_IR_DEFINITION_DISTINCT
            || checked_refined(emitter, id))) {
        /* The same representation as the underlying value. */
        check_part(emitter, &body, parts.items[0], operand(emitter, CHECKED));
        if (checked_refined(emitter, id)) {
            BoneWasmExpr value = operand(emitter, CHECKED);
            const char *refined = ir->definitions[type.definition].name;
            size_t length = (size_t)snprintf(NULL, 0, BONE_ARGUMENT_VIOLATION_FORMAT, refined);
            char *message = malloc(length + 1);
            if (message == NULL) {
                (void)bone_wasm_internal_error(emitter, "out of memory");
            } else {
                (void)snprintf(message, length + 1, BONE_ARGUMENT_VIOLATION_FORMAT, refined);
                (void)bone_wasm_list_push(emitter, &body, BinaryenIf(module,
                    BinaryenUnary(module, BinaryenEqZInt64(), BinaryenCall(module,
                        bone_wasm_unit(emitter, BONE_WASM_UNIT_REFINEMENT, type.definition),
                        &value, 1, i64)),
                    BinaryenReturn(module, bone_wasm_i64(emitter,
                        (int64_t)bone_wasm_static_text(emitter, message, length))), NULL));
                free(message);
            }
        }
    } else {
        /* A tuple or record: one slot per element or field. */
        check_slots(emitter, &body, &parts, 0, parts.count, 0);
    }
    (void)bone_wasm_list_push(emitter, &body, bone_wasm_i64(emitter, 0));
    char name[48];
    (void)snprintf(name, sizeof(name), "bone:refinements:%zu", id);
    BinaryenType locals[3] = {i64, i64, i64};
    (void)BinaryenAddFunction(module, name, i64, i64, locals, 3,
        BinaryenBlock(module, NULL, body.items, (BinaryenIndex)body.count, i64));
    bone_wasm_list_free(&body);
    free(parts.items);
}

bool bone_wasm_define_refinements_checks(BoneWasmEmitter *emitter) {
    bool defined = false;
    /* Defining one check can request more, which extend the table. */
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].refinements_requested
            || emitter->types[id].refinements_defined) continue;
        emitter->types[id].refinements_defined = true;
        define_refinements_check(emitter, id);
        defined = true;
    }
    return defined;
}

/*
 * Rendering an error value as text, for a failure nothing recovered. Values
 * carry no type at run time, so the text is compiled from the error's static
 * type, as equality is: scalars render inline and every other type gets one
 * helper. The format is the interpreter's render_error(): an integer in
 * decimal, `true`/`false`, `()`, text in double quotes with escapes, a tuple
 * as `(a, b)`, a record as `Name { field = value }`, an enum value as
 * `Name.variant` or `Name.variant(a, b)`, a distinct or refined value as
 * `Name(value)`.
 */

static void render_name(BoneWasmTypeId type, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "bone:render:%zu", type);
}

static BoneWasmExpr render_literal(BoneWasmEmitter *emitter, const char *text) {
    BoneWasmExpr address = bone_wasm_i64(emitter,
        (int64_t)bone_wasm_static_text(emitter, text, strlen(text)));
    return BinaryenCall(emitter->module,
        bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_TEXT), &address, 1,
        BinaryenTypeNone());
}

/* Appends the text of `value`, which has the given type. */
static BoneWasmExpr render_value(BoneWasmEmitter *emitter, BoneWasmTypeId id,
    BoneWasmExpr value) {
    BinaryenModuleRef module = emitter->module;
    switch (emitter->types[id].kind) {
        case BONE_IR_TYPE_INT64:
            return BinaryenCall(module,
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_INT), &value, 1,
                BinaryenTypeNone());
        case BONE_IR_TYPE_BOOL:
            return BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), value, bone_wasm_i64(emitter, 0)),
                render_literal(emitter, "true"), render_literal(emitter, "false"));
        case BONE_IR_TYPE_UNIT: {
            BoneWasmExpr children[2] = {
                BinaryenDrop(module, value), render_literal(emitter, "()"),
            };
            return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
        }
        case BONE_IR_TYPE_TEXT:
            return BinaryenCall(module,
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_QUOTED), &value, 1,
                BinaryenTypeNone());
        default: {
            char name[40];
            render_name(id, name, sizeof(name));
            emitter->types[id].render_requested = true;
            return BinaryenCall(module, name, &value, 1, BinaryenTypeNone());
        }
    }
}

/* Appends the slots of the helper's operand that hold `fields`, separated
   by ", "; each is preceded by `name = ` when the fields are a record's. */
static void render_fields(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrSlice fields, size_t first_slot, bool named, BoneWasmExprList *list) {
    const BoneIr *ir = emitter->ir;
    BoneSpan nowhere = {0, 0};
    for (size_t index = 0; index < fields.count; ++index) {
        const BoneIrField *field = &ir->fields[fields.offset + index];
        if (index != 0) (void)bone_wasm_list_push(emitter, list, render_literal(emitter, ", "));
        if (named) {
            (void)bone_wasm_list_push(emitter, list, render_literal(emitter, field->name));
            (void)bone_wasm_list_push(emitter, list, render_literal(emitter, " = "));
        }
        BoneWasmTypeId type = bone_wasm_type(emitter, env, field->type, nowhere);
        (void)bone_wasm_list_push(emitter, list, render_value(emitter, type,
            bone_wasm_load(emitter, operand(emitter, LEFT), first_slot + index)));
    }
}

static void define_renderer(BoneWasmEmitter *emitter, BoneWasmTypeId id) {
    const BoneIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    /* Copied: rendering nested types may move the type table. */
    BoneWasmType type = emitter->types[id];
    BoneWasmExprList list = {0};
    BinaryenIndex local_count = 0;
    if (type.kind == BONE_IR_TYPE_TUPLE) {
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "("));
        for (size_t index = 0; index < type.argument_count; ++index) {
            if (index != 0) {
                (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, ", "));
            }
            (void)bone_wasm_list_push(emitter, &list, render_value(emitter,
                emitter->types[id].arguments[index],
                bone_wasm_load(emitter, operand(emitter, LEFT), index)));
        }
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, ")"));
    } else if (bone_wasm_type_is_map(emitter, id)) {
        /* `[k: v, k: v]`, and `[:]` for a map without entries. */
        enum { INDEX = 1 };
        local_count = 1;
        BoneWasmExpr count = bone_wasm_load(emitter, operand(emitter, LEFT),
            BONE_WASM_COLLECTION_COUNT);
        BoneWasmExpr step[6] = {
            BinaryenBreak(module, "rendered",
                BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                    BinaryenExpressionCopy(count, module)), NULL),
            BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, INDEX),
                    bone_wasm_i64(emitter, 0)),
                render_literal(emitter, ", "), NULL),
            render_value(emitter, emitter->types[id].arguments[0],
                map_entry_part(emitter, LEFT, INDEX, 0)),
            render_literal(emitter, ": "),
            render_value(emitter, emitter->types[id].arguments[1],
                map_entry_part(emitter, LEFT, INDEX, 1)),
            BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, INDEX), bone_wasm_i64(emitter, 1))),
        };
        BoneWasmExpr repeat[2] = {
            BinaryenBlock(module, NULL, step, 6, BinaryenTypeNone()),
            BinaryenBreak(module, "entries", NULL, NULL),
        };
        BoneWasmExpr loop = BinaryenLoop(module, "entries",
            BinaryenBlock(module, NULL, repeat, 2, BinaryenTypeUnreachable()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "["));
        (void)bone_wasm_list_push(emitter, &list, BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), count),
            render_literal(emitter, ":"), NULL));
        (void)bone_wasm_list_push(emitter, &list,
            BinaryenBlock(module, "rendered", &loop, 1, BinaryenTypeNone()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "]"));
    } else if (bone_wasm_type_is_bytes(emitter, id)) {
        /* `[0x00, 0x61]`, as the interpreter renders it. */
        enum { INDEX = 1, BYTE = 2 };
        local_count = 2;
        BoneWasmExpr digits[2];
        for (size_t half = 0; half < 2; ++half) {
            BoneWasmExpr digit = half == 0
                ? BinaryenBinary(module, BinaryenShrUInt64(), operand(emitter, BYTE),
                    bone_wasm_i64(emitter, 4))
                : BinaryenBinary(module, BinaryenAndInt64(), operand(emitter, BYTE),
                    bone_wasm_i64(emitter, 15));
            BoneWasmExpr character = BinaryenSelect(module,
                BinaryenBinary(module, BinaryenLtUInt64(), digit, bone_wasm_i64(emitter, 10)),
                BinaryenBinary(module, BinaryenAddInt64(),
                    BinaryenExpressionCopy(digit, module), bone_wasm_i64(emitter, '0')),
                BinaryenBinary(module, BinaryenAddInt64(),
                    BinaryenExpressionCopy(digit, module), bone_wasm_i64(emitter, 'a' - 10)));
            digits[half] = BinaryenCall(module,
                bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RENDER_BYTE), &character, 1,
                BinaryenTypeNone());
        }
        BoneWasmExpr step[7] = {
            BinaryenBreak(module, "rendered",
                BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                    bone_wasm_load(emitter, operand(emitter, LEFT), 0)), NULL),
            BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, INDEX),
                    bone_wasm_i64(emitter, 0)),
                render_literal(emitter, ", "), NULL),
            BinaryenLocalSet(module, BYTE, BinaryenLoad(module, 1, false, 8, 0,
                BinaryenTypeInt64(), BinaryenUnary(module, BinaryenWrapInt64(),
                    BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, LEFT),
                        operand(emitter, INDEX))), BONE_WASM_MEMORY)),
            render_literal(emitter, "0x"),
            digits[0],
            digits[1],
            BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, INDEX), bone_wasm_i64(emitter, 1))),
        };
        BoneWasmExpr repeat[2] = {
            BinaryenBlock(module, NULL, step, 7, BinaryenTypeNone()),
            BinaryenBreak(module, "bytes", NULL, NULL),
        };
        BoneWasmExpr loop = BinaryenLoop(module, "bytes",
            BinaryenBlock(module, NULL, repeat, 2, BinaryenTypeUnreachable()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "["));
        (void)bone_wasm_list_push(emitter, &list,
            BinaryenBlock(module, "rendered", &loop, 1, BinaryenTypeNone()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "]"));
    } else if (bone_wasm_type_is_list(emitter, id)) {
        /* `[a, b]`, as the interpreter renders it. */
        enum { INDEX = 1 };
        local_count = 1;
        BoneWasmExpr step[4] = {
            BinaryenBreak(module, "rendered",
                BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                    bone_wasm_load(emitter, operand(emitter, LEFT),
                        BONE_WASM_COLLECTION_COUNT)), NULL),
            BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, INDEX),
                    bone_wasm_i64(emitter, 0)),
                render_literal(emitter, ", "), NULL),
            render_value(emitter, emitter->types[id].arguments[0],
                list_element(emitter, LEFT, INDEX)),
            BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, INDEX), bone_wasm_i64(emitter, 1))),
        };
        BoneWasmExpr repeat[2] = {
            BinaryenBlock(module, NULL, step, 4, BinaryenTypeNone()),
            BinaryenBreak(module, "elements", NULL, NULL),
        };
        BoneWasmExpr loop = BinaryenLoop(module, "elements",
            BinaryenBlock(module, NULL, repeat, 2, BinaryenTypeUnreachable()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "["));
        (void)bone_wasm_list_push(emitter, &list,
            BinaryenBlock(module, "rendered", &loop, 1, BinaryenTypeNone()));
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "]"));
    } else if (type.kind == BONE_IR_TYPE_NOMINAL
        && type.definition < ir->definition_count) {
        const BoneIrDefinition *definition = &ir->definitions[type.definition];
        BoneWasmTypeEnv env = bone_wasm_nominal_env(emitter, id);
        BoneSpan nowhere = {0, 0};
        (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, definition->name));
        if (definition->kind == BONE_IR_DEFINITION_RECORD) {
            bool empty = definition->fields.count == 0;
            (void)bone_wasm_list_push(emitter, &list,
                render_literal(emitter, empty ? " {" : " { "));
            render_fields(emitter, &env, definition->fields, 0, true, &list);
            (void)bone_wasm_list_push(emitter, &list,
                render_literal(emitter, empty ? "}" : " }"));
        } else if (definition->kind == BONE_IR_DEFINITION_ENUM) {
            (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "."));
            /* One arm per variant, chosen by the value's tag. */
            BoneWasmExpr chosen = BinaryenNop(module);
            for (size_t index = definition->variants.count; index != 0; --index) {
                const BoneIrVariant *variant
                    = &ir->variants[definition->variants.offset + index - 1];
                BoneWasmExprList arm = {0};
                (void)bone_wasm_list_push(emitter, &arm, render_literal(emitter, variant->name));
                if (variant->fields.count != 0) {
                    (void)bone_wasm_list_push(emitter, &arm, render_literal(emitter, "("));
                    render_fields(emitter, &env, variant->fields, 1, false, &arm);
                    (void)bone_wasm_list_push(emitter, &arm, render_literal(emitter, ")"));
                }
                BoneWasmExpr body = BinaryenBlock(module, NULL, arm.items,
                    (BinaryenIndex)arm.count, BinaryenTypeNone());
                bone_wasm_list_free(&arm);
                chosen = BinaryenIf(module, tag_is(emitter, index - 1), body, chosen);
            }
            (void)bone_wasm_list_push(emitter, &list, chosen);
        } else if (definition->kind == BONE_IR_DEFINITION_DISTINCT
            || definition->kind == BONE_IR_DEFINITION_REFINED) {
            /* The value is its underlying value. */
            (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "("));
            (void)bone_wasm_list_push(emitter, &list, render_value(emitter,
                bone_wasm_type(emitter, &env, definition->representation, nowhere),
                operand(emitter, LEFT)));
            (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, ")"));
        }
    }
    char name[40];
    render_name(id, name, sizeof(name));
    BinaryenType parameter = BinaryenTypeInt64();
    BinaryenType locals[2] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(&parameter, 1),
        BinaryenTypeNone(), locals, local_count, BinaryenBlock(module, NULL, list.items,
            (BinaryenIndex)list.count, BinaryenTypeNone()));
    bone_wasm_list_free(&list);
}

bool bone_wasm_define_renderers(BoneWasmEmitter *emitter) {
    bool defined = false;
    /* Defining one helper can request more, which extend the table. */
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].render_requested
            || emitter->types[id].render_defined) continue;
        emitter->types[id].render_defined = true;
        define_renderer(emitter, id);
        defined = true;
    }
    return defined;
}

int64_t bone_wasm_error_tag(BoneWasmEmitter *emitter, BoneWasmTypeId type) {
    emitter->failure_used = true;
    if (type < emitter->type_count) emitter->types[type].is_error = true;
    return (int64_t)type + 1;
}

/*
 * `bone:unhandled`: the pending failure reached an entry point. Reports it the
 * way the interpreter does, with the `fail` site as the location and
 * "unhandled failure: " followed by the error's text as the message.
 */
void bone_wasm_define_unhandled(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    BoneWasmExprList list = {0};
    /* The text grows as it is rendered. */
    (void)bone_wasm_list_push(emitter, &list, bone_wasm_render_start(emitter));
    (void)bone_wasm_list_push(emitter, &list, render_literal(emitter, "unhandled failure: "));
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].is_error) continue;
        (void)bone_wasm_list_push(emitter, &list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(),
                BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING, i64),
                bone_wasm_i64(emitter, (int64_t)id + 1)),
            render_value(emitter, id,
                BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_VALUE, i64)),
            NULL));
    }
    (void)bone_wasm_list_push(emitter, &list, bone_wasm_fail_at_text(emitter,
        BONE_INTERPRETER_UNHANDLED_FAILURE,
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32()),
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32()),
        BinaryenGlobalGet(module, BONE_WASM_GLOBAL_RENDER, i64)));
    (void)BinaryenAddFunction(module, BONE_WASM_UNHANDLED, BinaryenTypeNone(),
        BinaryenTypeNone(), NULL, 0, BinaryenBlock(module, NULL, list.items,
            (BinaryenIndex)list.count, BinaryenTypeUnreachable()));
    bone_wasm_list_free(&list);
}

