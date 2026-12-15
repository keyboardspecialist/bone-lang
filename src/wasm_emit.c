#include "wasm_emit_internal.h"

#include "program_description.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Module-level part of the Sol -> Wasm emitter: the instance worklist, static
 * data, entry wrappers, and serialization. The runtime routines every module
 * carries live in wasm_emit_runtime.c, concrete types and structural equality
 * in wasm_emit_types.c, and the lowering of Sol constructs in wasm_emit_body.c.
 */

#define GLOBAL_DEPTH SOL_WASM_GLOBAL_DEPTH
#define GLOBAL_HEAP SOL_WASM_GLOBAL_HEAP
#define WASM_PAGE_BYTES 65536u
#define DEFAULT_MEMORY_PAGE_LIMIT 16384u

static void sol_wasm_module_init(SolWasmModule *module) {
    if (module != NULL) memset(module, 0, sizeof(*module));
}

void sol_wasm_module_free(SolWasmModule *module) {
    if (module == NULL) return;
    for (size_t index = 0; index < module->export_count; ++index) {
        free(module->exports[index]);
    }
    free(module->exports);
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

SolWasmExpr sol_wasm_offset(SolWasmEmitter *emitter, size_t offset) {
    return sol_wasm_i32(emitter, offset > INT32_MAX ? INT32_MAX : (int32_t)offset);
}

static SolWasmExpr address_of(SolWasmEmitter *emitter, SolWasmExpr object) {
    return BinaryenUnary(emitter->module, BinaryenWrapInt64(), object);
}

SolWasmExpr sol_wasm_load(SolWasmEmitter *emitter, SolWasmExpr object, size_t slot) {
    return BinaryenLoad(emitter->module, 8, false, (uint32_t)(8 * slot), 0,
        BinaryenTypeInt64(), address_of(emitter, object), SOL_WASM_MEMORY);
}

SolWasmExpr sol_wasm_store(SolWasmEmitter *emitter, SolWasmExpr object, size_t slot,
    SolWasmExpr value) {
    return BinaryenStore(emitter->module, 8, (uint32_t)(8 * slot), 0,
        address_of(emitter, object), value, BinaryenTypeInt64(), SOL_WASM_MEMORY);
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

size_t sol_wasm_static_tag(SolWasmEmitter *emitter, size_t tag) {
    if (tag >= emitter->tag_object_count) {
        size_t count = tag + 1;
        size_t *objects = count > SIZE_MAX / sizeof(*objects) ? NULL
            : realloc(emitter->tag_objects, count * sizeof(*objects));
        if (objects == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        for (size_t index = emitter->tag_object_count; index < count; ++index) {
            objects[index] = 0;
        }
        emitter->tag_objects = objects;
        emitter->tag_object_count = count;
    }
    if (emitter->tag_objects[tag] == 0 && data_reserve(emitter, 8)) {
        emitter->tag_objects[tag] = SOL_WASM_STATIC_BASE + emitter->data_length;
        data_put_i64(emitter, (uint64_t)tag);
    }
    return emitter->tag_objects[tag];
}

/* Units */

static void *copy_items(const void *items, size_t count, size_t size) {
    void *copy = malloc(count * size);
    if (copy != NULL) memcpy(copy, items, count * size);
    return copy;
}

static const char *unit(SolWasmEmitter *emitter, SolWasmUnitKind kind,
    SolIrCallableId callable, const SolWasmTypeId *type_arguments,
    size_t type_argument_count, const SolWasmEvidence *evidence, size_t evidence_count) {
    static const char *const prefixes[] = {
        [SOL_WASM_UNIT_BODY] = "", [SOL_WASM_UNIT_OPERATION] = "op.",
        [SOL_WASM_UNIT_VALUE] = "fn.", [SOL_WASM_UNIT_REFINEMENT] = "check.",
    };
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        const SolWasmInstance *instance = &emitter->instances[index];
        if (instance->kind == kind && instance->callable == callable
            && instance->type_argument_count == type_argument_count
            && instance->evidence_count == evidence_count
            && (type_argument_count == 0 || memcmp(instance->type_arguments, type_arguments,
                type_argument_count * sizeof(*type_arguments)) == 0)
            && (evidence_count == 0 || memcmp(instance->evidence, evidence,
                evidence_count * sizeof(*evidence)) == 0)) {
            return instance->name;
        }
    }
    if (emitter->instance_count == emitter->instance_capacity) {
        size_t capacity = emitter->instance_capacity == 0
            ? 16 : emitter->instance_capacity * 2;
        SolWasmInstance *instances = capacity > SIZE_MAX / sizeof(*instances) ? NULL
            : realloc(emitter->instances, capacity * sizeof(*instances));
        if (instances == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return "sol:missing";
        }
        emitter->instances = instances;
        emitter->instance_capacity = capacity;
    }
    SolWasmInstance *instance = &emitter->instances[emitter->instance_count];
    memset(instance, 0, sizeof(*instance));
    instance->kind = kind;
    instance->callable = callable;
    if (type_argument_count != 0) {
        instance->type_arguments = copy_items(type_arguments, type_argument_count,
            sizeof(*type_arguments));
    }
    if (evidence_count != 0) {
        instance->evidence = copy_items(evidence, evidence_count, sizeof(*evidence));
    }
    if ((type_argument_count != 0 && instance->type_arguments == NULL)
        || (evidence_count != 0 && instance->evidence == NULL)) {
        free(instance->type_arguments);
        free(instance->evidence);
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return "sol:missing";
    }
    instance->type_argument_count = type_argument_count;
    instance->evidence_count = evidence_count;
    (void)snprintf(instance->name, sizeof(instance->name), "%s%.26s#%zu", prefixes[kind],
        kind == SOL_WASM_UNIT_REFINEMENT ? emitter->ir->definitions[callable].name
            : emitter->ir->callables[callable].name, emitter->instance_count);
    ++emitter->instance_count;
    /* Binaryen interns names, so the caller may use this before any regrowth. */
    return instance->name;
}

const char *sol_wasm_unit(SolWasmEmitter *emitter, SolWasmUnitKind kind,
    SolIrCallableId callable) {
    return unit(emitter, kind, callable, NULL, 0, NULL, 0);
}

const char *sol_wasm_generic_unit(SolWasmEmitter *emitter, SolIrCallableId callable,
    const SolWasmTypeId *type_arguments, size_t type_argument_count,
    const SolWasmEvidence *evidence, size_t evidence_count) {
    return unit(emitter, SOL_WASM_UNIT_BODY, callable, type_arguments,
        type_argument_count, evidence, evidence_count);
}

size_t sol_wasm_table_index(SolWasmEmitter *emitter, const char *function) {
    for (size_t index = 0; index < emitter->table_count; ++index) {
        if (strcmp(emitter->table[index], function) == 0) return index;
    }
    if (emitter->table_count == emitter->table_capacity) {
        size_t capacity = emitter->table_capacity == 0 ? 8 : emitter->table_capacity * 2;
        char (*table)[48] = capacity > SIZE_MAX / sizeof(*table) ? NULL
            : realloc(emitter->table, capacity * sizeof(*table));
        size_t *values = table == NULL || capacity > SIZE_MAX / sizeof(*values) ? NULL
            : realloc(emitter->table_values, capacity * sizeof(*values));
        if (table != NULL) emitter->table = table;
        if (values != NULL) emitter->table_values = values;
        if (table == NULL || values == NULL) {
            (void)sol_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->table_capacity = capacity;
    }
    (void)snprintf(emitter->table[emitter->table_count], sizeof(*emitter->table),
        "%s", function);
    emitter->table_values[emitter->table_count] = 0;
    return emitter->table_count++;
}

size_t sol_wasm_static_function(SolWasmEmitter *emitter, size_t table_index) {
    if (table_index >= emitter->table_count) return 0;
    if (emitter->table_values[table_index] == 0 && data_reserve(emitter, 16)) {
        emitter->table_values[table_index] = SOL_WASM_STATIC_BASE + emitter->data_length;
        data_put_i64(emitter, (uint64_t)table_index);
        data_put_i64(emitter, 0);
    }
    return emitter->table_values[table_index];
}

const char *sol_wasm_import(SolWasmEmitter *emitter, SolIrCallableId operation,
    SolSpan span) {
    const SolIr *ir = emitter->ir;
    const SolIrCallable *callable = &ir->callables[operation];
    for (size_t index = 0; index < emitter->import_count; ++index) {
        if (emitter->imports[index].operation == operation) {
            return emitter->imports[index].name;
        }
    }
    const char *capability = ir->definitions[callable->owner].name;
    size_t length = strlen(capability) + strlen(callable->name) + 2;
    char *name = malloc(length);
    if (emitter->import_count == emitter->import_capacity && name != NULL) {
        size_t capacity = emitter->import_capacity == 0 ? 8 : emitter->import_capacity * 2;
        SolWasmImport *imports = capacity > SIZE_MAX / sizeof(*imports) ? NULL
            : realloc(emitter->imports, capacity * sizeof(*imports));
        if (imports != NULL) {
            emitter->imports = imports;
            emitter->import_capacity = capacity;
        }
    }
    if (name == NULL || emitter->import_count == emitter->import_capacity) {
        free(name);
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return "sol:missing";
    }
    (void)snprintf(name, length, "%s.%s", capability, callable->name);
    for (size_t index = 0; index < emitter->import_count; ++index) {
        if (strcmp(emitter->imports[index].name, name) == 0) {
            /* Imports are named <Capability>.<operation>, which must be unique. */
            (void)sol_wasm_unsupported(emitter, span,
                "two host capabilities with the same name and operation");
        }
    }
    size_t parameter_count = callable->parameters.count + 1;
    BinaryenType *types = malloc(parameter_count * sizeof(*types));
    if (types == NULL) {
        free(name);
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return "sol:missing";
    }
    for (size_t index = 0; index < parameter_count; ++index) types[index] = BinaryenTypeInt64();
    /* The import's internal name is its external one. */
    BinaryenAddFunctionImport(emitter->module, name, SOL_WASM_IMPORT_MODULE, name,
        BinaryenTypeCreate(types, (BinaryenIndex)parameter_count), BinaryenTypeInt64());
    free(types);
    emitter->imports[emitter->import_count] = (SolWasmImport){
        .operation = operation, .name = name,
    };
    return emitter->imports[emitter->import_count++].name;
}

/* The import the entry calls for each of its data parameters. */
static const char *argument_import(SolWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->import_count; ++index) {
        if (emitter->imports[index].operation == SOL_IR_NONE) return emitter->imports[index].name;
    }
    char *name = malloc(sizeof(SOL_WASM_IMPORT_ARGUMENT));
    if (emitter->import_count == emitter->import_capacity && name != NULL) {
        size_t capacity = emitter->import_capacity == 0 ? 8 : emitter->import_capacity * 2;
        SolWasmImport *imports = realloc(emitter->imports, capacity * sizeof(*imports));
        if (imports != NULL) {
            emitter->imports = imports;
            emitter->import_capacity = capacity;
        }
    }
    if (name == NULL || emitter->import_count == emitter->import_capacity) {
        free(name);
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return "sol:missing";
    }
    memcpy(name, SOL_WASM_IMPORT_ARGUMENT, sizeof(SOL_WASM_IMPORT_ARGUMENT));
    BinaryenType position = BinaryenTypeInt64();
    BinaryenAddFunctionImport(emitter->module, name, SOL_WASM_IMPORT_MODULE, name,
        BinaryenTypeCreate(&position, 1), BinaryenTypeInt64());
    emitter->imports[emitter->import_count] = (SolWasmImport){
        .operation = SOL_IR_NONE, .name = name,
    };
    return emitter->imports[emitter->import_count++].name;
}

static void emit_unit(SolWasmEmitter *emitter, size_t index) {
    /* The unit array may move while this function's callees are queued. */
    SolWasmInstance instance = emitter->instances[index];
    const SolIr *ir = emitter->ir;
    /* A predicate check belongs to no callable; it takes one value. */
    bool refinement = instance.kind == SOL_WASM_UNIT_REFINEMENT;
    static const SolIrCallable checked = {
        .receiver = SOL_IR_NONE, .body = SOL_IR_NONE, .requirement = SOL_IR_NONE,
        .owner = SOL_IR_NONE, .capability_source = SOL_IR_NONE,
    };
    const SolIrCallable *callable = refinement ? &checked : &ir->callables[instance.callable];
    bool dispatch = instance.kind == SOL_WASM_UNIT_OPERATION
        || instance.kind == SOL_WASM_UNIT_VALUE;
    /* Dispatch units always have a leading receiver slot and a trailing span. */
    BinaryenIndex first = dispatch || callable->receiver != SOL_IR_NONE ? 1 : 0;
    BinaryenIndex values = refinement ? 1 : first + (BinaryenIndex)callable->parameters.count;
    SolWasmFunction function = {
        .emitter = emitter,
        .instance = &instance,
        .callable = callable,
        .parameter_count = values + (dispatch ? 2 : 0),
        .env = {
            .offset = callable->generic_parameters.offset,
            .arguments = instance.type_arguments,
            .count = instance.type_argument_count,
        },
        .first_parameter = first,
        .span_parameter = dispatch ? values : SOL_WASM_NO_LOCAL,
        .contract_result = SOL_WASM_NO_LOCAL,
        .refinement_self = SOL_WASM_NO_LOCAL,
        .cells = SOL_WASM_NO_LOCAL,
    };
    function.local_slots = ir->local_count == 0 ? NULL
        : malloc(ir->local_count * sizeof(*function.local_slots));
    function.token_slots = ir->local_count == 0 ? NULL
        : malloc(ir->local_count * sizeof(*function.token_slots));
    function.spare_slots = ir->local_count == 0 ? NULL
        : malloc(ir->local_count * sizeof(*function.spare_slots));
    function.snapshot_slots = ir->snapshot_count == 0 ? NULL
        : malloc(ir->snapshot_count * sizeof(*function.snapshot_slots));
    BinaryenType *parameter_types = malloc((function.parameter_count + 1)
        * sizeof(*parameter_types));
    if ((ir->local_count != 0 && (function.local_slots == NULL
                || function.token_slots == NULL || function.spare_slots == NULL))
        || (ir->snapshot_count != 0 && function.snapshot_slots == NULL)
        || parameter_types == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        goto done;
    }
    if (callable->kind == SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION) {
        function.env.has_self = true;
        function.env.self = sol_wasm_type(emitter, NULL,
            ir->definitions[callable->owner].implementation_target, callable->span);
    }
    for (size_t local = 0; local < ir->local_count; ++local) {
        function.local_slots[local] = SOL_WASM_NO_LOCAL;
        function.token_slots[local] = SOL_WASM_NO_LOCAL;
        function.spare_slots[local] = SOL_WASM_NO_LOCAL;
    }
    for (size_t snapshot = 0; snapshot < ir->snapshot_count; ++snapshot) {
        function.snapshot_slots[snapshot] = SOL_WASM_NO_LOCAL;
    }
    for (BinaryenIndex parameter = 0; parameter < function.parameter_count; ++parameter) {
        parameter_types[parameter] = parameter < values
            ? BinaryenTypeInt64() : BinaryenTypeInt32();
    }
    if (callable->receiver != SOL_IR_NONE) function.local_slots[callable->receiver] = 0;
    for (size_t parameter = 0; parameter < callable->parameters.count; ++parameter) {
        function.local_slots[ir->roots[callable->parameters.offset + parameter]]
            = first + (BinaryenIndex)parameter;
    }

    SolWasmExpr body = instance.kind == SOL_WASM_UNIT_BODY
        ? sol_wasm_lower_function(&function)
        : instance.kind == SOL_WASM_UNIT_OPERATION
            ? sol_wasm_lower_operation(&function)
            : instance.kind == SOL_WASM_UNIT_VALUE
                ? sol_wasm_lower_function_value(&function)
                : sol_wasm_lower_refinement(&function, instance.callable);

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
        BinaryenTypeCreate(parameter_types, function.parameter_count),
        BinaryenTypeInt64(), local_types, function.local_count, body);
    free(local_types);

    /*
     * Everything live in a frame is a parameter, a local, or an operand-stack
     * temporary of the expression being evaluated; lowering one Sol expression
     * never keeps more than four temporaries of its own alive.
     */
    size_t slots = function.parameter_count + function.local_count
        + 4 * function.max_expression_depth + function.max_call_operands;
    if (slots > emitter->frame_slots) emitter->frame_slots = slots;
done:
    free(parameter_types);
    free(function.snapshot_slots);
    free(function.token_slots);
    free(function.spare_slots);
    free(function.local_slots);
}

/* Entry points */

static bool entry_supported(SolWasmEmitter *emitter, const SolIrCallable *callable) {
    if ((callable->kind != SOL_IR_CALLABLE_FUNCTION && callable->kind != SOL_IR_CALLABLE_TEST)
        || callable->body == SOL_IR_NONE || callable->generic_parameters.count != 0) {
        (void)sol_wasm_unsupported(emitter, callable->span, "this kind of entry point");
        return false;
    }
    return true;
}

static bool is_capability(const SolIr *ir, SolIrTypeId type_id) {
    const SolIrType *type = &ir->types[type_id];
    return type->kind == SOL_IR_TYPE_NOMINAL && type->definition < ir->definition_count
        && ir->definitions[type->definition].kind == SOL_IR_DEFINITION_CAPABILITY;
}

static SolIrTypeId parameter_type(const SolIr *ir, const SolIrCallable *callable,
    size_t parameter) {
    return ir->locals[ir->roots[callable->parameters.offset + parameter]].type;
}

/*
 * Requests the checks of the refined values among the entry's arguments and
 * the texts that name each argument in a failure, while static data and
 * runtime routines can still be added.
 */
static void prepare_argument_checks(SolWasmEmitter *emitter, SolIrCallableId callable_id) {
    const SolIr *ir = emitter->ir;
    const SolIrCallable *callable = &ir->callables[callable_id];
    SolProgramDescription description;
    bool described = false;
    for (size_t index = 0; !emitter->failed && index < callable->parameters.count; ++index) {
        SolIrTypeId type = parameter_type(ir, callable, index);
        char name[48];
        if (is_capability(ir, type) || !sol_wasm_refinements_check(emitter,
                sol_wasm_type(emitter, NULL, type, callable->span), name, sizeof(name))) {
            continue;
        }
        const char *reason = NULL;
        if (!described && !sol_program_description_build(ir, callable_id, &description,
                &reason)) {
            (void)sol_wasm_internal_error(emitter, reason);
            return;
        }
        described = true;
        char *prefix = sol_program_argument_violation_prefix(&description, index);
        SolWasmArgumentPrefix *prefixes = realloc(emitter->argument_prefixes,
            (emitter->argument_prefix_count + 1) * sizeof(*prefixes));
        if (prefix == NULL || prefixes == NULL) {
            free(prefix);
            (void)sol_wasm_internal_error(emitter, "out of memory");
            break;
        }
        emitter->argument_prefixes = prefixes;
        prefixes[emitter->argument_prefix_count++] = (SolWasmArgumentPrefix){
            .entry = callable_id, .parameter = index,
            .prefix = sol_wasm_static_text(emitter, prefix, strlen(prefix)),
        };
        free(prefix);
        (void)sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_TEXT_CONCAT);
    }
    if (described) sol_program_description_free(&description);
}

