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

static SolWasmTypeId intern(SolWasmEmitter *emitter, SolIrTypeKind kind,
    SolIrDefinitionId definition, const SolWasmTypeId *arguments, size_t count) {
    for (size_t index = 0; index < emitter->type_count; ++index) {
        const SolWasmType *type = &emitter->types[index];
        if (type->kind == kind && type->definition == definition
            && type->argument_count == count
            && (count == 0
                || memcmp(type->arguments, arguments, count * sizeof(*arguments)) == 0)) {
            return index;
        }
    }
    if (emitter->type_count == emitter->type_capacity) {
        size_t capacity = emitter->type_capacity == 0 ? 16 : emitter->type_capacity * 2;
        SolWasmType *types = capacity > SIZE_MAX / sizeof(*types) ? NULL
            : realloc(emitter->types, capacity * sizeof(*types));
        if (types == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->types = types;
        emitter->type_capacity = capacity;
    }
    SolWasmTypeId *copy = count == 0 ? NULL : malloc(count * sizeof(*copy));
    if (count != 0 && copy == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return 0;
    }
    if (count != 0) memcpy(copy, arguments, count * sizeof(*copy));
    emitter->types[emitter->type_count] = (SolWasmType){
        .kind = kind, .definition = definition, .arguments = copy, .argument_count = count,
    };
    return emitter->type_count++;
}

SolWasmTypeId sol_wasm_type(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrTypeId type_id, SolSpan span) {
    const SolIr *ir = emitter->ir;
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_PARAMETER:
            if (env != NULL && type->definition >= env->offset
                && type->definition - env->offset < env->count) {
                return env->arguments[type->definition - env->offset];
            }
            (void)sol_wasm_unsupported(emitter, span, "a generic type parameter");
            return intern(emitter, SOL_IR_TYPE_NEVER, SOL_IR_NONE, NULL, 0);
        case SOL_IR_TYPE_SELF:
            if (env != NULL && env->has_self) return env->self;
            (void)sol_wasm_unsupported(emitter, span, "Self outside a trait implementation");
            return intern(emitter, SOL_IR_TYPE_NEVER, SOL_IR_NONE, NULL, 0);
        case SOL_IR_TYPE_NOMINAL:
        case SOL_IR_TYPE_TUPLE: {
            size_t count = type->argument_count;
            SolWasmTypeId *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
            if (count != 0 && arguments == NULL) {
                (void)sol_wasm_internal_error(emitter, "out of memory");
                return 0;
            }
            for (size_t index = 0; index < count; ++index) {
                arguments[index] = sol_wasm_type(emitter, env,
                    ir->type_ids[type->argument_offset + index], span);
            }
            SolWasmTypeId result = intern(emitter, type->kind,
                type->kind == SOL_IR_TYPE_NOMINAL ? type->definition : SOL_IR_NONE,
                arguments, count);
            free(arguments);
            return result;
        }
        default:
            /* Scalars, and function types, which have no structure the backend uses. */
            return intern(emitter, type->kind, SOL_IR_NONE, NULL, 0);
    }
}

SolWasmTypeEnv sol_wasm_nominal_env(const SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolWasmType *type = &emitter->types[id];
    return (SolWasmTypeEnv){
        .offset = emitter->ir->definitions[type->definition].generic_parameters.offset,
        .arguments = type->arguments,
        .count = type->argument_count,
    };
}

static bool type_is_intrinsic(const SolWasmEmitter *emitter, SolWasmTypeId id,
    SolIntrinsic intrinsic) {
    const SolWasmType *type = &emitter->types[id];
    return type->kind == SOL_IR_TYPE_NOMINAL
        && type->definition < emitter->ir->definition_count
        && emitter->ir->definitions[type->definition].intrinsic == intrinsic;
}

bool sol_wasm_type_is_list(const SolWasmEmitter *emitter, SolWasmTypeId type) {
    return type_is_intrinsic(emitter, type, SOL_INTRINSIC_LIST);
}

bool sol_wasm_type_is_map(const SolWasmEmitter *emitter, SolWasmTypeId type) {
    return type_is_intrinsic(emitter, type, SOL_INTRINSIC_MAP);
}

static bool fields_hold(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrSlice fields, SolWasmHeld held) {
    SolSpan nowhere = {0, 0};
    for (size_t index = 0; index < fields.count; ++index) {
        if (sol_wasm_type_holds(emitter, sol_wasm_type(emitter, env,
                emitter->ir->fields[fields.offset + index].type, nowhere), held)) {
            return true;
        }
    }
    return false;
}

