#include "wasm_emit_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Module-level half of the Sol -> Wasm emitter: the instance worklist, static
 * data, the runtime routines every module carries (failure protocol, call
 * depth, allocation, checked arithmetic), entry wrappers, and serialization.
 * The lowering of Sol constructs lives in wasm_emit_body.c.
 */

#define GLOBAL_DEPTH SOL_WASM_GLOBAL_DEPTH
#define GLOBAL_HEAP "sol.heap"
#define MEMORY_NAME "memory"
#define WASM_PAGE_BYTES 65536u
#define DEFAULT_MEMORY_PAGE_LIMIT 16384u

static const char *const runtime_names[SOL_WASM_RUNTIME_COUNT] = {
    [SOL_WASM_RUNTIME_FAIL] = "sol.fail",
    [SOL_WASM_RUNTIME_ENTER] = "sol.enter",
    [SOL_WASM_RUNTIME_ALLOC] = "sol.alloc",
    [SOL_WASM_RUNTIME_ADD] = "sol.add",
    [SOL_WASM_RUNTIME_SUB] = "sol.sub",
    [SOL_WASM_RUNTIME_MUL] = "sol.mul",
    [SOL_WASM_RUNTIME_DIV] = "sol.div",
    [SOL_WASM_RUNTIME_REM] = "sol.rem",
    [SOL_WASM_RUNTIME_NEG] = "sol.neg",
};

void sol_wasm_module_init(SolWasmModule *module) {
    if (module != NULL) memset(module, 0, sizeof(*module));
}

void sol_wasm_module_free(SolWasmModule *module) {
    if (module == NULL) return;
    for (size_t index = 0; index < module->import_count; ++index) {
        free(module->imports[index].name);
    }
    free(module->imports);
    free(module->bytes);
    memset(module, 0, sizeof(*module));
}

/* Diagnostics */

SolWasmExpr sol_wasm_unsupported(SolWasmEmitter *emitter, SolSpan span, const char *what) {
    emitter->failed = true;
    (void)sol_diagnostics_add(emitter->diagnostics, SOL_WASM_UNSUPPORTED_CODE,
        SOL_SEVERITY_ERROR, span, "%s is not yet supported by the Wasm backend", what);
    return BinaryenUnreachable(emitter->module);
}

SolWasmExpr sol_wasm_internal_error(SolWasmEmitter *emitter, const char *message) {
    /* One internal error is enough; later ones are usually consequences. */
    if (!emitter->failed) {
        (void)sol_diagnostics_add(emitter->diagnostics, SOL_WASM_INTERNAL_CODE,
            SOL_SEVERITY_ERROR, (SolSpan){0, 0},
            "internal Wasm backend error: %s", message);
    }
    emitter->failed = true;
    return BinaryenUnreachable(emitter->module);
}

/* Small builders */

SolWasmExpr sol_wasm_i32(SolWasmEmitter *emitter, int32_t value) {
    return BinaryenConst(emitter->module, BinaryenLiteralInt32(value));
}

SolWasmExpr sol_wasm_i64(SolWasmEmitter *emitter, int64_t value) {
    return BinaryenConst(emitter->module, BinaryenLiteralInt64(value));
}

static SolWasmExpr offset_i32(SolWasmEmitter *emitter, size_t offset) {
    return sol_wasm_i32(emitter, offset > INT32_MAX ? INT32_MAX : (int32_t)offset);
}

bool sol_wasm_list_push(SolWasmEmitter *emitter, SolWasmExprList *list, SolWasmExpr item) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        SolWasmExpr *items = capacity > SIZE_MAX / sizeof(*items) ? NULL
            : realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return false;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = item;
    return true;
}

void sol_wasm_list_free(SolWasmExprList *list) {
    free(list->items);
    memset(list, 0, sizeof(*list));
}

/* Static data */

