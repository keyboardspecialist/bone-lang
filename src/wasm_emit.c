#include "wasm_emit_internal.h"

#include "program_description.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Module-level part of the Bone -> Wasm emitter: the instance worklist, static
 * data, entry wrappers, and serialization. The runtime routines every module
 * carries live in wasm_emit_runtime.c, concrete types and structural equality
 * in wasm_emit_types.c, and the lowering of Bone constructs in wasm_emit_body.c.
 */

#define GLOBAL_DEPTH BONE_WASM_GLOBAL_DEPTH
#define GLOBAL_HEAP BONE_WASM_GLOBAL_HEAP
#define WASM_PAGE_BYTES 65536u
#define DEFAULT_MEMORY_PAGE_LIMIT 65536u

static void bone_wasm_module_init(BoneWasmModule *module) {
    if (module != NULL) memset(module, 0, sizeof(*module));
}

void bone_wasm_module_free(BoneWasmModule *module) {
    if (module == NULL) return;
    for (size_t index = 0; index < module->export_count; ++index) {
        free(module->exports[index]);
    }
    free(module->exports);
    free(module->bytes);
    memset(module, 0, sizeof(*module));
}

/* Diagnostics */

BoneWasmExpr bone_wasm_unsupported(BoneWasmEmitter *emitter, BoneSpan span, const char *what) {
    emitter->failed = true;
    (void)bone_diagnostics_add(emitter->diagnostics, BONE_WASM_UNSUPPORTED_CODE,
        BONE_SEVERITY_ERROR, span, "%s is not yet supported by the Wasm backend", what);
    return BinaryenUnreachable(emitter->module);
}

BoneWasmExpr bone_wasm_internal_error(BoneWasmEmitter *emitter, const char *message) {
    /* One internal error is enough; later ones are usually consequences. */
    if (!emitter->failed) {
        (void)bone_diagnostics_add(emitter->diagnostics, BONE_WASM_INTERNAL_CODE,
            BONE_SEVERITY_ERROR, (BoneSpan){0, 0},
            "internal Wasm backend error: %s", message);
    }
    emitter->failed = true;
    return BinaryenUnreachable(emitter->module);
}

/* Small builders */

BoneWasmExpr bone_wasm_i32(BoneWasmEmitter *emitter, int32_t value) {
    return BinaryenConst(emitter->module, BinaryenLiteralInt32(value));
}

BoneWasmExpr bone_wasm_i64(BoneWasmEmitter *emitter, int64_t value) {
    return BinaryenConst(emitter->module, BinaryenLiteralInt64(value));
}

BoneWasmExpr bone_wasm_offset(BoneWasmEmitter *emitter, size_t offset) {
    return bone_wasm_i32(emitter, offset > INT32_MAX ? INT32_MAX : (int32_t)offset);
}

static BoneWasmExpr address_of(BoneWasmEmitter *emitter, BoneWasmExpr object) {
    return BinaryenUnary(emitter->module, BinaryenWrapInt64(), object);
}

BoneWasmExpr bone_wasm_load(BoneWasmEmitter *emitter, BoneWasmExpr object, size_t slot) {
    return BinaryenLoad(emitter->module, 8, false, (uint32_t)(8 * slot), 0,
        BinaryenTypeInt64(), address_of(emitter, object), BONE_WASM_MEMORY);
}

BoneWasmExpr bone_wasm_store(BoneWasmEmitter *emitter, BoneWasmExpr object, size_t slot,
    BoneWasmExpr value) {
    return BinaryenStore(emitter->module, 8, (uint32_t)(8 * slot), 0,
        address_of(emitter, object), value, BinaryenTypeInt64(), BONE_WASM_MEMORY);
}

BoneWasmExpr bone_wasm_copy_bytes(BoneWasmEmitter *emitter, BoneWasmExpr destination,
    BoneWasmExpr source, BoneWasmExpr count) {
    return BinaryenMemoryCopy(emitter->module, address_of(emitter, destination),
        address_of(emitter, source), address_of(emitter, count), BONE_WASM_MEMORY,
        BONE_WASM_MEMORY);
}

bool bone_wasm_list_push(BoneWasmEmitter *emitter, BoneWasmExprList *list, BoneWasmExpr item) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        BoneWasmExpr *items = capacity > SIZE_MAX / sizeof(*items) ? NULL
            : realloc(list->items, capacity * sizeof(*items));
        if (items == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return false;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = item;
    return true;
}

void bone_wasm_list_free(BoneWasmExprList *list) {
    free(list->items);
    memset(list, 0, sizeof(*list));
}

/* Static data */

static bool data_reserve(BoneWasmEmitter *emitter, size_t bytes) {
    if (bytes > UINT32_MAX - BONE_WASM_STATIC_BASE - emitter->data_length) {
        (void)bone_wasm_internal_error(emitter, "static data exceeds the 32-bit address space");
        return false;
    }
    size_t required = emitter->data_length + bytes;
    if (required <= emitter->data_capacity) return true;
    size_t capacity = emitter->data_capacity == 0 ? 256 : emitter->data_capacity;
    while (capacity < required) capacity *= 2;
    uint8_t *data = realloc(emitter->data, capacity);
    if (data == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return false;
    }
    emitter->data = data;
    emitter->data_capacity = capacity;
    return true;
}

static void data_put_i64(BoneWasmEmitter *emitter, uint64_t value) {
    for (size_t byte = 0; byte < 8; ++byte) {
        emitter->data[emitter->data_length++] = (uint8_t)(value >> (8 * byte));
    }
}

/* The header of a static object, which is never counted or freed. */
static void data_put_sticky_header(BoneWasmEmitter *emitter) {
    data_put_i64(emitter, BONE_WASM_STICKY);
}

/* Lookup tables */

uint64_t bone_wasm_hash_bytes(uint64_t hash, const void *bytes, size_t length) {
    const unsigned char *cursor = bytes;
    for (size_t index = 0; index < length; ++index) {
        hash = (hash ^ cursor[index]) * UINT64_C(1099511628211);
    }
    return hash;
}

static uint64_t text_hash(const char *bytes, size_t length) {
    return bone_wasm_hash_bytes(BONE_WASM_HASH_SEED, bytes, length);
}

static uint64_t stored_text_hash(const BoneWasmEmitter *emitter, size_t index) {
    const BoneWasmStaticText *text = &emitter->texts[index];
    return text_hash((const char *)emitter->data + text->address - BONE_WASM_STATIC_BASE + 8,
        text->length);
}

