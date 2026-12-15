#ifndef BONE_WASM_EMIT_INTERNAL_H
#define BONE_WASM_EMIT_INTERNAL_H

#include "bone/interpreter.h"
#include "bone/wasm_emit.h"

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

typedef BinaryenExpressionRef BoneWasmExpr;

/* Runtime routines the emitter defines in the module on first use. */
typedef enum {
    BONE_WASM_RUNTIME_FAIL,
    BONE_WASM_RUNTIME_ENTER,
    BONE_WASM_RUNTIME_ALLOC,
    /* Memory; defined in wasm_emit_memory.c. */
    BONE_WASM_RUNTIME_BUMP,
    BONE_WASM_RUNTIME_CLASS_SIZE,
    BONE_WASM_RUNTIME_HOST_ALLOC,
    BONE_WASM_RUNTIME_RESET,
    BONE_WASM_RUNTIME_RENDER_START,
    BONE_WASM_RUNTIME_ADD,
    BONE_WASM_RUNTIME_SUB,
    BONE_WASM_RUNTIME_MUL,
    BONE_WASM_RUNTIME_DIV,
    BONE_WASM_RUNTIME_REM,
    BONE_WASM_RUNTIME_NEG,
    BONE_WASM_RUNTIME_TEXT_EQUAL,
    BONE_WASM_RUNTIME_WITH_SLOT,
    /* Building the text of an unhandled error; see bone_wasm_render. */
    BONE_WASM_RUNTIME_RENDER_BYTE,
    BONE_WASM_RUNTIME_RENDER_TEXT,
    BONE_WASM_RUNTIME_RENDER_QUOTED,
    BONE_WASM_RUNTIME_RENDER_DIGITS,
    BONE_WASM_RUNTIME_RENDER_INT,
    /* Text and collections; defined in wasm_emit_data.c. */
    BONE_WASM_RUNTIME_COPY_BYTES,
    BONE_WASM_RUNTIME_TEXT_CONCAT,
    BONE_WASM_RUNTIME_TEXT_COMPARE,
    BONE_WASM_RUNTIME_TEXT_LENGTH,
    BONE_WASM_RUNTIME_INT_TO_TEXT,
    BONE_WASM_RUNTIME_TEXT_TO_INT,
    BONE_WASM_RUNTIME_TEXT_APPEND,
    BONE_WASM_RUNTIME_TEXT_RESERVE,
    BONE_WASM_RUNTIME_IS_BOUNDARY,
    BONE_WASM_RUNTIME_MATCHES_AT,
    BONE_WASM_RUNTIME_SLICE,
    BONE_WASM_RUNTIME_FIND,
    BONE_WASM_RUNTIME_UTF8_VALID,
    BONE_WASM_RUNTIME_INDEX_FAILURE,
    BONE_WASM_RUNTIME_LIST_SLOT,
    BONE_WASM_RUNTIME_BYTES_INDEX_FAILURE,
    BONE_WASM_RUNTIME_BYTES_AT,
    BONE_WASM_RUNTIME_BYTE_CHECK,
    BONE_WASM_RUNTIME_LIST_OWN,
    BONE_WASM_RUNTIME_LIST_APPEND,
    BONE_WASM_RUNTIME_LIST_CONCAT,
    BONE_WASM_RUNTIME_MAP_OWN,
    BONE_WASM_RUNTIME_COUNT,
} BoneWasmRuntime;

/*
 * A concrete type: an IR type with every type parameter replaced. Concrete
 * types are interned, so two are the same type exactly when their ids match.
 */
typedef size_t BoneWasmTypeId;