bool sol_wasm_type_holds(SolWasmEmitter *emitter, SolWasmTypeId id, SolWasmHeld held) {
    const SolIr *ir = emitter->ir;
    if (emitter->types[id].holds[held] >= 2) return emitter->types[id].holds[held] == 3;
    /* A type met again while it is being decided adds nothing of its own. */
    if (emitter->types[id].holds[held] == 1) return false;
    emitter->types[id].holds[held] = 1;
    /* Copied: looking at nested types may move the type table. */
    SolWasmType type = emitter->types[id];
    bool holds = type.kind == SOL_IR_TYPE_TEXT && held == SOL_WASM_HELD_TEXT;
    bool collection = sol_wasm_type_is_list(emitter, id) || sol_wasm_type_is_map(emitter, id);
    if (collection && held == SOL_WASM_HELD_COLLECTION) holds = true;
    if (type.kind == SOL_IR_TYPE_TUPLE || collection) {
        /* The elements of a tuple, list or map. */
        for (size_t index = 0; !holds && index < type.argument_count; ++index) {
            holds = sol_wasm_type_holds(emitter, emitter->types[id].arguments[index], held);
        }
    } else if (type.kind == SOL_IR_TYPE_NOMINAL && type.definition < ir->definition_count) {
        const SolIrDefinition *definition = &ir->definitions[type.definition];
        SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
        SolSpan nowhere = {0, 0};
        if (definition->kind == SOL_IR_DEFINITION_RECORD) {
            holds = fields_hold(emitter, &env, definition->fields, held);
        } else if (definition->kind == SOL_IR_DEFINITION_ENUM) {
            for (size_t index = 0; !holds && index < definition->variants.count; ++index) {
                holds = fields_hold(emitter, &env,
                    ir->variants[definition->variants.offset + index].fields, held);
            }
        } else if (definition->kind == SOL_IR_DEFINITION_DISTINCT
            || definition->kind == SOL_IR_DEFINITION_REFINED) {
            holds = sol_wasm_type_holds(emitter,
                sol_wasm_type(emitter, &env, definition->representation, nowhere), held);
        }
    }
    emitter->types[id].holds[held] = holds ? 3 : 2;
    return holds;
}

void sol_wasm_types_free(SolWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->type_count; ++index) {
        free(emitter->types[index].arguments);
    }
    free(emitter->types);
    emitter->types = NULL;
    emitter->type_count = 0;
}

/* Equality */

static void equality_name(SolWasmTypeId type, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "sol:equal:%zu", type);
}

SolWasmExpr sol_wasm_equal(SolWasmEmitter *emitter, SolWasmTypeId id,
    SolWasmExpr left, SolWasmExpr right, SolSpan span) {
    BinaryenModuleRef module = emitter->module;
    SolWasmType *type = &emitter->types[id];
    SolWasmExpr operands[2] = {left, right};
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
        case SOL_IR_TYPE_BOOL:
        case SOL_IR_TYPE_UNIT:
        case SOL_IR_TYPE_NEVER:
            return BinaryenBinary(module, BinaryenEqInt64(), left, right);
        case SOL_IR_TYPE_TEXT:
            return BinaryenCall(module,
                sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_TEXT_EQUAL), operands, 2,
                BinaryenTypeInt32());
        case SOL_IR_TYPE_NOMINAL: {
            const SolIrDefinition *definition = &emitter->ir->definitions[type->definition];
            if (definition->kind == SOL_IR_DEFINITION_DISTINCT
                || definition->kind == SOL_IR_DEFINITION_REFINED) {
                /* Same representation as the underlying type, so the same test. */
                SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
                return sol_wasm_equal(emitter,
                    sol_wasm_type(emitter, &env, definition->representation, span),
                    left, right, span);
            }
            if (definition->kind != SOL_IR_DEFINITION_RECORD
                && definition->kind != SOL_IR_DEFINITION_ENUM) break;
        }
        /* fall through */
        case SOL_IR_TYPE_TUPLE: {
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
    return sol_wasm_unsupported(emitter, span,
        "equality on capabilities and function values");
}

enum { LEFT, RIGHT };

static SolWasmExpr operand(SolWasmEmitter *emitter, BinaryenIndex which) {
    return BinaryenLocalGet(emitter->module, which, BinaryenTypeInt64());
}

/* `condition && rest` on i32 conditions, evaluating rest only when needed. */
static SolWasmExpr both(SolWasmEmitter *emitter, SolWasmExpr condition, SolWasmExpr rest) {
    return BinaryenIf(emitter->module, condition, rest, sol_wasm_i32(emitter, 0));
}

static SolWasmExpr slots_equal(SolWasmEmitter *emitter, SolWasmTypeId type,
    size_t slot, SolSpan span) {
    return sol_wasm_equal(emitter, type,
        sol_wasm_load(emitter, operand(emitter, LEFT), slot),
        sol_wasm_load(emitter, operand(emitter, RIGHT), slot), span);
}