static bool data_reserve(SolWasmEmitter *emitter, size_t bytes) {
    if (bytes > UINT32_MAX - SOL_WASM_STATIC_BASE - emitter->data_length) {
        (void)sol_wasm_internal_error(emitter, "static data exceeds the 32-bit address space");
        return false;
    }
    size_t required = emitter->data_length + bytes;
    if (required <= emitter->data_capacity) return true;
    size_t capacity = emitter->data_capacity == 0 ? 256 : emitter->data_capacity;
    while (capacity < required) capacity *= 2;
    uint8_t *data = realloc(emitter->data, capacity);
    if (data == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return false;
    }
    emitter->data = data;
    emitter->data_capacity = capacity;
    return true;
}

static void data_put_i64(SolWasmEmitter *emitter, uint64_t value) {
    for (size_t byte = 0; byte < 8; ++byte) {
        emitter->data[emitter->data_length++] = (uint8_t)(value >> (8 * byte));
    }
}

size_t sol_wasm_static_text(SolWasmEmitter *emitter, const char *bytes, size_t length) {
    for (size_t index = 0; index < emitter->text_count; ++index) {
        const SolWasmStaticText *text = &emitter->texts[index];
        size_t start = text->address - SOL_WASM_STATIC_BASE + 8;
        if (text->length == length
            && (length == 0 || memcmp(emitter->data + start, bytes, length) == 0)) {
            return text->address;
        }
    }
    if (emitter->text_count == emitter->text_capacity) {
        size_t capacity = emitter->text_capacity == 0 ? 16 : emitter->text_capacity * 2;
        SolWasmStaticText *texts = capacity > SIZE_MAX / sizeof(*texts) ? NULL
            : realloc(emitter->texts, capacity * sizeof(*texts));
        if (texts == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->texts = texts;
        emitter->text_capacity = capacity;
    }
    /* [length: i64][bytes...], padded so every object starts 8-aligned. */
    size_t padded = length > SIZE_MAX - 7 ? SIZE_MAX : (length + 7) & ~(size_t)7;
    if (padded > UINT32_MAX || !data_reserve(emitter, 8 + padded)) return 0;
    size_t address = SOL_WASM_STATIC_BASE + emitter->data_length;
    data_put_i64(emitter, (uint64_t)length);
    if (length != 0) memcpy(emitter->data + emitter->data_length, bytes, length);
    memset(emitter->data + emitter->data_length + length, 0, padded - length);
    emitter->data_length += padded;
    emitter->texts[emitter->text_count++] = (SolWasmStaticText){address, length};
    return address;
}

/* Instances */

const char *sol_wasm_instance(SolWasmEmitter *emitter, SolIrCallableId callable) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        if (emitter->instances[index].callable == callable
            && emitter->instances[index].type_argument_count == 0) {
            return emitter->instances[index].name;
        }
    }
    if (emitter->instance_count == emitter->instance_capacity) {
        size_t capacity = emitter->instance_capacity == 0
            ? 16 : emitter->instance_capacity * 2;
        SolWasmInstance *instances = capacity > SIZE_MAX / sizeof(*instances) ? NULL
            : realloc(emitter->instances, capacity * sizeof(*instances));
        if (instances == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return "sol.missing";
        }
        emitter->instances = instances;
        emitter->instance_capacity = capacity;
    }
    SolWasmInstance *instance = &emitter->instances[emitter->instance_count];
    memset(instance, 0, sizeof(*instance));
    instance->callable = callable;
    (void)snprintf(instance->name, sizeof(instance->name), "%.30s#%zu",
        emitter->ir->callables[callable].name, emitter->instance_count);
    ++emitter->instance_count;
    /* Binaryen interns names, so the caller may use this before any regrowth. */
    return instance->name;
}