typedef struct {
    BoneIrTypeKind kind;
    /* The record, enum, distinct, refined or capability definition of a NOMINAL. */
    BoneIrDefinitionId definition;
    BoneWasmTypeId *arguments;
    size_t argument_count;
    /* Structural equality helper: wanted (first at equality_span), and defined. */
    bool equality_requested;
    bool equality_defined;
    BoneSpan equality_span;
    /* Helper that renders a value of the type as text: wanted, and defined. */
    bool render_requested;
    bool render_defined;
    /* Some `fail` raises an error of this type. */
    bool is_error;
    /* The shape of the objects of the type (see bone_wasm_shape), once known. */
    bool shape_known;
    size_t shape;
    /* The helpers of a map type (see BoneWasmMapHelper): wanted, and defined. */
    bool map_requested;
    bool map_defined;
    /* The check of the refined values inside a value (see
       bone_wasm_refinements_check): wanted, and defined. */
    bool refinements_requested;
    bool refinements_defined;
    /* Whether a value of the type can hold a list or a map, and whether it
       can hold a text: 0 while unknown, 1 while being decided, 2 for no and
       3 for yes. Indexed by BoneWasmHeld. */
    unsigned char holds[2];
} BoneWasmType;

/* What the type parameters in scope stand for. */
typedef struct {
    /* Generic parameters [offset, offset + count) are bound to arguments. */
    BoneIrGenericParameterId offset;
    const BoneWasmTypeId *arguments;
    size_t count;
    /* What `Self` is, inside a trait implementation. */
    bool has_self;
    BoneWasmTypeId self;
} BoneWasmTypeEnv;

/* A trait method a generic instance calls: resolved when the instance is requested. */
typedef struct {
    BoneIrGenericParameterId binding;
    BoneIrCallableId requirement;
    BoneIrCallableId method;
} BoneWasmEvidence;

/* The Wasm functions a callable can need. */
typedef enum {
    /* Its body: (receiver?, parameters...) -> result. */
    BONE_WASM_UNIT_BODY,
    /*
     * Dispatch of a capability operation: (receiver, parameters..., call span)
     * -> result. Runs the operation's body or calls the host import.
     */
    BONE_WASM_UNIT_OPERATION,
    /* A function used as a value: (unused, parameters..., call span) -> result. */
    BONE_WASM_UNIT_VALUE,
    /*
     * The predicate of a refined definition that is not generic, whose id
     * stands in the instance's `callable`: (representation) -> 1 when it
     * holds, 0 when it does not.
     */
    BONE_WASM_UNIT_REFINEMENT,
} BoneWasmUnitKind;

/* The unit of emission: one callable with a concrete type-argument list. */
typedef struct {
    BoneWasmUnitKind kind;
    BoneIrCallableId callable;
    /* Concrete type arguments and method evidence of a generic callable; owned. */
    BoneWasmTypeId *type_arguments;
    size_t type_argument_count;
    BoneWasmEvidence *evidence;
    size_t evidence_count;
    /* Wasm function name, unique per instance. */
    char name[48];
} BoneWasmInstance;

typedef struct {
    size_t address;
    size_t length;
} BoneWasmStaticText;

/* A capability operation the module imports from the host, or the entry
   point's arguments (BONE_WASM_IMPORT_ARGUMENT, operation BONE_IR_NONE). */
typedef struct {
    BoneIrCallableId operation;
    /* "<Capability>.<operation>", owned. */
    char *name;
} BoneWasmImport;

/* The static Text that names an entry argument holding refined values, which
   begins the message of the failure that reports one that does not hold. */
typedef struct {
    BoneIrCallableId entry;
    size_t parameter;
    size_t prefix;
} BoneWasmArgumentPrefix;

