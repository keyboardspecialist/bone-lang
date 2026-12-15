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
 * serializes its module.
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
    SOL_WASM_RUNTIME_TEXT_EQUAL,
    SOL_WASM_RUNTIME_WITH_SLOT,
    /* Building the text of an unhandled error; see sol_wasm_render. */
    SOL_WASM_RUNTIME_RENDER_BYTE,
    SOL_WASM_RUNTIME_RENDER_TEXT,
    SOL_WASM_RUNTIME_RENDER_QUOTED,
    SOL_WASM_RUNTIME_RENDER_DIGITS,
    SOL_WASM_RUNTIME_RENDER_INT,
    /* Text and collections; defined in wasm_emit_data.c. */
    SOL_WASM_RUNTIME_COPY_BYTES,
    SOL_WASM_RUNTIME_TEXT_CONCAT,
    SOL_WASM_RUNTIME_TEXT_COMPARE,
    SOL_WASM_RUNTIME_TEXT_LENGTH,
    SOL_WASM_RUNTIME_INT_TO_TEXT,
    SOL_WASM_RUNTIME_TEXT_TO_INT,
    SOL_WASM_RUNTIME_TEXT_APPEND,
    SOL_WASM_RUNTIME_INDEX_FAILURE,
    SOL_WASM_RUNTIME_LIST_SLOT,
    SOL_WASM_RUNTIME_LIST_OWN,
    SOL_WASM_RUNTIME_LIST_APPEND,
    SOL_WASM_RUNTIME_LIST_CONCAT,
    SOL_WASM_RUNTIME_MAP_OWN,
    SOL_WASM_RUNTIME_COUNT,
} SolWasmRuntime;

/*
 * A concrete type: an IR type with every type parameter replaced. Concrete
 * types are interned, so two are the same type exactly when their ids match.
 */
typedef size_t SolWasmTypeId;

typedef struct {
    SolIrTypeKind kind;
    /* The record, enum, distinct, refined or capability definition of a NOMINAL. */
    SolIrDefinitionId definition;
    SolWasmTypeId *arguments;
    size_t argument_count;
    /* Structural equality helper: wanted (first at equality_span), and defined. */
    bool equality_requested;
    bool equality_defined;
    SolSpan equality_span;
    /* Helper that renders a value of the type as text: wanted, and defined. */
    bool render_requested;
    bool render_defined;
    /* Some `fail` raises an error of this type. */
    bool is_error;
    /* The helpers of a map type (see SolWasmMapHelper): wanted, and defined. */
    bool map_requested;
    bool map_defined;
    /* The check of the refined values inside a value (see
       sol_wasm_refinements_check): wanted, and defined. */
    bool refinements_requested;
    bool refinements_defined;
    /* Whether a value of the type can hold a list or a map, and whether it
       can hold a text: 0 while unknown, 1 while being decided, 2 for no and
       3 for yes. Indexed by SolWasmHeld. */
    unsigned char holds[2];
} SolWasmType;

/* What the type parameters in scope stand for. */
typedef struct {
    /* Generic parameters [offset, offset + count) are bound to arguments. */
    SolIrGenericParameterId offset;
    const SolWasmTypeId *arguments;
    size_t count;
    /* What `Self` is, inside a trait implementation. */
    bool has_self;
    SolWasmTypeId self;
} SolWasmTypeEnv;

/* A trait method a generic instance calls: resolved when the instance is requested. */
typedef struct {
    SolIrGenericParameterId binding;
    SolIrCallableId requirement;
    SolIrCallableId method;
} SolWasmEvidence;

/* The Wasm functions a callable can need. */
typedef enum {
    /* Its body: (receiver?, parameters...) -> result. */
    SOL_WASM_UNIT_BODY,
    /*
     * Dispatch of a capability operation: (receiver, parameters..., call span)
     * -> result. Runs the operation's body or calls the host import.
     */
    SOL_WASM_UNIT_OPERATION,
    /* A function used as a value: (unused, parameters..., call span) -> result. */
    SOL_WASM_UNIT_VALUE,
    /*
     * The predicate of a refined definition that is not generic, whose id
     * stands in the instance's `callable`: (representation) -> 1 when it
     * holds, 0 when it does not.
     */
    SOL_WASM_UNIT_REFINEMENT,
} SolWasmUnitKind;