static void emit_instance(SolWasmEmitter *emitter, size_t index) {
    /* The instance array may move while this function's callees are queued. */
    SolWasmInstance instance = emitter->instances[index];
    const SolIr *ir = emitter->ir;
    const SolIrCallable *callable = &ir->callables[instance.callable];
    SolWasmFunction function = {
        .emitter = emitter,
        .instance = &instance,
        .callable = callable,
        .parameter_count = (BinaryenIndex)callable->parameters.count,
        .contract_result = SOL_WASM_NO_LOCAL,
    };
    function.local_slots = ir->local_count == 0 ? NULL
        : malloc(ir->local_count * sizeof(*function.local_slots));
    function.snapshot_slots = ir->snapshot_count == 0 ? NULL
        : malloc(ir->snapshot_count * sizeof(*function.snapshot_slots));
    BinaryenType *parameter_types = callable->parameters.count == 0 ? NULL
        : malloc(callable->parameters.count * sizeof(*parameter_types));
    if ((ir->local_count != 0 && function.local_slots == NULL)
        || (ir->snapshot_count != 0 && function.snapshot_slots == NULL)
        || (callable->parameters.count != 0 && parameter_types == NULL)) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        goto done;
    }
    for (size_t local = 0; local < ir->local_count; ++local) {
        function.local_slots[local] = SOL_WASM_NO_LOCAL;
    }
    for (size_t snapshot = 0; snapshot < ir->snapshot_count; ++snapshot) {
        function.snapshot_slots[snapshot] = SOL_WASM_NO_LOCAL;
    }
    for (size_t parameter = 0; parameter < callable->parameters.count; ++parameter) {
        function.local_slots[ir->roots[callable->parameters.offset + parameter]]
            = (BinaryenIndex)parameter;
        parameter_types[parameter] = BinaryenTypeInt64();
    }

    SolWasmExpr body = sol_wasm_lower_function(&function);

    BinaryenType *local_types = function.local_count == 0 ? NULL
        : malloc(function.local_count * sizeof(*local_types));
    if (function.local_count != 0 && local_types == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        goto done;
    }
    for (BinaryenIndex local = 0; local < function.local_count; ++local) {
        local_types[local] = BinaryenTypeInt64();
    }
    (void)BinaryenAddFunction(emitter->module, instance.name,
        BinaryenTypeCreate(parameter_types, (BinaryenIndex)callable->parameters.count),
        BinaryenTypeInt64(), local_types, function.local_count, body);
    free(local_types);

    /*
     * Everything live in a frame is a parameter, a local, or an operand-stack
     * temporary of the expression being evaluated; lowering one Sol expression
     * never keeps more than four temporaries of its own alive.
     */
    size_t slots = callable->parameters.count + function.local_count
        + 4 * function.max_expression_depth + function.max_call_operands;
    if (slots > emitter->frame_slots) emitter->frame_slots = slots;
done:
    free(parameter_types);
    free(function.snapshot_slots);
    free(function.local_slots);
}

/* Failure protocol */

const char *sol_wasm_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    emitter->runtime_used[routine] = true;
    return runtime_names[routine];
}

static SolWasmExpr fail_call(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, SolWasmExpr message) {
    SolWasmExpr operands[4] = {sol_wasm_i32(emitter, (int32_t)code), start, end, message};
    SolWasmExpr children[2] = {
        BinaryenCall(emitter->module, sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_FAIL),
            operands, 4, BinaryenTypeNone()),
        BinaryenUnreachable(emitter->module),
    };
    return BinaryenBlock(emitter->module, NULL, children, 2, BinaryenTypeUnreachable());
}

SolWasmExpr sol_wasm_fail_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, SolWasmExpr message) {
    return fail_call(emitter, code, offset_i32(emitter, span.start),
        offset_i32(emitter, span.end), message);
}

SolWasmExpr sol_wasm_fail(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, const char *message) {
    return sol_wasm_fail_text(emitter, code, span, sol_wasm_i64(emitter,
        (int64_t)sol_wasm_static_text(emitter, message, strlen(message))));
}

/* Runtime routines */

static BinaryenType type_of(const BinaryenType *types, size_t count) {
    BinaryenType copy[4];
    memcpy(copy, types, count * sizeof(*copy));
    return BinaryenTypeCreate(copy, (BinaryenIndex)count);
}