/* Whether the IR fields in the slice, stored from first_slot on, are all equal. */
static SolWasmExpr fields_equal(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrSlice fields, size_t first_slot, SolSpan span) {
    SolWasmExpr equal = sol_wasm_i32(emitter, 1);
    for (size_t index = fields.count; index != 0; --index) {
        SolWasmTypeId field = sol_wasm_type(emitter, env,
            emitter->ir->fields[fields.offset + index - 1].type, span);
        equal = both(emitter,
            slots_equal(emitter, field, first_slot + index - 1, span), equal);
    }
    return equal;
}

static SolWasmExpr tag_is(SolWasmEmitter *emitter, size_t tag) {
    return BinaryenBinary(emitter->module, BinaryenEqInt64(),
        sol_wasm_load(emitter, operand(emitter, LEFT), 0),
        sol_wasm_i64(emitter, (int64_t)tag));
}

/* The helper's body once both tags are known to be equal. */
static SolWasmExpr payloads_equal(SolWasmEmitter *emitter, SolWasmTypeId id, SolSpan span) {
    const SolIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    /* Copied: defining nested equalities may move the type table. */
    SolWasmType type = emitter->types[id];
    SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
    SolIrSlice variants = ir->definitions[type.definition].variants;
    SolWasmExpr equal = sol_wasm_i32(emitter, 1);
    for (size_t index = variants.count; index != 0; --index) {
        SolIrSlice fields = ir->variants[variants.offset + index - 1].fields;
        if (fields.count == 0) continue;
        equal = BinaryenIf(module, tag_is(emitter, index - 1),
            fields_equal(emitter, &env, fields, 1, span), equal);
    }
    return equal;
}

/* The element `index` (a local) of the list in local `list`. */
static SolWasmExpr list_element(SolWasmEmitter *emitter, BinaryenIndex list,
    BinaryenIndex index) {
    BinaryenModuleRef module = emitter->module;
    return sol_wasm_load(emitter,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, list),
            BinaryenBinary(module, BinaryenShlInt64(), operand(emitter, index),
                sol_wasm_i64(emitter, 3))),
        SOL_WASM_COLLECTION_HEADER);
}

/* Two lists are equal when they have the same length and equal elements at
   every position. */
static void define_list_equality(SolWasmEmitter *emitter, SolWasmTypeId id) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { COUNT = 2, INDEX };
    SolSpan span = emitter->types[id].equality_span;
    SolWasmTypeId element = emitter->types[id].arguments[0];
    SolWasmExpr step[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                operand(emitter, COUNT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 1)), NULL),
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt32(), sol_wasm_equal(emitter, element,
                list_element(emitter, LEFT, INDEX), list_element(emitter, RIGHT, INDEX),
                span)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
            operand(emitter, INDEX), sol_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "elements", NULL, NULL),
    };
    SolWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), operand(emitter, LEFT),
                operand(emitter, RIGHT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, COUNT,
            sol_wasm_load(emitter, operand(emitter, LEFT), SOL_WASM_COLLECTION_COUNT)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, COUNT),
                sol_wasm_load(emitter, operand(emitter, RIGHT), SOL_WASM_COLLECTION_COUNT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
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
static SolWasmExpr map_entry_part(SolWasmEmitter *emitter, BinaryenIndex map,
    BinaryenIndex index, size_t part) {
    BinaryenModuleRef module = emitter->module;
    return sol_wasm_load(emitter,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, map),
            BinaryenBinary(module, BinaryenShlInt64(), operand(emitter, index),
                sol_wasm_i64(emitter, 4))),
        SOL_WASM_COLLECTION_HEADER + part);
}

/*
 * Two maps are equal when they hold the same keys with equal values, in
 * whatever order: they have as many entries, and every entry of the left one
 * has a key the right one holds an equal value for.
 */
static void define_map_equality(SolWasmEmitter *emitter, SolWasmTypeId id) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { COUNT = 2, INDEX, OTHER };
    SolSpan span = emitter->types[id].equality_span;
    SolWasmTypeId value = emitter->types[id].arguments[1];
    SolWasmExpr find[2] = {operand(emitter, RIGHT), map_entry_part(emitter, LEFT, INDEX, 0)};
    SolWasmExpr step[6] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                operand(emitter, COUNT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, OTHER,
            sol_wasm_map_call(emitter, id, SOL_WASM_MAP_FIND, find, 2)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenLtSInt64(), operand(emitter, OTHER),
                sol_wasm_i64(emitter, 0)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt32(), sol_wasm_equal(emitter, value,
                map_entry_part(emitter, LEFT, INDEX, 1),
                map_entry_part(emitter, RIGHT, OTHER, 1), span)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
        BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
            operand(emitter, INDEX), sol_wasm_i64(emitter, 1))),
        BinaryenBreak(module, "entries", NULL, NULL),
    };
    SolWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), operand(emitter, LEFT),
                operand(emitter, RIGHT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 1)), NULL),
        BinaryenLocalSet(module, COUNT,
            sol_wasm_load(emitter, operand(emitter, LEFT), SOL_WASM_COLLECTION_COUNT)),
        BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, COUNT),
                sol_wasm_load(emitter, operand(emitter, RIGHT), SOL_WASM_COLLECTION_COUNT)),
            BinaryenReturn(module, sol_wasm_i32(emitter, 0)), NULL),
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