/* The unit of emission: one callable with a concrete type-argument list. */
typedef struct {
    SolWasmUnitKind kind;
    SolIrCallableId callable;
    /* Concrete type arguments and method evidence of a generic callable; owned. */
    SolWasmTypeId *type_arguments;
    size_t type_argument_count;
    SolWasmEvidence *evidence;
    size_t evidence_count;
    /* Wasm function name, unique per instance. */
    char name[48];
} SolWasmInstance;

typedef struct {
    size_t address;
    size_t length;
} SolWasmStaticText;

/* A capability operation the module imports from the host, or the entry
   point's arguments (SOL_WASM_IMPORT_ARGUMENT, operation SOL_IR_NONE). */
typedef struct {
    SolIrCallableId operation;
    /* "<Capability>.<operation>", owned. */
    char *name;
} SolWasmImport;

/* The static Text that names an entry argument holding refined values, which
   begins the message of the failure that reports one that does not hold. */
typedef struct {
    SolIrCallableId entry;
    size_t parameter;
    size_t prefix;
} SolWasmArgumentPrefix;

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
    /* Address of the shared payload-free object `[tag]` per tag, or 0. */
    size_t *tag_objects;
    size_t tag_object_count;

    SolWasmType *types;
    size_t type_count;
    size_t type_capacity;

    /* Function table: names of the functions callable through a value. */
    char (*table)[48];
    /* Address of the static function value `[index][0]` per entry, or 0. */
    size_t *table_values;
    size_t table_count;
    size_t table_capacity;

    SolWasmArgumentPrefix *argument_prefixes;
    size_t argument_prefix_count;

    /* Host operations imported so far. */
    SolWasmImport *imports;
    size_t import_count;
    size_t import_capacity;

    bool runtime_used[SOL_WASM_RUNTIME_COUNT];
    bool runtime_defined[SOL_WASM_RUNTIME_COUNT];
    /* Largest frame, in i64 slots, of any function emitted so far. */
    size_t frame_slots;
    /* Some emitted code raises, checks for or handles a failure. */
    bool failure_used;
    /* Some emitted code builds a failure message at run time in `sol.render`. */
    bool render_used;
    /* Some emitted code hands out owner tokens. */
    bool owner_used;
    /* Some emitted code appends to a text in place. */
    bool spare_used;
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
    SolWasmTypeEnv env;
    /* All Wasm parameters, then the index of the first Sol parameter among them. */
    BinaryenIndex parameter_count;
    BinaryenIndex first_parameter;
    /* The two i32 call-span parameters of a dispatch unit, or SOL_WASM_NO_LOCAL. */
    BinaryenIndex span_parameter;
    /* Every Wasm local is an i64; indices continue after the parameters. */
    BinaryenIndex local_count;
    /* Wasm local of each Sol local, or SOL_WASM_NO_LOCAL; indexed by SolIrLocalId. */
    BinaryenIndex *local_slots;
    /* Wasm local holding the owner token of each Sol local that can write a
       list or map in place, or SOL_WASM_NO_LOCAL; indexed by SolIrLocalId. */
    BinaryenIndex *token_slots;
    /* Wasm local holding, for each Sol local that can append to a text in
       place, the address its text may grow to (0 or 1: it may not), or
       SOL_WASM_NO_LOCAL; indexed by SolIrLocalId. */
    BinaryenIndex *spare_slots;
    /* Wasm local of each `old(...)` snapshot; indexed by SolIrSnapshotId. */
    BinaryenIndex *snapshot_slots;
    /* Local holding what `result` names inside the ensures clause being lowered. */
    BinaryenIndex contract_result;
    /* Local holding `self` inside the refinement predicate being lowered. */
    BinaryenIndex refinement_self;
    /* The refined types whose predicates are being lowered inside one another. */
    SolIrDefinitionId refinements[16];
    size_t refinement_depth;
    /* Base of this activation's inout cells, and how many call sites use one. */
    BinaryenIndex cells;
    size_t cell_count;
    SolWasmLoop *loop;
    size_t label_count;
    /* Set by a `try` for the call it covers, and taken by the next call
       lowered: the call is marked, and a failure of it branches to this label
       when the `try` has `recover` arms (NULL: it propagates). */
    bool try_call;
    const char *try_label;
    /* For the call being lowered: whether it can fail, and where its failure
       goes (NULL: out of this function). */
    bool call_may_fail;
    const char *call_failure_label;
    /* Set for the operand about to be lowered when it is a place whose value
       is only looked at, not kept: reading it does not make the variable
       give up the lists and maps it owns. Taken by that operand. */
    bool lend;
    /* For the call whose arguments are about to be lowered: whether it only
       looks at the lists and maps, and at the texts, it takes by value; see
       call_lends. Indexed by SolWasmHeld. */
    bool call_lends[2];
    /* The body branches to SOL_WASM_FAILED_LABEL somewhere. */
    bool fails;
    /* A `fails` guard branches to SOL_WASM_GUARDED_LABEL. */
    bool guarded;
    /* Inputs to the frame-size bound. */
    size_t expression_depth;
    size_t max_expression_depth;
    size_t max_call_operands;
} SolWasmFunction;