static SolWasmExpr local_get(SolWasmEmitter *emitter, BinaryenIndex index, BinaryenType type) {
    return BinaryenLocalGet(emitter->module, index, type);
}

static SolWasmExpr binary(SolWasmEmitter *emitter, BinaryenOp op,
    SolWasmExpr left, SolWasmExpr right) {
    return BinaryenBinary(emitter->module, op, left, right);
}

/* (code, span start, span end, message): publish the failure, then trap. */
static void define_fail(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    SolWasmExpr body[5] = {
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_CODE, local_get(emitter, 0, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_START,
            local_get(emitter, 1, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_END,
            local_get(emitter, 2, i32)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_MESSAGE,
            local_get(emitter, 3, i64)),
        BinaryenUnreachable(module),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_FAIL],
        type_of((BinaryenType[]){i32, i32, i32, i64}, 4), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 5, BinaryenTypeUnreachable()));
}

/*
 * (span start, span end): the interpreter's call-depth check, made by the
 * caller once its arguments are evaluated. The callee leaves in its epilogue.
 */
static void define_enter(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    static const char message[] = "call depth limit exceeded";
    SolWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGeUInt64(), BinaryenGlobalGet(module, GLOBAL_DEPTH, i64),
                BinaryenGlobalGet(module, SOL_WASM_EXPORT_CALL_DEPTH_LIMIT, i64)),
            fail_call(emitter, SOL_INTERPRETER_CALL_DEPTH_LIMIT, local_get(emitter, 0, i32),
                local_get(emitter, 1, i32), sol_wasm_i64(emitter,
                    (int64_t)sol_wasm_static_text(emitter, message, sizeof(message) - 1))),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, binary(emitter, BinaryenAddInt64(),
            BinaryenGlobalGet(module, GLOBAL_DEPTH, i64), sol_wasm_i64(emitter, 1))),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_ENTER],
        type_of((BinaryenType[]){i32, i32}, 2), BinaryenTypeNone(), NULL, 0,
        BinaryenBlock(module, NULL, body, 2, BinaryenTypeNone()));
}

/*
 * (size) -> address: bump allocation of 8-aligned storage. Memory grows on
 * demand; reaching the module's maximum is a Sol failure, not a bare trap.
 */
static void define_alloc(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { SIZE, ADDRESS, END, MEMORY_END };
    SolSpan nowhere = {0, 0};
    static const char message[] = "Wasm memory limit exceeded";
    SolWasmExpr grow_pages = BinaryenUnary(module, BinaryenWrapInt64(),
        binary(emitter, BinaryenShrUInt64(),
            binary(emitter, BinaryenAddInt64(),
                binary(emitter, BinaryenSubInt64(), local_get(emitter, END, i64),
                    local_get(emitter, MEMORY_END, i64)),
                sol_wasm_i64(emitter, WASM_PAGE_BYTES - 1)),
            sol_wasm_i64(emitter, 16)));
    SolWasmExpr body[7] = {
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, SIZE, i64),
                sol_wasm_i64(emitter, (int64_t)UINT32_MAX)),
            sol_wasm_fail(emitter, SOL_INTERPRETER_VALUE_LIMIT, nowhere, message), NULL),
        BinaryenLocalSet(module, ADDRESS, BinaryenGlobalGet(module, GLOBAL_HEAP, i64)),
        BinaryenLocalSet(module, END, binary(emitter, BinaryenAddInt64(),
            local_get(emitter, ADDRESS, i64),
            binary(emitter, BinaryenAndInt64(),
                binary(emitter, BinaryenAddInt64(), local_get(emitter, SIZE, i64),
                    sol_wasm_i64(emitter, 7)),
                sol_wasm_i64(emitter, -8)))),
        BinaryenLocalSet(module, MEMORY_END, binary(emitter, BinaryenShlInt64(),
            BinaryenUnary(module, BinaryenExtendUInt32(),
                BinaryenMemorySize(module, MEMORY_NAME, false)),
            sol_wasm_i64(emitter, 16))),
        BinaryenIf(module,
            binary(emitter, BinaryenGtUInt64(), local_get(emitter, END, i64),
                local_get(emitter, MEMORY_END, i64)),
            BinaryenIf(module,
                binary(emitter, BinaryenEqInt32(),
                    BinaryenMemoryGrow(module, grow_pages, MEMORY_NAME, false),
                    sol_wasm_i32(emitter, -1)),
                sol_wasm_fail(emitter, SOL_INTERPRETER_VALUE_LIMIT, nowhere, message),
                NULL),
            NULL),
        BinaryenGlobalSet(module, GLOBAL_HEAP, local_get(emitter, END, i64)),
        local_get(emitter, ADDRESS, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_ALLOC],
        type_of((BinaryenType[]){i64}, 1), i64,
        (BinaryenType[]){i64, i64, i64}, 3, BinaryenBlock(module, NULL, body, 7, i64));
    (void)BinaryenAddFunctionExport(module, runtime_names[SOL_WASM_RUNTIME_ALLOC],
        SOL_WASM_EXPORT_ALLOC);
}