static uint64_t instance_hash(BoneWasmUnitKind kind, BoneIrCallableId callable,
    const BoneWasmTypeId *type_arguments, size_t type_argument_count,
    const BoneWasmEvidence *evidence, size_t evidence_count) {
    uint64_t hash = bone_wasm_hash_bytes(BONE_WASM_HASH_SEED, &kind, sizeof(kind));
    hash = bone_wasm_hash_bytes(hash, &callable, sizeof(callable));
    if (type_argument_count != 0) {
        hash = bone_wasm_hash_bytes(hash, type_arguments, type_argument_count * sizeof(*type_arguments));
    }
    if (evidence_count != 0) hash = bone_wasm_hash_bytes(hash, evidence, evidence_count * sizeof(*evidence));
    return hash;
}

static uint64_t stored_instance_hash(const BoneWasmEmitter *emitter, size_t index) {
    const BoneWasmInstance *instance = &emitter->instances[index];
    return instance_hash(instance->kind, instance->callable, instance->type_arguments,
        instance->type_argument_count, instance->evidence, instance->evidence_count);
}

/*
 * Makes room in a table for one more of count entries, rehashing the entries
 * with stored_hash when it grows. The table is at most half full.
 */
bool bone_wasm_index_table_reserve(BoneWasmEmitter *emitter, size_t **slots, size_t *slot_count,
    size_t count, uint64_t (*stored_hash)(const BoneWasmEmitter *, size_t)) {
    if ((count + 1) * 2 <= *slot_count) return true;
    size_t grown_count = *slot_count == 0 ? 64 : *slot_count * 2;
    size_t *grown = grown_count > SIZE_MAX / sizeof(*grown) ? NULL
        : malloc(grown_count * sizeof(*grown));
    if (grown == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return false;
    }
    for (size_t slot = 0; slot < grown_count; ++slot) grown[slot] = SIZE_MAX;
    for (size_t index = 0; index < count; ++index) {
        size_t slot = (size_t)stored_hash(emitter, index) & (grown_count - 1);
        while (grown[slot] != SIZE_MAX) slot = (slot + 1) & (grown_count - 1);
        grown[slot] = index;
    }
    free(*slots);
    *slots = grown;
    *slot_count = grown_count;
    return true;
}

/* The slot an entry of this hash is in or would go in: the first that is
   empty or holds an entry for which matches says yes. */
size_t *bone_wasm_index_table_find(size_t *slots, size_t slot_count, uint64_t hash,
    bool (*matches)(const BoneWasmEmitter *, size_t, const void *),
    const BoneWasmEmitter *emitter, const void *key) {
    if (slot_count == 0) return NULL;
    size_t slot = (size_t)hash & (slot_count - 1);
    while (slots[slot] != SIZE_MAX && !matches(emitter, slots[slot], key)) {
        slot = (slot + 1) & (slot_count - 1);
    }
    return &slots[slot];
}

typedef struct {
    const char *bytes;
    size_t length;
} TextKey;

static bool text_matches(const BoneWasmEmitter *emitter, size_t index, const void *key) {
    const TextKey *text = key;
    const BoneWasmStaticText *stored = &emitter->texts[index];
    size_t start = stored->address - BONE_WASM_STATIC_BASE + 8;
    return stored->length == text->length
        && (text->length == 0 || memcmp(emitter->data + start, text->bytes, text->length) == 0);
}

typedef struct {
    BoneWasmUnitKind kind;
    BoneIrCallableId callable;
    const BoneWasmTypeId *type_arguments;
    size_t type_argument_count;
    const BoneWasmEvidence *evidence;
    size_t evidence_count;
} InstanceKey;

static bool instance_matches(const BoneWasmEmitter *emitter, size_t index, const void *key) {
    const InstanceKey *wanted = key;
    const BoneWasmInstance *instance = &emitter->instances[index];
    return instance->kind == wanted->kind && instance->callable == wanted->callable
        && instance->type_argument_count == wanted->type_argument_count
        && instance->evidence_count == wanted->evidence_count
        && (wanted->type_argument_count == 0 || memcmp(instance->type_arguments,
            wanted->type_arguments,
            wanted->type_argument_count * sizeof(*wanted->type_arguments)) == 0)
        && (wanted->evidence_count == 0 || memcmp(instance->evidence, wanted->evidence,
            wanted->evidence_count * sizeof(*wanted->evidence)) == 0);
}