/*
 * A list is `[owner][length][capacity][elements...]` and a map is
 * `[owner][count][capacity][key, value, ...]`, a key before its value in
 * insertion order. `owner` is the token of the one variable that may write
 * the object in place, or 0; see "In-place update" in docs/wasm-backend.md.
 */
enum {
    SOL_WASM_COLLECTION_OWNER,
    SOL_WASM_COLLECTION_COUNT,
    SOL_WASM_COLLECTION_CAPACITY,
    SOL_WASM_COLLECTION_HEADER,
};
/* Source of owner tokens: the last one handed out. */
#define SOL_WASM_GLOBAL_OWNER "sol.owner"
/* Second result of sol:text_append: the address the text may grow to. */
#define SOL_WASM_GLOBAL_SPARE "sol.text.spare"

#define SOL_WASM_NO_LOCAL UINT32_MAX
#define SOL_WASM_STATIC_BASE 8u
#define SOL_WASM_RETURN_LABEL "return"
/* Target of every branch that ends the function with a pending failure the
   body raised or let through. */
#define SOL_WASM_FAILED_LABEL "failed"
/* Target of a `fails` guard that held on entry: it ends the function with
   the pending failure too, past the check of what the body may fail with. */
#define SOL_WASM_GUARDED_LABEL "guarded"
/*
 * The pending failure: `sol.pending` is 0, or one more than the concrete type
 * id of the error a `fail` raised; the error value and the `fail` site are in
 * the other three. A failed call returns a dummy value with these set, and
 * every call that can fail is followed by a test of `sol.pending`.
 */
#define SOL_WASM_GLOBAL_PENDING "sol.pending"
#define SOL_WASM_GLOBAL_PENDING_VALUE "sol.pending.value"
#define SOL_WASM_GLOBAL_PENDING_START "sol.pending.start"
#define SOL_WASM_GLOBAL_PENDING_END "sol.pending.end"
/* The Text being built by the render routines. */
#define SOL_WASM_GLOBAL_RENDER "sol.render"
/* Reports the pending failure as unhandled; called by entries. */
#define SOL_WASM_UNHANDLED "sol:unhandled"
/* Number of Sol calls currently active; see sol.enter. */
#define SOL_WASM_GLOBAL_DEPTH "sol.depth"
/* The measure of the recursive function whose body is running and its cycle
   (SolIrCallable.cycle); the cycle is 0 when no measured body is running. */
#define SOL_WASM_GLOBAL_MEASURE_CYCLE "sol.measure.cycle"
#define SOL_WASM_GLOBAL_MEASURE "sol.measure"
/* Next free heap address; see sol.alloc. */
#define SOL_WASM_GLOBAL_HEAP "sol.heap"
#define SOL_WASM_MEMORY "memory"
#define SOL_WASM_TABLE "table"

/* wasm_emit.c */
SolWasmExpr sol_wasm_unsupported(SolWasmEmitter *emitter, SolSpan span, const char *what);
SolWasmExpr sol_wasm_internal_error(SolWasmEmitter *emitter, const char *message);
/* Returns the name of the callable's function of that kind, queueing it on first request. */
const char *sol_wasm_unit(SolWasmEmitter *emitter, SolWasmUnitKind kind,
    SolIrCallableId callable);