static const char overflow_message[] = "checked Int64 arithmetic overflow";

/* Failure whose span arrives in the routine's two trailing i32 parameters. */
static SolWasmExpr fail_at_parameters(SolWasmEmitter *emitter, SolInterpreterCode code,
    BinaryenIndex start, const char *message) {
    return fail_call(emitter, code, local_get(emitter, start, BinaryenTypeInt32()),
        local_get(emitter, start + 1, BinaryenTypeInt32()), sol_wasm_i64(emitter,
            (int64_t)sol_wasm_static_text(emitter, message, strlen(message))));
}

/* (left, right, span start, span end) -> left op right, or an overflow failure. */
static void define_add_sub(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    bool add = routine == SOL_WASM_RUNTIME_ADD;
    /* add overflows iff both operands differ in sign from the result;
       sub iff the operands differ in sign and so do left and the result. */
    SolWasmExpr sign = binary(emitter, BinaryenAndInt64(),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, LEFT, i64),
            local_get(emitter, add ? RESULT : RIGHT, i64)),
        binary(emitter, BinaryenXorInt64(), local_get(emitter, add ? RIGHT : LEFT, i64),
            local_get(emitter, RESULT, i64)));
    SolWasmExpr body[3] = {
        BinaryenLocalSet(module, RESULT, binary(emitter,
            add ? BinaryenAddInt64() : BinaryenSubInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module,
            binary(emitter, BinaryenLtSInt64(), sign, sol_wasm_i64(emitter, 0)),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 3, i64));
}

static void define_mul(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END, RESULT };
    /* With left == -1 the division below could itself overflow, so that case
       is decided directly: only -1 * INT64_MIN overflows. */
    SolWasmExpr overflowed = BinaryenIf(module,
        binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
            sol_wasm_i64(emitter, -1)),
        binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
            sol_wasm_i64(emitter, INT64_MIN)),
        binary(emitter, BinaryenNeInt64(),
            binary(emitter, BinaryenDivSInt64(), local_get(emitter, RESULT, i64),
                local_get(emitter, LEFT, i64)),
            local_get(emitter, RIGHT, i64)));
    SolWasmExpr body[4] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, LEFT, i64)),
            BinaryenReturn(module, sol_wasm_i64(emitter, 0)), NULL),
        BinaryenLocalSet(module, RESULT, binary(emitter, BinaryenMulInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64))),
        BinaryenIf(module, overflowed,
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        local_get(emitter, RESULT, i64),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_MUL],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64,
        (BinaryenType[]){i64}, 1, BinaryenBlock(module, NULL, body, 4, i64));
}

