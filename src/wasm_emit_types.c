#include "wasm_emit_internal.h"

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
        case SOL_IR_TYPE_OPTION:
        case SOL_IR_TYPE_RESULT:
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
        case SOL_IR_TYPE_OPTION:
        case SOL_IR_TYPE_RESULT:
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
    if (type.kind == SOL_IR_TYPE_OPTION) {
        return BinaryenIf(module, tag_is(emitter, 0), sol_wasm_i32(emitter, 1),
            slots_equal(emitter, type.arguments[0], 1, span));
    }
    if (type.kind == SOL_IR_TYPE_RESULT) {
        return BinaryenIf(module, tag_is(emitter, 0),
            slots_equal(emitter, type.arguments[0], 1, span),
            slots_equal(emitter, type.arguments[1], 1, span));
    }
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

static void define_equality(SolWasmEmitter *emitter, SolWasmTypeId id) {
    const SolIr *ir = emitter->ir;
    BinaryenModuleRef module = emitter->module;
    SolWasmType type = emitter->types[id];
    SolSpan span = type.equality_span;
    SolWasmExpr body;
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
        /* Enum, Option, Result: `[tag][payload...]`. */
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
    bool defined = false;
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