size_t bone_wasm_static_text(BoneWasmEmitter *emitter, const char *bytes, size_t length) {
    if (!bone_wasm_index_table_reserve(emitter, &emitter->text_slots, &emitter->text_slot_count,
            emitter->text_count, stored_text_hash)) return 0;
    TextKey key = {bytes, length};
    size_t *found = bone_wasm_index_table_find(emitter->text_slots, emitter->text_slot_count,
        text_hash(bytes, length), text_matches, emitter, &key);
    if (*found != SIZE_MAX) return emitter->texts[*found].address;
    if (emitter->text_count == emitter->text_capacity) {
        size_t capacity = emitter->text_capacity == 0 ? 16 : emitter->text_capacity * 2;
        BoneWasmStaticText *texts = capacity > SIZE_MAX / sizeof(*texts) ? NULL
            : realloc(emitter->texts, capacity * sizeof(*texts));
        if (texts == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->texts = texts;
        emitter->text_capacity = capacity;
    }
    /* [header][length: i64][bytes...], padded so every object starts 8-aligned. */
    size_t padded = length > SIZE_MAX - 7 ? SIZE_MAX : (length + 7) & ~(size_t)7;
    if (padded > UINT32_MAX || !data_reserve(emitter, 16 + padded)) return 0;
    data_put_sticky_header(emitter);
    size_t address = BONE_WASM_STATIC_BASE + emitter->data_length;
    data_put_i64(emitter, (uint64_t)length);
    if (length != 0) memcpy(emitter->data + emitter->data_length, bytes, length);
    memset(emitter->data + emitter->data_length + length, 0, padded - length);
    emitter->data_length += padded;
    *found = emitter->text_count;
    emitter->texts[emitter->text_count++] = (BoneWasmStaticText){address, length};
    return address;
}

size_t bone_wasm_static_tag(BoneWasmEmitter *emitter, size_t tag) {
    if (tag >= emitter->tag_object_count) {
        size_t count = tag + 1;
        size_t *objects = count > SIZE_MAX / sizeof(*objects) ? NULL
            : realloc(emitter->tag_objects, count * sizeof(*objects));
        if (objects == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        for (size_t index = emitter->tag_object_count; index < count; ++index) {
            objects[index] = 0;
        }
        emitter->tag_objects = objects;
        emitter->tag_object_count = count;
    }
    if (emitter->tag_objects[tag] == 0 && data_reserve(emitter, 16)) {
        data_put_sticky_header(emitter);
        emitter->tag_objects[tag] = BONE_WASM_STATIC_BASE + emitter->data_length;
        data_put_i64(emitter, (uint64_t)tag);
    }
    return emitter->tag_objects[tag];
}

size_t bone_wasm_static_shape(BoneWasmEmitter *emitter, const uint64_t *words, size_t count) {
    /* A module has a few dozen shapes; equal ones share their entry. */
    for (size_t index = 0; index < emitter->shape_count; ++index) {
        size_t offset = emitter->shapes[index] - BONE_WASM_STATIC_BASE;
        bool same = offset + 8 * count <= emitter->data_length;
        for (size_t word = 0; same && word < count; ++word) {
            uint64_t stored = 0;
            for (size_t byte = 0; byte < 8; ++byte) {
                stored |= (uint64_t)emitter->data[offset + 8 * word + byte] << (8 * byte);
            }
            same = stored == words[word];
        }
        if (same) return emitter->shapes[index] / 8;
    }
    if (emitter->shape_count == emitter->shape_capacity) {
        size_t capacity = emitter->shape_capacity == 0 ? 16 : emitter->shape_capacity * 2;
        size_t *shapes = capacity > SIZE_MAX / sizeof(*shapes) ? NULL
            : realloc(emitter->shapes, capacity * sizeof(*shapes));
        if (shapes == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->shapes = shapes;
        emitter->shape_capacity = capacity;
    }
    if (!data_reserve(emitter, 8 * count)) return 0;
    size_t address = BONE_WASM_STATIC_BASE + emitter->data_length;
    if (address / 8 >= (size_t)1 << 24) {
        (void)bone_wasm_internal_error(emitter, "too much static data for a shape");
        return 0;
    }
    for (size_t word = 0; word < count; ++word) data_put_i64(emitter, words[word]);
    emitter->shapes[emitter->shape_count++] = address;
    return address / 8;
}

/* Units */

static void *copy_items(const void *items, size_t count, size_t size) {
    void *copy = malloc(count * size);
    if (copy != NULL) memcpy(copy, items, count * size);
    return copy;
}

static const char *unit(BoneWasmEmitter *emitter, BoneWasmUnitKind kind,
    BoneIrCallableId callable, const BoneWasmTypeId *type_arguments,
    size_t type_argument_count, const BoneWasmEvidence *evidence, size_t evidence_count) {
    static const char *const prefixes[] = {
        [BONE_WASM_UNIT_BODY] = "", [BONE_WASM_UNIT_OPERATION] = "op.",
        [BONE_WASM_UNIT_VALUE] = "fn.", [BONE_WASM_UNIT_REFINEMENT] = "check.",
    };
    if (!bone_wasm_index_table_reserve(emitter, &emitter->instance_slots,
            &emitter->instance_slot_count, emitter->instance_count, stored_instance_hash)) {
        return "bone:missing";
    }
    InstanceKey key = {kind, callable, type_arguments, type_argument_count,
        evidence, evidence_count};
    size_t *found = bone_wasm_index_table_find(emitter->instance_slots, emitter->instance_slot_count,
        instance_hash(kind, callable, type_arguments, type_argument_count,
            evidence, evidence_count), instance_matches, emitter, &key);
    if (*found != SIZE_MAX) return emitter->instances[*found].name;
    if (emitter->instance_count == emitter->instance_capacity) {
        size_t capacity = emitter->instance_capacity == 0
            ? 16 : emitter->instance_capacity * 2;
        BoneWasmInstance *instances = capacity > SIZE_MAX / sizeof(*instances) ? NULL
            : realloc(emitter->instances, capacity * sizeof(*instances));
        if (instances == NULL) {
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return "bone:missing";
        }
        emitter->instances = instances;
        emitter->instance_capacity = capacity;
    }
    BoneWasmInstance *instance = &emitter->instances[emitter->instance_count];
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
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return "bone:missing";
    }
    instance->type_argument_count = type_argument_count;
    instance->evidence_count = evidence_count;
    (void)snprintf(instance->name, sizeof(instance->name), "%s%.26s#%zu", prefixes[kind],
        kind == BONE_WASM_UNIT_REFINEMENT ? emitter->ir->definitions[callable].name
            : emitter->ir->callables[callable].name, emitter->instance_count);
    *found = emitter->instance_count;
    ++emitter->instance_count;
    /* Binaryen interns names, so the caller may use this before any regrowth. */
    return instance->name;
}

const char *bone_wasm_unit(BoneWasmEmitter *emitter, BoneWasmUnitKind kind,
    BoneIrCallableId callable) {
    return unit(emitter, kind, callable, NULL, 0, NULL, 0);
}

const char *bone_wasm_generic_unit(BoneWasmEmitter *emitter, BoneIrCallableId callable,
    const BoneWasmTypeId *type_arguments, size_t type_argument_count,
    const BoneWasmEvidence *evidence, size_t evidence_count) {
    return unit(emitter, BONE_WASM_UNIT_BODY, callable, type_arguments,
        type_argument_count, evidence, evidence_count);
}

const char *bone_wasm_value_unit(BoneWasmEmitter *emitter, BoneIrCallableId callable,
    const BoneWasmTypeId *type_arguments, size_t type_argument_count,
    const BoneWasmEvidence *evidence, size_t evidence_count) {
    return unit(emitter, BONE_WASM_UNIT_VALUE, callable, type_arguments,
        type_argument_count, evidence, evidence_count);
}

size_t bone_wasm_table_index(BoneWasmEmitter *emitter, const char *function) {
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
            (void)bone_wasm_internal_error(emitter, "out of memory");
            return 0;
        }
        emitter->table_capacity = capacity;
    }
    (void)snprintf(emitter->table[emitter->table_count], sizeof(*emitter->table),
        "%s", function);
    emitter->table_values[emitter->table_count] = 0;
    return emitter->table_count++;
}

size_t bone_wasm_static_function(BoneWasmEmitter *emitter, size_t table_index) {
    if (table_index >= emitter->table_count) return 0;
    if (emitter->table_values[table_index] == 0 && data_reserve(emitter, 24)) {
        data_put_sticky_header(emitter);
        emitter->table_values[table_index] = BONE_WASM_STATIC_BASE + emitter->data_length;
        data_put_i64(emitter, (uint64_t)table_index);
        data_put_i64(emitter, 0);
    }
    return emitter->table_values[table_index];
}

