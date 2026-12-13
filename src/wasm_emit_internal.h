#ifndef SOL_WASM_EMIT_INTERNAL_H
#define SOL_WASM_EMIT_INTERNAL_H

#include "sol/interpreter.h"
#include "sol/wasm_emit.h"

#include <binaryen-c.h>

/*
 * Shared between the module-level emitter (wasm_emit.c) and the per-construct
 * lowering (wasm_emit_body.c).
 *
 * Error handling: lowering never returns NULL. A construct that cannot be
 * compiled records a diagnostic, marks the emitter failed, and yields an
 * `unreachable` placeholder so the surrounding lowering can carry on and
 * report every unsupported construct in one run. A failed emitter never
 * serialises its module.
 */

typedef BinaryenExpressionRef SolWasmExpr;

/* Runtime routines the emitter defines in the module on first use. */
typedef enum {
    SOL_WASM_RUNTIME_FAIL,
    SOL_WASM_RUNTIME_ENTER,
    SOL_WASM_RUNTIME_ALLOC,
    SOL_WASM_RUNTIME_ADD,
    SOL_WASM_RUNTIME_SUB,
    SOL_WASM_RUNTIME_MUL,
    SOL_WASM_RUNTIME_DIV,
    SOL_WASM_RUNTIME_REM,
    SOL_WASM_RUNTIME_NEG,
    SOL_WASM_RUNTIME_COUNT,
} SolWasmRuntime;

/* The unit of emission: one callable with a concrete type-argument list. */
typedef struct {
    SolIrCallableId callable;
    /* Concrete type arguments; empty until generic callables are supported. */
    SolIrTypeId *type_arguments;
    size_t type_argument_count;
    /* Wasm function name, unique per instance. */
    char name[48];
} SolWasmInstance;

typedef struct {
    size_t address;
    size_t length;
} SolWasmStaticText;

typedef struct {
    const SolIr *ir;
    const SolWasmEmitRequest *request;
    SolDiagnostics *diagnostics;
    BinaryenModuleRef module;
    bool failed;

    /* Worklist: instances[next_instance..] still need their function. */
    SolWasmInstance *instances;
    size_t instance_count;
    size_t instance_capacity;
    size_t next_instance;

    /* Static data, placed at SOL_WASM_STATIC_BASE in linear memory. */
    uint8_t *data;
    size_t data_length;
    size_t data_capacity;
    SolWasmStaticText *texts;
    size_t text_count;
    size_t text_capacity;

    bool runtime_used[SOL_WASM_RUNTIME_COUNT];
    /* Largest frame, in i64 slots, of any function emitted so far. */
    size_t frame_slots;
} SolWasmEmitter;

/* A growable list of expressions, used to build blocks. */
typedef struct {
    SolWasmExpr *items;
    size_t count;
    size_t capacity;
} SolWasmExprList;

typedef struct SolWasmLoop {
    struct SolWasmLoop *outer;
    char break_label[24];
    char continue_label[24];
} SolWasmLoop;

/* State for lowering one instance into one Wasm function. */
typedef struct {
    SolWasmEmitter *emitter;
    const SolWasmInstance *instance;
    const SolIrCallable *callable;
    BinaryenIndex parameter_count;
    /* Every Wasm local is an i64; indices continue after the parameters. */
    BinaryenIndex local_count;
    /* Wasm local of each Sol local, or SOL_WASM_NO_LOCAL; indexed by SolIrLocalId. */
    BinaryenIndex *local_slots;
    /* Wasm local of each `old(...)` snapshot; indexed by SolIrSnapshotId. */
    BinaryenIndex *snapshot_slots;
    /* Local holding what `result` names inside the ensures clause being lowered. */
    BinaryenIndex contract_result;
    SolWasmLoop *loop;
    size_t label_count;
    /* Inputs to the frame-size bound. */
    size_t expression_depth;
    size_t max_expression_depth;
    size_t max_call_operands;
} SolWasmFunction;

#define SOL_WASM_NO_LOCAL UINT32_MAX
#define SOL_WASM_STATIC_BASE 8u
#define SOL_WASM_RETURN_LABEL "return"
/* Number of Sol calls currently active; see sol.enter. */
#define SOL_WASM_GLOBAL_DEPTH "sol.depth"

/* wasm_emit.c */
SolWasmExpr sol_wasm_unsupported(SolWasmEmitter *emitter, SolSpan span, const char *what);
SolWasmExpr sol_wasm_internal_error(SolWasmEmitter *emitter, const char *message);
/* Marks a runtime routine as used and returns its function name. */
const char *sol_wasm_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine);
/* Returns the function name of the instance, queueing it on first request. */
const char *sol_wasm_instance(SolWasmEmitter *emitter, SolIrCallableId callable);
/* Address of an immutable Text object holding these bytes. */
size_t sol_wasm_static_text(SolWasmEmitter *emitter, const char *bytes, size_t length);
bool sol_wasm_list_push(SolWasmEmitter *emitter, SolWasmExprList *list, SolWasmExpr item);
void sol_wasm_list_free(SolWasmExprList *list);

SolWasmExpr sol_wasm_i32(SolWasmEmitter *emitter, int32_t value);
SolWasmExpr sol_wasm_i64(SolWasmEmitter *emitter, int64_t value);
/* Records the failure and traps; the expression has type `unreachable`. */
SolWasmExpr sol_wasm_fail(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, const char *message);
SolWasmExpr sol_wasm_fail_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, SolWasmExpr message);

/* wasm_emit_body.c */
/* Builds the complete body of the instance's function, contracts included. */
SolWasmExpr sol_wasm_lower_function(SolWasmFunction *function);

#endif
