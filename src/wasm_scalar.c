#include "wasm_scalar_internal.h"
#include "mir_runtime_conventions_internal.h"

#include <binaryen-c.h>
#include <wasm.h>

#include <stdbool.h>
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* This file intentionally has no dependency on the P4.1 module shape.  P4.1
 * is a compatibility probe. Ordinary scalar modules have no memory/table/import;
 * the bounded literal-panic profile alone adds its private observation packet. */
#define P42_CODE "sol.p42.failure-code"
#define P42_SITE "sol.p42.failure-site"
#define P44_DETAIL_OFFSET "sol.p44.scalar-detail-offset"
#define P44_DETAIL_LENGTH "sol.p44.scalar-detail-length"
#define P44_MEMORY "sol.memory.v1"

static size_t allocation_attempts;
static size_t fail_allocation_after;

typedef enum {
    SCALAR_BACKEND_OK,
    SCALAR_BACKEND_RESOURCE,
    SCALAR_BACKEND_ALLOCATION,
} ScalarBackendStatus;

typedef struct {
    size_t bytes;
    bool scratch;
} ScalarAllocation;

typedef struct {
    const SolWasmScalarLimits *limits;
    SolWasmScalarUsage *usage;
    size_t scratch_live;
    size_t owned_live;
    ScalarBackendStatus status;
} ScalarAccounting;

/* Binaryen and Wasmtime allocate internally.  Their private allocations are
 * outside the P4.2 allocation hook and byte quotas; only backend-owned C
 * buffers and the transferred serialized buffer are metered here. */
static ScalarAccounting *scalar_accounting;

static bool scalar_add(size_t left, size_t right, size_t *result) {
    if (left > SIZE_MAX - right) return false;
    *result = left + right;
    return true;
}

static void *allocate(size_t count, size_t size) {
    size_t bytes, work, scratch, owned;
    if (size != 0 && count > SIZE_MAX / size) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        return NULL;
    }
    bytes = count * size;
    if (scalar_accounting != NULL) {
        if (!scalar_add(scalar_accounting->usage->work_bytes, bytes, &work)
            || !scalar_add(scalar_accounting->scratch_live, bytes, &scratch)
            || !scalar_add(scalar_accounting->owned_live, bytes, &owned)
            || work > scalar_accounting->limits->max_work_bytes
            || scratch > scalar_accounting->limits->max_scratch_bytes
            || owned > scalar_accounting->limits->max_owned_bytes) {
            scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
            return NULL;
        }
    }
    ++allocation_attempts;
    if (fail_allocation_after != 0 && allocation_attempts == fail_allocation_after) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_ALLOCATION;
        return NULL;
    }
    if (bytes > SIZE_MAX - sizeof(ScalarAllocation)) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        return NULL;
    }
    ScalarAllocation *allocation = calloc(1, sizeof *allocation + bytes);
    if (allocation == NULL) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_ALLOCATION;
        return NULL;
    }
    allocation->bytes = bytes;
    allocation->scratch = scalar_accounting != NULL;
    if (scalar_accounting != NULL) {
        scalar_accounting->usage->work_bytes = work;
        scalar_accounting->scratch_live = scratch;
        scalar_accounting->owned_live = owned;
        if (scratch > scalar_accounting->usage->scratch_bytes)
            scalar_accounting->usage->scratch_bytes = scratch;
        if (owned > scalar_accounting->usage->owned_bytes)
            scalar_accounting->usage->owned_bytes = owned;
    }
    return allocation + 1;
}

static void deallocate(void *pointer) {
    if (pointer == NULL) return;
    ScalarAllocation *allocation = (ScalarAllocation *)pointer - 1;
    if (allocation->scratch && scalar_accounting != NULL) {
        scalar_accounting->scratch_live -= allocation->bytes;
        scalar_accounting->owned_live -= allocation->bytes;
    }
    free(allocation);
}

static void *grow(void *pointer, size_t old_count, size_t new_count, size_t size) {
    if (new_count < old_count || (size != 0 && new_count > SIZE_MAX / size)) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        return NULL;
    }
    void *replacement = allocate(new_count, size);
    if (replacement == NULL) return NULL;
    if (pointer != NULL && old_count != 0) memcpy(replacement, pointer, old_count * size);
    deallocate(pointer);
    return replacement;
}

static bool scalar_node_reserve(void) {
    if (scalar_accounting == NULL) return true;
    if (scalar_accounting->usage->generated_nodes
        >= scalar_accounting->limits->max_generated_nodes) {
        scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        return false;
    }
    ++scalar_accounting->usage->generated_nodes;
    return true;
}

static BinaryenExpressionRef scalar_node_finish(BinaryenExpressionRef result) {
    if (result == NULL && scalar_accounting != NULL)
        --scalar_accounting->usage->generated_nodes;
    return result;
}

static BinaryenExpressionRef scalar_const(BinaryenModuleRef m, struct BinaryenLiteral x) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenConst(m, x)) : NULL;
}
static BinaryenExpressionRef scalar_unary(BinaryenModuleRef m, BinaryenOp o,
    BinaryenExpressionRef x) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenUnary(m, o, x)) : NULL;
}
static BinaryenExpressionRef scalar_binary_node(BinaryenModuleRef m, BinaryenOp o,
    BinaryenExpressionRef x, BinaryenExpressionRef y) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenBinary(m, o, x, y)) : NULL;
}
static BinaryenExpressionRef scalar_if(BinaryenModuleRef m, BinaryenExpressionRef c,
    BinaryenExpressionRef yes, BinaryenExpressionRef no) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenIf(m, c, yes, no)) : NULL;
}
static BinaryenExpressionRef scalar_block(BinaryenModuleRef m, const char *name,
    BinaryenExpressionRef *items, BinaryenIndex count, BinaryenType type) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenBlock(m, name, items, count, type)) : NULL;
}
static BinaryenExpressionRef scalar_loop(BinaryenModuleRef m, const char *name,
    BinaryenExpressionRef body) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenLoop(m, name, body)) : NULL;
}
static BinaryenExpressionRef scalar_break(BinaryenModuleRef m, const char *name,
    BinaryenExpressionRef condition, BinaryenExpressionRef value) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenBreak(m, name, condition, value)) : NULL;
}
static BinaryenExpressionRef scalar_call(BinaryenModuleRef m, const char *target,
    BinaryenExpressionRef *operands, BinaryenIndex count, BinaryenType result) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenCall(m, target, operands, count, result)) : NULL;
}
static BinaryenExpressionRef scalar_local_get(BinaryenModuleRef m, BinaryenIndex index,
    BinaryenType type) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenLocalGet(m, index, type)) : NULL;
}
static BinaryenExpressionRef scalar_local_set(BinaryenModuleRef m, BinaryenIndex index,
    BinaryenExpressionRef value) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenLocalSet(m, index, value)) : NULL;
}
static BinaryenExpressionRef scalar_global_get(BinaryenModuleRef m, const char *name,
    BinaryenType type) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenGlobalGet(m, name, type)) : NULL;
}
static BinaryenExpressionRef scalar_global_set(BinaryenModuleRef m, const char *name,
    BinaryenExpressionRef value) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenGlobalSet(m, name, value)) : NULL;
}
static BinaryenExpressionRef scalar_drop(BinaryenModuleRef m, BinaryenExpressionRef value) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenDrop(m, value)) : NULL;
}
static BinaryenExpressionRef scalar_return(BinaryenModuleRef m, BinaryenExpressionRef value) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenReturn(m, value)) : NULL;
}
static BinaryenExpressionRef scalar_store(BinaryenModuleRef m, uint32_t bytes,
    uint32_t offset, uint32_t align, BinaryenExpressionRef pointer,
    BinaryenExpressionRef value, BinaryenType type, const char *memory) {
    return scalar_node_reserve() ? scalar_node_finish(BinaryenStore(m, bytes, offset,
        align, pointer, value, type, memory)) : NULL;
}

#define BinaryenConst scalar_const
#define BinaryenUnary scalar_unary
#define BinaryenBinary scalar_binary_node
#define BinaryenIf scalar_if
#define BinaryenBlock scalar_block
#define BinaryenLoop scalar_loop
#define BinaryenBreak scalar_break
#define BinaryenCall scalar_call
#define BinaryenLocalGet scalar_local_get
#define BinaryenLocalSet scalar_local_set
#define BinaryenGlobalGet scalar_global_get
#define BinaryenGlobalSet scalar_global_set
#define BinaryenDrop scalar_drop
#define BinaryenReturn scalar_return
#define BinaryenStore scalar_store

static void diagnostic(SolDiagnostics *diagnostics, const char *message) {
    if (diagnostics != NULL)
        (void)sol_diagnostics_add(diagnostics, "wasm-p42", SOL_SEVERITY_ERROR,
            (SolSpan){0, 0}, "%s", message);
}

static SolWasmScalarResult scalar_backend_result(void) {
    return scalar_accounting != NULL
        && scalar_accounting->status == SCALAR_BACKEND_RESOURCE
        ? SOL_WASM_SCALAR_RESOURCE_EXHAUSTED : SOL_WASM_SCALAR_ALLOCATION_FAILED;
}

static bool scalar_transfer_output(ScalarAccounting *accounting, size_t bytes) {
    size_t owned;
    if (!scalar_add(accounting->owned_live, bytes, &owned)
        || owned > accounting->limits->max_owned_bytes) {
        accounting->status = SCALAR_BACKEND_RESOURCE;
        return false;
    }
    accounting->owned_live = owned;
    if (owned > accounting->usage->owned_bytes) accounting->usage->owned_bytes = owned;
    return true;
}

void sol_wasm_scalar_output_init(SolWasmScalarOutput *output) {
    if (output == NULL) return;
    sol_wasm_backend_bytes_init(&output->bytes);
    memset(&output->usage, 0, sizeof output->usage);
}

void sol_wasm_scalar_output_free(SolWasmScalarOutput *output) {
    if (output == NULL) return;
    sol_wasm_backend_bytes_free(&output->bytes);
    memset(&output->usage, 0, sizeof output->usage);
}

SolWasmScalarLimits sol_wasm_scalar_default_limits(void) {
    return (SolWasmScalarLimits){
        .max_functions = 256, .max_blocks = 4096, .max_edges = 8192,
        .max_values = 16384, .max_locals = 16384,
        .max_generated_nodes = 262144, .max_provenance_records = 32768,
        .max_work_bytes = 16u * 1024u * 1024u,
        .max_scratch_bytes = 16u * 1024u * 1024u,
        .max_owned_bytes = 32u * 1024u * 1024u,
        .max_output_bytes = 16u * 1024u * 1024u,
    };
}

static bool limits_complete(const SolWasmScalarLimits *limits) {
    return limits->max_functions != 0 && limits->max_blocks != 0
        && limits->max_edges != 0 && limits->max_values != 0 && limits->max_locals != 0
        && limits->max_generated_nodes != 0 && limits->max_provenance_records != 0
        && limits->max_work_bytes != 0 && limits->max_scratch_bytes != 0
        && limits->max_owned_bytes != 0 && limits->max_output_bytes != 0;
}

static bool limits_zero(const SolWasmScalarLimits *limits) {
    return limits->max_functions == 0 && limits->max_blocks == 0
        && limits->max_edges == 0 && limits->max_values == 0 && limits->max_locals == 0
        && limits->max_generated_nodes == 0 && limits->max_provenance_records == 0
        && limits->max_work_bytes == 0 && limits->max_scratch_bytes == 0
        && limits->max_owned_bytes == 0 && limits->max_output_bytes == 0;
}

static bool is_absolute_normalized(const char *path) {
    if (path == NULL || path[0] != '/') return false;
    if (path[1] == '\0' || path[strlen(path) - 1] == '/') return false;
    for (const char *component = path + 1; *component != '\0'; ) {
        const char *end = strchr(component, '/');
        size_t length = end == NULL ? strlen(component) : (size_t)(end - component);
        if (length == 0 || (length == 1 && component[0] == '.')
            || (length == 2 && component[0] == '.' && component[1] == '.')) return false;
        if (end == NULL) break;
        component = end + 1;
    }
    return true;
}

static bool package_relative(const char *root, const char *path,
    const char **relative) {
    size_t root_length;
    if (!is_absolute_normalized(root) || !is_absolute_normalized(path)) return false;
    root_length = strlen(root);
    if (strncmp(root, path, root_length) != 0 || path[root_length] != '/') return false;
    *relative = path + root_length + 1;
    return **relative != '\0';
}

static bool scalar_recipe(const SolMirConcreteProgram *concrete,
    SolMirMaterializedTypeId type, bool terminal) {
    const SolMirMaterialization *materialization = &concrete->materialization;
    const SolMirLayout *layout = &concrete->layout;
    const SolMirRepresentation *representation = &concrete->representation;
    if (type >= materialization->type_count || type >= layout->type_count) return false;
    SolMirRecipeId recipe = layout->types[type].recipe;
    if (recipe >= representation->recipe_count) return false;
    switch (representation->recipes[recipe].kind) {
        case SOL_MIR_RECIPE_INT64:
        case SOL_MIR_RECIPE_BOOL:
            return representation->recipes[recipe].storage == SOL_MIR_STORAGE_SCALAR;
        case SOL_MIR_RECIPE_UNIT:
            return representation->recipes[recipe].storage == SOL_MIR_STORAGE_NONE;
        case SOL_MIR_RECIPE_NEVER:
            return terminal;
        default:
            return false;
    }
}

static bool whole_scalar_place(const SolMirConcreteProgram *concrete,
    SolMirMaterializedPlaceId place) {
    const SolMirMaterialization *materialization = &concrete->materialization;
    if (place >= materialization->place_count) return false;
    const SolMirMaterializedPlace *item = &materialization->places[place];
    return item->projections.count == 0
        && scalar_recipe(concrete, item->final_type, false);
}

static bool scalar_instruction_kind_supported(SolMirInstructionKind kind) {
    switch (kind) {
        case SOL_MIR_INST_CONST_INT64: case SOL_MIR_INST_CONST_BOOL:
        case SOL_MIR_INST_CONST_UNIT: case SOL_MIR_INST_PARAMETER_LIVE:
        case SOL_MIR_INST_STORAGE_LIVE: case SOL_MIR_INST_STORAGE_DEAD:
        case SOL_MIR_INST_DROP_IF_INITIALIZED: case SOL_MIR_INST_TEMPORARY_DROP:
        case SOL_MIR_INST_REGION_ENTER: case SOL_MIR_INST_REGION_EXIT:
        case SOL_MIR_INST_SCOPE_ENTER: case SOL_MIR_INST_SCOPE_EXIT:
        case SOL_MIR_INST_LOAD_COPY: case SOL_MIR_INST_LOAD_MOVE:
        case SOL_MIR_INST_LOAD_UPDATE: case SOL_MIR_INST_STORE:
        case SOL_MIR_INST_COMPOUND_UPDATE: case SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED:
        case SOL_MIR_INST_UNARY: case SOL_MIR_INST_BINARY:
        case SOL_MIR_INST_TEMPORARY_INIT: case SOL_MIR_INST_EXPRESSION_RESULT:
            return true;
        default: return false;
    }
}

static bool scalar_instruction(const SolMirConcreteProgram *concrete,
    const SolMirMaterializedInstruction *instruction) {
    if (!scalar_instruction_kind_supported(instruction->kind)) return false;
    switch (instruction->kind) {
        case SOL_MIR_INST_CONST_INT64:
        case SOL_MIR_INST_CONST_BOOL:
        case SOL_MIR_INST_CONST_UNIT:
        case SOL_MIR_INST_PARAMETER_LIVE:
        case SOL_MIR_INST_STORAGE_LIVE:
        case SOL_MIR_INST_STORAGE_DEAD:
        case SOL_MIR_INST_DROP_IF_INITIALIZED:
        case SOL_MIR_INST_REGION_ENTER:
        case SOL_MIR_INST_REGION_EXIT:
        case SOL_MIR_INST_SCOPE_ENTER:
        case SOL_MIR_INST_SCOPE_EXIT:
            return true;
        case SOL_MIR_INST_LOAD_COPY:
        case SOL_MIR_INST_LOAD_MOVE:
        case SOL_MIR_INST_LOAD_UPDATE:
        case SOL_MIR_INST_STORE:
        case SOL_MIR_INST_COMPOUND_UPDATE:
        case SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED:
            return whole_scalar_place(concrete, instruction->place);
        case SOL_MIR_INST_UNARY:
        case SOL_MIR_INST_BINARY:
        case SOL_MIR_INST_EXPRESSION_RESULT:
            return scalar_recipe(concrete, instruction->type, false);
        case SOL_MIR_INST_TEMPORARY_INIT:
        case SOL_MIR_INST_TEMPORARY_DROP:
            return instruction->temporary < concrete->materialization.temporary_count
                && scalar_recipe(concrete,
                    concrete->materialization.temporaries[instruction->temporary].type, false);
        default:
            return false;
    }
}

static bool scalar_terminator(const SolMirMaterializedTerminator *terminator) {
    switch (terminator->kind) {
        case SOL_MIR_TERM_GOTO:
        case SOL_MIR_TERM_BRANCH:
        case SOL_MIR_TERM_BREAK:
        case SOL_MIR_TERM_CONTINUE:
        case SOL_MIR_TERM_RETURN:
        case SOL_MIR_TERM_INVOKE:
            return true;
        default:
            return false;
    }
}

/* A pending resume is not scalar-emittable in Slice 3A.  It is admitted at
 * the owner boundary solely so the call catalog can prove that it is the
 * exact named failure continuation of one direct internal call. */
static bool scalar_owner_terminator(const SolMirMaterializedTerminator *terminator,
    size_t call_count) {
    return scalar_terminator(terminator)
        || (call_count != 0 && terminator->kind == SOL_MIR_TERM_RESUME_FAILURE);
}

/* P4.4d step prerequisites belong to the represented backend's authenticated
 * closure.  The legacy scalar backend neither executes nor publishes them, so
 * keep its v1 provenance envelope byte-for-byte scoped to the original P3.1
 * failure origins. */
static bool scalar_provenance_failure_site(const SolMirRuntimeFailureSite *site) {
    return site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
        && site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_STEP;
}

typedef struct {
    bool present;
    bool is_ensures;
    bool has_snapshot;
    bool predicate_inline;
    size_t snapshot_input, snapshot_plan, snapshot_instruction, snapshot_local;
    SolMirRecipeId snapshot_recipe;
    size_t image, block, body, context, obligation, site, violation_block, failure_block;
    size_t return_block, return_event, predicate_scratch;
    SolMirMaterializedValueId result_value;
    const SolMirRuntimeCleanupTransition *satisfied, *violation, *failure;
} ScalarRequires;

typedef struct {
    bool present;
    size_t image, block, statement;
} ScalarGuard;

/* These exact operands are discharged by their own terminal operation, not
 * materialized as guest Text. Entries are sorted by materialized block. */
typedef struct {
    size_t image, block, instruction, value;
    const uint8_t *bytes;
    size_t length;
    const SolMirRuntimeCleanupTransition *failure;
} ScalarPanicLiteral;

typedef struct {
    ScalarPanicLiteral *sites;
    size_t count, detail_offset;
} ScalarPanics;

/* Private, stack-only identity for the one supported inout call.  It is not a
 * catalog record: changing those records changes the legacy work quota. */
typedef struct {
    bool present;
    size_t caller, helper, callable, signature, block, place, local, formal;
    size_t normal_edge, failure_edge, event, writeback_action;
} ScalarInout;

/* Cyclic closures pass the live Sol-frame depth by value to every body. */
typedef struct {
    bool present;
} ScalarRecursion;

typedef struct {
    size_t count;
    ScalarRequires entries[2];
    ScalarGuard guard;
    ScalarPanics panics;
    ScalarInout inout;
    ScalarRecursion recursion;
    int64_t max_steps;
    size_t *step_ranks;
} ScalarContracts;

static const ScalarPanicLiteral *scalar_panic_at(const ScalarPanics *panics, size_t block) {
    size_t left = 0, right = panics->count;
    while (left < right) {
        size_t mid = left + (right - left) / 2;
        if (panics->sites[mid].block < block) left = mid + 1;
        else right = mid;
    }
    return left < panics->count && panics->sites[left].block == block
        ? &panics->sites[left] : NULL;
}

/* Called after complete lowered-owner validation.  All exceptional admission
 * below is keyed to these identities, never merely to exclusive access. */
static bool scalar_inout_identify(const SolWasmScalarBuildRequest *request,
    ScalarInout *out) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirConcreteProgram *p = c->concrete;
    const SolMirMaterialization *m = &p->materialization;
    const SolMirRuntimeCleanup *q = owner->cleanup;
    const SolIr *ir = p->program.ir;
    memset(out, 0, sizeof *out);
    if (c->entry_count != 1 || c->call_count != 1 || owner->call_count != 1
        || p->linkage.callable_count != 2 || m->image_count != 2
        || p->operations.predicate_count != 2 || p->operations.snapshot_count != 0
        || owner->import_count || owner->host_requirement_count || owner->handler_frame_count
        || c->entries[0].callable >= p->linkage.callable_count
        || c->entries[0].signature >= c->signature_count) return false;
    const SolMirRuntimeSignature *entry = &c->signatures[c->entries[0].signature];
    if (entry->slots.count != 1 || !sol_mir_runtime_signature_is_owned_i64_scalars(c, entry))
        return false;
    size_t caller = p->linkage.callables[c->entries[0].callable].instance;
    const SolMirRuntimeCall *call = &c->calls[0];
    const SolMirRuntimeLoweredCall *lowered = &owner->calls[0];
    if (caller >= m->image_count || call->owner_kind != SOL_MIR_RUNTIME_CALL_OWNER_IMAGE
        || call->image != caller || call->block >= m->block_count
        || call->block >= owner->image_terminator_count
        || call->call_kind != SOL_IR_CALL_FUNCTION
        || call->target_kind != SOL_MIR_RUNTIME_TARGET_DIRECT_INTERNAL
        || call->internal >= p->linkage.callable_count
        || call->internal == c->entries[0].callable || call->signature >= c->signature_count
        || call->host != SOL_MIR_LINKAGE_NONE || call->table != SOL_MIR_LINKAGE_NONE
        || call->callee.kind != SOL_MIR_RUNTIME_VALUE_NONE || call->callee.id != SOL_MIR_RUNTIME_NONE
        || call->operands.count != 1 || call->operands.offset >= c->operand_count
        || call->writebacks.count != 1 || call->writebacks.offset >= c->writeback_count
        || call->result.kind != SOL_MIR_RUNTIME_VALUE_NONE || call->result.id != SOL_MIR_RUNTIME_NONE
        || lowered->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || lowered->call != 0
        || lowered->signature != call->signature || lowered->image != caller
        || lowered->block != call->block || lowered->internal != call->internal
        || lowered->operands.offset != call->operands.offset || lowered->operands.count != 1
        || lowered->writebacks.offset != call->writebacks.offset || lowered->writebacks.count != 1
        || lowered->result.kind != SOL_MIR_RUNTIME_VALUE_NONE || lowered->result.id != SOL_MIR_RUNTIME_NONE
        || lowered->normal_edge != call->normal_edge || lowered->failure_edge != call->failure_edge
        || lowered->import_id != SOL_MIR_RUNTIME_NONE
        || lowered->bound_environment_import != SOL_MIR_RUNTIME_NONE
        || lowered->entry != SOL_MIR_RUNTIME_NONE) return false;
    size_t helper = p->linkage.callables[call->internal].instance;
    const SolMirRuntimeSignature *sig = &c->signatures[call->signature];
    if (helper >= m->image_count || helper == caller
        || sig->origin != SOL_MIR_RUNTIME_SIGNATURE_INTERNAL || sig->internal != call->internal
        || sig->result_class != SOL_MIR_RUNTIME_RESULT_UNIT
        || sig->result >= p->representation.recipe_count
        || p->representation.recipes[sig->result].kind != SOL_MIR_RECIPE_UNIT
        || sig->slots.count != 1 || sig->slots.offset >= c->signature_slot_count) return false;
    const SolMirRuntimeSignatureSlot *slot = &c->signature_slots[sig->slots.offset];
    const SolMirRuntimeOperand *operand = &c->operands[call->operands.offset];
    const SolMirRuntimeWriteback *wb = &c->writebacks[call->writebacks.offset];
    if (slot->role != SOL_MIR_RUNTIME_SLOT_PARAMETER || slot->formal != 0
        || slot->access != SOL_ACCESS_EXCLUSIVE || slot->recipe >= p->representation.recipe_count
        || p->representation.recipes[slot->recipe].kind != SOL_MIR_RECIPE_INT64
        || operand->signature_slot != sig->slots.offset
        || operand->value.kind != SOL_MIR_RUNTIME_VALUE_MATERIALIZED_PLACE
        || operand->value.id >= m->place_count || wb->receiver || wb->formal != 0
        || wb->operand != call->operands.offset || wb->place != operand->value.id
        || wb->recipe != slot->recipe) return false;
    size_t place_id = operand->value.id;
    const SolMirMaterializedPlace *place = &m->places[place_id];
    if (place->instance != caller || place->projections.count != 0
        || place->local >= m->local_count || place->source_place >= ir->place_count) return false;
    const SolMirMaterializedLocal *local = &m->locals[place->local];
    const SolIrPlace *source_place = &ir->places[place->source_place];
    if (local->instance != caller || local->kind != SOL_MIR_MATERIALIZED_LOCAL_BODY
        || local->access != SOL_ACCESS_OWNED || local->source_local >= ir->local_count
        || !ir->locals[local->source_local].mutable
        || source_place->root_kind != SOL_IR_PLACE_ROOT_LOCAL
        || source_place->local != local->source_local || source_place->projections.count != 0
        || place->root_type != local->type || place->final_type != local->type
        || local->type >= p->layout.type_count || p->layout.types[local->type].recipe != slot->recipe)
        return false;
    const SolMirMaterializedTerminator *term = &m->blocks[call->block].terminator;
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[call->block];
    if (term->kind != SOL_MIR_TERM_INVOKE || term->call_kind != SOL_IR_CALL_FUNCTION
        || term->receiver.source_expression != SOL_IR_NONE || term->arguments.count != 1
        || term->arguments.offset >= m->call_argument_count || term->writebacks.count != 1
        || term->writebacks.offset >= m->writeback_count || term->result >= m->value_count
        || m->values[term->result].type >= p->layout.type_count
        || p->layout.types[m->values[term->result].type].recipe != sig->result
        || term->normal_edge != call->normal_edge || term->failure_edge != call->failure_edge
        || term->normal_edge >= m->edge_count || term->failure_edge >= m->edge_count
        || row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->image != caller
        || row->block != call->block || row->call != 0 || row->kind != SOL_MIR_TERM_INVOKE
        || row->cleanup_event >= q->event_count) return false;
    const SolMirMaterializedCallArgument *argument = &m->call_arguments[term->arguments.offset];
    const SolMirMaterializedWriteback *mw = &m->writebacks[term->writebacks.offset];
    const SolMirMaterializedEdge *normal = &m->edges[term->normal_edge];
    const SolMirMaterializedEdge *failure = &m->edges[term->failure_edge];
    if (argument->formal != 0 || argument->access != SOL_ACCESS_EXCLUSIVE
        || argument->place != place_id || argument->type != local->type
        || mw->receiver || mw->formal != 0 || mw->place != place_id || mw->type != local->type
        || normal->arguments.count != 1 || normal->arguments.offset >= m->edge_value_count
        || m->edge_values[normal->arguments.offset] != term->result
        || failure->arguments.count != 0 || normal->block == failure->block
        || failure->block >= m->block_count
        || m->blocks[failure->block].terminator.kind != SOL_MIR_TERM_RESUME_FAILURE) return false;
    size_t formal = SIZE_MAX, body_locals = 0;
    for (size_t i = 0; i < m->local_count; ++i) {
        const SolMirMaterializedLocal *x = &m->locals[i];
        if (x->instance == caller && x->kind == SOL_MIR_MATERIALIZED_LOCAL_BODY) ++body_locals;
        if (x->instance == helper && x->kind == SOL_MIR_MATERIALIZED_LOCAL_PARAMETER) {
            if (formal != SIZE_MAX || x->ordinal != 0 || x->access != SOL_ACCESS_EXCLUSIVE
                || x->type >= p->layout.type_count || p->layout.types[x->type].recipe != slot->recipe)
                return false;
            formal = i;
        } else if (x->instance == helper && x->kind != SOL_MIR_MATERIALIZED_LOCAL_PARAMETER)
            return false;
    }
    if (formal == SIZE_MAX || body_locals != 1) return false;
    const SolMirRuntimeCleanupEvent *event = &q->events[row->cleanup_event];
    if (event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
        || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_INVOKE
        || event->owner != caller || event->block != call->block
        || event->transitions.count != 2 || event->transitions.offset > q->transition_count
        || event->transitions.count > q->transition_count - event->transitions.offset) return false;
    size_t action_id = SIZE_MAX, nr = 0, fr = 0, all_writes = 0;
    for (size_t i = 0; i < q->action_count; ++i)
        if (q->actions[i].kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_WRITEBACK) ++all_writes;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *t = &q->transitions[event->transitions.offset + i];
        bool is_normal = t->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL;
        if (t->event != row->cleanup_event || !t->primary_failure_wins
            || t->actions.offset > q->action_count
            || t->actions.count > q->action_count - t->actions.offset) return false;
        if (is_normal) {
            if (++nr != 1 || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
                || t->continuation != term->normal_edge || t->source_edge != term->normal_edge
                || t->destination != normal->block) return false;
        } else {
            if (++fr != 1 || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE
                || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || t->continuation != term->failure_edge || t->source_edge != term->failure_edge
                || t->destination != failure->block
                || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_LOCAL_OR_PENDING)
                return false;
        }
        for (size_t j = 0; j < t->actions.count; ++j) {
            size_t id = t->actions.offset + j;
            const SolMirRuntimeCleanupAction *a = &q->actions[id];
            if (a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_WRITEBACK) continue;
            if (!is_normal || action_id != SIZE_MAX || a->target != place_id
                || a->recipe != slot->recipe || a->flags != SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY
                || a->drop_path != SOL_MIR_RUNTIME_NONE || id < event->actions.offset
                || id - event->actions.offset >= event->actions.count) return false;
            action_id = id;
        }
    }
    if (nr != 1 || fr != 1 || all_writes != 1 || action_id == SIZE_MAX) return false;
    size_t event_owners = 0, transition_owners = 0;
    for (size_t i = 0; i < q->event_count; ++i)
        if (action_id >= q->events[i].actions.offset
            && action_id - q->events[i].actions.offset < q->events[i].actions.count) {
            if (i != row->cleanup_event) return false;
            ++event_owners;
        }
    for (size_t i = 0; i < q->transition_count; ++i)
        if (action_id >= q->transitions[i].actions.offset
            && action_id - q->transitions[i].actions.offset < q->transitions[i].actions.count) {
            if (q->transitions[i].event != row->cleanup_event
                || q->transitions[i].edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL)
                return false;
            ++transition_owners;
        }
    if (event_owners != 1 || transition_owners != 1) return false;
    if (failure->block >= owner->image_terminator_count) return false;
    const SolMirRuntimeLoweredImageTerminator *resume_row = &owner->image_terminators[failure->block];
    if (resume_row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || resume_row->image != caller
        || resume_row->block != failure->block || resume_row->kind != SOL_MIR_TERM_RESUME_FAILURE
        || resume_row->cleanup_event >= q->event_count) return false;
    const SolMirRuntimeCleanupEvent *resume = &q->events[resume_row->cleanup_event];
    if (resume->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
        || resume->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || resume->owner != caller || resume->block != failure->block
        || resume->transitions.count != 1 || resume->transitions.offset >= q->transition_count)
        return false;
    const SolMirRuntimeCleanupTransition *pending = &q->transitions[resume->transitions.offset];
    if (pending->event != resume_row->cleanup_event || !pending->primary_failure_wins
        || pending->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
        || pending->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
        || pending->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
        || pending->failure_site != SOL_MIR_RUNTIME_NONE || pending->failure_mask != 0
        || pending->continuation != SOL_MIR_RUNTIME_NONE || pending->source_edge != SOL_MIR_RUNTIME_NONE
        || pending->destination != SOL_MIR_RUNTIME_NONE) return false;
    *out = (ScalarInout){true, caller, helper, call->internal, call->signature,
        call->block, place_id, place->local, formal, term->normal_edge, term->failure_edge,
        row->cleanup_event, action_id};
    return true;
}

static const ScalarRequires *scalar_snapshot_for_image(const ScalarContracts *set, size_t image) {
    if (!set) return NULL;
    for (size_t i = 0; i < set->count; ++i)
        if (set->entries[i].has_snapshot && set->entries[i].image == image)
            return &set->entries[i];
    return NULL;
}

static const ScalarRequires *scalar_contract_at(const ScalarContracts *set,
    size_t image, size_t block, SolMirTerminatorKind kind) {
    if (!set) return NULL;
    const ScalarRequires *found = NULL;
    for (size_t i = 0; i < set->count; ++i) {
        const ScalarRequires *item = &set->entries[i];
        if (!item->present || item->image != image) continue;
        bool match = (kind == SOL_MIR_TERM_CHECK_CONTRACT && item->block == block)
            || (kind == SOL_MIR_TERM_CONTRACT_VIOLATION && item->violation_block == block)
            || (kind == SOL_MIR_TERM_RESUME_FAILURE && item->failure_block == block);
        if (match) {
            if (found) return NULL;
            found = item;
        }
    }
    return found;
}

static bool scalar_snapshot(const SolWasmScalarBuildRequest *request,
    const SolMirOperationPredicatePlan *predicate, const SolMirPredicateBody *body,
    const SolMirRuntimeSignature *signature, ScalarRequires *out) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirConcreteProgram *c = owner->conventions->concrete;
    const SolMirMaterialization *m = &c->materialization;
    const SolMirOperations *o = &c->operations;
    const SolIr *ir = c->program.ir;
    size_t input_id = out->snapshot_input;
    if (owner->call_count != 0 || o->snapshot_count != 1 || predicate->context >= m->context_count
        || input_id >= o->predicate_input_count || body->instance >= m->image_count)
        return false;
    const SolMirPlanContext *context = &m->contexts[predicate->context];
    if (context->obligation >= ir->obligation_count) return false;
    const SolIrObligation *obligation = &ir->obligations[context->obligation];
    const SolMirMaterializedImage *image = &m->images[body->instance];
    const SolMirPredicateInput *input = &o->predicate_inputs[input_id];
    if (obligation->snapshots.count != 1 || obligation->snapshots.offset >= ir->snapshot_count
        || image->contexts.offset > m->context_count
        || image->contexts.count > m->context_count - image->contexts.offset) return false;
    size_t base = 0; bool reached = false;
    for (size_t i = 0; i < image->contexts.count; ++i) {
        size_t id = image->contexts.offset + i;
        if (id == body->context) { reached = true; break; }
        if (m->contexts[id].kind == SOL_MIR_PLAN_CONTEXT_CONTRACT) {
            if (m->contexts[id].obligation >= ir->obligation_count
                || !scalar_add(base, ir->obligations[m->contexts[id].obligation].snapshots.count, &base))
                return false;
        }
    }
    if (!reached || input->ordinal < base || input->ordinal - base != 0) return false;
    size_t source_id = obligation->snapshots.offset;
    const SolIrSnapshot *source = &ir->snapshots[source_id];
    size_t plan_id = SOL_MIR_OPERATION_NONE;
    for (size_t i = 0; i < o->snapshot_count; ++i) {
        const SolMirOperationSnapshotPlan *candidate = &o->snapshots[i];
        if (candidate->instruction >= m->instruction_count
            || m->instructions[candidate->instruction].source_snapshot != source_id) continue;
        if (plan_id != SOL_MIR_OPERATION_NONE) return false;
        plan_id = i;
    }
    if (plan_id == SOL_MIR_OPERATION_NONE) return false;
    const SolMirOperationSnapshotPlan *plan = &o->snapshots[plan_id];
    if (source->id != source_id || source->obligation != context->obligation
        || source->read >= ir->expression_count || source->operand >= ir->expression_count
        || ir->expressions[source->read].kind != SOL_IR_EXPR_SNAPSHOT_READ
        || ir->expressions[source->read].as.snapshot != source_id
        || ir->expressions[source->operand].kind != SOL_IR_EXPR_PLACE
        || ir->expressions[source->operand].as.place >= ir->place_count
        || plan->image != body->instance || plan->context != body->context || plan->slot != 0
        || plan->instruction >= m->instruction_count || plan->instruction >= owner->image_instruction_count
        || plan->local >= m->local_count || plan->provenance >= o->provenance_count
        || plan->access != SOL_MIR_OPERATION_NONE || plan->path.count != 0
        || plan->path.offset > o->path_step_count || plan->copy_kind != SOL_MIR_COPY_TRIVIAL
        || plan->recipe != signature->result || plan->recipe != input->recipe
        || plan->root_recipe != plan->recipe || plan->recipe >= c->representation.recipe_count)
        return false;
    const SolMirRecipe *recipe = &c->representation.recipes[plan->recipe];
    const SolMirMaterializedLocal *local = &m->locals[plan->local];
    const SolIrPlace *place = &ir->places[ir->expressions[source->operand].as.place];
    if (signature->slots.offset > owner->conventions->signature_slot_count
        || signature->slots.count > owner->conventions->signature_slot_count - signature->slots.offset)
        return false;
    if (recipe->kind != SOL_MIR_RECIPE_INT64 || recipe->storage != SOL_MIR_STORAGE_SCALAR || !recipe->is_copy
        || local->kind != SOL_MIR_MATERIALIZED_LOCAL_PARAMETER || local->instance != body->instance
        || plan->local < image->locals.offset || plan->local - image->locals.offset >= image->locals.count
        || local->access != SOL_ACCESS_OWNED || local->ordinal >= signature->slots.count
        || local->source_local >= ir->local_count || source->type != ir->locals[local->source_local].type
        || ir->locals[local->source_local].kind != SOL_IR_LOCAL_PARAMETER
        || ir->locals[local->source_local].access != SOL_ACCESS_OWNED
        || local->type >= c->layout.type_count || c->layout.types[local->type].recipe != plan->recipe
        || owner->conventions->signature_slots[signature->slots.offset + local->ordinal].recipe != plan->recipe
        || owner->conventions->signature_slots[signature->slots.offset + local->ordinal].formal != local->ordinal
        || owner->conventions->signature_slots[signature->slots.offset + local->ordinal].access != SOL_ACCESS_OWNED
        || place->root_kind != SOL_IR_PLACE_ROOT_LOCAL || place->local != local->source_local
        || place->projections.count != 0) return false;
    const SolMirMaterializedInstruction *item = &m->instructions[plan->instruction];
    const SolMirOperationProvenance *provenance = &o->provenance[plan->provenance];
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[plan->instruction];
    if (image->entry >= m->block_count) return false;
    const SolMirMaterializedBlock *entry = &m->blocks[image->entry];
    bool after_requires = entry->terminator.kind == SOL_MIR_TERM_CHECK_CONTRACT;
    size_t capture_block = after_requires ? image->contract_body : image->entry;
    if (capture_block >= m->block_count || item->kind != SOL_MIR_INST_CAPTURE_SNAPSHOT
        || item->block != capture_block
        || item->source_snapshot != source_id || item->source_expression != source->read
        || item->type >= c->layout.type_count || c->layout.types[item->type].recipe != plan->recipe
        || provenance->kind != SOL_MIR_OPERATION_PROVENANCE_SNAPSHOT || provenance->executable != plan_id
        || provenance->source_expression != source->operand || provenance->source_obligation != context->obligation
        || provenance->source_snapshot != source_id
        || row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->image != body->instance
        || row->instruction != plan->instruction || row->block != capture_block
        || row->kind != SOL_MIR_INST_CAPTURE_SNAPSHOT || row->execution != SOL_MIR_RUNTIME_LOWERED_EXECUTABLE
        || row->runtime_class != SOL_MIR_RUNTIME_LOWERED_CLASS_EXECUTABLE
        || row->facilities != SOL_MIR_RUNTIME_LOWERED_FACILITY_VALUE
        || row->cleanup_event != SOL_MIR_RUNTIME_LOWERED_NONE || row->failure_site != SOL_MIR_RUNTIME_NONE
        || row->plan_family != SOL_MIR_RUNTIME_LOWERED_PLAN_SNAPSHOT || row->plan >= owner->semantic_plan_count)
        return false;
    const SolMirRuntimeLoweredSemanticPlan *semantic = &owner->semantic_plans[row->plan];
    if (semantic->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || semantic->arena != SOL_MIR_RUNTIME_LOWERED_SEMANTIC_SNAPSHOT
        || semantic->runtime_class != SOL_MIR_RUNTIME_LOWERED_CLASS_EXECUTABLE
        || semantic->plan_family != SOL_MIR_RUNTIME_LOWERED_PLAN_SNAPSHOT
        || semantic->facilities != (SOL_MIR_RUNTIME_LOWERED_FACILITY_COPY | SOL_MIR_RUNTIME_LOWERED_FACILITY_VALUE)
        || semantic->plan != plan_id || semantic->producer_kind != SOL_MIR_MATERIALIZED_PRODUCER_INSTRUCTION
        || semantic->producer != plan->instruction || image->entry >= owner->image_block_count
        || owner->image_blocks[image->entry].incoming_edges.count != 0) return false;
    if (entry->instructions.offset > m->instruction_count
        || entry->instructions.count > m->instruction_count - entry->instructions.offset) return false;
    bool live = false, captured = false;
    for (size_t i = 0; i < m->instruction_count; ++i)
        if (m->instructions[i].kind == SOL_MIR_INST_CAPTURE_SNAPSHOT && i != plan->instruction) return false;
    for (size_t i = 0; i < entry->instructions.count; ++i) {
        size_t id = entry->instructions.offset + i;
        const SolMirMaterializedInstruction *ins = &m->instructions[id];
        if (id == plan->instruction) { if (!live || captured) return false; captured = true; break; }
        if (ins->kind == SOL_MIR_INST_PARAMETER_LIVE) {
            if (ins->local == plan->local) live = true;
        } else if (ins->kind != SOL_MIR_INST_SCOPE_ENTER && ins->kind != SOL_MIR_INST_REGION_ENTER)
            return false;
    }
    if (after_requires) {
        const SolMirMaterializedBlock *block = &m->blocks[capture_block];
        if (!live || capture_block == image->entry || block->instructions.offset > m->instruction_count
            || block->instructions.count > m->instruction_count - block->instructions.offset)
            return false;
        for (size_t i = 0; i < block->instructions.count; ++i) {
            size_t id = block->instructions.offset + i;
            const SolMirMaterializedInstruction *ins = &m->instructions[id];
            if (id == plan->instruction) { captured = true; break; }
            if (ins->kind != SOL_MIR_INST_SCOPE_ENTER && ins->kind != SOL_MIR_INST_REGION_ENTER)
                return false;
        }
    }
    if (!captured) return false;
    out->has_snapshot = true; out->snapshot_plan = plan_id; out->snapshot_instruction = plan->instruction;
    out->snapshot_local = plan->local; out->snapshot_recipe = plan->recipe;
    return true;
}

static bool scalar_predicate_contains(SolMirPlanSlice slice, size_t id) {
    return id >= slice.offset && id - slice.offset < slice.count;
}

static bool scalar_predicate_recipe(const SolMirConcreteProgram *p, SolMirRecipeId id,
    SolMirRecipeKind kind) {
    return id < p->representation.recipe_count && p->representation.recipes[id].kind == kind
        && p->representation.recipes[id].storage == SOL_MIR_STORAGE_SCALAR
        && p->representation.recipes[id].copy_kind == SOL_MIR_COPY_TRIVIAL
        && p->representation.recipes[id].drop_kind == SOL_MIR_DROP_NONE;
}

static bool scalar_predicate_control(const SolMirRuntimeLoweredProgram *owner,
    size_t event_id, size_t body, size_t block, size_t instruction, const size_t *edges, size_t count) {
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolMirOperations *o = &owner->conventions->concrete->operations;
    if (event_id >= cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[event_id];
    if (event->kind != (instruction == SOL_MIR_RUNTIME_NONE
            ? SOL_MIR_RUNTIME_CLEANUP_EVENT_PREDICATE_TERMINATOR
            : SOL_MIR_RUNTIME_CLEANUP_EVENT_PREDICATE_INSTRUCTION)
        || event->owner != body || event->block != block || event->operation != instruction
        || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_CONTROL
        || event->inherited_failure_site != SOL_MIR_RUNTIME_NONE || event->captures_failure_detail
        || event->actions.count != 0 || event->transitions.count != count) return false;
    for (size_t i = 0; i < count; ++i) {
        const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[event->transitions.offset + i];
        size_t edge = edges ? edges[i] : SOL_MIR_RUNTIME_NONE;
        if (t->event != event_id || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
            || t->continuation != edge || t->source_edge != edge || t->actions.count != 0
            || t->destination != (edges ? o->predicate_edges[edge].target : SOL_MIR_RUNTIME_NONE)
            || t->contract_phase != o->predicate_bodies[body].phase
            || t->contract_outcome != o->predicate_bodies[body].outcome
            || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_NONE
            || t->failure_site != SOL_MIR_RUNTIME_NONE || t->failure_mask != 0) return false;
    }
    return true;
}

static bool scalar_predicate_instruction(const SolMirRuntimeLoweredProgram *owner,
    const SolMirPredicateBody *body, size_t body_id, size_t block, size_t id) {
    const SolMirConcreteProgram *p = owner->conventions->concrete;
    const SolMirOperations *o = &p->operations;
    const SolMirPredicateInstruction *inst = &o->predicate_instructions[id];
    const SolMirRuntimeLoweredPredicateInstruction *row = &owner->predicate_instructions[id];
    if (row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->body != body_id
        || row->instruction != id || row->block != block || inst->block != block
        || row->kind != inst->kind || row->runtime_class != SOL_MIR_RUNTIME_LOWERED_CLASS_EXECUTABLE
        || row->failure_site != SOL_MIR_RUNTIME_NONE
        || !scalar_predicate_control(owner, row->cleanup_event, body_id, block, id, NULL, 1)
        || inst->failures != SOL_MIR_OPERATION_FAILURE_NONE
        || !scalar_predicate_contains(body->values, inst->result)) return false;
    if (inst->kind == SOL_MIR_PREDICATE_INST_I64)
        return scalar_predicate_recipe(p, inst->recipe, SOL_MIR_RECIPE_INT64);
    if (inst->kind == SOL_MIR_PREDICATE_INST_BOOL) return inst->recipe == body->output_recipe;
    if (inst->recipe != body->output_recipe || !scalar_predicate_contains(body->values, inst->left))
        return false;
    SolMirRecipeId left = o->predicate_values[inst->left].recipe;
    if (inst->kind == SOL_MIR_PREDICATE_INST_UNARY)
        return inst->opcode == SOL_MIR_OPERATION_BOOL_NOT && left == body->output_recipe;
    if (inst->kind != SOL_MIR_PREDICATE_INST_BINARY
        || !scalar_predicate_contains(body->values, inst->right)
        || left != o->predicate_values[inst->right].recipe) return false;
    switch (inst->opcode) {
        case SOL_MIR_OPERATION_I64_LT: case SOL_MIR_OPERATION_I64_LE:
        case SOL_MIR_OPERATION_I64_GT: case SOL_MIR_OPERATION_I64_GE:
            return scalar_predicate_recipe(p, left, SOL_MIR_RECIPE_INT64);
        case SOL_MIR_OPERATION_VALUE_EQ: case SOL_MIR_OPERATION_VALUE_NE:
            return (left == body->output_recipe || scalar_predicate_recipe(p, left, SOL_MIR_RECIPE_INT64))
                && owner->recipes[left].equality == SOL_MIR_RUNTIME_EQUALITY_TRIVIAL;
        default:
            return false;
    }
}

/* A short, single-use SSA tree within one block needs neither a selector nor
 * value locals. This is an encoding choice, not admission: every other
 * supported predicate still uses the general forward CFG. Bound tree depth
 * so large straight-line predicates also stay shallow in Binaryen. */
static bool scalar_predicate_inline(const SolMirOperations *o,
    const SolMirPredicateBody *body, bool *inline_tree) {
    *inline_tree = false;
    if (body->blocks.count != 1) return true;
    const SolMirPredicateBlock *block = &o->predicate_blocks[body->entry];
    typedef struct { unsigned depth; bool used; } InlineValue;
    InlineValue *values = allocate(body->values.count, sizeof *values);
    if (!values) return false;
    enum { MAX_INLINE_DEPTH = 32 };
    size_t base = body->values.offset, used = 0;
    bool tree = true;
    for (size_t i = 0; tree && i < block->instructions.count; ++i) {
        const SolMirPredicateInstruction *inst = &o->predicate_instructions[block->instructions.offset + i];
        size_t operands[] = {inst->left, inst->right};
        size_t count = inst->kind == SOL_MIR_PREDICATE_INST_BINARY ? 2u
            : inst->kind == SOL_MIR_PREDICATE_INST_UNARY ? 1u : 0u;
        unsigned depth = 1;
        for (size_t j = 0; j < count; ++j) {
            size_t id = operands[j];
            if (o->predicate_values[id].kind == SOL_MIR_PREDICATE_VALUE_INPUT) continue;
            InlineValue *arg = &values[id - base];
            if (arg->used) { tree = false; break; }
            arg->used = true;
            if (depth <= arg->depth) depth = arg->depth + 1;
            ++used;
        }
        if (depth > MAX_INLINE_DEPTH) tree = false;
        values[inst->result - base].depth = depth;
    }
    if (tree && o->predicate_values[block->terminator.value].kind == SOL_MIR_PREDICATE_VALUE_INSTRUCTION) {
        InlineValue *ret = &values[block->terminator.value - base];
        if (ret->used) tree = false;
        ++used;
    }
    *inline_tree = tree && used == block->instructions.count;
    deallocate(values);
    return true;
}

/* P3.6 authenticates definition/use dominance, arity, arena coverage and
 * incidence. Join the rows we consume and independently restrict the entire
 * CFG (including untaken arms) to infallible plain scalar operations. */
static bool scalar_contract_predicate(const SolWasmScalarBuildRequest *request,
    const SolMirOperationPredicatePlan *plan, const SolMirRuntimeSignature *signature,
    bool inout, ScalarRequires *out, size_t *return_block) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirConcreteProgram *p = c->concrete;
    const SolMirOperations *o = &p->operations;
    const SolMirPredicateBody *body = &o->predicate_bodies[plan->body];
    bool ensures = plan->contract_phase == SOL_CONTRACT_ENSURES;
    *return_block = SIZE_MAX;
    out->snapshot_input = SIZE_MAX;
    if (inout && (body->blocks.count != 1 || body->values.count != 3
        || body->inputs.count != 1)) return false;
    for (size_t i = 0; i < body->inputs.count; ++i) {
        size_t id = body->inputs.offset + i;
        const SolMirPredicateInput *input = &o->predicate_inputs[id];
        if (!scalar_predicate_recipe(p, input->recipe, SOL_MIR_RECIPE_INT64)
            || input->access != (inout ? SOL_ACCESS_EXCLUSIVE : SOL_ACCESS_OWNED)) return false;
        switch (input->kind) {
            case SOL_MIR_PREDICATE_INPUT_PARAMETER:
                if (input->ordinal >= signature->slots.count || (inout && input->ordinal != 0)
                    || c->signature_slots[signature->slots.offset + input->ordinal].recipe != input->recipe)
                    return false;
                break;
            case SOL_MIR_PREDICATE_INPUT_COMPLETE_RESULT:
                if (inout || !ensures || input->ordinal != 0 || input->recipe != signature->result)
                    return false;
                break;
            case SOL_MIR_PREDICATE_INPUT_SNAPSHOT:
                if (inout || !ensures || out->snapshot_input != SIZE_MAX) return false;
                out->snapshot_input = id;
                break;
            default:
                return false;
        }
    }
    for (size_t i = 0; i < body->values.count; ++i) {
        const SolMirPredicateValue *value = &o->predicate_values[body->values.offset + i];
        if (value->recipe != body->output_recipe
            && !scalar_predicate_recipe(p, value->recipe, SOL_MIR_RECIPE_INT64)) return false;
        if (value->kind == SOL_MIR_PREDICATE_VALUE_INPUT
            && (!scalar_predicate_contains(body->inputs, value->definition)
                || o->predicate_inputs[value->definition].recipe != value->recipe)) return false;
        if (value->kind == SOL_MIR_PREDICATE_VALUE_TERMINATOR) return false;
    }
    for (size_t i = 0; i < body->blocks.count; ++i) {
        size_t id = body->blocks.offset + i;
        const SolMirPredicateBlock *block = &o->predicate_blocks[id];
        const SolMirPredicateTerminator *term = &block->terminator;
        const SolMirRuntimeLoweredPredicateBlock *row = &owner->predicate_blocks[id];
        const SolMirRuntimeLoweredPredicateTerminator *tr = &owner->predicate_terminators[id];
        if (block->body != plan->body || row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
            || row->body != plan->body || row->block != id
            || tr->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || tr->body != plan->body
            || tr->block != id || tr->kind != term->kind || tr->call != SOL_MIR_RUNTIME_NONE
            || (id == body->entry && (row->incoming_edges.count != 0 || block->parameters.count != 0)))
            return false;
        if (block->parameters.count > out->predicate_scratch)
            out->predicate_scratch = block->parameters.count;
        for (size_t j = 0; j < block->instructions.count; ++j)
            if (!scalar_predicate_instruction(owner, body, plan->body, id, block->instructions.offset + j))
                return false;
        size_t edges[2], count = 0;
        switch (term->kind) {
            case SOL_MIR_PREDICATE_TERM_RETURN:
                if (*return_block != SIZE_MAX || !scalar_predicate_contains(body->values, term->value)
                    || o->predicate_values[term->value].recipe != body->output_recipe) return false;
                *return_block = id;
                break;
            case SOL_MIR_PREDICATE_TERM_BRANCH:
                if (!scalar_predicate_contains(body->values, term->condition)
                    || o->predicate_values[term->condition].recipe != body->output_recipe) return false;
                edges[count++] = term->true_edge;
                edges[count++] = term->false_edge;
                break;
            case SOL_MIR_PREDICATE_TERM_JUMP:
                edges[count++] = term->edge;
                break;
            default:
                return false;
        }
        if (row->outgoing_edges.count != count
            || (count && (tr->failure_site != SOL_MIR_RUNTIME_NONE
                || !scalar_predicate_control(owner, tr->cleanup_event, plan->body,
                    id, SOL_MIR_RUNTIME_NONE, edges, count)))) return false;
        for (size_t j = 0; j < count; ++j) {
            size_t edge_id = edges[j];
            const SolMirPredicateEdge *edge = &o->predicate_edges[edge_id];
            const SolMirRuntimeLoweredPredicateEdge *er = &owner->predicate_edges[edge_id];
            if (er->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || er->body != plan->body
                || er->edge != edge_id || er->source != id || er->ordinal != j
                || er->target != edge->target || edge->source != id
                || !scalar_predicate_contains(body->blocks, edge->target)) return false;
            SolMirPlanSlice params = o->predicate_blocks[edge->target].parameters;
            if (params.count != edge->arguments.count) return false;
            for (size_t k = 0; k < params.count; ++k) {
                size_t arg = o->predicate_edge_values[edge->arguments.offset + k];
                if (!scalar_predicate_contains(body->values, arg)
                    || o->predicate_values[arg].recipe != o->predicate_values[params.offset + k].recipe)
                    return false;
            }
        }
    }
    if (*return_block == SIZE_MAX) return false;
    if (inout) {
        /* Preserve the published, separate exclusive-formal profile. */
        const SolMirPredicateBlock *block = &o->predicate_blocks[*return_block];
        if (block->instructions.count != 2) return false;
        const SolMirPredicateInstruction *literal = &o->predicate_instructions[block->instructions.offset];
        const SolMirPredicateInstruction *compare = literal + 1;
        if (literal->kind != SOL_MIR_PREDICATE_INST_I64 || (!ensures && literal->integer != 0)
            || compare->kind != SOL_MIR_PREDICATE_INST_BINARY
            || compare->opcode != (ensures ? SOL_MIR_OPERATION_I64_GE : SOL_MIR_OPERATION_I64_GT)
            || compare->right != literal->result || compare->result != block->terminator.value
            || o->predicate_values[compare->left].kind != SOL_MIR_PREDICATE_VALUE_INPUT
            || o->predicate_values[compare->left].definition != body->inputs.offset) return false;
    }
    return (inout || scalar_predicate_inline(o, body, &out->predicate_inline))
        && (out->snapshot_input == SIZE_MAX || scalar_snapshot(request, plan, body, signature, out));
}

/* Bind a phase only after the complete lowered owner has authenticated it. */
static bool scalar_contract(const SolWasmScalarBuildRequest *request, size_t plan_id,
    const ScalarInout *inout, ScalarRequires *out) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirConcreteProgram *concrete = c->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    const SolMirOperations *o = &concrete->operations;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    memset(out, 0, sizeof *out);
    if (plan_id >= o->predicate_count || c->entry_count != 1
        || c->entries[0].callable >= concrete->linkage.callable_count
        || c->entries[0].signature >= c->signature_count)
        return false;
    const SolMirRuntimeSignature *signature = inout->present
        ? &c->signatures[inout->signature] : &c->signatures[c->entries[0].signature];
    if (!inout->present && (!scalar_predicate_recipe(concrete, signature->result, SOL_MIR_RECIPE_INT64)
        || signature->result_class != SOL_MIR_RUNTIME_RESULT_VALUE
        || (signature->slots.count != 0 && !sol_mir_runtime_signature_is_owned_i64_scalars(c, signature))))
        return false;
    size_t image = inout->present ? inout->helper
        : concrete->linkage.callables[c->entries[0].callable].instance;
    if (image >= m->image_count) return false;
    const SolMirOperationPredicatePlan *plan = &o->predicates[plan_id];
    size_t body_id = plan->body;
    if (body_id >= o->predicate_body_count || body_id >= owner->predicate_body_count) return false;
    const SolMirPredicateBody *body = &o->predicate_bodies[body_id];
    const SolMirRuntimeLoweredPredicateBody *lowered = &owner->predicate_bodies[body_id];
    bool is_ensures = plan->contract_phase == SOL_CONTRACT_ENSURES;
    if (plan->kind != SOL_MIR_OPERATION_PREDICATE_CONTRACT
        || plan->image != image || plan->block >= m->block_count
        || plan->block >= owner->image_terminator_count || plan->context >= m->context_count
        || (!is_ensures && plan->contract_phase != SOL_CONTRACT_REQUIRES)
        || plan->contract_outcome != SOL_CONTRACT_OUTCOME_ALWAYS
        || plan->input_recipe != SOL_MIR_RECIPE_NONE
        || plan->representation != SOL_MIR_MATERIALIZED_NONE
        || (!is_ensures && (plan->result != SOL_MIR_MATERIALIZED_NONE
            || plan->result_recipe != SOL_MIR_RECIPE_NONE))
        || (is_ensures && (plan->result >= m->value_count || plan->result_recipe != signature->result))
        || body->owner_kind != SOL_MIR_PREDICATE_OWNER_INSTANCE || body->instance != image
        || body->import != SOL_MIR_MATERIALIZED_NONE
        || body->context != plan->context || body->phase != plan->contract_phase
        || body->outcome != SOL_CONTRACT_OUTCOME_ALWAYS
        || body->refinement_self_recipe != SOL_MIR_RECIPE_NONE
        || body->output_recipe != plan->output_recipe
        || !scalar_predicate_recipe(concrete, body->output_recipe, SOL_MIR_RECIPE_BOOL)
        || body->inputs.offset > o->predicate_input_count
        || body->inputs.count > o->predicate_input_count - body->inputs.offset
        || body->values.offset > o->predicate_value_count
        || body->values.count > o->predicate_value_count - body->values.offset
        || body->blocks.offset > o->predicate_block_count
        || body->blocks.count > o->predicate_block_count - body->blocks.offset
        || body->entry < body->blocks.offset || body->entry - body->blocks.offset >= body->blocks.count
        || lowered->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || lowered->body != body_id
        || lowered->owner_kind != body->owner_kind || lowered->import_id != body->import
        || lowered->image != image || lowered->context != body->context
        || lowered->output_recipe != body->output_recipe
        || lowered->refinement_self_recipe != body->refinement_self_recipe
        || lowered->phase != body->phase || lowered->outcome != body->outcome
        || lowered->entry != body->entry || lowered->blocks.offset != body->blocks.offset
        || lowered->blocks.count != body->blocks.count) return false;
    size_t return_block;
    if (!scalar_contract_predicate(request, plan, signature, inout->present, out, &return_block))
        return false;
    const SolMirMaterializedTerminator *term = &m->blocks[plan->block].terminator;
    const SolMirPlanContext *context = &m->contexts[plan->context];
    if (term->kind != SOL_MIR_TERM_CHECK_CONTRACT || term->contract_phase != body->phase
        || term->contract_outcome != body->outcome || context->obligation != term->source_obligation
        || (is_ensures ? term->result != plan->result : term->result != SOL_MIR_MATERIALIZED_NONE)
        || context->kind != SOL_MIR_PLAN_CONTEXT_CONTRACT
        || context->target_kind != SOL_MIR_PLAN_TARGET_INSTANCE || context->instance != image
        || context->obligation >= concrete->program.ir->obligation_count
        || concrete->program.ir->obligations[context->obligation].kind != body->phase
        || concrete->program.ir->obligations[context->obligation].outcome != SOL_CONTRACT_OUTCOME_ALWAYS
        || concrete->program.ir->obligations[context->obligation].snapshots.count
            != (out->has_snapshot ? 1u : 0u)
        || concrete->program.ir->obligations[context->obligation].result_available != is_ensures)
        return false;
    const SolIr *ir = concrete->program.ir;
    const SolMirMaterializedImage *img = &m->images[image];
    const SolIrObligation *obligation = &ir->obligations[context->obligation];
    if (img->source_callable >= ir->callable_count
        || obligation->owner_kind != SOL_CONTRACT_OWNER_ITEM
        || obligation->owner != ir->callables[img->source_callable].owner
        || plan->provenance >= o->provenance_count
        || o->provenance[plan->provenance].kind != SOL_MIR_OPERATION_PROVENANCE_PREDICATE
        || o->provenance[plan->provenance].executable != plan_id
        || o->provenance[plan->provenance].source_obligation != context->obligation
        || o->provenance[plan->provenance].source_expression != term->source_expression)
        return false;
    if (is_ensures) {
        if (obligation->result_type != ir->callables[img->source_callable].result
            || img->contract_epilogue != plan->block
            || plan->result < img->values.offset || plan->result - img->values.offset >= img->values.count
            || m->values[plan->result].type >= concrete->layout.type_count
            || concrete->layout.types[m->values[plan->result].type].recipe != signature->result
            || m->blocks[plan->block].parameters.count != 1
            || m->blocks[plan->block].parameters.offset >= m->parameter_value_count
            || m->parameter_values[m->blocks[plan->block].parameters.offset] != plan->result
            || term->satisfied_edge >= m->edge_count || term->violation_edge >= m->edge_count
            || term->failure_edge >= m->edge_count) return false;
        const SolMirMaterializedEdge *success = &m->edges[term->satisfied_edge];
        if (success->arguments.count != 1 || success->arguments.offset >= m->edge_value_count
            || m->edge_values[success->arguments.offset] != plan->result
            || m->edges[term->violation_edge].arguments.count != 0
            || m->edges[term->failure_edge].arguments.count != 0
            || success->block >= m->block_count) return false;
        const SolMirMaterializedBlock *final = &m->blocks[success->block];
        if (final->parameters.count != 1 || final->parameters.offset >= m->parameter_value_count
            || final->terminator.kind != SOL_MIR_TERM_RETURN
            || final->terminator.value != m->parameter_values[final->parameters.offset]
            || final->terminator.value >= m->value_count
            || m->values[final->terminator.value].type != m->values[plan->result].type)
            return false;
    }
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[plan->block];
    if (row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->image != image || row->block != plan->block
        || row->kind != term->kind || row->plan >= owner->semantic_plan_count
        || row->cleanup_event >= cleanup->event_count) return false;
    const SolMirRuntimeLoweredSemanticPlan *semantic = &owner->semantic_plans[row->plan];
    if (semantic->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || semantic->arena != SOL_MIR_RUNTIME_LOWERED_SEMANTIC_PREDICATE
        || semantic->runtime_class != SOL_MIR_RUNTIME_LOWERED_CLASS_EXECUTABLE
        || semantic->plan_family != SOL_MIR_RUNTIME_LOWERED_PLAN_PREDICATE
        || semantic->facilities != (SOL_MIR_RUNTIME_LOWERED_FACILITY_VALUE | SOL_MIR_RUNTIME_LOWERED_FACILITY_CLEANUP)
        || semantic->plan != plan_id || semantic->producer_kind != SOL_MIR_MATERIALIZED_PRODUCER_PREDICATE
        || semantic->producer != body_id) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    if (event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
        || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || event->owner != image || event->block != plan->block
        || event->operation != SOL_MIR_RUNTIME_NONE
        || event->transitions.count != 3 || event->transitions.offset > cleanup->transition_count
        || event->transitions.count > cleanup->transition_count - event->transitions.offset) return false;
    for (size_t i = 0; i < 3; ++i) {
        const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[event->transitions.offset + i];
        if (t->event != row->cleanup_event || t->actions.offset > cleanup->action_count
            || t->actions.count > cleanup->action_count - t->actions.offset
            || t->continuation >= m->edge_count || t->source_edge != t->continuation
            || t->destination != m->edges[t->continuation].block
            || t->destination >= m->block_count || !t->primary_failure_wins
            || t->contract_phase != body->phase
            || t->contract_outcome != body->outcome) return false;
        if (t->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CONTRACT_SATISFIED) {
            if (out->satisfied || t->continuation != term->satisfied_edge
                || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
                || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_NONE
                || t->failure_site != SOL_MIR_RUNTIME_NONE || t->failure_mask != 0) return false;
            out->satisfied = t;
        } else if (t->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CONTRACT_VIOLATION) {
            if (out->violation || t->continuation != term->violation_edge
                || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_INHERITED_P31
                || t->failure_site >= c->failure_site_count
                || t->failure_mask != (UINT32_C(1) << ((is_ensures
                    ? SOL_MIR_RUNTIME_FAILURE_ENSURE_VIOLATION
                    : SOL_MIR_RUNTIME_FAILURE_REQUIRE_VIOLATION) - 1)))
                return false;
            out->violation = t;
        } else if (t->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CONTRACT_FAILURE) {
            if (out->failure || t->continuation != term->failure_edge
                || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
                || t->failure_site != SOL_MIR_RUNTIME_NONE || t->failure_mask != 0) return false;
            out->failure = t;
        } else return false;
    }
    if (!out->satisfied || !out->violation || !out->failure) return false;
    for (size_t i = 0; i < 3; ++i) {
        const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[event->transitions.offset + i];
        size_t markers = 0;
        for (size_t q = 0; q < t->actions.count; ++q) {
            const SolMirRuntimeCleanupAction *a = &cleanup->actions[t->actions.offset + q];
            if (a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_CHECK_CONTRACT) continue;
            if (a->target != term->source_obligation || a->recipe != SOL_MIR_RECIPE_NONE
                || a->drop_path != SOL_MIR_RUNTIME_NONE
                || a->flags != (t == out->satisfied
                    ? SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY : 0)) return false;
            ++markers;
        }
        if (markers != (t == out->failure ? 0u : 1u)) return false;
    }
    const SolMirRuntimeFailureSite *site = &c->failure_sites[out->violation->failure_site];
    if (site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT
        || site->owner != body_id || site->block != return_block
        || site->instruction != SOL_MIR_RUNTIME_NONE
        || site->allowed_codes != out->violation->failure_mask
        || m->blocks[out->violation->destination].terminator.kind != SOL_MIR_TERM_CONTRACT_VIOLATION
        || m->blocks[out->failure->destination].terminator.kind != SOL_MIR_TERM_RESUME_FAILURE)
        return false;
    {
        const SolMirRuntimeLoweredPredicateTerminator *result = &owner->predicate_terminators[return_block];
        if (obligation->predicate >= ir->expression_count || site->source.file >= ir->file_count
            || result->cleanup_event >= cleanup->event_count
            || result->failure_site != out->violation->failure_site) return false;
        const SolIrSourceFile *file = &ir->files[site->source.file];
        SolSpan span = ir->expressions[obligation->predicate].span;
        const SolMirRuntimeCleanupEvent *result_event = &cleanup->events[result->cleanup_event];
        if (span.start < file->aggregate_start || span.end > file->aggregate_end
            || span.start > span.end
            || site->source.start != span.start - file->aggregate_start
            || site->source.end != span.end - file->aggregate_start
            || result_event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_PREDICATE_TERMINATOR
            || result_event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
            || result_event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
            || result_event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_PREDICATE_RESULT
            || result_event->owner != body_id || result_event->block != return_block
            || result_event->operation != SOL_MIR_RUNTIME_NONE
            || result_event->inherited_failure_site != out->violation->failure_site
            || result_event->actions.count != 0 || result_event->transitions.count != 0)
            return false;
    }
    out->present = true; out->image = image; out->block = plan->block; out->body = body_id;
    out->context = plan->context; out->obligation = context->obligation;
    out->is_ensures = is_ensures;
    out->result_value = plan->result;
    out->site = out->violation->failure_site;
    out->return_block = return_block;
    out->return_event = owner->predicate_terminators[return_block].cleanup_event;
    out->violation_block = out->violation->destination;
    out->failure_block = out->failure->destination;
    return true;
}

static bool scalar_inout_source_place(const SolIr *ir, size_t expression, size_t local) {
    if (expression >= ir->expression_count || ir->expressions[expression].kind != SOL_IR_EXPR_PLACE)
        return false;
    size_t place = ir->expressions[expression].as.place;
    return place < ir->place_count && ir->places[place].root_kind == SOL_IR_PLACE_ROOT_LOCAL
        && ir->places[place].local == local && ir->places[place].projections.count == 0;
}

static bool scalar_image_single_incoming(const SolMirRuntimeLoweredProgram *owner,
    size_t image, size_t block, size_t edge, size_t source) {
    if (block >= owner->image_block_count || edge >= owner->image_edge_count) return false;
    const SolMirRuntimeLoweredImageBlock *b = &owner->image_blocks[block];
    const SolMirRuntimeLoweredImageEdge *e = &owner->image_edges[edge];
    if (b->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || b->image != image
        || b->block != block || b->incoming_edges.count != 1
        || b->incoming_edges.offset >= owner->image_incoming_edge_count
        || e->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || e->image != image
        || e->edge != edge || e->source != source || e->target != block) return false;
    const SolMirRuntimeLoweredImageBlockEdge *in = &owner->image_incoming_edges[b->incoming_edges.offset];
    return in->state == SOL_MIR_RUNTIME_LOWERED_PRESENT && in->image == image
        && in->block == block && in->edge == edge;
}

/* Constrain both the source body and the actual materialized straight-line
 * dataflow.  The descriptor is not permission to compile arbitrary inout
 * functions, even when the surrounding producer happens to validate. */
static bool scalar_inout_bodies(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *set, const ScalarRequires *pre, const ScalarRequires *post) {
    const ScalarInout *d = &set->inout;
    const SolMirConcreteProgram *p = request->program->conventions->concrete;
    const SolMirMaterialization *m = &p->materialization;
    const SolIr *ir = p->program.ir;
    const SolMirMaterializedImage *caller = &m->images[d->caller], *helper = &m->images[d->helper];
    if (caller->source_callable >= ir->callable_count || helper->source_callable >= ir->callable_count
        || caller->blocks.count != 3 || helper->blocks.count != 8
        || caller->entry != d->block || helper->entry != pre->block
        || pre->satisfied->destination != helper->contract_body
        || post->block != helper->contract_epilogue || post->satisfied->destination >= m->block_count)
        return false;
    const SolIrCallable *cc = &ir->callables[caller->source_callable];
    const SolIrCallable *hc = &ir->callables[helper->source_callable];
    if (cc->kind != SOL_IR_CALLABLE_FUNCTION || hc->kind != SOL_IR_CALLABLE_FUNCTION
        || cc->receiver != SOL_IR_NONE || hc->receiver != SOL_IR_NONE
        || cc->parameters.count != 1 || hc->parameters.count != 1
        || cc->parameters.offset >= ir->root_count || hc->parameters.offset >= ir->root_count
        || ir->roots[hc->parameters.offset] != m->locals[d->formal].source_local
        || cc->body >= ir->expression_count || hc->body >= ir->expression_count)
        return false;
    const SolIrExpression *cb = &ir->expressions[cc->body], *hb = &ir->expressions[hc->body];
    if (cb->kind != SOL_IR_EXPR_BLOCK || cb->as.block.statements.count != 3
        || cb->as.block.statements.offset > ir->statement_id_count
        || cb->as.block.statements.count > ir->statement_id_count - cb->as.block.statements.offset
        || hb->kind != SOL_IR_EXPR_BLOCK || hb->as.block.statements.count != 1
        || hb->as.block.statements.offset >= ir->statement_id_count) return false;
    size_t cs[3];
    for (size_t i = 0; i < 3; ++i) {
        cs[i] = ir->statement_ids[cb->as.block.statements.offset + i];
        if (cs[i] >= ir->statement_count) return false;
    }
    size_t hs = ir->statement_ids[hb->as.block.statements.offset];
    if (hs >= ir->statement_count) return false;
    const SolIrStatement *init = &ir->statements[cs[0]], *invoke = &ir->statements[cs[1]];
    const SolIrStatement *ret = &ir->statements[cs[2]], *assign = &ir->statements[hs];
    size_t balance = m->locals[d->local].source_local, formal = m->locals[d->formal].source_local;
    if (init->kind != SOL_IR_STATEMENT_LET || init->local != balance
        || !scalar_inout_source_place(ir, init->expression, ir->roots[cc->parameters.offset])
        || invoke->kind != SOL_IR_STATEMENT_EXPRESSION || invoke->expression >= ir->expression_count
        || ret->kind != SOL_IR_STATEMENT_RETURN || !scalar_inout_source_place(ir, ret->expression, balance)
        || assign->kind != SOL_IR_STATEMENT_ASSIGNMENT
        || !scalar_inout_source_place(ir, assign->target, formal)
        || assign->expression >= ir->expression_count) return false;
    const SolIrExpression *call = &ir->expressions[invoke->expression];
    const SolIrExpression *add = &ir->expressions[assign->expression];
    if (call->kind != SOL_IR_EXPR_CALL || call->as.call.kind != SOL_IR_CALL_FUNCTION
        || call->as.call.callable != helper->source_callable || call->as.call.operands.count != 1
        || call->as.call.operands.offset >= ir->operand_count
        || ir->operands[call->as.call.operands.offset].formal != 0
        || ir->operands[call->as.call.operands.offset].access != SOL_ACCESS_EXCLUSIVE
        || !scalar_inout_source_place(ir, ir->operands[call->as.call.operands.offset].value, balance)
        || add->kind != SOL_IR_EXPR_BINARY || add->as.binary.operator_kind != SOL_TOKEN_PLUS
        || !scalar_inout_source_place(ir, add->as.binary.left, formal)
        || add->as.binary.right >= ir->expression_count
        || ir->expressions[add->as.binary.right].kind != SOL_IR_EXPR_INTEGER) return false;
    size_t pre_final = post->satisfied->destination;
    size_t helper_blocks[] = {pre->block, helper->contract_body, pre->violation_block,
        pre->failure_block, post->block, pre_final, post->violation_block, post->failure_block};
    for (size_t i = 0; i < sizeof helper_blocks / sizeof helper_blocks[0]; ++i) {
        if (helper_blocks[i] < helper->blocks.offset
            || helper_blocks[i] - helper->blocks.offset >= helper->blocks.count) return false;
        for (size_t j = 0; j < i; ++j)
            if (helper_blocks[i] == helper_blocks[j]) return false;
    }
    if (m->edges[d->normal_edge].block == d->block
        || m->edges[d->failure_edge].block == d->block) return false;
    const SolMirMaterializedBlock *body = &m->blocks[helper->contract_body];
    const SolMirMaterializedBlock *continuation = &m->blocks[m->edges[d->normal_edge].block];
    if (body->terminator.kind != SOL_MIR_TERM_GOTO || body->terminator.edge >= m->edge_count
        || m->edges[body->terminator.edge].block != post->block
        || continuation->terminator.kind != SOL_MIR_TERM_RETURN
        || m->blocks[pre_final].terminator.kind != SOL_MIR_TERM_RETURN
        || !scalar_image_single_incoming(request->program, d->helper, helper->contract_body,
            pre->satisfied->continuation, pre->block)
        || !scalar_image_single_incoming(request->program, d->helper, post->block,
            body->terminator.edge, helper->contract_body)
        || !scalar_image_single_incoming(request->program, d->helper, pre_final,
            post->satisfied->continuation, post->block)
        || !scalar_image_single_incoming(request->program, d->caller,
            m->edges[d->normal_edge].block, d->normal_edge, d->block)
        || !scalar_image_single_incoming(request->program, d->caller,
            m->edges[d->failure_edge].block, d->failure_edge, d->block)) return false;
    size_t hlive = 0, clive = 0, hload = SIZE_MAX, literal = SIZE_MAX, binary = SIZE_MAX;
    size_t hstore = SIZE_MAX, cload = SIZE_MAX, cstore = SIZE_MAX, return_load = SIZE_MAX;
    for (size_t i = 0; i < m->instruction_count; ++i) {
        const SolMirMaterializedInstruction *x = &m->instructions[i];
        size_t image = request->program->image_instructions[i].image;
        bool h = image == d->helper, c = image == d->caller;
        if (!h && !c) return false;
        switch (x->kind) {
            case SOL_MIR_INST_PARAMETER_LIVE:
                if (h) {
                    if (x->local != d->formal || x->block != pre->block || ++hlive != 1) return false;
                } else {
                    if (x->local >= m->local_count
                        || m->locals[x->local].source_local != ir->roots[cc->parameters.offset]
                        || x->block != d->block || ++clive != 1) return false;
                }
                break;
            case SOL_MIR_INST_LOAD_COPY:
                if (x->place >= m->place_count) return false;
                if (h) {
                    if (hload != SIZE_MAX || x->block != helper->contract_body
                        || m->places[x->place].local != d->formal) return false;
                    hload = i;
                } else if (m->places[x->place].local == d->local) {
                    if (return_load != SIZE_MAX || x->block != m->edges[d->normal_edge].block)
                        return false;
                    return_load = i;
                } else {
                    if (cload != SIZE_MAX || x->block != d->block
                        || m->places[x->place].local >= m->local_count
                        || m->locals[m->places[x->place].local].source_local
                            != ir->roots[cc->parameters.offset]) return false;
                    cload = i;
                }
                break;
            case SOL_MIR_INST_CONST_INT64:
                if (!h || x->block != helper->contract_body || literal != SIZE_MAX
                    || x->integer != ir->expressions[add->as.binary.right].as.integer) return false;
                literal = i; break;
            case SOL_MIR_INST_BINARY:
                if (!h || x->block != helper->contract_body || binary != SIZE_MAX
                    || x->operator_kind != SOL_TOKEN_PLUS) return false;
                binary = i; break;
            case SOL_MIR_INST_STORE:
                if (x->place >= m->place_count) return false;
                if (h) {
                    if (hstore != SIZE_MAX || x->block != helper->contract_body
                        || m->places[x->place].local != d->formal) return false;
                    hstore = i;
                } else {
                    if (cstore != SIZE_MAX || x->block != d->block
                        || m->places[x->place].local != d->local) return false;
                    cstore = i;
                }
                break;
            case SOL_MIR_INST_CONST_UNIT: case SOL_MIR_INST_EXPRESSION_RESULT:
            case SOL_MIR_INST_STORAGE_LIVE: case SOL_MIR_INST_STORAGE_DEAD:
            case SOL_MIR_INST_DROP_IF_INITIALIZED: case SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED:
            case SOL_MIR_INST_REGION_ENTER: case SOL_MIR_INST_REGION_EXIT:
            case SOL_MIR_INST_SCOPE_ENTER: case SOL_MIR_INST_SCOPE_EXIT:
                break;
            default: return false;
        }
    }
    if (hlive != 1 || clive != 1 || hload == SIZE_MAX || literal == SIZE_MAX || binary == SIZE_MAX
        || hstore == SIZE_MAX || cload == SIZE_MAX || cstore == SIZE_MAX || return_load == SIZE_MAX
        || !(hload < binary && literal < binary && binary < hstore && cload < cstore)
        || m->instructions[binary].left != m->instructions[hload].result
        || m->instructions[binary].right != m->instructions[literal].result
        || m->instructions[hstore].left != m->instructions[binary].result
        || m->instructions[cstore].left != m->instructions[cload].result
        || continuation->terminator.value != m->instructions[return_load].result)
        return false;
    const SolMirOperationArithmeticPlan *arithmetic = NULL;
    for (size_t i = 0; i < p->operations.arithmetic_count; ++i)
        if (p->operations.arithmetic[i].instruction == binary) {
            if (arithmetic) return false;
            arithmetic = &p->operations.arithmetic[i];
        }
    return arithmetic && arithmetic->image == d->helper
        && arithmetic->opcode == SOL_MIR_OPERATION_I64_ADD && !arithmetic->compound
        && arithmetic->failures == SOL_MIR_OPERATION_FAILURE_OVERFLOW;
}

static bool scalar_contracts(const SolWasmScalarBuildRequest *request, ScalarContracts *set) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirConcreteProgram *c = owner->conventions->concrete;
    const SolMirOperations *o = &c->operations;
    const SolMirMaterialization *m = &c->materialization;
    memset(set, 0, sizeof *set);
    (void)scalar_inout_identify(request, &set->inout);
    if (owner->predicate_body_count != o->predicate_body_count
        || o->predicate_count != o->predicate_body_count || o->predicate_count > 2)
        return false;
    set->count = o->predicate_count;
    const ScalarRequires *pre = NULL, *post = NULL;
    for (size_t i = 0; i < set->count; ++i) {
        ScalarRequires *part = &set->entries[i];
        if (!scalar_contract(request, i, &set->inout, part)) return false;
        const ScalarRequires **phase = part->is_ensures ? &post : &pre;
        if (*phase) return false;
        *phase = part;
        if (!scalar_image_single_incoming(owner, part->image, part->violation_block,
                part->violation->continuation, part->block)
            || !scalar_image_single_incoming(owner, part->image, part->failure_block,
                part->failure->continuation, part->block)) return false;
    }
    if (pre && post && (pre->body == post->body || pre->image != post->image
        || pre->context == post->context || pre->obligation == post->obligation)) return false;
    if (o->snapshot_count != (post && post->has_snapshot ? 1u : 0u)) return false;
    if (pre) {
        const SolMirMaterializedImage *image = &m->images[pre->image];
        if (pre->block != image->entry || owner->image_blocks[image->entry].incoming_edges.count != 0
            || pre->satisfied->destination != image->contract_body
            || !scalar_image_single_incoming(owner, pre->image, image->contract_body,
                pre->satisfied->continuation, pre->block)) return false;
    }
    if (post) {
        size_t final = post->satisfied->destination;
        if (!scalar_image_single_incoming(owner, post->image, final, post->satisfied->continuation,
                post->block)) return false;
        const SolMirMaterializedImage *image = &m->images[post->image];
        for (size_t i = 0; i < image->blocks.count; ++i) {
            size_t block = image->blocks.offset + i;
            if (m->blocks[block].terminator.kind == SOL_MIR_TERM_RETURN && block != final) return false;
        }
    }
    return !set->inout.present || (pre && post && scalar_inout_bodies(request, set, pre, post));
}

/* Separate code-12 unreachable profile. Literal panic is not a guard. */
static bool scalar_guard(const SolWasmScalarBuildRequest *request, ScalarContracts *contracts) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirConcreteProgram *concrete = c->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    const SolMirOperations *o = &concrete->operations;
    const SolIr *ir = concrete->program.ir;
    size_t terminal = SOL_MIR_RUNTIME_NONE;
    for (size_t i = 0; i < m->block_count; ++i) {
        if (m->blocks[i].terminator.kind != SOL_MIR_TERM_UNREACHABLE) continue;
        if (terminal != SOL_MIR_RUNTIME_NONE) return false;
        terminal = i;
    }
    if (terminal == SOL_MIR_RUNTIME_NONE) return true;
    if (contracts->count != 0 || o->snapshot_count != 0
        || c->call_count != 0 || owner->call_count != 0
        || c->entry_count != 1 || concrete->linkage.callable_count != 1
        || m->image_count != 1 || m->block_count != 3
        || c->entries[0].callable >= concrete->linkage.callable_count
        || c->entries[0].signature >= c->signature_count) return false;
    const SolMirRuntimeSignature *sig = &c->signatures[c->entries[0].signature];
    if (sig->slots.count != 2 || !sol_mir_runtime_signature_is_owned_i64_scalars(c, sig)) return false;
    size_t image_id = concrete->linkage.callables[c->entries[0].callable].instance;
    if (image_id >= m->image_count) return false;
    const SolMirMaterializedImage *image = &m->images[image_id];
    if (image->blocks.count != 3 || image->entry >= m->block_count
        || image->source_callable >= ir->callable_count || terminal >= owner->image_block_count)
        return false;
    const SolIrCallable *callable = &ir->callables[image->source_callable];
    if (callable->body >= ir->expression_count) return false;
    const SolIrExpression *body = &ir->expressions[callable->body];
    if (body->kind != SOL_IR_EXPR_BLOCK || body->as.block.statements.count != 2
        || body->as.block.statements.offset > ir->statement_id_count
        || body->as.block.statements.count > ir->statement_id_count - body->as.block.statements.offset)
        return false;
    size_t require_id = ir->statement_ids[body->as.block.statements.offset];
    size_t return_id = ir->statement_ids[body->as.block.statements.offset + 1];
    if (require_id >= ir->statement_count || return_id >= ir->statement_count) return false;
    const SolIrStatement *required = &ir->statements[require_id];
    const SolIrStatement *ret = &ir->statements[return_id];
    if (required->kind != SOL_IR_STATEMENT_REQUIRE || ret->kind != SOL_IR_STATEMENT_RETURN
        || required->condition >= ir->expression_count || required->expression >= ir->expression_count)
        return false;
    const SolIrExpression *condition = &ir->expressions[required->condition];
    const SolIrExpression *fallback = &ir->expressions[required->expression];
    if (condition->kind != SOL_IR_EXPR_BINARY || condition->as.binary.operator_kind != SOL_TOKEN_GREATER
        || condition->as.binary.left >= ir->expression_count || condition->as.binary.right >= ir->expression_count
        || fallback->kind != SOL_IR_EXPR_BLOCK || fallback->as.block.statements.count != 1
        || fallback->as.block.statements.offset >= ir->statement_id_count) return false;
    size_t statement = ir->statement_ids[fallback->as.block.statements.offset];
    if (statement >= ir->statement_count) return false;
    const SolIrStatement *unreachable = &ir->statements[statement];
    if (unreachable->kind != SOL_IR_STATEMENT_UNREACHABLE
        || unreachable->unreachable_obligations.count != 1
        || unreachable->unreachable_obligations.offset >= ir->unreachable_obligation_count) return false;
    size_t obligation_id = unreachable->unreachable_obligations.offset;
    const SolIrUnreachableObligation *obligation = &ir->unreachable_obligations[obligation_id];
    if (obligation->id != obligation_id || obligation->statement != statement
        || obligation->callable != image->source_callable || obligation->proof >= ir->expression_count
        || obligation->proof_type >= ir->type_count || ir->types[obligation->proof_type].kind != SOL_IR_TYPE_BOOL)
        return false;
    const SolIrExpression *proof = &ir->expressions[obligation->proof];
    if (proof->kind == SOL_IR_EXPR_BLOCK) {
        if (proof->as.block.statements.count != 1
            || proof->as.block.statements.offset >= ir->statement_id_count) return false;
        size_t s = ir->statement_ids[proof->as.block.statements.offset];
        if (s >= ir->statement_count || ir->statements[s].kind != SOL_IR_STATEMENT_EXPRESSION
            || ir->statements[s].expression >= ir->expression_count) return false;
        proof = &ir->expressions[ir->statements[s].expression];
    }
    if (proof->kind != SOL_IR_EXPR_BOOL || !proof->as.boolean) return false;
    const SolIrExpression *left = &ir->expressions[condition->as.binary.left];
    const SolIrExpression *right = &ir->expressions[condition->as.binary.right];
    if (left->kind != SOL_IR_EXPR_PLACE || left->as.place >= ir->place_count
        || left->type >= ir->type_count || ir->types[left->type].kind != SOL_IR_TYPE_INT64
        || right->kind != SOL_IR_EXPR_INTEGER || right->as.integer != 0
        || right->type >= ir->type_count || ir->types[right->type].kind != SOL_IR_TYPE_INT64)
        return false;
    const SolIrPlace *place = &ir->places[left->as.place];
    if (place->root_kind != SOL_IR_PLACE_ROOT_LOCAL || place->projections.count != 0
        || place->local >= ir->local_count || ir->locals[place->local].kind != SOL_IR_LOCAL_PARAMETER
        || ir->locals[place->local].access != SOL_ACCESS_OWNED) return false;
    const SolMirMaterializedTerminator *branch = &m->blocks[image->entry].terminator;
    const SolMirMaterializedTerminator *failure = &m->blocks[terminal].terminator;
    if (branch->kind != SOL_MIR_TERM_BRANCH || branch->span.start != required->span.start
        || branch->span.end != required->span.end || branch->true_edge >= m->edge_count
        || branch->false_edge >= m->edge_count || branch->true_edge == branch->false_edge
        || branch->condition >= m->value_count
        || failure->source_statement != statement || failure->obligation_ordinal != obligation_id
        || failure->span.start != unreachable->span.start
        || failure->span.end != unreachable->span.end) return false;
    const SolMirMaterializedEdge *yes = &m->edges[branch->true_edge], *no = &m->edges[branch->false_edge];
    if (yes->arguments.count != 0 || no->arguments.count != 0 || yes->block >= m->block_count
        || no->block != terminal || yes->block == terminal || yes->block == image->entry
        || m->blocks[yes->block].parameters.count != 0 || m->blocks[terminal].parameters.count != 0
        || m->blocks[yes->block].terminator.kind != SOL_MIR_TERM_RETURN
        || image->entry >= owner->image_block_count
        || branch->true_edge >= owner->image_edge_count || branch->false_edge >= owner->image_edge_count)
        return false;
    const SolMirRuntimeLoweredImageBlock *entry_block = &owner->image_blocks[image->entry];
    if (entry_block->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || entry_block->image != image_id
        || entry_block->block != image->entry || entry_block->incoming_edges.count != 0
        || entry_block->outgoing_edges.count != 2
        || entry_block->outgoing_edges.offset > owner->image_outgoing_edge_count
        || entry_block->outgoing_edges.count > owner->image_outgoing_edge_count - entry_block->outgoing_edges.offset)
        return false;
    size_t edges[] = {branch->true_edge, branch->false_edge};
    for (size_t i = 0; i < 2; ++i) {
        const SolMirRuntimeLoweredImageEdge *edge = &owner->image_edges[edges[i]];
        size_t target = i ? terminal : yes->block;
        if (edge->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || edge->image != image_id
            || edge->edge != edges[i] || edge->source != image->entry || edge->target != target
            || edge->ordinal != i
            || target >= owner->image_block_count) return false;
        const SolMirRuntimeLoweredImageBlockEdge *outgoing = &owner->image_outgoing_edges[entry_block->outgoing_edges.offset + i];
        if (outgoing->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || outgoing->image != image_id
            || outgoing->block != image->entry || outgoing->edge != edges[i] || outgoing->ordinal != i)
            return false;
        const SolMirRuntimeLoweredImageBlock *block = &owner->image_blocks[target];
        if (block->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || block->image != image_id
            || block->block != target || block->incoming_edges.count != 1
            || block->incoming_edges.offset >= owner->image_incoming_edge_count) return false;
        const SolMirRuntimeLoweredImageBlockEdge *incoming = &owner->image_incoming_edges[block->incoming_edges.offset];
        if (incoming->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || incoming->image != image_id
            || incoming->block != target || incoming->edge != edges[i]) return false;
    }
    const SolMirMaterializedValue *value = &m->values[branch->condition];
    if (value->kind != SOL_MIR_VALUE_INSTRUCTION || value->block != image->entry
        || value->instruction >= m->instruction_count || value->source_expression != required->condition)
        return false;
    const SolMirMaterializedInstruction *cmp = &m->instructions[value->instruction];
    if (cmp->kind != SOL_MIR_INST_BINARY || cmp->block != image->entry
        || cmp->source_expression != required->condition || cmp->result != branch->condition
        || cmp->left >= m->value_count || cmp->right >= m->value_count) return false;
    const SolMirOperationArithmeticPlan *plan = NULL;
    size_t plan_id = SOL_MIR_OPERATION_NONE;
    for (size_t i = 0; i < o->arithmetic_count; ++i) if (o->arithmetic[i].instruction == value->instruction) {
        if (plan) return false;
        plan = &o->arithmetic[i]; plan_id = i;
    }
    if (!plan || plan->image != image_id || plan->opcode != SOL_MIR_OPERATION_I64_GT
        || plan->failures != SOL_MIR_OPERATION_FAILURE_NONE || plan->compound
        || plan->left != cmp->left || plan->right != cmp->right || plan->result != branch->condition)
        return false;
    if (value->instruction >= owner->image_instruction_count) return false;
    const SolMirRuntimeLoweredImageInstruction *comparison = &owner->image_instructions[value->instruction];
    if (comparison->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || comparison->image != image_id
        || comparison->instruction != value->instruction || comparison->block != image->entry
        || comparison->kind != SOL_MIR_INST_BINARY || comparison->plan >= owner->semantic_plan_count)
        return false;
    const SolMirRuntimeLoweredSemanticPlan *semantic = &owner->semantic_plans[comparison->plan];
    if (semantic->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || semantic->arena != SOL_MIR_RUNTIME_LOWERED_SEMANTIC_ARITHMETIC || semantic->plan != plan_id)
        return false;
    const SolMirMaterializedValue *lv = &m->values[cmp->left], *rv = &m->values[cmp->right];
    if (lv->kind != SOL_MIR_VALUE_INSTRUCTION || rv->kind != SOL_MIR_VALUE_INSTRUCTION
        || lv->instruction >= m->instruction_count || rv->instruction >= m->instruction_count) return false;
    const SolMirMaterializedInstruction *load = &m->instructions[lv->instruction];
    const SolMirMaterializedInstruction *zero = &m->instructions[rv->instruction];
    if (load->kind != SOL_MIR_INST_LOAD_COPY || load->block != image->entry
        || load->source_expression != condition->as.binary.left || load->result != cmp->left
        || load->place >= m->place_count || m->places[load->place].source_place != left->as.place
        || m->places[load->place].instance != image_id || m->places[load->place].projections.count != 0
        || m->places[load->place].local >= m->local_count
        || m->locals[m->places[load->place].local].source_local != place->local
        || m->locals[m->places[load->place].local].kind != SOL_MIR_MATERIALIZED_LOCAL_PARAMETER
        || m->locals[m->places[load->place].local].instance != image_id
        || m->locals[m->places[load->place].local].access != SOL_ACCESS_OWNED
        || m->locals[m->places[load->place].local].ordinal >= sig->slots.count
        || zero->kind != SOL_MIR_INST_CONST_INT64 || zero->integer != 0 || zero->block != image->entry
        || zero->source_expression != condition->as.binary.right || zero->result != cmp->right)
        return false;
    contracts->guard = (ScalarGuard){.present = true, .image = image_id,
        .block = terminal, .statement = statement};
    return true;
}

static bool scalar_panic_recipe(const SolWasmScalarBuildRequest *request,
    const ScalarPanicLiteral *panic) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirConcreteProgram *p = c->concrete;
    const SolMirMaterialization *m = &p->materialization;
    const SolMirRuntimeValues *v = owner->values;
    if (panic->instruction >= m->instruction_count
        || panic->instruction >= owner->image_instruction_count) return false;
    const SolMirMaterializedInstruction *in = &m->instructions[panic->instruction];
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[panic->instruction];
    if (in->type >= p->layout.type_count || row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || row->image != panic->image || row->block != panic->block
        || row->instruction != panic->instruction || row->kind != SOL_MIR_INST_CONST_TEXT
        || row->execution != SOL_MIR_RUNTIME_LOWERED_EXECUTABLE
        || row->runtime_class != SOL_MIR_RUNTIME_LOWERED_CLASS_EXECUTABLE
        || row->plan_family != SOL_MIR_RUNTIME_LOWERED_PLAN_VALUE
        || row->facilities != (SOL_MIR_RUNTIME_LOWERED_FACILITY_RECIPE
            | SOL_MIR_RUNTIME_LOWERED_FACILITY_VALUE | SOL_MIR_RUNTIME_LOWERED_FACILITY_ALLOCATION)
        || row->failure_site != SOL_MIR_RUNTIME_NONE
        || row->demanded_recipes.count != 1
        || row->demanded_recipes.offset >= owner->recipe_demand_count) return false;
    SolMirRecipeId recipe = p->layout.types[in->type].recipe;
    if (recipe >= p->representation.recipe_count || recipe >= p->layout.type_count
        || recipe >= owner->recipe_count
        || recipe >= v->allocation_plan_count || recipe >= v->recipe_operation_count) return false;
    const SolMirRecipe *r = &p->representation.recipes[recipe];
    const SolMirRuntimeLoweredRecipe *lr = &owner->recipes[recipe];
    const SolMirRuntimeLoweredRecipeDemand *d = &owner->recipe_demands[row->demanded_recipes.offset];
    const SolMirRuntimeRecipeOperations *ops = &v->recipe_operations[recipe];
    if (r->kind != SOL_MIR_RECIPE_TEXT || r->storage != SOL_MIR_STORAGE_TEXT_HANDLE
        || lr->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || lr->recipe != recipe
        || lr->allocation != SOL_MIR_RUNTIME_ALLOCATION_PLAN_TEXT
        || v->allocation_plans[recipe].recipe != recipe
        || v->allocation_plans[recipe].kind != SOL_MIR_RUNTIME_ALLOCATION_PLAN_TEXT
        || !p->layout.types[recipe].has_object
        || p->layout.types[recipe].object_kind != SOL_MIR_LAYOUT_OBJECT_TEXT
        || v->allocation_plans[recipe].object_size != p->layout.types[recipe].object_size
        || v->allocation_plans[recipe].object_alignment != p->layout.types[recipe].object_alignment
        || d->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || d->recipe != recipe
        || d->facilities != (SOL_MIR_RUNTIME_LOWERED_FACILITY_VALUE
            | SOL_MIR_RUNTIME_LOWERED_FACILITY_ALLOCATION)
        || d->value_plan >= owner->value_plan_count
        || owner->value_plans[d->value_plan].recipe != recipe || ops->recipe != recipe
        || c->import_count != 3 || owner->import_count != 3) return false;
    const size_t ids[] = {ops->create_import, ops->copy_import, ops->drop_import};
    const SolMirRuntimeImportKind kinds[] = {SOL_MIR_RUNTIME_IMPORT_RECIPE_CREATE,
        SOL_MIR_RUNTIME_IMPORT_RECIPE_COPY, SOL_MIR_RUNTIME_IMPORT_RECIPE_DROP};
    const uint32_t flags[] = {SOL_MIR_LINKAGE_RUNTIME_CREATE,
        SOL_MIR_LINKAGE_RUNTIME_COPY, SOL_MIR_LINKAGE_RUNTIME_DROP};
    uint32_t expected = flags[0] | flags[1] | flags[2];
    if (lr->create_import != ids[0] || lr->copy_import != ids[1] || lr->drop_import != ids[2]
        || lr->equal_import != SOL_MIR_RUNTIME_NONE || ops->equal_import != SOL_MIR_RUNTIME_NONE
        || lr->demanded_operations != expected || ops->demanded_operations != expected
        || owner->value_plans[d->value_plan].state != SOL_MIR_RUNTIME_LOWERED_PRESENT) return false;
    for (size_t i = 0; i < 3; ++i) {
        if (ids[i] >= c->import_count || ids[i] >= owner->import_count) return false;
        for (size_t j = 0; j < i; ++j) if (ids[i] == ids[j]) return false;
        const SolMirRuntimeImport *import = &c->imports[ids[i]];
        if (owner->imports[ids[i]].state != SOL_MIR_RUNTIME_LOWERED_PRESENT
            || owner->imports[ids[i]].import_id != ids[i] || import->kind != kinds[i]
            || import->host != SOL_MIR_RUNTIME_NONE || import->recipe != recipe
            || import->recipe_operation != flags[i]) return false;
    }
    return true;
}

static bool scalar_panic_sites(const SolWasmScalarBuildRequest *request, ScalarContracts *requires);

static bool scalar_owner(const SolWasmScalarBuildRequest *request,
    SolWasmScalarUsage *usage, ScalarContracts *requires) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    if (!sol_mir_runtime_lowered_program_validate(owner, NULL)) return false;
    for (size_t i = 0; i < owner->conventions->entry_count; ++i) {
        const SolMirRuntimeEntry *entry = &owner->conventions->entries[i];
        if (entry->signature >= owner->conventions->signature_count) return false;
        const SolMirRuntimeSignature *sig = &owner->conventions->signatures[entry->signature];
        if (sig->origin != SOL_MIR_RUNTIME_SIGNATURE_INTERNAL
            || sig->internal != entry->callable
            || (sig->slots.count != 0
                && !sol_mir_runtime_signature_is_owned_i64_scalars(owner->conventions, sig)))
            return false;
    }
    const SolMirConcreteProgram *concrete = owner->conventions->concrete;
    const SolMirMaterialization *materialization = &concrete->materialization;
    const SolIr *ir = concrete->program.ir;
    if (!is_absolute_normalized(request->package_directory)
        || !sol_mir_target_descriptor_validate(&concrete->layout.target)) return false;
    SolMirTargetDescriptor wasm32 = sol_mir_target_wasm32();
    if (concrete->layout.target.pointer_size != wasm32.pointer_size
        || concrete->layout.target.pointer_alignment != wasm32.pointer_alignment
        || concrete->layout.target.int64_alignment != wasm32.int64_alignment
        || concrete->layout.target.endianness != wasm32.endianness
        || concrete->layout.target.max_object_bytes != wasm32.max_object_bytes) return false;
    for (size_t i = 0; i < ir->file_count; ++i) {
        const char *relative = NULL;
        if (!package_relative(request->package_directory, ir->files[i].path, &relative))
            return false;
    }
    if (owner->host_requirement_count != 0 || owner->handler_frame_count != 0
        || !scalar_contracts(request, requires)
        || !scalar_guard(request, requires)
        || !scalar_panic_sites(request, requires))
        return false;
    for (size_t i = 0; i < materialization->local_count; ++i) {
        const SolMirMaterializedLocal *local = &materialization->locals[i];
        if (local->kind == SOL_MIR_MATERIALIZED_LOCAL_RECEIVER
            || (local->access != SOL_ACCESS_OWNED
                && !(requires->inout.present && i == requires->inout.formal
                    && local->access == SOL_ACCESS_EXCLUSIVE))
            || !scalar_recipe(concrete, local->type, false)) return false;
    }
    for (size_t i = 0; i < materialization->place_count; ++i)
        if (!whole_scalar_place(concrete, i)) return false;
    for (size_t i = 0; i < materialization->temporary_count; ++i)
        if (!scalar_recipe(concrete, materialization->temporaries[i].type, false)) return false;
    /* These are definition exceptions only. The ordinary scalar preflight
     * still requires scalar operands at every other executable use (including
     * edges and call staging), so a site cannot pass its Text out. */
    for (size_t i = 0; i < materialization->value_count; ++i) {
        const SolMirMaterializedValue *value = &materialization->values[i];
        if (scalar_recipe(concrete, value->type, false)) continue;
        const ScalarPanicLiteral *panic = scalar_panic_at(&requires->panics, value->block);
        if (!panic || panic->value != i) return false;
    }
    for (size_t i = 0; i < materialization->instruction_count; ++i) {
        const ScalarRequires *snapshot = scalar_snapshot_for_image(requires,
            owner->image_instructions[i].image);
        const SolMirMaterializedInstruction *in = &materialization->instructions[i];
        if (scalar_instruction(concrete, in) || (snapshot && snapshot->snapshot_instruction == i))
            continue;
        const ScalarPanicLiteral *panic = scalar_panic_at(&requires->panics, in->block);
        if (!panic || panic->instruction != i) return false;
    }
    for (size_t i = 0; i < materialization->block_count; ++i)
        if (!scalar_owner_terminator(&materialization->blocks[i].terminator, owner->call_count)
            && !(requires->guard.present && requires->guard.image == owner->image_terminators[i].image
                && requires->guard.block == i)
            && !scalar_panic_at(&requires->panics, i)
            && !scalar_contract_at(requires,
                owner->image_terminators[i].image, i, materialization->blocks[i].terminator.kind))
            return false;
    if (!scalar_add(concrete->linkage.callable_count, owner->conventions->entry_count,
            &usage->functions)
        || usage->functions > UINT32_MAX) return false;
    usage->blocks = materialization->block_count;
    usage->edges = materialization->edge_count;
    usage->values = materialization->value_count;
    size_t failure_site_count = 0;
    for (size_t i = 0; i < owner->conventions->failure_site_count; ++i)
        failure_site_count += scalar_provenance_failure_site(
            &owner->conventions->failure_sites[i]);
    if (!scalar_add(owner->conventions->entry_count, concrete->linkage.callable_count,
            &usage->provenance_records)
        || !scalar_add(usage->provenance_records, failure_site_count,
            &usage->provenance_records)
        || usage->provenance_records > UINT32_MAX) return false;
    return usage->blocks <= UINT32_MAX && usage->edges <= UINT32_MAX
        && usage->values <= UINT32_MAX;
}

/* Count emitted MIR quantities by their owning ranges instead of trusting a
 * single aggregate field.  The equality checks keep the limits tied to the
 * same closure that the emitter later walks. */
static bool scalar_usage_census(const SolWasmScalarBuildRequest *request,
    SolWasmScalarUsage *usage) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    size_t blocks = 0, values = 0, edges = 0;
    for (size_t i = 0; i < concrete->linkage.callable_count; ++i) {
        SolMirPlanInstanceId image_id = concrete->linkage.callables[i].instance;
        if (image_id >= m->image_count) return false;
        const SolMirMaterializedImage *image = &m->images[image_id];
        if (!scalar_add(blocks, image->blocks.count, &blocks)
            || !scalar_add(values, image->values.count, &values)) return false;
    }
    for (size_t i = 0; i < m->edge_count; ++i) {
        if (i >= request->program->image_edge_count
            || request->program->image_edges[i].image >= m->image_count
            || !scalar_add(edges, 1, &edges)) return false;
    }
    if (blocks != m->block_count || values != m->value_count || edges != m->edge_count
        || blocks > UINT32_MAX || values > UINT32_MAX || edges > UINT32_MAX) return false;
    const SolMirOperations *o = &concrete->operations;
    for (size_t i = 0; i < o->predicate_body_count; ++i) {
        if (!scalar_add(blocks, o->predicate_bodies[i].blocks.count, &blocks)
            || !scalar_add(values, o->predicate_bodies[i].values.count, &values)
            || blocks > UINT32_MAX || values > UINT32_MAX) return false;
    }
    for (size_t i = 0; i < o->predicate_edge_count; ++i) {
        if (i >= request->program->predicate_edge_count
            || request->program->predicate_edges[i].state != SOL_MIR_RUNTIME_LOWERED_PRESENT
            || !scalar_add(edges, 1, &edges) || edges > UINT32_MAX) return false;
    }
    usage->blocks = blocks; usage->values = values; usage->edges = edges;
    return true;
}

static void put_u32(uint8_t **cursor, uint32_t value) {
    (*cursor)[0] = (uint8_t)value; (*cursor)[1] = (uint8_t)(value >> 8);
    (*cursor)[2] = (uint8_t)(value >> 16); (*cursor)[3] = (uint8_t)(value >> 24);
    *cursor += 4;
}

typedef struct ScalarCallCatalogGraph ScalarCallCatalogGraph;

typedef struct {
    uint8_t tag, kind;
    const char *path, *symbol;
    size_t start, end, ordinal;
} ProvenanceRecord;

static int provenance_order(const void *left, const void *right) {
    const ProvenanceRecord *a = left, *b = right;
    int order = (int)a->tag - (int)b->tag;
    if (order != 0) return order;
    order = strcmp(a->path, b->path); if (order != 0) return order;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    if (a->end != b->end) return a->end < b->end ? -1 : 1;
    order = strcmp(a->symbol, b->symbol); if (order != 0) return order;
    if (a->ordinal != b->ordinal) return a->ordinal < b->ordinal ? -1 : 1;
    return (int)a->kind - (int)b->kind;
}

static bool provenance_source(const SolIr *ir, const char *root,
    SolMirRuntimeSource source, const char **path) {
    return source.file < ir->file_count && source.start <= UINT32_MAX
        && source.end <= UINT32_MAX && source.start <= source.end
        && package_relative(root, ir->files[source.file].path, path);
}

static bool callable_source(const SolIr *ir, const char *root, SolSpan span,
    const char **path, size_t *start, size_t *end) {
    for (size_t i = 0; i < ir->file_count; ++i) {
        const SolIrSourceFile *file = &ir->files[i];
        if (span.start >= file->aggregate_start && span.end <= file->aggregate_end
            && package_relative(root, file->path, path)) {
            *start = span.start - file->aggregate_start;
            *end = span.end - file->aggregate_start;
            return *start <= UINT32_MAX && *end <= UINT32_MAX;
        }
    }
    return false;
}

static const char *symbol_for_image(const SolMirConcreteProgram *concrete,
    SolMirPlanInstanceId image) {
    const char *symbol = NULL;
    for (size_t i = 0; i < concrete->linkage.callable_count; ++i) {
        if (concrete->linkage.callables[i].instance != image) continue;
        if (symbol != NULL) return NULL;
        symbol = concrete->linkage.callables[i].symbol.bytes;
    }
    return symbol;
}

/* Predicate failure owners are predicate-body IDs, not image IDs. */
static bool scalar_failure_owner_image(const SolMirConcreteProgram *concrete,
    const SolMirRuntimeFailureSite *site, size_t *image) {
    switch (site->origin_kind) {
        case SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_RESULT:
        case SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_ARITHMETIC:
        case SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_CALL:
        case SOL_MIR_RUNTIME_FAILURE_ORIGIN_PREDICATE_NO_MATCH:
            if (site->owner >= concrete->operations.predicate_body_count) return false;
            if (concrete->operations.predicate_bodies[site->owner].owner_kind
                != SOL_MIR_PREDICATE_OWNER_INSTANCE) return false;
            *image = concrete->operations.predicate_bodies[site->owner].instance;
            break;
        default:
            *image = site->owner;
            break;
    }
    return *image < concrete->materialization.image_count;
}

static bool scalar_failure_record(const SolWasmScalarBuildRequest *request,
    size_t site_id, bool metered, ProvenanceRecord *record) {
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    const SolMirConcreteProgram *concrete = conventions->concrete;
    if (site_id >= conventions->failure_site_count) return false;
    const SolMirRuntimeFailureSite *site = &conventions->failure_sites[site_id];
    size_t image;
    const char *path;
    if ((!scalar_provenance_failure_site(site)
            && !(metered && site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP))
        || !scalar_failure_owner_image(concrete, site, &image)
        || !provenance_source(concrete->program.ir, request->package_directory,
            site->source, &path)) return false;
    const char *symbol = symbol_for_image(concrete, image);
    if (!symbol) return false;
    size_t ordinal = 0;
    if (metered && site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP) {
        const SolMirMaterialization *m = &concrete->materialization;
        const SolMirMaterializedImage *im = &m->images[image];
        if (site->block < im->blocks.offset || site->block - im->blocks.offset >= im->blocks.count)
            return false;
        for (size_t b = im->blocks.offset; b < site->block; ++b)
            if (!scalar_add(ordinal, m->blocks[b].instructions.count + 1, &ordinal)) return false;
        const SolMirMaterializedBlock *block = &m->blocks[site->block];
        if (site->instruction == SOL_MIR_RUNTIME_NONE) {
            if (!scalar_add(ordinal, block->instructions.count, &ordinal)) return false;
        } else {
            if (site->instruction < block->instructions.offset
                || site->instruction - block->instructions.offset >= block->instructions.count
                || !scalar_add(ordinal, site->instruction - block->instructions.offset, &ordinal))
                return false;
        }
        if (ordinal > UINT32_MAX) return false;
        *record = (ProvenanceRecord){3, (uint8_t)site->origin_kind, path, symbol,
            site->source.start, site->source.end, ordinal};
        return true;
    }
    for (size_t i = 0; i < conventions->failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *other = &conventions->failure_sites[i];
        if (!scalar_provenance_failure_site(other)) continue;
        size_t other_image;
        if (!scalar_failure_owner_image(concrete, other, &other_image)) return false;
        if (other_image == image && (other->source.file < site->source.file
            || (other->source.file == site->source.file
                && (other->source.start < site->source.start
                    || (other->source.start == site->source.start
                        && other->source.end < site->source.end))))) ++ordinal;
    }
    *record = (ProvenanceRecord){3, (uint8_t)site->origin_kind, path, symbol,
        site->source.start, site->source.end, ordinal};
    return true;
}

/* The private v1 record schema is declared beside the section name in the
 * internal header.  Records are sorted before encoding so physical P2/P3 IDs
 * never influence either bytes or the one-based failure-site global. */
static uint8_t *provenance(const SolWasmScalarBuildRequest *request,
    size_t *out_size, ScalarContracts *requires) {
    const SolIr *ir = request->program->conventions->concrete->program.ir;
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    const SolMirConcreteProgram *concrete = conventions->concrete;
    size_t failure_site_count = 0;
    for (size_t i = 0; i < conventions->failure_site_count; ++i)
        failure_site_count += scalar_provenance_failure_site(&conventions->failure_sites[i])
            || (requires->max_steps && conventions->failure_sites[i].origin_kind
                == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP);
    size_t count = 0;
    if (!scalar_add(conventions->entry_count, concrete->linkage.callable_count, &count)
        || !scalar_add(count, failure_site_count, &count)
        || count > UINT32_MAX) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        return NULL;
    }
    ProvenanceRecord *records = count == 0 ? NULL : allocate(count, sizeof *records);
    if (count != 0 && records == NULL) return NULL;
    size_t at = 0, bytes = 12;
    for (size_t i = 0; i < conventions->entry_count; ++i) {
        const SolMirRuntimeEntry *entry = &conventions->entries[i]; const char *path = NULL;
        SolMirRuntimeSource source = {entry->source.file, entry->source.start, entry->source.end};
        if (!provenance_source(ir, request->package_directory, source, &path)) goto failed;
        records[at++] = (ProvenanceRecord){1, 0, path, entry->symbol.bytes,
            source.start, source.end, 0};
    }
    for (size_t i = 0; i < concrete->linkage.callable_count; ++i) {
        const SolMirLinkageCallable *callable = &concrete->linkage.callables[i];
        if (callable->instance >= concrete->materialization.image_count) goto failed;
        SolIrCallableId source = concrete->materialization.images[callable->instance].source_callable;
        const char *path = NULL; size_t start, end;
        if (source >= ir->callable_count || !callable_source(ir, request->package_directory,
                ir->callables[source].span, &path, &start, &end)) goto failed;
        records[at++] = (ProvenanceRecord){2, 0, path, callable->symbol.bytes, start, end, 0};
    }
    for (size_t i = 0; i < conventions->failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *site = &conventions->failure_sites[i];
        if (!scalar_provenance_failure_site(site)
            && !(requires->max_steps && site->origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP))
            continue;
        if (!scalar_failure_record(request, i, requires->max_steps != 0, &records[at++])) goto failed;
    }
    qsort(records, count, sizeof *records, provenance_order);
    for (size_t i = 1; i < count; ++i)
        if (provenance_order(&records[i - 1], &records[i]) == 0) goto failed;
    if (requires->max_steps) {
        for (size_t i = 0; i < conventions->failure_site_count; ++i) {
            const SolMirRuntimeFailureSite *site = &conventions->failure_sites[i];
            if (!scalar_provenance_failure_site(site)
                && site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP) continue;
            ProvenanceRecord record;
            if (!scalar_failure_record(request, i, true, &record)) goto failed;
            for (size_t j = 0; j < count; ++j)
                if (provenance_order(&record, &records[j]) == 0) {
                    requires->step_ranks[i] = j + 1;
                    break;
                }
            if (!requires->step_ranks[i]) goto failed;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        size_t path_length = strlen(records[i].path), symbol_length = strlen(records[i].symbol);
        size_t record_bytes = 24;
        if (path_length > UINT32_MAX || symbol_length > UINT32_MAX
            || path_length > SIZE_MAX - record_bytes) goto failed;
        record_bytes += path_length;
        if (symbol_length > SIZE_MAX - record_bytes) goto failed;
        record_bytes += symbol_length;
        if (record_bytes > SIZE_MAX - bytes) goto failed;
        bytes += record_bytes;
    }
    if (bytes > UINT32_MAX) {
        if (scalar_accounting != NULL) scalar_accounting->status = SCALAR_BACKEND_RESOURCE;
        goto failed;
    }
    uint8_t *data = allocate(bytes, 1);
    if (data == NULL) goto failed;
    uint8_t *cursor = data;
    memcpy(cursor, "P42P", 4); cursor += 4;
    put_u32(&cursor, 1); put_u32(&cursor, (uint32_t)count);
    for (size_t i = 0; i < count; ++i) {
        const ProvenanceRecord *record = &records[i]; size_t path_length = strlen(record->path);
        size_t symbol_length = strlen(record->symbol);
        *cursor++ = record->tag; *cursor++ = record->kind; *cursor++ = 0; *cursor++ = 0;
        put_u32(&cursor, (uint32_t)path_length); memcpy(cursor, record->path, path_length); cursor += path_length;
        put_u32(&cursor, (uint32_t)record->start); put_u32(&cursor, (uint32_t)record->end);
        put_u32(&cursor, (uint32_t)symbol_length); memcpy(cursor, record->symbol, symbol_length); cursor += symbol_length;
        put_u32(&cursor, (uint32_t)record->ordinal);
    }
    deallocate(records); *out_size = bytes; return data;
failed:
    deallocate(records); return NULL;
/* Old dense encoding intentionally removed: section records are canonical. */
/*
        size_t length = strlen(relative);
        if (length > UINT32_MAX || bytes > SIZE_MAX - 16 - length) return NULL;
        bytes += 16 + length;
    }
    uint8_t *data = allocate(bytes, 1);
    if (data == NULL) return NULL;
    uint8_t *cursor = data;
    memcpy(cursor, "P42P", 4); cursor += 4;
    put_u32(&cursor, 1); put_u32(&cursor, (uint32_t)conventions->failure_site_count);
    for (size_t i = 0; i < conventions->failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *site = &conventions->failure_sites[i];
        const char *relative = NULL;
        (void)package_relative(request->package_directory,
            ir->files[site->source.file].path, &relative);
        size_t length = strlen(relative);
        put_u32(&cursor, (uint32_t)length); memcpy(cursor, relative, length); cursor += length;
        put_u32(&cursor, (uint32_t)site->source.start);
        put_u32(&cursor, (uint32_t)site->source.end);
        put_u32(&cursor, (uint32_t)site->origin_kind);
    }
    *out_size = bytes;
    return data;
*/
}

typedef struct {
    BinaryenExpressionRef *items;
    size_t count, capacity;
} ScalarNodes;

static bool scalar_nodes_push(ScalarNodes *nodes, BinaryenExpressionRef item) {
    if (item == NULL) return false;
    if (nodes->count == nodes->capacity) {
        size_t next = nodes->capacity == 0 ? 16 : nodes->capacity * 2;
        if (next < nodes->capacity || next > SIZE_MAX / sizeof *nodes->items) return false;
        BinaryenExpressionRef *items = grow(nodes->items, nodes->capacity, next,
            sizeof *items);
        if (items == NULL) return false;
        nodes->items = items; nodes->capacity = next;
    }
    nodes->items[nodes->count++] = item;
    return true;
}

/* Every source is captured before any destination is assigned.  This is used
 * both for authenticated CFG edges and the isolated backend test hook. */
static bool scalar_parallel_assign(BinaryenModuleRef module, ScalarNodes *nodes,
    BinaryenExpressionRef *sources, const BinaryenIndex *destinations,
    size_t count, size_t scratch_base) {
    for (size_t i = 0; i < count; ++i)
        if (!scalar_nodes_push(nodes, BinaryenLocalSet(module,
                (BinaryenIndex)(scratch_base + i), sources[i]))) return false;
    for (size_t i = 0; i < count; ++i)
        if (!scalar_nodes_push(nodes, BinaryenLocalSet(module, destinations[i],
                BinaryenLocalGet(module, (BinaryenIndex)(scratch_base + i),
                    BinaryenTypeInt64())))) return false;
    return true;
}

typedef struct {
    const SolWasmScalarBuildRequest *request;
    BinaryenModuleRef module;
    const SolMirMaterializedImage *image;
    const SolMirRuntimeSignature *signature;
    const ScalarCallCatalogGraph *catalog;
    const ScalarContracts *requires;
    bool calls_enabled;
    size_t image_id, parameter_count;
    size_t value_base, temporary_base, local_base, temporary_init_base;
    size_t local_init_base, scratch_base, snapshot, budget, pc;
    size_t predicate_base, predicate_pc;
} ScalarFunction;

static bool recipe_scalar(const SolMirConcreteProgram *concrete,
    SolMirRecipeId recipe, bool terminal) {
    const SolMirRepresentation *representation = &concrete->representation;
    if (recipe >= representation->recipe_count) return false;
    const SolMirRecipe *item = &representation->recipes[recipe];
    switch (item->kind) {
        case SOL_MIR_RECIPE_INT64:
        case SOL_MIR_RECIPE_BOOL:
            return item->storage == SOL_MIR_STORAGE_SCALAR;
        case SOL_MIR_RECIPE_UNIT:
            return item->storage == SOL_MIR_STORAGE_NONE;
        case SOL_MIR_RECIPE_NEVER:
            return terminal;
        default:
            return false;
    }
}

static size_t local_index(const ScalarFunction *function,
    SolMirMaterializedLocalId local) {
    if (local < function->image->locals.offset
        || local - function->image->locals.offset >= function->image->locals.count)
        return SIZE_MAX;
    return function->local_base + local - function->image->locals.offset;
}

static size_t temporary_index(const ScalarFunction *function,
    SolMirMaterializedTemporaryId temporary) {
    if (temporary < function->image->temporaries.offset
        || temporary - function->image->temporaries.offset >= function->image->temporaries.count)
        return SIZE_MAX;
    return function->temporary_base + temporary - function->image->temporaries.offset;
}

static size_t value_index(const ScalarFunction *function, SolMirMaterializedValueId value) {
    if (value < function->image->values.offset
        || value - function->image->values.offset >= function->image->values.count)
        return SIZE_MAX;
    return function->value_base + value - function->image->values.offset;
}

static size_t temporary_init_index(const ScalarFunction *function,
    SolMirMaterializedTemporaryId temporary) {
    size_t index = temporary_index(function, temporary);
    return index == SIZE_MAX ? SIZE_MAX : function->temporary_init_base
        + index - function->temporary_base;
}

static size_t local_init_index(const ScalarFunction *function,
    SolMirMaterializedLocalId local) {
    size_t index = local_index(function, local);
    return index == SIZE_MAX ? SIZE_MAX : function->local_init_base + index - function->local_base;
}

static BinaryenExpressionRef i64_bool(BinaryenModuleRef module,
    BinaryenExpressionRef value) {
    return BinaryenUnary(module, BinaryenExtendUInt32(), value);
}

static BinaryenExpressionRef get_value(const ScalarFunction *function,
    SolMirMaterializedValueId value) {
    size_t index = value_index(function, value);
    return index == SIZE_MAX ? NULL : BinaryenLocalGet(function->module,
        (BinaryenIndex)index, BinaryenTypeInt64());
}

static const SolMirRuntimeSignature *signature_for(const SolMirRuntimeConventions *conventions,
    SolMirLinkageCallableId callable) {
    const SolMirRuntimeSignature *result = NULL;
    for (size_t i = 0; i < conventions->signature_count; ++i) {
        const SolMirRuntimeSignature *candidate = &conventions->signatures[i];
        if (candidate->origin == SOL_MIR_RUNTIME_SIGNATURE_INTERNAL
            && candidate->internal == callable) {
            if (result != NULL) return NULL;
            result = candidate;
        }
    }
    return result;
}

/* Keep the resource census and the emitter on one physical-local layout:
 * params, values, temporaries, P2 locals, their init flags, edge/call scratch,
 * predicate values and selector, and the image dispatch PC. */
static void scalar_local_scratch(const SolWasmScalarBuildRequest *request,
    const SolMirMaterializedImage *image, size_t image_id, const ScalarContracts *contracts,
    size_t *scratch, size_t *predicate_values) {
    const SolMirConcreteProgram *p = request->program->conventions->concrete;
    *scratch = request->program->conventions->call_count ? 1 : 0;
    *predicate_values = 0;
    for (size_t i = 0; i < image->blocks.count; ++i) {
        size_t params = p->materialization.blocks[image->blocks.offset + i].parameters.count;
        if (params > *scratch) *scratch = params;
    }
    for (size_t i = 0; !contracts->inout.present && i < contracts->count; ++i) {
        const ScalarRequires *phase = &contracts->entries[i];
        if (phase->image != image_id || phase->predicate_inline) continue;
        size_t values = p->operations.predicate_bodies[phase->body].values.count;
        if (values > *predicate_values) *predicate_values = values;
        if (phase->predicate_scratch > *scratch) *scratch = phase->predicate_scratch;
    }
}

static bool scalar_function_local_count(const SolWasmScalarBuildRequest *request,
    size_t callable, const SolMirRuntimeSignature *signature, const ScalarContracts *requires,
    size_t *count) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    if (callable >= concrete->linkage.callable_count || signature == NULL
        || concrete->linkage.callables[callable].instance >= m->image_count) return false;
    size_t image_id = concrete->linkage.callables[callable].instance;
    const SolMirMaterializedImage *image = &m->images[image_id];
    size_t scratch, predicate_values;
    scalar_local_scratch(request, image, image_id, requires, &scratch, &predicate_values);
    size_t total = signature->slots.count;
    if (requires->recursion.present && !scalar_add(total, 1, &total)) return false;
    return scalar_add(total, image->values.count, &total)
        && scalar_add(total, image->temporaries.count, &total)
        && scalar_add(total, image->locals.count, &total)
        && scalar_add(total, image->temporaries.count, &total)
        && scalar_add(total, image->locals.count, &total)
        && scalar_add(total, scratch, &total)
        && scalar_add(total, predicate_values, &total)
        && scalar_add(total, predicate_values ? 1 : 0, &total)
        && scalar_add(total, scalar_snapshot_for_image(requires, image_id) != NULL ? 1 : 0, &total)
        && scalar_add(total, requires->max_steps ? 1 : 0, &total)
        && scalar_add(total, 1, &total) && total <= UINT32_MAX
        && ((*count = total), true);
}

static bool infallible_opcode(const SolMirOperationArithmeticPlan *plan) {
    if (plan->failures != SOL_MIR_OPERATION_FAILURE_NONE || plan->compound) return false;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_BOOL_NOT:
        case SOL_MIR_OPERATION_I64_LT:
        case SOL_MIR_OPERATION_I64_LE:
        case SOL_MIR_OPERATION_I64_GT:
        case SOL_MIR_OPERATION_I64_GE:
        case SOL_MIR_OPERATION_BOOL_AND:
        case SOL_MIR_OPERATION_BOOL_OR:
        case SOL_MIR_OPERATION_VALUE_EQ:
        case SOL_MIR_OPERATION_VALUE_NE:
            return true;
        default:
            return false;
    }
}

static unsigned scalar_opcode_failures(SolMirOperationOpcode opcode) {
    switch (opcode) {
        case SOL_MIR_OPERATION_I64_NEG: case SOL_MIR_OPERATION_I64_ADD:
        case SOL_MIR_OPERATION_I64_SUB: case SOL_MIR_OPERATION_I64_MUL:
            return SOL_MIR_OPERATION_FAILURE_OVERFLOW;
        case SOL_MIR_OPERATION_I64_DIV: case SOL_MIR_OPERATION_I64_REM:
            return SOL_MIR_OPERATION_FAILURE_OVERFLOW
                | SOL_MIR_OPERATION_FAILURE_DIVISION_BY_ZERO;
        default: return SOL_MIR_OPERATION_FAILURE_NONE;
    }
}

static uint32_t scalar_failure_mask(unsigned failures) {
    uint32_t mask = 0;
    if ((failures & SOL_MIR_OPERATION_FAILURE_OVERFLOW) != 0)
        mask |= UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_INTEGER_OVERFLOW - 1);
    if ((failures & SOL_MIR_OPERATION_FAILURE_DIVISION_BY_ZERO) != 0)
        mask |= UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_DIVISION_BY_ZERO - 1);
    return mask;
}

static bool scalar_checked_opcode(const SolMirOperationArithmeticPlan *plan) {
    return scalar_opcode_failures(plan->opcode) != SOL_MIR_OPERATION_FAILURE_NONE
        && plan->failures == scalar_opcode_failures(plan->opcode);
}

static const SolMirOperationArithmeticPlan *arithmetic_for_instruction(
    const SolWasmScalarBuildRequest *request, size_t instruction) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirConcreteProgram *concrete = owner->conventions->concrete;
    if (instruction >= owner->image_instruction_count
        || instruction >= concrete->materialization.instruction_count) return NULL;
    const SolMirRuntimeLoweredImageInstruction *lowered = &owner->image_instructions[instruction];
    if (lowered->plan >= owner->semantic_plan_count) return NULL;
    const SolMirRuntimeLoweredSemanticPlan *semantic = &owner->semantic_plans[lowered->plan];
    if (semantic->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || semantic->arena != SOL_MIR_RUNTIME_LOWERED_SEMANTIC_ARITHMETIC
        || semantic->plan >= concrete->operations.arithmetic_count) return NULL;
    const SolMirOperationArithmeticPlan *plan = &concrete->operations.arithmetic[semantic->plan];
    const SolMirMaterializedInstruction *item = &concrete->materialization.instructions[instruction];
    return plan->image == lowered->image && plan->instruction == instruction
        && plan->result == item->result ? plan : NULL;
}

static bool scalar_cleanup_action(const SolWasmScalarBuildRequest *request,
    const SolMirRuntimeCleanupAction *action) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    if ((action->flags & ~((unsigned)SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY
            | SOL_MIR_RUNTIME_CLEANUP_ACTION_FAILURE_ONLY
            | SOL_MIR_RUNTIME_CLEANUP_ACTION_GUARDED)) != 0) return false;
    switch (action->kind) {
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY:
            return action->target < concrete->materialization.temporary_count
                && scalar_recipe(concrete,
                    concrete->materialization.temporaries[action->target].type, false);
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE:
            return whole_scalar_place(concrete, action->target);
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PARAMETER:
            return action->target < concrete->materialization.local_count
                && scalar_recipe(concrete,
                    concrete->materialization.locals[action->target].type, false);
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_SCOPE:
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_REGION:
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE:
            return true;
        default: return false;
    }
}

/* The P3.6 validator authenticates the entire owner first.  Rejoin the
 * selected event and ordered slices here so that the special discharge and
 * terminal execution are anchored to the very same lowered rows. */
static bool scalar_panic_cleanup_rows(const SolWasmScalarBuildRequest *request, size_t event_id) {
    const SolMirRuntimeLoweredProgram *o = request->program;
    const SolMirRuntimeCleanup *q = o->cleanup;
    if (event_id >= q->event_count || event_id >= o->cleanup_failure_count) return false;
    const SolMirRuntimeCleanupEvent *e = &q->events[event_id];
    const SolMirRuntimeLoweredCleanupFailure *er = &o->cleanup_failures[event_id];
    if (er->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || er->kind != SOL_MIR_RUNTIME_LOWERED_CLEANUP_EVENT
        || er->record != event_id || er->event != event_id || er->event_kind != e->kind
        || er->origin != e->origin || er->phase != e->phase || er->owner != e->owner
        || er->block != e->block || er->operation != e->operation || er->semantic_site != e->semantic_site
        || er->producer != e->producer || er->inherited_failure_site != e->inherited_failure_site
        || er->supplemental_site != e->supplemental_site
        || er->actions.offset != e->actions.offset || er->actions.count != e->actions.count
        || er->transitions.offset != e->transitions.offset || er->transitions.count != e->transitions.count
        || er->captures_failure_detail != e->captures_failure_detail
        || er->capture_detail_kind != e->capture_detail_kind
        || e->transitions.offset > q->transition_count
        || e->transitions.count > q->transition_count - e->transitions.offset) return false;
    size_t transition_base;
    if (!scalar_add(q->event_count, q->action_count, &transition_base)) return false;
    for (size_t i = 0; i < e->transitions.count; ++i) {
        size_t id = e->transitions.offset + i, index;
        if (!scalar_add(transition_base, id, &index) || index >= o->cleanup_failure_count) return false;
        const SolMirRuntimeCleanupTransition *t = &q->transitions[id];
        const SolMirRuntimeLoweredCleanupFailure *tr = &o->cleanup_failures[index];
        if (tr->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
            || tr->kind != SOL_MIR_RUNTIME_LOWERED_CLEANUP_TRANSITION || tr->record != id
            || tr->transition != id || tr->event != event_id || tr->outcome != t->outcome
            || tr->edge_role != t->edge_role || tr->failure_source != t->failure_source
            || tr->failure_site != t->failure_site || tr->failure_mask != t->failure_mask
            || tr->continuation != t->continuation || tr->source_edge != t->source_edge
            || tr->destination != t->destination || tr->primary_failure_wins != t->primary_failure_wins
            || tr->actions.offset != t->actions.offset || tr->actions.count != t->actions.count
            || t->actions.offset > q->action_count
            || t->actions.count > q->action_count - t->actions.offset) return false;
        for (size_t j = 0; j < t->actions.count; ++j) {
            size_t aid = t->actions.offset + j, ai;
            if (!scalar_add(q->event_count, aid, &ai) || ai >= o->cleanup_failure_count) return false;
            const SolMirRuntimeCleanupAction *a = &q->actions[aid];
            const SolMirRuntimeLoweredCleanupFailure *ar = &o->cleanup_failures[ai];
            if (ar->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
                || ar->kind != SOL_MIR_RUNTIME_LOWERED_CLEANUP_ACTION || ar->record != aid
                || ar->action != aid || ar->action_kind != a->kind || ar->action_flags != a->flags
                || ar->target != a->target || ar->recipe != a->recipe || ar->drop_path != a->drop_path)
                return false;
        }
    }
    return true;
}

static bool scalar_source_span(const SolIr *ir, SolMirRuntimeSource source, SolSpan span) {
    if (source.file >= ir->file_count) return false;
    const SolIrSourceFile *file = &ir->files[source.file];
    return span.start >= file->aggregate_start && span.end <= file->aggregate_end
        && span.end >= span.start && source.start == span.start - file->aggregate_start
        && source.end == span.end - file->aggregate_start;
}

static bool scalar_panic_allocation_route(const SolWasmScalarBuildRequest *request,
    const ScalarPanicLiteral *panic) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[panic->instruction];
    if (row->cleanup_event >= cleanup->event_count
        || !scalar_panic_cleanup_rows(request, row->cleanup_event)) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    uint32_t mask = (UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_ALLOCATION_FAILED - 1))
        | (UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_ALLOCATION_LIMIT - 1));
    if (event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
        || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_IMPLICIT
        || event->owner != panic->image || event->block != panic->block
        || event->operation != panic->instruction || event->semantic_site != SOL_MIR_RUNTIME_NONE
        || event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_SUPPLEMENTAL_ALLOCATION
        || event->supplemental_site >= cleanup->supplemental_site_count
        || event->inherited_failure_site != SOL_MIR_RUNTIME_NONE
        || !event->captures_failure_detail
        || event->capture_detail_kind != SOL_MIR_RUNTIME_FAILURE_DETAIL_NONE
        || event->transitions.count != 2
        || event->transitions.offset > cleanup->transition_count
        || event->transitions.count > cleanup->transition_count - event->transitions.offset)
        return false;
    const SolMirRuntimeCleanupSupplementalSite *site = &cleanup->supplemental_sites[event->supplemental_site];
    const SolMirConcreteProgram *p = owner->conventions->concrete;
    if (!scalar_source_span(p->program.ir, event->source,
            p->materialization.instructions[panic->instruction].span)
        || site->event != row->cleanup_event || site->allowed_codes != mask
        || site->source.file != event->source.file || site->source.start != event->source.start
        || site->source.end != event->source.end) return false;
    size_t supplemental_row;
    if (!scalar_add(cleanup->event_count, cleanup->action_count, &supplemental_row)
        || !scalar_add(supplemental_row, cleanup->transition_count, &supplemental_row)
        || !scalar_add(supplemental_row, event->supplemental_site, &supplemental_row)
        || supplemental_row >= owner->cleanup_failure_count) return false;
    const SolMirRuntimeLoweredCleanupFailure *sr = &owner->cleanup_failures[supplemental_row];
    if (sr->state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || sr->kind != SOL_MIR_RUNTIME_LOWERED_CLEANUP_SUPPLEMENTAL_SITE
        || sr->record != event->supplemental_site || sr->event != row->cleanup_event
        || sr->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_SUPPLEMENTAL_P33
        || sr->failure_site != event->supplemental_site || sr->failure_mask != mask) return false;
    size_t normal = 0, failure = 0;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[event->transitions.offset + i];
        if (t->event != row->cleanup_event || t->continuation != SOL_MIR_RUNTIME_NONE
            || t->source_edge != SOL_MIR_RUNTIME_NONE || t->destination != SOL_MIR_RUNTIME_NONE
            || !t->primary_failure_wins
            || t->actions.offset > cleanup->action_count
            || t->actions.count > cleanup->action_count - t->actions.offset) return false;
        if (t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL) {
            if (++normal != 1 || t->actions.count != 0
                || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_GOTO
                || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_NONE
                || t->failure_site != SOL_MIR_RUNTIME_NONE || t->failure_mask != 0) return false;
        } else if (t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) {
            if (++failure != 1 || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_SUPPLEMENTAL_P33
                || t->failure_site != event->supplemental_site || t->failure_mask != mask
                || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
                || t->actions.count == 0) return false;
            for (size_t j = 0; j < t->actions.count; ++j) {
                const SolMirRuntimeCleanupAction *a = &cleanup->actions[t->actions.offset + j];
                if (!scalar_cleanup_action(request, a)) return false;
                if (a->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE) {
                    if (j + 1 != t->actions.count || a->target != event->supplemental_site
                        || a->flags != SOL_MIR_RUNTIME_CLEANUP_ACTION_FAILURE_ONLY
                        || a->recipe != SOL_MIR_RECIPE_NONE || a->drop_path != SOL_MIR_RUNTIME_NONE)
                        return false;
                } else if (j + 1 == t->actions.count) return false;
            }
        } else return false;
    }
    return normal == 1 && failure == 1;
}

static bool scalar_panic_step(const SolWasmScalarBuildRequest *request, size_t image,
    size_t block, size_t operation, size_t event_id, size_t site_id, bool terminal) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeCleanup *q = owner->cleanup;
    const SolMirRuntimeConventions *c = owner->conventions;
    if (event_id >= q->event_count || site_id >= c->failure_site_count
        || !scalar_panic_cleanup_rows(request, event_id)) return false;
    const SolMirRuntimeCleanupEvent *e = &q->events[event_id];
    const SolMirRuntimeFailureSite *s = &c->failure_sites[site_id];
    if (e->kind != (terminal ? SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
            : SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION)
        || e->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_PRE_STEP
        || e->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_IMPLICIT
        || e->owner != image || e->block != block || e->operation != operation
        || e->semantic_site != SOL_MIR_RUNTIME_NONE || e->supplemental_site != SOL_MIR_RUNTIME_NONE
        || e->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_STEP_METER
        || !e->captures_failure_detail || e->capture_detail_kind != SOL_MIR_RUNTIME_FAILURE_DETAIL_NONE
        || e->inherited_failure_site != site_id
        || s->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
        || s->owner != image || s->block != block || s->instruction != operation
        || e->source.file != s->source.file || e->source.start != s->source.start
        || e->source.end != s->source.end
        || s->allowed_codes != (UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_STEP_LIMIT - 1))
        || scalar_provenance_failure_site(s) || e->transitions.count != 2
        || e->transitions.offset > q->transition_count
        || e->transitions.count > q->transition_count - e->transitions.offset) return false;
    const SolMirRuntimeCleanupTransition *ready = &q->transitions[e->transitions.offset];
    const SolMirRuntimeCleanupTransition *failure = &q->transitions[e->transitions.offset + 1];
    return ready->event == event_id && ready->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
        && ready->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_PRE_OPERATION_READY
        && ready->actions.count == 0 && ready->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_NONE
        && ready->failure_site == SOL_MIR_RUNTIME_NONE && ready->failure_mask == 0
        && failure->event == event_id && failure->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
        && failure->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_STEP_FAILURE
        && failure->failure_source == SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_INHERITED_P31
        && failure->failure_site == site_id
        && failure->failure_mask == (UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_STEP_LIMIT - 1))
        && ready->continuation == SOL_MIR_RUNTIME_NONE && failure->continuation == SOL_MIR_RUNTIME_NONE
        && ready->primary_failure_wins && failure->primary_failure_wins;
}

/* Metering is restricted to the authenticated, pure one-loop entry profile.
 * The whole owner is validated before this check, then every charged operation
 * is joined to its P3.6 pre-step event and ordered failure actions. */
static bool scalar_metered_profile(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *requires) {
    const SolMirRuntimeLoweredProgram *o = request->program;
    const SolMirRuntimeConventions *c = o->conventions;
    const SolMirConcreteProgram *p = c->concrete;
    const SolMirMaterialization *m = &p->materialization;
    const SolIr *ir = p->program.ir;
    if (c->entry_count != 1 || c->call_count || o->call_count
        || p->linkage.callable_count != 1 || m->image_count != 1 || m->loop_count != 1
        || requires->count || requires->guard.present || requires->panics.count
        || requires->inout.present || p->operations.predicate_body_count
        || c->entries[0].signature >= c->signature_count
        || c->entries[0].callable >= p->linkage.callable_count) return false;
    const SolMirRuntimeSignature *sig = &c->signatures[c->entries[0].signature];
    if (sig->slots.count != 1 || !sol_mir_runtime_signature_is_owned_i64_scalars(c, sig)
        || sig->result_class != SOL_MIR_RUNTIME_RESULT_VALUE
        || sig->result >= p->representation.recipe_count
        || p->representation.recipes[sig->result].kind != SOL_MIR_RECIPE_INT64)
        return false;
    size_t image = p->linkage.callables[c->entries[0].callable].instance;
    if (image >= m->image_count || m->images[image].source_callable >= ir->callable_count)
        return false;
    const SolIrCallable *fn = &ir->callables[m->images[image].source_callable];
    if (fn->effects.count || fn->effect_parameter != SOL_IR_NONE
        || fn->body >= ir->expression_count) return false;
    const SolMirMaterializedLoop *loop = &m->loops[0];
    if (m->images[image].loops.count != 1 || m->images[image].loops.offset != 0
        || loop->parent != SOL_MIR_MATERIALIZED_NONE || loop->source_statement >= ir->statement_count
        || loop->preheader >= m->block_count || loop->header >= m->block_count
        || loop->condition >= m->block_count || loop->body >= m->block_count
        || loop->backedge >= m->block_count || loop->exit >= m->block_count) return false;
    const SolIrStatement *statement = &ir->statements[loop->source_statement];
    if (statement->kind != SOL_IR_STATEMENT_WHILE || statement->loop_obligations.count != 2
        || statement->loop_obligations.offset > ir->loop_obligation_count
        || statement->loop_obligations.count > ir->loop_obligation_count - statement->loop_obligations.offset
        || loop->source_obligations.offset != statement->loop_obligations.offset
        || loop->source_obligations.count != statement->loop_obligations.count) return false;
    for (size_t i = 0; i < 2; ++i) {
        const SolIrLoopObligation *ob = &ir->loop_obligations[statement->loop_obligations.offset + i];
        if (ob->loop_statement != loop->source_statement
            || ob->callable != m->images[image].source_callable
            || ob->kind != (i == 0 ? SOL_LOOP_OBLIGATION_DECREASES_NONNEGATIVE
                                    : SOL_LOOP_OBLIGATION_DECREASES_STRICT)) return false;
    }
    for (size_t b = 0; b < m->block_count; ++b) {
        const SolMirMaterializedBlock *block = &m->blocks[b];
        for (size_t i = 0; i < block->instructions.count; ++i) {
            size_t id = block->instructions.offset + i;
            const SolMirRuntimeLoweredImageInstruction *row = &o->image_instructions[id];
            if (!scalar_panic_step(request, image, b, id, row->step_cleanup_event,
                    row->step_failure_site, false)) return false;
            const SolMirRuntimeCleanupEvent *event = &o->cleanup->events[row->step_cleanup_event];
            const SolMirRuntimeCleanupTransition *failure = &o->cleanup->transitions[event->transitions.offset + 1];
            for (size_t j = 0; j < failure->actions.count; ++j)
                if (!scalar_cleanup_action(request, &o->cleanup->actions[failure->actions.offset + j]))
                    return false;
        }
        const SolMirRuntimeLoweredImageTerminator *row = &o->image_terminators[b];
        if (!scalar_panic_step(request, image, b, SOL_MIR_RUNTIME_NONE, row->step_cleanup_event,
                row->step_failure_site, true)) return false;
        const SolMirRuntimeCleanupEvent *event = &o->cleanup->events[row->step_cleanup_event];
        const SolMirRuntimeCleanupTransition *failure = &o->cleanup->transitions[event->transitions.offset + 1];
        for (size_t j = 0; j < failure->actions.count; ++j)
            if (!scalar_cleanup_action(request, &o->cleanup->actions[failure->actions.offset + j]))
                return false;
    }
    return true;
}

static bool scalar_panic_steps(const SolWasmScalarBuildRequest *request,
    const ScalarPanicLiteral *p) {
    const SolMirRuntimeLoweredProgram *o = request->program;
    const SolMirConcreteProgram *concrete = o->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    const SolMirRuntimeLoweredImageInstruction *literal = &o->image_instructions[p->instruction];
    const SolMirRuntimeLoweredImageTerminator *term = &o->image_terminators[p->block];
    return scalar_panic_step(request, p->image, p->block, p->instruction,
            literal->step_cleanup_event, literal->step_failure_site, false)
        && scalar_panic_step(request, p->image, p->block, SOL_MIR_RUNTIME_NONE,
            term->step_cleanup_event, term->step_failure_site, true)
        && scalar_source_span(concrete->program.ir,
            o->conventions->failure_sites[literal->step_failure_site].source,
            m->instructions[p->instruction].span)
        && scalar_source_span(concrete->program.ir,
            o->conventions->failure_sites[term->step_failure_site].source,
            m->blocks[p->block].terminator.span);
}

static const SolMirRuntimeCleanupTransition *scalar_explicit_failure_route(
    const SolWasmScalarBuildRequest *request, size_t image, size_t block, size_t statement,
    const ScalarPanicLiteral *panic) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *c = owner->conventions;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolIr *ir = c->concrete->program.ir;
    bool is_panic = panic != NULL;
    uint32_t mask = UINT32_C(1) << ((is_panic ? SOL_MIR_RUNTIME_FAILURE_PANIC
        : SOL_MIR_RUNTIME_FAILURE_REACHED_UNREACHABLE) - 1);
    if (block >= owner->image_terminator_count || statement >= ir->statement_count) return NULL;
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[block];
    if (row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->image != image
        || row->block != block || row->kind != (is_panic
            ? SOL_MIR_TERM_PANIC : SOL_MIR_TERM_UNREACHABLE)
        || row->cleanup_event >= cleanup->event_count || row->failure_site >= c->failure_site_count)
        return NULL;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    const SolMirRuntimeFailureSite *site = &c->failure_sites[row->failure_site];
    if (!scalar_source_span(ir, site->source, ir->statements[statement].span)
        || event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
        || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || event->owner != image || event->block != block
        || event->operation != SOL_MIR_RUNTIME_NONE || event->semantic_site != SOL_MIR_RUNTIME_NONE
        || event->producer != (is_panic ? SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_PANIC
            : SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_UNREACHABLE)
        || event->inherited_failure_site != row->failure_site || event->supplemental_site != SOL_MIR_RUNTIME_NONE
        || !event->captures_failure_detail || event->capture_detail_kind != (is_panic
            ? SOL_MIR_RUNTIME_FAILURE_DETAIL_PANIC_TEXT : SOL_MIR_RUNTIME_FAILURE_DETAIL_NONE)
        || site->origin_kind != (is_panic ? SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_PANIC
            : SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_UNREACHABLE)
        || site->owner != image || site->block != block
        || site->instruction != SOL_MIR_RUNTIME_NONE || site->allowed_codes != mask
        || event->source.file != site->source.file || event->source.start != site->source.start
        || event->source.end != site->source.end || event->transitions.count != 1
        || event->transitions.offset >= cleanup->transition_count) return NULL;
    const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[event->transitions.offset];
    if (t->event != row->cleanup_event || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
        || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
        || t->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_INHERITED_P31
        || t->failure_site != row->failure_site || t->failure_mask != mask || !t->primary_failure_wins
        || t->continuation != SOL_MIR_RUNTIME_NONE || t->source_edge != SOL_MIR_RUNTIME_NONE
        || t->destination != SOL_MIR_RUNTIME_NONE || t->actions.count == 0
        || t->actions.offset > cleanup->action_count
        || t->actions.count > cleanup->action_count - t->actions.offset) return NULL;
    for (size_t i = 0; i < t->actions.count; ++i) {
        const SolMirRuntimeCleanupAction *action = &cleanup->actions[t->actions.offset + i];
        if (!scalar_cleanup_action(request, action)) return NULL;
        if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE) {
            if (i + 1 != t->actions.count || action->flags != SOL_MIR_RUNTIME_CLEANUP_ACTION_FAILURE_ONLY
                || action->target != row->failure_site || action->recipe != SOL_MIR_RECIPE_NONE
                || action->drop_path != SOL_MIR_RUNTIME_NONE) return NULL;
        } else if (i + 1 == t->actions.count) return NULL;
    }
    if (is_panic) {
        if (!scalar_panic_cleanup_rows(request, row->cleanup_event)) return NULL;
        SolMirRuntimeFailureRecord record = {SOL_MIR_RUNTIME_FAILURE_PANIC, site->source,
            SOL_MIR_RUNTIME_FAILURE_DETAIL_PANIC_TEXT, panic->bytes, panic->length};
        SolMirRuntimeCleanupDetail detail;
        if (!sol_mir_runtime_cleanup_capture_detail(cleanup, row->cleanup_event,
                SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE, &record, &detail)
            || detail.length != panic->length || memcmp(detail.bytes, panic->bytes, panic->length)
            || detail.bytes[panic->length] != '\0') return NULL;
    }
    return t;
}

static const SolMirRuntimeCleanupTransition *scalar_guard_route(
    const SolWasmScalarBuildRequest *request, const ScalarGuard *guard) {
    return guard->present ? scalar_explicit_failure_route(request,
        guard->image, guard->block, guard->statement, NULL) : NULL;
}

static bool scalar_panic_effects(const SolMirMaterialization *m,
    const SolMirMaterializedImage *image, bool *has_panic) {
    if (image->effects >= m->effect_row_count) return false;
    const SolMirPlanSlice atoms = m->effect_rows[image->effects].atoms;
    *has_panic = atoms.count != 0;
    if (!*has_panic) return true;
    if (atoms.count != 1 || atoms.offset >= m->effect_row_atom_count
        || m->effect_row_atoms[atoms.offset] >= m->effect_atom_count) return false;
    const SolMirMaterializedEffectAtom *atom = &m->effect_atoms[m->effect_row_atoms[atoms.offset]];
    return atom->authority == SOL_MIR_PLAN_EFFECT_AUTHORITY_NONE && atom->name.count == 5
        && atom->name.offset <= m->effect_name_count
        && atom->name.count <= m->effect_name_count - atom->name.offset
        && memcmp(m->effect_names + atom->name.offset, "panic", 5) == 0;
}

static bool scalar_panic_site(const SolWasmScalarBuildRequest *request,
    size_t image_id, size_t block_id, ScalarPanicLiteral *site) {
    const SolMirRuntimeLoweredProgram *o = request->program;
    const SolMirConcreteProgram *p = o->conventions->concrete;
    const SolMirMaterialization *m = &p->materialization;
    const SolIr *ir = p->program.ir;
    const SolMirMaterializedImage *image = &m->images[image_id];
    const SolMirMaterializedBlock *block = &m->blocks[block_id];
    const SolMirMaterializedTerminator *term = &block->terminator;
    if (image->source_callable >= ir->callable_count
        || term->value >= m->value_count || term->value < image->values.offset
        || term->value - image->values.offset >= image->values.count
        || block->source_block >= image->topology.block_count
        || image->topology.callable != image->source_callable) return false;
    const SolMirTerminator *source = &image->topology.blocks[block->source_block].terminator;
    if (source->kind != SOL_MIR_TERM_PANIC || source->as.value != term->value - image->values.offset
        || source->span.start != term->span.start || source->span.end != term->span.end) return false;

    const SolMirMaterializedValue *value = &m->values[term->value];
    if (value->kind != SOL_MIR_VALUE_INSTRUCTION || value->block != block_id
        || value->instruction >= m->instruction_count
        || value->instruction < block->instructions.offset
        || value->instruction - block->instructions.offset >= block->instructions.count
        || value->source_expression >= ir->expression_count) return false;
    const SolMirMaterializedInstruction *in = &m->instructions[value->instruction];
    const SolIrExpression *literal = &ir->expressions[value->source_expression];
    if (in->kind != SOL_MIR_INST_CONST_TEXT || in->block != block_id
        || in->result != term->value || in->type != value->type
        || in->source_expression != value->source_expression
        || literal->kind != SOL_IR_EXPR_STRING || literal->as.string == NULL
        || literal->type >= ir->type_count || ir->types[literal->type].kind != SOL_IR_TYPE_TEXT
        || literal->span.start < term->span.start || literal->span.end > term->span.end
        || literal->span.end < literal->span.start
        || in->span.start != literal->span.start || in->span.end != literal->span.end
        || value->span.start != literal->span.start || value->span.end != literal->span.end
        || in->text.count > SOL_MIR_RUNTIME_HOST_DETAIL_MAX
        || in->text.offset >= m->literal_byte_count
        || in->text.count >= m->literal_byte_count - in->text.offset) return false;

    /* P2 retains the statement span and value, not a panic statement ID.
     * Join them to the typed statement without recognizing its surroundings. */
    size_t statement = SOL_IR_NONE;
    for (size_t i = 0; i < ir->statement_count; ++i) {
        const SolIrStatement *s = &ir->statements[i];
        if (s->kind != SOL_IR_STATEMENT_PANIC || s->expression != value->source_expression
            || s->span.start != term->span.start || s->span.end != term->span.end) continue;
        if (statement != SOL_IR_NONE) return false;
        statement = i;
    }
    const char *bytes = m->literal_bytes + in->text.offset;
    if (statement == SOL_IR_NONE || bytes[in->text.count] != '\0'
        || strlen(literal->as.string) != in->text.count
        || memcmp(bytes, literal->as.string, in->text.count) != 0) return false;
    *site = (ScalarPanicLiteral){.image = image_id, .block = block_id,
        .instruction = value->instruction, .value = term->value,
        .bytes = (const uint8_t *)bytes, .length = in->text.count};
    site->failure = scalar_explicit_failure_route(request, image_id, block_id, statement, site);
    return site->failure && scalar_panic_recipe(request, site)
        && scalar_panic_allocation_route(request, site) && scalar_panic_steps(request, site);
}

static bool scalar_panic_sites(const SolWasmScalarBuildRequest *request, ScalarContracts *requires) {
    const SolMirRuntimeLoweredProgram *o = request->program;
    const SolMirConcreteProgram *p = o->conventions->concrete;
    const SolMirMaterialization *m = &p->materialization;
    size_t count = 0;
    for (size_t b = 0; b < m->block_count; ++b)
        count += m->blocks[b].terminator.kind == SOL_MIR_TERM_PANIC;
    if (!count) return o->import_count == 0;
    if (requires->count || requires->guard.present || requires->inout.present
        || p->operations.snapshot_count || o->host_grant_count) return false;
    requires->panics.sites = allocate(count, sizeof *requires->panics.sites);
    if (!requires->panics.sites) return false;
    size_t longest = 0;
    for (size_t i = 0; i < m->image_count; ++i) {
        const SolMirMaterializedImage *image = &m->images[i];
        bool has_panic;
        if (!scalar_panic_effects(m, image, &has_panic)) return false;
        for (size_t n = 0; n < image->blocks.count; ++n) {
            size_t b = image->blocks.offset + n;
            if (m->blocks[b].terminator.kind != SOL_MIR_TERM_PANIC) continue;
            if (!has_panic || requires->panics.count == count) return false;
            ScalarPanicLiteral *site = &requires->panics.sites[requires->panics.count];
            if (!scalar_panic_site(request, i, b, site)
                || (requires->panics.count && (site - 1)->block >= b)) return false;
            ++requires->panics.count;
            if (site->length > longest) longest = site->length;
        }
    }
    /* Keep the old singleton offset and 192-byte window, even though the
     * bytes before that window are no longer used as a template. */
    requires->panics.detail_offset = 9 + longest;
    return requires->panics.count == count;
}

/* A snapshot drop is admitted only by an actual terminal or arithmetic-failure
 * transition belonging to the descriptor, never by the generic action list. */
static bool scalar_snapshot_transition(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *contracts, const ScalarRequires *snapshot,
    size_t event_id, size_t transition_id, bool *expected) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolMirMaterialization *m = &owner->conventions->concrete->materialization;
    *expected = false;
    if (!snapshot || event_id >= cleanup->event_count || transition_id >= cleanup->transition_count)
        return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[event_id];
    const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[transition_id];
    if (t->event != event_id || transition_id < event->transitions.offset
        || transition_id - event->transitions.offset >= event->transitions.count) return false;
    if (event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->owner != snapshot->image) return true;
    if (event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
        && t->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) {
        if (event->operation >= owner->image_instruction_count
            || owner->image_instructions[event->operation].cleanup_event != event_id
            || owner->image_instructions[event->operation].image != snapshot->image
            || owner->image_instructions[event->operation].block != event->block
            || t->continuation != SOL_MIR_RUNTIME_NONE) return false;
        *expected = true;
    } else if (event->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR) {
        if (event->block >= m->block_count || event->block >= owner->image_terminator_count)
            return false;
        SolMirTerminatorKind kind = m->blocks[event->block].terminator.kind;
        if (kind != SOL_MIR_TERM_RETURN && kind != SOL_MIR_TERM_CONTRACT_VIOLATION
            && kind != SOL_MIR_TERM_RESUME_FAILURE) return true;
        const ScalarRequires *terminal = scalar_contract_at(contracts, snapshot->image,
            event->block, kind);
        if (kind != SOL_MIR_TERM_RETURN && terminal && !terminal->is_ensures) {
            if (owner->image_terminators[event->block].cleanup_event != event_id
                || owner->image_terminators[event->block].image != snapshot->image
                || event->transitions.count != 1 || t->continuation != SOL_MIR_RUNTIME_NONE
                || t->source_edge != SOL_MIR_RUNTIME_NONE || t->destination != SOL_MIR_RUNTIME_NONE
                || !t->primary_failure_wins || t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE)
                return false;
            return true;
        }
        size_t final = snapshot->satisfied->destination;
        if ((kind == SOL_MIR_TERM_RETURN && event->block != final)
            || (kind == SOL_MIR_TERM_CONTRACT_VIOLATION && event->block != snapshot->violation_block)
            || (kind == SOL_MIR_TERM_RESUME_FAILURE && event->block != snapshot->failure_block)
            || owner->image_terminators[event->block].cleanup_event != event_id
            || owner->image_terminators[event->block].image != snapshot->image
            || event->transitions.count != 1 || t->continuation != SOL_MIR_RUNTIME_NONE
            || t->source_edge != SOL_MIR_RUNTIME_NONE || t->destination != SOL_MIR_RUNTIME_NONE
            || !t->primary_failure_wins
            || (kind == SOL_MIR_TERM_RETURN
                ? (t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_EXIT
                    || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_RETURN)
                : (t->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                    || t->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE)))
            return false;
        *expected = true;
    }
    return true;
}

static bool scalar_snapshot_drop(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *requires, size_t id) {
    const SolMirRuntimeCleanup *cleanup = request->program->cleanup;
    if (id >= cleanup->action_count) return false;
    const SolMirRuntimeCleanupAction *action = &cleanup->actions[id];
    if (action->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT
        || action->flags != 0 || action->drop_path != SOL_MIR_RUNTIME_NONE) return false;
    size_t matches = 0;
    for (size_t i = 0; i < requires->count; ++i) {
        const ScalarRequires *snapshot = &requires->entries[i];
        if (!snapshot->has_snapshot || action->target != snapshot->snapshot_plan
            || action->recipe != snapshot->snapshot_recipe) continue;
        for (size_t q = 0; q < cleanup->transition_count; ++q) {
            const SolMirRuntimeCleanupTransition *t = &cleanup->transitions[q];
            if (id < t->actions.offset || id - t->actions.offset >= t->actions.count) continue;
            bool expected;
            if (!scalar_snapshot_transition(request, requires, snapshot, t->event, q, &expected)
                || !expected || t->event >= cleanup->event_count) return false;
            const SolMirRuntimeCleanupEvent *event = &cleanup->events[t->event];
            if (id < event->actions.offset || id - event->actions.offset >= event->actions.count)
                return false;
            ++matches;
        }
    }
    return matches == 1;
}

static bool scalar_failure_route(const SolWasmScalarBuildRequest *request,
    size_t instruction, const SolMirOperationArithmeticPlan *plan, const ScalarContracts *requires) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolMirRuntimeConventions *conventions = owner->conventions;
    const SolMirMaterialization *m = &conventions->concrete->materialization;
    if (instruction >= owner->image_instruction_count || instruction >= m->instruction_count)
        return false;
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[instruction];
    uint32_t allowed = scalar_failure_mask(plan->failures);
    if (allowed == 0 || row->cleanup_event >= cleanup->event_count
        || row->failure_site >= conventions->failure_site_count) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    const SolMirRuntimeFailureSite *site = &conventions->failure_sites[row->failure_site];
    if (event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION
        || event->owner != row->image || event->block != row->block
        || event->operation != instruction || !event->captures_failure_detail
        || event->capture_detail_kind != SOL_MIR_RUNTIME_FAILURE_DETAIL_NONE
        || event->inherited_failure_site != row->failure_site
        || site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_ARITHMETIC
        || site->owner != row->image || site->block != row->block
        || site->instruction != instruction || site->allowed_codes != allowed
        || event->transitions.offset > cleanup->transition_count
        || event->transitions.count > cleanup->transition_count - event->transitions.offset)
        return false;
    size_t normal = 0, matches = 0;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *transition = &cleanup->transitions[
            event->transitions.offset + i];
        if (transition->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL) {
            if (transition->event != row->cleanup_event || ++normal != 1) return false;
            continue;
        }
        if (transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) return false;
        if (transition->event != row->cleanup_event
            || transition->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_INHERITED_P31
            || transition->failure_site != row->failure_site || transition->failure_mask != allowed
            || transition->continuation != SOL_MIR_RUNTIME_NONE
            || transition->actions.offset > cleanup->action_count
            || transition->actions.count > cleanup->action_count - transition->actions.offset)
            return false;
        bool propagate = false;
        size_t drops = 0;
        for (size_t a = 0; a < transition->actions.count; ++a) {
            const SolMirRuntimeCleanupAction *action = &cleanup->actions[
                transition->actions.offset + a];
            if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT) {
                if (!scalar_snapshot_drop(request, requires, transition->actions.offset + a)) return false;
                ++drops;
            } else if (!scalar_cleanup_action(request, action)) return false;
            if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE) {
                if (a + 1 != transition->actions.count || propagate) return false;
                propagate = true;
            } else if (propagate) return false;
        }
        if (!propagate || drops != (scalar_snapshot_for_image(requires, row->image) ? 1u : 0u)
            || ++matches != 1) return false;
    }
    return normal == 1 && matches == 1;
}

/* P2/P3.6 already authenticate dominance and definite-initialization.  This
 * bridge deliberately does not reimplement that fixed point: it proves that
 * every physical local/get/set selected below is the same image-local scalar
 * node that P2 authenticated. */
static bool image_value(const SolMirConcreteProgram *concrete,
    const SolMirMaterializedImage *image, SolMirMaterializedValueId value) {
    return value >= image->values.offset && value - image->values.offset < image->values.count
        && value < concrete->materialization.value_count
        && scalar_recipe(concrete, concrete->materialization.values[value].type, false);
}

static bool image_place(const SolMirConcreteProgram *concrete,
    const SolMirMaterializedImage *image, SolMirMaterializedPlaceId place) {
    const SolMirMaterialization *m = &concrete->materialization;
    if (place >= m->place_count || !whole_scalar_place(concrete, place)) return false;
    const SolMirMaterializedPlace *item = &m->places[place];
    return item->local >= image->locals.offset
        && item->local - image->locals.offset < image->locals.count
        && item->final_type == m->locals[item->local].type;
}

static bool image_edge_preflight(const SolWasmScalarBuildRequest *request,
    const SolMirMaterializedImage *image, size_t image_id, size_t source, size_t edge) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    if (edge >= m->edge_count || source >= m->block_count
        || request->program->image_edges[edge].image != image_id
        || request->program->image_edges[edge].source != source) return false;
    const SolMirMaterializedEdge *item = &m->edges[edge];
    if (item->block < image->blocks.offset || item->block - image->blocks.offset >= image->blocks.count
        || item->arguments.offset > m->edge_value_count) return false;
    const SolMirMaterializedBlock *target = &m->blocks[item->block];
    if (item->arguments.count != target->parameters.count
        || item->arguments.count > m->edge_value_count - item->arguments.offset
        || target->parameters.offset > m->parameter_value_count
        || target->parameters.count > m->parameter_value_count - target->parameters.offset) return false;
    for (size_t i = 0; i < item->arguments.count; ++i) {
        SolMirMaterializedValueId argument = m->edge_values[item->arguments.offset + i];
        SolMirMaterializedValueId parameter = m->parameter_values[target->parameters.offset + i];
        if (!image_value(concrete, image, argument) || !image_value(concrete, image, parameter)
            || m->values[argument].type != m->values[parameter].type) return false;
    }
    return true;
}

static bool scalar_cleanup_allowed(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *requires, size_t id) {
    const SolMirRuntimeCleanup *cleanup = request->program->cleanup;
    if (id >= cleanup->action_count) return false;
    const SolMirRuntimeCleanupAction *action = &cleanup->actions[id];
    if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_WRITEBACK)
        return requires->inout.present && id == requires->inout.writeback_action;
    if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT)
        return scalar_snapshot_drop(request, requires, id);
    if (action->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_CHECK_CONTRACT)
        return scalar_cleanup_action(request, action);
    size_t matches = 0;
    for (size_t i = 0; i < requires->count; ++i) {
        const ScalarRequires *part = &requires->entries[i];
        const SolMirMaterializedTerminator *term = &request->program->conventions->concrete
            ->materialization.blocks[part->block].terminator;
        bool satisfied = id >= part->satisfied->actions.offset
            && id - part->satisfied->actions.offset < part->satisfied->actions.count;
        bool violation = id >= part->violation->actions.offset
            && id - part->violation->actions.offset < part->violation->actions.count;
        if (satisfied != violation && action->target == term->source_obligation
            && action->flags == (satisfied ? SOL_MIR_RUNTIME_CLEANUP_ACTION_NORMAL_ONLY : 0)
            && action->recipe == SOL_MIR_RECIPE_NONE && action->drop_path == SOL_MIR_RUNTIME_NONE)
            ++matches;
    }
    return matches == 1;
}

static bool scalar_cleanup(const SolWasmScalarBuildRequest *request, const ScalarContracts *requires) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    if (requires->guard.present && !scalar_guard_route(request, &requires->guard)) return false;
    for (size_t event_id = 0; event_id < cleanup->event_count; ++event_id) {
        const SolMirRuntimeCleanupEvent *event = &cleanup->events[event_id];
        if (event->actions.offset > cleanup->action_count
            || event->actions.count > cleanup->action_count - event->actions.offset) return false;
        if (event->phase == SOL_MIR_RUNTIME_CLEANUP_PHASE_PRE_STEP) {
            if (event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_STEP_METER)
                return false;
            continue;
        }
        if (event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_PANIC
            || event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_SUPPLEMENTAL_ALLOCATION) {
            const ScalarPanicLiteral *site = scalar_panic_at(&requires->panics, event->block);
            if (!site || event->owner != site->image) return false;
            size_t expected = event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_PANIC
                ? owner->image_terminators[site->block].cleanup_event
                : owner->image_instructions[site->instruction].cleanup_event;
            if (event_id != expected) return false;
        }
        if (event->transitions.offset > cleanup->transition_count
            || event->transitions.count > cleanup->transition_count
                - event->transitions.offset) return false;
        for (size_t i = 0; i < event->transitions.count; ++i) {
            size_t transition_id = event->transitions.offset + i;
            const SolMirRuntimeCleanupTransition *transition = &cleanup->transitions[transition_id];
            if (transition->actions.offset > cleanup->action_count
                || transition->actions.count > cleanup->action_count
                    - transition->actions.offset) return false;
            size_t drops = 0;
            for (size_t action = 0; action < transition->actions.count; ++action) {
                if (!scalar_cleanup_allowed(request, requires,
                        transition->actions.offset + action)) return false;
                if (cleanup->actions[transition->actions.offset + action].kind
                    == SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT) ++drops;
            }
            const ScalarRequires *snapshot = scalar_snapshot_for_image(requires, event->owner);
            if (snapshot) {
                bool expected;
                if (!scalar_snapshot_transition(request, requires, snapshot, event_id, transition_id, &expected)
                    || drops != (expected ? 1u : 0u)) return false;
            } else if (drops != 0) return false;
        }
    }
    /* Preserve the legacy whole-arena rejection rule.  Only actions owned
     * exclusively by an authenticated pre-step event are represented-only;
     * orphaned, shared, and ordinary actions remain scalar-admitted here. */
    for (size_t action = 0; action < cleanup->action_count; ++action) {
        bool step = false, ordinary = false;
        for (size_t event_id = 0; event_id < cleanup->event_count; ++event_id) {
            const SolMirRuntimeCleanupEvent *event = &cleanup->events[event_id];
            if (action < event->actions.offset
                || action - event->actions.offset >= event->actions.count) continue;
            if (event->phase == SOL_MIR_RUNTIME_CLEANUP_PHASE_PRE_STEP)
                step = true;
            else
                ordinary = true;
        }
        if ((!step || ordinary)
            && !scalar_cleanup_allowed(request, requires, action)) return false;
    }
    return true;
}

/* Slice 3A keeps a complete, private call catalog even though the emitter is
 * still deliberately call-free.  In particular, do not shortcut this to the
 * P3.6 call count: every row below is joined back to its P2 terminator and
 * cleanup packet before the normal no-call emitter rejects the closure. */
typedef struct {
    size_t caller_image, caller_block, caller_callable, call;
    size_t callee_callable, signature;
    SolMirRuntimeSlice operands;
    SolMirMaterializedValueId result;
    SolMirRuntimeResultClass result_class;
    size_t normal_edge, failure_edge, failure_site;
    size_t chain_depth;
    bool cyclic;
} ScalarCallCatalog;

struct ScalarCallCatalogGraph {
    ScalarCallCatalog *calls;
    unsigned char *resume_blocks;
    size_t count, edge_count, longest_chain;
    bool has_cycle;
    size_t work_bytes;
};

typedef enum {
    SCALAR_CATALOG_VALID,
    SCALAR_CATALOG_INVALID,
    SCALAR_CATALOG_RESOURCE,
    SCALAR_CATALOG_ALLOCATION,
} ScalarCatalogResult;

static ScalarCatalogResult scalar_catalog_allocation_result(void) {
    return scalar_accounting != NULL
        && scalar_accounting->status == SCALAR_BACKEND_RESOURCE
        ? SCALAR_CATALOG_RESOURCE : SCALAR_CATALOG_ALLOCATION;
}

static bool scalar_size_add(size_t *value, size_t add) {
    if (*value > SIZE_MAX - add) return false;
    *value += add;
    return true;
}

static bool scalar_size_mul_add(size_t *value, size_t count, size_t size) {
    if (size != 0 && count > SIZE_MAX / size) return false;
    return scalar_size_add(value, count * size);
}

static bool scalar_runtime_ref_equal(SolMirRuntimeValueRef a, SolMirRuntimeValueRef b) {
    return a.kind == b.kind && a.id == b.id;
}

static bool scalar_lowered_call_exact(const SolMirRuntimeLoweredCall *lowered,
    const SolMirRuntimeCall *call, size_t id, const SolMirRuntimeConventions *conventions) {
    size_t entry = SOL_MIR_RUNTIME_NONE;
    if (call->target_kind == SOL_MIR_RUNTIME_TARGET_DIRECT_INTERNAL) {
        for (size_t i = 0; i < conventions->entry_count; ++i) {
            if (conventions->entries[i].callable == call->internal) {
                if (entry != SOL_MIR_RUNTIME_NONE) return false;
                entry = i;
            }
        }
    }
    return lowered->state == SOL_MIR_RUNTIME_LOWERED_PRESENT && lowered->call == id
        && lowered->signature == call->signature && lowered->owner_kind == call->owner_kind
        && lowered->image == call->image && lowered->body == call->predicate
        && lowered->block == call->block && lowered->call_kind == call->call_kind
        && lowered->target_kind == call->target_kind && lowered->internal == call->internal
        && lowered->host == call->host && lowered->table == call->table
        && scalar_runtime_ref_equal(lowered->callee, call->callee)
        && lowered->operands.offset == call->operands.offset
        && lowered->operands.count == call->operands.count
        && scalar_runtime_ref_equal(lowered->result, call->result)
        && lowered->normal_edge == call->normal_edge && lowered->failure_edge == call->failure_edge
        && lowered->writebacks.offset == call->writebacks.offset
        && lowered->writebacks.count == call->writebacks.count
        && lowered->import_id == SOL_MIR_RUNTIME_NONE
        && lowered->bound_environment_import == SOL_MIR_RUNTIME_NONE
        && lowered->entry == entry && lowered->failure_site == call->failure_site;
}

static bool scalar_call_cleanup(const SolWasmScalarBuildRequest *request,
    const SolMirRuntimeCall *call, const SolMirMaterializedTerminator *term,
    size_t caller_image, size_t caller_block, unsigned char *resume_blocks, bool exact) {
    const SolMirRuntimeCleanup *cleanup = request->program->cleanup;
    const SolMirMaterialization *m = &request->program->conventions->concrete->materialization;
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    uint32_t call_depth = UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_CALL_DEPTH_LIMIT - 1);
    if (caller_block >= request->program->image_terminator_count
        || call->failure_site >= conventions->failure_site_count) return false;
    const SolMirRuntimeLoweredImageTerminator *row = &request->program->image_terminators[caller_block];
    if (row->cleanup_event >= cleanup->event_count || row->failure_site != call->failure_site)
        return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    if (event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
        || event->owner != caller_image || event->block != caller_block
        || event->operation != SOL_MIR_RUNTIME_NONE
        || event->inherited_failure_site != call->failure_site
        || event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_INVOKE
        || !event->captures_failure_detail
        || event->capture_detail_kind != SOL_MIR_RUNTIME_FAILURE_DETAIL_NONE
        || event->transitions.offset > cleanup->transition_count
        || event->transitions.count > cleanup->transition_count - event->transitions.offset)
        return false;
    const SolMirRuntimeCleanupTransition *normal = NULL, *failure = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *transition = &cleanup->transitions[
            event->transitions.offset + i];
        if (transition->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL) {
            if (normal != NULL || transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
                || transition->continuation != term->normal_edge
                || transition->source_edge != term->normal_edge
                || term->normal_edge >= m->edge_count
                || transition->destination != m->edges[term->normal_edge].block) return false;
            normal = transition;
        } else if (transition->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE) {
            if (failure != NULL || transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || transition->continuation != term->failure_edge
                || transition->source_edge != term->failure_edge
                || term->failure_edge >= m->edge_count
                || transition->destination != m->edges[term->failure_edge].block
                || transition->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_LOCAL_OR_PENDING
                || transition->failure_site != call->failure_site
                || transition->failure_mask != call_depth) return false;
            failure = transition;
        } else return false;
    }
    if (normal == NULL || failure == NULL) return false;
    if (exact && (event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
        || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || event->transitions.count != 2 || !scalar_panic_cleanup_rows(request, row->cleanup_event)
        || normal->event != row->cleanup_event || failure->event != row->cleanup_event
        || !normal->primary_failure_wins || !failure->primary_failure_wins
        || normal->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_NONE
         || normal->failure_site != SOL_MIR_RUNTIME_NONE || normal->failure_mask != 0)) return false;
    if (exact) {
        const SolMirRuntimeCleanupTransition *routes[] = {normal, failure};
        for (size_t i = 0; i < 2; ++i)
            for (size_t j = 0; j < routes[i]->actions.count; ++j)
                if (!scalar_cleanup_action(request,
                    &cleanup->actions[routes[i]->actions.offset + j])) return false;
    }
    size_t successor = m->edges[term->failure_edge].block;
    if (successor >= m->block_count
        || m->blocks[successor].terminator.kind != SOL_MIR_TERM_RESUME_FAILURE) return false;
    const SolMirRuntimeCleanupEvent *resume = NULL;
    for (size_t i = 0; i < cleanup->event_count; ++i) {
        const SolMirRuntimeCleanupEvent *candidate = &cleanup->events[i];
        if (candidate->phase == SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
            && candidate->kind == SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
            && candidate->owner == caller_image && candidate->block == successor) {
            if (resume != NULL) return false;
            resume = candidate;
        }
    }
    if (resume == NULL || resume->transitions.offset > cleanup->transition_count
        || resume->transitions.count > cleanup->transition_count - resume->transitions.offset)
        return false;
    size_t resume_id = (size_t)(resume - cleanup->events);
    if (exact && (successor >= request->program->image_terminator_count
        || request->program->image_terminators[successor].cleanup_event != resume_id
        || request->program->image_terminators[successor].state != SOL_MIR_RUNTIME_LOWERED_PRESENT
        || request->program->image_terminators[successor].image != caller_image
        || request->program->image_terminators[successor].kind != SOL_MIR_TERM_RESUME_FAILURE
        || resume->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
        || resume->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_CONTROL
        || resume->operation != SOL_MIR_RUNTIME_NONE || resume->transitions.count != 1
        || !scalar_panic_cleanup_rows(request, resume_id))) return false;
    size_t pending = 0;
    for (size_t i = 0; i < resume->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *transition = &cleanup->transitions[
            resume->transitions.offset + i];
        if (transition->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE
            || transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
            || transition->continuation != SOL_MIR_RUNTIME_NONE
            || transition->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
            || transition->failure_site != SOL_MIR_RUNTIME_NONE || transition->failure_mask != 0)
            return false;
        if (exact) {
            if (transition->event != resume_id || !transition->primary_failure_wins
                || transition->source_edge != SOL_MIR_RUNTIME_NONE
                || transition->destination != SOL_MIR_RUNTIME_NONE
                || transition->actions.count == 0
                || transition->actions.offset > cleanup->action_count
                || transition->actions.count > cleanup->action_count - transition->actions.offset)
                return false;
            for (size_t j = 0; j < transition->actions.count; ++j) {
                const SolMirRuntimeCleanupAction *a = &cleanup->actions[transition->actions.offset + j];
                if (!scalar_cleanup_action(request, a)) return false;
                if (a->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE) {
                    if (j + 1 != transition->actions.count
                        || a->flags != SOL_MIR_RUNTIME_CLEANUP_ACTION_FAILURE_ONLY
                        || a->target != SOL_MIR_RUNTIME_NONE || a->recipe != SOL_MIR_RECIPE_NONE
                        || a->drop_path != SOL_MIR_RUNTIME_NONE) return false;
                } else if (j + 1 == transition->actions.count) return false;
            }
        }
        ++pending;
    }
    if (pending != 1 || resume_blocks == NULL || resume_blocks[successor]) return false;
    resume_blocks[successor] = 1;
    return true;
}

static ScalarCatalogResult scalar_call_catalog(const SolWasmScalarBuildRequest *request,
    const SolWasmScalarLimits *limits, const ScalarContracts *contracts,
    ScalarCallCatalogGraph *graph) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirRuntimeConventions *conventions = owner->conventions;
    const SolMirConcreteProgram *concrete = conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    const SolMirLinkage *linkage = &concrete->linkage;
    memset(graph, 0, sizeof *graph);
    size_t work = 0;
    if (!scalar_size_mul_add(&work, conventions->call_count, sizeof *graph->calls)
        || !scalar_size_mul_add(&work, m->block_count, sizeof *graph->resume_blocks)
        || !scalar_size_mul_add(&work, linkage->callable_count, sizeof(size_t))
        || !scalar_size_mul_add(&work, linkage->callable_count, sizeof(size_t))
        || !scalar_size_mul_add(&work, linkage->callable_count, sizeof(size_t)))
        return SCALAR_CATALOG_RESOURCE;
    graph->work_bytes = work;
    if (work > limits->max_work_bytes) return SCALAR_CATALOG_RESOURCE;
    graph->calls = conventions->call_count == 0 ? NULL
        : allocate(conventions->call_count, sizeof *graph->calls);
    graph->resume_blocks = m->block_count == 0 ? NULL
        : allocate(m->block_count, sizeof *graph->resume_blocks);
    if ((conventions->call_count != 0 && graph->calls == NULL)
        || (m->block_count != 0 && graph->resume_blocks == NULL)) {
        deallocate(graph->calls); deallocate(graph->resume_blocks);
        graph->calls = NULL; graph->resume_blocks = NULL;
        return scalar_catalog_allocation_result();
    }
    for (size_t id = 0; id < conventions->call_count; ++id) {
        const SolMirRuntimeCall *call = &conventions->calls[id];
        if (id >= owner->call_count || !scalar_lowered_call_exact(&owner->calls[id], call, id, conventions)
            || call->owner_kind != SOL_MIR_RUNTIME_CALL_OWNER_IMAGE
            || call->image >= m->image_count || call->block >= m->block_count
            || call->block < m->images[call->image].blocks.offset
            || call->block - m->images[call->image].blocks.offset >= m->images[call->image].blocks.count
            || call->call_kind != SOL_IR_CALL_FUNCTION
            || call->target_kind != SOL_MIR_RUNTIME_TARGET_DIRECT_INTERNAL
            || call->internal >= linkage->callable_count || call->host != SOL_MIR_LINKAGE_NONE
            || call->table != SOL_MIR_LINKAGE_NONE || call->callee.kind != SOL_MIR_RUNTIME_VALUE_NONE
            || call->callee.id != SOL_MIR_RUNTIME_NONE
            || (call->writebacks.count != 0
                && !(contracts->inout.present && id == 0 && call->writebacks.count == 1))
            || call->writebacks.offset > conventions->writeback_count
            || call->signature >= conventions->signature_count
            || call->failure_site >= conventions->failure_site_count
            || call->block >= owner->image_terminator_count) goto invalid;
        const SolMirMaterializedTerminator *term = &m->blocks[call->block].terminator;
        const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[call->block];
        const SolMirRuntimeSignature *signature = &conventions->signatures[call->signature];
        const SolMirLinkageCallable *callee = &linkage->callables[call->internal];
        const char *symbol = callee->symbol.bytes;
        size_t caller_callable = SOL_MIR_LINKAGE_NONE, caller_matches = 0;
        size_t binding_matches = 0;
        for (size_t i = 0; i < linkage->callable_count; ++i)
            if (linkage->callables[i].instance == call->image) {
                caller_callable = i;
                ++caller_matches;
            }
        for (size_t i = 0; i < linkage->binding_count; ++i)
            if (linkage->bindings[i].binding == term->binding
                && linkage->bindings[i].target_kind == SOL_MIR_LINKAGE_TARGET_INTERNAL
                && linkage->bindings[i].internal == call->internal
                && linkage->bindings[i].host == SOL_MIR_LINKAGE_NONE) ++binding_matches;
        if (term->kind != SOL_MIR_TERM_INVOKE || term->call_kind != SOL_IR_CALL_FUNCTION
            || term->normal_edge != call->normal_edge || term->failure_edge != call->failure_edge
            || (term->writebacks.count != 0
                && !(contracts->inout.present && id == 0 && term->writebacks.count == 1))
            || term->receiver.source_expression != SOL_IR_NONE
            || row->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || row->image != call->image
            || row->block != call->block || row->kind != SOL_MIR_TERM_INVOKE || row->call != id
            || row->failure_site != call->failure_site || row->plan_family != SOL_MIR_RUNTIME_LOWERED_PLAN_CALLABLE
            || signature->origin != SOL_MIR_RUNTIME_SIGNATURE_INTERNAL
            || signature->internal != call->internal
            || signature_for(conventions, call->internal) != signature
            || (signature->result_class != SOL_MIR_RUNTIME_RESULT_VALUE
                && signature->result_class != SOL_MIR_RUNTIME_RESULT_UNIT)
            || !recipe_scalar(concrete, signature->result, false)
            || callee->instance >= m->image_count || symbol == NULL || symbol[0] == '\0'
            || symbol_for_image(concrete, callee->instance) == NULL
            || strcmp(symbol_for_image(concrete, callee->instance), symbol) != 0
            || call->operands.offset > conventions->operand_count
            || call->operands.count > conventions->operand_count - call->operands.offset
            || signature->slots.offset > conventions->signature_slot_count
            || signature->slots.count > conventions->signature_slot_count - signature->slots.offset
            || term->arguments.offset > m->call_argument_count
            || term->arguments.count > m->call_argument_count - term->arguments.offset
            || call->operands.count != signature->slots.count
            || term->arguments.count != signature->slots.count
            || caller_matches != 1 || binding_matches != 1
            || !image_edge_preflight(request, &m->images[call->image], call->image,
                call->block, call->normal_edge)
            || !image_edge_preflight(request, &m->images[call->image], call->image,
                call->block, call->failure_edge)) goto invalid;
        for (size_t ordinal = 0; ordinal < signature->slots.count; ++ordinal) {
            const SolMirRuntimeSignatureSlot *slot = &conventions->signature_slots[
                signature->slots.offset + ordinal];
            const SolMirRuntimeOperand *operand = &conventions->operands[
                call->operands.offset + ordinal];
            const SolMirMaterializedCallArgument *argument = &m->call_arguments[
                term->arguments.offset + ordinal];
            if (contracts->inout.present && id == 0 && ordinal == 0) {
                if (slot->access != SOL_ACCESS_EXCLUSIVE
                    || operand->value.kind != SOL_MIR_RUNTIME_VALUE_MATERIALIZED_PLACE
                    || operand->value.id != contracts->inout.place
                    || argument->place != contracts->inout.place) goto invalid;
                continue;
            }
            if (slot->role != SOL_MIR_RUNTIME_SLOT_PARAMETER || slot->formal != ordinal
                || slot->access != SOL_ACCESS_OWNED || !recipe_scalar(concrete, slot->recipe, false)
                || operand->signature_slot != signature->slots.offset + ordinal
                || operand->value.kind != SOL_MIR_RUNTIME_VALUE_MATERIALIZED_TEMPORARY
                || argument->formal != ordinal || argument->access != SOL_ACCESS_OWNED
                || operand->value.id != argument->temporary
                || argument->temporary >= m->temporary_count
                || argument->type >= concrete->layout.type_count
                || concrete->layout.types[argument->type].recipe != slot->recipe
                || m->temporaries[argument->temporary].type != argument->type
                || argument->temporary < m->images[call->image].temporaries.offset
                || argument->temporary - m->images[call->image].temporaries.offset
                    >= m->images[call->image].temporaries.count) goto invalid;
        }
        if (signature->result_class == SOL_MIR_RUNTIME_RESULT_VALUE) {
            if (call->result.kind != SOL_MIR_RUNTIME_VALUE_MATERIALIZED_VALUE
                || call->result.id != term->result || !image_value(concrete,
                    &m->images[call->image], term->result)
                || m->values[term->result].type >= concrete->layout.type_count
                || concrete->layout.types[m->values[term->result].type].recipe != signature->result)
                goto invalid;
        } else if (call->result.kind != SOL_MIR_RUNTIME_VALUE_NONE
            || call->result.id != SOL_MIR_RUNTIME_NONE) goto invalid;
        const SolMirRuntimeFailureSite *site = &conventions->failure_sites[call->failure_site];
        if (site->origin_kind != SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_CALL
            || site->owner != call->image || site->block != call->block
            || site->instruction != SOL_MIR_RUNTIME_NONE
            || site->allowed_codes != (UINT32_C(1) << (SOL_MIR_RUNTIME_FAILURE_CALL_DEPTH_LIMIT - 1))
            || !scalar_call_cleanup(request, call, term, call->image, call->block,
                 graph->resume_blocks, contracts->panics.count != 0)) goto invalid;
        graph->calls[id] = (ScalarCallCatalog){call->image, call->block, caller_callable, id, call->internal,
            call->signature, call->operands, signature->result_class == SOL_MIR_RUNTIME_RESULT_VALUE
                ? term->result : SOL_MIR_MATERIALIZED_NONE, signature->result_class,
            call->normal_edge, call->failure_edge, call->failure_site, 0, false};
        ++graph->edge_count;
    }
    if (owner->call_count != conventions->call_count) goto invalid;
    for (size_t block = 0; block < m->block_count; ++block) {
        if (m->blocks[block].terminator.kind != SOL_MIR_TERM_RESUME_FAILURE) continue;
        bool call_owned = graph->resume_blocks[block] != 0;
        bool contract_owned = scalar_contract_at(contracts, owner->image_terminators[block].image,
            block, SOL_MIR_TERM_RESUME_FAILURE) != NULL;
        if (call_owned == contract_owned) goto invalid;
    }
    graph->count = conventions->call_count;
    if (linkage->callable_count != 0) {
        size_t *indegree = allocate(linkage->callable_count, sizeof *indegree);
        size_t *depth = allocate(linkage->callable_count, sizeof *depth);
        size_t *queue = allocate(linkage->callable_count, sizeof *queue);
        if (indegree == NULL || depth == NULL || queue == NULL) {
            deallocate(indegree); deallocate(depth); deallocate(queue); deallocate(graph->calls); deallocate(graph->resume_blocks);
            graph->calls = NULL; graph->resume_blocks = NULL;
            return scalar_catalog_allocation_result();
        }
        for (size_t i = 0; i < graph->count; ++i) {
            size_t target = graph->calls[i].callee_callable;
            if (target >= linkage->callable_count || indegree[target] == SIZE_MAX) {
                deallocate(indegree); deallocate(depth); deallocate(queue); goto invalid;
            }
            ++indegree[target];
        }
        size_t head = 0, tail = 0, visited = 0;
        for (size_t i = 0; i < linkage->callable_count; ++i)
            if (indegree[i] == 0) queue[tail++] = i;
        while (head < tail) {
            size_t caller = queue[head++];
            ++visited;
            for (size_t j = 0; j < graph->count; ++j) {
                if (graph->calls[j].caller_callable != caller) continue;
                size_t target = graph->calls[j].callee_callable;
                if (depth[caller] == SIZE_MAX) { deallocate(indegree); deallocate(depth); deallocate(queue); goto invalid; }
                if (depth[target] < depth[caller] + 1) depth[target] = depth[caller] + 1;
                if (depth[target] > graph->longest_chain) graph->longest_chain = depth[target];
                if (--indegree[target] == 0) queue[tail++] = target;
            }
        }
        graph->has_cycle = visited != linkage->callable_count;
        /* Kahn establishes whether a cycle exists.  Classify each call edge
         * precisely by asking whether its target reaches its caller; this
         * distinguishes an edge into a recursive SCC from an edge that merely
         * leads to one.  The queue and indegree arrays are reused, so the
         * classification remains within the catalog's declared work budget. */
        for (size_t i = 0; i < graph->count; ++i) {
            ScalarCallCatalog *edge = &graph->calls[i];
            memset(indegree, 0, linkage->callable_count * sizeof *indegree);
            size_t reach_head = 0, reach_tail = 0;
            queue[reach_tail++] = edge->callee_callable;
            indegree[edge->callee_callable] = 1;
            while (reach_head < reach_tail && !edge->cyclic) {
                size_t node = queue[reach_head++];
                if (node == edge->caller_callable) {
                    edge->cyclic = true;
                    break;
                }
                for (size_t j = 0; j < graph->count; ++j) {
                    size_t next = graph->calls[j].callee_callable;
                    if (graph->calls[j].caller_callable == node && !indegree[next]) {
                        indegree[next] = 1;
                        queue[reach_tail++] = next;
                    }
                }
            }
            edge->chain_depth = graph->has_cycle ? 0 : depth[edge->callee_callable];
        }
        if (graph->has_cycle) graph->longest_chain = 0;
        deallocate(indegree); deallocate(depth); deallocate(queue);
    }
    return SCALAR_CATALOG_VALID;
invalid:
    deallocate(graph->calls); deallocate(graph->resume_blocks);
    graph->calls = NULL; graph->resume_blocks = NULL; graph->count = 0;
    return SCALAR_CATALOG_INVALID;
}

static void scalar_call_catalog_free(ScalarCallCatalogGraph *graph) {
    deallocate(graph->calls);
    deallocate(graph->resume_blocks);
    memset(graph, 0, sizeof *graph);
}

static const ScalarCallCatalog *scalar_catalog_for(const ScalarCallCatalogGraph *graph,
    size_t image, size_t block) {
    if (graph == NULL) return NULL;
    const ScalarCallCatalog *found = NULL;
    for (size_t i = 0; i < graph->count; ++i) {
        const ScalarCallCatalog *call = &graph->calls[i];
        if (call->caller_image == image && call->caller_block == block) {
            if (found != NULL) return NULL;
            found = call;
        }
    }
    return found;
}

static bool scalar_inout_call(const ScalarContracts *contracts, const ScalarCallCatalogGraph *graph) {
    if (!contracts->inout.present) return true;
    if (contracts->count != 2 || graph->count != 1 || graph->edge_count != 1 || graph->has_cycle)
        return false;
    const ScalarCallCatalog *call = &graph->calls[0];
    return call->caller_image == contracts->inout.caller
        && call->caller_block == contracts->inout.block
        && call->callee_callable == contracts->inout.callable
        && call->signature == contracts->inout.signature
        && call->result_class == SOL_MIR_RUNTIME_RESULT_UNIT
        && call->normal_edge == contracts->inout.normal_edge
        && call->failure_edge == contracts->inout.failure_edge;
}

/* Admit only known failure producers over the entire call closure, including
 * blocks not reached by a particular execution. */
static bool scalar_catalog_failures_supported(const SolWasmScalarBuildRequest *request,
    const ScalarCallCatalogGraph *graph, const ScalarContracts *contracts) {
    const SolMirRuntimeCleanup *cleanup = request->program->cleanup;
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    bool predicate_seen[2] = {false, false};
    if ((graph->has_cycle && !contracts->recursion.present)
        || graph->longest_chain > 64) return false;
    for (size_t i = 0; i < cleanup->event_count; ++i) {
        const SolMirRuntimeCleanupEvent *event = &cleanup->events[i];
        if (event->phase == SOL_MIR_RUNTIME_CLEANUP_PHASE_PRE_STEP) {
            if (event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_STEP_METER)
                return false;
            continue;
        }
        if (event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_PREDICATE_RESULT) {
            size_t found = SIZE_MAX;
            for (size_t q = 0; q < contracts->count; ++q) {
                const ScalarRequires *part = &contracts->entries[q];
                if (i != part->return_event || event->owner != part->body
                    || event->block != part->return_block
                    || event->inherited_failure_site != part->site) continue;
                if (found != SIZE_MAX) return false;
                found = q;
            }
            if (found == SIZE_MAX || predicate_seen[found]
                || event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_PREDICATE_TERMINATOR
                || event->phase != SOL_MIR_RUNTIME_CLEANUP_PHASE_AT_OPERATION
                || event->origin != SOL_MIR_RUNTIME_CLEANUP_ORIGIN_EXPLICIT
                || event->operation != SOL_MIR_RUNTIME_NONE
                || event->actions.count != 0 || event->transitions.count != 0) return false;
            predicate_seen[found] = true;
            continue;
        }
        /* The panic and literal allocation rows were joined by scalar_cleanup. */
        if (event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_PANIC
            || event->producer == SOL_MIR_RUNTIME_CLEANUP_PRODUCER_SUPPLEMENTAL_ALLOCATION)
            continue;
        if (event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_CONTROL
            && event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_INVOKE
            && event->producer != SOL_MIR_RUNTIME_CLEANUP_PRODUCER_IMAGE_ARITHMETIC)
            return false;
        if (event->transitions.offset > cleanup->transition_count
            || event->transitions.count > cleanup->transition_count - event->transitions.offset)
            return false;
        for (size_t q = 0; q < event->transitions.count; ++q) {
            const SolMirRuntimeCleanupTransition *transition = &cleanup->transitions[
                event->transitions.offset + q];
            if (transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) continue;
            if (transition->actions.offset > cleanup->action_count
                || transition->actions.count > cleanup->action_count - transition->actions.offset)
                return false;
            for (size_t a = 0; a < transition->actions.count; ++a) {
                size_t action_id = transition->actions.offset + a;
                const SolMirRuntimeCleanupAction *action = &cleanup->actions[action_id];
                if (action->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_CHECK_CONTRACT) {
                    const ScalarRequires *part = scalar_contract_at(contracts, event->owner,
                        event->block, SOL_MIR_TERM_CHECK_CONTRACT);
                    if (!part || event->kind != SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR
                        || transition != part->violation
                        || !scalar_cleanup_allowed(request, contracts, action_id)) return false;
                } else if (!scalar_cleanup_action(request, action)) return false;
            }
        }
    }
    for (size_t i = 0; i < contracts->count; ++i)
        if (!predicate_seen[i]) return false;
    for (size_t i = 0; i < m->instruction_count; ++i) {
        const SolMirOperationArithmeticPlan *plan = arithmetic_for_instruction(request, i);
        if (plan != NULL && !infallible_opcode(plan) && !scalar_checked_opcode(plan)) return false;
    }
    return true;
}

typedef struct {
    size_t initializer_plus_one;
    bool crosses_blocks;
    bool live_at_call, dropped_at_resume;
} ScalarCompoundTemporary;

static bool scalar_compound_index(const SolMirMaterialization *m,
    const SolMirMaterializedImage *image, ScalarCompoundTemporary **index) {
    if (image->instructions.offset > m->instruction_count
        || image->instructions.count > m->instruction_count - image->instructions.offset)
        return false;
    *index = allocate(image->temporaries.count, sizeof **index);
    if (*index == NULL) return false;
    for (size_t i = 0; i < image->instructions.count; ++i) {
        size_t id = image->instructions.offset + i;
        const SolMirMaterializedInstruction *item = &m->instructions[id];
        if (item->kind != SOL_MIR_INST_TEMPORARY_INIT) continue;
        size_t slot = item->temporary - image->temporaries.offset;
        if (slot >= image->temporaries.count || (*index)[slot].initializer_plus_one)
            return false;
        (*index)[slot].initializer_plus_one = id + 1;
    }
    return true;
}

static const SolMirRuntimeCleanupTransition *scalar_compound_transition(
    const SolWasmScalarBuildRequest *request, size_t event_id,
    SolMirRuntimeCleanupEventKind kind, size_t image, size_t block, size_t operation,
    SolMirRuntimeCleanupOutcome outcome, SolMirRuntimeCleanupEdgeRole role) {
    const SolMirRuntimeCleanup *q = request->program->cleanup;
    if (event_id >= q->event_count || !scalar_panic_cleanup_rows(request, event_id)) return NULL;
    const SolMirRuntimeCleanupEvent *event = &q->events[event_id];
    if (event->kind != kind || event->owner != image || event->block != block
        || event->operation != operation) return NULL;
    const SolMirRuntimeCleanupTransition *found = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *t = &q->transitions[event->transitions.offset + i];
        if (t->outcome != outcome || t->edge_role != role) continue;
        if (found || t->event != event_id || !t->primary_failure_wins
            || t->actions.offset < event->actions.offset
            || t->actions.offset - event->actions.offset > event->actions.count
            || t->actions.count > event->actions.count - (t->actions.offset - event->actions.offset))
            return NULL;
        found = t;
    }
    return found;
}

static bool scalar_compound_replacement(const SolWasmScalarBuildRequest *request,
    const SolMirMaterializedBlock *block, size_t instruction,
    const SolMirOperationArithmeticPlan *plan) {
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirMaterialization *m = &owner->conventions->concrete->materialization;
    if (block->instructions.count - (instruction - block->instructions.offset) < 3) return false;
    const SolMirMaterializedInstruction *update = &m->instructions[instruction];
    const SolMirMaterializedInstruction *drop = &m->instructions[instruction + 1];
    const SolMirMaterializedInstruction *store = &m->instructions[instruction + 2];
    if (drop->kind != SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED || drop->place != update->place
        || store->kind != SOL_MIR_INST_STORE || store->place != update->place
        || store->left != plan->result) return false;
    const SolMirRuntimeCleanupTransition *replacement = scalar_compound_transition(request,
        owner->image_instructions[instruction + 1].cleanup_event,
        SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION, plan->image, update->block,
        instruction + 1, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL, SOL_MIR_RUNTIME_CLEANUP_EDGE_GOTO);
    if (!replacement || replacement->actions.count != 1
        || replacement->continuation != SOL_MIR_RUNTIME_NONE) return false;
    const SolMirRuntimeCleanupAction *action = &owner->cleanup->actions[replacement->actions.offset];
    if (action->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE
        || action->target != update->place || action->recipe != plan->result_recipe) return false;
    const SolMirRuntimeCleanupTransition *failure = scalar_compound_transition(request,
        owner->image_instructions[instruction].cleanup_event,
        SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION, plan->image, update->block,
        instruction, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE,
        SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE);
    const SolMirRuntimeCleanupTransition *normal = scalar_compound_transition(request,
        owner->image_instructions[instruction].cleanup_event,
        SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION, plan->image, update->block,
        instruction, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL, SOL_MIR_RUNTIME_CLEANUP_EDGE_GOTO);
    if (!failure || !normal || normal->actions.count != 0
        || normal->continuation != SOL_MIR_RUNTIME_NONE) return false;
    size_t drops = 0;
    for (size_t i = 0; i < failure->actions.count; ++i) {
        const SolMirRuntimeCleanupAction *a = &owner->cleanup->actions[failure->actions.offset + i];
        if (a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY
            || a->target != plan->previous) continue;
        if (++drops != 1 || a->recipe != plan->operand_recipe || a->flags != 0
            || a->drop_path != SOL_MIR_RUNTIME_NONE) return false;
    }
    return drops == 1;
}

static bool scalar_compound_chain(const SolWasmScalarBuildRequest *request,
    const SolMirMaterializedImage *image, const SolMirMaterializedBlock *block,
    size_t instruction, const SolMirOperationArithmeticPlan *plan,
    ScalarCompoundTemporary **index, const ScalarContracts *requires) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *m = &concrete->materialization;
    const SolMirMaterializedInstruction *update = &m->instructions[instruction];
    size_t slot = plan->previous - image->temporaries.offset;
    if (!plan->compound || slot >= image->temporaries.count
        || update->previous != plan->previous || update->right != plan->right
        || !whole_scalar_place(concrete, update->place)
        || !image_value(concrete, image, plan->right) || !image_value(concrete, image, plan->result)
        || !scalar_checked_opcode(plan)
        || plan->operand_recipe >= concrete->representation.recipe_count
        || concrete->representation.recipes[plan->operand_recipe].kind != SOL_MIR_RECIPE_INT64
        || plan->result_recipe != plan->operand_recipe) return false;
    size_t type = m->temporaries[plan->previous].type;
    if (type >= concrete->layout.type_count || concrete->layout.types[type].recipe != plan->operand_recipe
        || m->places[update->place].final_type != type || update->type != type
        || m->values[plan->right].type != type || m->values[plan->result].type != type) return false;
    size_t initializer = SOL_MIR_MATERIALIZED_NONE;
    if (*index == NULL) {
        for (size_t id = block->instructions.offset; id < instruction; ++id) {
            const SolMirMaterializedInstruction *item = &m->instructions[id];
            if (item->kind != SOL_MIR_INST_TEMPORARY_INIT || item->temporary != plan->previous)
                continue;
            if (initializer != SOL_MIR_MATERIALIZED_NONE) return false;
            initializer = id;
        }
    }
    if (initializer == SOL_MIR_MATERIALIZED_NONE) {
        if (*index == NULL && !scalar_compound_index(m, image, index)) return false;
        if (!(*index)[slot].initializer_plus_one) return false;
        initializer = (*index)[slot].initializer_plus_one - 1;
    }
    const SolMirMaterializedInstruction *init = &m->instructions[initializer];
    if (!image_value(concrete, image, init->left)) return false;
    const SolMirMaterializedValue *old = &m->values[init->left];
    if (old->kind != SOL_MIR_VALUE_INSTRUCTION || old->type != type
        || old->instruction - image->instructions.offset >= image->instructions.count) return false;
    const SolMirMaterializedInstruction *load = &m->instructions[old->instruction];
    if (load->kind != SOL_MIR_INST_LOAD_UPDATE || load->result != init->left
        || load->block != old->block || load->place != update->place
        || load->source_statement != update->source_statement || load->type != type
        || m->values[plan->result].kind != SOL_MIR_VALUE_INSTRUCTION
        || m->values[plan->result].instruction != instruction
        || (load->block == init->block && old->instruction >= initializer)
        || (init->block == update->block && initializer >= instruction)) return false;
    if (load->block == update->block && init->block == update->block) return true;
    if (requires->count || requires->guard.present || requires->panics.count
        || requires->inout.present || requires->recursion.present || requires->max_steps
        || m->loop_count) return false;
    if (*index == NULL && !scalar_compound_index(m, image, index)) return false;
    if ((*index)[slot].initializer_plus_one != initializer + 1
        || !scalar_compound_replacement(request, block, instruction, plan)) return false;
    (*index)[slot].crosses_blocks = true;
    return true;
}

static bool scalar_compound_incoming(const SolMirRuntimeLoweredProgram *owner,
    size_t image, size_t block, size_t edge) {
    if (edge >= owner->image_edge_count) return false;
    const SolMirRuntimeLoweredImageEdge *relation = &owner->image_edges[edge];
    if (relation->target >= owner->image_block_count) return false;
    const SolMirRuntimeLoweredImageBlock *target = &owner->image_blocks[relation->target];
    SolMirRuntimeSlice slice = target->incoming_edges;
    if (relation->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || relation->edge != edge
        || relation->source != block || relation->image != image
        || target->state != SOL_MIR_RUNTIME_LOWERED_PRESENT || target->image != image
        || target->block != relation->target || slice.count == 0
        || slice.offset > owner->image_incoming_edge_count
        || slice.count > owner->image_incoming_edge_count - slice.offset) return false;
    const SolMirRuntimeLoweredImageBlockEdge *rows = owner->image_incoming_edges + slice.offset;
    size_t lo = 0, hi = slice.count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rows[mid].edge < edge) lo = mid + 1;
        else hi = mid;
    }
    return lo < slice.count && rows[lo].state == SOL_MIR_RUNTIME_LOWERED_PRESENT
        && rows[lo].image == image && rows[lo].block == relation->target
        && rows[lo].edge == edge && rows[lo].ordinal == relation->ordinal;
}

/* P3.6 already proves the equal incoming temporary stacks. Inspect each
 * invoke once, using its pre-step drop rows as the live-stage witness. */
static bool scalar_compound_invokes(const SolWasmScalarBuildRequest *request,
    const ScalarCallCatalogGraph *catalog, size_t image_id, ScalarCompoundTemporary *index) {
    if (!index) return true;
    const SolMirRuntimeLoweredProgram *owner = request->program;
    const SolMirMaterialization *m = &owner->conventions->concrete->materialization;
    const SolMirMaterializedImage *image = &m->images[image_id];
    for (size_t i = 0; i < image->blocks.count; ++i) {
        size_t block = image->blocks.offset + i;
        const SolMirMaterializedTerminator *term = &m->blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_INVOKE) continue;
        const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[block];
        const SolMirRuntimeCleanupTransition *step = scalar_compound_transition(request,
            row->step_cleanup_event, SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR,
            image_id, block, SOL_MIR_RUNTIME_NONE, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE,
            SOL_MIR_RUNTIME_CLEANUP_EDGE_STEP_FAILURE);
        if (!step) return false;
        bool live = false;
        for (size_t n = 0; n < step->actions.count; ++n) {
            const SolMirRuntimeCleanupAction *a = &owner->cleanup->actions[step->actions.offset + n];
            size_t slot = a->target - image->temporaries.offset;
            if (a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY
                || slot >= image->temporaries.count || !index[slot].crosses_blocks) continue;
            if (a->flags || a->drop_path != SOL_MIR_RUNTIME_NONE || index[slot].live_at_call)
                return false;
            index[slot].live_at_call = true;
            live = true;
        }
        if (!live) continue;
        if (!catalog || row->call >= catalog->count
            || row->call >= owner->conventions->call_count) return false;
        const ScalarCallCatalog *call = &catalog->calls[row->call];
        const SolMirRuntimeCall *source = &owner->conventions->calls[row->call];
        if (call->call != row->call || call->caller_image != image_id || call->caller_block != block
            || source->call_kind != SOL_IR_CALL_FUNCTION
            || source->target_kind != SOL_MIR_RUNTIME_TARGET_DIRECT_INTERNAL
            || source->writebacks.count || term->writebacks.count) return false;
        for (size_t n = 0; n < source->operands.count; ++n) {
            const SolMirRuntimeOperand *operand = &owner->conventions->operands[source->operands.offset + n];
            size_t slot = operand->value.id - image->temporaries.offset;
            if (operand->value.kind == SOL_MIR_RUNTIME_VALUE_MATERIALIZED_TEMPORARY
                && slot < image->temporaries.count && index[slot].live_at_call) return false;
        }
        const SolMirRuntimeCleanupTransition *normal = scalar_compound_transition(request,
            row->cleanup_event, SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR,
            image_id, block, SOL_MIR_RUNTIME_NONE, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL,
            SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL);
        const SolMirRuntimeCleanupTransition *failure = scalar_compound_transition(request,
            row->cleanup_event, SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR,
            image_id, block, SOL_MIR_RUNTIME_NONE, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE,
            SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE);
        if (!normal || !failure || normal->source_edge != call->normal_edge
            || failure->source_edge != call->failure_edge
            || !scalar_compound_incoming(owner, image_id, block, call->normal_edge)
            || !scalar_compound_incoming(owner, image_id, block, call->failure_edge)) return false;
        const SolMirRuntimeCleanupTransition *routes[] = {normal, failure};
        for (size_t r = 0; r < 2; ++r)
            for (size_t n = 0; n < routes[r]->actions.count; ++n) {
                const SolMirRuntimeCleanupAction *a = &owner->cleanup->actions[routes[r]->actions.offset + n];
                size_t slot = a->target - image->temporaries.offset;
                if (a->kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY
                    && slot < image->temporaries.count && index[slot].live_at_call) return false;
            }
        size_t successor = m->edges[call->failure_edge].block;
        if (successor >= m->block_count || m->blocks[successor].terminator.kind != SOL_MIR_TERM_RESUME_FAILURE)
            return false;
        const SolMirMaterializedBlock *resume = &m->blocks[successor];
        const SolMirRuntimeCleanupTransition *pending = scalar_compound_transition(request,
            owner->image_terminators[successor].cleanup_event,
            SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_TERMINATOR, image_id, successor,
            SOL_MIR_RUNTIME_NONE, SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE,
            SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE);
        if (!pending || pending->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
            || pending->continuation != SOL_MIR_RUNTIME_NONE) return false;
        for (size_t n = 0; n < resume->instructions.count; ++n) {
            size_t id = resume->instructions.offset + n;
            const SolMirMaterializedInstruction *item = &m->instructions[id];
            size_t slot = item->temporary - image->temporaries.offset;
            if (item->kind != SOL_MIR_INST_TEMPORARY_DROP || slot >= image->temporaries.count
                || !index[slot].live_at_call) continue;
            const SolMirRuntimeCleanupTransition *drop = scalar_compound_transition(request,
                owner->image_instructions[id].cleanup_event,
                SOL_MIR_RUNTIME_CLEANUP_EVENT_IMAGE_INSTRUCTION, image_id, successor, id,
                SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL, SOL_MIR_RUNTIME_CLEANUP_EDGE_GOTO);
            if (index[slot].dropped_at_resume || !drop || drop->actions.count != 1
                || drop->continuation != SOL_MIR_RUNTIME_NONE) return false;
            const SolMirRuntimeCleanupAction *a = &owner->cleanup->actions[drop->actions.offset];
            size_t type = m->temporaries[item->temporary].type;
            if (type >= owner->conventions->concrete->layout.type_count
                || a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY
                || a->target != item->temporary || a->flags != 0
                || a->drop_path != SOL_MIR_RUNTIME_NONE
                || a->recipe != owner->conventions->concrete->layout.types[type].recipe) return false;
            index[slot].dropped_at_resume = true;
        }
        for (size_t n = 0; n < step->actions.count; ++n) {
            const SolMirRuntimeCleanupAction *a = &owner->cleanup->actions[step->actions.offset + n];
            size_t slot = a->target - image->temporaries.offset;
            if (a->kind != SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY
                || slot >= image->temporaries.count || !index[slot].live_at_call) continue;
            if (!index[slot].dropped_at_resume) return false;
            index[slot].live_at_call = false;
            index[slot].dropped_at_resume = false;
        }
    }
    return true;
}

static bool scalar_function_preflight(const SolWasmScalarBuildRequest *request,
    size_t callable, const SolMirRuntimeSignature *signature,
    const ScalarCallCatalogGraph *catalog, const ScalarContracts *requires,
    ScalarCompoundTemporary **compound_index) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *materialization = &concrete->materialization;
    const SolMirLinkageCallable *linkage = &concrete->linkage.callables[callable];
    if (linkage->instance >= materialization->image_count || signature == NULL
        || signature->slots.offset > request->program->conventions->signature_slot_count
        || signature->slots.count > request->program->conventions->signature_slot_count
            - signature->slots.offset || !recipe_scalar(concrete, signature->result,
                signature->result_class == SOL_MIR_RUNTIME_RESULT_NEVER)) return false;
    for (size_t i = 0; i < signature->slots.count; ++i) {
        const SolMirRuntimeSignatureSlot *slot = &request->program->conventions->signature_slots[
            signature->slots.offset + i];
        if (slot->role != SOL_MIR_RUNTIME_SLOT_PARAMETER || slot->formal != i
            || (slot->access != SOL_ACCESS_OWNED
                && !(requires->inout.present && callable == requires->inout.callable
                    && i == 0 && slot->access == SOL_ACCESS_EXCLUSIVE))
            || !recipe_scalar(concrete, slot->recipe, false))
            return false;
    }
    const SolMirMaterializedImage *image = &materialization->images[linkage->instance];
    for (size_t i = 0; i < image->locals.count; ++i) {
        const SolMirMaterializedLocal *local = &materialization->locals[image->locals.offset + i];
        if (local->kind == SOL_MIR_MATERIALIZED_LOCAL_PARAMETER) {
            if (local->ordinal >= signature->slots.count) return false;
            const SolMirRuntimeSignatureSlot *slot = &request->program->conventions->signature_slots[
                signature->slots.offset + local->ordinal];
            if (slot->formal != local->ordinal
                || (slot->access != SOL_ACCESS_OWNED
                    && !(requires->inout.present && callable == requires->inout.callable
                        && image->locals.offset + i == requires->inout.formal
                        && slot->access == SOL_ACCESS_EXCLUSIVE))
                || !recipe_scalar(concrete, slot->recipe, false)
                || local->type >= concrete->layout.type_count
                || concrete->layout.types[local->type].recipe != slot->recipe) return false;
        }
    }
    for (size_t n = 0; n < image->blocks.count; ++n) {
        size_t block_id = image->blocks.offset + n;
        if (block_id >= materialization->block_count
            || request->program->image_blocks[block_id].image != linkage->instance
            || request->program->image_terminators[block_id].image != linkage->instance) return false;
        const SolMirMaterializedBlock *block = &materialization->blocks[block_id];
        const ScalarPanicLiteral *panic = scalar_panic_at(&requires->panics, block_id);
        if (block->parameters.offset > materialization->parameter_value_count
            || block->parameters.count > materialization->parameter_value_count - block->parameters.offset)
            return false;
        for (size_t i = 0; i < block->parameters.count; ++i) {
            SolMirMaterializedValueId value = materialization->parameter_values[
                block->parameters.offset + i];
            if (!image_value(concrete, image, value))
                return false;
        }
        for (size_t i = 0; i < block->instructions.count; ++i) {
            size_t instruction = block->instructions.offset + i;
            if (instruction >= materialization->instruction_count
                || request->program->image_instructions[instruction].image != linkage->instance)
                return false;
            const SolMirMaterializedInstruction *item = &materialization->instructions[instruction];
            const ScalarRequires *snapshot = scalar_snapshot_for_image(requires, linkage->instance);
            bool panic_literal = panic && panic->instruction == instruction;
            if (!scalar_instruction(concrete, item)
                && !(snapshot && snapshot->snapshot_instruction == instruction)
                && !panic_literal) return false;
            if (item->result != SOL_MIR_MATERIALIZED_NONE
                && !image_value(concrete, image, item->result)
                && !(panic_literal && item->result == panic->value)) return false;
            switch (item->kind) {
                case SOL_MIR_INST_LOAD_COPY: case SOL_MIR_INST_LOAD_MOVE:
                case SOL_MIR_INST_LOAD_UPDATE: case SOL_MIR_INST_STORE:
                case SOL_MIR_INST_COMPOUND_UPDATE:
                case SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED:
                    if (!image_place(concrete, image, item->place)) return false;
                    break;
                default: break;
            }
            if ((item->kind == SOL_MIR_INST_STORE || item->kind == SOL_MIR_INST_TEMPORARY_INIT
                    || item->kind == SOL_MIR_INST_EXPRESSION_RESULT)
                && !image_value(concrete, image, item->left)) return false;
            if (item->kind == SOL_MIR_INST_TEMPORARY_DROP
                && (item->temporary >= materialization->temporary_count
                    || !scalar_recipe(concrete,
                        materialization->temporaries[item->temporary].type, false))) return false;
            if (item->kind == SOL_MIR_INST_UNARY || item->kind == SOL_MIR_INST_BINARY
                || item->kind == SOL_MIR_INST_COMPOUND_UPDATE) {
                const SolMirOperationArithmeticPlan *plan = arithmetic_for_instruction(request,
                    instruction);
                if (plan == NULL || plan->compound != (item->kind == SOL_MIR_INST_COMPOUND_UPDATE)
                    || (plan->compound && (plan->previous >= materialization->temporary_count
                        || !scalar_recipe(concrete,
                            materialization->temporaries[plan->previous].type, false)))
                    || (!plan->compound && !image_value(concrete, image, plan->left))
                    || (plan->opcode != SOL_MIR_OPERATION_BOOL_NOT
                        && plan->opcode != SOL_MIR_OPERATION_I64_NEG
                        && !image_value(concrete, image, plan->right))
                     || (plan->compound && !scalar_compound_chain(request, image, block,
                         instruction, plan, compound_index, requires))
                    || (!infallible_opcode(plan) && !scalar_checked_opcode(plan))
                    || (scalar_checked_opcode(plan)
                        && !scalar_failure_route(request, instruction, plan, requires))) return false;
            }
        }
        const SolMirMaterializedTerminator *term = &block->terminator;
        const ScalarCallCatalog *call = scalar_catalog_for(catalog, linkage->instance, block_id);
        bool contract_check = scalar_contract_at(requires, linkage->instance, block_id,
            SOL_MIR_TERM_CHECK_CONTRACT) && term->kind == SOL_MIR_TERM_CHECK_CONTRACT;
        bool contract_violation = scalar_contract_at(requires, linkage->instance, block_id,
            SOL_MIR_TERM_CONTRACT_VIOLATION) && term->kind == SOL_MIR_TERM_CONTRACT_VIOLATION;
        bool contract_failure = scalar_contract_at(requires, linkage->instance, block_id,
            SOL_MIR_TERM_RESUME_FAILURE) && term->kind == SOL_MIR_TERM_RESUME_FAILURE;
        bool call_failure = catalog != NULL && catalog->resume_blocks[block_id];
        bool guard_failure = requires->guard.present && requires->guard.image == linkage->instance
            && requires->guard.block == block_id && term->kind == SOL_MIR_TERM_UNREACHABLE;
        bool panic_failure = panic && panic->image == linkage->instance && term->kind == SOL_MIR_TERM_PANIC;
        if ((!scalar_terminator(term) && term->kind != SOL_MIR_TERM_RESUME_FAILURE
                && !contract_check && !contract_violation && !guard_failure && !panic_failure)
            || (term->kind == SOL_MIR_TERM_INVOKE && call == NULL)
            || (term->kind != SOL_MIR_TERM_INVOKE && call != NULL)
            || (term->kind == SOL_MIR_TERM_RESUME_FAILURE
                && contract_failure == call_failure)) return false;
        switch (term->kind) {
            case SOL_MIR_TERM_GOTO: case SOL_MIR_TERM_BREAK: case SOL_MIR_TERM_CONTINUE:
                if (!image_edge_preflight(request, image, linkage->instance, block_id, term->edge)) return false;
                break;
            case SOL_MIR_TERM_BRANCH:
                if (!image_value(concrete, image, term->condition)
                    || !image_edge_preflight(request, image, linkage->instance, block_id, term->true_edge)
                    || !image_edge_preflight(request, image, linkage->instance, block_id, term->false_edge)) return false;
                break;
            case SOL_MIR_TERM_RETURN:
                if (signature->result_class != SOL_MIR_RUNTIME_RESULT_UNIT
                    && !image_value(concrete, image, term->value)) return false;
                break;
            case SOL_MIR_TERM_INVOKE:
                break;
            case SOL_MIR_TERM_RESUME_FAILURE:
                break;
            case SOL_MIR_TERM_CHECK_CONTRACT:
                if (!contract_check
                    || !image_edge_preflight(request, image, linkage->instance, block_id, term->satisfied_edge)
                    || !image_edge_preflight(request, image, linkage->instance, block_id, term->violation_edge)
                    || !image_edge_preflight(request, image, linkage->instance, block_id, term->failure_edge))
                    return false;
                break;
            case SOL_MIR_TERM_CONTRACT_VIOLATION:
                if (!contract_violation) return false;
                break;
            case SOL_MIR_TERM_UNREACHABLE:
                if (!guard_failure || !scalar_guard_route(request, &requires->guard)) return false;
                break;
            case SOL_MIR_TERM_PANIC:
                if (!panic_failure || term->value != panic->value) return false;
                break;
            default: return false;
        }
    }
    return scalar_compound_invokes(request, catalog, linkage->instance, *compound_index);
}

static BinaryenExpressionRef scalar_binary(const ScalarFunction *function,
    const SolMirOperationArithmeticPlan *plan) {
    BinaryenExpressionRef left = get_value(function, plan->left);
    BinaryenExpressionRef right = plan->opcode == SOL_MIR_OPERATION_BOOL_NOT ? NULL
        : get_value(function, plan->right);
    if (left == NULL || (plan->opcode != SOL_MIR_OPERATION_BOOL_NOT && right == NULL)) return NULL;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_BOOL_NOT:
            return i64_bool(function->module, BinaryenBinary(function->module,
                BinaryenEqInt64(), left, BinaryenConst(function->module, BinaryenLiteralInt64(0))));
        case SOL_MIR_OPERATION_I64_LT: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenLtSInt64(), left, right));
        case SOL_MIR_OPERATION_I64_LE: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenLeSInt64(), left, right));
        case SOL_MIR_OPERATION_I64_GT: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenGtSInt64(), left, right));
        case SOL_MIR_OPERATION_I64_GE: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenGeSInt64(), left, right));
        case SOL_MIR_OPERATION_BOOL_AND: return BinaryenBinary(function->module,
            BinaryenAndInt64(), left, right);
        case SOL_MIR_OPERATION_BOOL_OR: return BinaryenBinary(function->module,
            BinaryenOrInt64(), left, right);
        case SOL_MIR_OPERATION_VALUE_EQ: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenEqInt64(), left, right));
        case SOL_MIR_OPERATION_VALUE_NE: return i64_bool(function->module,
            BinaryenBinary(function->module, BinaryenNeInt64(), left, right));
        default: return NULL;
    }
}

static BinaryenExpressionRef i64(const ScalarFunction *function, int64_t value) {
    return BinaryenConst(function->module, BinaryenLiteralInt64(value));
}

static BinaryenExpressionRef temporary_get(const ScalarFunction *function,
    SolMirMaterializedTemporaryId temporary) {
    size_t index = temporary_index(function, temporary);
    return index == SIZE_MAX ? NULL : BinaryenLocalGet(function->module,
        (BinaryenIndex)index, BinaryenTypeInt64());
}

static BinaryenExpressionRef checked_value(const ScalarFunction *function,
    const SolMirOperationArithmeticPlan *plan) {
    BinaryenExpressionRef left = plan->compound ? temporary_get(function, plan->previous)
        : get_value(function, plan->left);
    BinaryenExpressionRef right = (plan->opcode == SOL_MIR_OPERATION_I64_NEG) ? NULL
        : get_value(function, plan->right);
    if (left == NULL || (right == NULL && plan->opcode != SOL_MIR_OPERATION_I64_NEG))
        return NULL;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_I64_NEG: return BinaryenBinary(function->module,
            BinaryenSubInt64(), i64(function, 0), left);
        case SOL_MIR_OPERATION_I64_ADD: return BinaryenBinary(function->module,
            BinaryenAddInt64(), left, right);
        case SOL_MIR_OPERATION_I64_SUB: return BinaryenBinary(function->module,
            BinaryenSubInt64(), left, right);
        case SOL_MIR_OPERATION_I64_MUL: return BinaryenBinary(function->module,
            BinaryenMulInt64(), left, right);
        case SOL_MIR_OPERATION_I64_DIV: return BinaryenBinary(function->module,
            BinaryenDivSInt64(), left, right);
        case SOL_MIR_OPERATION_I64_REM: return BinaryenBinary(function->module,
            BinaryenRemSInt64(), left, right);
        default: return NULL;
    }
}

static BinaryenExpressionRef mul_overflow(const ScalarFunction *function,
    BinaryenExpressionRef left, BinaryenExpressionRef right) {
    BinaryenModuleRef module = function->module;
    BinaryenExpressionRef zero = i64(function, 0), minus_one = i64(function, -1);
    BinaryenExpressionRef minimum = i64(function, INT64_MIN);
    BinaryenExpressionRef maximum = i64(function, INT64_MAX);
    BinaryenExpressionRef positive_left = BinaryenBinary(module, BinaryenGtSInt64(), left, zero);
    BinaryenExpressionRef positive_right = BinaryenBinary(module, BinaryenGtSInt64(), right, zero);
    BinaryenExpressionRef positive = BinaryenIf(module, positive_right,
        BinaryenBinary(module, BinaryenGtSInt64(), left,
            BinaryenBinary(module, BinaryenDivSInt64(), maximum, right)),
        BinaryenBinary(module, BinaryenLtSInt64(), right,
            BinaryenBinary(module, BinaryenDivSInt64(), minimum, left)));
    BinaryenExpressionRef negative = BinaryenIf(module, positive_right,
        BinaryenBinary(module, BinaryenLtSInt64(), left,
            BinaryenBinary(module, BinaryenDivSInt64(), minimum, right)),
        BinaryenBinary(module, BinaryenLtSInt64(), left,
            BinaryenBinary(module, BinaryenDivSInt64(), maximum, right)));
    BinaryenExpressionRef ordinary = BinaryenIf(module, positive_left, positive, negative);
    return BinaryenIf(module, BinaryenBinary(module, BinaryenEqInt64(), left, zero),
        BinaryenConst(module, BinaryenLiteralInt32(0)), BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt64(), right, zero),
            BinaryenConst(module, BinaryenLiteralInt32(0)), BinaryenIf(module,
                BinaryenBinary(module, BinaryenEqInt64(), left, minus_one),
                BinaryenBinary(module, BinaryenEqInt64(), right, minimum), BinaryenIf(module,
                    BinaryenBinary(module, BinaryenEqInt64(), right, minus_one),
                    BinaryenBinary(module, BinaryenEqInt64(), left, minimum), ordinary))));
}

static BinaryenExpressionRef checked_overflow(const ScalarFunction *function,
    const SolMirOperationArithmeticPlan *plan) {
    BinaryenExpressionRef left = plan->compound ? temporary_get(function, plan->previous)
        : get_value(function, plan->left);
    BinaryenExpressionRef right = plan->opcode == SOL_MIR_OPERATION_I64_NEG ? NULL
        : get_value(function, plan->right);
    if (left == NULL || (right == NULL && plan->opcode != SOL_MIR_OPERATION_I64_NEG)) return NULL;
    switch (plan->opcode) {
        case SOL_MIR_OPERATION_I64_NEG:
            return BinaryenBinary(function->module, BinaryenEqInt64(), left,
                i64(function, INT64_MIN));
        case SOL_MIR_OPERATION_I64_ADD:
            return BinaryenBinary(function->module, BinaryenOrInt32(),
                BinaryenBinary(function->module, BinaryenAndInt32(),
                    BinaryenBinary(function->module, BinaryenGtSInt64(), right, i64(function, 0)),
                    BinaryenBinary(function->module, BinaryenGtSInt64(), left,
                        BinaryenBinary(function->module, BinaryenSubInt64(), i64(function, INT64_MAX), right))),
                BinaryenBinary(function->module, BinaryenAndInt32(),
                    BinaryenBinary(function->module, BinaryenLtSInt64(), right, i64(function, 0)),
                    BinaryenBinary(function->module, BinaryenLtSInt64(), left,
                        BinaryenBinary(function->module, BinaryenSubInt64(), i64(function, INT64_MIN), right))));
        case SOL_MIR_OPERATION_I64_SUB:
            return BinaryenBinary(function->module, BinaryenOrInt32(),
                BinaryenBinary(function->module, BinaryenAndInt32(),
                    BinaryenBinary(function->module, BinaryenLtSInt64(), right, i64(function, 0)),
                    BinaryenBinary(function->module, BinaryenGtSInt64(), left,
                        BinaryenBinary(function->module, BinaryenAddInt64(), i64(function, INT64_MAX), right))),
                BinaryenBinary(function->module, BinaryenAndInt32(),
                    BinaryenBinary(function->module, BinaryenGtSInt64(), right, i64(function, 0)),
                    BinaryenBinary(function->module, BinaryenLtSInt64(), left,
                        BinaryenBinary(function->module, BinaryenAddInt64(), i64(function, INT64_MIN), right))));
        case SOL_MIR_OPERATION_I64_MUL: return mul_overflow(function, left, right);
        case SOL_MIR_OPERATION_I64_DIV: case SOL_MIR_OPERATION_I64_REM:
            return BinaryenBinary(function->module, BinaryenAndInt32(),
                BinaryenBinary(function->module, BinaryenEqInt64(), left, i64(function, INT64_MIN)),
                BinaryenBinary(function->module, BinaryenEqInt64(), right, i64(function, -1)));
        default: return NULL;
    }
}

static bool scalar_edge(const ScalarFunction *function, size_t edge,
    ScalarNodes *nodes) {
    const SolMirMaterialization *materialization = &function->request->program->conventions
        ->concrete->materialization;
    if (edge >= materialization->edge_count || function->request->program->image_edges[edge].image
        != function->image_id) return false;
    const SolMirMaterializedEdge *source = &materialization->edges[edge];
    if (source->block < function->image->blocks.offset
        || source->block - function->image->blocks.offset >= function->image->blocks.count)
        return false;
    const SolMirMaterializedBlock *target = &materialization->blocks[source->block];
    if (source->arguments.count != target->parameters.count
        || source->arguments.offset > materialization->edge_value_count
        || source->arguments.count > materialization->edge_value_count - source->arguments.offset)
        return false;
    BinaryenExpressionRef *arguments = source->arguments.count == 0 ? NULL
        : allocate(source->arguments.count, sizeof *arguments);
    BinaryenIndex *destinations = source->arguments.count == 0 ? NULL
        : allocate(source->arguments.count, sizeof *destinations);
    if (source->arguments.count != 0 && (arguments == NULL || destinations == NULL)) {
        deallocate(arguments); deallocate(destinations); return false;
    }
    for (size_t i = 0; i < target->parameters.count; ++i) {
        SolMirMaterializedValueId value = materialization->edge_values[source->arguments.offset + i];
        SolMirMaterializedValueId parameter = materialization->parameter_values[
            target->parameters.offset + i];
        size_t destination = value_index(function, parameter);
        arguments[i] = get_value(function, value);
        destinations[i] = (BinaryenIndex)destination;
        if (arguments[i] == NULL || destination == SIZE_MAX) {
            deallocate(arguments); deallocate(destinations); return false;
        }
    }
    bool assigned = scalar_parallel_assign(function->module, nodes, arguments, destinations,
        source->arguments.count, function->scratch_base);
    deallocate(arguments); deallocate(destinations);
    if (!assigned) return false;
    if (!scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)function->pc,
            BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)(source->block
                - function->image->blocks.offset)))))
        || !scalar_nodes_push(nodes, BinaryenBreak(function->module, "p42.dispatch", NULL, NULL)))
        return false;
    return true;
}

static bool scalar_cleanup_emit(const ScalarFunction *function,
    const SolMirRuntimeCleanupAction *action, ScalarNodes *nodes) {
    const SolMirMaterialization *m = &function->request->program->conventions->concrete->materialization;
    size_t init = SIZE_MAX;
    switch (action->kind) {
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_TEMPORARY:
            init = temporary_init_index(function, action->target); break;
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PLACE:
            if (action->target < m->place_count)
                init = local_init_index(function, m->places[action->target].local);
            break;
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_PARAMETER:
            init = local_init_index(function, action->target); break;
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_DROP_SNAPSHOT: {
            const ScalarRequires *snapshot = scalar_snapshot_for_image(function->requires, function->image_id);
            if (!snapshot || function->snapshot == SIZE_MAX || action->target != snapshot->snapshot_plan
                || action->recipe != snapshot->snapshot_recipe || action->flags != 0
                || action->drop_path != SOL_MIR_RUNTIME_NONE) return false;
            return scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)function->snapshot, i64(function, 0)));
        }
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_SCOPE:
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_EXIT_REGION:
        case SOL_MIR_RUNTIME_CLEANUP_ACTION_PROPAGATE_FAILURE:
            return true;
        default: return false;
    }
    return init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
        (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
}

static bool scalar_step_emit(const ScalarFunction *function, size_t site_id,
    size_t event_id, ScalarNodes *nodes) {
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    if (!function->requires->max_steps || site_id >= owner->conventions->failure_site_count
        || event_id >= owner->cleanup->event_count) return false;
    size_t rank = function->requires->step_ranks[site_id];
    const SolMirRuntimeCleanupEvent *event = &owner->cleanup->events[event_id];
    const SolMirRuntimeCleanupTransition *failure = &owner->cleanup->transitions[event->transitions.offset + 1];
    ScalarNodes denied = {0};
    bool ok = rank && rank <= UINT32_MAX
        && scalar_nodes_push(&denied, BinaryenGlobalSet(function->module, P42_CODE,
            BinaryenConst(function->module, BinaryenLiteralInt32(SOL_MIR_RUNTIME_FAILURE_STEP_LIMIT))))
        && scalar_nodes_push(&denied, BinaryenGlobalSet(function->module, P42_SITE,
            BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)rank))));
    for (size_t i = 0; ok && i < failure->actions.count; ++i)
        ok = scalar_cleanup_emit(function, &owner->cleanup->actions[failure->actions.offset + i], &denied);
    if (ok) ok = scalar_nodes_push(&denied, BinaryenReturn(function->module, i64(function, 0)));
    BinaryenExpressionRef block = ok ? BinaryenBlock(function->module, NULL, denied.items,
        (BinaryenIndex)denied.count, BinaryenTypeNone()) : NULL;
    deallocate(denied.items);
    if (!ok || !block) return false;
    return scalar_nodes_push(nodes, BinaryenIf(function->module,
        BinaryenBinary(function->module, BinaryenEqInt64(),
            BinaryenLocalGet(function->module, (BinaryenIndex)function->budget, BinaryenTypeInt64()),
            i64(function, 0)), block, NULL))
        && scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)function->budget,
            BinaryenBinary(function->module, BinaryenSubInt64(),
                BinaryenLocalGet(function->module, (BinaryenIndex)function->budget, BinaryenTypeInt64()),
                i64(function, 1))));
}

static bool scalar_failure_record_index(const SolWasmScalarBuildRequest *request,
    const ScalarContracts *requires, size_t site_id, size_t *index) {
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    const SolMirConcreteProgram *concrete = conventions->concrete;
    if (site_id >= conventions->failure_site_count) return false;
    if (requires->max_steps) {
        *index = requires->step_ranks[site_id];
        return *index != 0 && *index <= UINT32_MAX;
    }
    ProvenanceRecord target;
    if (!scalar_failure_record(request, site_id, false, &target)) return false;
    size_t rank = 0;
    for (size_t i = 0; i < conventions->failure_site_count; ++i) {
        const SolMirRuntimeFailureSite *other = &conventions->failure_sites[i];
        if (!scalar_provenance_failure_site(other)) continue;
        ProvenanceRecord candidate;
        if (!scalar_failure_record(request, i, false, &candidate)) return false;
        if (provenance_order(&candidate, &target) < 0) ++rank;
    }
    return scalar_add(conventions->entry_count, concrete->linkage.callable_count, index)
        && scalar_add(*index, rank, index) && scalar_add(*index, 1, index)
        && *index <= UINT32_MAX;
}

static bool scalar_failure_emit(const ScalarFunction *function, size_t instruction,
    SolMirRuntimeFailureCode code, ScalarNodes *nodes) {
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    const SolMirRuntimeCleanup *cleanup = owner->cleanup;
    const SolMirRuntimeLoweredImageInstruction *row = &owner->image_instructions[instruction];
    if (row->cleanup_event >= cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &cleanup->events[row->cleanup_event];
    const SolMirRuntimeCleanupTransition *failure = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *candidate = &cleanup->transitions[
            event->transitions.offset + i];
        if (candidate->outcome == SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE) {
            if (failure != NULL) return false;
            failure = candidate;
        }
    }
    if (failure == NULL || failure->actions.offset > cleanup->action_count
        || failure->actions.count > cleanup->action_count - failure->actions.offset) return false;
    size_t record = 0;
    if (!scalar_failure_record_index(function->request, function->requires, row->failure_site, &record)) return false;
    if (!scalar_nodes_push(nodes, BinaryenGlobalSet(function->module, P42_CODE,
            BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)code))))
        || !scalar_nodes_push(nodes, BinaryenGlobalSet(function->module, P42_SITE,
            BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)record)))))
        return false;
    for (size_t i = 0; i < failure->actions.count; ++i)
        if (!scalar_cleanup_emit(function, &cleanup->actions[failure->actions.offset + i], nodes))
            return false;
    return scalar_nodes_push(nodes, BinaryenReturn(function->module, i64(function, 0)));
}

static bool scalar_checked_emit(const ScalarFunction *function, size_t instruction,
    const SolMirOperationArithmeticPlan *plan, size_t destination, ScalarNodes *nodes) {
    BinaryenExpressionRef overflow = checked_overflow(function, plan);
    BinaryenExpressionRef success = checked_value(function, plan);
    if (overflow == NULL || success == NULL || destination == SIZE_MAX) return false;
    ScalarNodes overflow_nodes = {0};
    bool ok = scalar_failure_emit(function, instruction,
        SOL_MIR_RUNTIME_FAILURE_INTEGER_OVERFLOW, &overflow_nodes);
    BinaryenExpressionRef overflow_body = ok ? BinaryenBlock(function->module, NULL,
        overflow_nodes.items, (BinaryenIndex)overflow_nodes.count, BinaryenTypeNone()) : NULL;
    deallocate(overflow_nodes.items);
    BinaryenExpressionRef success_set = ok ? BinaryenLocalSet(function->module,
        (BinaryenIndex)destination, success) : NULL;
    if (plan->opcode == SOL_MIR_OPERATION_I64_DIV || plan->opcode == SOL_MIR_OPERATION_I64_REM) {
        BinaryenExpressionRef divisor = get_value(function, plan->right);
        ScalarNodes zero_nodes = {0};
        ok = ok && divisor != NULL && scalar_failure_emit(function, instruction,
            SOL_MIR_RUNTIME_FAILURE_DIVISION_BY_ZERO, &zero_nodes);
        BinaryenExpressionRef zero_body = ok ? BinaryenBlock(function->module, NULL,
            zero_nodes.items, (BinaryenIndex)zero_nodes.count, BinaryenTypeNone()) : NULL;
        deallocate(zero_nodes.items);
        BinaryenExpressionRef otherwise = ok ? BinaryenIf(function->module, overflow,
            overflow_body, success_set) : NULL;
        return ok && scalar_nodes_push(nodes, BinaryenIf(function->module,
            BinaryenBinary(function->module, BinaryenEqInt64(), divisor, i64(function, 0)),
            zero_body, otherwise));
    }
    return ok && scalar_nodes_push(nodes, BinaryenIf(function->module, overflow,
        overflow_body, success_set));
}

static bool scalar_instruction_emit(const ScalarFunction *function, size_t instruction,
    ScalarNodes *nodes) {
    const SolMirConcreteProgram *concrete = function->request->program->conventions->concrete;
    const SolMirMaterialization *materialization = &concrete->materialization;
    const SolMirMaterializedInstruction *item = &materialization->instructions[instruction];
    size_t destination = value_index(function, item->result);
    size_t local, init, temporary;
    switch (item->kind) {
        case SOL_MIR_INST_CONST_TEXT: {
            const ScalarPanicLiteral *panic = scalar_panic_at(&function->requires->panics, item->block);
            return panic && panic->image == function->image_id && panic->instruction == instruction;
        }
        case SOL_MIR_INST_CONST_INT64:
            return destination != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)destination, BinaryenConst(function->module,
                    BinaryenLiteralInt64(item->integer))));
        case SOL_MIR_INST_CONST_BOOL:
            return destination != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)destination, BinaryenConst(function->module,
                    BinaryenLiteralInt64(item->boolean ? 1 : 0))));
        case SOL_MIR_INST_CONST_UNIT:
            return destination != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)destination, BinaryenConst(function->module, BinaryenLiteralInt64(0))));
        case SOL_MIR_INST_PARAMETER_LIVE:
            local = local_index(function, item->local); init = local_init_index(function, item->local);
            if (local == SIZE_MAX || init == SIZE_MAX || item->local >= materialization->local_count
                || materialization->locals[item->local].kind != SOL_MIR_MATERIALIZED_LOCAL_PARAMETER
                || materialization->locals[item->local].ordinal >= function->parameter_count) return false;
            return scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)local,
                    BinaryenLocalGet(function->module, (BinaryenIndex)materialization->locals[item->local].ordinal,
                        BinaryenTypeInt64()))) && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                    (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(1))));
        case SOL_MIR_INST_STORAGE_LIVE:
        case SOL_MIR_INST_STORAGE_DEAD:
        case SOL_MIR_INST_DROP_IF_INITIALIZED:
            init = local_init_index(function, item->local);
            return init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
        case SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED:
            init = item->place < materialization->place_count
                ? local_init_index(function, materialization->places[item->place].local) : SIZE_MAX;
            return init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
        case SOL_MIR_INST_LOAD_COPY:
        case SOL_MIR_INST_LOAD_MOVE:
        case SOL_MIR_INST_LOAD_UPDATE:
            local = item->place < materialization->place_count
                ? local_index(function, materialization->places[item->place].local) : SIZE_MAX;
            if (destination == SIZE_MAX || local == SIZE_MAX) return false;
            if (!scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)destination,
                    BinaryenLocalGet(function->module, (BinaryenIndex)local, BinaryenTypeInt64())))) return false;
            if (item->kind == SOL_MIR_INST_LOAD_MOVE) {
                init = local_init_index(function, materialization->places[item->place].local);
                return init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                    (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
            }
            return true;
        case SOL_MIR_INST_STORE:
            local = item->place < materialization->place_count
                ? local_index(function, materialization->places[item->place].local) : SIZE_MAX;
            init = item->place < materialization->place_count
                ? local_init_index(function, materialization->places[item->place].local) : SIZE_MAX;
            return local != SIZE_MAX && init != SIZE_MAX && scalar_nodes_push(nodes,
                BinaryenLocalSet(function->module, (BinaryenIndex)local, get_value(function, item->left)))
                && scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)init,
                    BinaryenConst(function->module, BinaryenLiteralInt32(1))));
        case SOL_MIR_INST_TEMPORARY_INIT:
            temporary = temporary_index(function, item->temporary);
            init = temporary_init_index(function, item->temporary);
            return temporary != SIZE_MAX && init != SIZE_MAX && scalar_nodes_push(nodes,
                BinaryenLocalSet(function->module, (BinaryenIndex)temporary, get_value(function, item->left)))
                && scalar_nodes_push(nodes, BinaryenLocalSet(function->module, (BinaryenIndex)init,
                    BinaryenConst(function->module, BinaryenLiteralInt32(1))));
        case SOL_MIR_INST_TEMPORARY_DROP:
            init = temporary_init_index(function, item->temporary);
            return init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
        case SOL_MIR_INST_EXPRESSION_RESULT:
            return destination != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)destination, get_value(function, item->left)));
        case SOL_MIR_INST_UNARY:
        case SOL_MIR_INST_BINARY:
        case SOL_MIR_INST_COMPOUND_UPDATE: {
            const SolMirOperationArithmeticPlan *plan = arithmetic_for_instruction(
                function->request, instruction);
            bool ok;
            if (plan == NULL || destination == SIZE_MAX) return false;
            if (scalar_checked_opcode(plan)) ok = scalar_checked_emit(function, instruction,
                plan, destination, nodes);
            else {
                BinaryenExpressionRef value = scalar_binary(function, plan);
                ok = value != NULL && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                    (BinaryenIndex)destination, value));
            }
            if (ok && plan->compound) {
                init = temporary_init_index(function, plan->previous);
                ok = init != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                    (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(0))));
            }
            return ok;
        }
        case SOL_MIR_INST_CAPTURE_SNAPSHOT: {
            const ScalarRequires *snapshot = scalar_snapshot_for_image(function->requires, function->image_id);
            if (!snapshot || snapshot->snapshot_instruction != instruction || function->snapshot == SIZE_MAX)
                return false;
            local = local_index(function, snapshot->snapshot_local);
            return local != SIZE_MAX && scalar_nodes_push(nodes, BinaryenLocalSet(function->module,
                (BinaryenIndex)function->snapshot, BinaryenLocalGet(function->module,
                    (BinaryenIndex)local, BinaryenTypeInt64())));
        }
        case SOL_MIR_INST_REGION_ENTER: case SOL_MIR_INST_REGION_EXIT:
        case SOL_MIR_INST_SCOPE_ENTER: case SOL_MIR_INST_SCOPE_EXIT:
            return true;
        default:
            return false;
    }
}

static bool scalar_call_emit(const ScalarFunction *function, size_t block,
    ScalarNodes *nodes) {
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    const SolMirRuntimeConventions *conventions = owner->conventions;
    const SolMirMaterialization *m = &conventions->concrete->materialization;
    const ScalarCallCatalog *call = scalar_catalog_for(function->catalog, function->image_id, block);
    if (call == NULL || call->callee_callable >= conventions->concrete->linkage.callable_count)
        return false;
    const SolMirMaterializedTerminator *term = &m->blocks[block].terminator;
    bool bounded = function->requires->recursion.present;
    size_t argument_count = call->operands.count + (bounded ? 1 : 0);
    BinaryenExpressionRef *arguments = argument_count == 0 ? NULL
        : allocate(argument_count, sizeof *arguments);
    if (argument_count != 0 && arguments == NULL) return false;
    for (size_t i = 0; i < call->operands.count; ++i) {
        const SolMirRuntimeOperand *operand = &conventions->operands[call->operands.offset + i];
        if (function->requires->inout.present
            && function->image_id == function->requires->inout.caller
            && block == function->requires->inout.block) {
            size_t local = local_index(function, function->requires->inout.local);
            arguments[i] = local == SIZE_MAX ? NULL : BinaryenLocalGet(function->module,
                (BinaryenIndex)local, BinaryenTypeInt64());
        } else arguments[i] = temporary_get(function, operand->value.id);
        if (arguments[i] == NULL) { deallocate(arguments); return false; }
    }
    if (bounded) {
        arguments[call->operands.count] = BinaryenBinary(function->module, BinaryenAddInt32(),
            BinaryenLocalGet(function->module, (BinaryenIndex)function->signature->slots.count,
                BinaryenTypeInt32()),
            BinaryenConst(function->module, BinaryenLiteralInt32(1)));
        if (arguments[call->operands.count] == NULL) { deallocate(arguments); return false; }
    }
    const char *symbol = conventions->concrete->linkage.callables[call->callee_callable].symbol.bytes;
    BinaryenExpressionRef invoke = BinaryenCall(function->module, symbol, arguments,
        (BinaryenIndex)argument_count, BinaryenTypeInt64());
    deallocate(arguments);
    if (invoke == NULL) return false;
    bool inout = function->requires->inout.present
        && function->image_id == function->requires->inout.caller
        && block == function->requires->inout.block;
    BinaryenExpressionRef invoke_statement = call->result_class == SOL_MIR_RUNTIME_RESULT_VALUE || inout
        ? BinaryenLocalSet(function->module, (BinaryenIndex)function->scratch_base, invoke)
        : BinaryenDrop(function->module, invoke);
    if (bounded || function->requires->panics.count) {
        /* Transfer the already staged values, without reevaluating operands.
         * The invoke and pending-resume routes own subsequent cleanup. */
        for (size_t i = 0; i < call->operands.count; ++i) {
            size_t init = temporary_init_index(function,
                conventions->operands[call->operands.offset + i].value.id);
            if (init == SIZE_MAX || !scalar_nodes_push(nodes,
                BinaryenLocalSet(function->module, (BinaryenIndex)init,
                    BinaryenConst(function->module, BinaryenLiteralInt32(0))))) return false;
        }
    }
    if (bounded) {
        size_t record;
        if (!scalar_failure_record_index(function->request, function->requires,
                call->failure_site, &record)) return false;
        BinaryenExpressionRef denied[] = {
            BinaryenGlobalSet(function->module, P42_CODE, BinaryenConst(function->module,
                BinaryenLiteralInt32(SOL_MIR_RUNTIME_FAILURE_CALL_DEPTH_LIMIT))),
            BinaryenGlobalSet(function->module, P42_SITE, BinaryenConst(function->module,
                BinaryenLiteralInt32((int32_t)record))),
        };
        if (!denied[0] || !denied[1] || !invoke_statement
            || !scalar_nodes_push(nodes, BinaryenIf(function->module,
                BinaryenBinary(function->module, BinaryenGeUInt32(),
                    BinaryenLocalGet(function->module, (BinaryenIndex)function->signature->slots.count,
                        BinaryenTypeInt32()),
                    BinaryenConst(function->module, BinaryenLiteralInt32(8))),
                BinaryenBlock(function->module, NULL, denied, 2, BinaryenTypeNone()),
                invoke_statement))) return false;
    } else if (!scalar_nodes_push(nodes, invoke_statement)) return false;
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[block];
    if (row->cleanup_event >= owner->cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &owner->cleanup->events[row->cleanup_event];
    const SolMirRuntimeCleanupTransition *normal = NULL, *failure = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *candidate = &owner->cleanup->transitions[
            event->transitions.offset + i];
        if (candidate->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_NORMAL) {
            if (normal != NULL || candidate->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_NORMAL
                || candidate->continuation != term->normal_edge
                || candidate->actions.offset > owner->cleanup->action_count
                || candidate->actions.count > owner->cleanup->action_count - candidate->actions.offset)
                return false;
            normal = candidate;
        } else if (candidate->edge_role == SOL_MIR_RUNTIME_CLEANUP_EDGE_CALL_FAILURE) {
            if (failure != NULL || candidate->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
                || candidate->continuation != term->failure_edge
                || candidate->actions.offset > owner->cleanup->action_count
                || candidate->actions.count > owner->cleanup->action_count - candidate->actions.offset)
                return false;
            failure = candidate;
        }
    }
    if (normal == NULL || failure == NULL) return false;
    ScalarNodes success = {0};
    bool ok = true;
    if (call->result_class == SOL_MIR_RUNTIME_RESULT_VALUE) {
        size_t result = value_index(function, call->result);
        ok = result != SIZE_MAX && scalar_nodes_push(&success, BinaryenLocalSet(function->module,
            (BinaryenIndex)result, BinaryenLocalGet(function->module,
                (BinaryenIndex)function->scratch_base, BinaryenTypeInt64())));
    }
    for (size_t i = 0; ok && i < normal->actions.count; ++i) {
        size_t id = normal->actions.offset + i;
        if (inout && id == function->requires->inout.writeback_action) {
            size_t local = local_index(function, function->requires->inout.local);
            size_t init = local_init_index(function, function->requires->inout.local);
            ok = local != SIZE_MAX && init != SIZE_MAX
                && scalar_nodes_push(&success, BinaryenLocalSet(function->module,
                    (BinaryenIndex)local, BinaryenLocalGet(function->module,
                        (BinaryenIndex)function->scratch_base, BinaryenTypeInt64())))
                && scalar_nodes_push(&success, BinaryenLocalSet(function->module,
                    (BinaryenIndex)init, BinaryenConst(function->module, BinaryenLiteralInt32(1))));
        } else ok = scalar_cleanup_emit(function, &owner->cleanup->actions[id], &success);
    }
    if (ok && inout) {
        size_t result = value_index(function, term->result);
        ok = result != SIZE_MAX && scalar_nodes_push(&success, BinaryenLocalSet(function->module,
            (BinaryenIndex)result, i64(function, 0)));
    }
    if (ok) ok = scalar_edge(function, call->normal_edge, &success);
    BinaryenExpressionRef success_body = ok ? BinaryenBlock(function->module, NULL, success.items,
        (BinaryenIndex)success.count, BinaryenTypeNone()) : NULL;
    deallocate(success.items);
    if (!ok) return false;
    ScalarNodes failed = {0};
    for (size_t i = 0; ok && i < failure->actions.count; ++i)
        ok = scalar_cleanup_emit(function,
            &owner->cleanup->actions[failure->actions.offset + i], &failed);
    if (ok) ok = scalar_edge(function, call->failure_edge, &failed);
    BinaryenExpressionRef failure_body = ok ? BinaryenBlock(function->module, NULL, failed.items,
        (BinaryenIndex)failed.count, BinaryenTypeNone()) : NULL;
    deallocate(failed.items);
    if (!ok) return false;
    BinaryenExpressionRef packet = BinaryenBinary(function->module, BinaryenNeInt32(),
        BinaryenGlobalGet(function->module, P42_CODE, BinaryenTypeInt32()),
        BinaryenConst(function->module, BinaryenLiteralInt32(0)));
    return scalar_nodes_push(nodes, BinaryenIf(function->module, packet,
        failure_body, success_body));
}

static bool scalar_resume_failure_emit(const ScalarFunction *function, size_t block,
    ScalarNodes *nodes) {
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    if (block >= owner->image_terminator_count) return false;
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[block];
    if (row->cleanup_event >= owner->cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &owner->cleanup->events[row->cleanup_event];
    const SolMirRuntimeCleanupTransition *pending = NULL;
    for (size_t i = 0; i < event->transitions.count; ++i) {
        const SolMirRuntimeCleanupTransition *candidate = &owner->cleanup->transitions[
            event->transitions.offset + i];
        if (candidate->edge_role != SOL_MIR_RUNTIME_CLEANUP_EDGE_TERMINAL_FAILURE) return false;
        if (pending != NULL || candidate->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
            || candidate->failure_source != SOL_MIR_RUNTIME_CLEANUP_FAILURE_SOURCE_PENDING
            || candidate->continuation != SOL_MIR_RUNTIME_NONE
            || candidate->actions.offset > owner->cleanup->action_count
            || candidate->actions.count > owner->cleanup->action_count - candidate->actions.offset)
            return false;
        pending = candidate;
    }
    if (pending == NULL) return false;
    for (size_t i = 0; i < pending->actions.count; ++i)
        if (!scalar_cleanup_emit(function,
                &owner->cleanup->actions[pending->actions.offset + i], nodes)) return false;
    return scalar_nodes_push(nodes, BinaryenReturn(function->module, i64(function, 0)));
}

static bool scalar_contract_transition_emit(const ScalarFunction *function,
    const SolMirRuntimeCleanupTransition *transition, ScalarNodes *nodes) {
    const SolMirRuntimeCleanup *cleanup = function->request->program->cleanup;
    for (size_t i = 0; i < transition->actions.count; ++i) {
        size_t id = transition->actions.offset + i;
        if (!scalar_cleanup_allowed(function->request, function->requires, id)) return false;
        if (cleanup->actions[id].kind == SOL_MIR_RUNTIME_CLEANUP_ACTION_CHECK_CONTRACT)
            continue; /* The authenticated check is emitted by this terminator. */
        if (!scalar_cleanup_emit(function, &cleanup->actions[id], nodes)) return false;
    }
    return scalar_edge(function, transition->continuation, nodes);
}

static BinaryenExpressionRef scalar_predicate_get(const ScalarFunction *function,
    const ScalarRequires *phase, const SolMirPredicateBody *body, size_t id) {
    const SolMirOperations *o = &function->request->program->conventions->concrete->operations;
    const SolMirPredicateValue *value = &o->predicate_values[id];
    size_t local = function->predicate_base + (id - body->values.offset);
    if (value->kind == SOL_MIR_PREDICATE_VALUE_INPUT) {
        const SolMirPredicateInput *input = &o->predicate_inputs[value->definition];
        switch (input->kind) {
            case SOL_MIR_PREDICATE_INPUT_PARAMETER: local = input->ordinal; break;
            case SOL_MIR_PREDICATE_INPUT_COMPLETE_RESULT: return get_value(function, phase->result_value);
            case SOL_MIR_PREDICATE_INPUT_SNAPSHOT: local = function->snapshot; break;
            default: return NULL;
        }
    }
    return BinaryenLocalGet(function->module, (BinaryenIndex)local, BinaryenTypeInt64());
}

static BinaryenExpressionRef scalar_predicate_expression(const ScalarFunction *function,
    const SolMirPredicateBody *body, const SolMirPredicateInstruction *inst,
    BinaryenExpressionRef left, BinaryenExpressionRef right, bool native_bool) {
    BinaryenModuleRef module = function->module;
    BinaryenExpressionRef value;
    switch (inst->kind) {
        case SOL_MIR_PREDICATE_INST_I64: return i64(function, inst->integer);
        case SOL_MIR_PREDICATE_INST_BOOL:
            return native_bool ? BinaryenConst(module, BinaryenLiteralInt32(inst->boolean))
                : i64(function, inst->boolean);
        case SOL_MIR_PREDICATE_INST_UNARY:
            if (!left) return NULL;
            value = BinaryenUnary(module, native_bool ? BinaryenEqZInt32() : BinaryenEqZInt64(), left);
            break;
        case SOL_MIR_PREDICATE_INST_BINARY: {
            if (!left || !right) return NULL;
            const SolMirOperations *o = &function->request->program->conventions->concrete->operations;
            bool i32 = native_bool && o->predicate_values[inst->left].recipe == body->output_recipe;
            BinaryenOp op;
            switch (inst->opcode) {
                case SOL_MIR_OPERATION_I64_LT: op = BinaryenLtSInt64(); break;
                case SOL_MIR_OPERATION_I64_LE: op = BinaryenLeSInt64(); break;
                case SOL_MIR_OPERATION_I64_GT: op = BinaryenGtSInt64(); break;
                case SOL_MIR_OPERATION_I64_GE: op = BinaryenGeSInt64(); break;
                case SOL_MIR_OPERATION_VALUE_EQ: op = i32 ? BinaryenEqInt32() : BinaryenEqInt64(); break;
                case SOL_MIR_OPERATION_VALUE_NE: op = i32 ? BinaryenNeInt32() : BinaryenNeInt64(); break;
                default: return NULL;
            }
            value = BinaryenBinary(module, op, left, right);
            break;
        }
        default: return NULL;
    }
    return !value || native_bool ? value : i64_bool(module, value);
}

static BinaryenExpressionRef scalar_predicate_operand(const ScalarFunction *function,
    const ScalarRequires *phase, const SolMirPredicateBody *body,
    const BinaryenExpressionRef *inline_defs, size_t id) {
    if (id == SOL_MIR_OPERATION_NONE) return NULL;
    const SolMirOperations *o = &function->request->program->conventions->concrete->operations;
    if (inline_defs && o->predicate_values[id].kind == SOL_MIR_PREDICATE_VALUE_INSTRUCTION)
        return inline_defs[id - body->values.offset];
    return scalar_predicate_get(function, phase, body, id);
}

static BinaryenExpressionRef scalar_predicate_rhs(const ScalarFunction *function,
    const ScalarRequires *phase, const SolMirPredicateBody *body, const SolMirPredicateInstruction *inst,
    const BinaryenExpressionRef *inline_defs) {
    BinaryenExpressionRef left = scalar_predicate_operand(function, phase, body, inline_defs, inst->left);
    BinaryenExpressionRef right = scalar_predicate_operand(function, phase, body, inline_defs, inst->right);
    return scalar_predicate_expression(function, body, inst, left, right, inline_defs != NULL);
}

static BinaryenExpressionRef scalar_predicate_inline_emit(const ScalarFunction *function,
    const ScalarRequires *phase, const SolMirPredicateBody *body, const SolMirPredicateBlock *block) {
    const SolMirOperations *o = &function->request->program->conventions->concrete->operations;
    BinaryenExpressionRef *defs = allocate(body->values.count, sizeof *defs);
    if (!defs) return NULL;
    bool ok = true;
    for (size_t i = 0; ok && i < block->instructions.count; ++i) {
        const SolMirPredicateInstruction *inst = &o->predicate_instructions[block->instructions.offset + i];
        BinaryenExpressionRef value = scalar_predicate_rhs(function, phase, body, inst, defs);
        defs[inst->result - body->values.offset] = value;
        ok = value != NULL;
    }
    BinaryenExpressionRef result = ok
        ? scalar_predicate_operand(function, phase, body, defs, block->terminator.value) : NULL;
    deallocate(defs);
    return result;
}

static BinaryenExpressionRef scalar_predicate_pc_set(const ScalarFunction *function, size_t index) {
    return BinaryenLocalSet(function->module, (BinaryenIndex)function->predicate_pc,
        BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)index)));
}

static BinaryenExpressionRef scalar_predicate_edge_emit(const ScalarFunction *function,
    const ScalarRequires *phase, const SolMirPredicateBody *body, size_t id) {
    const SolMirOperations *o = &function->request->program->conventions->concrete->operations;
    const SolMirPredicateEdge *edge = &o->predicate_edges[id];
    SolMirPlanSlice params = o->predicate_blocks[edge->target].parameters;
    BinaryenModuleRef module = function->module;
    ScalarNodes nodes = {0};
    bool ok = true;
    /* Capture every source before overwriting any destination. This shares
     * image-edge scratch, not the image selector or the immutable ABI slots. */
    for (size_t i = 0; ok && i < params.count; ++i)
        ok = scalar_nodes_push(&nodes, BinaryenLocalSet(module,
            (BinaryenIndex)(function->scratch_base + i), scalar_predicate_get(function, phase,
                body, o->predicate_edge_values[edge->arguments.offset + i])));
    for (size_t i = 0; ok && i < params.count; ++i)
        ok = scalar_nodes_push(&nodes, BinaryenLocalSet(module,
            (BinaryenIndex)(function->predicate_base + (params.offset - body->values.offset) + i),
            BinaryenLocalGet(module, (BinaryenIndex)(function->scratch_base + i), BinaryenTypeInt64())));
    if (ok) ok = scalar_nodes_push(&nodes, scalar_predicate_pc_set(function, edge->target - body->blocks.offset));
    BinaryenExpressionRef code = ok ? BinaryenBlock(module, NULL, nodes.items,
        (BinaryenIndex)nodes.count, BinaryenTypeNone()) : NULL;
    deallocate(nodes.items);
    return code;
}

/* Emit a single forward pass over a deterministic topological order. Only
 * the selected arm executes. There is no predicate loop or runtime CFG table. */
static BinaryenExpressionRef scalar_predicate_emit(const ScalarFunction *function,
    const ScalarRequires *phase, ScalarNodes *nodes) {
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    const SolMirOperations *o = &owner->conventions->concrete->operations;
    const SolMirPredicateBody *body = &o->predicate_bodies[phase->body];
    const SolMirPredicateBlock *ret = &o->predicate_blocks[phase->return_block];
    BinaryenModuleRef module = function->module;
    if (function->requires->inout.present) {
        /* Legacy inout observes the current formal, not the copied ABI input. */
        size_t local = local_index(function, function->requires->inout.formal);
        if (local == SIZE_MAX) return NULL;
        BinaryenExpressionRef left = BinaryenLocalGet(module, (BinaryenIndex)local, BinaryenTypeInt64());
        BinaryenExpressionRef right = i64(function, o->predicate_instructions[ret->instructions.offset].integer);
        return BinaryenBinary(module, phase->is_ensures ? BinaryenGeSInt64() : BinaryenGtSInt64(), left, right);
    }
    if (phase->predicate_inline) return scalar_predicate_inline_emit(function, phase, body, ret);
    size_t count = body->blocks.count, base = body->blocks.offset;
    size_t *indegree = allocate(count, sizeof *indegree);
    size_t *queue = allocate(count, sizeof *queue);
    bool ok = indegree && queue && scalar_nodes_push(nodes, scalar_predicate_pc_set(function, body->entry - base));
    size_t head = 0, tail = 0;
    if (ok) {
        for (size_t i = 0; i < count; ++i)
            indegree[i] = owner->predicate_blocks[base + i].incoming_edges.count;
        queue[tail++] = body->entry;
    }
    while (ok && head < tail) {
        size_t id = queue[head++];
        const SolMirPredicateBlock *block = &o->predicate_blocks[id];
        const SolMirPredicateTerminator *term = &block->terminator;
        const SolMirRuntimeLoweredPredicateBlock *row = &owner->predicate_blocks[id];
        ScalarNodes code = {0};
        for (size_t i = 0; ok && i < block->instructions.count; ++i) {
            const SolMirPredicateInstruction *inst = &o->predicate_instructions[block->instructions.offset + i];
            ok = scalar_nodes_push(&code, BinaryenLocalSet(module,
                (BinaryenIndex)(function->predicate_base + (inst->result - body->values.offset)),
                scalar_predicate_rhs(function, phase, body, inst, NULL)));
        }
        if (ok && term->kind == SOL_MIR_PREDICATE_TERM_JUMP)
            ok = scalar_nodes_push(&code, scalar_predicate_edge_emit(function, phase, body, term->edge));
        if (ok && term->kind == SOL_MIR_PREDICATE_TERM_BRANCH) {
            BinaryenExpressionRef yes = scalar_predicate_edge_emit(function, phase, body, term->true_edge);
            BinaryenExpressionRef no = scalar_predicate_edge_emit(function, phase, body, term->false_edge);
            BinaryenExpressionRef test = BinaryenUnary(module, BinaryenWrapInt64(),
                scalar_predicate_get(function, phase, body, term->condition));
            ok = yes && no && test && scalar_nodes_push(&code, BinaryenIf(module, test, yes, no));
        }
        if (ok && code.count) {
            BinaryenExpressionRef contents = BinaryenBlock(module, NULL, code.items,
                (BinaryenIndex)code.count, BinaryenTypeNone());
            BinaryenExpressionRef selector = BinaryenBinary(module, BinaryenEqInt32(),
                BinaryenLocalGet(module, (BinaryenIndex)function->predicate_pc, BinaryenTypeInt32()),
                BinaryenConst(module, BinaryenLiteralInt32((int32_t)(id - base))));
            ok = contents && selector && scalar_nodes_push(nodes, BinaryenIf(module, selector, contents, NULL));
        }
        deallocate(code.items);
        for (size_t i = 0; ok && i < row->outgoing_edges.count; ++i) {
            size_t edge = owner->predicate_outgoing_edges[row->outgoing_edges.offset + i].edge;
            size_t target = o->predicate_edges[edge].target;
            if (--indegree[target - base] == 0) queue[tail++] = target;
        }
    }
    /* Validated edges cannot leave the phase. All reachable paths end at
     * this sole Bool return, whose value is then consumed by CHECK_CONTRACT. */
    ok = ok && head == count && queue[count - 1] == phase->return_block;
    deallocate(indegree);
    deallocate(queue);
    return ok
        ? BinaryenUnary(module, BinaryenWrapInt64(), scalar_predicate_get(function, phase, body, ret->terminator.value))
        : NULL;
}

static bool scalar_contract_emit(const ScalarFunction *function, size_t block,
    ScalarNodes *nodes) {
    const ScalarRequires *r = scalar_contract_at(function->requires, function->image_id,
        block, SOL_MIR_TERM_CHECK_CONTRACT);
    if (!r || !r->present || r->block != block || r->image != function->image_id) return false;
    size_t record;
    if (!scalar_failure_record_index(function->request, function->requires, r->site, &record)) return false;
    ScalarNodes yes = {0}, no = {0};
    bool ok = scalar_contract_transition_emit(function, r->satisfied, &yes)
        && scalar_nodes_push(&no, BinaryenGlobalSet(function->module, P42_CODE,
            BinaryenConst(function->module, BinaryenLiteralInt32(
                r->is_ensures ? SOL_MIR_RUNTIME_FAILURE_ENSURE_VIOLATION
                    : SOL_MIR_RUNTIME_FAILURE_REQUIRE_VIOLATION))))
        && scalar_nodes_push(&no, BinaryenGlobalSet(function->module, P42_SITE,
            BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)record))))
        && scalar_contract_transition_emit(function, r->violation, &no);
    BinaryenExpressionRef yes_body = ok ? BinaryenBlock(function->module, NULL, yes.items,
        (BinaryenIndex)yes.count, BinaryenTypeNone()) : NULL;
    BinaryenExpressionRef no_body = ok ? BinaryenBlock(function->module, NULL, no.items,
        (BinaryenIndex)no.count, BinaryenTypeNone()) : NULL;
    deallocate(yes.items); deallocate(no.items);
    if (!ok || !yes_body || !no_body) return false;
    BinaryenExpressionRef condition = scalar_predicate_emit(function, r, nodes);
    return condition && scalar_nodes_push(nodes, BinaryenIf(function->module, condition, yes_body, no_body));
}

static bool scalar_contract_violation_emit(const ScalarFunction *function, size_t block,
    ScalarNodes *nodes) {
    const ScalarRequires *r = scalar_contract_at(function->requires, function->image_id,
        block, SOL_MIR_TERM_CONTRACT_VIOLATION);
    const SolMirRuntimeLoweredProgram *owner = function->request->program;
    if (!r || !r->present || block != r->violation_block || block >= owner->image_terminator_count)
        return false;
    const SolMirRuntimeLoweredImageTerminator *row = &owner->image_terminators[block];
    if (row->cleanup_event >= owner->cleanup->event_count) return false;
    const SolMirRuntimeCleanupEvent *event = &owner->cleanup->events[row->cleanup_event];
    if (event->transitions.count != 1 || event->transitions.offset >= owner->cleanup->transition_count)
        return false;
    const SolMirRuntimeCleanupTransition *transition = &owner->cleanup->transitions[event->transitions.offset];
    if (transition->outcome != SOL_MIR_RUNTIME_CLEANUP_OUTCOME_FAILURE
        || transition->continuation != SOL_MIR_RUNTIME_NONE
        || transition->actions.offset > owner->cleanup->action_count
        || transition->actions.count > owner->cleanup->action_count - transition->actions.offset)
        return false;
    for (size_t i = 0; i < transition->actions.count; ++i)
        if (!scalar_cleanup_emit(function, &owner->cleanup->actions[transition->actions.offset + i], nodes))
            return false;
    return scalar_nodes_push(nodes, BinaryenReturn(function->module, i64(function, 0)));
}

static bool scalar_terminator_emit(const ScalarFunction *function, size_t block,
    ScalarNodes *nodes) {
    const SolMirMaterializedTerminator *term = &function->request->program->conventions
        ->concrete->materialization.blocks[block].terminator;
    switch (term->kind) {
        case SOL_MIR_TERM_GOTO: case SOL_MIR_TERM_BREAK: case SOL_MIR_TERM_CONTINUE:
            return scalar_edge(function, term->edge, nodes);
        case SOL_MIR_TERM_BRANCH: {
            ScalarNodes left = {0}, right = {0};
            bool ok = scalar_edge(function, term->true_edge, &left)
                && scalar_edge(function, term->false_edge, &right);
            BinaryenExpressionRef condition = get_value(function, term->condition);
            BinaryenExpressionRef yes = ok ? BinaryenBlock(function->module, NULL, left.items,
                (BinaryenIndex)left.count, BinaryenTypeNone()) : NULL;
            BinaryenExpressionRef no = ok ? BinaryenBlock(function->module, NULL, right.items,
                (BinaryenIndex)right.count, BinaryenTypeNone()) : NULL;
            deallocate(left.items); deallocate(right.items);
            return ok && condition != NULL && scalar_nodes_push(nodes, BinaryenIf(function->module,
                BinaryenBinary(function->module, BinaryenNeInt64(), condition,
                    BinaryenConst(function->module, BinaryenLiteralInt64(0))), yes, no));
        }
        case SOL_MIR_TERM_RETURN: {
            bool inout = function->requires->inout.present
                && function->image_id == function->requires->inout.helper;
            BinaryenExpressionRef value = inout
                ? BinaryenLocalGet(function->module, (BinaryenIndex)function->scratch_base,
                    BinaryenTypeInt64())
                : function->signature->result_class == SOL_MIR_RUNTIME_RESULT_UNIT
                ? BinaryenConst(function->module, BinaryenLiteralInt64(0))
                : get_value(function, term->value);
            if (value == NULL) return false;
            const ScalarRequires *snapshot = scalar_snapshot_for_image(function->requires, function->image_id);
            if (snapshot || inout) {
                const SolMirRuntimeLoweredProgram *owner = function->request->program;
                const ScalarRequires *post = NULL;
                for (size_t i = 0; inout && i < function->requires->count; ++i)
                    if (function->requires->entries[i].is_ensures) post = &function->requires->entries[i];
                if (block != (inout ? (post ? post->satisfied->destination : SIZE_MAX)
                                    : snapshot->satisfied->destination)
                    || block >= owner->image_terminator_count)
                    return false;
                size_t event_id = owner->image_terminators[block].cleanup_event;
                if (event_id >= owner->cleanup->event_count) return false;
                const SolMirRuntimeCleanupEvent *event = &owner->cleanup->events[event_id];
                if (event->transitions.count != 1 || event->transitions.offset >= owner->cleanup->transition_count)
                    return false;
                const SolMirRuntimeCleanupTransition *transition = &owner->cleanup->transitions[event->transitions.offset];
                for (size_t i = 0; i < transition->actions.count; ++i)
                    if (!scalar_cleanup_emit(function, &owner->cleanup->actions[transition->actions.offset + i], nodes))
                        return false;
            }
            return scalar_nodes_push(nodes, BinaryenReturn(function->module, value));
        }
        case SOL_MIR_TERM_INVOKE:
            return function->calls_enabled && scalar_call_emit(function, block, nodes);
        case SOL_MIR_TERM_RESUME_FAILURE: {
            bool call_owned = function->catalog && function->catalog->resume_blocks[block];
            bool contract_owned = scalar_contract_at(function->requires,
                function->image_id, block, SOL_MIR_TERM_RESUME_FAILURE) != NULL;
            return call_owned != contract_owned && scalar_resume_failure_emit(function, block, nodes);
        }
        case SOL_MIR_TERM_CHECK_CONTRACT:
            return scalar_contract_emit(function, block, nodes);
        case SOL_MIR_TERM_CONTRACT_VIOLATION:
            return scalar_contract_violation_emit(function, block, nodes);
        case SOL_MIR_TERM_PANIC: {
            const ScalarPanics *panics = &function->requires->panics;
            const ScalarPanicLiteral *p = scalar_panic_at(panics, block);
            if (!p || p->image != function->image_id) return false;
            const SolMirRuntimeCleanupTransition *transition = p->failure;
            const SolMirRuntimeLoweredProgram *owner = function->request->program;
            size_t record;
            if (!scalar_failure_record_index(function->request, function->requires,
                     owner->image_terminators[block].failure_site, &record)) return false;
            size_t count = p->length + 1;
            for (size_t at = 0; at < count;) {
                uint32_t width = count - at >= 8 ? 8 : 1;
                BinaryenType type = width == 8 ? BinaryenTypeInt64() : BinaryenTypeInt32();
                uint64_t bits = 0;
                for (uint32_t b = 0; b < width; ++b)
                    bits |= (uint64_t)p->bytes[at + b] << (8 * b);
                int64_t word;
                memcpy(&word, &bits, sizeof word);
                BinaryenExpressionRef value = BinaryenConst(function->module, width == 8
                    ? BinaryenLiteralInt64(word) : BinaryenLiteralInt32((int32_t)bits));
                BinaryenExpressionRef target_address = BinaryenConst(function->module,
                    BinaryenLiteralInt32((int32_t)(panics->detail_offset + at)));
                if (!value || !target_address) return false;
                BinaryenExpressionRef store = BinaryenStore(function->module, width, 0, 1,
                    target_address, value, type, P44_MEMORY);
                if (!scalar_nodes_push(nodes, store)) return false;
                at += width;
            }
            const char *globals[] = {P44_DETAIL_LENGTH, P42_CODE, P42_SITE};
            int32_t values[] = {(int32_t)p->length, SOL_MIR_RUNTIME_FAILURE_PANIC, (int32_t)record};
            for (size_t i = 0; i < 3; ++i) {
                BinaryenExpressionRef value = BinaryenConst(function->module, BinaryenLiteralInt32(values[i]));
                if (!value || !scalar_nodes_push(nodes, BinaryenGlobalSet(function->module,
                        globals[i], value))) return false;
            }
            for (size_t i = 0; i < transition->actions.count; ++i)
                if (!scalar_cleanup_emit(function,
                    &owner->cleanup->actions[transition->actions.offset + i], nodes)) return false;
            BinaryenExpressionRef zero = i64(function, 0);
            return zero && scalar_nodes_push(nodes, BinaryenReturn(function->module, zero));
        }
        case SOL_MIR_TERM_UNREACHABLE: {
            const ScalarGuard *guard = &function->requires->guard;
            if (!guard->present || guard->image != function->image_id || guard->block != block)
                return false;
            const SolMirRuntimeCleanupTransition *transition = scalar_guard_route(function->request, guard);
            if (!transition) return false;
            const SolMirRuntimeLoweredProgram *owner = function->request->program;
            size_t record;
            if (!scalar_failure_record_index(function->request, function->requires,
                    owner->image_terminators[block].failure_site, &record)
                || !scalar_nodes_push(nodes, BinaryenGlobalSet(function->module, P42_CODE,
                    BinaryenConst(function->module, BinaryenLiteralInt32(
                        SOL_MIR_RUNTIME_FAILURE_REACHED_UNREACHABLE))))
                || !scalar_nodes_push(nodes, BinaryenGlobalSet(function->module, P42_SITE,
                    BinaryenConst(function->module, BinaryenLiteralInt32((int32_t)record)))))
                return false;
            for (size_t i = 0; i < transition->actions.count; ++i)
                if (!scalar_cleanup_emit(function,
                    &owner->cleanup->actions[transition->actions.offset + i], nodes)) return false;
            return scalar_nodes_push(nodes, BinaryenReturn(function->module, i64(function, 0)));
        }
        default:
            return false;
    }
}

static bool scalar_function_emit(const SolWasmScalarBuildRequest *request,
    BinaryenModuleRef module, size_t callable, const SolMirRuntimeSignature *signature,
    const char *name, const ScalarCallCatalogGraph *catalog, const ScalarContracts *requires) {
    const SolMirConcreteProgram *concrete = request->program->conventions->concrete;
    const SolMirMaterialization *materialization = &concrete->materialization;
    size_t image_id = concrete->linkage.callables[callable].instance;
    const SolMirMaterializedImage *image = &materialization->images[image_id];
    bool recursive = requires->recursion.present;
    size_t parameter_count = signature->slots.count + (recursive ? 1 : 0);
    size_t scratch_count, predicate_values;
    scalar_local_scratch(request, image, image_id, requires, &scratch_count, &predicate_values);
    size_t physical = 0;
    const ScalarRequires *snapshot = scalar_snapshot_for_image(requires,
        concrete->linkage.callables[callable].instance);
    if (!scalar_function_local_count(request, callable, signature, requires, &physical)
        || physical < parameter_count) return false;
    size_t variables = physical - parameter_count;
    BinaryenType *types = variables == 0 ? NULL : allocate(variables, sizeof *types);
    BinaryenType *parameters = parameter_count == 0 ? NULL
        : allocate(parameter_count, sizeof *parameters);
    if ((variables != 0 && types == NULL) || (parameter_count != 0 && parameters == NULL)) {
        deallocate(types); deallocate(parameters); return false;
    }
    size_t n = 0;
    for (; n < image->values.count + image->temporaries.count + image->locals.count
         + scratch_count + predicate_values + (snapshot != NULL ? 1 : 0) + (requires->max_steps ? 1 : 0); ++n)
        types[n] = BinaryenTypeInt64();
    for (; n < variables; ++n) types[n] = BinaryenTypeInt32();
    for (size_t i = 0; i < signature->slots.count; ++i) parameters[i] = BinaryenTypeInt64();
    if (recursive) parameters[signature->slots.count] = BinaryenTypeInt32();
    ScalarFunction function = {
        .request = request, .module = module, .image = image,
        .signature = signature, .image_id = concrete->linkage.callables[callable].instance,
        .catalog = catalog, .requires = requires, .calls_enabled = catalog != NULL,
        .parameter_count = signature->slots.count,
        .value_base = parameter_count,
        .temporary_base = parameter_count + image->values.count,
        .local_base = parameter_count + image->values.count + image->temporaries.count,
    };
    function.scratch_base = function.local_base + image->locals.count;
    function.predicate_base = function.scratch_base + scratch_count;
    size_t after_predicate = function.predicate_base + predicate_values;
    function.snapshot = snapshot ? after_predicate : SIZE_MAX;
    function.budget = after_predicate + (snapshot != NULL ? 1 : 0);
    function.temporary_init_base = function.budget + (requires->max_steps ? 1 : 0);
    function.local_init_base = function.temporary_init_base + image->temporaries.count;
    function.pc = function.local_init_base + image->locals.count;
    function.predicate_pc = function.pc + 1;
    ScalarNodes body = {0}, dispatch = {0};
    bool ok = image->entry >= image->blocks.offset
        && image->entry - image->blocks.offset < image->blocks.count;
    if (ok && requires->max_steps)
        ok = scalar_nodes_push(&body, BinaryenLocalSet(module, (BinaryenIndex)function.budget,
            i64(&function, requires->max_steps)));
    if (ok) ok = scalar_nodes_push(&body, BinaryenLocalSet(module, (BinaryenIndex)function.pc,
            BinaryenConst(module, BinaryenLiteralInt32((int32_t)(image->entry - image->blocks.offset)))));
    for (size_t b = 0; ok && b < image->blocks.count; ++b) {
        size_t block = image->blocks.offset + b;
        ScalarNodes block_nodes = {0};
        const SolMirMaterializedBlock *item = &materialization->blocks[block];
        if (requires->inout.present && function.image_id == requires->inout.helper) {
            const ScalarRequires *post = NULL;
            for (size_t i = 0; i < requires->count; ++i)
                if (requires->entries[i].is_ensures) post = &requires->entries[i];
            if (post && block == post->satisfied->destination) {
                size_t local = local_index(&function, requires->inout.formal);
                ok = local != SIZE_MAX && scalar_nodes_push(&block_nodes,
                    BinaryenLocalSet(module, (BinaryenIndex)function.scratch_base,
                        BinaryenLocalGet(module, (BinaryenIndex)local, BinaryenTypeInt64())));
            }
        }
        for (size_t i = 0; ok && i < item->instructions.count; ++i) {
            size_t instruction = item->instructions.offset + i;
            const SolMirRuntimeLoweredImageInstruction *row = &request->program->image_instructions[instruction];
            if (requires->max_steps)
                ok = scalar_step_emit(&function, row->step_failure_site, row->step_cleanup_event, &block_nodes);
            if (ok) ok = scalar_instruction_emit(&function, instruction, &block_nodes);
        }
        if (ok && requires->max_steps) {
            const SolMirRuntimeLoweredImageTerminator *row = &request->program->image_terminators[block];
            ok = scalar_step_emit(&function, row->step_failure_site, row->step_cleanup_event, &block_nodes);
        }
        if (ok) ok = scalar_terminator_emit(&function, block, &block_nodes);
        BinaryenExpressionRef contents = ok ? BinaryenBlock(module, NULL, block_nodes.items,
            (BinaryenIndex)block_nodes.count, BinaryenTypeNone()) : NULL;
        deallocate(block_nodes.items);
        if (ok) ok = scalar_nodes_push(&dispatch, BinaryenIf(module,
            BinaryenBinary(module, BinaryenEqInt32(), BinaryenLocalGet(module,
                (BinaryenIndex)function.pc, BinaryenTypeInt32()), BinaryenConst(module,
                    BinaryenLiteralInt32((int32_t)b))), contents, NULL));
    }
    if (ok) ok = scalar_nodes_push(&dispatch, BinaryenReturn(module,
        BinaryenConst(module, BinaryenLiteralInt64(0))));
    BinaryenExpressionRef loop = ok ? BinaryenLoop(module, "p42.dispatch",
        BinaryenBlock(module, NULL, dispatch.items, (BinaryenIndex)dispatch.count,
            BinaryenTypeNone())) : NULL;
    if (ok) ok = scalar_nodes_push(&body, loop);
    BinaryenExpressionRef final = ok ? BinaryenBlock(module, NULL, body.items,
        (BinaryenIndex)body.count, BinaryenTypeNone()) : NULL;
    BinaryenType parameter_type = parameter_count == 0 ? BinaryenTypeNone()
        : BinaryenTypeCreate(parameters, (BinaryenIndex)parameter_count);
    if (ok) ok = BinaryenAddFunction(module, name, parameter_type, BinaryenTypeInt64(),
        types, (BinaryenIndex)variables, final) != NULL;
    deallocate(dispatch.items); deallocate(body.items); deallocate(types); deallocate(parameters);
    return ok;
}

typedef struct { size_t callable; const SolMirLinkage *linkage; } ScalarCallableOrder;
static int callable_order_compare(const void *left, const void *right) {
    const ScalarCallableOrder *a = left, *b = right;
    return strcmp(a->linkage->callables[a->callable].symbol.bytes,
        b->linkage->callables[b->callable].symbol.bytes);
}

typedef struct { size_t entry; const SolMirRuntimeConventions *conventions; } ScalarEntryOrder;
static int entry_order_compare(const void *left, const void *right) {
    const ScalarEntryOrder *a = left, *b = right;
    return strcmp(a->conventions->entries[a->entry].symbol.bytes,
        b->conventions->entries[b->entry].symbol.bytes);
}

static bool scalar_entry_wrapper_emit(BinaryenModuleRef module,
    const SolMirRuntimeEntry *entry, const SolMirLinkage *linkage,
    const SolMirRuntimeConventions *conventions, size_t detail_offset, bool bounded) {
    if (entry->callable >= linkage->callable_count) return false;
    const SolMirRuntimeSignature *signature = signature_for(conventions, entry->callable);
    if (signature == NULL) return false;
    if (sol_mir_runtime_signature_is_owned_i64_scalars(conventions, signature)) {
        BinaryenExpressionRef zero_code = BinaryenConst(module, BinaryenLiteralInt32(0));
        if (!zero_code) return false;
        BinaryenExpressionRef set_code = BinaryenGlobalSet(module, P42_CODE, zero_code);
        if (!set_code) return false;
        BinaryenExpressionRef zero_site = BinaryenConst(module, BinaryenLiteralInt32(0));
        if (!zero_site) return false;
        BinaryenExpressionRef set_site = BinaryenGlobalSet(module, P42_SITE, zero_site);
        if (!set_site) return false;
        BinaryenExpressionRef arguments[3];
        BinaryenType parameters[2] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
        for (size_t i = 0; i < signature->slots.count; ++i) {
            arguments[i] = BinaryenLocalGet(module, (BinaryenIndex)i, BinaryenTypeInt64());
            if (!arguments[i]) return false;
        }
        if (bounded) arguments[signature->slots.count] =
            BinaryenConst(module, BinaryenLiteralInt32(1));
        BinaryenExpressionRef call = BinaryenCall(module,
            linkage->callables[entry->callable].symbol.bytes, arguments,
            (BinaryenIndex)(signature->slots.count + (bounded ? 1 : 0)), BinaryenTypeInt64());
        if (!call) return false;
        BinaryenExpressionRef result = BinaryenReturn(module, call);
        if (!result) return false;
        BinaryenExpressionRef body_items[5] = {set_code, set_site, result, NULL, NULL};
        size_t body_count = 3;
        if (detail_offset) {
            BinaryenExpressionRef zero_length = BinaryenConst(module, BinaryenLiteralInt32(0));
            if (!zero_length) return false;
            body_items[2] = BinaryenGlobalSet(module, P44_DETAIL_LENGTH, zero_length);
            if (!body_items[2]) return false;
            BinaryenExpressionRef address = BinaryenConst(module, BinaryenLiteralInt32((int32_t)detail_offset));
            BinaryenExpressionRef zero_byte = BinaryenConst(module, BinaryenLiteralInt32(0));
            if (!address || !zero_byte) return false;
            body_items[3] = BinaryenStore(module, 1, 0, 1, address, zero_byte,
                BinaryenTypeInt32(), P44_MEMORY);
            body_items[4] = result;
            if (!body_items[2] || !body_items[3]) return false;
            body_count = 5;
        }
        BinaryenExpressionRef body = BinaryenBlock(module, NULL, body_items,
            (BinaryenIndex)body_count, BinaryenTypeNone());
        BinaryenType parameter_type = BinaryenTypeCreate(parameters, (BinaryenIndex)signature->slots.count);
        if (!body || parameter_type == BinaryenTypeNone()
            || !BinaryenAddFunction(module, entry->symbol.bytes, parameter_type,
                BinaryenTypeInt64(), NULL, 0, body)) return false;
        BinaryenAddFunctionExport(module, entry->symbol.bytes, entry->symbol.bytes);
        return true;
    }
    if (signature->slots.count != 0) return false;
    BinaryenExpressionRef depth = bounded ? BinaryenConst(module, BinaryenLiteralInt32(1)) : NULL;
    BinaryenExpressionRef body_items[5] = {
        BinaryenGlobalSet(module, P42_CODE, BinaryenConst(module, BinaryenLiteralInt32(0))),
        BinaryenGlobalSet(module, P42_SITE, BinaryenConst(module, BinaryenLiteralInt32(0))),
        BinaryenReturn(module, BinaryenCall(module, linkage->callables[entry->callable].symbol.bytes,
            bounded ? &depth : NULL, bounded ? 1 : 0, BinaryenTypeInt64())),
        NULL, NULL,
    };
    if (body_items[0] == NULL || body_items[1] == NULL || body_items[2] == NULL
        || (bounded && depth == NULL))
        return false;
    size_t body_count = 3;
    if (detail_offset) {
        body_items[4] = body_items[2];
        BinaryenExpressionRef zero_length = BinaryenConst(module, BinaryenLiteralInt32(0));
        BinaryenExpressionRef address = BinaryenConst(module, BinaryenLiteralInt32((int32_t)detail_offset));
        BinaryenExpressionRef zero_byte = BinaryenConst(module, BinaryenLiteralInt32(0));
        if (!zero_length || !address || !zero_byte) return false;
        body_items[2] = BinaryenGlobalSet(module, P44_DETAIL_LENGTH, zero_length);
        body_items[3] = BinaryenStore(module, 1, 0, 1, address, zero_byte,
            BinaryenTypeInt32(), P44_MEMORY);
        if (body_items[2] == NULL || body_items[3] == NULL) return false;
        body_count = 5;
    }
    if (BinaryenAddFunction(module, entry->symbol.bytes, BinaryenTypeNone(), BinaryenTypeInt64(),
            NULL, 0, BinaryenBlock(module, NULL, body_items, (BinaryenIndex)body_count,
                BinaryenTypeNone())) == NULL) return false;
    BinaryenAddFunctionExport(module, entry->symbol.bytes, entry->symbol.bytes);
    return true;
}

static bool wasmtime_validate(const SolWasmBackendBytes *bytes) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine == NULL ? NULL : wasm_store_new(engine);
    wasm_byte_vec_t input = {bytes->count, (wasm_byte_t *)bytes->bytes};
    bool valid = store != NULL && wasm_module_validate(store, &input);
    if (store != NULL) wasm_store_delete(store);
    if (engine != NULL) wasm_engine_delete(engine);
    return valid;
}

SolWasmScalarResult sol_wasm_scalar_validate_scalar(const SolWasmBackendBytes *bytes) {
    if (bytes == NULL || bytes->bytes == NULL || bytes->count == 0)
        return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    return wasmtime_validate(bytes) ? SOL_WASM_SCALAR_OK
        : SOL_WASM_SCALAR_WASMTIME_VALIDATION_FAILED;
}

static SolWasmScalarResult scalar_build_owner(const SolWasmScalarBuildRequest *request,
    SolWasmScalarOutput *output, SolDiagnostics *diagnostics, ScalarContracts requires,
    ScalarAccounting *accounting) {
    const SolWasmScalarLimits *limits = accounting->limits;
    SolWasmScalarUsage *usage = accounting->usage;
    if (requires.max_steps && !scalar_metered_profile(request, &requires)) {
        diagnostic(diagnostics, "P4.2 rejected the metered scalar loop profile");
        return SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
    }
    if (requires.max_steps) {
        const SolMirRuntimeConventions *c = request->program->conventions;
        for (size_t i = 0; i < c->failure_site_count; ++i)
            if (c->failure_sites[i].origin_kind == SOL_MIR_RUNTIME_FAILURE_ORIGIN_IMAGE_STEP
                && !scalar_add(usage->provenance_records, 1, &usage->provenance_records))
                return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    }
    if (!scalar_usage_census(request, usage)) {
        diagnostic(diagnostics, "P4.2 scalar resource census overflowed or was inconsistent");
        return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    }
    if (!scalar_cleanup(request, &requires)) {
        diagnostic(diagnostics, "P4.2 Slice 1 rejected non-scalar cleanup");
        return SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
    }
    const SolMirLinkage *linkage = &request->program->conventions->concrete->linkage;
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    for (size_t i = 0; i < linkage->callable_count; ++i) {
        size_t locals = 0;
        if (!scalar_function_local_count(request, i, signature_for(conventions, i), &requires, &locals)
            || !scalar_add(usage->locals, locals, &usage->locals)) {
            diagnostic(diagnostics, "P4.2 scalar local census overflowed");
            return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
        }
    }
    for (size_t i = 0; i < conventions->entry_count; ++i) {
        const SolMirRuntimeEntry *entry = &conventions->entries[i];
        const SolMirRuntimeSignature *signature = &conventions->signatures[entry->signature];
        if (sol_mir_runtime_signature_is_owned_i64_scalars(conventions, signature)
            && !scalar_add(usage->locals, signature->slots.count, &usage->locals)) {
            diagnostic(diagnostics, "P4.2 scalar local census overflowed");
            return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
        }
    }
    if (usage->functions > limits->max_functions || usage->blocks > limits->max_blocks
        || usage->edges > limits->max_edges || usage->values > limits->max_values
        || usage->locals > limits->max_locals
        || usage->provenance_records > limits->max_provenance_records) {
        diagnostic(diagnostics, "P4.2 scalar Wasm resource limit exceeded");
        return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    }
    ScalarCallCatalogGraph catalog = {0};
    const ScalarCallCatalogGraph *active_catalog = NULL;
    if (request->program->conventions->call_count != 0) {
        ScalarCatalogResult catalog_result = scalar_call_catalog(request, limits, &requires, &catalog);
        if (catalog_result == SCALAR_CATALOG_RESOURCE) {
            diagnostic(diagnostics, "P4.2 scalar call catalog resource limit exceeded");
            return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
        }
        if (catalog_result == SCALAR_CATALOG_ALLOCATION) {
            diagnostic(diagnostics, "P4.2 scalar call catalog allocation failed");
            return scalar_backend_result();
        }
        if (catalog_result != SCALAR_CATALOG_VALID) {
            diagnostic(diagnostics, "P4.2 rejected an unauthenticated scalar call catalog");
            return accounting->status == SCALAR_BACKEND_OK
                ? SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE : scalar_backend_result();
        }
        if (catalog.has_cycle && !requires.count && !requires.guard.present
            && !requires.panics.count && !requires.inout.present && !requires.max_steps
            && !conventions->concrete->operations.predicate_count) {
            requires.recursion.present = true;
            const SolMirMaterialization *m = &conventions->concrete->materialization;
            unsigned char *resumes = m->block_count ? allocate(m->block_count, 1) : NULL;
            bool exact = resumes != NULL;
            for (size_t i = 0; exact && i < catalog.count; ++i) {
                const ScalarCallCatalog *call = &catalog.calls[i];
                exact = scalar_call_cleanup(request, &conventions->calls[call->call],
                    &m->blocks[call->caller_block].terminator, call->caller_image,
                    call->caller_block, resumes, true);
            }
            deallocate(resumes);
            if (!exact) {
                scalar_call_catalog_free(&catalog);
                diagnostic(diagnostics, "P4.2 rejected recursive call cleanup");
                return accounting->status == SCALAR_BACKEND_OK
                    ? SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE : scalar_backend_result();
            }
            if (!scalar_add(usage->locals, linkage->callable_count, &usage->locals)
                || usage->locals > limits->max_locals) {
                scalar_call_catalog_free(&catalog);
                diagnostic(diagnostics, "P4.2 scalar Wasm resource limit exceeded");
                return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
            }
            for (size_t i = 0; i < linkage->callable_count; ++i) {
                size_t physical = 0;
                if (!scalar_function_local_count(request, i, signature_for(conventions, i),
                        &requires, &physical) || physical > 64) {
                    scalar_call_catalog_free(&catalog);
                    diagnostic(diagnostics, "P4.2 recursive image local limit exceeded");
                    return SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
                }
            }
        }
        if (!scalar_inout_call(&requires, &catalog)
            || !scalar_catalog_failures_supported(request, &catalog, &requires)) {
            scalar_call_catalog_free(&catalog);
            diagnostic(diagnostics, "P4.2 deferred an unsupported, cyclic, or deep call closure");
            return SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
        }
        active_catalog = &catalog;
    }
    ScalarCallableOrder *callables = linkage->callable_count == 0 ? NULL
        : allocate(linkage->callable_count, sizeof *callables);
    ScalarEntryOrder *entries = conventions->entry_count == 0 ? NULL
        : allocate(conventions->entry_count, sizeof *entries);
    if ((linkage->callable_count != 0 && callables == NULL)
        || (conventions->entry_count != 0 && entries == NULL)) {
        deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
        return scalar_backend_result();
    }
    for (size_t i = 0; i < linkage->callable_count; ++i) {
        callables[i] = (ScalarCallableOrder){i, linkage};
        const SolMirRuntimeSignature *signature = signature_for(conventions, i);
        ScalarCompoundTemporary *compound_index = NULL;
        bool preflight = scalar_function_preflight(request, i, signature, active_catalog,
            &requires, &compound_index);
        deallocate(compound_index);
        if (!preflight) {
            deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
            diagnostic(diagnostics, "P4.2 Slice 1 rejected a non-infallible scalar function");
            return scalar_accounting != NULL && scalar_accounting->status != SCALAR_BACKEND_OK
                ? scalar_backend_result() : SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
        }
    }
    for (size_t i = 0; i < conventions->entry_count; ++i) {
        entries[i] = (ScalarEntryOrder){i, conventions};
        if (conventions->entries[i].callable >= linkage->callable_count) {
            deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
            return SOL_WASM_SCALAR_INVALID_INPUT;
        }
    }
    qsort(callables, linkage->callable_count, sizeof *callables, callable_order_compare);
    qsort(entries, conventions->entry_count, sizeof *entries, entry_order_compare);
    for (size_t i = 1; i < linkage->callable_count; ++i)
        if (callable_order_compare(&callables[i - 1], &callables[i]) == 0) {
            deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
            return SOL_WASM_SCALAR_INVALID_INPUT;
        }
    for (size_t i = 1; i < conventions->entry_count; ++i)
        if (entry_order_compare(&entries[i - 1], &entries[i]) == 0) {
            deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
            return SOL_WASM_SCALAR_INVALID_INPUT;
        }
    if (requires.max_steps) {
        requires.step_ranks = allocate(conventions->failure_site_count, sizeof *requires.step_ranks);
        if (!requires.step_ranks) {
            deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
            return scalar_backend_result();
        }
    }
    size_t provenance_size = 0;
    uint8_t *section = provenance(request, &provenance_size, &requires);
    if (section == NULL) { deallocate(requires.step_ranks); deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog); return scalar_backend_result(); }
    BinaryenModuleRef module = BinaryenModuleCreate();
    if (module == NULL) { deallocate(section); deallocate(requires.step_ranks); deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog); return SOL_WASM_SCALAR_ALLOCATION_FAILED; }
    BinaryenModuleSetFeatures(module, BinaryenFeatureMVP() | BinaryenFeatureMutableGlobals());
    bool ok = BinaryenAddGlobal(module, P42_CODE, BinaryenTypeInt32(), true,
        BinaryenConst(module, BinaryenLiteralInt32(0))) != NULL
        && BinaryenAddGlobal(module, P42_SITE, BinaryenTypeInt32(), true,
        BinaryenConst(module, BinaryenLiteralInt32(0))) != NULL;
    if (ok) {
        BinaryenAddGlobalExport(module, P42_CODE, SOL_WASM_SCALAR_FAILURE_CODE_EXPORT);
        BinaryenAddGlobalExport(module, P42_SITE, SOL_WASM_SCALAR_FAILURE_SITE_EXPORT);
    }
    if (ok && requires.panics.count) {
        BinaryenSetMemory(module, 1, 1, NULL, NULL, NULL, NULL, NULL, NULL,
            0, false, false, P44_MEMORY);
        BinaryenAddMemoryExport(module, P44_MEMORY, P44_MEMORY);
        BinaryenExpressionRef offset = BinaryenConst(module,
            BinaryenLiteralInt32((int32_t)requires.panics.detail_offset));
        BinaryenExpressionRef length = BinaryenConst(module, BinaryenLiteralInt32(0));
        ok = offset && length && BinaryenAddGlobal(module, P44_DETAIL_OFFSET, BinaryenTypeInt32(),
            false, offset) != NULL && BinaryenAddGlobal(module, P44_DETAIL_LENGTH, BinaryenTypeInt32(),
            true, length) != NULL;
        if (ok) {
            BinaryenAddGlobalExport(module, P44_DETAIL_OFFSET, "sol.p44.panic_detail_offset.unstable");
            BinaryenAddGlobalExport(module, P44_DETAIL_LENGTH, "sol.p44.panic_detail_length.unstable");
        }
    }
    for (size_t i = 0; ok && i < linkage->callable_count; ++i) {
        size_t callable = callables[i].callable;
        ok = scalar_function_emit(request, module, callable,
            signature_for(conventions, callable), linkage->callables[callable].symbol.bytes,
            active_catalog, &requires);
    }
    for (size_t i = 0; ok && i < conventions->entry_count; ++i) {
        const SolMirRuntimeEntry *entry = &conventions->entries[entries[i].entry];
        if (entry->callable >= linkage->callable_count) { ok = false; break; }
        ok = scalar_entry_wrapper_emit(module, entry, linkage, conventions, requires.panics.detail_offset,
            requires.recursion.present);
    }
    if (ok) BinaryenAddCustomSection(module, SOL_WASM_SCALAR_PROVENANCE_SECTION,
        (const char *)section, (BinaryenIndex)provenance_size);
    deallocate(section); deallocate(requires.step_ranks); deallocate(callables); deallocate(entries); scalar_call_catalog_free(&catalog);
    if (accounting->status != SCALAR_BACKEND_OK) {
        BinaryenModuleDispose(module);
        return scalar_backend_result();
    }
    if (!ok || !BinaryenModuleValidate(module)) {
        BinaryenModuleDispose(module);
        diagnostic(diagnostics, "Binaryen rejected scalar Wasm module");
        return SOL_WASM_SCALAR_BINARYEN_VALIDATION_FAILED;
    }
    BinaryenModuleAllocateAndWriteResult serialized = BinaryenModuleAllocateAndWrite(module, NULL);
    BinaryenModuleDispose(module);
    if (serialized.binary == NULL || serialized.binaryBytes == 0) {
        free(serialized.binary);
        return SOL_WASM_SCALAR_SERIALIZATION_FAILED;
    }
    if (serialized.binaryBytes > limits->max_output_bytes) {
        free(serialized.binary);
        return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    }
    if (!scalar_transfer_output(accounting, serialized.binaryBytes)) {
        free(serialized.binary);
        return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    }
    SolWasmBackendBytes bytes = {(uint8_t *)serialized.binary, serialized.binaryBytes};
    if (!wasmtime_validate(&bytes)) {
        free(serialized.binary);
        diagnostic(diagnostics, "Wasmtime rejected scalar Wasm module");
        return SOL_WASM_SCALAR_WASMTIME_VALIDATION_FAILED;
    }
    usage->output_bytes = bytes.count;
    output->bytes = bytes;
    output->usage = *usage;
    return SOL_WASM_SCALAR_OK;
}

static SolWasmScalarResult scalar_build(const SolWasmScalarBuildRequest *request,
    int64_t max_steps, SolWasmScalarOutput *output, SolDiagnostics *diagnostics) {
    if (output == NULL) return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    sol_wasm_scalar_output_free(output);
    if (request == NULL || request->program == NULL || request->package_directory == NULL
        || (request->limits != NULL && !limits_zero(request->limits)
            && !limits_complete(request->limits))) {
        diagnostic(diagnostics, "invalid scalar Wasm build request");
        return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    }
    SolWasmScalarLimits limits = request->limits == NULL || limits_zero(request->limits)
        ? sol_wasm_scalar_default_limits() : *request->limits;
    SolWasmScalarUsage usage = {0};
    ScalarAccounting accounting = {&limits, &usage, 0, 0, SCALAR_BACKEND_OK};
    ScalarContracts requires = {0};
    scalar_accounting = &accounting;
    SolWasmScalarResult result;
    if (!scalar_owner(request, &usage, &requires)) {
        diagnostic(diagnostics, "P4.2 requires an authenticated scalar-only closure");
        result = accounting.status == SCALAR_BACKEND_OK
            ? SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE : scalar_backend_result();
    } else {
        requires.max_steps = max_steps;
        result = scalar_build_owner(request, output, diagnostics, requires, &accounting);
    }
    deallocate(requires.panics.sites);
    scalar_accounting = NULL;
    return result;
}

SolWasmScalarResult sol_wasm_scalar_build_scalar(
    const SolWasmScalarBuildRequest *request, SolWasmScalarOutput *output,
    SolDiagnostics *diagnostics) {
    return scalar_build(request, 0, output, diagnostics);
}

SolWasmScalarResult sol_wasm_scalar_build_metered(
    const SolWasmScalarBuildRequest *request, int64_t max_steps, SolWasmScalarOutput *output,
    SolDiagnostics *diagnostics) {
    if (max_steps <= 0) {
        if (output) sol_wasm_scalar_output_free(output);
        return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    }
    return scalar_build(request, max_steps, output, diagnostics);
}

#ifdef SOL_MIR_PLAN_TEST_HOOKS
SolWasmScalarResult sol_wasm_scalar_test_call_catalog(
    const SolWasmScalarBuildRequest *request, SolWasmScalarTestCallCatalogEntry *entries,
    size_t cap, SolWasmScalarTestCallCatalog *summary) {
    if (summary == NULL || (cap != 0 && entries == NULL) || request == NULL
        || request->program == NULL || request->package_directory == NULL
        || (request->limits != NULL && !limits_zero(request->limits)
            && !limits_complete(request->limits))) return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    SolWasmScalarLimits limits = request->limits == NULL || limits_zero(request->limits)
        ? sol_wasm_scalar_default_limits() : *request->limits;
    SolWasmScalarUsage ignored = {0};
    memset(summary, 0, sizeof *summary);
    ScalarContracts requires = {0};
    ScalarAccounting accounting = {&limits, &ignored, 0, 0, SCALAR_BACKEND_OK};
    scalar_accounting = &accounting;
    bool valid = scalar_owner(request, &ignored, &requires) && scalar_cleanup(request, &requires);
    deallocate(requires.panics.sites);
    requires.panics.sites = NULL; /* The catalog only needs the profile flag. */
    SolWasmScalarResult admission = accounting.status == SCALAR_BACKEND_OK
        ? SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE : scalar_backend_result();
    scalar_accounting = NULL;
    if (!valid) return admission;
    ScalarCallCatalogGraph catalog;
    ScalarCatalogResult result = scalar_call_catalog(request, &limits, &requires, &catalog);
    if (result == SCALAR_CATALOG_RESOURCE) return SOL_WASM_SCALAR_RESOURCE_EXHAUSTED;
    if (result == SCALAR_CATALOG_ALLOCATION) return SOL_WASM_SCALAR_ALLOCATION_FAILED;
    if (result != SCALAR_CATALOG_VALID) return SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE;
    summary->calls = catalog.count;
    summary->edges = catalog.edge_count;
    summary->work_bytes = catalog.work_bytes;
    summary->longest_chain = catalog.longest_chain;
    summary->has_cycle = catalog.has_cycle;
    if (entries == NULL && cap == 0) {
        scalar_call_catalog_free(&catalog);
        return SOL_WASM_SCALAR_OK;
    }
    if (cap < catalog.count) {
        scalar_call_catalog_free(&catalog);
        return SOL_WASM_SCALAR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < catalog.count; ++i) {
        const ScalarCallCatalog *call = &catalog.calls[i];
        entries[i] = (SolWasmScalarTestCallCatalogEntry){
            call->caller_image, call->caller_block, call->call, call->callee_callable,
            call->signature, call->operands.count, call->result, call->result_class,
            call->normal_edge, call->failure_edge, call->failure_site,
            call->cyclic, call->chain_depth};
    }
    scalar_call_catalog_free(&catalog);
    return SOL_WASM_SCALAR_OK;
}

bool sol_wasm_scalar_test_call_catalog_operand(const SolWasmScalarBuildRequest *request,
    size_t call, size_t ordinal, SolMirMaterializedTemporaryId *temporary) {
    if (temporary == NULL) return false;
    SolWasmScalarTestCallCatalog summary;
    SolWasmScalarResult result = sol_wasm_scalar_test_call_catalog(request, NULL, 0, &summary);
    if (result != SOL_WASM_SCALAR_OK) return false;
    if (request == NULL || request->program == NULL || call >= summary.calls) return false;
    const SolMirRuntimeConventions *conventions = request->program->conventions;
    if (call >= conventions->call_count) return false;
    const SolMirRuntimeCall *row = &conventions->calls[call];
    if (row->operands.offset > conventions->operand_count
        || row->operands.count > conventions->operand_count - row->operands.offset
        || ordinal >= row->operands.count) return false;
    const SolMirRuntimeOperand *operand = &conventions->operands[row->operands.offset + ordinal];
    if (operand->value.kind != SOL_MIR_RUNTIME_VALUE_MATERIALIZED_TEMPORARY) return false;
    *temporary = operand->value.id;
    return true;
}

void sol_wasm_scalar_test_fail_allocation_after(size_t attempt) { fail_allocation_after = attempt; }
size_t sol_wasm_scalar_test_allocation_attempts(void) { return allocation_attempts; }
bool sol_wasm_scalar_test_parallel_moves(void) {
    BinaryenModuleRef module = BinaryenModuleCreate();
    if (module == NULL) return false;
    BinaryenModuleSetFeatures(module, BinaryenFeatureMVP());
    BinaryenType parameters[] = {BinaryenTypeInt64(), BinaryenTypeInt64()};
    ScalarNodes body = {0};
    BinaryenIndex destinations[] = {2, 3};
    BinaryenExpressionRef swap[] = {BinaryenLocalGet(module, 3, BinaryenTypeInt64()),
        BinaryenLocalGet(module, 2, BinaryenTypeInt64())};
    BinaryenExpressionRef repeated[] = {BinaryenLocalGet(module, 2, BinaryenTypeInt64()),
        BinaryenLocalGet(module, 2, BinaryenTypeInt64())};
    bool ok = scalar_nodes_push(&body, BinaryenLocalSet(module, 2,
        BinaryenLocalGet(module, 0, BinaryenTypeInt64())))
        && scalar_nodes_push(&body, BinaryenLocalSet(module, 3,
            BinaryenLocalGet(module, 1, BinaryenTypeInt64())))
        && scalar_parallel_assign(module, &body, swap, destinations, 2, 4)
        && scalar_parallel_assign(module, &body, repeated, destinations, 2, 4)
        && scalar_nodes_push(&body, BinaryenReturn(module, BinaryenBinary(module, BinaryenOrInt64(),
            BinaryenBinary(module, BinaryenShlInt64(), BinaryenLocalGet(module, 2,
                BinaryenTypeInt64()), BinaryenConst(module, BinaryenLiteralInt64(32))),
            BinaryenLocalGet(module, 3, BinaryenTypeInt64()))));
    BinaryenType variables[] = {BinaryenTypeInt64(), BinaryenTypeInt64(),
        BinaryenTypeInt64(), BinaryenTypeInt64()};
    ok = ok && BinaryenAddFunction(module, "parallel", BinaryenTypeCreate(parameters, 2),
        BinaryenTypeInt64(), variables, 4, BinaryenBlock(module, NULL, body.items,
            (BinaryenIndex)body.count, BinaryenTypeNone())) != NULL;
    deallocate(body.items);
    if (ok) BinaryenAddFunctionExport(module, "parallel", "parallel");
    if (ok) ok = BinaryenModuleValidate(module);
    BinaryenModuleAllocateAndWriteResult serialized = ok
        ? BinaryenModuleAllocateAndWrite(module, NULL)
        : (BinaryenModuleAllocateAndWriteResult){NULL, 0, NULL};
    BinaryenModuleDispose(module);
    if (serialized.binary == NULL) return false;
    wasm_engine_t *engine = wasm_engine_new(); wasm_store_t *store = engine ? wasm_store_new(engine) : NULL;
    wasm_byte_vec_t bytes = {serialized.binaryBytes, (wasm_byte_t *)serialized.binary};
    wasm_module_t *wasm = store ? wasm_module_new(store, &bytes) : NULL;
    wasm_extern_vec_t imports = WASM_EMPTY_VEC, exports = WASM_EMPTY_VEC;
    wasm_trap_t *trap = NULL; wasm_instance_t *instance = wasm ? wasm_instance_new(store, wasm, &imports, &trap) : NULL;
    ok = instance != NULL && trap == NULL;
    if (trap) wasm_trap_delete(trap);
    if (ok) {
        wasm_instance_exports(instance, &exports);
        wasm_val_t input[] = {{.kind = WASM_I64, .of.i64 = 11}, {.kind = WASM_I64, .of.i64 = 29}}, output[1];
        wasm_val_vec_t arguments = WASM_ARRAY_VEC(input), results = WASM_ARRAY_VEC(output);
        trap = exports.size == 1 ? wasm_func_call(wasm_extern_as_func(exports.data[0]), &arguments, &results) : NULL;
        ok = exports.size == 1 && trap == NULL && output[0].kind == WASM_I64
            && output[0].of.i64 == INT64_C(0x0000001d0000001d);
        if (trap) wasm_trap_delete(trap);
    }
    wasm_extern_vec_delete(&exports); if (instance) wasm_instance_delete(instance);
    if (wasm) wasm_module_delete(wasm); if (store) wasm_store_delete(store); if (engine) wasm_engine_delete(engine);
    free(serialized.binary); return ok;
}
bool sol_wasm_scalar_test_rejects_capture_snapshot(void) {
    return !scalar_instruction_kind_supported(SOL_MIR_INST_CAPTURE_SNAPSHOT);
}
bool sol_wasm_scalar_test_rejects_resume_failure(void) {
    return !scalar_terminator(&(SolMirMaterializedTerminator){
        .kind = SOL_MIR_TERM_RESUME_FAILURE});
}
bool sol_wasm_scalar_test_size_add_overflow(void) {
    size_t result = 0;
    return !scalar_add(SIZE_MAX, 1, &result) && result == 0;
}
#endif