static void define_equality(SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    SolWasmType type = emitter->types[id];
    SolSpan span = type.equality_span;
    SolWasmExpr body;
    if (sol_wasm_type_is_list(emitter, id)) {
        define_list_equality(emitter, id);
        return;
    }
    if (sol_wasm_type_is_map(emitter, id)) {
        define_map_equality(emitter, id);
        return;
    }
    if (type.kind == SOL_IR_TYPE_TUPLE) {
        body = sol_wasm_i32(emitter, 1);
        for (size_t index = type.argument_count; index != 0; --index) {
            body = both(emitter,
                slots_equal(emitter, type.arguments[index - 1], index - 1, span), body);
        }
    } else if (type.kind == SOL_IR_TYPE_NOMINAL
        && ir->definitions[type.definition].kind == SOL_IR_DEFINITION_RECORD) {
        SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
        body = fields_equal(emitter, &env, ir->definitions[type.definition].fields, 0, span);
    } else {
        /* An enum value: `[tag][payload...]`. */
        body = both(emitter,
            BinaryenBinary(module, BinaryenEqInt64(),
                sol_wasm_load(emitter, operand(emitter, LEFT), 0),
                sol_wasm_load(emitter, operand(emitter, RIGHT), 0)),
            payloads_equal(emitter, id, span));
    }
    char name[40];
    equality_name(id, name, sizeof(name));
    BinaryenType parameters[2] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(parameters, 2),
        BinaryenTypeInt32(), NULL, 0, body);
}

bool sol_wasm_define_equalities(SolWasmEmitter *emitter) {
    /* A map type's helpers compare its keys, so the two feed each other. */
    bool defined = sol_wasm_define_map_helpers(emitter);
    /* Defining one helper can request more, which extend the table. */
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].equality_requested
            || emitter->types[id].equality_defined) continue;
        emitter->types[id].equality_defined = true;
        define_equality(emitter, id);
        defined = true;
    }
    return defined;
}

/* Argument checks */

typedef struct {
    SolWasmTypeId *items;
    size_t count;
    size_t capacity;
} TypeList;

static bool type_list_add(SolWasmEmitter *emitter, TypeList *list, SolWasmTypeId id) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : 2 * list->capacity;
        SolWasmTypeId *items = realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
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
static bool checked_refined(const SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolWasmType *type = &emitter->types[id];
    return type->kind == SOL_IR_TYPE_NOMINAL && type->argument_count == 0
        && type->definition < emitter->ir->definition_count
        && emitter->ir->definitions[type->definition].kind == SOL_IR_DEFINITION_REFINED;
}

static void field_types(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrSlice fields, TypeList *out) {
    SolSpan nowhere = {0, 0};
    for (size_t index = 0; index < fields.count; ++index) {
        (void)type_list_add(emitter, out, sol_wasm_type(emitter, env,
            emitter->ir->fields[fields.offset + index].type, nowhere));
    }
}

/* The types of the values a value of the type holds directly. */
static void type_parts(SolWasmEmitter *emitter, SolWasmTypeId id, TypeList *out) {
    const SolIr *ir = emitter->ir;
    /* Copied: looking at nested types may move the type table. */
    SolWasmType type = emitter->types[id];
    if (type.kind == SOL_IR_TYPE_TUPLE || sol_wasm_type_is_list(emitter, id)
        || sol_wasm_type_is_map(emitter, id)) {
        for (size_t index = 0; index < type.argument_count; ++index) {
            (void)type_list_add(emitter, out, type.arguments[index]);
        }
        return;
    }
    if (type.kind != SOL_IR_TYPE_NOMINAL || type.definition >= ir->definition_count) return;
    const SolIrDefinition *definition = &ir->definitions[type.definition];
    SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
    if (definition->kind == SOL_IR_DEFINITION_RECORD) {
        field_types(emitter, &env, definition->fields, out);
    } else if (definition->kind == SOL_IR_DEFINITION_ENUM) {
        for (size_t index = 0; index < definition->variants.count; ++index) {
            field_types(emitter, &env, ir->variants[definition->variants.offset + index].fields,
                out);
        }
    } else if (definition->kind == SOL_IR_DEFINITION_DISTINCT || checked_refined(emitter, id)) {
        SolSpan nowhere = {0, 0};
        (void)type_list_add(emitter, out,
            sol_wasm_type(emitter, &env, definition->representation, nowhere));
    }
}