const char *bone_wasm_import(BoneWasmEmitter *emitter, BoneIrCallableId operation,
    BoneSpan span) {
    const BoneIr *ir = emitter->ir;
    const BoneIrCallable *callable = &ir->callables[operation];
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
        BoneWasmImport *imports = capacity > SIZE_MAX / sizeof(*imports) ? NULL
            : realloc(emitter->imports, capacity * sizeof(*imports));
        if (imports != NULL) {
            emitter->imports = imports;
            emitter->import_capacity = capacity;
        }
    }
    if (name == NULL || emitter->import_count == emitter->import_capacity) {
        free(name);
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return "bone:missing";
    }
    (void)snprintf(name, length, "%s.%s", capability, callable->name);
    for (size_t index = 0; index < emitter->import_count; ++index) {
        if (strcmp(emitter->imports[index].name, name) == 0) {
            /* Imports are named <Capability>.<operation>, which must be unique. */
            (void)bone_wasm_unsupported(emitter, span,
                "two host capabilities with the same name and operation");
        }
    }
    size_t parameter_count = callable->parameters.count + 1;
    BinaryenType *types = malloc(parameter_count * sizeof(*types));
    if (types == NULL) {
        free(name);
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return "bone:missing";
    }
    for (size_t index = 0; index < parameter_count; ++index) types[index] = BinaryenTypeInt64();
    /* The import's internal name is its external one. */
    BinaryenAddFunctionImport(emitter->module, name, BONE_WASM_IMPORT_MODULE, name,
        BinaryenTypeCreate(types, (BinaryenIndex)parameter_count), BinaryenTypeInt64());
    free(types);
    emitter->imports[emitter->import_count] = (BoneWasmImport){
        .operation = operation, .name = name,
    };
    return emitter->imports[emitter->import_count++].name;
}

/* The import the entry calls for each of its data parameters. */
static const char *argument_import(BoneWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->import_count; ++index) {
        if (emitter->imports[index].operation == BONE_IR_NONE) return emitter->imports[index].name;
    }
    char *name = malloc(sizeof(BONE_WASM_IMPORT_ARGUMENT));
    if (emitter->import_count == emitter->import_capacity && name != NULL) {
        size_t capacity = emitter->import_capacity == 0 ? 8 : emitter->import_capacity * 2;
        BoneWasmImport *imports = realloc(emitter->imports, capacity * sizeof(*imports));
        if (imports != NULL) {
            emitter->imports = imports;
            emitter->import_capacity = capacity;
        }
    }
    if (name == NULL || emitter->import_count == emitter->import_capacity) {
        free(name);
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return "bone:missing";
    }
    memcpy(name, BONE_WASM_IMPORT_ARGUMENT, sizeof(BONE_WASM_IMPORT_ARGUMENT));
    BinaryenType position = BinaryenTypeInt64();
    BinaryenAddFunctionImport(emitter->module, name, BONE_WASM_IMPORT_MODULE, name,
        BinaryenTypeCreate(&position, 1), BinaryenTypeInt64());
    emitter->imports[emitter->import_count] = (BoneWasmImport){
        .operation = BONE_IR_NONE, .name = name,
    };
    return emitter->imports[emitter->import_count++].name;
}

static void emit_unit(BoneWasmEmitter *emitter, size_t index) {
    /* The unit array may move while this function's callees are queued. */
    BoneWasmInstance instance = emitter->instances[index];
    const BoneIr *ir = emitter->ir;
    /* A predicate check belongs to no callable; it takes one value. */
    bool refinement = instance.kind == BONE_WASM_UNIT_REFINEMENT;
    static const BoneIrCallable checked = {
        .receiver = BONE_IR_NONE, .body = BONE_IR_NONE, .requirement = BONE_IR_NONE,
        .owner = BONE_IR_NONE, .capability_source = BONE_IR_NONE,
    };
    const BoneIrCallable *callable = refinement ? &checked : &ir->callables[instance.callable];
    bool dispatch = instance.kind == BONE_WASM_UNIT_OPERATION
        || instance.kind == BONE_WASM_UNIT_VALUE;
    /* Dispatch units always have a leading receiver slot and a trailing span;
       a lambda's body takes its environment first. */
    BinaryenIndex first = dispatch || callable->receiver != BONE_IR_NONE
        || callable->kind == BONE_IR_CALLABLE_LAMBDA ? 1 : 0;
    BinaryenIndex values = refinement ? 1 : first + (BinaryenIndex)callable->parameters.count;
    BoneWasmFunction function = {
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
        .span_parameter = dispatch ? values : BONE_WASM_NO_LOCAL,
        .contract_result = BONE_WASM_NO_LOCAL,
        .refinement_self = BONE_WASM_NO_LOCAL,
        .cells = BONE_WASM_NO_LOCAL,
    };
    size_t slot_count = ir->local_count + ir->snapshot_count;
    if (emitter->slots == NULL && slot_count != 0) {
        emitter->slots = malloc(slot_count * sizeof(*emitter->slots));
        for (size_t slot = 0; emitter->slots != NULL && slot < slot_count; ++slot) {
            emitter->slots[slot] = BONE_WASM_NO_LOCAL;
        }
    }
    if (emitter->slots != NULL) {
        function.local_slots = emitter->slots;
        function.snapshot_slots = emitter->slots + ir->local_count;
    }
    BinaryenType *parameter_types = malloc((function.parameter_count + 1)
        * sizeof(*parameter_types));
    if ((slot_count != 0 && emitter->slots == NULL) || parameter_types == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        goto done;
    }
    if (callable->kind == BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION) {
        function.env.has_self = true;
        function.env.self = bone_wasm_type(emitter, NULL,
            ir->definitions[callable->owner].implementation_target, callable->span);
    }
    for (BinaryenIndex parameter = 0; parameter < function.parameter_count; ++parameter) {
        parameter_types[parameter] = parameter < values
            ? BinaryenTypeInt64() : BinaryenTypeInt32();
    }
    if (callable->receiver != BONE_IR_NONE) {
        bone_wasm_slot_set(&function, &function.local_slots[callable->receiver], 0);
    }
    for (size_t parameter = 0; parameter < callable->parameters.count; ++parameter) {
        bone_wasm_slot_set(&function,
            &function.local_slots[ir->roots[callable->parameters.offset + parameter]],
            first + (BinaryenIndex)parameter);
    }

    BoneWasmExpr body = instance.kind == BONE_WASM_UNIT_BODY
        ? bone_wasm_lower_function(&function)
        : instance.kind == BONE_WASM_UNIT_OPERATION
            ? bone_wasm_lower_operation(&function)
            : instance.kind == BONE_WASM_UNIT_VALUE
                ? bone_wasm_lower_function_value(&function)
                : bone_wasm_lower_refinement(&function, instance.callable);

    BinaryenType *local_types = function.local_count == 0 ? NULL
        : malloc(function.local_count * sizeof(*local_types));
    if (function.local_count != 0 && local_types == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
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
     * temporary of the expression being evaluated; lowering one Bone expression
     * never keeps more than four temporaries of its own alive.
     */
    size_t slots = function.parameter_count + function.local_count
        + 4 * function.max_expression_depth + function.max_call_operands;
    if (slots > emitter->frame_slots) emitter->frame_slots = slots;
done:
    free(parameter_types);
    for (size_t set = 0; set < function.set_slot_count; ++set) {
        *function.set_slots[set] = BONE_WASM_NO_LOCAL;
    }
    free(function.set_slots);
    free(function.owned);
    free(function.live);
    free(function.cell_counted);
}

void bone_wasm_slot_set(BoneWasmFunction *function, BinaryenIndex *slot, BinaryenIndex value) {
    if (*slot == BONE_WASM_NO_LOCAL && value != BONE_WASM_NO_LOCAL) {
        if (function->set_slot_count == function->set_slot_capacity) {
            size_t capacity = function->set_slot_capacity == 0
                ? 16 : function->set_slot_capacity * 2;
            BinaryenIndex **grown = capacity > SIZE_MAX / sizeof(*grown) ? NULL
                : realloc(function->set_slots, capacity * sizeof(*grown));
            if (grown == NULL) {
                (void)bone_wasm_internal_error(function->emitter, "out of memory");
                return;
            }
            function->set_slots = grown;
            function->set_slot_capacity = capacity;
        }
        function->set_slots[function->set_slot_count++] = slot;
    }
    *slot = value;
}

/* Entry points */

static bool entry_supported(BoneWasmEmitter *emitter, const BoneIrCallable *callable) {
    if ((callable->kind != BONE_IR_CALLABLE_FUNCTION && callable->kind != BONE_IR_CALLABLE_TEST)
        || callable->body == BONE_IR_NONE || callable->generic_parameters.count != 0) {
        (void)bone_wasm_unsupported(emitter, callable->span, "this kind of entry point");
        return false;
    }
    return true;
}

bool bone_wasm_cycle_tracked(const BoneIr *ir, size_t cycle) {
    if (cycle == 0) return false;
    for (size_t index = 0; index < ir->callable_count; ++index) {
        const BoneIrCallable *callable = &ir->callables[index];
        if (callable->kind == BONE_IR_CALLABLE_LAMBDA && callable->cycle == cycle) return true;
    }
    return false;
}

bool bone_wasm_cycle_reenters(const BoneIr *ir, size_t cycle) {
    if (cycle == 0) return false;
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (ir->callables[index].cycle == cycle && ir->callables[index].lambda_reenters) return true;
    }
    return false;
}