/*
 * The exported entry: start from a clean heap, depth and failure state, get
 * the data arguments from the host and check the refined values among them,
 * then call the entry instance exactly as any other caller would.
 */
static void define_entry(SolWasmEmitter *emitter, SolIrCallableId callable_id,
    size_t heap_base, char **export_name) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    const SolIr *ir = emitter->ir;
    const SolIrCallable *callable = &ir->callables[callable_id];
    size_t count = callable->parameters.count;
    BinaryenType *types = count == 0 ? NULL : malloc(count * sizeof(*types));
    SolWasmExpr *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
    if (count != 0 && (types == NULL || arguments == NULL)) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        free(types);
        free(arguments);
        return;
    }
    /* The export takes a handle for each capability parameter. */
    size_t handles = 0;
    for (size_t index = 0; index < count; ++index) {
        handles += is_capability(ir, parameter_type(ir, callable, index));
    }
    /* After the handles: the result, the capability being boxed, what a
       check found, then one local per parameter. */
    BinaryenIndex result = (BinaryenIndex)handles;
    BinaryenIndex boxed = result + 1;
    BinaryenIndex found = result + 2;
    BinaryenIndex first = result + 3;
    SolWasmExprList body = {0};
    SolWasmExpr resets[7] = {
        BinaryenGlobalSet(module, GLOBAL_HEAP, sol_wasm_i64(emitter, (int64_t)heap_base)),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, sol_wasm_i64(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_GLOBAL_MEASURE_CYCLE, sol_wasm_i64(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_CODE, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_START, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_SPAN_END, sol_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, SOL_WASM_EXPORT_FAILURE_MESSAGE, sol_wasm_i64(emitter, 0)),
    };
    for (size_t index = 0; index < 7; ++index) {
        (void)sol_wasm_list_push(emitter, &body, resets[index]);
    }
    /* A data parameter's value comes from the host once the heap is reset. */
    size_t handle = 0;
    for (size_t index = 0; index < count; ++index) {
        SolIrTypeId type = parameter_type(ir, callable, index);
        BinaryenIndex local = first + (BinaryenIndex)index;
        if (is_capability(ir, type)) {
            /* The value is `[definition][handle]`, as for any capability. */
            types[handle] = i64;
            SolWasmExpr size = sol_wasm_i64(emitter, 16);
            SolWasmExpr box[4] = {
                BinaryenLocalSet(module, boxed, BinaryenCall(module,
                    sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_ALLOC), &size, 1, i64)),
                sol_wasm_store(emitter, BinaryenLocalGet(module, boxed, i64), 0,
                    sol_wasm_i64(emitter, (int64_t)ir->types[type].definition)),
                sol_wasm_store(emitter, BinaryenLocalGet(module, boxed, i64), 1,
                    BinaryenLocalGet(module, (BinaryenIndex)handle++, i64)),
                BinaryenLocalGet(module, boxed, i64),
            };
            (void)sol_wasm_list_push(emitter, &body, BinaryenLocalSet(module, local,
                BinaryenBlock(module, NULL, box, 4, i64)));
        } else {
            SolWasmExpr position = sol_wasm_i64(emitter, (int64_t)index);
            (void)sol_wasm_list_push(emitter, &body, BinaryenLocalSet(module, local,
                BinaryenCall(module, argument_import(emitter), &position, 1, i64)));
        }
        arguments[index] = BinaryenLocalGet(module, local, i64);
    }
    /* In parameter order, a refined value that does not hold stops the call. */
    for (size_t index = 0; index < emitter->argument_prefix_count; ++index) {
        const SolWasmArgumentPrefix *prefix = &emitter->argument_prefixes[index];
        if (prefix->entry != callable_id) continue;
        char name[48];
        (void)sol_wasm_refinements_check(emitter, sol_wasm_type(emitter, NULL,
            parameter_type(ir, callable, prefix->parameter), callable->span), name,
            sizeof(name));
        SolWasmExpr value = BinaryenLocalGet(module,
            first + (BinaryenIndex)prefix->parameter, i64);
        SolWasmExpr message[2] = {
            sol_wasm_i64(emitter, (int64_t)prefix->prefix), BinaryenLocalGet(module, found, i64),
        };
        (void)sol_wasm_list_push(emitter, &body, BinaryenLocalSet(module, found,
            BinaryenCall(module, name, &value, 1, i64)));
        (void)sol_wasm_list_push(emitter, &body, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), BinaryenLocalGet(module, found, i64),
                sol_wasm_i64(emitter, 0)),
            sol_wasm_fail_text(emitter, SOL_INTERPRETER_REFINEMENT_VIOLATION, callable->span,
                sol_wasm_data_call(emitter, SOL_WASM_RUNTIME_TEXT_CONCAT, message, 2)),
            NULL));
    }
    SolWasmExpr span[2] = {
        sol_wasm_offset(emitter, callable->span.start), sol_wasm_offset(emitter, callable->span.end),
    };
    (void)sol_wasm_list_push(emitter, &body, BinaryenCall(module,
        sol_wasm_runtime(emitter, SOL_WASM_RUNTIME_ENTER), span, 2, BinaryenTypeNone()));
    /* A failure nothing recovered from is still pending when the entry returns. */
    if (emitter->failure_used) {
        (void)sol_wasm_list_push(emitter, &body,
            BinaryenGlobalSet(module, SOL_WASM_GLOBAL_PENDING, sol_wasm_i64(emitter, 0)));
    }
    (void)sol_wasm_list_push(emitter, &body, BinaryenLocalSet(module, result,
        BinaryenCall(module, sol_wasm_unit(emitter, SOL_WASM_UNIT_BODY, callable_id),
            arguments, (BinaryenIndex)count, i64)));
    if (emitter->failure_used) {
        (void)sol_wasm_list_push(emitter, &body, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(),
                BinaryenGlobalGet(module, SOL_WASM_GLOBAL_PENDING, i64),
                sol_wasm_i64(emitter, 0)),
            BinaryenCall(module, SOL_WASM_UNHANDLED, NULL, 0, BinaryenTypeNone()), NULL));
    }
    (void)sol_wasm_list_push(emitter, &body, BinaryenLocalGet(module, result, i64));
    char name[48];
    (void)snprintf(name, sizeof(name), "entry:%zu", callable_id);
    size_t export_capacity = strlen(callable->name) + 32;
    *export_name = malloc(export_capacity);
    if (*export_name == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
    } else if (callable->kind == SOL_IR_CALLABLE_TEST) {
        (void)snprintf(*export_name, export_capacity, "test:%zu", callable_id);
    } else {
        (void)snprintf(*export_name, export_capacity, "%s", callable->name);
    }
    size_t local_count = 3 + count;
    BinaryenType *locals = malloc(local_count * sizeof(*locals));
    if (locals == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
    } else {
        for (size_t index = 0; index < local_count; ++index) locals[index] = i64;
        (void)BinaryenAddFunction(module, name,
            BinaryenTypeCreate(types, (BinaryenIndex)handles), i64, locals,
            (BinaryenIndex)local_count,
            BinaryenBlock(module, NULL, body.items, (BinaryenIndex)body.count, i64));
        if (*export_name != NULL) (void)BinaryenAddFunctionExport(module, name, *export_name);
    }
    free(locals);
    sol_wasm_list_free(&body);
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
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_MEASURE_CYCLE, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_MEASURE, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, GLOBAL_HEAP, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, (int64_t)heap_base));
    if (emitter->owner_used) {
        (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_OWNER, BinaryenTypeInt64(), true,
            sol_wasm_i64(emitter, 0));
    }
    if (emitter->spare_used) {
        (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_SPARE, BinaryenTypeInt64(), true,
            sol_wasm_i64(emitter, 0));
    }
    if (emitter->failure_used || emitter->render_used) {
        (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_RENDER, BinaryenTypeInt64(), true,
            sol_wasm_i64(emitter, 0));
    }
    if (!emitter->failure_used) return;
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_PENDING, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_PENDING_VALUE, BinaryenTypeInt64(), true,
        sol_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32(), true,
        sol_wasm_i32(emitter, 0));
    (void)BinaryenAddGlobal(module, SOL_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32(), true,
        sol_wasm_i32(emitter, 0));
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
        false, false, SOL_WASM_MEMORY);
}