static void define_div_rem(SolWasmEmitter *emitter, SolWasmRuntime routine) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { LEFT, RIGHT, SPAN, SPAN_END };
    SolWasmExpr body[3] = {
        BinaryenIf(module,
            BinaryenUnary(module, BinaryenEqZInt64(), local_get(emitter, RIGHT, i64)),
            fail_at_parameters(emitter, SOL_INTERPRETER_DIVISION_BY_ZERO, SPAN,
                "integer division by zero"), NULL),
        BinaryenIf(module,
            binary(emitter, BinaryenAndInt32(),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, LEFT, i64),
                    sol_wasm_i64(emitter, INT64_MIN)),
                binary(emitter, BinaryenEqInt64(), local_get(emitter, RIGHT, i64),
                    sol_wasm_i64(emitter, -1))),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                overflow_message), NULL),
        binary(emitter,
            routine == SOL_WASM_RUNTIME_DIV ? BinaryenDivSInt64() : BinaryenRemSInt64(),
            local_get(emitter, LEFT, i64), local_get(emitter, RIGHT, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[routine],
        type_of((BinaryenType[]){i64, i64, i32, i32}, 4), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 3, i64));
}

/* (operand, span start, span end) -> -operand, or an overflow failure. */
static void define_neg(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i32 = BinaryenTypeInt32();
    const BinaryenType i64 = BinaryenTypeInt64();
    enum { OPERAND, SPAN, SPAN_END };
    SolWasmExpr body[2] = {
        BinaryenIf(module,
            binary(emitter, BinaryenEqInt64(), local_get(emitter, OPERAND, i64),
                sol_wasm_i64(emitter, INT64_MIN)),
            fail_at_parameters(emitter, SOL_INTERPRETER_INTEGER_OVERFLOW, SPAN,
                "invalid unary operation"), NULL),
        binary(emitter, BinaryenSubInt64(), sol_wasm_i64(emitter, 0),
            local_get(emitter, OPERAND, i64)),
    };
    (void)BinaryenAddFunction(module, runtime_names[SOL_WASM_RUNTIME_NEG],
        type_of((BinaryenType[]){i64, i32, i32}, 3), i64, NULL, 0,
        BinaryenBlock(module, NULL, body, 2, i64));
}

static void define_runtime(SolWasmEmitter *emitter) {
    /* Entry wrappers always need these three; sol_alloc is also an export. */
    emitter->runtime_used[SOL_WASM_RUNTIME_FAIL] = true;
    emitter->runtime_used[SOL_WASM_RUNTIME_ENTER] = true;
    emitter->runtime_used[SOL_WASM_RUNTIME_ALLOC] = true;
    for (int routine = 0; routine < SOL_WASM_RUNTIME_COUNT; ++routine) {
        if (!emitter->runtime_used[routine]) continue;
        switch ((SolWasmRuntime)routine) {
            case SOL_WASM_RUNTIME_FAIL: define_fail(emitter); break;
            case SOL_WASM_RUNTIME_ENTER: define_enter(emitter); break;
            case SOL_WASM_RUNTIME_ALLOC: define_alloc(emitter); break;
            case SOL_WASM_RUNTIME_ADD:
            case SOL_WASM_RUNTIME_SUB:
                define_add_sub(emitter, (SolWasmRuntime)routine);
                break;
            case SOL_WASM_RUNTIME_MUL: define_mul(emitter); break;
            case SOL_WASM_RUNTIME_DIV:
            case SOL_WASM_RUNTIME_REM:
                define_div_rem(emitter, (SolWasmRuntime)routine);
                break;
            case SOL_WASM_RUNTIME_NEG: define_neg(emitter); break;
            case SOL_WASM_RUNTIME_COUNT: break;
        }
    }
}

/* Entry points */

static bool entry_supported(SolWasmEmitter *emitter, const SolIrCallable *callable) {
    const SolIr *ir = emitter->ir;
    if (callable->kind != SOL_IR_CALLABLE_FUNCTION || callable->body == SOL_IR_NONE
        || callable->generic_parameters.count != 0) {
        (void)sol_wasm_unsupported(emitter, callable->span, "this kind of entry point");
        return false;
    }
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        const SolIrLocal *local = &ir->locals[ir->roots[callable->parameters.offset + index]];
        if (ir->types[local->type].kind != SOL_IR_TYPE_INT64) {
            (void)sol_wasm_unsupported(emitter, callable->span,
                "an entry point with capability parameters");
            return false;
        }
    }
    return true;
}