const char *bone_wasm_cycle_global(char *name, size_t cycle, const char *what) {
    (void)snprintf(name, BONE_WASM_CYCLE_GLOBAL_LENGTH, "bone.cycle.%zu.%s", cycle, what);
    return name;
}

const char *bone_wasm_lambda_mark(char *name, BoneIrCallableId lambda) {
    (void)snprintf(name, BONE_WASM_CYCLE_GLOBAL_LENGTH, "bone.lambda.%zu.mark", (size_t)lambda);
    return name;
}

/* The highest cycle number, so that the tracked cycles can be listed. */
static size_t last_cycle(const BoneIr *ir) {
    size_t last = 0;
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (ir->callables[index].cycle > last) last = ir->callables[index].cycle;
    }
    return last;
}

static bool is_capability(const BoneIr *ir, BoneIrTypeId type_id) {
    const BoneIrType *type = &ir->types[type_id];
    return type->kind == BONE_IR_TYPE_NOMINAL && type->definition < ir->definition_count
        && ir->definitions[type->definition].kind == BONE_IR_DEFINITION_CAPABILITY;
}

static BoneIrTypeId parameter_type(const BoneIr *ir, const BoneIrCallable *callable,
    size_t parameter) {
    return ir->locals[ir->roots[callable->parameters.offset + parameter]].type;
}

/*
 * Requests the checks of the refined values among the entry's arguments and
 * the texts that name each argument in a failure, while static data and
 * runtime routines can still be added.
 */
static void prepare_argument_checks(BoneWasmEmitter *emitter, BoneIrCallableId callable_id) {
    const BoneIr *ir = emitter->ir;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    BoneProgramDescription description;
    bool described = false;
    for (size_t index = 0; !emitter->failed && index < callable->parameters.count; ++index) {
        BoneIrTypeId type = parameter_type(ir, callable, index);
        char name[48];
        if (is_capability(ir, type) || !bone_wasm_refinements_check(emitter,
                bone_wasm_type(emitter, NULL, type, callable->span), name, sizeof(name))) {
            continue;
        }
        const char *reason = NULL;
        if (!described && !bone_program_description_build(ir, callable_id, &description,
                &reason)) {
            (void)bone_wasm_internal_error(emitter, reason);
            return;
        }
        described = true;
        char *prefix = bone_program_argument_violation_prefix(&description, index);
        BoneWasmArgumentPrefix *prefixes = realloc(emitter->argument_prefixes,
            (emitter->argument_prefix_count + 1) * sizeof(*prefixes));
        if (prefix == NULL || prefixes == NULL) {
            free(prefix);
            (void)bone_wasm_internal_error(emitter, "out of memory");
            break;
        }
        emitter->argument_prefixes = prefixes;
        prefixes[emitter->argument_prefix_count++] = (BoneWasmArgumentPrefix){
            .entry = callable_id, .parameter = index,
            .prefix = bone_wasm_static_text(emitter, prefix, strlen(prefix)),
        };
        free(prefix);
        (void)bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_TEXT_CONCAT);
    }
    if (described) bone_program_description_free(&description);
}

/*
 * The exported entry: start from a clean heap, depth and failure state, get
 * the data arguments from the host and check the refined values among them,
 * then call the entry instance exactly as any other caller would.
 */