typedef struct {
    const BoneIr *ir;
    const BoneWasmEmitRequest *request;
    BoneDiagnostics *diagnostics;
    BinaryenModuleRef module;
    bool failed;

    /* Worklist: instances[next_instance..] still need their function. */
    BoneWasmInstance *instances;
    size_t instance_count;
    size_t instance_capacity;
    size_t next_instance;

    /* Static data, placed at BONE_WASM_STATIC_BASE in linear memory. */
    uint8_t *data;
    size_t data_length;
    size_t data_capacity;
    BoneWasmStaticText *texts;
    size_t text_count;
    size_t text_capacity;
    /* Open-addressed tables of indices into instances and texts, for finding
       one that exists; see bone_wasm_index_table_find. */
    size_t *instance_slots;
    size_t instance_slot_count;
    size_t *text_slots;
    size_t text_slot_count;
    /* Addresses of the shape table entries in static data; see bone_wasm_shape. */
    size_t *shapes;
    size_t shape_count;
    size_t shape_capacity;
    /* Address of the shared payload-free object `[tag]` per tag, or 0. */
    size_t *tag_objects;
    size_t tag_object_count;

    BoneWasmType *types;
    size_t type_count;
    size_t type_capacity;
    size_t *type_slots;
    size_t type_slot_count;

    /* Function table: names of the functions callable through a value. */
    char (*table)[48];
    /* Address of the static function value `[index][0]` per entry, or 0. */
    size_t *table_values;
    size_t table_count;
    size_t table_capacity;

    BoneWasmArgumentPrefix *argument_prefixes;
    size_t argument_prefix_count;

    /* Host operations imported so far. */
    BoneWasmImport *imports;
    size_t import_count;
    size_t import_capacity;

    bool runtime_used[BONE_WASM_RUNTIME_COUNT];
    bool runtime_defined[BONE_WASM_RUNTIME_COUNT];
    /* Largest frame, in i64 slots, of any function emitted so far. */
    size_t frame_slots;
    /* Some emitted code raises, checks for or handles a failure. */
    bool failure_used;
    /* Some emitted code builds a failure message at run time in `bone.render`. */
    bool render_used;
    /* Some emitted code hands out owner tokens. */
    bool owner_used;
    /* Some emitted code appends to a text in place. */
    bool spare_used;
    /* Some prelude function reports a violated `requires` at its call, whose
       span the call leaves in `bone.call.span`. */
    bool call_span_used;
    /* The local, token, spare and snapshot slots of the function being
       emitted, all BONE_WASM_NO_LOCAL between functions; see BoneWasmFunction. */
    BinaryenIndex *slots;
} BoneWasmEmitter;

/* A growable list of expressions, used to build blocks. */
typedef struct {
    BoneWasmExpr *items;
    size_t count;
    size_t capacity;
} BoneWasmExprList;

typedef struct BoneWasmLoop {
    struct BoneWasmLoop *outer;
    char break_label[24];
    char continue_label[24];
} BoneWasmLoop;

/* State for lowering one instance into one Wasm function. */
typedef struct {
    BoneWasmEmitter *emitter;
    const BoneWasmInstance *instance;
    const BoneIrCallable *callable;
    BoneWasmTypeEnv env;
    /* All Wasm parameters, then the index of the first Bone parameter among them. */
    BinaryenIndex parameter_count;
    BinaryenIndex first_parameter;
    /* The two i32 call-span parameters of a dispatch unit, or BONE_WASM_NO_LOCAL. */
    BinaryenIndex span_parameter;
    /* Every Wasm local is an i64; indices continue after the parameters. */
    BinaryenIndex local_count;
    /* Wasm local of each Bone local, or BONE_WASM_NO_LOCAL; indexed by BoneIrLocalId. */
    BinaryenIndex *local_slots;
    /* Wasm local holding the owner token of each Bone local that can write a
       list or map in place, or BONE_WASM_NO_LOCAL; indexed by BoneIrLocalId. */
    BinaryenIndex *token_slots;
    /* Wasm local holding, for each Bone local that can append to a text in
       place, the address its text may grow to (0 or 1: it may not), or
       BONE_WASM_NO_LOCAL; indexed by BoneIrLocalId. */
    BinaryenIndex *spare_slots;
    /* Wasm local of each `old(...)` snapshot; indexed by BoneIrSnapshotId. */
    BinaryenIndex *snapshot_slots;
    /* The slot arrays above belong to the emitter and serve every function:
       these are the entries this function set, which are cleared when it is
       done. See bone_wasm_slot_set. */
    BinaryenIndex **set_slots;
    size_t set_slot_count;
    size_t set_slot_capacity;
    /* Local holding what `result` names inside the ensures clause being lowered. */
    BinaryenIndex contract_result;
    /* Local holding `self` inside the refinement predicate being lowered. */
    BinaryenIndex refinement_self;
    /* The refined types whose predicates are being lowered inside one another. */
    BoneIrDefinitionId refinements[16];
    size_t refinement_depth;
    /* Base of this activation's inout cells, and how many call sites use one. */
    BinaryenIndex cells;
    size_t cell_count;
    BoneWasmLoop *loop;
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
       call_lends. Indexed by BoneWasmHeld. */
    bool call_lends[2];
    /* The body branches to BONE_WASM_FAILED_LABEL somewhere. */
    bool fails;
    /* A `fails` guard branches to BONE_WASM_GUARDED_LABEL. */
    bool guarded;
    /* Inputs to the frame-size bound. */
    size_t expression_depth;
    size_t max_expression_depth;
    size_t max_call_operands;
} BoneWasmFunction;