/*
 * The exported entry: start from a clean heap, depth and failure state, then
 * call the entry instance exactly as any other caller would.
 */
static void define_entry(SolWasmEmitter *emitter, SolIrCallableId callable_id,
    size_t heap_base) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    const SolIrCallable *callable = &emitter->ir->callables[callable_id];
    size_t count = callable->parameters.count;
    BinaryenType *types = count == 0 ? NULL : malloc(count * sizeof(*types));
    SolWasmExpr *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
    if (count != 0 && (types == NULL || arguments == NULL)) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        free(types);
        free(arguments);
        return;
    }
    for (size_t index = 0; index < count; ++index) {
        types[index] = i64;
        arguments[index] = local_get(emitter, (BinaryenIndex)index, i64);
    }
    SolWasmExpr span[2] = {
        offset_i32(emitter, callable->span.start), offset_i32(emitter, callable->span.end),
    };
    SolWasmExpr body[8] = {
        BinaryenGlobalSet(module, GLOBAL_HEAP, sol_wasm_i64(emitter, (int64_t)heap_base)),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, sol_wasm_i64(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_CODE, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_START, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_END, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_MESSAGE, sol_wasm_i64(emitter, 0)),
        BinaryenCall(module, runtime_names[SOL_WASM_RUNTIME_ENTER], span, 2,
            BinaryenTypeNone()),
        BinaryenCall(module, sol_wasm_instance(emitter, callable_id), arguments,
            (BinaryenIndex)count, i64),
    };
    char name[48];
    (void)snprintf(name, sizeof(name), "entry.%.30s", callable->name);
    (void)BinaryenAddFunction(module, name, BinaryenTypeCreate(types, (BinaryenIndex)count),
        i64, NULL, 0, BinaryenBlock(module, NULL, body, 8, i64));
    (void)BinaryenAddFunctionExport(module, name, callable->name);
    free(types);
    free(arguments);
}

/* Module assembly */

static void define_globals(SolWasmEmitter *emitter, size_t heap_base) {
    BinaryenModuleRef module = emitter->module;
    static const char *const failure_i32[3] = {
        SOL_WASM_EXPORT_FAILURE_CODE, SOL_WASM_EXPORT_FAILURE_SPAN_START,
        SOL_WASM_EXPORT_FAILURE_SPAN_END,
    };
    for (size_t index = 0; index < 3; ++index) {
        (void)BinaryenAddGlobal(module, failure_i32[index], BinaryenTypeInt32(), true,
            sol_wasm_i32(emitter, 0));
        (void)BinaryenAddGlobalExport(module, failure_i32[index], failure_i32[index]);
    }
    (void)BinaryenAddGlobal(module, SOL_WASM_EXPORT_FAILURE_MESSAGE, BinaryenTypeInt64(),
        true, sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobalExport(module, SOL_WASM_EXPORT_FAILURE_MESSAGE,
        SOL_WASM_EXPORT_FAILURE_MESSAGE);
    size_t limit = emitter->request->call_depth_limit;
    (void)BinaryenAddGlobal(module, SOL_WASM_EXPORT_CALL_DEPTH_LIMIT, BinaryenTypeInt64(),
        true, sol_wasm_i64(emitter, limit > INT64_MAX ? INT64_MAX : (int64_t)limit));
    (void)BinaryenAddGlobalExport(module, SOL_WASM_EXPORT_CALL_DEPTH_LIMIT,
        SOL_WASM_EXPORT_CALL_DEPTH_LIMIT);
    (void)BinaryenAddGlobal(module, GLOBAL_DEPTH, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, GLOBAL_HEAP, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, (int64_t)heap_base));
}