/* Whether a value of the type can hold a refined value that is checked. */
static bool holds_refined(SolWasmEmitter *emitter, SolWasmTypeId id) {
    TypeList seen = {0};
    TypeList pending = {0};
    bool holds = false;
    (void)type_list_add(emitter, &pending, id);
    while (!holds && pending.count != 0) {
        SolWasmTypeId next = pending.items[--pending.count];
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

bool sol_wasm_refinements_check(SolWasmEmitter *emitter, SolWasmTypeId id, char *name,
    size_t capacity) {
    if (!holds_refined(emitter, id)) return false;
    emitter->types[id].refinements_requested = true;
    (void)snprintf(name, capacity, "sol:refinements:%zu", id);
    return true;
}

enum { CHECKED, FOUND, ITEM, ITEMS };

/* Checks the part, of the type, that `value` reads, if it can hold a refined
   value; the function returns what that check found, if anything. */
static void check_part(SolWasmEmitter *emitter, SolWasmExprList *list, SolWasmTypeId part,
    SolWasmExpr value) {
    BinaryenModuleRef module = emitter->module;
    char name[48];
    if (!sol_wasm_refinements_check(emitter, part, name, sizeof(name))) return;
    (void)sol_wasm_list_push(emitter, list, BinaryenLocalSet(module, FOUND,
        BinaryenCall(module, name, &value, 1, BinaryenTypeInt64())));
    (void)sol_wasm_list_push(emitter, list, BinaryenIf(module,
        BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, FOUND),
            sol_wasm_i64(emitter, 0)),
        BinaryenReturn(module, operand(emitter, FOUND)), NULL));
}

/* Checks the fields, of the types in `parts` from `first` on, stored from slot `slot`. */
static void check_slots(SolWasmEmitter *emitter, SolWasmExprList *list,
    const TypeList *parts, size_t first, size_t count, size_t slot) {
    for (size_t index = 0; index < count; ++index) {
        check_part(emitter, list, parts->items[first + index],
            sol_wasm_load(emitter, operand(emitter, CHECKED), slot + index));
    }
}

/* Checks each item of a list or entry of a map, in order. */
static SolWasmExpr check_items(SolWasmEmitter *emitter, const TypeList *parts, bool map) {
    BinaryenModuleRef module = emitter->module;
    SolWasmExprList step = {0};
    (void)sol_wasm_list_push(emitter, &step, BinaryenBreak(module, "items.done",
        BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, ITEM),
            operand(emitter, ITEMS)), NULL));
    for (size_t part = 0; part < parts->count; ++part) {
        check_part(emitter, &step, parts->items[part], map
            ? map_entry_part(emitter, CHECKED, ITEM, part)
            : list_element(emitter, CHECKED, ITEM));
    }
    (void)sol_wasm_list_push(emitter, &step, BinaryenLocalSet(module, ITEM,
        BinaryenBinary(module, BinaryenAddInt64(), operand(emitter, ITEM),
            sol_wasm_i64(emitter, 1))));
    (void)sol_wasm_list_push(emitter, &step, BinaryenBreak(module, "items", NULL, NULL));
    SolWasmExpr loop[2] = {
        BinaryenLocalSet(module, ITEMS,
            sol_wasm_load(emitter, operand(emitter, CHECKED), SOL_WASM_COLLECTION_COUNT)),
        BinaryenLoop(module, "items", BinaryenBlock(module, NULL, step.items,
            (BinaryenIndex)step.count, BinaryenTypeNone())),
    };
    sol_wasm_list_free(&step);
    return BinaryenBlock(module, "items.done", loop, 2, BinaryenTypeNone());
}