/* FNV-1a over bytes, continuing from hash; start from BONE_WASM_HASH_SEED. */
#define BONE_WASM_HASH_SEED UINT64_C(14695981039346656037)
uint64_t bone_wasm_hash_bytes(uint64_t hash, const void *bytes, size_t length);
/*
 * An open-addressed table of indices into an array of count entries, at most
 * half full, SIZE_MAX marking an empty slot. Reserve makes room for one more
 * entry, rehashing the entries with stored_hash when the table grows; find
 * returns the slot holding an entry that matches key, or the empty slot where
 * such an entry would go.
 */
bool bone_wasm_index_table_reserve(BoneWasmEmitter *emitter, size_t **slots,
    size_t *slot_count, size_t count,
    uint64_t (*stored_hash)(const BoneWasmEmitter *, size_t));
size_t *bone_wasm_index_table_find(size_t *slots, size_t slot_count, uint64_t hash,
    bool (*matches)(const BoneWasmEmitter *, size_t, const void *),
    const BoneWasmEmitter *emitter, const void *key);

/* Sets an entry of one of a function's slot arrays. */
void bone_wasm_slot_set(BoneWasmFunction *function, BinaryenIndex *slot, BinaryenIndex value);

/*
 * A list is `[owner][length][capacity][elements...]` and a map is
 * `[owner][count][capacity][key, value, ...]`, a key before its value in
 * insertion order. `owner` is the token of the one variable that may write
 * the object in place, or 0; see "In-place update" in docs/wasm-backend.md.
 */
enum {
    BONE_WASM_COLLECTION_OWNER,
    BONE_WASM_COLLECTION_COUNT,
    BONE_WASM_COLLECTION_CAPACITY,
    BONE_WASM_COLLECTION_HEADER,
};
/* Source of owner tokens: the last one handed out. */
#define BONE_WASM_GLOBAL_OWNER "bone.owner"
/* Second result of bone:text_append: the address the text may grow to. */
#define BONE_WASM_GLOBAL_SPARE "bone.text.spare"

#define BONE_WASM_NO_LOCAL UINT32_MAX
#define BONE_WASM_STATIC_BASE 8u

/*
 * Memory. Every heap object is preceded by an 8-byte header at `address - 8`:
 * `[count: u32][class: u8][shape: u24]`. `count` is the number of references
 * to the object, or BONE_WASM_STICKY for an object that is never counted or
 * freed (static data, and what the host builds with bone_alloc). `class` is
 * the size class of the block the object is in, and `shape` says which of
 * its slots refer to other objects. See "Memory" in docs/wasm-backend.md.
 */
#define BONE_WASM_STICKY UINT32_C(0xFFFFFFFF)
/* A block of class c holds bone:class_size(c) bytes, header included: 16 and
   24, then four classes per power of two from 32 up, which covers 2^32. */
#define BONE_WASM_CLASS_COUNT 116u
/* The heads of the free lists, one i64 per class, begin static data. */
#define BONE_WASM_FREE_LISTS BONE_WASM_STATIC_BASE
/*
 * A shape is the address, divided by 8, of its entry in static data: a word
 * `kind | detail << 8`, then for some kinds more words.
 *   LEAF   no references: a text, or an object with no counted slot. Shape 0.
 *   SLOTS  detail words follow, a bitmask over the object's slots (64 each):
 *          the counted ones. Records, tuples, capabilities, function values.
 *   LIST   `[owner][length][capacity][elements...]`; detail 1 when the
 *          elements are counted, else 0.
 *   MAP    `[owner][count][capacity][key, value...]`; detail bit 0 when the
 *          keys are counted, bit 1 when the values are.
 *   ENUM   `[tag][payload...]`; detail words follow, one per tag: the shape
 *          (SLOTS or LEAF) of a value with that tag.
 */