static void define_entry(BoneWasmEmitter *emitter, BoneIrCallableId callable_id,
    size_t heap_base, char **export_name) {
    BinaryenModuleRef module = emitter->module;
    const BinaryenType i64 = BinaryenTypeInt64();
    const BoneIr *ir = emitter->ir;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    size_t count = callable->parameters.count;
    BinaryenType *types = count == 0 ? NULL : malloc(count * sizeof(*types));
    BoneWasmExpr *arguments = count == 0 ? NULL : malloc(count * sizeof(*arguments));
    if (count != 0 && (types == NULL || arguments == NULL)) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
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
    BoneWasmExprList body = {0};
    BoneWasmExpr base = bone_wasm_i64(emitter, (int64_t)heap_base);
    BoneWasmExpr resets[7] = {
        BinaryenCall(module, bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_RESET), &base, 1,
            BinaryenTypeNone()),
        BinaryenGlobalSet(module, GLOBAL_DEPTH, bone_wasm_i64(emitter, 0)),
        BinaryenGlobalSet(module, BONE_WASM_GLOBAL_MEASURE_CYCLE, bone_wasm_i64(emitter, 0)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_CODE, bone_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_START, bone_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_SPAN_END, bone_wasm_i32(emitter, 0)),
        BinaryenGlobalSet(module, BONE_WASM_EXPORT_FAILURE_MESSAGE, bone_wasm_i64(emitter, 0)),
    };
    for (size_t index = 0; index < 7; ++index) {
        (void)bone_wasm_list_push(emitter, &body, resets[index]);
    }
    /* A run that stopped may have left a cycle's measure, lambda or base,
       or a lambda's mark, set. */
    for (size_t cycle = 1, last = last_cycle(ir); cycle <= last; ++cycle) {
        if (!bone_wasm_cycle_tracked(ir, cycle)) continue;
        char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
        (void)bone_wasm_list_push(emitter, &body, BinaryenGlobalSet(module,
            bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_MEASURED),
            bone_wasm_i64(emitter, 0)));
        (void)bone_wasm_list_push(emitter, &body, BinaryenGlobalSet(module,
            bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_LAMBDA),
            bone_wasm_i64(emitter, 0)));
        if (bone_wasm_cycle_reenters(ir, cycle)) {
            (void)bone_wasm_list_push(emitter, &body, BinaryenGlobalSet(module,
                bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_BASE),
                bone_wasm_i64(emitter, 0)));
        }
    }
    for (BoneIrCallableId lambda = 0; lambda < ir->callable_count; ++lambda) {
        if (!ir->callables[lambda].lambda_reenters) continue;
        char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
        (void)bone_wasm_list_push(emitter, &body, BinaryenGlobalSet(module,
            bone_wasm_lambda_mark(name, lambda), bone_wasm_i64(emitter, 0)));
    }
    /* A data parameter's value comes from the host once the heap is reset. */
    size_t handle = 0;
    for (size_t index = 0; index < count; ++index) {
        BoneIrTypeId type = parameter_type(ir, callable, index);
        BinaryenIndex local = first + (BinaryenIndex)index;
        if (is_capability(ir, type)) {
            /* The value is `[definition][handle]`, as for any capability. */
            types[handle] = i64;
            BoneWasmExpr box[4] = {
                BinaryenLocalSet(module, boxed,
                    bone_wasm_alloc(emitter, bone_wasm_i64(emitter, 16), 0)),
                bone_wasm_store(emitter, BinaryenLocalGet(module, boxed, i64), 0,
                    bone_wasm_i64(emitter, (int64_t)ir->types[type].definition)),
                bone_wasm_store(emitter, BinaryenLocalGet(module, boxed, i64), 1,
                    BinaryenLocalGet(module, (BinaryenIndex)handle++, i64)),
                BinaryenLocalGet(module, boxed, i64),
            };
            (void)bone_wasm_list_push(emitter, &body, BinaryenLocalSet(module, local,
                BinaryenBlock(module, NULL, box, 4, i64)));
        } else {
            BoneWasmExpr position = bone_wasm_i64(emitter, (int64_t)index);
            (void)bone_wasm_list_push(emitter, &body, BinaryenLocalSet(module, local,
                BinaryenCall(module, argument_import(emitter), &position, 1, i64)));
        }
        arguments[index] = BinaryenLocalGet(module, local, i64);
    }
    /* In parameter order, a refined value that does not hold stops the call. */
    for (size_t index = 0; index < emitter->argument_prefix_count; ++index) {
        const BoneWasmArgumentPrefix *prefix = &emitter->argument_prefixes[index];
        if (prefix->entry != callable_id) continue;
        char name[48];
        (void)bone_wasm_refinements_check(emitter, bone_wasm_type(emitter, NULL,
            parameter_type(ir, callable, prefix->parameter), callable->span), name,
            sizeof(name));
        BoneWasmExpr value = BinaryenLocalGet(module,
            first + (BinaryenIndex)prefix->parameter, i64);
        BoneWasmExpr message[2] = {
            bone_wasm_i64(emitter, (int64_t)prefix->prefix), BinaryenLocalGet(module, found, i64),
        };
        (void)bone_wasm_list_push(emitter, &body, BinaryenLocalSet(module, found,
            BinaryenCall(module, name, &value, 1, i64)));
        (void)bone_wasm_list_push(emitter, &body, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(), BinaryenLocalGet(module, found, i64),
                bone_wasm_i64(emitter, 0)),
            bone_wasm_fail_text(emitter, BONE_INTERPRETER_REFINEMENT_VIOLATION, callable->span,
                bone_wasm_data_call(emitter, BONE_WASM_RUNTIME_TEXT_CONCAT, message, 2)),
            NULL));
    }
    BoneWasmExpr span[2] = {
        bone_wasm_offset(emitter, callable->span.start), bone_wasm_offset(emitter, callable->span.end),
    };
    (void)bone_wasm_list_push(emitter, &body, BinaryenCall(module,
        bone_wasm_runtime(emitter, BONE_WASM_RUNTIME_ENTER), span, 2, BinaryenTypeNone()));
    /* A failure nothing recovered from is still pending when the entry returns. */
    if (emitter->failure_used) {
        (void)bone_wasm_list_push(emitter, &body,
            BinaryenGlobalSet(module, BONE_WASM_GLOBAL_PENDING, bone_wasm_i64(emitter, 0)));
    }
    (void)bone_wasm_list_push(emitter, &body, BinaryenLocalSet(module, result,
        BinaryenCall(module, bone_wasm_unit(emitter, BONE_WASM_UNIT_BODY, callable_id),
            arguments, (BinaryenIndex)count, i64)));
    if (emitter->failure_used) {
        (void)bone_wasm_list_push(emitter, &body, BinaryenIf(module,
            BinaryenBinary(module, BinaryenNeInt64(),
                BinaryenGlobalGet(module, BONE_WASM_GLOBAL_PENDING, i64),
                bone_wasm_i64(emitter, 0)),
            BinaryenCall(module, BONE_WASM_UNHANDLED, NULL, 0, BinaryenTypeNone()), NULL));
    }
    (void)bone_wasm_list_push(emitter, &body, BinaryenLocalGet(module, result, i64));
    char name[48];
    (void)snprintf(name, sizeof(name), "entry:%zu", callable_id);
    size_t export_capacity = strlen(callable->name) + 32;
    *export_name = malloc(export_capacity);
    if (*export_name == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
    } else if (callable->kind == BONE_IR_CALLABLE_TEST) {
        (void)snprintf(*export_name, export_capacity, "test:%zu", callable_id);
    } else {
        (void)snprintf(*export_name, export_capacity, "%s", callable->name);
    }
    size_t local_count = 3 + count;
    BinaryenType *locals = malloc(local_count * sizeof(*locals));
    if (locals == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
    } else {
        for (size_t index = 0; index < local_count; ++index) locals[index] = i64;
        (void)BinaryenAddFunction(module, name,
            BinaryenTypeCreate(types, (BinaryenIndex)handles), i64, locals,
            (BinaryenIndex)local_count,
            BinaryenBlock(module, NULL, body.items, (BinaryenIndex)body.count, i64));
        if (*export_name != NULL) (void)BinaryenAddFunctionExport(module, name, *export_name);
    }
    free(locals);
    bone_wasm_list_free(&body);
    free(types);
    free(arguments);
}