/* The body of a generic callable for one set of type arguments and evidence. */
const char *sol_wasm_generic_unit(SolWasmEmitter *emitter, SolIrCallableId callable,
    const SolWasmTypeId *type_arguments, size_t type_argument_count,
    const SolWasmEvidence *evidence, size_t evidence_count);
/* Function-table index of a function, entering it on first request. */
size_t sol_wasm_table_index(SolWasmEmitter *emitter, const char *function);
/* Address of the static function value `[index][0]` for a table entry. */
size_t sol_wasm_static_function(SolWasmEmitter *emitter, size_t table_index);
/* Name of the import for a bodyless capability operation. */
const char *sol_wasm_import(SolWasmEmitter *emitter, SolIrCallableId operation, SolSpan span);
/* Address of an immutable Text object holding these bytes. */
size_t sol_wasm_static_text(SolWasmEmitter *emitter, const char *bytes, size_t length);
bool sol_wasm_list_push(SolWasmEmitter *emitter, SolWasmExprList *list, SolWasmExpr item);
void sol_wasm_list_free(SolWasmExprList *list);

/* Address of the shared immutable object `[tag]`: a payload-free enum value. */
size_t sol_wasm_static_tag(SolWasmEmitter *emitter, size_t tag);

SolWasmExpr sol_wasm_i32(SolWasmEmitter *emitter, int32_t value);
/* A source offset as the i32 the failure protocol carries. */
SolWasmExpr sol_wasm_offset(SolWasmEmitter *emitter, size_t offset);
SolWasmExpr sol_wasm_i64(SolWasmEmitter *emitter, int64_t value);
/* The 8-byte slot `slot` of the heap object `object` points to. */
SolWasmExpr sol_wasm_load(SolWasmEmitter *emitter, SolWasmExpr object, size_t slot);
SolWasmExpr sol_wasm_store(SolWasmEmitter *emitter, SolWasmExpr object, size_t slot,
    SolWasmExpr value);

/* wasm_emit_runtime.c */
/* Marks a runtime routine as used and returns its function name. */
const char *sol_wasm_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine);
/* Defines every runtime routine used so far. */
void sol_wasm_define_runtime(SolWasmEmitter *emitter);
/* Records the failure and traps; the expression has type `unreachable`. */
SolWasmExpr sol_wasm_fail(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, const char *message);
SolWasmExpr sol_wasm_fail_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolSpan span, SolWasmExpr message);
/* As sol_wasm_fail, with the span computed at run time (two i32 offsets). */
SolWasmExpr sol_wasm_fail_at(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, const char *message);
/* With both the span and the message (a Text) computed at run time. */
SolWasmExpr sol_wasm_fail_at_text(SolWasmEmitter *emitter, SolInterpreterCode code,
    SolWasmExpr start, SolWasmExpr end, SolWasmExpr message);

/* wasm_emit_data.c */
/* The name of a text or collection routine. */
const char *sol_wasm_data_runtime_name(SolWasmRuntime routine);
/* Defines one text or collection routine; it may mark others as used. */
void sol_wasm_define_data_runtime(SolWasmEmitter *emitter, SolWasmRuntime routine);
/* `left op right` for two texts: `+`, or one of the ordering operators. */
SolWasmExpr sol_wasm_text_binary(SolWasmEmitter *emitter, SolTokenKind operator_kind,
    SolWasmExpr left, SolWasmExpr right);
/*
 * The helpers of one concrete map type. Keys are compared with `==`, which is
 * compiled from the key type, so each map type gets its own:
 *   FIND   (map, key) -> the entry's position, or -1
 *   SLOT   (map, key, span start, span end) -> the address of the key's
 *          value; a key the map has no entry for is a failure
 *   INSERT (map, token, key) -> the map with an entry for the key, which is
 *          the map itself unless it had to grow; the map is the token's
 *   REMOVE (map, key) -> the map without the key's entry
 */