typedef enum {
    BONE_WASM_SHAPE_LEAF,
    BONE_WASM_SHAPE_SLOTS,
    BONE_WASM_SHAPE_LIST,
    BONE_WASM_SHAPE_MAP,
    BONE_WASM_SHAPE_ENUM,
} BoneWasmShapeKind;
#define BONE_WASM_RETURN_LABEL "return"
/* Target of every branch that ends the function with a pending failure the
   body raised or let through. */
#define BONE_WASM_FAILED_LABEL "failed"
/* Target of a `fails` guard that held on entry: it ends the function with
   the pending failure too, past the check of what the body may fail with. */
#define BONE_WASM_GUARDED_LABEL "guarded"
/*
 * The pending failure: `bone.pending` is 0, or one more than the concrete type
 * id of the error a `fail` raised; the error value and the `fail` site are in
 * the other three. A failed call returns a dummy value with these set, and
 * every call that can fail is followed by a test of `bone.pending`.
 */
#define BONE_WASM_GLOBAL_PENDING "bone.pending"
#define BONE_WASM_GLOBAL_PENDING_VALUE "bone.pending.value"
#define BONE_WASM_GLOBAL_PENDING_START "bone.pending.start"
#define BONE_WASM_GLOBAL_PENDING_END "bone.pending.end"
/* The Text being built by the render routines. */
#define BONE_WASM_GLOBAL_RENDER "bone.render"
/* Reports the pending failure as unhandled; called by entries. */
#define BONE_WASM_UNHANDLED "bone:unhandled"
/* Number of Bone calls currently active; see bone.enter. */
#define BONE_WASM_GLOBAL_DEPTH "bone.depth"
/* The measure of the recursive function whose body is running and its cycle
   (BoneIrCallable.cycle); the cycle is 0 when no measured body is running. */
#define BONE_WASM_GLOBAL_MEASURE_CYCLE "bone.measure.cycle"
#define BONE_WASM_GLOBAL_MEASURE "bone.measure"
/* The span of the last call of a function whose violated `requires` is
   reported at the call: start * 2^32 + end. */
#define BONE_WASM_GLOBAL_CALL_SPAN "bone.call.span"
/* Next free heap address; see bone.alloc. */
#define BONE_WASM_GLOBAL_HEAP "bone.heap"
#define BONE_WASM_MEMORY "memory"
#define BONE_WASM_TABLE "table"

/* wasm_emit.c */
BoneWasmExpr bone_wasm_unsupported(BoneWasmEmitter *emitter, BoneSpan span, const char *what);
BoneWasmExpr bone_wasm_internal_error(BoneWasmEmitter *emitter, const char *message);
/* Returns the name of the callable's function of that kind, queueing it on first request. */
const char *bone_wasm_unit(BoneWasmEmitter *emitter, BoneWasmUnitKind kind,
    BoneIrCallableId callable);
/* The body of a generic callable for one set of type arguments and evidence. */
const char *bone_wasm_generic_unit(BoneWasmEmitter *emitter, BoneIrCallableId callable,
    const BoneWasmTypeId *type_arguments, size_t type_argument_count,
    const BoneWasmEvidence *evidence, size_t evidence_count);
/* Function-table index of a function, entering it on first request. */
size_t bone_wasm_table_index(BoneWasmEmitter *emitter, const char *function);
/* Address of the static function value `[index][0]` for a table entry. */
size_t bone_wasm_static_function(BoneWasmEmitter *emitter, size_t table_index);
/* Name of the import for a bodyless capability operation. */
const char *bone_wasm_import(BoneWasmEmitter *emitter, BoneIrCallableId operation, BoneSpan span);
/* Address of an immutable Text object holding these bytes. */
size_t bone_wasm_static_text(BoneWasmEmitter *emitter, const char *bytes, size_t length);
bool bone_wasm_list_push(BoneWasmEmitter *emitter, BoneWasmExprList *list, BoneWasmExpr item);
void bone_wasm_list_free(BoneWasmExprList *list);

/* Address of the shared immutable object `[tag]`: a payload-free enum value. */
size_t bone_wasm_static_tag(BoneWasmEmitter *emitter, size_t tag);
/* The shape whose entry is these words, added to static data once. */
size_t bone_wasm_static_shape(BoneWasmEmitter *emitter, const uint64_t *words, size_t count);