static void define_refinements_check(SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    SolWasmType type = emitter->types[id];
    TypeList parts = {0};
    type_parts(emitter, id, &parts);
    SolWasmExprList body = {0};
    if (sol_wasm_type_is_list(emitter, id) || sol_wasm_type_is_map(emitter, id)) {
        (void)sol_wasm_list_push(emitter, &body,
            check_items(emitter, &parts, sol_wasm_type_is_map(emitter, id)));
    } else if (type.kind == SOL_IR_TYPE_NOMINAL
        && ir->definitions[type.definition].kind == SOL_IR_DEFINITION_ENUM) {
        /* `[tag][payload...]`: the payload of the value's variant. */
        SolIrSlice variants = ir->definitions[type.definition].variants;
        size_t first = 0;
        for (size_t variant = 0; variant < variants.count; ++variant) {
            size_t count = ir->variants[variants.offset + variant].fields.count;
            SolWasmExprList payload = {0};
            check_slots(emitter, &payload, &parts, first, count, 1);
            first += count;
            if (payload.count == 0) continue;
            (void)sol_wasm_list_push(emitter, &body, BinaryenIf(module,
                BinaryenBinary(module, BinaryenEqInt64(),
                    sol_wasm_load(emitter, operand(emitter, CHECKED), 0),
                    sol_wasm_i64(emitter, (int64_t)variant)),
                BinaryenBlock(module, NULL, payload.items, (BinaryenIndex)payload.count,
                    BinaryenTypeNone()), NULL));
            sol_wasm_list_free(&payload);
        }
    } else if (type.kind == SOL_IR_TYPE_NOMINAL
        && (ir->definitions[type.definition].kind == SOL_IR_DEFINITION_DISTINCT
            || checked_refined(emitter, id))) {
        /* The same representation as the underlying value. */
        check_part(emitter, &body, parts.items[0], operand(emitter, CHECKED));
        if (checked_refined(emitter, id)) {
            SolWasmExpr value = operand(emitter, CHECKED);
            const char *refined = ir->definitions[type.definition].name;
            size_t length = (size_t)snprintf(NULL, 0, SOL_ARGUMENT_VIOLATION_FORMAT, refined);
            char *message = malloc(length + 1);
            if (message == NULL) {
                (void)sol_wasm_internal_error(emitter, "out of memory");
            } else {
                (void)snprintf(message, length + 1, SOL_ARGUMENT_VIOLATION_FORMAT, refined);
                (void)sol_wasm_list_push(emitter, &body, BinaryenIf(module,
                    BinaryenUnary(module, BinaryenEqZInt64(), BinaryenCall(module,
                        sol_wasm_unit(emitter, SOL_WASM_UNIT_REFINEMENT, type.definition),
                        &value, 1, i64)),
                    BinaryenReturn(module, sol_wasm_i64(emitter,
                        (int64_t)sol_wasm_static_text(emitter, message, length))), NULL));
                free(message);
            }
        }
    } else {
        /* A tuple or record: one slot per element or field. */
        check_slots(emitter, &body, &parts, 0, parts.count, 0);
    }
    (void)sol_wasm_list_push(emitter, &body, sol_wasm_i64(emitter, 0));
    char name[48];
    (void)snprintf(name, sizeof(name), "sol:refinements:%zu", id);
    BinaryenType locals[3] = {i64, i64, i64};
    (void)BinaryenAddFunction(module, name, i64, i64, locals, 3,
        BinaryenBlock(module, NULL, body.items, (BinaryenIndex)body.count, i64));
    sol_wasm_list_free(&body);
    free(parts.items);
}

bool sol_wasm_define_refinements_checks(SolWasmEmitter *emitter) {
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

static void render_name(SolWasmTypeId type, char *name, size_t capacity) {
    (void)snprintf(name, capacity, "sol:render:%zu", type);
}

static SolWasmExpr render_literal(SolWasmEmitter *emitter, const char *text) {
    SolWasmExpr address = sol_wasm_i64(emitter,
        (int64_t)sol_wasm_static_text(emitter, text, strlen(text)));
    return BinaryenCall(emitter->module,
        sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_TEXT), &address, 1,
        BinaryenTypeNone());
}

/* Appends the text of `value`, which has the given type. */
static SolWasmExpr render_value(SolWasmEmitter *emitter, SolWasmTypeId id,
    SolWasmExpr value) {
    BinaryenModuleRef module = emitter->module;
    switch (emitter->types[id].kind) {
        case SOL_IR_TYPE_INT64:
            return BinaryenCall(module,
                sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_INT), &value, 1,
                BinaryenTypeNone());
        case SOL_IR_TYPE_BOOL:
            return BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), value, sol_wasm_i64(emitter, 0)),
                render_literal(emitter, "true"), render_literal(emitter, "false"));
        case SOL_IR_TYPE_UNIT: {
            SolWasmExpr children[2] = {
                BinaryenDrop(module, value), render_literal(emitter, "()"),
            };
            return BinaryenBlock(module, NULL, children, 2, BinaryenTypeNone());
        }
        case SOL_IR_TYPE_TEXT:
            return BinaryenCall(module,
                sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_RENDER_QUOTED), &value, 1,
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
static void render_fields(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrSlice fields, size_t first_slot, bool named, SolWasmExprList *list) {
    const SolIr *ir = emitter->ir;
    SolSpan nowhere = {0, 0};
    for (size_t index = 0; index < fields.count; ++index) {
        const SolIrField *field = &ir->fields[fields.offset + index];
        if (index != 0) (void)sol_wasm_list_push(emitter, list, render_literal(emitter, ", "));
        if (named) {
            (void)sol_wasm_list_push(emitter, list, render_literal(emitter, field->name));
            (void)sol_wasm_list_push(emitter, list, render_literal(emitter, " = "));
        }
        SolWasmTypeId type = sol_wasm_type(emitter, env, field->type, nowhere);
        (void)sol_wasm_list_push(emitter, list, render_value(emitter, type,
            sol_wasm_load(emitter, operand(emitter, LEFT), first_slot + index)));
    }
}