/* Whether any unit is reached through dispatch rather than a direct call. */
static bool has_dispatch_units(const SolWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        if (emitter->instances[index].kind != SOL_WASM_UNIT_BODY) return true;
    }
    return false;
}

/*
 * The function table, holding every function reachable through a value. It
 * exists (possibly empty) whenever a dispatch unit could call through it.
 */
static void define_table(SolWasmEmitter *emitter) {
    size_t count = emitter->table_count;
    if (!has_dispatch_units(emitter)) return;
    (void)BinaryenAddTable(emitter->module, SOL_WASM_TABLE, (BinaryenIndex)count,
        (BinaryenIndex)count, BinaryenTypeFuncref(), NULL);
    if (count == 0) return;
    const char **names = malloc(count * sizeof(*names));
    if (names == NULL) {
        (void)sol_wasm_internal_error(emitter, "out of memory");
        return;
    }
    for (size_t index = 0; index < count; ++index) names[index] = emitter->table[index];
    (void)BinaryenAddActiveElementSegment(emitter->module, SOL_WASM_TABLE, "functions",
        names, (BinaryenIndex)count, sol_wasm_i32(emitter, 0));
    free(names);
}

static void emitter_free(SolWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        free(emitter->instances[index].type_arguments);
        free(emitter->instances[index].evidence);
    }
    free(emitter->instances);
    for (size_t index = 0; index < emitter->import_count; ++index) {
        free(emitter->imports[index].name);
    }
    free(emitter->imports);
    free(emitter->table);
    free(emitter->table_values);
    free(emitter->argument_prefixes);
    sol_wasm_types_free(emitter);
    free(emitter->tag_objects);
    free(emitter->texts);
    free(emitter->data);
    if (emitter->module != NULL) BinaryenModuleDispose(emitter->module);
}