BoneWasmExpr bone_wasm_i32(BoneWasmEmitter *emitter, int32_t value);
/* A source offset as the i32 the failure protocol carries. */
BoneWasmExpr bone_wasm_offset(BoneWasmEmitter *emitter, size_t offset);
BoneWasmExpr bone_wasm_i64(BoneWasmEmitter *emitter, int64_t value);
/* The 8-byte slot `slot` of the heap object `object` points to. */
BoneWasmExpr bone_wasm_load(BoneWasmEmitter *emitter, BoneWasmExpr object, size_t slot);
BoneWasmExpr bone_wasm_store(BoneWasmEmitter *emitter, BoneWasmExpr object, size_t slot,
    BoneWasmExpr value);

/* wasm_emit_runtime.c */
/* Marks a runtime routine as used and returns its function name. */
const char *bone_wasm_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine);
/* Defines every runtime routine used so far. */
void bone_wasm_define_runtime(BoneWasmEmitter *emitter);
/* Records the failure and traps; the expression has type `unreachable`. */
BoneWasmExpr bone_wasm_fail(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneSpan span, const char *message);
BoneWasmExpr bone_wasm_fail_text(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneSpan span, BoneWasmExpr message);
/* As bone_wasm_fail, with the span computed at run time (two i32 offsets). */
BoneWasmExpr bone_wasm_fail_at(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneWasmExpr start, BoneWasmExpr end, const char *message);
/* With both the span and the message (a Text) computed at run time. */
BoneWasmExpr bone_wasm_fail_at_text(BoneWasmEmitter *emitter, BoneInterpreterCode code,
    BoneWasmExpr start, BoneWasmExpr end, BoneWasmExpr message);

/* wasm_emit_memory.c */
/* The name of a memory routine. */
const char *bone_wasm_memory_runtime_name(BoneWasmRuntime routine);
/* Defines one memory routine; false when the routine is not one of them. */
bool bone_wasm_define_memory_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine);
/* A new object of `size` bytes of the shape, whose count is one. */
BoneWasmExpr bone_wasm_alloc(BoneWasmEmitter *emitter, BoneWasmExpr size, size_t shape);
/* `bone.render` set to a new empty Text at the top of the heap, which the
   render routines grow in place; see bone_wasm_render_byte. */
BoneWasmExpr bone_wasm_render_start(BoneWasmEmitter *emitter);

/* wasm_emit_data.c */
/* The name of a text or collection routine. */
const char *bone_wasm_data_runtime_name(BoneWasmRuntime routine);
/* Defines one text or collection routine; it may mark others as used. */
void bone_wasm_define_data_runtime(BoneWasmEmitter *emitter, BoneWasmRuntime routine);
/* `left op right` for two texts: `+`, or one of the ordering operators. */
BoneWasmExpr bone_wasm_text_binary(BoneWasmEmitter *emitter, BoneTokenKind operator_kind,
    BoneWasmExpr left, BoneWasmExpr right);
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
    BONE_WASM_MAP_FIND,
    BONE_WASM_MAP_SLOT,
    BONE_WASM_MAP_INSERT,
    BONE_WASM_MAP_REMOVE,
} BoneWasmMapHelper;
/* A call of a helper of the map type; its operands and result are i64. */
BoneWasmExpr bone_wasm_map_call(BoneWasmEmitter *emitter, BoneWasmTypeId map,
    BoneWasmMapHelper helper, BoneWasmExpr *operands, size_t count);
/* Defines the helpers of the map types requested so far; false when none. */
bool bone_wasm_define_map_helpers(BoneWasmEmitter *emitter);
/* A call of a text or collection routine whose operands and result are i64. */
BoneWasmExpr bone_wasm_data_call(BoneWasmEmitter *emitter, BoneWasmRuntime routine,
    BoneWasmExpr *operands, size_t count);
/* A new owner token: one no object has yet. */
BoneWasmExpr bone_wasm_fresh_token(BoneWasmEmitter *emitter);
/* The body of an intrinsic function, applied to the function's parameters. */
BoneWasmExpr bone_wasm_lower_intrinsic(BoneWasmFunction *function);