/* Module assembly */

static void define_globals(BoneWasmEmitter *emitter, size_t heap_base) {
    BinaryenModuleRef module = emitter->module;
    static const char *const failure_i32[3] = {
        BONE_WASM_EXPORT_FAILURE_CODE, BONE_WASM_EXPORT_FAILURE_SPAN_START,
        BONE_WASM_EXPORT_FAILURE_SPAN_END,
    };
    for (size_t index = 0; index < 3; ++index) {
        (void)BinaryenAddGlobal(module, failure_i32[index], BinaryenTypeInt32(), true,
            bone_wasm_i32(emitter, 0));
        (void)BinaryenAddGlobalExport(module, failure_i32[index], failure_i32[index]);
    }
    (void)BinaryenAddGlobal(module, BONE_WASM_EXPORT_FAILURE_MESSAGE, BinaryenTypeInt64(),
        true, bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobalExport(module, BONE_WASM_EXPORT_FAILURE_MESSAGE,
        BONE_WASM_EXPORT_FAILURE_MESSAGE);
    size_t limit = emitter->request->call_depth_limit;
    (void)BinaryenAddGlobal(module, BONE_WASM_EXPORT_CALL_DEPTH_LIMIT, BinaryenTypeInt64(),
        true, bone_wasm_i64(emitter, limit > INT64_MAX ? INT64_MAX : (int64_t)limit));
    (void)BinaryenAddGlobalExport(module, BONE_WASM_EXPORT_CALL_DEPTH_LIMIT,
        BONE_WASM_EXPORT_CALL_DEPTH_LIMIT);
    (void)BinaryenAddGlobal(module, GLOBAL_DEPTH, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_MEASURE_CYCLE, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_MEASURE, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    for (size_t cycle = 1, last = last_cycle(emitter->ir); cycle <= last; ++cycle) {
        if (!bone_wasm_cycle_tracked(emitter->ir, cycle)) continue;
        char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
        const char *globals[3] = {
            BONE_WASM_CYCLE_MEASURED, BONE_WASM_CYCLE_MEASURE, BONE_WASM_CYCLE_LAMBDA,
        };
        for (size_t index = 0; index < 3; ++index) {
            (void)BinaryenAddGlobal(module, bone_wasm_cycle_global(name, cycle, globals[index]),
                BinaryenTypeInt64(), true, bone_wasm_i64(emitter, 0));
        }
        if (bone_wasm_cycle_reenters(emitter->ir, cycle)) {
            (void)BinaryenAddGlobal(module,
                bone_wasm_cycle_global(name, cycle, BONE_WASM_CYCLE_BASE),
                BinaryenTypeInt64(), true, bone_wasm_i64(emitter, 0));
        }
    }
    for (BoneIrCallableId lambda = 0; lambda < emitter->ir->callable_count; ++lambda) {
        if (!emitter->ir->callables[lambda].lambda_reenters) continue;
        char name[BONE_WASM_CYCLE_GLOBAL_LENGTH];
        (void)BinaryenAddGlobal(module, bone_wasm_lambda_mark(name, lambda),
            BinaryenTypeInt64(), true, bone_wasm_i64(emitter, 0));
    }
    (void)BinaryenAddGlobal(module, GLOBAL_HEAP, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, (int64_t)heap_base));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_DEAD, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_FREEING, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_CALL_SPAN, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    if (emitter->runtime_used[BONE_WASM_RUNTIME_WALK_PUSH]) {
        const char *walk[3] = {
            BONE_WASM_GLOBAL_WALK, BONE_WASM_GLOBAL_WALK_TOP, BONE_WASM_GLOBAL_WALK_ROOM,
        };
        for (size_t index = 0; index < 3; ++index) {
            (void)BinaryenAddGlobal(module, walk[index], BinaryenTypeInt64(), true,
                bone_wasm_i64(emitter, 0));
        }
    }
    if (emitter->failure_used || emitter->render_used) {
        (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_RENDER, BinaryenTypeInt64(), true,
            bone_wasm_i64(emitter, 0));
    }
    if (!emitter->failure_used) return;
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_PENDING, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_PENDING_VALUE, BinaryenTypeInt64(), true,
        bone_wasm_i64(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_PENDING_START, BinaryenTypeInt32(), true,
        bone_wasm_i32(emitter, 0));
    (void)BinaryenAddGlobal(module, BONE_WASM_GLOBAL_PENDING_END, BinaryenTypeInt32(), true,
        bone_wasm_i32(emitter, 0));
}

static void define_memory(BoneWasmEmitter *emitter, size_t heap_base) {
    uint32_t limit = emitter->request->memory_page_limit == 0
        ? DEFAULT_MEMORY_PAGE_LIMIT : emitter->request->memory_page_limit;
    size_t initial = (heap_base + WASM_PAGE_BYTES - 1) / WASM_PAGE_BYTES;
    if (initial == 0) initial = 1;
    if (initial > limit) {
        (void)bone_wasm_internal_error(emitter, "static data exceeds the memory limit");
        return;
    }
    const char *names[1] = {"static"};
    const char *datas[1] = {(const char *)emitter->data};
    bool passive[1] = {false};
    BoneWasmExpr offsets[1] = {bone_wasm_i32(emitter, (int32_t)BONE_WASM_STATIC_BASE)};
    BinaryenIndex sizes[1] = {(BinaryenIndex)emitter->data_length};
    BinaryenIndex segments = emitter->data_length == 0 ? 0 : 1;
    BinaryenSetMemory(emitter->module, (BinaryenIndex)initial, limit,
        BONE_WASM_EXPORT_MEMORY, names, datas, passive, offsets, sizes, segments,
        false, false, BONE_WASM_MEMORY);
}

/* Whether any unit is reached through dispatch rather than a direct call. */
static bool has_dispatch_units(const BoneWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        if (emitter->instances[index].kind != BONE_WASM_UNIT_BODY) return true;
    }
    return false;
}