/*
 * Largest function, in Binaryen expressions, that -O3 inlines when it makes no
 * calls. Binaryen's default (20) is just below the size of a checked
 * arithmetic routine once its failure path is inlined into it, and inlining
 * those routines is most of what optimizing buys.
 */
#define OPTIMIZE_INLINE_MAX_SIZE 40u

/*
 * Runs Binaryen's standard pipeline at -O3 without shrinking: -O3 is the level
 * at which Binaryen inlines small call-free functions, and any shrink level
 * turns that inlining off again. Binaryen's options are process-wide, so the
 * ones that could change behavior are set explicitly. Traps stay observable
 * (trapsNeverHappen off), so the stores of a failure to the exported globals
 * are neither removed nor moved past its `unreachable`.
 */
static void optimize_module(SolWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    BinaryenSetOptimizeLevel(3);
    BinaryenSetShrinkLevel(0);
    BinaryenSetFlexibleInlineMaxSize(OPTIMIZE_INLINE_MAX_SIZE);
    BinaryenSetTrapsNeverHappen(false);
    BinaryenSetDebugInfo(false);
    BinaryenModuleOptimize(module);
    if (!BinaryenModuleValidate(module)) {
        (void)sol_wasm_internal_error(emitter, "the optimized module failed validation");
        return;
    }
    /*
     * Inlining merges frames, so one function may now have more locals than
     * any function had before. Budget each frame for the largest optimized
     * function's locals on top of the largest unoptimized frame, which covers
     * the operand stack of whatever was inlined.
     */
    size_t largest = 0;
    BinaryenIndex count = BinaryenGetNumFunctions(module);
    for (BinaryenIndex index = 0; index < count; ++index) {
        size_t locals = BinaryenFunctionGetNumLocals(BinaryenGetFunctionByIndex(module, index));
        if (locals > largest) largest = locals;
    }
    emitter->frame_slots += largest;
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
        if (entry_supported(&emitter,
                &request->ir->callables[request->entries[index]])) {
            (void)sol_wasm_unit(&emitter, SOL_WASM_UNIT_BODY, request->entries[index]);
            prepare_argument_checks(&emitter, request->entries[index]);
        }
    }
    bool defined;
    do {
        while (emitter.next_instance < emitter.instance_count) {
            emit_unit(&emitter, emitter.next_instance++);
        }
        defined = sol_wasm_define_equalities(&emitter);
        defined = sol_wasm_define_refinements_checks(&emitter) || defined;
    } while (defined);
    /* Every error type is known now; rendering them requests no more units. */
    if (emitter.failure_used) {
        sol_wasm_define_unhandled(&emitter);
        while (sol_wasm_define_renderers(&emitter)) {}
    }
    sol_wasm_define_runtime(&emitter);

    /* All static data is known now; the heap starts right after it. */
    size_t heap_base = (SOL_WASM_STATIC_BASE + emitter.data_length + 7) & ~(size_t)7;
    define_globals(&emitter, heap_base);
    define_memory(&emitter, heap_base);
    define_table(&emitter);
    output->exports = request->entry_count == 0 ? NULL
        : calloc(request->entry_count, sizeof(*output->exports));
    if (request->entry_count != 0 && output->exports == NULL) {
        (void)sol_wasm_internal_error(&emitter, "out of memory");
    }
    for (size_t index = 0; !emitter.failed && index < request->entry_count; ++index) {
        define_entry(&emitter, request->entries[index], heap_base, &output->exports[index]);
        output->export_count = index + 1;
    }

    if (!emitter.failed && !BinaryenModuleValidate(emitter.module)) {
        (void)sol_wasm_internal_error(&emitter, "the generated module failed validation");
    }
    if (!emitter.failed && request->optimize) optimize_module(&emitter);
    if (!emitter.failed) {
        BinaryenModuleAllocateAndWriteResult written
            = BinaryenModuleAllocateAndWrite(emitter.module, NULL);
        free(written.sourceMap);
        if (written.binary == NULL || written.binaryBytes == 0) {
            free(written.binary);
            (void)sol_wasm_internal_error(&emitter,
                "the generated module could not be serialized");
        } else {
            /*
             * One level of Sol call depth is one body frame, plus, where the
             * program uses capabilities or function values, the dispatch
             * frames a call passes through: the operation's own and, through an
             * interface, the implementing operation's.
             */
            size_t frames = has_dispatch_units(&emitter) ? 3 : 1;
            output->bytes = written.binary;
            output->length = written.binaryBytes;
            output->frame_bytes = frames * (128 + 16 * emitter.frame_slots);
        }
    }
    bool succeeded = !emitter.failed;
    emitter_free(&emitter);
    if (!succeeded) sol_wasm_module_free(output);
    return succeeded;
}