/* wasm_emit_types.c */
/* The concrete type an IR type denotes under env (NULL: no parameters in scope). */
BoneWasmTypeId bone_wasm_type(BoneWasmEmitter *emitter, const BoneWasmTypeEnv *env,
    BoneIrTypeId type, BoneSpan span);
/* The environment binding a nominal type's own parameters to its arguments. */
BoneWasmTypeEnv bone_wasm_nominal_env(const BoneWasmEmitter *emitter, BoneWasmTypeId type);
/* Whether the type is the standard prelude's List, or its Map. */
bool bone_wasm_type_is_list(const BoneWasmEmitter *emitter, BoneWasmTypeId type);
bool bone_wasm_type_is_map(const BoneWasmEmitter *emitter, BoneWasmTypeId type);
/* Whether the type is the standard prelude's Bytes, which is laid out as text. */
bool bone_wasm_type_is_bytes(const BoneWasmEmitter *emitter, BoneWasmTypeId type);
/* The heap objects that are ever written in place: lists and maps, by the
   variable that owns them, and a text a variable is appending to. */
typedef enum {
    BONE_WASM_HELD_COLLECTION,
    BONE_WASM_HELD_TEXT,
} BoneWasmHeld;
/* Whether a value of the type is, or holds somewhere inside it, one of those. */
bool bone_wasm_type_holds(BoneWasmEmitter *emitter, BoneWasmTypeId type, BoneWasmHeld held);
/* Whether a value of the type is a pointer to a counted heap object. */
bool bone_wasm_type_counted(BoneWasmEmitter *emitter, BoneWasmTypeId type);
/* The shape of the heap objects a value of the type points to (0 for a type
   whose values are not pointers). */
size_t bone_wasm_shape(BoneWasmEmitter *emitter, BoneWasmTypeId type);
/* The shape of an object whose counted slots are those marked. */
size_t bone_wasm_slots_shape(BoneWasmEmitter *emitter, const bool *counted, size_t count);
/* `left == right` for two values of the type, as a Wasm condition (i32). */
BoneWasmExpr bone_wasm_equal(BoneWasmEmitter *emitter, BoneWasmTypeId type,
    BoneWasmExpr left, BoneWasmExpr right, BoneSpan span);
/* Defines the equality helpers requested so far; false when there were none. */
bool bone_wasm_define_equalities(BoneWasmEmitter *emitter);
/* The run-time tag of an error type in `bone.pending`: nonzero, one per type. */
int64_t bone_wasm_error_tag(BoneWasmEmitter *emitter, BoneWasmTypeId type);
/*
 * The check of the refined values inside a value of the type, for an entry
 * argument: (value) -> 0 when every one satisfies its type's predicate, else
 * the address of the Text that says which type's does not (see
 * BONE_ARGUMENT_VIOLATION_FORMAT). It checks them depth first in the order the
 * value holds them, each one's representation before the value itself, and
 * stops at the first that does not hold. Writes its function's name; false
 * when the type holds no refined value to check.
 */
bool bone_wasm_refinements_check(BoneWasmEmitter *emitter, BoneWasmTypeId type, char *name,
    size_t capacity);
/* Defines the checks requested so far; false when there were none. */
bool bone_wasm_define_refinements_checks(BoneWasmEmitter *emitter);
/* Defines the render helpers requested so far; false when there were none. */
bool bone_wasm_define_renderers(BoneWasmEmitter *emitter);
/* Defines BONE_WASM_UNHANDLED once every error type is known. */
void bone_wasm_define_unhandled(BoneWasmEmitter *emitter);
void bone_wasm_types_free(BoneWasmEmitter *emitter);

/* wasm_emit_body.c */
/* Each builds the complete body of one unit's function. */
BoneWasmExpr bone_wasm_lower_function(BoneWasmFunction *function);
BoneWasmExpr bone_wasm_lower_operation(BoneWasmFunction *function);
BoneWasmExpr bone_wasm_lower_function_value(BoneWasmFunction *function);
BoneWasmExpr bone_wasm_lower_refinement(BoneWasmFunction *function,
    BoneIrDefinitionId definition);

#endif