static void define_renderer(SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    /* Copied: rendering nested types may move the type table. */
    SolWasmType type = emitter->types[id];
    SolWasmExprList list = {0};
    BinaryenIndex local_count = 0;
    if (type.kind == SOL_IR_TYPE_TUPLE) {
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "("));
        for (size_t index = 0; index < type.argument_count; ++index) {
            if (index != 0) {
                (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, ", "));
            }
            (void)sol_wasm_list_push(emitter, &list, render_value(emitter,
                emitter->types[id].arguments[index],
                sol_wasm_load(emitter, operand(emitter, LEFT), index)));
        }
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, ")"));
    } else if (sol_wasm_type_is_map(emitter, id)) {
        /* `[k: v, k: v]`, and `[:]` for a map without entries. */
        enum { INDEX = 1 };
        local_count = 1;
        SolWasmExpr count = sol_wasm_load(emitter, operand(emitter, LEFT),
            SOL_WASM_COLLECTION_COUNT);
        SolWasmExpr step[6] = {
            BinaryenBreak(module, "rendered",
                BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                    BinaryenExpressionCopy(count, module)), NULL),
            BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, INDEX),
                    sol_wasm_i64(emitter, 0)),
                render_literal(emitter, ", "), NULL),
            render_value(emitter, emitter->types[id].arguments[0],
                map_entry_part(emitter, LEFT, INDEX, 0)),
            render_literal(emitter, ": "),
            render_value(emitter, emitter->types[id].arguments[1],
                map_entry_part(emitter, LEFT, INDEX, 1)),
            BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, INDEX), sol_wasm_i64(emitter, 1))),
        };
        SolWasmExpr repeat[2] = {
            BinaryenBlock(module, NULL, step, 6, BinaryenTypeNone()),
            BinaryenBreak(module, "entries", NULL, NULL),
        };
        SolWasmExpr loop = BinaryenLoop(module, "entries",
            BinaryenBlock(module, NULL, repeat, 2, BinaryenTypeUnreachable()));
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "["));
        (void)sol_wasm_list_push(emitter, &list, BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), count),
            render_literal(emitter, ":"), NULL));
        (void)sol_wasm_list_push(emitter, &list,
            BinaryenBlock(module, "rendered", &loop, 1, BinaryenTypeNone()));
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "]"));
    } else if (sol_wasm_type_is_list(emitter, id)) {
        /* `[a, b]`, as the interpreter renders it. */
        enum { INDEX = 1 };
        local_count = 1;
        SolWasmExpr step[4] = {
            BinaryenBreak(module, "rendered",
                BinaryenBinary(module, BinaryenGeUInt64(), operand(emitter, INDEX),
                    sol_wasm_load(emitter, operand(emitter, LEFT),
                        SOL_WASM_COLLECTION_COUNT)), NULL),
            BinaryenIf(module,
                BinaryenBinary(module, BinaryenNeInt64(), operand(emitter, INDEX),
                    sol_wasm_i64(emitter, 0)),
                render_literal(emitter, ", "), NULL),
            render_value(emitter, emitter->types[id].arguments[0],
                list_element(emitter, LEFT, INDEX)),
            BinaryenLocalSet(module, INDEX, BinaryenBinary(module, BinaryenAddInt64(),
                operand(emitter, INDEX), sol_wasm_i64(emitter, 1))),
        };
        SolWasmExpr repeat[2] = {
            BinaryenBlock(module, NULL, step, 4, BinaryenTypeNone()),
            BinaryenBreak(module, "elements", NULL, NULL),
        };
        SolWasmExpr loop = BinaryenLoop(module, "elements",
            BinaryenBlock(module, NULL, repeat, 2, BinaryenTypeUnreachable()));
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "["));
        (void)sol_wasm_list_push(emitter, &list,
            BinaryenBlock(module, "rendered", &loop, 1, BinaryenTypeNone()));
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "]"));
    } else if (type.kind == SOL_IR_TYPE_NOMINAL
        && type.definition < ir->definition_count) {
        const SolIrDefinition *definition = &ir->definitions[type.definition];
        SolWasmTypeEnv env = sol_wasm_nominal_env(emitter, id);
        SolSpan nowhere = {0, 0};
        (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, definition->name));
        if (definition->kind == SOL_IR_DEFINITION_RECORD) {
            bool empty = definition->fields.count == 0;
            (void)sol_wasm_list_push(emitter, &list,
                render_literal(emitter, empty ? " {" : " { "));
            render_fields(emitter, &env, definition->fields, 0, true, &list);
            (void)sol_wasm_list_push(emitter, &list,
                render_literal(emitter, empty ? "}" : " }"));
        } else if (definition->kind == SOL_IR_DEFINITION_ENUM) {
            (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "."));
            /* One arm per variant, chosen by the value's tag. */
            SolWasmExpr chosen = BinaryenNop(module);
            for (size_t index = definition->variants.count; index != 0; --index) {
                const SolIrVariant *variant
                    = &ir->variants[definition->variants.offset + index - 1];
                SolWasmExprList arm = {0};
                (void)sol_wasm_list_push(emitter, &arm, render_literal(emitter, variant->name));
                if (variant->fields.count != 0) {
                    (void)sol_wasm_list_push(emitter, &arm, render_literal(emitter, "("));
                    render_fields(emitter, &env, variant->fields, 1, false, &arm);
                    (void)sol_wasm_list_push(emitter, &arm, render_literal(emitter, ")"));
                }
                SolWasmExpr body = BinaryenBlock(module, NULL, arm.items,
                    (BinaryenIndex)arm.count, BinaryenTypeNone());
                sol_wasm_list_free(&arm);
                chosen = BinaryenIf(module, tag_is(emitter, index - 1), body, chosen);
            }
            (void)sol_wasm_list_push(emitter, &list, chosen);
        } else if (definition->kind == SOL_IR_DEFINITION_DISTINCT
            || definition->kind == SOL_IR_DEFINITION_REFINED) {
            /* The value is its underlying value. */
            (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "("));
            (void)sol_wasm_list_push(emitter, &list, render_value(emitter,
                sol_wasm_type(emitter, &env, definition->representation, nowhere),
                operand(emitter, LEFT)));
            (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, ")"));
        }
    }
    char name[40];
    render_name(id, name, sizeof(name));
    BinaryenType parameter = BinaryenTypeInt64();
    BinaryenType locals[2] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(&parameter, 1),
        BinaryenTypeNone(), locals, local_count, BinaryenBlock(module, NULL, list.items,
            (BinaryenIndex)list.count, BinaryenTypeNone()));
    sol_wasm_list_free(&list);
}