static void define_memory(SolWasmEmitter *emitter, size_t heap_base) {
    uint32_t limit = emitter->request->memory_page_limit == 0
        ? DEFAULT_MEMORY_PAGE_LIMIT : emitter->request->memory_page_limit;
    size_t initial = (heap_base + WASM_PAGE_BYTES - 1) / WASM_PAGE_BYTES;
    if (initial == 0) initial = 1;
    if (initial > limit) {
        (void)sol_wasm_internal_error(emitter, "static data exceeds the memory limit");
        return;
    }
    const char *names[1] = {"static"};
    const char *datas[1] = {(const char *)emitter->data};
    bool passive[1] = {false};
    SolWasmExpr offsets[1] = {sol_wasm_i32(emitter, (int32_t)SOL_WASM_STATIC_BASE)};
    BinaryenIndex sizes[1] = {(BinaryenIndex)emitter->data_length};
    BinaryenIndex segments = emitter->data_length == 0 ? 0 : 1;
    BinaryenSetMemory(emitter->module, (BinaryenIndex)initial, limit,
        SOL_WASM_EXPORT_MEMORY, names, datas, passive, offsets, sizes, segments,
        false, false, MEMORY_NAME);
}

static void emitter_free(SolWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        free(emitter->instances[index].type_arguments);
    }
    free(emitter->instances);
    free(emitter->texts);
    free(emitter->data);
    if (emitter->module != NULL) BinaryenModuleDispose(emitter->module);
}

bool sol_wasm_emit(
    const SolWasmEmitRequest *request,
    SolWasmModule *output,
    SolDiagnostics *diagnostics
) {
    if (request == NULL || request->ir == NULL || output == NULL || diagnostics == NULL
        || (request->entry_count != 0 && request->entries == NULL)) return false;
    sol_wasm_module_init(output);
    SolWasmEmitter emitter = {
        .ir = request->ir,
        .request = request,
        .diagnostics = diagnostics,
        .module = BinaryenModuleCreate(),
    };
    BinaryenModuleSetFeatures(emitter.module,
        BinaryenFeatureMVP() | BinaryenFeatureMutableGlobals());

    for (size_t index = 0; index < request->entry_count; ++index) {
        if (request->entries[index] >= request->ir->callable_count) {
            (void)sol_wasm_internal_error(&emitter, "entry callable is out of range");
        } else if (entry_supported(&emitter,
                &request->ir->callables[request->entries[index]])) {
            (void)sol_wasm_instance(&emitter, request->entries[index]);
        }
    }
    while (emitter.next_instance < emitter.instance_count) {
        emit_instance(&emitter, emitter.next_instance++);
    }
    define_runtime(&emitter);

    /* All static data is known now; the heap starts right after it. */
    size_t heap_base = (SOL_WASM_STATIC_BASE + emitter.data_length + 7) & ~(size_t)7;
    define_globals(&emitter, heap_base);
    define_memory(&emitter, heap_base);
    for (size_t index = 0; !emitter.failed && index < request->entry_count; ++index) {
        define_entry(&emitter, request->entries[index], heap_base);
    }

    if (!emitter.failed && !BinaryenModuleValidate(emitter.module)) {
        (void)sol_wasm_internal_error(&emitter, "the generated module failed validation");
    }
    if (!emitter.failed) {
        BinaryenModuleAllocateAndWriteResult written
            = BinaryenModuleAllocateAndWrite(emitter.module, NULL);
        free(written.sourceMap);
        if (written.binary == NULL || written.binaryBytes == 0) {
            free(written.binary);
            (void)sol_wasm_internal_error(&emitter,
                "the generated module could not be serialized");
        } else {
            output->bytes = written.binary;
            output->length = written.binaryBytes;
            output->frame_bytes = 128 + 16 * emitter.frame_slots;
        }
    }
    bool succeeded = !emitter.failed;
    emitter_free(&emitter);
    return succeeded;
}