typedef enum {
    SOL_WASM_MAP_FIND,
    SOL_WASM_MAP_SLOT,
    SOL_WASM_MAP_INSERT,
    SOL_WASM_MAP_REMOVE,
} SolWasmMapHelper;
/* A call of a helper of the map type; its operands and result are i64. */
SolWasmExpr sol_wasm_map_call(SolWasmEmitter *emitter, SolWasmTypeId map,
    SolWasmMapHelper helper, SolWasmExpr *operands, size_t count);
/* Defines the helpers of the map types requested so far; false when none. */
bool sol_wasm_define_map_helpers(SolWasmEmitter *emitter);
/* A call of a text or collection routine whose operands and result are i64. */
SolWasmExpr sol_wasm_data_call(SolWasmEmitter *emitter, SolWasmRuntime routine,
    SolWasmExpr *operands, size_t count);
/* A new owner token: one no object has yet. */
SolWasmExpr sol_wasm_fresh_token(SolWasmEmitter *emitter);
/* The body of an intrinsic function, applied to the function's parameters. */
SolWasmExpr sol_wasm_lower_intrinsic(SolWasmFunction *function);

/* wasm_emit_types.c */
/* The concrete type an IR type denotes under env (NULL: no parameters in scope). */
SolWasmTypeId sol_wasm_type(SolWasmEmitter *emitter, const SolWasmTypeEnv *env,
    SolIrTypeId type, SolSpan span);
/* The environment binding a nominal type's own parameters to its arguments. */
SolWasmTypeEnv sol_wasm_nominal_env(const SolWasmEmitter *emitter, SolWasmTypeId type);
/* Whether the type is the standard prelude's List, or its Map. */
bool sol_wasm_type_is_list(const SolWasmEmitter *emitter, SolWasmTypeId type);
bool sol_wasm_type_is_map(const SolWasmEmitter *emitter, SolWasmTypeId type);
/* The heap objects that are ever written in place: lists and maps, by the
   variable that owns them, and a text a variable is appending to. */
typedef enum {
    SOL_WASM_HELD_COLLECTION,
    SOL_WASM_HELD_TEXT,
} SolWasmHeld;
/* Whether a value of the type is, or holds somewhere inside it, one of those. */
bool sol_wasm_type_holds(SolWasmEmitter *emitter, SolWasmTypeId type, SolWasmHeld held);
/* `left == right` for two values of the type, as a Wasm condition (i32). */
SolWasmExpr sol_wasm_equal(SolWasmEmitter *emitter, SolWasmTypeId type,
    SolWasmExpr left, SolWasmExpr right, SolSpan span);
/* Defines the equality helpers requested so far; false when there were none. */
bool sol_wasm_define_equalities(SolWasmEmitter *emitter);
/* The run-time tag of an error type in `sol.pending`: nonzero, one per type. */
int64_t sol_wasm_error_tag(SolWasmEmitter *emitter, SolWasmTypeId type);
/*
 * The check of the refined values inside a value of the type, for an entry
 * argument: (value) -> 0 when every one satisfies its type's predicate, else
 * the address of the Text that says which type's does not (see
 * SOL_ARGUMENT_VIOLATION_FORMAT). It checks them depth first in the order the
 * value holds them, each one's representation before the value itself, and
 * stops at the first that does not hold. Writes its function's name; false
 * when the type holds no refined value to check.
 */
bool sol_wasm_refinements_check(SolWasmEmitter *emitter, SolWasmTypeId type, char *name,
    size_t capacity);
/* Defines the checks requested so far; false when there were none. */
bool sol_wasm_define_refinements_checks(SolWasmEmitter *emitter);
/* Defines the render helpers requested so far; false when there were none. */
bool sol_wasm_define_renderers(SolWasmEmitter *emitter);
/* Defines SOL_WASM_UNHANDLED once every error type is known. */
void sol_wasm_define_unhandled(SolWasmEmitter *emitter);
void sol_wasm_types_free(SolWasmEmitter *emitter);

/* wasm_emit_body.c */
/* Each builds the complete body of one unit's function. */
SolWasmExpr sol_wasm_lower_function(SolWasmFunction *function);
SolWasmExpr sol_wasm_lower_operation(SolWasmFunction *function);
SolWasmExpr sol_wasm_lower_function_value(SolWasmFunction *function);
SolWasmExpr sol_wasm_lower_refinement(SolWasmFunction *function,
    SolIrDefinitionId definition);

#endif