bool sol_wasm_define_renderers(SolWasmEmitter *emitter) {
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

int64_t sol_wasm_error_tag(SolWasmEmitter *emitter, SolWasmTypeId type) {
    emitter->failure_used = true;
    if (type < emitter->type_count) emitter->types[type].is_error = true;
    return (int64_t)type + 1;
}

/*
 * `sol:unhandled`: the pending failure reached an entry point. Reports it the
 * way the interpreter does, with the `fail` site as the location and
 * "unhandled failure: " followed by the error's text as the message.
 */
void sol_wasm_define_unhandled(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    SolWasmExprList list = {0};
    /* The length slot; the text grows as it is rendered. */
    SolWasmExpr size = sol_wasm_i64(emitter, 8);
    (void)sol_wasm_list_push(emitter, &list, BinaryenGlobalSet(module,
        SOL_WASM_GLOBAL_RENDER, BinaryenCall(module,
            sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_ALLOC), &size, 1, i64)));
    (void)sol_wasm_list_push(emitter, &list, sol_wasm_store(emitter,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_RENDER, i64), 0,
        sol_wasm_i64(emitter, 0)));
    (void)sol_wasm_list_push(emitter, &list, render_literal(emitter, "unhandled failure: "));
    for (size_t id = 0; id < emitter->type_count; ++id) {
        if (!emitter->types[id].is_error) continue;
        (void)sol_wasm_list_push(emitter, &list, BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(),
                BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING, i64),
                sol_wasm_i64(emitter, (int64_t)id + 1)),
            render_value(emitter, id,
                BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_VALUE, i64)),
            NULL));
    }
    (void)sol_wasm_list_push(emitter, &list, sol_wasm_fail_at_text(emitter,
        SOL_INTERPRETER_UNHANDLED_FAILURE,
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32()),
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32()),
        BinaryenGlobalGet(module, SOL_WASM_GLOBAL_RENDER, i64)));
    (void)BinaryenAddFunction(module, SOL_WASM_UNHANDLED, BinaryenTypeNone(),
        BinaryenTypeNone(), NULL, 0, BinaryenBlock(module, NULL, list.items,
            (BinaryenIndex)list.count, BinaryenTypeUnreachable()));
    sol_wasm_list_free(&list);
}