/*
 * The function table, holding every function reachable through a value. It
 * exists (possibly empty) whenever a dispatch unit could call through it.
 */
static void define_table(BoneWasmEmitter *emitter) {
    size_t count = emitter->table_count;
    if (!has_dispatch_units(emitter)) return;
    (void)BinaryenAddTable(emitter->module, BONE_WASM_TABLE, (BinaryenIndex)count,
        (BinaryenIndex)count, BinaryenTypeFuncref(), NULL);
    if (count == 0) return;
    const char **names = malloc(count * sizeof(*names));
    if (names == NULL) {
        (void)bone_wasm_internal_error(emitter, "out of memory");
        return;
    }
    for (size_t index = 0; index < count; ++index) names[index] = emitter->table[index];
    (void)BinaryenAddActiveElementSegment(emitter->module, BONE_WASM_TABLE, "functions",
        names, (BinaryenIndex)count, bone_wasm_i32(emitter, 0));
    free(names);
}

static void emitter_free(BoneWasmEmitter *emitter) {
    for (size_t index = 0; index < emitter->instance_count; ++index) {
        free(emitter->instances[index].type_arguments);
        free(emitter->instances[index].evidence);
    }
    free(emitter->instances);
    bone_wasm_moves_free(emitter);
    free(emitter->instance_slots);
    free(emitter->text_slots);
    free(emitter->slots);
    for (size_t index = 0; index < emitter->import_count; ++index) {
        free(emitter->imports[index].name);
    }
    free(emitter->imports);
    free(emitter->table);
    free(emitter->table_values);
    free(emitter->argument_prefixes);
    bone_wasm_types_free(emitter);
    free(emitter->tag_objects);
    free(emitter->shapes);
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
static void optimize_module(BoneWasmEmitter *emitter) {
    BinaryenModuleRef module = emitter->module;
    BinaryenSetOptimizeLevel(3);
    BinaryenSetShrinkLevel(0);
    BinaryenSetFlexibleInlineMaxSize(OPTIMIZE_INLINE_MAX_SIZE);
    BinaryenSetTrapsNeverHappen(false);
    BinaryenSetDebugInfo(false);
    BinaryenModuleOptimize(module);
    if (!BinaryenModuleValidate(module)) {
        (void)bone_wasm_internal_error(emitter, "the optimized module failed validation");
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

bool bone_wasm_emit(
    const BoneWasmEmitRequest *request,
    BoneWasmModule *output,
    BoneDiagnostics *diagnostics
) {
    if (request == NULL || request->ir == NULL || output == NULL || diagnostics == NULL
        || (request->entry_count != 0 && request->entries == NULL)) return false;
    bone_wasm_module_init(output);
    BoneWasmEmitter emitter = {
        .ir = request->ir,
        .request = request,
        .diagnostics = diagnostics,
        .module = BinaryenModuleCreate(),
    };
    /* Module interface version 3: the WebAssembly 2.0 features, tail calls
       and exception handling, so the validator and the optimizer accept them. */
    BinaryenModuleSetFeatures(emitter.module,
        BinaryenFeatureMutableGlobals() | BinaryenFeatureSignExt()
        | BinaryenFeatureNontrappingFPToInt() | BinaryenFeatureBulkMemory()
        | BinaryenFeatureBulkMemoryOpt() | BinaryenFeatureMultivalue()
        | BinaryenFeatureReferenceTypes() | BinaryenFeatureCallIndirectOverlong()
        | BinaryenFeatureSIMD128() | BinaryenFeatureTailCall()
        | BinaryenFeatureExceptionHandling());
    /* Static data begins with the free-list heads, all empty. */
    if (data_reserve(&emitter, 8 * BONE_WASM_CLASS_COUNT)) {
        for (size_t index = 0; index < BONE_WASM_CLASS_COUNT; ++index) {
            data_put_i64(&emitter, 0);
        }
    }

    for (size_t index = 0; index < request->entry_count; ++index) {
        if (entry_supported(&emitter,
                &request->ir->callables[request->entries[index]])) {
            (void)bone_wasm_unit(&emitter, BONE_WASM_UNIT_BODY, request->entries[index]);
            prepare_argument_checks(&emitter, request->entries[index]);
        }
    }
    bool defined;
    do {
        while (emitter.next_instance < emitter.instance_count) {
            emit_unit(&emitter, emitter.next_instance++);
        }
        defined = bone_wasm_define_equalities(&emitter);
        defined = bone_wasm_define_refinements_checks(&emitter) || defined;
    } while (defined);
    /* Every error type is known now; rendering them requests no more units. */
    if (emitter.failure_used) {
        bone_wasm_define_unhandled(&emitter);
        while (bone_wasm_define_renderers(&emitter)) {}
    }
    bone_wasm_define_walks(&emitter);
    bone_wasm_define_runtime(&emitter);

    /* All static data is known now; the heap starts right after it. */
    size_t heap_base = (BONE_WASM_STATIC_BASE + emitter.data_length + 7) & ~(size_t)7;
    define_globals(&emitter, heap_base);
    define_memory(&emitter, heap_base);
    define_table(&emitter);
    output->exports = request->entry_count == 0 ? NULL
        : calloc(request->entry_count, sizeof(*output->exports));
    if (request->entry_count != 0 && output->exports == NULL) {
        (void)bone_wasm_internal_error(&emitter, "out of memory");
    }
    for (size_t index = 0; !emitter.failed && index < request->entry_count; ++index) {
        define_entry(&emitter, request->entries[index], heap_base, &output->exports[index]);
        output->export_count = index + 1;
    }

    if (!emitter.failed && !BinaryenModuleValidate(emitter.module)) {
        (void)bone_wasm_internal_error(&emitter, "the generated module failed validation");
    }
    if (!emitter.failed && request->optimize) optimize_module(&emitter);
    if (!emitter.failed) {
        BinaryenModuleAllocateAndWriteResult written
            = BinaryenModuleAllocateAndWrite(emitter.module, NULL);
        free(written.sourceMap);
        if (written.binary == NULL || written.binaryBytes == 0) {
            free(written.binary);
            (void)bone_wasm_internal_error(&emitter,
                "the generated module could not be serialized");
        } else {
            /*
             * One level of Bone call depth is one body frame, plus, where the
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
    if (!succeeded) bone_wasm_module_free(output);
    return succeeded;
}
