#include "bone/ir.h"
#include "bone/lexer.h"
#include "bone/ownership.h"
#include "validated_ir_internal.h"


#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>


typedef struct {
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    const BoneTypeTable *types;
    const BoneEffectTable *effects;
    const BoneContractTable *contracts;
    const BonePackageFile *files;
    size_t file_count;
    BoneIr *ir;
    BoneDiagnostics *diagnostics;
    BoneIrTypeId *application_types;
    BoneIrTypeId *function_types;
    BoneIrGenericParameterId *generic_parameters;
    BoneIrCallableId *definition_callables;
    BoneIrCallableId *member_callables;
    BoneIrCallableId *method_callables;
    BoneIrLocalId *parameter_locals;
    BoneIrLocalId *binding_locals;
    BoneIrLocalId *pattern_locals;
    /* Indexed by expression; see bone_ir_head_positions. */
    bool *head_positions;
    /* Open-addressed table of the interned types; see bone_ir_add_type. */
    BoneIrTypeId *type_slots;
    size_t type_slot_count;
    size_t type_capacity;
    size_t type_id_capacity;
    size_t access_capacity;
    size_t callable_capacity;
    size_t member_capacity;
    size_t evidence_capacity;
    size_t statement_id_capacity;
    size_t arm_id_capacity;
    size_t pattern_capacity;
    size_t pattern_child_capacity;
    size_t operand_capacity;
    size_t place_capacity;
    size_t projection_capacity;
    size_t root_capacity;
    size_t cleanup_local_capacity;
    size_t effect_capacity;
    bool failed;
} BoneIrLowerer;

static bool bone_ir_error(BoneDiagnostics *diagnostics, const char *message) {
    if (diagnostics != NULL) {
        bone_diagnostics_add(diagnostics, "BONE-INTERNAL-006", BONE_SEVERITY_ERROR,
            (BoneSpan){0}, "%s", message);
    }
    return false;
}

void bone_ir_init(BoneIr *ir) {
    if (ir != NULL) memset(ir, 0, sizeof(*ir));
}

void bone_ir_free(BoneIr *ir) {
    if (ir == NULL) return;
    free(ir->source_path);
    free(ir->source_bytes);
    free(ir->line_starts);
    for (size_t index = 0; index < ir->definition_count; ++index) {
        free(ir->definitions[index].name);
    }
    for (size_t index = 0; index < ir->callable_count; ++index) {
        free(ir->callables[index].name);
    }
    for (size_t index = 0; index < ir->local_count; ++index) free(ir->locals[index].name);
    for (size_t index = 0; index < ir->field_count; ++index) free(ir->fields[index].name);
    for (size_t index = 0; index < ir->variant_count; ++index) free(ir->variants[index].name);
    for (size_t index = 0; index < ir->expression_count; ++index) {
        BoneIrExpression *expression = &ir->expressions[index];
        if (expression->kind == BONE_IR_EXPR_STRING) free(expression->as.string.bytes);
    }
    for (size_t index = 0; index < ir->effect_count; ++index) free(ir->effects[index].name);
    for (size_t index = 0; index < ir->generic_parameter_count; ++index) {
        free(ir->generic_parameters[index].name);
    }
    for (size_t index = 0; index < ir->effect_parameter_count; ++index) {
        free(ir->effect_parameters[index].name);
    }
    free(ir->types);
    free(ir->type_ids);
    free(ir->accesses);
    free(ir->definitions);
    free(ir->callables);
    free(ir->members);
    free(ir->evidence);
    free(ir->locals);
    free(ir->fields);
    free(ir->variants);
    free(ir->expressions);
    free(ir->places);
    free(ir->projections);
    free(ir->statements);
    free(ir->statement_ids);
    free(ir->arms);
    free(ir->arm_ids);
    free(ir->obligation_ids);
    for (size_t index = 0; ir->patterns != NULL && index < ir->pattern_count; ++index) {
        free(ir->patterns[index].text.bytes);
    }
    free(ir->patterns);
    free(ir->pattern_children);
    free(ir->operands);
    free(ir->roots);
    free(ir->lambda_predecessors);
    free(ir->cleanup_locals);
    free(ir->effects);
    free(ir->generic_parameters);
    free(ir->effect_parameters);
    free(ir->obligations);
    free(ir->snapshots);
    free(ir->loop_obligations);
    for (size_t index = 0; index < ir->file_count; ++index) free(ir->files[index].path);
    free(ir->files);
    memset(ir, 0, sizeof(*ir));
}

static bool bone_ir_empty(const BoneIr *ir) {
    if (ir == NULL) return false;
    const unsigned char *bytes = (const unsigned char *)ir;
    for (size_t index = 0; index < sizeof(*ir); ++index) {
        if (bytes[index] != 0) return false;
    }
    return true;
}

static char *bone_ir_copy_text(const char *text, size_t length) {
    if (length == SIZE_MAX) return NULL;
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static void *bone_ir_allocate(size_t count, size_t size, bool zeroed) {
    if (count == 0) return NULL;
    if (size == 0 || count > SIZE_MAX / size) return NULL;
    if (!bone_resource_charge_arena(count)) return NULL;
    return zeroed ? calloc(count, size) : malloc(count * size);
}

static char *bone_ir_copy_span(const BoneSource *source, BoneSpan span) {
    return bone_ir_copy_text(source->text + span.start, span.end - span.start);
}

static bool bone_ir_grow(
    void **items,
    size_t *count,
    size_t *capacity,
    size_t additional,
    size_t size,
    void **first
) {
    if (additional == 0) {
        if (first != NULL) *first = NULL;
        return true;
    }
    if (size == 0 || *count > *capacity || *count > SIZE_MAX - additional
        || *count + additional > SIZE_MAX / size) return false;
    size_t old = *count;
    size_t next = old + additional;
    if (next > *capacity) {
        size_t grown_capacity = *capacity == 0 ? 8 : *capacity;
        while (grown_capacity < next) {
            if (grown_capacity > SIZE_MAX / 2) {
                grown_capacity = next;
                break;
            }
            grown_capacity *= 2;
        }
        if (grown_capacity > SIZE_MAX / size) return false;
        if (!bone_resource_charge_arena(grown_capacity - *capacity)) return false;
        void *grown = realloc(*items, grown_capacity * size);
        if (grown == NULL) return false;
        *items = grown;
        *capacity = grown_capacity;
    }
    memset((unsigned char *)*items + old * size, 0, additional * size);
    *count = next;
    if (first != NULL) *first = (unsigned char *)*items + old * size;
    return true;
}

static bool bone_ir_append_place(BoneIrLowerer *lowerer, BoneIrPlace place,
    BoneIrPlaceId *id) {
    BoneIrPlace *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->places, &lowerer->ir->place_count,
        &lowerer->place_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = place;
    *id = lowerer->ir->place_count - 1;
    return true;
}

static bool bone_ir_append_projection(
    BoneIrLowerer *lowerer, BoneIrProjection projection
) {
    BoneIrProjection *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->projections,
        &lowerer->ir->projection_count, &lowerer->projection_capacity, 1,
        sizeof(*entry), (void **)&entry)) return false;
    *entry = projection;
    return true;
}

static bool bone_ir_append_type_id(BoneIrLowerer *lowerer, BoneIrTypeId type) {
    BoneIrTypeId *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->type_ids, &lowerer->ir->type_id_count,
        &lowerer->type_id_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = type;
    BoneAccessMode *access = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->accesses, &lowerer->ir->access_count,
        &lowerer->access_capacity, 1, sizeof(*access), (void **)&access)) return false;
    *access = BONE_ACCESS_OWNED;
    return true;
}

static bool bone_ir_append_root(BoneIrLowerer *lowerer, BoneIrLocalId root) {
    BoneIrLocalId *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->roots, &lowerer->ir->root_count,
        &lowerer->root_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = root;
    return true;
}

static bool bone_ir_append_cleanup_local(
    BoneIrLowerer *lowerer, BoneIrLocalId local
) {
    BoneIrLocalId *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->cleanup_locals,
        &lowerer->ir->cleanup_local_count, &lowerer->cleanup_local_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = local;
    return true;
}

static bool bone_ir_append_member(BoneIrLowerer *lowerer, BoneIrCallableId callable) {
    BoneIrMember *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->members, &lowerer->ir->member_count,
        &lowerer->member_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    entry->callable = callable;
    return true;
}

static bool bone_ir_append_statement_id(
    BoneIrLowerer *lowerer, BoneIrStatementId statement
) {
    BoneIrStatementId *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->statement_ids,
        &lowerer->ir->statement_id_count, &lowerer->statement_id_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = statement;
    return true;
}

static bool bone_ir_append_arm_id(BoneIrLowerer *lowerer, BoneIrArmId arm) {
    BoneIrArmId *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->arm_ids,
        &lowerer->ir->arm_id_count, &lowerer->arm_id_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = arm;
    return true;
}

static BoneIrSlice bone_ir_provenance(BoneIrLowerer *lowerer, BoneProvenanceId id) {
    BoneIrSlice slice = {.offset = lowerer->ir->root_count};
    if (id == BONE_PROVENANCE_NONE) return slice;
    BoneProvenance provenance;
    if (!bone_type_provenance(lowerer->types, id, &provenance)) {
        lowerer->failed = true;
        return slice;
    }
    for (size_t index = 0; index < provenance.count; ++index) {
        BoneParameterId parameter = provenance.roots[index];
        if (!bone_ir_append_root(lowerer, lowerer->parameter_locals[parameter])) {
            lowerer->failed = true;
            return slice;
        }
        ++slice.count;
    }
    return slice;
}

static BoneIrDefinitionKind bone_ir_definition_kind(const BoneSyntaxItem *item) {
    switch (item->kind) {
        case BONE_ITEM_RECORD: return BONE_IR_DEFINITION_RECORD;
        case BONE_ITEM_ENUM: return BONE_IR_DEFINITION_ENUM;
        case BONE_ITEM_CAPABILITY: return BONE_IR_DEFINITION_CAPABILITY;
        case BONE_ITEM_FUNCTION: return BONE_IR_DEFINITION_FUNCTION;
        case BONE_ITEM_TRAIT: return BONE_IR_DEFINITION_TRAIT;
        case BONE_ITEM_IMPLEMENTATION: return BONE_IR_DEFINITION_IMPLEMENTATION;
        case BONE_ITEM_TEST: return BONE_IR_DEFINITION_TEST;
        case BONE_ITEM_TYPE:
            return item->flavor == BONE_TYPE_DECLARATION_REFINED
                ? BONE_IR_DEFINITION_REFINED : BONE_IR_DEFINITION_DISTINCT;
    }
    return BONE_IR_DEFINITION_FUNCTION;
}

static BoneIrTypeId bone_ir_type(BoneIrLowerer *lowerer, BoneType type);
static BoneIrSlice bone_ir_effect_row(
    BoneIrLowerer *lowerer, const BoneEffectAtom *atoms, size_t count
);
static int bone_ir_effect_compare(const void *left_pointer, const void *right_pointer);

static bool bone_ir_type_equal(
    const BoneIrLowerer *lowerer, const BoneIrType *existing, const BoneIrType *candidate
) {
    if (existing->kind != candidate->kind || existing->definition != candidate->definition
        || existing->argument_count != candidate->argument_count
        || existing->parameter_count != candidate->parameter_count
        || existing->result != candidate->result
        || existing->effects.count != candidate->effects.count
        || existing->effect_parameter != candidate->effect_parameter) return false;
    const BoneIr *ir = lowerer->ir;
    for (size_t argument = 0; argument < candidate->argument_count; ++argument) {
        if (ir->type_ids[existing->argument_offset + argument]
            != ir->type_ids[candidate->argument_offset + argument]) return false;
    }
    for (size_t parameter = 0; parameter < candidate->parameter_count; ++parameter) {
        if (ir->type_ids[existing->parameter_offset + parameter]
                != ir->type_ids[candidate->parameter_offset + parameter]
            || ir->accesses[existing->parameter_access_offset + parameter]
                != ir->accesses[candidate->parameter_access_offset + parameter]) return false;
    }
    for (size_t effect = 0; effect < candidate->effects.count; ++effect) {
        if (bone_ir_effect_compare(&ir->effects[existing->effects.offset + effect],
                &ir->effects[candidate->effects.offset + effect]) != 0) return false;
    }
    return true;
}

/* A hash of what bone_ir_type_equal compares. */
static size_t bone_ir_type_hash(const BoneIrLowerer *lowerer, const BoneIrType *type) {
    const BoneIr *ir = lowerer->ir;
    uint64_t hash = UINT64_C(14695981039346656037);
#define BONE_IR_HASH(value) (hash = (hash ^ (uint64_t)(value)) * UINT64_C(1099511628211))
    BONE_IR_HASH(type->kind);
    BONE_IR_HASH(type->definition);
    BONE_IR_HASH(type->result);
    BONE_IR_HASH(type->effect_parameter);
    BONE_IR_HASH(type->argument_count);
    BONE_IR_HASH(type->parameter_count);
    BONE_IR_HASH(type->effects.count);
    for (size_t argument = 0; argument < type->argument_count; ++argument) {
        BONE_IR_HASH(ir->type_ids[type->argument_offset + argument]);
    }
    for (size_t parameter = 0; parameter < type->parameter_count; ++parameter) {
        BONE_IR_HASH(ir->type_ids[type->parameter_offset + parameter]);
        BONE_IR_HASH(ir->accesses[type->parameter_access_offset + parameter]);
    }
    for (size_t effect = 0; effect < type->effects.count; ++effect) {
        const BoneIrEffect *entry = &ir->effects[type->effects.offset + effect];
        for (const char *name = entry->name; *name != '\0'; ++name) BONE_IR_HASH(*name);
        BONE_IR_HASH(entry->authority_kind);
        BONE_IR_HASH(entry->authority);
        BONE_IR_HASH(entry->error_type);
    }
#undef BONE_IR_HASH
    return (size_t)hash;
}

/* Places type in the interning table, which has room for it. */
static void bone_ir_type_slot_insert(BoneIrLowerer *lowerer, BoneIrTypeId type) {
    size_t mask = lowerer->type_slot_count - 1;
    size_t slot = bone_ir_type_hash(lowerer, &lowerer->ir->types[type]) & mask;
    while (lowerer->type_slots[slot] != BONE_IR_NONE) slot = (slot + 1) & mask;
    lowerer->type_slots[slot] = type;
}

/* The ID of an equal type already interned, or of candidate added. */
static BoneIrTypeId bone_ir_add_type(BoneIrLowerer *lowerer, BoneIrType candidate) {
    if (lowerer->type_slot_count != 0) {
        size_t mask = lowerer->type_slot_count - 1;
        for (size_t slot = bone_ir_type_hash(lowerer, &candidate) & mask;
            lowerer->type_slots[slot] != BONE_IR_NONE; slot = (slot + 1) & mask) {
            BoneIrTypeId existing = lowerer->type_slots[slot];
            if (bone_ir_type_equal(lowerer, &lowerer->ir->types[existing], &candidate)) {
                return existing;
            }
        }
    }
    if ((lowerer->ir->type_count + 1) * 2 > lowerer->type_slot_count) {
        size_t count = lowerer->type_slot_count == 0 ? 64 : lowerer->type_slot_count * 2;
        BoneIrTypeId *slots = bone_ir_allocate(count, sizeof(*slots), false);
        if (slots == NULL) {
            lowerer->failed = true;
            return BONE_IR_NONE;
        }
        for (size_t slot = 0; slot < count; ++slot) slots[slot] = BONE_IR_NONE;
        free(lowerer->type_slots);
        lowerer->type_slots = slots;
        lowerer->type_slot_count = count;
        for (size_t type = 0; type < lowerer->ir->type_count; ++type) {
            bone_ir_type_slot_insert(lowerer, type);
        }
    }
    BoneIrType *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->types, &lowerer->ir->type_count,
        &lowerer->type_capacity, 1, sizeof(*entry), (void **)&entry)) {
        lowerer->failed = true;
        return BONE_IR_NONE;
    }
    *entry = candidate;
    bone_ir_type_slot_insert(lowerer, lowerer->ir->type_count - 1);
    return lowerer->ir->type_count - 1;
}

/* The function type of a lambda's values: its parameters, result and row. */
static BoneIrTypeId bone_ir_lambda_type(BoneIrLowerer *lowerer, BoneDefId lambda) {
    const BoneSyntaxItem *item = &lowerer->syntax->items[lambda];
    const BoneEffectRow *row = &lowerer->effects->functions[lambda];
    size_t count = 0;
    for (BoneParameterId parameter = item->first_parameter; parameter != BONE_AST_NONE;
        parameter = lowerer->syntax->parameters[parameter].next) ++count;
    BoneIrTypeId *parameters = count == 0
        ? NULL : bone_ir_allocate(count, sizeof(*parameters), false);
    if (count != 0 && parameters == NULL) {
        lowerer->failed = true;
        return BONE_IR_NONE;
    }
    BoneParameterId parameter = item->first_parameter;
    for (size_t index = 0; index < count; ++index) {
        parameters[index] = bone_ir_type(lowerer,
            lowerer->types->declared_types[lowerer->syntax->parameters[parameter].type_id]);
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    BoneIrType candidate = {
        .kind = BONE_IR_TYPE_FUNCTION,
        .definition = BONE_IR_NONE,
        .result = bone_ir_type(lowerer, lowerer->types->definitions[lambda]),
        .effects = bone_ir_effect_row(lowerer, row->atoms, row->count),
        .effect_parameter = row->effect_parameter,
        .parameter_count = count,
    };
    candidate.argument_offset = lowerer->ir->type_id_count;
    candidate.parameter_offset = lowerer->ir->type_id_count;
    candidate.parameter_access_offset = lowerer->ir->access_count;
    parameter = item->first_parameter;
    for (size_t index = 0; index < count && !lowerer->failed; ++index) {
        if (parameters[index] == BONE_IR_NONE
            || !bone_ir_append_type_id(lowerer, parameters[index])) {
            lowerer->failed = true;
            break;
        }
        lowerer->ir->accesses[lowerer->ir->access_count - 1]
            = lowerer->syntax->parameters[parameter].access;
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    free(parameters);
    if (candidate.result == BONE_IR_NONE || lowerer->failed) {
        lowerer->failed = true;
        return BONE_IR_NONE;
    }
    return bone_ir_add_type(lowerer, candidate);
}

static BoneIrTypeId bone_ir_type(BoneIrLowerer *lowerer, BoneType type) {
    BoneIrType candidate = {
        .definition = BONE_IR_NONE,
        .result = BONE_IR_NONE,
        .effect_parameter = BONE_IR_NONE,
        .argument_offset = lowerer->ir->type_id_count,
        .parameter_offset = lowerer->ir->type_id_count,
    };
    switch (type.kind) {
        case BONE_TYPE_INT64: candidate.kind = BONE_IR_TYPE_INT64; break;
        case BONE_TYPE_BOOL: candidate.kind = BONE_IR_TYPE_BOOL; break;
        case BONE_TYPE_TEXT: candidate.kind = BONE_IR_TYPE_TEXT; break;
        case BONE_TYPE_UNIT: candidate.kind = BONE_IR_TYPE_UNIT; break;
        case BONE_TYPE_NEVER: candidate.kind = BONE_IR_TYPE_NEVER; break;
        case BONE_TYPE_FUNCTION:
            /* A lambda's value is known by its signature only. */
            if (type.definition < lowerer->syntax->item_count
                && lowerer->syntax->items[type.definition].is_lambda) {
                return bone_ir_lambda_type(lowerer, type.definition);
            }
            /* fall through */
        case BONE_TYPE_NOMINAL:
            candidate.kind = type.kind == BONE_TYPE_FUNCTION
                ? BONE_IR_TYPE_FUNCTION : BONE_IR_TYPE_NOMINAL;
            candidate.definition = type.definition;
            break;
        case BONE_TYPE_PARAMETER:
            candidate.kind = BONE_IR_TYPE_PARAMETER;
            candidate.definition = lowerer->generic_parameters[type.definition];
            break;
        case BONE_TYPE_SELF:
            candidate.kind = BONE_IR_TYPE_SELF;
            candidate.definition = type.definition;
            break;
        case BONE_TYPE_APPLICATION: {
            if (lowerer->application_types[type.definition] != BONE_IR_NONE) {
                return lowerer->application_types[type.definition];
            }
            const BoneTypeApplication *application
                = &lowerer->types->type_applications[type.definition];
            const BoneType *arguments = NULL;
            size_t count = 0;
            if (!bone_type_application_arguments(
                lowerer->types, type, &arguments, &count
            )) {
                lowerer->failed = true;
                return BONE_IR_NONE;
            }
            candidate.kind = application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE
                ? BONE_IR_TYPE_TUPLE : BONE_IR_TYPE_NOMINAL;
            candidate.definition = application->constructor == BONE_TYPE_CONSTRUCTOR_USER
                ? application->definition : BONE_IR_NONE;
            candidate.argument_count = count;
            BoneIrTypeId *lowered_arguments = count == 0
                ? NULL : bone_ir_allocate(count, sizeof(*lowered_arguments), false);
            if (count != 0 && lowered_arguments == NULL) {
                lowerer->failed = true;
                return BONE_IR_NONE;
            }
            for (size_t index = 0; index < count; ++index) {
                lowered_arguments[index] = bone_ir_type(lowerer, arguments[index]);
                if (lowered_arguments[index] == BONE_IR_NONE) {
                    free(lowered_arguments);
                    lowerer->failed = true;
                    return BONE_IR_NONE;
                }
            }
            candidate.argument_offset = lowerer->ir->type_id_count;
            for (size_t index = 0; index < count; ++index) {
                if (!bone_ir_append_type_id(lowerer, lowered_arguments[index])) {
                    free(lowered_arguments);
                    lowerer->failed = true;
                    return BONE_IR_NONE;
                }
            }
            free(lowered_arguments);
            BoneIrTypeId result = bone_ir_add_type(lowerer, candidate);
            lowerer->application_types[type.definition] = result;
            return result;
        }
        case BONE_TYPE_FUNCTION_SIGNATURE: {
            if (lowerer->function_types[type.definition] != BONE_IR_NONE) {
                return lowerer->function_types[type.definition];
            }
            const BoneFunctionType *function = &lowerer->types->function_types[type.definition];
            candidate.kind = BONE_IR_TYPE_FUNCTION;
            candidate.parameter_count = function->parameter_count;
            BoneIrTypeId *lowered_parameters = function->parameter_count == 0
                ? NULL : bone_ir_allocate(function->parameter_count,
                    sizeof(*lowered_parameters), false);
            if (function->parameter_count != 0 && lowered_parameters == NULL) {
                lowerer->failed = true;
                return BONE_IR_NONE;
            }
            for (size_t index = 0; index < function->parameter_count; ++index) {
                lowered_parameters[index] = bone_ir_type(lowerer, function->parameters[index]);
                if (lowered_parameters[index] == BONE_IR_NONE) {
                    free(lowered_parameters);
                    lowerer->failed = true;
                    return BONE_IR_NONE;
                }
            }
            candidate.result = bone_ir_type(lowerer, function->result);
            candidate.effects = bone_ir_effect_row(
                lowerer, function->effects.atoms, function->effects.count
            );
            candidate.effect_parameter = function->effect_parameter;
            candidate.parameter_offset = lowerer->ir->type_id_count;
            candidate.parameter_access_offset = lowerer->ir->access_count;
            for (size_t index = 0; index < function->parameter_count; ++index) {
                if (!bone_ir_append_type_id(lowerer, lowered_parameters[index])) {
                    free(lowered_parameters);
                    lowerer->failed = true;
                    return BONE_IR_NONE;
                }
                lowerer->ir->accesses[lowerer->ir->access_count - 1]
                    = function->accesses[index];
            }
            free(lowered_parameters);
            BoneIrTypeId result = bone_ir_add_type(lowerer, candidate);
            lowerer->function_types[type.definition] = result;
            return result;
        }
        case BONE_TYPE_CAPABILITY_OPERATION: {
            const BoneCapabilityMember *member
                = &lowerer->syntax->capability_members[type.definition];
            candidate.kind = BONE_IR_TYPE_FUNCTION;
            candidate.parameter_offset = lowerer->ir->type_id_count;
            candidate.parameter_access_offset = lowerer->ir->access_count;
            BoneParameterId parameter = member->first_parameter;
            while (parameter != BONE_AST_NONE) {
                const BoneParameter *entry = &lowerer->syntax->parameters[parameter];
                BoneIrTypeId parameter_type = bone_ir_type(
                    lowerer, lowerer->types->declared_types[entry->type_id]);
                if (parameter_type == BONE_IR_NONE
                    || !bone_ir_append_type_id(lowerer, parameter_type)) {
                    lowerer->failed = true;
                    return BONE_IR_NONE;
                }
                lowerer->ir->accesses[lowerer->ir->access_count - 1] = entry->access;
                ++candidate.parameter_count;
                parameter = entry->next;
            }
            candidate.result = bone_ir_type(lowerer,
                lowerer->types->declared_types[member->return_type_id]);
            candidate.effects = bone_ir_effect_row(lowerer,
                lowerer->effects->capability_members[type.definition].atoms,
                lowerer->effects->capability_members[type.definition].count);
            if (candidate.result == BONE_IR_NONE || lowerer->failed) return BONE_IR_NONE;
            return bone_ir_add_type(lowerer, candidate);
        }
        default:
            lowerer->failed = true;
            return BONE_IR_NONE;
    }
    return bone_ir_add_type(lowerer, candidate);
}

static BoneIrLocalId bone_ir_local_for_parameter(
    const BoneIrLowerer *lowerer, BoneParameterId parameter
) {
    return lowerer->parameter_locals[parameter];
}

static int bone_ir_effect_compare(const void *left_pointer, const void *right_pointer) {
    const BoneIrEffect *left = left_pointer;
    const BoneIrEffect *right = right_pointer;
    int result = strcmp(left->name, right->name);
    if (result != 0) return result;
    if (left->authority_kind != right->authority_kind) {
        return left->authority_kind < right->authority_kind ? -1 : 1;
    }
    if (left->authority != right->authority) {
        return left->authority < right->authority ? -1 : 1;
    }
    return left->error_type < right->error_type ? -1 : left->error_type > right->error_type;
}

static BoneIrSlice bone_ir_effect_row(
    BoneIrLowerer *lowerer, const BoneEffectAtom *atoms, size_t count
) {
    /* Error types are interned first, so that no type is added while the
       row's entries are being filled in. */
    for (size_t index = 0; index < count; ++index) {
        if (atoms[index].argument_kind == BONE_EFFECT_ATOM_ERROR
            && bone_ir_type(lowerer, atoms[index].error) == BONE_IR_NONE) {
            lowerer->failed = true;
        }
    }
    BoneIrSlice slice = {.offset = lowerer->ir->effect_count, .count = count};
    if (count == 0 || lowerer->failed) return slice;
    BoneIrEffect *entries = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->effects, &lowerer->ir->effect_count,
        &lowerer->effect_capacity, count, sizeof(*entries), (void **)&entries)) {
        lowerer->failed = true;
        return slice;
    }
    for (size_t index = 0; index < count; ++index) {
        const BoneEffectAtom *atom = &atoms[index];
        entries[index].name = atom->argument_kind == BONE_EFFECT_ATOM_ERROR
            ? bone_ir_copy_text("fails", 5)
            : bone_ir_copy_span(lowerer->source, atom->name);
        entries[index].authority = BONE_IR_NONE;
        entries[index].error_type = BONE_IR_NONE;
        if (entries[index].name == NULL) {
            lowerer->failed = true;
            return slice;
        }
        if (atom->argument_kind == BONE_EFFECT_ATOM_ERROR) {
            entries[index].error_type = bone_ir_type(lowerer, atom->error);
        } else if (atom->argument_kind == BONE_EFFECT_ATOM_PARAMETER) {
            entries[index].authority_kind = BONE_IR_AUTHORITY_LOCAL;
            entries[index].authority = bone_ir_local_for_parameter(lowerer, atom->parameter);
            if (entries[index].authority == BONE_IR_NONE) lowerer->failed = true;
        } else if (atom->argument_kind == BONE_EFFECT_ATOM_SELF) {
            entries[index].authority_kind = BONE_IR_AUTHORITY_SELF;
        } else if (atom->argument_kind != BONE_EFFECT_ATOM_NO_ARGUMENT) {
            lowerer->failed = true;
        }
    }
    qsort(entries, count, sizeof(*entries), bone_ir_effect_compare);
    for (size_t index = 1; index < count; ++index) {
        if (bone_ir_effect_compare(&entries[index - 1], &entries[index]) >= 0) {
            lowerer->failed = true;
        }
    }
    return slice;
}

static BoneIrSlice bone_ir_parameter_slice(
    BoneIrLowerer *lowerer, BoneParameterId parameter, bool skip_first
) {
    BoneIrSlice slice = {.offset = lowerer->ir->root_count};
    if (skip_first && parameter != BONE_AST_NONE) {
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    while (parameter != BONE_AST_NONE) {
        if (!bone_ir_append_root(lowerer, lowerer->parameter_locals[parameter])) {
            lowerer->failed = true;
            break;
        }
        ++slice.count;
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    return slice;
}

static bool bone_ir_allocate_maps(BoneIrLowerer *lowerer) {
#define BONE_IR_MAP(field, count) \
    do { \
        if ((count) != 0) { \
            lowerer->field = bone_ir_allocate((count), sizeof(*lowerer->field), false); \
            if (lowerer->field == NULL) return false; \
            for (size_t index = 0; index < (count); ++index) lowerer->field[index] = BONE_IR_NONE; \
        } \
    } while (0)
    BONE_IR_MAP(application_types, lowerer->types->type_application_count);
    BONE_IR_MAP(function_types, lowerer->types->function_type_count);
    BONE_IR_MAP(generic_parameters, lowerer->syntax->type_parameter_count);
    BONE_IR_MAP(definition_callables, lowerer->syntax->item_count);
    BONE_IR_MAP(member_callables, lowerer->syntax->capability_member_count);
    BONE_IR_MAP(method_callables, lowerer->syntax->trait_method_count);
    BONE_IR_MAP(parameter_locals, lowerer->syntax->parameter_count);
    BONE_IR_MAP(binding_locals, lowerer->syntax->statement_count);
    BONE_IR_MAP(pattern_locals, lowerer->syntax->pattern_count);
#undef BONE_IR_MAP
    return true;
}

static void bone_ir_free_maps(BoneIrLowerer *lowerer) {
    free(lowerer->application_types);
    free(lowerer->function_types);
    free(lowerer->generic_parameters);
    free(lowerer->definition_callables);
    free(lowerer->member_callables);
    free(lowerer->method_callables);
    free(lowerer->parameter_locals);
    free(lowerer->binding_locals);
    free(lowerer->pattern_locals);
    free(lowerer->head_positions);
    free(lowerer->type_slots);
}

static bool bone_ir_lower_locals(BoneIrLowerer *lowerer) {
    size_t count = lowerer->hir->local_count;
    size_t bodyful_capabilities = 0;
    for (size_t index = 0; index < lowerer->syntax->capability_member_count;
        ++index) {
        bodyful_capabilities += lowerer->syntax->capability_members[index].body
            != BONE_AST_NONE;
    }
    if (bodyful_capabilities > SIZE_MAX - count) return false;
    size_t capacity = count + bodyful_capabilities;
    if (capacity != 0) {
        lowerer->ir->locals = bone_ir_allocate(capacity,
            sizeof(*lowerer->ir->locals), true);
        if (lowerer->ir->locals == NULL) return false;
    }
    lowerer->ir->local_count = count;
    for (size_t index = 0; index < count; ++index) {
        const BoneHirLocal *source = &lowerer->hir->locals[index];
        BoneIrLocal *local = &lowerer->ir->locals[index];
        local->owner = source->owner;
        local->access = source->access;
        local->mutable = source->mutable;
        BoneSpan name = {0};
        if (source->kind == BONE_LOCAL_PARAMETER) {
            local->kind = BONE_IR_LOCAL_PARAMETER;
            name = lowerer->syntax->parameters[source->syntax_id].name;
            lowerer->parameter_locals[source->syntax_id] = index;
        } else if (source->kind == BONE_LOCAL_BINDING) {
            local->kind = BONE_IR_LOCAL_BINDING;
            name = lowerer->syntax->statements[source->syntax_id].as.let_statement.name;
            lowerer->binding_locals[source->syntax_id] = index;
        } else if (source->kind == BONE_LOCAL_CAPTURE) {
            local->kind = BONE_IR_LOCAL_CAPTURE;
            local->mutable = false;
            name = source->name;
        } else {
            local->kind = BONE_IR_LOCAL_PATTERN;
            name = lowerer->syntax->patterns[source->syntax_id].name;
            lowerer->pattern_locals[source->syntax_id] = index;
        }
        local->name = bone_ir_copy_span(lowerer->source, name);
        if (local->name == NULL) return false;
    }
    /* A name in an alternative after the first is the first one's local. */
    size_t patterns = lowerer->hir->syntax_local_offsets[BONE_LOCAL_PATTERN];
    for (size_t index = 0; index < lowerer->syntax->pattern_count; ++index) {
        if (patterns + index < lowerer->hir->local_capacity
            && lowerer->hir->syntax_locals[patterns + index] != BONE_AST_NONE) {
            lowerer->pattern_locals[index] = lowerer->hir->syntax_locals[patterns + index];
        }
    }
    for (size_t index = 0; index < count; ++index) {
        BoneIrLocal *local = &lowerer->ir->locals[index];
        local->type = bone_ir_type(lowerer, lowerer->types->locals[index]);
        local->capability_roots = bone_ir_provenance(
            lowerer, lowerer->types->local_capability_origins[index]
        );
        local->operation_roots = bone_ir_provenance(
            lowerer, lowerer->types->local_operation_origins[index]
        );
        if (local->name == NULL || local->type == BONE_IR_NONE) return false;
    }
    return !lowerer->failed;
}

/* Capability Self is an implicit receiver rather than a source parameter.
   Reserve one canonical parameter local per member so its signature can carry
   the exact receiver before the declared private source and parameters. */
static BoneIrLocalId bone_ir_add_capability_receiver(BoneIrLowerer *lowerer,
    BoneIrDefinitionId owner) {
    BoneIrLocal *local = &lowerer->ir->locals[lowerer->ir->local_count];
    local->owner = owner;
    local->kind = BONE_IR_LOCAL_PARAMETER;
    local->access = BONE_ACCESS_SHARED;
    local->mutable = false;
    local->name = bone_ir_copy_text("$self", 5);
    local->type = bone_ir_add_type(lowerer, (BoneIrType){
        .kind = BONE_IR_TYPE_NOMINAL,
        .definition = owner,
        .result = BONE_IR_NONE,
        .effect_parameter = BONE_IR_NONE,
    });
    local->capability_roots = (BoneIrSlice){0};
    local->operation_roots = (BoneIrSlice){0};
    if (local->name == NULL || local->type == BONE_IR_NONE) {
        bone_ir_error(lowerer->diagnostics, "capability receiver local type is invalid");
        return BONE_IR_NONE;
    }
    return lowerer->ir->local_count++;
}

static bool bone_ir_lower_fields_variants(BoneIrLowerer *lowerer) {
    size_t field_count = lowerer->syntax->field_count;
    size_t variant_count = lowerer->syntax->variant_count;
    if (field_count != 0) {
        lowerer->ir->fields = bone_ir_allocate(field_count, sizeof(*lowerer->ir->fields), true);
        if (lowerer->ir->fields == NULL) return false;
    }
    if (variant_count != 0) {
        lowerer->ir->variants = bone_ir_allocate(variant_count, sizeof(*lowerer->ir->variants), true);
        if (lowerer->ir->variants == NULL) return false;
    }
    lowerer->ir->field_count = field_count;
    lowerer->ir->variant_count = variant_count;
    for (size_t index = 0; index < variant_count; ++index) {
        const BoneVariant *source = &lowerer->syntax->variants[index];
        BoneIrVariant *variant = &lowerer->ir->variants[index];
        variant->owner = source->owner_item;
        variant->name = bone_ir_copy_span(lowerer->source, source->name);
        variant->fields.offset = source->first_field == BONE_AST_NONE
            ? field_count : source->first_field;
        BoneFieldId field = source->first_field;
        while (field != BONE_AST_NONE) {
            ++variant->fields.count;
            field = lowerer->syntax->fields[field].next;
        }
        if (variant->name == NULL) return false;
    }
    for (size_t definition = 0; definition < lowerer->syntax->item_count; ++definition) {
        const BoneSyntaxItem *item = &lowerer->syntax->items[definition];
        BoneFieldId field = item->kind == BONE_ITEM_RECORD ? item->first_field : BONE_AST_NONE;
        while (field != BONE_AST_NONE) {
            lowerer->ir->fields[field].owner = definition;
            field = lowerer->syntax->fields[field].next;
        }
    }
    for (size_t variant = 0; variant < variant_count; ++variant) {
        BoneFieldId field = lowerer->syntax->variants[variant].first_field;
        while (field != BONE_AST_NONE) {
            lowerer->ir->fields[field].owner = lowerer->syntax->variants[variant].owner_item;
            field = lowerer->syntax->fields[field].next;
        }
    }
    for (size_t index = 0; index < field_count; ++index) {
        lowerer->ir->fields[index].name = bone_ir_copy_span(
            lowerer->source, lowerer->syntax->fields[index].name
        );
        lowerer->ir->fields[index].type = bone_ir_type(
            lowerer, lowerer->types->declared_types[lowerer->syntax->fields[index].type]
        );
        if (lowerer->ir->fields[index].name == NULL
            || lowerer->ir->fields[index].type == BONE_IR_NONE) return false;
    }
    return !lowerer->failed;
}

/*
 * The type `type` with every `Self` replaced by `target`. An implementation
 * method's signature names the implementing type, so a `Self` written in it
 * denotes that type, as it already does for the method's parameters.
 */
static BoneIrTypeId bone_ir_replace_self(
    BoneIrLowerer *lowerer, BoneIrTypeId type_id, BoneIrTypeId target, size_t depth
) {
    if (type_id == BONE_IR_NONE) return BONE_IR_NONE;
    BoneIrType candidate = lowerer->ir->types[type_id];
    if (candidate.kind == BONE_IR_TYPE_SELF) return target;
    size_t count = candidate.argument_count + candidate.parameter_count;
    BoneIrTypeId *replaced = count == 0
        ? NULL : bone_ir_allocate(count, sizeof(*replaced), false);
    if (count != 0 && replaced == NULL) {
        lowerer->failed = true;
        return BONE_IR_NONE;
    }
    bool changed = false;
    for (size_t index = 0; index < count; ++index) {
        BoneIrTypeId original = index < candidate.argument_count
            ? lowerer->ir->type_ids[candidate.argument_offset + index]
            : lowerer->ir->type_ids[candidate.parameter_offset + index
                - candidate.argument_count];
        replaced[index] = bone_ir_replace_self(lowerer, original, target, depth + 1);
        if (replaced[index] == BONE_IR_NONE) {
            free(replaced);
            return BONE_IR_NONE;
        }
        changed = changed || replaced[index] != original;
    }
    BoneIrTypeId result = bone_ir_replace_self(lowerer, candidate.result, target, depth + 1);
    if (lowerer->failed) {
        free(replaced);
        return BONE_IR_NONE;
    }
    if (!changed && result == candidate.result) {
        free(replaced);
        return type_id;
    }
    candidate.result = result;
    size_t parameter_accesses = candidate.parameter_access_offset;
    candidate.argument_offset = lowerer->ir->type_id_count;
    for (size_t index = 0; index < candidate.argument_count; ++index) {
        if (!bone_ir_append_type_id(lowerer, replaced[index])) {
            free(replaced);
            lowerer->failed = true;
            return BONE_IR_NONE;
        }
    }
    candidate.parameter_offset = lowerer->ir->type_id_count;
    candidate.parameter_access_offset = lowerer->ir->access_count;
    for (size_t index = 0; index < candidate.parameter_count; ++index) {
        if (!bone_ir_append_type_id(lowerer, replaced[candidate.argument_count + index])) {
            free(replaced);
            lowerer->failed = true;
            return BONE_IR_NONE;
        }
        lowerer->ir->accesses[lowerer->ir->access_count - 1]
            = lowerer->ir->accesses[parameter_accesses + index];
    }
    free(replaced);
    return bone_ir_add_type(lowerer, candidate);
}

static BoneIrCallableId bone_ir_add_callable(
    BoneIrLowerer *lowerer,
    BoneIrCallableKind kind,
    BoneIrDefinitionId owner,
    BoneSpan name,
    BoneSpan span,
    BoneParameterId parameters,
    bool skip_first,
    BoneType result,
    BoneExprId body,
    const BoneEffectRow *effects
) {
    BoneIrCallable *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->callables, &lowerer->ir->callable_count,
        &lowerer->callable_capacity, 1, sizeof(*entry), (void **)&entry)) return BONE_IR_NONE;
    entry->kind = kind;
    entry->owner = owner;
    entry->name = bone_ir_copy_span(lowerer->source, name);
    entry->span = span;
    entry->receiver = BONE_IR_NONE;
    /* Capability members have an implicit Self receiver.  It is carried
       receiver-first rather than duplicated in the ordinary parameter
       slice. */
    entry->receiver_access = kind == BONE_IR_CALLABLE_CAPABILITY
            && body != BONE_IR_NONE
        ? BONE_ACCESS_SHARED : BONE_ACCESS_OWNED;
    entry->capability_source = BONE_IR_NONE;
    entry->result_authority = BONE_IR_NONE;
    entry->requirement = BONE_IR_NONE;
    entry->lambda_owner = BONE_IR_NONE;
    entry->captures = (BoneIrSlice){.offset = lowerer->ir->root_count};
    if (skip_first && parameters != BONE_AST_NONE) {
        entry->receiver = bone_ir_local_for_parameter(lowerer, parameters);
        entry->receiver_access = lowerer->syntax->parameters[parameters].access;
    }
    entry->parameters = bone_ir_parameter_slice(lowerer, parameters, skip_first);
    entry->result = bone_ir_type(lowerer, result);
    entry->body = body == BONE_AST_NONE ? BONE_IR_NONE : body;
    entry->effects = bone_ir_effect_row(lowerer, effects->atoms, effects->count);
    entry->effect_parameter = effects->effect_parameter;
    {
        entry->generic_parameters = lowerer->ir->definitions[owner].generic_parameters;
        entry->effect_parameters = lowerer->ir->definitions[owner].effect_parameters;
        entry->capability_source = lowerer->ir->definitions[owner].capability_source;
    }
    if (entry->name == NULL || entry->result == BONE_IR_NONE || lowerer->failed) {
        return BONE_IR_NONE;
    }
    return lowerer->ir->callable_count - 1;
}

static BoneIrTypeId bone_ir_callable_type(
    BoneIrLowerer *lowerer, BoneIrCallableId callable_id
) {
    const BoneIrCallable *callable = &lowerer->ir->callables[callable_id];
    BoneIrType candidate = {
        .kind = BONE_IR_TYPE_FUNCTION,
        .definition = BONE_IR_NONE,
        .parameter_offset = lowerer->ir->type_id_count,
        .parameter_access_offset = lowerer->ir->access_count,
        .parameter_count = callable->parameters.count,
        .result = callable->result,
        .effects = callable->effects,
        .effect_parameter = callable->effect_parameter,
    };
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        BoneIrLocalId local = lowerer->ir->roots[callable->parameters.offset + index];
        if (!bone_ir_append_type_id(lowerer, lowerer->ir->locals[local].type)) {
            lowerer->failed = true;
            return BONE_IR_NONE;
        }
        lowerer->ir->accesses[lowerer->ir->access_count - 1]
            = lowerer->ir->locals[local].access;
    }
    return bone_ir_add_type(lowerer, candidate);
}

static bool bone_ir_lower_generic_metadata(BoneIrLowerer *lowerer) {
    if (lowerer->syntax->type_parameter_count != 0) {
        lowerer->ir->generic_parameters = bone_ir_allocate(
            lowerer->syntax->type_parameter_count,
            sizeof(*lowerer->ir->generic_parameters), true);
        if (lowerer->ir->generic_parameters == NULL) return false;
    }
    lowerer->ir->generic_parameter_count = lowerer->syntax->type_parameter_count;
    for (size_t index = 0; index < lowerer->syntax->type_parameter_count; ++index) {
        const BoneTypeParameter *source = &lowerer->syntax->type_parameters[index];
        BoneIrGenericParameter *parameter = &lowerer->ir->generic_parameters[index];
        parameter->owner = source->owner_item;
        parameter->name = bone_ir_copy_span(lowerer->source, source->name);
        parameter->trait_bound = BONE_IR_NONE;
        BoneResolution bound = lowerer->hir->bound_resolutions[index];
        if (bound.kind == BONE_RESOLUTION_DEFINITION) parameter->trait_bound = bound.target;
        size_t ordinal = 0;
        BoneTypeParameterId current
            = lowerer->syntax->items[source->owner_item].first_type_parameter;
        while (current != index) {
            ++ordinal;
            current = lowerer->syntax->type_parameters[current].next;
        }
        parameter->ordinal = ordinal;
        lowerer->generic_parameters[index] = index;
        if (parameter->name == NULL) return false;
    }
    if (lowerer->syntax->effect_parameter_count != 0) {
        lowerer->ir->effect_parameters = bone_ir_allocate(
            lowerer->syntax->effect_parameter_count,
            sizeof(*lowerer->ir->effect_parameters), true);
        if (lowerer->ir->effect_parameters == NULL) return false;
    }
    lowerer->ir->effect_parameter_count = lowerer->syntax->effect_parameter_count;
    for (size_t index = 0; index < lowerer->syntax->effect_parameter_count; ++index) {
        const BoneEffectParameter *source = &lowerer->syntax->effect_parameters[index];
        lowerer->ir->effect_parameters[index] = (BoneIrEffectParameter){
            .owner = source->owner_item,
            .name = bone_ir_copy_span(lowerer->source, source->name),
        };
        size_t ordinal = 0;
        BoneEffectParameterId current
            = lowerer->syntax->items[source->owner_item].first_effect_parameter;
        while (current != index) {
            ++ordinal;
            current = lowerer->syntax->effect_parameters[current].next;
        }
        lowerer->ir->effect_parameters[index].ordinal = ordinal;
        if (lowerer->ir->effect_parameters[index].name == NULL) return false;
    }
    return true;
}

static bool bone_ir_lower_declarations(BoneIrLowerer *lowerer) {
    size_t count = lowerer->syntax->item_count;
    if (count != 0) {
        lowerer->ir->definitions = bone_ir_allocate(count,
            sizeof(*lowerer->ir->definitions), true);
        if (lowerer->ir->definitions == NULL) return false;
    }
    lowerer->ir->definition_count = count;
    for (size_t index = 0; index < count; ++index) {
        const BoneSyntaxItem *source = &lowerer->syntax->items[index];
        BoneIrDefinition *definition = &lowerer->ir->definitions[index];
        definition->kind = bone_ir_definition_kind(source);
        definition->semantic_id = lowerer->hir->definitions[index].semantic_id;
        size_t file = lowerer->hir->item_files == NULL ? BONE_AST_NONE
            : lowerer->hir->item_files[index];
        definition->in_dependency = file < lowerer->hir->file_scope_count
            && lowerer->hir->file_scopes[file].package != 0;
        definition->is_entrypoint = source->is_entrypoint && !definition->in_dependency;
        definition->name = bone_ir_copy_span(lowerer->source, source->name);
        definition->span = source->span;
        definition->callable = BONE_IR_NONE;
        definition->declared_type = lowerer->types->definitions[index].kind
                == BONE_TYPE_UNKNOWN
            ? BONE_IR_NONE : bone_ir_type(lowerer, lowerer->types->definitions[index]);
        definition->representation = BONE_IR_NONE;
        definition->implementation_trait = BONE_IR_NONE;
        definition->implementation_target = BONE_IR_NONE;
        definition->capability_source = BONE_IR_NONE;
        if (source->capability_source != BONE_AST_NONE) {
            definition->capability_source = bone_ir_local_for_parameter(
                lowerer, source->capability_source);
        }
        definition->fields.offset = source->first_field == BONE_AST_NONE
            ? lowerer->syntax->field_count : source->first_field;
        definition->variants.offset = source->first_variant == BONE_AST_NONE
            ? lowerer->syntax->variant_count : source->first_variant;
        definition->members.offset = 0;
        definition->generic_parameters.offset = source->first_type_parameter == BONE_AST_NONE
            ? lowerer->ir->generic_parameter_count : source->first_type_parameter;
        definition->effect_parameters.offset = source->first_effect_parameter == BONE_AST_NONE
            ? lowerer->ir->effect_parameter_count : source->first_effect_parameter;
        BoneTypeParameterId generic = source->first_type_parameter;
        while (generic != BONE_AST_NONE) {
            ++definition->generic_parameters.count;
            generic = lowerer->syntax->type_parameters[generic].next;
        }
        BoneEffectParameterId effect_parameter = source->first_effect_parameter;
        while (effect_parameter != BONE_AST_NONE) {
            ++definition->effect_parameters.count;
            effect_parameter = lowerer->syntax->effect_parameters[effect_parameter].next;
        }
        BoneFieldId field = source->first_field;
        while (field != BONE_AST_NONE) {
            ++definition->fields.count;
            field = lowerer->syntax->fields[field].next;
        }
        BoneVariantId variant = source->first_variant;
        while (variant != BONE_AST_NONE) {
            ++definition->variants.count;
            variant = lowerer->syntax->variants[variant].next;
        }
        if (source->kind == BONE_ITEM_TYPE) {
            definition->representation = bone_ir_type(
                lowerer, lowerer->types->representations[index].representation
            );
        }
        if (source->intrinsic.end > source->intrinsic.start + 1) {
            definition->intrinsic = bone_intrinsic_named(
                lowerer->source->text + source->intrinsic.start + 1,
                source->intrinsic.end - source->intrinsic.start - 2);
        }
        if (source->kind == BONE_ITEM_IMPLEMENTATION) {
            definition->implementation_trait = lowerer->hir->trait_resolutions[index].target;
            definition->implementation_target = bone_ir_type(
                lowerer, lowerer->types->implementation_targets[index]
            );
        } else if (source->kind == BONE_ITEM_CAPABILITY
            && lowerer->hir->trait_resolutions[index].kind == BONE_RESOLUTION_DEFINITION) {
            definition->implementation_trait = lowerer->hir->trait_resolutions[index].target;
            definition->implementation_target = BONE_IR_NONE;
        } else {
            definition->implementation_trait = BONE_IR_NONE;
            definition->implementation_target = BONE_IR_NONE;
        }
        if (source->kind == BONE_ITEM_TEST) {
            free(definition->name);
            definition->name = NULL;
            size_t length = 0;
            if (!bone_text_literal_value(lowerer->source, source->name, &definition->name,
                    &length)) return false;
        }
        if (definition->name == NULL) return false;
    }
    for (size_t index = 0; index < count; ++index) {
        const BoneSyntaxItem *item = &lowerer->syntax->items[index];
        if (item->kind != BONE_ITEM_FUNCTION && item->kind != BONE_ITEM_TEST) continue;
        BoneIrCallableKind kind = item->kind == BONE_ITEM_TEST ? BONE_IR_CALLABLE_TEST
            : item->is_lambda ? BONE_IR_CALLABLE_LAMBDA : BONE_IR_CALLABLE_FUNCTION;
        BoneIrCallableId callable = bone_ir_add_callable(lowerer, kind,
            index, item->name, item->span, item->first_parameter, false,
            lowerer->types->definitions[index], item->body, &lowerer->effects->functions[index]);
        if (callable == BONE_IR_NONE) return false;
        if (item->kind == BONE_ITEM_TEST) {
            free(lowerer->ir->callables[callable].name);
            lowerer->ir->callables[callable].name = NULL;
            size_t length = 0;
            if (!bone_text_literal_value(lowerer->source, item->name,
                    &lowerer->ir->callables[callable].name, &length)) return false;
        }
        lowerer->definition_callables[index] = callable;
        lowerer->ir->definitions[index].callable = callable;
        lowerer->ir->callables[callable].generic_parameters
            = lowerer->ir->definitions[index].generic_parameters;
        lowerer->ir->callables[callable].effect_parameters
            = lowerer->ir->definitions[index].effect_parameters;
        if (item->result_authority_parameter != BONE_AST_NONE) {
            lowerer->ir->callables[callable].result_authority_kind
                = BONE_IR_AUTHORITY_LOCAL;
            lowerer->ir->callables[callable].result_authority
                = bone_ir_local_for_parameter(lowerer, item->result_authority_parameter);
        }
    }
    for (size_t index = 0; index < lowerer->syntax->capability_member_count; ++index) {
        const BoneCapabilityMember *member = &lowerer->syntax->capability_members[index];
        BoneIrLocalId receiver = member->body == BONE_AST_NONE ? BONE_IR_NONE
            : bone_ir_add_capability_receiver(lowerer, member->owner_item);
        if (member->body != BONE_AST_NONE && receiver == BONE_IR_NONE) return false;
        BoneIrCallableId callable = bone_ir_add_callable(lowerer, BONE_IR_CALLABLE_CAPABILITY,
            member->owner_item, member->name, member->span, member->first_parameter, false,
            lowerer->types->declared_types[member->return_type_id], member->body,
            &lowerer->effects->capability_members[index]);
        BoneIrDefinition *definition = &lowerer->ir->definitions[member->owner_item];
        if (definition->members.count == 0) definition->members.offset = lowerer->ir->member_count;
        if (callable == BONE_IR_NONE || !bone_ir_append_member(lowerer, callable)) return false;
        lowerer->ir->callables[callable].receiver = receiver;
        if (receiver != BONE_IR_NONE) {
            lowerer->ir->callables[callable].receiver_access = BONE_ACCESS_SHARED;
        }
        lowerer->member_callables[index] = callable;
        if (member->result_authority_from_self) {
            lowerer->ir->callables[callable].result_authority_kind
                = BONE_IR_AUTHORITY_SELF;
        }
        ++definition->members.count;
    }
    for (size_t index = 0; index < lowerer->syntax->trait_method_count; ++index) {
        const BoneTraitMethod *method = &lowerer->syntax->trait_methods[index];
        BoneIrCallableKind kind = lowerer->syntax->items[method->owner_item].kind
                == BONE_ITEM_IMPLEMENTATION
            ? BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION : BONE_IR_CALLABLE_TRAIT_REQUIREMENT;
        BoneIrCallableId callable = bone_ir_add_callable(lowerer, kind, method->owner_item,
            method->name, method->span, method->first_parameter, true,
            lowerer->types->declared_types[method->return_type_id], method->body,
            &lowerer->effects->trait_methods[index]);
        BoneIrDefinition *definition = &lowerer->ir->definitions[method->owner_item];
        if (definition->members.count == 0) definition->members.offset = lowerer->ir->member_count;
        if (callable == BONE_IR_NONE || !bone_ir_append_member(lowerer, callable)) return false;
        lowerer->method_callables[index] = callable;
        ++definition->members.count;
        if (kind == BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION) {
            BoneIrTypeId result = bone_ir_replace_self(lowerer,
                lowerer->ir->callables[callable].result,
                definition->implementation_target, 0);
            if (result == BONE_IR_NONE) return false;
            lowerer->ir->callables[callable].result = result;
        }
    }
    /* A lambda belongs to the callable whose body or contracts contain it,
       through any lambdas around it: a function, a test, a capability
       operation or a method. One in a refined type's predicate belongs to
       none. It shares its declaration's type and row parameters, and is
       named after the callable. Lambdas follow the declaration that
       contains them. */
    for (size_t index = 0, ordinal = 0; index < count; ++index) {
        const BoneSyntaxItem *item = &lowerer->syntax->items[index];
        if (!item->is_lambda) {
            ordinal = 0;
            continue;
        }
        BoneIrCallableId owner = lowerer->definition_callables[item->lambda_owner];
        for (BoneIrCallableId other = 0; owner == BONE_IR_NONE
                && other < lowerer->ir->callable_count; ++other) {
            const BoneIrCallable *candidate = &lowerer->ir->callables[other];
            if (candidate->kind != BONE_IR_CALLABLE_LAMBDA
                && candidate->owner == item->lambda_owner
                && candidate->span.start <= item->span.start
                && item->span.end <= candidate->span.end) owner = other;
        }
        BoneIrCallable *lambda = &lowerer->ir->callables[lowerer->definition_callables[index]];
        lambda->lambda_owner = owner;
        lambda->generic_parameters = lowerer->ir->definitions[item->lambda_owner].generic_parameters;
        lambda->effect_parameters = lowerer->ir->definitions[item->lambda_owner].effect_parameters;
        const char *declaration = lowerer->ir->definitions[item->lambda_owner].name;
        const char *member = owner == BONE_IR_NONE
                || lowerer->definition_callables[item->lambda_owner] == owner
            ? NULL : lowerer->ir->callables[owner].name;
        size_t length = strlen(declaration) + (member == NULL ? 0 : strlen(member)) + 32;
        char *name = malloc(length);
        if (name == NULL) return false;
        if (member == NULL) snprintf(name, length, "%s.lambda%zu", declaration, ++ordinal);
        else snprintf(name, length, "%s.%s.lambda%zu", declaration, member, ++ordinal);
        free(lambda->name);
        lambda->name = name;
        lambda->captures.offset = lowerer->ir->root_count;
        for (size_t capture = 0; capture < lowerer->hir->capture_count; ++capture) {
            if (lowerer->hir->captures[capture].lambda != index) continue;
            if (!bone_ir_append_root(lowerer, lowerer->hir->captures[capture].inner)) return false;
            ++lambda->captures.count;
        }
    }
    /* Each implementation method implements the trait method of its name,
       and each operation of a capability that implements an interface the
       interface's operation of its name. */
    for (size_t index = 0; index < lowerer->ir->callable_count; ++index) {
        BoneIrCallable *method = &lowerer->ir->callables[index];
        if (method->kind != BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION
            && method->kind != BONE_IR_CALLABLE_CAPABILITY) continue;
        BoneIrDefinitionId trait = lowerer->ir->definitions[method->owner].implementation_trait;
        if (trait == BONE_IR_NONE) continue;
        BoneIrSlice requirements = lowerer->ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            BoneIrCallableId requirement
                = lowerer->ir->members[requirements.offset + member].callable;
            if (strcmp(lowerer->ir->callables[requirement].name, method->name) == 0) {
                method->requirement = requirement;
            }
        }
    }
    return !lowerer->failed;
}

static bool bone_ir_append_evidence(
    BoneIrLowerer *lowerer, BoneIrDispatchEvidence evidence
) {
    BoneIrDispatchEvidence *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->evidence, &lowerer->ir->evidence_count,
        &lowerer->evidence_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = evidence;
    return true;
}

static BoneIrSlice bone_ir_method_evidence(
    BoneIrLowerer *lowerer, const BoneMethodResolution *method, BoneExprId receiver
) {
    BoneIrSlice slice = {.offset = lowerer->ir->evidence_count};
    if (method->kind == BONE_METHOD_RESOLUTION_IMPLEMENTATION) {
        BoneIrTypeId target = bone_ir_type(lowerer,
            lowerer->types->implementation_targets[method->implementation]);
        if (target == BONE_IR_NONE || !bone_ir_append_evidence(lowerer,
            (BoneIrDispatchEvidence){
                .trait = method->trait,
                .requirement = lowerer->method_callables[method->requirement],
                .implementation = method->implementation,
                .method = lowerer->method_callables[method->method],
                .type = target,
                .binding = BONE_IR_NONE,
                .parameter = BONE_IR_NONE,
            })) {
            lowerer->failed = true;
            return slice;
        }
        slice.count = 1;
        return slice;
    }
    BoneType type = lowerer->types->expressions[receiver];
    if (type.kind == BONE_TYPE_SELF) {
        /* `Self` in a trait's own clauses: whichever implementation's
           obligation is being checked. */
        if (!bone_ir_append_evidence(lowerer, (BoneIrDispatchEvidence){
            .trait = method->trait,
            .requirement = lowerer->method_callables[method->requirement],
            .implementation = BONE_IR_NONE,
            .method = BONE_IR_NONE,
            .type = BONE_IR_NONE,
            .binding = BONE_IR_NONE,
            .parameter = BONE_IR_NONE,
            .forwarded = true,
        })) {
            lowerer->failed = true;
            return slice;
        }
        slice.count = 1;
        return slice;
    }
    if (!bone_ir_append_evidence(lowerer, (BoneIrDispatchEvidence){
            .trait = method->trait,
            .requirement = lowerer->method_callables[method->requirement],
            .implementation = BONE_IR_NONE,
            .method = BONE_IR_NONE,
            .type = BONE_IR_NONE,
            .binding = BONE_IR_NONE,
            .parameter = lowerer->generic_parameters[type.definition],
            .forwarded = true,
        })) {
        lowerer->failed = true;
        return slice;
    }
    slice.count = 1;
    return slice;
}

static bool bone_ir_append_bound_evidence(
    BoneIrLowerer *lowerer, BoneIrExpression *call
) {
    if (call->as.call.callable == BONE_IR_NONE) return true;
    const BoneIrCallable *target = &lowerer->ir->callables[call->as.call.callable];
    if (target->generic_parameters.count != call->as.call.type_arguments.count) return true;
    if (call->as.call.evidence.count == 0) {
        call->as.call.evidence.offset = lowerer->ir->evidence_count;
    }
    for (size_t ordinal = 0; ordinal < target->generic_parameters.count; ++ordinal) {
        BoneIrGenericParameterId parameter = target->generic_parameters.offset + ordinal;
        BoneIrDefinitionId trait = lowerer->ir->generic_parameters[parameter].trait_bound;
        if (trait == BONE_IR_NONE) continue;
        BoneIrTypeId type_id = lowerer->ir->type_ids[
            call->as.call.type_arguments.offset + ordinal
        ];
        const BoneIrType *type = &lowerer->ir->types[type_id];
        BoneIrSlice requirements = lowerer->ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            BoneIrCallableId requirement
                = lowerer->ir->members[requirements.offset + member].callable;
            BoneIrDispatchEvidence evidence = {
                .trait = trait,
                .requirement = requirement,
                .implementation = BONE_IR_NONE,
                .method = BONE_IR_NONE,
                .type = BONE_IR_NONE,
                .binding = parameter,
                .parameter = BONE_IR_NONE,
            };
            if (type->kind == BONE_IR_TYPE_PARAMETER) {
                evidence.forwarded = true;
                evidence.parameter = type->definition;
            } else {
                for (BoneIrDefinitionId definition = 0;
                    definition < lowerer->ir->definition_count; ++definition) {
                    const BoneIrDefinition *implementation
                        = &lowerer->ir->definitions[definition];
                    if (implementation->kind != BONE_IR_DEFINITION_IMPLEMENTATION
                        || implementation->implementation_trait != trait
                        || implementation->implementation_target != type_id) continue;
                    for (size_t candidate = 0;
                        candidate < implementation->members.count; ++candidate) {
                        BoneIrCallableId method = lowerer->ir->members[
                            implementation->members.offset + candidate
                        ].callable;
                        if (strcmp(lowerer->ir->callables[method].name,
                            lowerer->ir->callables[requirement].name) == 0) {
                            evidence.implementation = definition;
                            evidence.method = method;
                            evidence.type = type_id;
                            break;
                        }
                    }
                    if (evidence.method != BONE_IR_NONE) break;
                }
            }
            if (!bone_ir_append_evidence(lowerer, evidence)) return false;
            ++call->as.call.evidence.count;
        }
    }
    return true;
}

static BoneResolution bone_ir_callee_resolution(
    const BoneIrLowerer *lowerer, BoneExprId expression
) {
    while (lowerer->syntax->expressions[expression].kind == BONE_EXPR_TYPE_APPLICATION) {
        expression = lowerer->syntax->expressions[expression].as.type_application.base;
    }
    return bone_type_path_resolution(lowerer->hir, lowerer->types, expression);
}

static bool bone_ir_append_operand(
    BoneIrLowerer *lowerer, size_t formal, BoneIrExpressionId value
) {
    BoneIrOperand *operand = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->operands, &lowerer->ir->operand_count,
        &lowerer->operand_capacity, 1, sizeof(*operand), (void **)&operand)) return false;
    /* Field by field, so that the padding stays as bone_ir_grow cleared it. */
    operand->formal = formal;
    operand->value = value;
    return true;
}

static int bone_ir_operand_compare(const void *left_pointer, const void *right_pointer) {
    const BoneIrOperand *left = left_pointer;
    const BoneIrOperand *right = right_pointer;
    return left->formal < right->formal ? -1 : left->formal > right->formal;
}

/* Argument i supplies parameter i: the type checker accepts named arguments
   only in declaration order, after the positional ones. */
static BoneIrSlice bone_ir_parameter_arguments(
    BoneIrLowerer *lowerer, BoneArgumentId argument, BoneParameterId parameter
) {
    BoneIrSlice slice = {.offset = lowerer->ir->operand_count};
    size_t traversed = 0;
    while (argument != BONE_AST_NONE) {
        if (!bone_ir_append_operand(lowerer, traversed,
                lowerer->syntax->arguments[argument].value)) {
            lowerer->failed = true;
            return slice;
        }
        lowerer->ir->operands[lowerer->ir->operand_count - 1].access
            = lowerer->syntax->parameters[parameter].access;
        ++traversed;
        ++slice.count;
        argument = lowerer->syntax->arguments[argument].next;
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    return slice;
}

static BoneIrSlice bone_ir_field_arguments(
    BoneIrLowerer *lowerer, BoneArgumentId argument
) {
    BoneIrSlice slice = {.offset = lowerer->ir->operand_count};
    while (argument != BONE_AST_NONE) {
        BoneFieldId field = lowerer->types->argument_field_resolutions[argument];
        if (!bone_ir_append_operand(
                lowerer, field, lowerer->syntax->arguments[argument].value
            )) {
            lowerer->failed = true;
            return slice;
        }
        ++slice.count;
        argument = lowerer->syntax->arguments[argument].next;
    }
    if (slice.count != 0) {
        qsort(lowerer->ir->operands + slice.offset, slice.count,
            sizeof(*lowerer->ir->operands), bone_ir_operand_compare);
    }
    return slice;
}

static BoneIrSlice bone_ir_positional_arguments(
    BoneIrLowerer *lowerer, BoneArgumentId argument
) {
    BoneIrSlice slice = {.offset = lowerer->ir->operand_count};
    size_t traversed = 0;
    while (argument != BONE_AST_NONE) {
        if (!bone_ir_append_operand(lowerer, traversed,
                lowerer->syntax->arguments[argument].value)) {
            lowerer->failed = true;
            return slice;
        }
        ++traversed;
        ++slice.count;
        argument = lowerer->syntax->arguments[argument].next;
    }
    return slice;
}

/* Marks each expression that is a callee, the type of a record expression,
   the base of a type application or the base of a field: the places where a
   compile-time head (a type, a variant, a generic function) may be written. */
static bool *bone_ir_head_positions(const BoneIrLowerer *lowerer) {
    size_t count = lowerer->syntax->expression_count;
    bool *positions = bone_ir_allocate(count, sizeof(*positions), true);
    if (positions == NULL) return NULL;
    for (size_t index = 0; index < count; ++index) {
        const BoneExpr *candidate = &lowerer->syntax->expressions[index];
        BoneExprId head = BONE_AST_NONE;
        if (candidate->kind == BONE_EXPR_CALL) head = candidate->as.call.callee;
        else if (candidate->kind == BONE_EXPR_RECORD) head = candidate->as.record.type;
        else if (candidate->kind == BONE_EXPR_TYPE_APPLICATION) {
            head = candidate->as.type_application.base;
        } else if (candidate->kind == BONE_EXPR_FIELD) head = candidate->as.field.base;
        if (head < count) positions[head] = true;
    }
    return positions;
}

static BoneCapabilityMemberId bone_ir_bound_member(
    const BoneIrLowerer *lowerer, const BoneExpr *field
) {
    if (field->kind != BONE_EXPR_FIELD) return BONE_AST_NONE;
    BoneType base = lowerer->types->expressions[field->as.field.base];
    if (base.kind != BONE_TYPE_NOMINAL
        || lowerer->syntax->items[base.definition].kind != BONE_ITEM_CAPABILITY) {
        return BONE_AST_NONE;
    }
    BoneCapabilityMemberId member
        = lowerer->syntax->items[base.definition].first_member;
    while (member != BONE_AST_NONE) {
        const BoneCapabilityMember *candidate
            = &lowerer->syntax->capability_members[member];
        size_t left = candidate->name.end - candidate->name.start;
        size_t right = field->as.field.name.end - field->as.field.name.start;
        if (left == right && memcmp(lowerer->source->text + candidate->name.start,
            lowerer->source->text + field->as.field.name.start, left) == 0) return member;
        member = candidate->next;
    }
    return BONE_AST_NONE;
}

static bool bone_ir_append_instantiated_effect(
    BoneIrLowerer *lowerer,
    BoneIrSlice *slice,
    const char *name,
    BoneIrAuthorityKind authority_kind,
    BoneIrLocalId authority,
    BoneIrTypeId error_type
) {
    BoneIrEffect *entry = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->effects, &lowerer->ir->effect_count,
        &lowerer->effect_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    entry->name = bone_ir_copy_text(name, strlen(name));
    entry->authority_kind = authority_kind;
    entry->authority = authority;
    entry->error_type = error_type;
    if (entry->name == NULL) return false;
    ++slice->count;
    return true;
}

static bool bone_ir_call_actual(
    const BoneIrLowerer *lowerer,
    const BoneIrExpression *call,
    size_t formal,
    BoneIrExpressionId *actual
) {
    for (size_t index = 0; index < call->as.call.operands.count; ++index) {
        const BoneIrOperand *operand
            = &lowerer->ir->operands[call->as.call.operands.offset + index];
        if (operand->formal == formal) {
            *actual = operand->value;
            return true;
        }
    }
    return false;
}

static bool bone_ir_append_effect_provenance(
    BoneIrLowerer *lowerer,
    BoneIrSlice *slice,
    const char *name,
    BoneProvenanceId provenance_id
) {
    BoneProvenance provenance;
    /* No roots: the capability was built from nothing and holds no
       authority, so the effect is on nothing. */
    if (!bone_type_provenance(lowerer->types, provenance_id, &provenance)) return false;
    for (size_t index = 0; index < provenance.count; ++index) {
        BoneIrLocalId root = bone_ir_local_for_parameter(lowerer, provenance.roots[index]);
        if (root == BONE_IR_NONE || !bone_ir_append_instantiated_effect(lowerer, slice,
            name, BONE_IR_AUTHORITY_LOCAL, root, BONE_IR_NONE)) return false;
    }
    return true;
}

static bool bone_ir_instantiate_call_effects(
    BoneIrLowerer *lowerer, const BoneExpr *source, BoneIrExpression *call
) {
    BoneIrSlice original = call->as.call.effects;
    if (original.count == 0) return true;
    BoneIrEffect *staged = bone_ir_allocate(original.count, sizeof(*staged), false);
    if (staged == NULL) return false;
    memcpy(staged, lowerer->ir->effects + original.offset, original.count * sizeof(*staged));
    BoneIrSlice instantiated = {.offset = lowerer->ir->effect_count};
    BoneIrCallableId target = call->as.call.callable;
    for (size_t index = 0; index < original.count; ++index) {
        const BoneIrEffect *effect = &staged[index];
        if (effect->authority_kind == BONE_IR_AUTHORITY_NONE) {
            if (!bone_ir_append_instantiated_effect(lowerer, &instantiated,
                effect->name, BONE_IR_AUTHORITY_NONE, BONE_IR_NONE,
                effect->error_type)) goto failed;
            continue;
        }
        if (effect->authority_kind == BONE_IR_AUTHORITY_SELF) {
            if (!bone_ir_append_effect_provenance(lowerer, &instantiated, effect->name,
                    lowerer->types->expression_operation_origins[
                        source->as.call.callee])) goto failed;
            continue;
        }
        bool substituted = false;
        if (target != BONE_IR_NONE) {
            const BoneIrCallable *callable = &lowerer->ir->callables[target];
            for (size_t formal = 0; formal < callable->parameters.count; ++formal) {
                if (lowerer->ir->roots[callable->parameters.offset + formal]
                    != effect->authority) continue;
                BoneIrExpressionId actual;
                if (!bone_ir_call_actual(lowerer, call, formal, &actual)
                    || !bone_ir_append_effect_provenance(lowerer, &instantiated,
                        effect->name,
                        lowerer->types->expression_capability_origins[actual])) goto failed;
                substituted = true;
                break;
            }
        }
        if (!substituted && !bone_ir_append_instantiated_effect(lowerer, &instantiated,
            effect->name, BONE_IR_AUTHORITY_LOCAL, effect->authority,
            BONE_IR_NONE)) goto failed;
    }
    free(staged);
    if (instantiated.count > 1) qsort(lowerer->ir->effects + instantiated.offset,
        instantiated.count, sizeof(*lowerer->ir->effects), bone_ir_effect_compare);
    size_t unique = 0;
    for (size_t index = 0; index < instantiated.count; ++index) {
        BoneIrEffect *effect = &lowerer->ir->effects[instantiated.offset + index];
        if (unique != 0 && bone_ir_effect_compare(
            &lowerer->ir->effects[instantiated.offset + unique - 1], effect) == 0) {
            free(effect->name);
            continue;
        }
        if (unique != index) {
            lowerer->ir->effects[instantiated.offset + unique] = *effect;
        }
        ++unique;
    }
    instantiated.count = unique;
    lowerer->ir->effect_count = instantiated.offset + unique;
    call->as.call.effects = instantiated;
    return true;

failed:
    free(staged);
    return false;
}

static bool bone_ir_lower_call(
    BoneIrLowerer *lowerer, BoneExprId id, const BoneExpr *source, BoneIrExpression *output
) {
    output->as.call.callable = BONE_IR_NONE;
    output->as.call.receiver = BONE_IR_NONE;
    output->as.call.receiver_access = BONE_ACCESS_OWNED;
    output->as.call.variant = BONE_IR_NONE;
    output->as.call.definition = BONE_IR_NONE;
    output->as.call.effect_parameter = BONE_IR_NONE;
    output->as.call.callee = source->as.call.callee;
    BoneResolution resolution = bone_ir_callee_resolution(lowerer, source->as.call.callee);
    const BoneMethodResolution *method = &lowerer->types->method_resolutions[id];
    const BoneTypeConstruction *construction = &lowerer->types->constructions[id];
    BoneType callee_type = lowerer->types->expressions[source->as.call.callee];
    if (method->kind != BONE_METHOD_RESOLUTION_NONE) {
        output->as.call.kind = BONE_IR_CALL_METHOD;
        output->as.call.callable = lowerer->method_callables[method->requirement];
        const BoneExpr *callee = &lowerer->syntax->expressions[source->as.call.callee];
        output->as.call.receiver = callee->as.field.base;
        output->as.call.receiver_access
            = lowerer->syntax->parameters[
                lowerer->syntax->trait_methods[method->requirement].first_parameter
            ].access;
        output->as.call.evidence = bone_ir_method_evidence(
            lowerer, method, callee->as.field.base);
        BoneParameterId parameter
            = lowerer->syntax->trait_methods[method->requirement].first_parameter;
        if (parameter != BONE_AST_NONE) parameter = lowerer->syntax->parameters[parameter].next;
        output->as.call.operands = bone_ir_parameter_arguments(
            lowerer, source->as.call.first_argument, parameter
        );
    } else if (construction->definition != BONE_AST_NONE) {
        output->as.call.kind = BONE_IR_CALL_DISTINCT_CONSTRUCTOR;
        output->as.call.definition = construction->definition;
        output->as.call.operands = bone_ir_positional_arguments(
            lowerer, source->as.call.first_argument
        );
    } else if (callee_type.kind == BONE_TYPE_VARIANT) {
        const BoneVariantConstructor *variant = bone_type_variant_constructor(
            lowerer->types, callee_type
        );
        output->as.call.kind = BONE_IR_CALL_ENUM_CONSTRUCTOR;
        output->as.call.variant = variant->variant;
        output->as.call.definition = lowerer->syntax->variants[variant->variant].owner_item;
        output->as.call.operands = bone_ir_field_arguments(
            lowerer, source->as.call.first_argument
        );
    } else if (callee_type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        output->as.call.kind = BONE_IR_CALL_CALLBACK;
        const BoneFunctionType *function = &lowerer->types->function_types[callee_type.definition];
        output->as.call.effects = bone_ir_effect_row(
            lowerer, function->effects.atoms, function->effects.count);
        output->as.call.effect_parameter = function->effect_parameter;
        output->as.call.operands.offset = lowerer->ir->operand_count;
        BoneArgumentId argument = source->as.call.first_argument;
        for (size_t formal = 0; formal < function->parameter_count; ++formal) {
            if (!bone_ir_append_operand(lowerer, formal,
                    lowerer->syntax->arguments[argument].value)) return false;
            lowerer->ir->operands[lowerer->ir->operand_count - 1].access
                = function->accesses[formal];
            ++output->as.call.operands.count;
            argument = lowerer->syntax->arguments[argument].next;
        }
    } else if (callee_type.kind == BONE_TYPE_FUNCTION
        && callee_type.definition < lowerer->syntax->item_count
        && lowerer->syntax->items[callee_type.definition].is_lambda) {
        /* A lambda is called through its value, which holds what it captured. */
        const BoneEffectRow *row = &lowerer->effects->functions[callee_type.definition];
        output->as.call.kind = BONE_IR_CALL_CALLBACK;
        output->as.call.effects = bone_ir_effect_row(lowerer, row->atoms, row->count);
        output->as.call.effect_parameter = row->effect_parameter;
        output->as.call.operands = bone_ir_parameter_arguments(lowerer,
            source->as.call.first_argument,
            lowerer->syntax->items[callee_type.definition].first_parameter);
    } else if (callee_type.kind == BONE_TYPE_CAPABILITY_OPERATION) {
        output->as.call.kind = BONE_IR_CALL_CAPABILITY;
        output->as.call.receiver_access = BONE_ACCESS_SHARED;
        output->as.call.callable = lowerer->member_callables[callee_type.definition];
        output->as.call.operands = bone_ir_parameter_arguments(lowerer,
            source->as.call.first_argument,
            lowerer->syntax->capability_members[callee_type.definition].first_parameter);
    } else {
        BoneDefId function = resolution.kind == BONE_RESOLUTION_DEFINITION
            ? resolution.target : callee_type.definition;
        output->as.call.kind = BONE_IR_CALL_FUNCTION;
        output->as.call.callable = lowerer->definition_callables[function];
        output->as.call.operands = bone_ir_parameter_arguments(lowerer,
            source->as.call.first_argument, lowerer->syntax->items[function].first_parameter);
    }
    const BoneCallInstantiation *instantiation
        = &lowerer->types->call_instantiations[id];
    if (instantiation->function != BONE_AST_NONE) {
        BoneIrTypeId *arguments = instantiation->argument_count == 0 ? NULL
            : bone_ir_allocate(instantiation->argument_count, sizeof(*arguments), false);
        if (instantiation->argument_count != 0 && arguments == NULL) return false;
        for (size_t index = 0; index < instantiation->argument_count; ++index) {
            arguments[index] = bone_ir_type(lowerer,
                lowerer->types->call_instantiation_arguments[
                    instantiation->argument_offset + index
                ]);
            if (arguments[index] == BONE_IR_NONE) {
                free(arguments);
                return false;
            }
        }
        output->as.call.type_arguments.offset = lowerer->ir->type_id_count;
        for (size_t index = 0; index < instantiation->argument_count; ++index) {
            if (!bone_ir_append_type_id(lowerer, arguments[index])) {
                free(arguments);
                return false;
            }
            ++output->as.call.type_arguments.count;
        }
        free(arguments);
    } else {
        output->as.call.type_arguments.offset = lowerer->ir->type_id_count;
    }
    if (!bone_ir_append_bound_evidence(lowerer, output)) return false;
    const BoneEffectCallInstantiation *effect
        = bone_effect_call_instantiation(lowerer->effects, id);
    if (effect != NULL) {
        output->as.call.effects = bone_ir_effect_row(lowerer, effect->row_count == 0 ? NULL
            : lowerer->effects->call_rows + effect->row_offset, effect->row_count);
        output->as.call.effect_parameter = effect->parameter;
    } else if (output->as.call.callable != BONE_IR_NONE) {
        output->as.call.effects = lowerer->ir->callables[output->as.call.callable].effects;
        output->as.call.effect_parameter
            = lowerer->ir->callables[output->as.call.callable].effect_parameter;
    }
    if (output->as.call.kind <= BONE_IR_CALL_METHOD
        && !bone_ir_instantiate_call_effects(lowerer, source, output)) return false;
    if (lowerer->failed) {
        bone_diagnostics_add(lowerer->diagnostics, "BONE-INTERNAL-006",
            BONE_SEVERITY_ERROR, source->span,
            "call %zu produced invalid semantic metadata", id);
    }
    return !lowerer->failed;
}

/* Whether the expression selects a part of its base: a record field, a tuple
   element, the underlying value of a distinct value, or `base[index]`. */
static bool bone_ir_is_projection(const BoneIrLowerer *lowerer, BoneExprId id) {
    const BoneExpr *expression = &lowerer->syntax->expressions[id];
    if (expression->kind == BONE_EXPR_BINARY) {
        return expression->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET;
    }
    return expression->kind == BONE_EXPR_FIELD
        && (lowerer->types->field_resolutions[id] != BONE_AST_NONE
            || lowerer->types->tuple_projections[id] != BONE_AST_NONE
            || lowerer->types->value_projections[id]);
}

/*
 * Lowers a chain of projections to one place: its root, which is a local when
 * the chain starts at one and otherwise a temporary value, and one projection
 * per step, outermost last.
 */
static bool bone_ir_lower_place(
    BoneIrLowerer *lowerer, BoneExprId id, BoneIrExpression *output
) {
    size_t chain_count = 0;
    BoneExprId current = id;
    while (bone_ir_is_projection(lowerer, current)) {
        ++chain_count;
        const BoneExpr *step = &lowerer->syntax->expressions[current];
        current = step->kind == BONE_EXPR_FIELD ? step->as.field.base : step->as.binary.left;
    }
    BoneExprId *chain = bone_ir_allocate(chain_count, sizeof(*chain), false);
    if (chain == NULL && chain_count != 0) return false;
    current = id;
    for (size_t step_index = 0; step_index < chain_count; ++step_index) {
        chain[step_index] = current;
        const BoneExpr *step = &lowerer->syntax->expressions[current];
        current = step->kind == BONE_EXPR_FIELD ? step->as.field.base : step->as.binary.left;
    }
    BoneIrPlace place = {
        .root_kind = BONE_IR_PLACE_ROOT_TEMPORARY,
        .local = BONE_IR_NONE,
        .temporary = current,
        .type = output->type,
        .projections = {lowerer->ir->projection_count, chain_count},
        .root_span = lowerer->syntax->expressions[current].span,
    };
    if (lowerer->syntax->expressions[current].kind == BONE_EXPR_PATH) {
        BoneResolution root = lowerer->hir->resolutions[current];
        if (root.kind == BONE_RESOLUTION_LOCAL) {
            place.root_kind = BONE_IR_PLACE_ROOT_LOCAL;
            place.local = root.target;
            place.temporary = BONE_IR_NONE;
        }
    }
    for (size_t projection = chain_count; projection != 0; --projection) {
        BoneExprId step_id = chain[projection - 1];
        const BoneExpr *step = &lowerer->syntax->expressions[step_id];
        BoneIrTypeId type = bone_ir_type(lowerer, lowerer->types->expressions[step_id]);
        BoneIrProjection lowered = {
            .type = type,
            .field = BONE_IR_NONE,
            .ordinal = BONE_IR_NONE,
            .index = BONE_IR_NONE,
            .span = step->span,
        };
        bool valid = type != BONE_IR_NONE;
        if (step->kind == BONE_EXPR_BINARY) {
            lowered.kind = BONE_IR_PROJECTION_INDEX;
            lowered.index = step->as.binary.right;
        } else if (lowerer->types->value_projections[step_id]) {
            lowered.kind = BONE_IR_PROJECTION_VALUE;
        } else if (lowerer->types->tuple_projections[step_id] != BONE_AST_NONE) {
            lowered.kind = BONE_IR_PROJECTION_TUPLE_FIELD;
            lowered.ordinal = lowerer->types->tuple_projections[step_id];
        } else {
            lowered.kind = BONE_IR_PROJECTION_FIELD;
            lowered.field = lowerer->types->field_resolutions[step_id];
        }
        if (!valid || !bone_ir_append_projection(lowerer, lowered)) {
            free(chain);
            return false;
        }
    }
    free(chain);
    output->kind = BONE_IR_EXPR_PLACE;
    return bone_ir_append_place(lowerer, place, &output->as.place);
}

/* Adds the locals a destructuring `let` binds to its block's cleanup. */
static bool bone_ir_pattern_cleanup(
    BoneIrLowerer *lowerer, BonePatternId id, size_t *count
) {
    const BonePattern *pattern = &lowerer->syntax->patterns[id];
    if (pattern->kind == BONE_PATTERN_BINDING) {
        if (!bone_ir_append_cleanup_local(lowerer, lowerer->pattern_locals[id])) return false;
        ++*count;
    }
    for (BonePatternBindingId child = pattern->first_binding; child != BONE_AST_NONE;
        child = lowerer->syntax->pattern_bindings[child].next) {
        if (!bone_ir_pattern_cleanup(lowerer,
                lowerer->syntax->pattern_bindings[child].pattern, count)) return false;
        /* Every alternative binds the first one's locals. */
        if (pattern->kind == BONE_PATTERN_OR) break;
    }
    return true;
}

static bool bone_ir_lower_expressions(BoneIrLowerer *lowerer) {
    size_t count = lowerer->syntax->expression_count;
    if (count != 0) {
        lowerer->ir->expressions = bone_ir_allocate(count,
            sizeof(*lowerer->ir->expressions), true);
        if (lowerer->ir->expressions == NULL) return false;
    }
    lowerer->ir->expression_count = count;
    lowerer->head_positions = bone_ir_head_positions(lowerer);
    if (lowerer->head_positions == NULL && count != 0) return false;
    for (size_t id = 0; id < count; ++id) {
        const BoneExpr *source = &lowerer->syntax->expressions[id];
        BoneIrExpression *output = &lowerer->ir->expressions[id];
        output->as.place = BONE_IR_NONE;
        output->span = source->span;
        output->type = BONE_IR_NONE;
        BoneType frontend_type = lowerer->types->expressions[id];
        bool transient_head = frontend_type.kind == BONE_TYPE_UNKNOWN
            || frontend_type.kind == BONE_TYPE_VARIANT
            || frontend_type.kind == BONE_TYPE_TRAIT_METHOD;
        if (!transient_head) {
            output->type = bone_ir_type(lowerer, lowerer->types->expressions[id]);
        }
        output->capability_roots = bone_ir_provenance(
            lowerer, lowerer->types->expression_capability_origins[id]
        );
        output->operation_roots = bone_ir_provenance(
            lowerer, lowerer->types->expression_operation_origins[id]
        );
        switch (source->kind) {
            case BONE_EXPR_INTEGER: {
                output->kind = BONE_IR_EXPR_INTEGER;
                /* Type checking rejected every out-of-range literal except
                   9223372036854775808 negated directly; that negation is
                   lowered to its value below, leaving this operand unused. */
                if (!bone_integer_literal_value(
                    lowerer->source, source->as.literal, &output->as.integer)) {
                    output->as.integer = INT64_MIN;
                }
                break;
            }
            case BONE_EXPR_STRING:
                output->kind = BONE_IR_EXPR_STRING;
                if (!bone_text_literal_value(lowerer->source, source->as.literal,
                        &output->as.string.bytes, &output->as.string.length)) return false;
                break;
            case BONE_EXPR_BOOL:
                output->kind = BONE_IR_EXPR_BOOL;
                output->as.boolean = source->as.bool_value;
                break;
            case BONE_EXPR_UNIT: output->kind = BONE_IR_EXPR_UNIT; break;
            case BONE_EXPR_PATH: {
                BoneResolution resolution = bone_type_path_resolution(
                    lowerer->hir, lowerer->types, id);
                if (resolution.kind == BONE_RESOLUTION_LOCAL) {
                    output->kind = BONE_IR_EXPR_PLACE;
                    if (output->type == BONE_IR_NONE) {
                        output->type = lowerer->ir->locals[resolution.target].type;
                    }
                    BoneIrPlace place = {
                        .root_kind = BONE_IR_PLACE_ROOT_LOCAL,
                        .local = resolution.target,
                        .temporary = BONE_IR_NONE,
                        .type = output->type,
                        .projections = {lowerer->ir->projection_count, 0},
                        .root_span = source->span,
                    };
                    if (!bone_ir_append_place(lowerer, place, &output->as.place)) {
                        return false;
                    }
                } else if (resolution.kind == BONE_RESOLUTION_REFINEMENT_SELF) {
                    output->kind = BONE_IR_EXPR_REFINEMENT_SELF;
                    output->as.definition = resolution.target;
                } else if (resolution.kind == BONE_RESOLUTION_DEFINITION) {
                    output->kind = BONE_IR_EXPR_DEFINITION;
                    output->as.definition = resolution.target;
                } else {
                    bone_diagnostics_add(lowerer->diagnostics, "BONE-INTERNAL-006",
                        BONE_SEVERITY_ERROR, source->span,
                        "unsupported path expression %zu resolution %d",
                        id, (int)resolution.kind);
                    return false;
                }
                break;
            }
            case BONE_EXPR_UNARY: {
                BoneExprId operand = source->as.unary.operand;
                int64_t value = 0;
                if (source->as.unary.operator_kind == BONE_TOKEN_MINUS
                    && lowerer->syntax->expressions[operand].kind == BONE_EXPR_INTEGER
                    && !bone_integer_literal_value(lowerer->source,
                        lowerer->syntax->expressions[operand].as.literal, &value)
                    && bone_negated_integer_literal_value(lowerer->source, source->span,
                        lowerer->syntax->expressions[operand].span, &value)) {
                    /* -9223372036854775808: its operand is not an Int64. */
                    output->kind = BONE_IR_EXPR_INTEGER;
                    output->as.integer = value;
                    break;
                }
                output->kind = BONE_IR_EXPR_UNARY;
                output->as.unary.operator_kind = source->as.unary.operator_kind;
                output->as.unary.operand = operand;
                break;
            }
            case BONE_EXPR_BINARY:
                if (source->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET) {
                    if (!bone_ir_lower_place(lowerer, id, output)) return false;
                    break;
                }
                output->kind = BONE_IR_EXPR_BINARY;
                output->as.binary.left = source->as.binary.left;
                output->as.binary.operator_kind = source->as.binary.operator_kind;
                output->as.binary.right = source->as.binary.right;
                break;
            case BONE_EXPR_CALL:
                output->kind = BONE_IR_EXPR_CALL;
                if (!bone_ir_lower_call(lowerer, id, source, output)) {
                    bone_diagnostics_add(lowerer->diagnostics, "BONE-INTERNAL-006",
                        BONE_SEVERITY_ERROR, source->span,
                        "failed to lower call expression %zu", id);
                    return false;
                }
                break;
            case BONE_EXPR_TYPE_APPLICATION:
                output->kind = BONE_IR_EXPR_COMPILE_TIME_HEAD;
                if (!lowerer->head_positions[id]) return false;
                break;
            case BONE_EXPR_FIELD:
                {
                BoneCapabilityMemberId bound_member = bone_ir_bound_member(lowerer, source);
                if (bone_ir_is_projection(lowerer, id)) {
                    if (!bone_ir_lower_place(lowerer, id, output)) return false;
                } else if (lowerer->types->variant_resolutions[id] != BONE_AST_NONE
                    && lowerer->syntax->variants[
                        lowerer->types->variant_resolutions[id]
                    ].first_field == BONE_AST_NONE) {
                    output->kind = BONE_IR_EXPR_VARIANT;
                    output->as.variant.variant = lowerer->types->variant_resolutions[id];
                } else if (frontend_type.kind == BONE_TYPE_CAPABILITY_OPERATION
                    || bound_member != BONE_AST_NONE) {
                    BoneCapabilityMemberId member
                        = frontend_type.kind == BONE_TYPE_CAPABILITY_OPERATION
                        ? frontend_type.definition : bound_member;
                    output->kind = BONE_IR_EXPR_BOUND_OPERATION;
                    output->as.operation.receiver = source->as.field.base;
                    output->as.operation.callable
                        = lowerer->member_callables[member];
                    output->type = bone_ir_callable_type(
                        lowerer, output->as.operation.callable);
                    if (output->type == BONE_IR_NONE) return false;
                } else {
                    output->kind = BONE_IR_EXPR_COMPILE_TIME_HEAD;
                    if (!lowerer->head_positions[id]) return false;
                }
                break;
                }
            case BONE_EXPR_RECORD: {
                BoneType type = lowerer->types->expressions[id];
                BoneIrTypeId ir_type = bone_ir_type(lowerer, type);
                if (ir_type == BONE_IR_NONE) return false;
                output->kind = BONE_IR_EXPR_RECORD;
                output->as.record.definition = lowerer->ir->types[ir_type].definition;
                output->as.record.fields
                    = lowerer->syntax->items[output->as.record.definition].kind
                            == BONE_ITEM_CAPABILITY
                    ? bone_ir_positional_arguments(lowerer, source->as.record.first_field)
                    : bone_ir_field_arguments(lowerer, source->as.record.first_field);
                output->as.record.base = BONE_IR_NONE;
                output->as.record.wrapper = BONE_IR_NONE;
                break;
            }
            case BONE_EXPR_RECORD_UPDATE: {
                BoneIrTypeId ir_type = bone_ir_type(lowerer, frontend_type);
                if (ir_type == BONE_IR_NONE) return false;
                output->kind = BONE_IR_EXPR_RECORD;
                BoneIrDefinitionId definition = lowerer->ir->types[ir_type].definition;
                output->as.record.wrapper = BONE_IR_NONE;
                if (definition < lowerer->ir->definition_count
                    && (lowerer->ir->definitions[definition].kind
                            == BONE_IR_DEFINITION_DISTINCT
                        || lowerer->ir->definitions[definition].kind
                            == BONE_IR_DEFINITION_REFINED)) {
                    BoneIrTypeId wrapped
                        = lowerer->ir->definitions[definition].representation;
                    output->as.record.wrapper = definition;
                    definition = lowerer->ir->types[wrapped].definition;
                }
                output->as.record.definition = definition;
                output->as.record.fields = bone_ir_field_arguments(
                    lowerer, source->as.record_update.first_field);
                output->as.record.base = source->as.record_update.base;
                break;
            }
            case BONE_EXPR_TUPLE:
                output->kind = BONE_IR_EXPR_TUPLE;
                output->as.tuple.operands = bone_ir_positional_arguments(
                    lowerer, source->as.tuple.first_element);
                break;
            case BONE_EXPR_IF:
                output->kind = BONE_IR_EXPR_IF;
                output->as.if_expr.condition = source->as.if_expr.condition;
                output->as.if_expr.then_branch = source->as.if_expr.then_branch;
                output->as.if_expr.else_branch = source->as.if_expr.else_branch;
                break;
            case BONE_EXPR_MATCH: {
                output->kind = BONE_IR_EXPR_MATCH;
                output->as.match_expr.scrutinee = source->as.match_expr.scrutinee;
                output->as.match_expr.test = source->as.match_expr.is_test;
                output->as.match_expr.arms.offset = lowerer->ir->arm_id_count;
                BoneMatchArmId arm = source->as.match_expr.first_arm;
                while (arm != BONE_AST_NONE) {
                    if (!bone_ir_append_arm_id(lowerer, arm)) return false;
                    ++output->as.match_expr.arms.count;
                    arm = lowerer->syntax->match_arms[arm].next;
                }
                break;
            }
            case BONE_EXPR_BLOCK: {
                output->kind = BONE_IR_EXPR_BLOCK;
                output->as.block.statements.offset = lowerer->ir->statement_id_count;
                output->as.block.cleanup.offset = lowerer->ir->cleanup_local_count;
                BoneStatementId statement = source->as.block.first_statement;
                while (statement != BONE_AST_NONE) {
                    if (!bone_ir_append_statement_id(lowerer, statement)) return false;
                    ++output->as.block.statements.count;
                    const BoneStatement *entry = &lowerer->syntax->statements[statement];
                    if ((entry->kind == BONE_STATEMENT_LET
                            || entry->kind == BONE_STATEMENT_VAR)
                        && entry->as.let_statement.pattern != BONE_AST_NONE) {
                        if (!bone_ir_pattern_cleanup(lowerer,
                                entry->as.let_statement.pattern,
                                &output->as.block.cleanup.count)) return false;
                    } else if (entry->kind == BONE_STATEMENT_LET
                        || entry->kind == BONE_STATEMENT_VAR) {
                        BoneIrLocalId local = lowerer->binding_locals[statement];
                        if (!bone_ir_append_cleanup_local(lowerer, local)) return false;
                        ++output->as.block.cleanup.count;
                    }
                    statement = lowerer->syntax->statements[statement].next;
                }
                break;
            }
            case BONE_EXPR_TRY: {
                output->kind = BONE_IR_EXPR_TRY;
                output->as.try_expr.call = source->as.try_expr.call;
                output->as.try_expr.arms.offset = lowerer->ir->arm_id_count;
                output->as.try_expr.success = BONE_IR_NONE;
                BoneMatchArmId arm = source->as.try_expr.first_arm;
                while (arm != BONE_AST_NONE) {
                    if (!bone_ir_append_arm_id(lowerer, arm)) return false;
                    ++output->as.try_expr.arms.count;
                    BonePatternId pattern = lowerer->syntax->match_arms[arm].pattern;
                    if (lowerer->types->pattern_results[pattern]) {
                        output->as.try_expr.success = arm;
                    }
                    arm = lowerer->syntax->match_arms[arm].next;
                }
                break;
            }
            case BONE_EXPR_RESULT: output->kind = BONE_IR_EXPR_RESULT; break;
            case BONE_EXPR_OLD: {
                BoneSnapshotId snapshot = lowerer->contracts->expression_snapshots[id];
                output->kind = BONE_IR_EXPR_SNAPSHOT_READ;
                output->as.snapshot = snapshot;
                break;
            }
            case BONE_EXPR_COLLECTION:
                output->kind = BONE_IR_EXPR_COLLECTION;
                output->as.collection.is_map = source->as.collection.is_map;
                output->as.collection.operands = bone_ir_positional_arguments(
                    lowerer, source->as.collection.first_element);
                break;
            case BONE_EXPR_ITERATION:
                /* The pattern and what it binds are lowered with the other
                   patterns, in bone_ir_lower_statements_arms. */
                output->kind = BONE_IR_EXPR_ITERATION;
                output->as.iteration.kind = source->as.iteration.kind;
                output->as.iteration.source = source->as.iteration.source;
                output->as.iteration.range_end
                    = source->as.iteration.range_end == BONE_AST_NONE
                        ? BONE_IR_NONE : source->as.iteration.range_end;
                output->as.iteration.pattern = BONE_IR_NONE;
                output->as.iteration.body = source->as.iteration.body;
                break;
            case BONE_EXPR_LAMBDA: {
                BoneDefId lambda = source->as.lambda_item;
                output->kind = BONE_IR_EXPR_LAMBDA;
                output->as.lambda.callable = lowerer->definition_callables[lambda];
                output->as.lambda.captures.offset = lowerer->ir->root_count;
                output->as.lambda.captures.count = 0;
                for (size_t capture = 0; capture < lowerer->hir->capture_count; ++capture) {
                    if (lowerer->hir->captures[capture].lambda != lambda) continue;
                    if (!bone_ir_append_root(lowerer, lowerer->hir->captures[capture].outer)) {
                        return false;
                    }
                    ++output->as.lambda.captures.count;
                }
                break;
            }
            case BONE_EXPR_ERROR: return false;
        }
        if (output->kind != BONE_IR_EXPR_COMPILE_TIME_HEAD && output->type == BONE_IR_NONE) {
            bone_diagnostics_add(lowerer->diagnostics, "BONE-INTERNAL-006",
                BONE_SEVERITY_ERROR, source->span,
                "expression %zu has no exact IR type (frontend kind %d)",
                id, (int)frontend_type.kind);
            return false;
        }
    }
    return !lowerer->failed;
}

static bool bone_ir_lower_pattern(
    BoneIrLowerer *lowerer, BonePatternId source_id, BoneIrPatternId *result
) {
    const BonePattern *source = &lowerer->syntax->patterns[source_id];
    BoneIrPattern *pattern = &lowerer->ir->patterns[source_id];
    /* An error pattern that names a whole error type matches every error of
       that type: its type is the test, the pattern itself a wildcard. */
    bool type_test = lowerer->types->pattern_type_tests[source_id];
    switch (source->kind) {
        case BONE_PATTERN_WILDCARD: pattern->kind = BONE_IR_PATTERN_WILDCARD; break;
        case BONE_PATTERN_BOOL: pattern->kind = BONE_IR_PATTERN_BOOL; break;
        case BONE_PATTERN_BINDING: pattern->kind = BONE_IR_PATTERN_BINDING; break;
        case BONE_PATTERN_VARIANT:
            pattern->kind = type_test ? BONE_IR_PATTERN_WILDCARD : BONE_IR_PATTERN_VARIANT;
            break;
        case BONE_PATTERN_RECORD: pattern->kind = BONE_IR_PATTERN_RECORD; break;
        case BONE_PATTERN_TUPLE: pattern->kind = BONE_IR_PATTERN_TUPLE; break;
        case BONE_PATTERN_INTEGER: pattern->kind = BONE_IR_PATTERN_INTEGER; break;
        case BONE_PATTERN_TEXT: pattern->kind = BONE_IR_PATTERN_TEXT; break;
        case BONE_PATTERN_OR: pattern->kind = BONE_IR_PATTERN_OR; break;
        case BONE_PATTERN_RANGE: pattern->kind = BONE_IR_PATTERN_RANGE; break;
    }
    pattern->type = bone_ir_type(lowerer, lowerer->types->pattern_types[source_id]);
    pattern->span = source->span;
    pattern->variant = BONE_IR_NONE;
    pattern->definition = BONE_IR_NONE;
    pattern->binding = BONE_IR_NONE;
    pattern->children.offset = lowerer->ir->pattern_child_count;
    if (pattern->type == BONE_IR_NONE) return false;

    size_t child_count = 0;
    BonePatternBindingId child = source->first_binding;
    while (child != BONE_AST_NONE) {
        ++child_count;
        child = lowerer->syntax->pattern_bindings[child].next;
    }
    BoneIrPatternChild *edges = NULL;
    if (!bone_ir_grow((void **)&lowerer->ir->pattern_children,
        &lowerer->ir->pattern_child_count, &lowerer->pattern_child_capacity,
        child_count, sizeof(*edges), (void **)&edges)) return false;
    pattern->children.count = child_count;

    if (source->kind == BONE_PATTERN_BINDING) {
        pattern->binding = lowerer->pattern_locals[source_id];
    } else if (source->kind == BONE_PATTERN_BOOL) {
        pattern->boolean = source->bool_value;
    } else if (source->kind == BONE_PATTERN_INTEGER) {
        if (!bone_integer_pattern_value(
            lowerer->source, source->span, &pattern->integer)) return false;
    } else if (source->kind == BONE_PATTERN_TEXT) {
        if (!bone_text_literal_value(lowerer->source, source->span,
                &pattern->text.bytes, &pattern->text.length)) return false;
    } else if (source->kind == BONE_PATTERN_VARIANT && !type_test) {
        pattern->variant = lowerer->types->pattern_variant_resolutions[source_id];
    } else if (source->kind == BONE_PATTERN_RECORD) {
        pattern->definition = lowerer->ir->types[pattern->type].definition;
    }

    child = source->first_binding;
    for (size_t index = 0; index < child_count; ++index) {
        const BonePatternBinding *source_edge
            = &lowerer->syntax->pattern_bindings[child];
        size_t edge_index = pattern->children.offset + index;
        lowerer->ir->pattern_children[edge_index].field = BONE_IR_NONE;
        lowerer->ir->pattern_children[edge_index].ordinal = BONE_IR_NONE;
        if (source->kind == BONE_PATTERN_RECORD) {
            lowerer->ir->pattern_children[edge_index].field
                = lowerer->types->pattern_field_resolutions[child];
        } else if (source->kind == BONE_PATTERN_TUPLE) {
            lowerer->ir->pattern_children[edge_index].ordinal
                = lowerer->types->pattern_tuple_ordinals[child];
        } else if (source->kind == BONE_PATTERN_VARIANT) {
            lowerer->ir->pattern_children[edge_index].ordinal = index;
        }
        BoneIrPatternId child_pattern = BONE_IR_NONE;
        if (!bone_ir_lower_pattern(lowerer, source_edge->pattern,
                &child_pattern)) return false;
        lowerer->ir->pattern_children[edge_index].pattern = child_pattern;
        child = source_edge->next;
    }
    if (source->kind == BONE_PATTERN_RANGE && !source->bool_value && child_count == 2) {
        /* Every range is stored closed. A half-open range has low < high,
           so high - 1 cannot overflow. */
        BoneIrPattern *range = &lowerer->ir->patterns[source_id];
        lowerer->ir->patterns[lowerer->ir->pattern_children[
            range->children.offset + 1].pattern].integer -= 1;
    }
    *result = source_id;
    return true;
}

/*
 * Adds the locals a pattern binds to the arm's bindings, in order, and gives
 * each binding pattern its slot among them. An alternative after the first
 * binds the first alternative's locals, so its bindings only take a slot.
 */
static bool bone_ir_collect_bindings(
    BoneIrLowerer *lowerer, BoneIrPatternId id, BoneIrArm *arm, bool later
) {
    BoneIrPattern *pattern = &lowerer->ir->patterns[id];
    if (pattern->kind == BONE_IR_PATTERN_BINDING && later) {
        for (size_t slot = 0; slot < arm->bindings.count; ++slot) {
            if (lowerer->ir->roots[arm->bindings.offset + slot] == pattern->binding) {
                pattern->slot = slot;
                return true;
            }
        }
        return false;
    }
    if (pattern->kind == BONE_IR_PATTERN_BINDING) {
        pattern->slot = arm->bindings.count;
        if (!bone_ir_append_root(lowerer, pattern->binding)
            || !bone_ir_append_cleanup_local(lowerer, pattern->binding)) return false;
        ++arm->bindings.count;
        ++arm->cleanup.count;
    }
    for (size_t index = 0; index < pattern->children.count; ++index) {
        if (!bone_ir_collect_bindings(lowerer,
            lowerer->ir->pattern_children[pattern->children.offset + index].pattern,
            arm, later || (pattern->kind == BONE_IR_PATTERN_OR && index != 0))) return false;
    }
    return true;
}

static bool bone_ir_collect_pattern_bindings(
    BoneIrLowerer *lowerer, BoneIrPatternId id, BoneIrArm *arm
) {
    return bone_ir_collect_bindings(lowerer, id, arm, false);
}

/* Collects the first arms of the binding tests of a condition, in the order
   they bind (see BoneIrArm). */
static bool bone_ir_condition_tests(BoneIrLowerer *lowerer, BoneExprId id,
    BoneMatchArmId *arms, size_t *count, size_t depth) {
    while (id != BONE_AST_NONE && depth < 4096) {
        const BoneExpr *source = &lowerer->syntax->expressions[id];
        if (source->kind == BONE_EXPR_BINARY
            && source->as.binary.operator_kind == BONE_TOKEN_AMP_AMP) {
            if (!bone_ir_condition_tests(lowerer, source->as.binary.left, arms, count,
                depth + 1)) return false;
            id = source->as.binary.right;
        } else if (source->kind == BONE_EXPR_MATCH && source->as.match_expr.binds) {
            if (*count == lowerer->syntax->match_arm_count) return false;
            arms[(*count)++] = source->as.match_expr.first_arm;
            id = lowerer->syntax->match_arms[source->as.match_expr.first_arm].value;
        } else {
            return true;
        }
        ++depth;
    }
    return true;
}

/*
 * Moves the cleanup of the binding tests of a condition to `cleanup`, a new
 * slice that ends with what `kept` lists: the tests' names are released by
 * the `if`, `while` or arm the condition belongs to (see BoneIrArm).
 */
static bool bone_ir_condition_cleanup(BoneIrLowerer *lowerer, BoneExprId condition,
    BoneIrSlice kept, BoneIrSlice *cleanup, BoneMatchArmId *arms) {
    size_t count = 0;
    if (!bone_ir_condition_tests(lowerer, condition, arms, &count, 0)) return false;
    if (count == 0) {
        *cleanup = kept;
        return true;
    }
    BoneIrSlice moved = {lowerer->ir->cleanup_local_count, 0};
    for (size_t index = count; index != 0; --index) {
        BoneIrArm *arm = &lowerer->ir->arms[arms[index - 1]];
        for (size_t local = 0; local < arm->cleanup.count; ++local) {
            if (!bone_ir_append_cleanup_local(lowerer,
                lowerer->ir->cleanup_locals[arm->cleanup.offset + local])) return false;
            ++moved.count;
        }
        lowerer->ir->arms[arms[index - 1]].cleanup.count = 0;
    }
    for (size_t local = 0; local < kept.count; ++local) {
        if (!bone_ir_append_cleanup_local(lowerer,
            lowerer->ir->cleanup_locals[kept.offset + local])) return false;
        ++moved.count;
    }
    *cleanup = moved;
    return true;
}

/* Gives each `if`, `while` and guarded arm the cleanup of its condition. */
static bool bone_ir_lower_conditions(BoneIrLowerer *lowerer) {
    if (lowerer->syntax->match_arm_count == 0) return true;
    BoneMatchArmId *arms = malloc(lowerer->syntax->match_arm_count * sizeof(*arms));
    if (arms == NULL) return false;
    bool lowered = true;
    for (size_t index = 0; lowered && index < lowerer->syntax->expression_count; ++index) {
        const BoneExpr *source = &lowerer->syntax->expressions[index];
        if (source->kind != BONE_EXPR_IF) continue;
        BoneIrSlice cleanup = {0};
        lowered = bone_ir_condition_cleanup(lowerer, source->as.if_expr.condition,
            (BoneIrSlice){lowerer->ir->cleanup_local_count, 0}, &cleanup, arms);
        lowerer->ir->expressions[index].as.if_expr.cleanup = cleanup;
    }
    for (size_t index = 0; lowered && index < lowerer->syntax->statement_count; ++index) {
        const BoneStatement *source = &lowerer->syntax->statements[index];
        if (source->kind != BONE_STATEMENT_WHILE) continue;
        BoneIrSlice cleanup = {0};
        lowered = bone_ir_condition_cleanup(lowerer, source->as.loop_statement.condition,
            (BoneIrSlice){lowerer->ir->cleanup_local_count, 0}, &cleanup, arms);
        lowerer->ir->statements[index].cleanup = cleanup;
    }
    for (size_t index = 0; lowered && index < lowerer->syntax->match_arm_count; ++index) {
        const BoneMatchArm *source = &lowerer->syntax->match_arms[index];
        if (source->guard == BONE_AST_NONE) continue;
        BoneIrSlice cleanup = {0};
        lowered = bone_ir_condition_cleanup(lowerer, source->guard,
            lowerer->ir->arms[index].cleanup, &cleanup, arms);
        lowerer->ir->arms[index].cleanup = cleanup;
    }
    free(arms);
    return lowered;
}

static bool bone_ir_lower_statements_arms(BoneIrLowerer *lowerer) {
    size_t statement_count = lowerer->syntax->statement_count;
    size_t arm_count = lowerer->syntax->match_arm_count;
    if (statement_count != 0) {
        lowerer->ir->statements = bone_ir_allocate(statement_count,
            sizeof(*lowerer->ir->statements), true);
        if (lowerer->ir->statements == NULL) return false;
    }
    if (arm_count != 0) {
        lowerer->ir->arms = bone_ir_allocate(arm_count, sizeof(*lowerer->ir->arms), true);
        if (lowerer->ir->arms == NULL) return false;
    }
    if (lowerer->syntax->pattern_count != 0) {
        lowerer->ir->patterns = bone_ir_allocate(lowerer->syntax->pattern_count,
            sizeof(*lowerer->ir->patterns), true);
        if (lowerer->ir->patterns == NULL) return false;
    }
    lowerer->ir->statement_count = statement_count;
    lowerer->ir->arm_count = arm_count;
    lowerer->ir->pattern_count = lowerer->syntax->pattern_count;
    for (size_t index = 0; index < statement_count; ++index) {
        const BoneStatement *source = &lowerer->syntax->statements[index];
        BoneIrStatement *output = &lowerer->ir->statements[index];
        output->span = source->span;
        output->local = BONE_IR_NONE;
        output->target = BONE_IR_NONE;
        output->expression = BONE_IR_NONE;
        output->condition = BONE_IR_NONE;
        output->operator_kind = BONE_TOKEN_EOF;
        output->pattern = BONE_IR_NONE;
        output->else_block = BONE_IR_NONE;
        if (source->kind == BONE_STATEMENT_LET || source->kind == BONE_STATEMENT_VAR) {
            output->kind = BONE_IR_STATEMENT_LET;
            output->expression = source->as.let_statement.value;
            output->else_block = source->as.let_statement.else_block;
            if (source->as.let_statement.pattern == BONE_AST_NONE) {
                output->local = lowerer->binding_locals[index];
                continue;
            }
            /* The block the statement is in releases what it binds. */
            BoneIrArm bound = {
                .bindings = {lowerer->ir->root_count, 0},
                .cleanup = {lowerer->ir->cleanup_local_count, 0},
            };
            if (!bone_ir_lower_pattern(lowerer, source->as.let_statement.pattern,
                    &output->pattern)
                || !bone_ir_collect_pattern_bindings(lowerer, output->pattern,
                    &bound)) return false;
            output->bindings = bound.bindings;
        } else if (source->kind == BONE_STATEMENT_ASSIGNMENT) {
            output->kind = BONE_IR_STATEMENT_ASSIGNMENT;
            output->target = source->as.assignment.target;
            output->expression = source->as.assignment.value;
            output->operator_kind = source->as.assignment.operator_kind;
        } else if (source->kind == BONE_STATEMENT_LOOP
            || source->kind == BONE_STATEMENT_WHILE) {
            output->kind = source->kind == BONE_STATEMENT_LOOP
                ? BONE_IR_STATEMENT_LOOP : BONE_IR_STATEMENT_WHILE;
            output->expression = source->as.loop_statement.body;
            output->condition = source->as.loop_statement.condition;
        } else if (source->kind == BONE_STATEMENT_BREAK
            || source->kind == BONE_STATEMENT_CONTINUE) {
            output->kind = source->kind == BONE_STATEMENT_BREAK
                ? BONE_IR_STATEMENT_BREAK : BONE_IR_STATEMENT_CONTINUE;
        } else if (source->kind == BONE_STATEMENT_PANIC) {
            output->kind = BONE_IR_STATEMENT_PANIC;
            output->expression = source->as.panic_statement.message;
        } else if (source->kind == BONE_STATEMENT_FAIL) {
            output->kind = BONE_IR_STATEMENT_FAIL;
            output->expression = source->as.fail_statement.error;
        } else if (source->kind == BONE_STATEMENT_UNREACHABLE) {
            output->kind = BONE_IR_STATEMENT_UNREACHABLE;
        } else if (source->kind == BONE_STATEMENT_REQUIRE) {
            output->kind = BONE_IR_STATEMENT_REQUIRE;
            output->condition = source->as.require_statement.condition;
            output->expression = source->as.require_statement.fallback_block;
        } else if (source->kind == BONE_STATEMENT_FOR) {
            output->kind = BONE_IR_STATEMENT_FOR;
            output->expression = source->as.expression;
        } else {
            output->kind = source->kind == BONE_STATEMENT_RETURN
                ? BONE_IR_STATEMENT_RETURN : BONE_IR_STATEMENT_EXPRESSION;
            output->expression = source->as.expression;
        }
    }
    for (size_t index = 0; index < arm_count; ++index) {
        const BoneMatchArm *source = &lowerer->syntax->match_arms[index];
        BoneIrArm *output = &lowerer->ir->arms[index];
        output->span = source->span;
        output->guard = source->guard == BONE_AST_NONE ? BONE_IR_NONE : source->guard;
        output->body = source->value;
        output->bindings.offset = lowerer->ir->root_count;
        output->cleanup.offset = lowerer->ir->cleanup_local_count;
        if (!bone_ir_lower_pattern(lowerer, source->pattern, &output->pattern)
            || !bone_ir_collect_pattern_bindings(lowerer, output->pattern,
                output)) return false;
        for (size_t left = 0; left < output->cleanup.count / 2; ++left) {
            size_t right = output->cleanup.count - 1 - left;
            BoneIrLocalId temporary = lowerer->ir->cleanup_locals[
                output->cleanup.offset + left];
            lowerer->ir->cleanup_locals[output->cleanup.offset + left]
                = lowerer->ir->cleanup_locals[output->cleanup.offset + right];
            lowerer->ir->cleanup_locals[output->cleanup.offset + right] = temporary;
        }
    }
    /* The pattern of a `for` loop or quantifier, and the names it binds. */
    for (size_t index = 0; index < lowerer->syntax->expression_count; ++index) {
        const BoneExpr *source = &lowerer->syntax->expressions[index];
        if (source->kind != BONE_EXPR_ITERATION) continue;
        BoneIrExpression *output = &lowerer->ir->expressions[index];
        BoneIrArm bound = {
            .bindings = {lowerer->ir->root_count, 0},
            .cleanup = {lowerer->ir->cleanup_local_count, 0},
        };
        if (!bone_ir_lower_pattern(lowerer, source->as.iteration.pattern,
                &output->as.iteration.pattern)
            || !bone_ir_collect_pattern_bindings(lowerer, output->as.iteration.pattern,
                &bound)) return false;
        /* Released in the reverse of the order they were bound in. */
        for (size_t left = 0; left < bound.cleanup.count / 2; ++left) {
            size_t right = bound.cleanup.count - 1 - left;
            BoneIrLocalId temporary = lowerer->ir->cleanup_locals[
                bound.cleanup.offset + left];
            lowerer->ir->cleanup_locals[bound.cleanup.offset + left]
                = lowerer->ir->cleanup_locals[bound.cleanup.offset + right];
            lowerer->ir->cleanup_locals[bound.cleanup.offset + right] = temporary;
        }
        output->as.iteration.bindings = bound.bindings;
        output->as.iteration.cleanup = bound.cleanup;
    }
    /* The error patterns of `fails` lines belong to no arm. */
    for (size_t index = 0; index < lowerer->syntax->contract_condition_count; ++index) {
        BonePatternId pattern = lowerer->syntax->contract_conditions[index].pattern;
        BoneIrPatternId lowered = BONE_IR_NONE;
        if (pattern != BONE_AST_NONE
            && !bone_ir_lower_pattern(lowerer, pattern, &lowered)) return false;
    }
    return bone_ir_lower_conditions(lowerer);
}

/* The callable whose own clause an obligation is, or BONE_IR_NONE for a type's. */
static BoneIrCallableId bone_ir_obligation_callable(const BoneIr *ir,
    const BoneIrObligation *obligation) {
    if (obligation->owner_kind == BONE_CONTRACT_OWNER_CAPABILITY_MEMBER
        || obligation->owner_kind == BONE_CONTRACT_OWNER_TRAIT_METHOD) return obligation->owner;
    if (obligation->owner_kind == BONE_CONTRACT_OWNER_ITEM) {
        return ir->definitions[obligation->owner].callable;
    }
    return BONE_IR_NONE;
}

/* Every callable's obligations in checking order: an implementation method's
   trait method's clauses, or an operation's interface operation's clauses,
   then its own. */
static bool bone_ir_list_contracts(BoneIrLowerer *lowerer) {
    BoneIr *ir = lowerer->ir;
    if (ir->obligation_count == 0) return true;
    /* Each callable's own obligations, in order: owned[starts[c] .. starts[c + 1]). */
    size_t *starts = calloc(ir->callable_count + 2, sizeof(*starts));
    size_t *owned = malloc(ir->obligation_count * sizeof(*owned));
    if (starts == NULL || owned == NULL) {
        free(starts);
        free(owned);
        return false;
    }
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        BoneIrCallableId owner = bone_ir_obligation_callable(ir, &ir->obligations[index]);
        if (owner < ir->callable_count) ++starts[owner + 2];
    }
    for (size_t callable = 0; callable < ir->callable_count; ++callable) {
        starts[callable + 2] += starts[callable + 1];
    }
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        BoneIrCallableId owner = bone_ir_obligation_callable(ir, &ir->obligations[index]);
        if (owner < ir->callable_count) owned[starts[owner + 1]++] = index;
    }
    size_t capacity = 0;
    for (size_t callable = 0; callable < ir->callable_count; ++callable) {
        BoneIrCallableId owners[2] = {ir->callables[callable].requirement, callable};
        for (size_t pass = 0; pass < 2; ++pass) {
            if (owners[pass] < ir->callable_count) {
                capacity += starts[owners[pass] + 1] - starts[owners[pass]];
            }
        }
    }
    ir->obligation_ids = capacity == 0 ? NULL
        : bone_ir_allocate(capacity, sizeof(*ir->obligation_ids), false);
    if (capacity != 0 && ir->obligation_ids == NULL) {
        free(starts);
        free(owned);
        return false;
    }
    for (size_t callable = 0; callable < ir->callable_count; ++callable) {
        BoneIrCallable *entry = &ir->callables[callable];
        entry->contracts.offset = ir->obligation_id_count;
        BoneIrCallableId owners[2] = {entry->requirement, callable};
        for (size_t pass = 0; pass < 2; ++pass) {
            if (owners[pass] >= ir->callable_count) continue;
            for (size_t at = starts[owners[pass]]; at < starts[owners[pass] + 1]; ++at) {
                ir->obligation_ids[ir->obligation_id_count++] = owned[at];
            }
        }
        entry->contracts.count = ir->obligation_id_count - entry->contracts.offset;
    }
    free(starts);
    free(owned);
    return true;
}

/*
 * `length(old(e))` and `byte_length(old(e))` snapshot the length of `e` on
 * entry rather than `e` itself. The value is the same, since a length cannot
 * fail or stop, but a snapshot of a text, list, map or bytes would share it
 * with the body, whose first write to an `inout` parameter would then copy
 * it on every call. The `old` expression becomes the call on `e`, which the
 * snapshot evaluates, and the call becomes the read of the snapshot.
 */
static bool bone_ir_snapshot_lengths(BoneIrLowerer *lowerer) {
    BoneIr *ir = lowerer->ir;
    for (BoneIrExpressionId id = 0; id < ir->expression_count; ++id) {
        BoneIrExpression *call = &ir->expressions[id];
        if (call->kind != BONE_IR_EXPR_CALL || call->as.call.kind != BONE_IR_CALL_FUNCTION
            || call->as.call.operands.count != 1
            || call->as.call.callable >= ir->callable_count) continue;
        BoneIrDefinitionId owner = ir->callables[call->as.call.callable].owner;
        if (owner >= ir->definition_count) continue;
        BoneIntrinsic intrinsic = ir->definitions[owner].intrinsic;
        if (intrinsic != BONE_INTRINSIC_TEXT_LENGTH
            && intrinsic != BONE_INTRINSIC_TEXT_BYTE_LENGTH
            && intrinsic != BONE_INTRINSIC_BYTES_LENGTH
            && intrinsic != BONE_INTRINSIC_LIST_LENGTH
            && intrinsic != BONE_INTRINSIC_MAP_LENGTH) continue;
        BoneIrOperand operand = ir->operands[call->as.call.operands.offset];
        if (operand.value >= ir->expression_count
            || ir->expressions[operand.value].kind != BONE_IR_EXPR_SNAPSHOT_READ) continue;
        BoneIrExpressionId old = operand.value;
        BoneIrSnapshot *snapshot = &ir->snapshots[ir->expressions[old].as.snapshot];
        BoneIrSlice operands = {.offset = ir->operand_count, .count = 1};
        if (!bone_ir_append_operand(lowerer, operand.formal, snapshot->operand)) return false;
        ir->operands[operands.offset].access = operand.access;
        BoneIrExpression read = {
            .kind = BONE_IR_EXPR_SNAPSHOT_READ,
            .span = call->span,
            .type = call->type,
            .as.snapshot = ir->expressions[old].as.snapshot,
        };
        ir->expressions[old] = *call;
        ir->expressions[old].as.call.operands = operands;
        *call = read;
        snapshot->read = id;
        snapshot->operand = old;
        snapshot->type = call->type;
    }
    return true;
}

static bool bone_ir_lower_contracts(BoneIrLowerer *lowerer) {
    size_t obligation_count = lowerer->contracts->obligation_count;
    size_t snapshot_count = lowerer->contracts->snapshot_count;
    size_t loop_obligation_count = lowerer->contracts->loop_obligation_count;
    if (obligation_count != 0) {
        lowerer->ir->obligations = bone_ir_allocate(obligation_count,
            sizeof(*lowerer->ir->obligations), true);
        if (lowerer->ir->obligations == NULL) return false;
    }
    if (snapshot_count != 0) {
        lowerer->ir->snapshots = bone_ir_allocate(snapshot_count,
            sizeof(*lowerer->ir->snapshots), true);
        if (lowerer->ir->snapshots == NULL) return false;
    }
    if (loop_obligation_count != 0) {
        lowerer->ir->loop_obligations = bone_ir_allocate(loop_obligation_count,
            sizeof(*lowerer->ir->loop_obligations), true);
        if (lowerer->ir->loop_obligations == NULL) return false;
    }
    lowerer->ir->obligation_count = obligation_count;
    lowerer->ir->snapshot_count = snapshot_count;
    lowerer->ir->loop_obligation_count = loop_obligation_count;
    for (size_t index = 0; index < obligation_count; ++index) {
        const BoneObligation *source = &lowerer->contracts->obligations[index];
        BoneIrObligation *output = &lowerer->ir->obligations[index];
        bool fails = source->kind == BONE_CONTRACT_FAILS;
        /* A line that names an error: a `fails` guard, or the predicate of a
           refined type with the error `try Type(value)` fails with. */
        bool guard = source->error != BONE_AST_NONE
            && (fails || source->owner_kind == BONE_CONTRACT_OWNER_TYPE);
        output->id = source->id;
        output->owner_kind = source->owner_kind;
        output->owner = source->owner;
        if (source->owner_kind == BONE_CONTRACT_OWNER_CAPABILITY_MEMBER) {
            output->owner = lowerer->member_callables[source->owner];
        } else if (source->owner_kind == BONE_CONTRACT_OWNER_TRAIT_METHOD) {
            output->owner = lowerer->method_callables[source->owner];
        }
        output->kind = source->kind;
        output->predicate = source->predicate == BONE_AST_NONE
            ? BONE_IR_NONE : source->predicate;
        output->pattern = fails && !guard ? source->pattern : BONE_IR_NONE;
        output->error = guard ? source->error : BONE_IR_NONE;
        output->span = source->span;
        output->result_available = source->result.available;
        output->result_type = source->result.available
            ? bone_ir_type(lowerer, source->result.type) : BONE_IR_NONE;
        output->snapshots = (BoneIrSlice){
            .offset = source->first_snapshot,
            .count = source->snapshot_count,
        };
    }
    for (size_t index = 0; index < snapshot_count; ++index) {
        const BoneSnapshot *source = &lowerer->contracts->snapshots[index];
        BoneIrSnapshot *output = &lowerer->ir->snapshots[index];
        output->id = source->id;
        output->obligation = source->obligation;
        output->read = source->old_expression;
        output->operand = source->operand;
        output->type = bone_ir_type(lowerer, source->type);
        if (output->type == BONE_IR_NONE) return false;
    }
    for (size_t index = 0; index < loop_obligation_count; ++index) {
        const BoneLoopObligation *source
            = &lowerer->contracts->loop_obligations[index];
        BoneIrLoopObligation *output = &lowerer->ir->loop_obligations[index];
        BoneIrCallableId callable = source->owner_member != BONE_AST_NONE
            ? lowerer->member_callables[source->owner_member]
            : source->owner_trait_method != BONE_AST_NONE
                ? lowerer->method_callables[source->owner_trait_method]
                : lowerer->definition_callables[source->owner];
        BoneIrStatement *loop = &lowerer->ir->statements[source->loop_statement];
        if (loop->loop_obligations.count == 0) loop->loop_obligations.offset = index;
        ++loop->loop_obligations.count;
        *output = (BoneIrLoopObligation){
            .id = source->id,
            .kind = source->kind,
            .loop_statement = source->loop_statement,
            .callable = callable,
            .expression = source->expression,
            .expression_type = bone_ir_type(lowerer, source->expression_type),
            .span = source->span,
        };
        if (output->expression_type == BONE_IR_NONE) return false;
    }
    if (!bone_ir_snapshot_lengths(lowerer)) return false;
    return !lowerer->failed && bone_ir_list_contracts(lowerer);
}

static bool bone_ir_lower_files(BoneIrLowerer *lowerer) {
    size_t count = lowerer->file_count == 0 ? 1 : lowerer->file_count;
    lowerer->ir->files = bone_ir_allocate(count, sizeof(*lowerer->ir->files), true);
    if (lowerer->ir->files == NULL) return false;
    lowerer->ir->file_count = count;
    if (lowerer->file_count == 0) {
        const char *path = lowerer->source->path == NULL ? "<unknown>" : lowerer->source->path;
        lowerer->ir->files[0].path = bone_ir_copy_text(path, strlen(path));
        lowerer->ir->files[0].aggregate_end = lowerer->source->length;
        return lowerer->ir->files[0].path != NULL;
    }
    for (size_t index = 0; index < count; ++index) {
        const BonePackageFile *source = &lowerer->files[index];
        lowerer->ir->files[index].path = bone_ir_copy_text(source->path, strlen(source->path));
        lowerer->ir->files[index].aggregate_start = source->aggregate_start;
        lowerer->ir->files[index].aggregate_end = source->aggregate_end;
        if (lowerer->ir->files[index].path == NULL) return false;
    }
    return true;
}

bool bone_ir_drops_value(const BoneIr *ir, BoneIrExpressionId construct,
    BoneIrExpressionId branch) {
    if (branch == BONE_IR_NONE) return false;
    BoneIrTypeKind outer = ir->types[ir->expressions[construct].type].kind;
    BoneIrTypeKind inner = ir->types[ir->expressions[branch].type].kind;
    return outer == BONE_IR_TYPE_UNIT && inner != BONE_IR_TYPE_UNIT
        && inner != BONE_IR_TYPE_NEVER;
}

/* Whether the value of the expression may be dropped: it is (), or a call
   produced it that can change something besides producing its value, since
   it passes an `inout` argument or receiver or has a non-empty effect row. */
static bool bone_ir_droppable(const BoneIr *ir, BoneIrExpressionId id) {
    const BoneIrExpression *expression = &ir->expressions[id];
    BoneIrTypeKind type = ir->types[expression->type].kind;
    if (type == BONE_IR_TYPE_UNIT || type == BONE_IR_TYPE_NEVER) return true;
    if (expression->kind == BONE_IR_EXPR_TRY) {
        return bone_ir_droppable(ir, expression->as.try_expr.call);
    }
    if (expression->kind != BONE_IR_EXPR_CALL) return false;
    /* The callee's own row counts as written, with an effect-row parameter
       that this call happens to instantiate with no effects. */
    BoneIrCallableId callee = expression->as.call.callable;
    if (expression->as.call.effects.count != 0
        || expression->as.call.effect_parameter != BONE_IR_NONE
        || (callee != BONE_IR_NONE && (ir->callables[callee].effects.count != 0
            || ir->callables[callee].effect_parameter != BONE_IR_NONE))
        || (expression->as.call.receiver != BONE_IR_NONE
            && expression->as.call.receiver_access == BONE_ACCESS_EXCLUSIVE)) return true;
    for (size_t index = 0; index < expression->as.call.operands.count; ++index) {
        if (ir->operands[expression->as.call.operands.offset + index].access
            == BONE_ACCESS_EXCLUSIVE) return true;
    }
    return false;
}

/* Reports a value dropped in statement position that may not be dropped. */
static void bone_ir_check_dropped(const BoneIr *ir, BoneIrExpressionId value, bool dropped,
    BoneDiagnostics *diagnostics, bool *valid) {
    if (!dropped || bone_ir_droppable(ir, value)) return;
    const BoneIrExpression *expression = &ir->expressions[value];
    bool comparison = expression->kind == BONE_IR_EXPR_BINARY
        && expression->as.binary.operator_kind == BONE_TOKEN_EQUAL_EQUAL;
    bone_diagnostics_add(diagnostics, "BONE-TYPE-043", BONE_SEVERITY_ERROR, expression->span,
        "unused value: only () or the result of a call that passes 'inout' or has "
        "effects is dropped silently; write 'let _ = …' to drop it%s",
        comparison ? "; did you mean '='?" : "");
    *valid = false;
}

/*
 * Reports with BONE-TYPE-043 each value dropped in statement position that
 * may not be: that of every expression statement but a block's last, and
 * the value a block, `if`, `match` or `try … recover` in statement position
 * drops (bone_ir_drops_value). Needs every call's effect row. False when it
 * reported one.
 */
static bool bone_ir_check_dropped_values(const BoneIr *ir, BoneDiagnostics *diagnostics) {
    bool valid = true;
    for (BoneIrExpressionId id = 0; id < ir->expression_count; ++id) {
        const BoneIrExpression *expression = &ir->expressions[id];
        if (expression->kind == BONE_IR_EXPR_BLOCK) {
            BoneIrSlice statements = expression->as.block.statements;
            for (size_t index = 0; index < statements.count; ++index) {
                const BoneIrStatement *statement
                    = &ir->statements[ir->statement_ids[statements.offset + index]];
                if (statement->kind != BONE_IR_STATEMENT_EXPRESSION) continue;
                bone_ir_check_dropped(ir, statement->expression,
                    index + 1 != statements.count
                        || bone_ir_drops_value(ir, id, statement->expression),
                    diagnostics, &valid);
            }
        } else if (expression->kind == BONE_IR_EXPR_IF) {
            BoneIrExpressionId branches[2] = {
                expression->as.if_expr.then_branch, expression->as.if_expr.else_branch,
            };
            for (size_t index = 0; index < 2; ++index) {
                bone_ir_check_dropped(ir, branches[index],
                    bone_ir_drops_value(ir, id, branches[index]), diagnostics, &valid);
            }
        } else if (expression->kind == BONE_IR_EXPR_MATCH
            || expression->kind == BONE_IR_EXPR_TRY) {
            BoneIrSlice arms = expression->kind == BONE_IR_EXPR_MATCH
                ? expression->as.match_expr.arms : expression->as.try_expr.arms;
            for (size_t index = 0; index < arms.count; ++index) {
                BoneIrExpressionId body = ir->arms[ir->arm_ids[arms.offset + index]].body;
                bone_ir_check_dropped(ir, body, bone_ir_drops_value(ir, id, body),
                    diagnostics, &valid);
            }
        }
    }
    return valid;
}

/* A capability of type `actual` is accepted where one of type `expected` is
   expected: the same capability, or one that implements it. */
bool bone_ir_capability_accepts(const BoneIr *ir, BoneIrDefinitionId expected,
    BoneIrDefinitionId actual) {
    return expected == actual
        || (actual < ir->definition_count
            && ir->definitions[actual].kind == BONE_IR_DEFINITION_CAPABILITY
            && ir->definitions[actual].implementation_trait == expected);
}

bool bone_ir_definition_in_prelude(const BoneIr *ir, BoneIrDefinitionId definition) {
    return ir->prelude_definition_count <= ir->definition_count
        && definition < ir->definition_count
        && definition >= ir->definition_count - ir->prelude_definition_count;
}

bool bone_ir_callable_in_prelude(const BoneIr *ir, BoneIrCallableId callable) {
    const BoneIrCallable *entry = &ir->callables[callable];
    if (entry->kind == BONE_IR_CALLABLE_TEST) return false;
    if (bone_ir_definition_in_prelude(ir, entry->owner)) return true;
    return entry->requirement != BONE_IR_NONE
        && bone_ir_definition_in_prelude(ir, ir->callables[entry->requirement].owner);
}

size_t bone_ir_prelude_start(const BoneIr *ir) {
    if (ir == NULL || ir->prelude_definition_count == 0 || ir->file_count == 0) return SIZE_MAX;
    /* The prelude follows the program's files in the aggregate source. */
    size_t end = 0;
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (ir->files[index].aggregate_end > end) end = ir->files[index].aggregate_end;
    }
    return end + 1;
}

bool bone_ir_offset_in_prelude(const BoneIr *ir, size_t offset) {
    return offset >= bone_ir_prelude_start(ir);
}

BoneIrDefinitionId bone_ir_prelude_definition(const BoneIr *ir, const char *name) {
    if (ir == NULL || name == NULL
        || ir->prelude_definition_count > ir->definition_count) return BONE_IR_NONE;
    for (size_t index = ir->definition_count - ir->prelude_definition_count;
        index < ir->definition_count; ++index) {
        const BoneIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != BONE_IR_DEFINITION_TEST && definition->name != NULL
            && strcmp(definition->name, name) == 0) return index;
    }
    return BONE_IR_NONE;
}

bool bone_ir_prelude_option(const BoneIr *ir, BoneIrOption *option) {
    if (option == NULL) return false;
    *option = (BoneIrOption){BONE_IR_NONE, BONE_IR_NONE, BONE_IR_NONE};
    BoneIrDefinitionId id = bone_ir_prelude_definition(ir, "Option");
    if (id == BONE_IR_NONE) return false;
    const BoneIrDefinition *definition = &ir->definitions[id];
    if (definition->kind != BONE_IR_DEFINITION_ENUM
        || definition->generic_parameters.count != 1
        || definition->variants.offset > ir->variant_count
        || definition->variants.count > ir->variant_count - definition->variants.offset) {
        return false;
    }
    for (size_t index = 0; index < definition->variants.count; ++index) {
        BoneIrVariantId variant = definition->variants.offset + index;
        const BoneIrVariant *entry = &ir->variants[variant];
        if (entry->name == NULL) return false;
        if (strcmp(entry->name, "none") == 0 && entry->fields.count == 0) {
            option->none = variant;
        } else if (strcmp(entry->name, "some") == 0 && entry->fields.count == 1) {
            option->some = variant;
        }
    }
    if (option->none == BONE_IR_NONE || option->some == BONE_IR_NONE) return false;
    option->definition = id;
    return true;
}

bool bone_ir_type_option_payload(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *payload) {
    BoneIrOption option;
    if (ir == NULL || type >= ir->type_count || !bone_ir_prelude_option(ir, &option)) {
        return false;
    }
    const BoneIrType *entry = &ir->types[type];
    if (entry->kind != BONE_IR_TYPE_NOMINAL || entry->definition != option.definition
        || entry->argument_count != 1 || entry->argument_offset >= ir->type_id_count) {
        return false;
    }
    if (payload != NULL) *payload = ir->type_ids[entry->argument_offset];
    return true;
}

static bool bone_ir_type_collection(const BoneIr *ir, BoneIrTypeId type,
    BoneIntrinsic intrinsic, size_t arity) {
    if (ir == NULL || type >= ir->type_count) return false;
    const BoneIrType *entry = &ir->types[type];
    return entry->kind == BONE_IR_TYPE_NOMINAL && entry->definition < ir->definition_count
        && ir->definitions[entry->definition].intrinsic == intrinsic
        && entry->argument_count == arity
        && entry->argument_offset <= ir->type_id_count
        && arity <= ir->type_id_count - entry->argument_offset;
}

bool bone_ir_type_is_bytes(const BoneIr *ir, BoneIrTypeId type) {
    return bone_ir_type_collection(ir, type, BONE_INTRINSIC_BYTES, 0);
}

bool bone_ir_type_list_element(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *element) {
    if (!bone_ir_type_collection(ir, type, BONE_INTRINSIC_LIST, 1)) return false;
    if (element != NULL) *element = ir->type_ids[ir->types[type].argument_offset];
    return true;
}

bool bone_ir_type_map_entry(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *key,
    BoneIrTypeId *value) {
    if (!bone_ir_type_collection(ir, type, BONE_INTRINSIC_MAP, 2)) return false;
    if (key != NULL) *key = ir->type_ids[ir->types[type].argument_offset];
    if (value != NULL) *value = ir->type_ids[ir->types[type].argument_offset + 1];
    return true;
}

bool bone_ir_lower_scoped(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    const BoneContractTable *contracts,
    const BonePackageFile *files,
    size_t file_count,
    BoneIr *ir,
    BoneDiagnostics *diagnostics
) {
    if (source == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL || contracts == NULL || ir == NULL || diagnostics == NULL
        || (file_count != 0 && files == NULL)) {
        return bone_ir_error(diagnostics, "null compiler input passed to IR lowering");
    }
    if (!bone_ir_empty(ir)) return bone_ir_error(diagnostics, "IR lowering output must be empty");
    BoneIr lowered;
    bone_ir_init(&lowered);
    BoneIrLowerer lowerer = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .contracts = contracts,
        .files = files,
        .file_count = file_count,
        .ir = &lowered,
        .diagnostics = diagnostics,
    };
    const char *path = source->path == NULL ? "<unknown>" : source->path;
    lowered.source_path = bone_ir_copy_text(path, strlen(path));
    lowered.source_bytes = bone_ir_copy_text(source->text, source->length);
    lowered.source_length = source->length;
    if (source->line_starts != NULL && source->line_count != 0) {
        lowered.line_starts = malloc(source->line_count * sizeof(*lowered.line_starts));
        if (lowered.line_starts != NULL) {
            memcpy(lowered.line_starts, source->line_starts,
                source->line_count * sizeof(*lowered.line_starts));
            lowered.line_count = source->line_count;
        }
    }
    lowered.prelude_definition_count = syntax->prelude_item_count;
    bool valid = lowered.source_path != NULL && lowered.source_bytes != NULL;
    if (valid && !bone_ir_allocate_maps(&lowerer)) valid = bone_ir_error(diagnostics, "IR map lowering failed");
    if (valid && !bone_ir_lower_generic_metadata(&lowerer)) valid = bone_ir_error(diagnostics, "IR generic metadata lowering failed");
    if (valid && !bone_ir_lower_locals(&lowerer)) valid = bone_ir_error(diagnostics, "IR local lowering failed");
    if (valid && !bone_ir_lower_fields_variants(&lowerer)) valid = bone_ir_error(diagnostics, "IR member lowering failed");
    if (valid && !bone_ir_lower_declarations(&lowerer)) valid = bone_ir_error(diagnostics, "IR declaration lowering failed");
    if (valid && !bone_ir_lower_expressions(&lowerer)) valid = bone_ir_error(diagnostics, "IR expression lowering failed");
    if (valid && !bone_ir_lower_statements_arms(&lowerer)) valid = bone_ir_error(diagnostics, "IR control-flow lowering failed");
    if (valid && !bone_ir_lower_contracts(&lowerer)) valid = bone_ir_error(diagnostics, "IR contract lowering failed");
    if (valid && !bone_ir_lower_files(&lowerer)) valid = bone_ir_error(diagnostics, "IR source-file lowering failed");
    if (valid && !lowerer.failed) {
        /* Pattern tests implicitly produce Bool, so intern that type only
           after all source types have received their stable IDs. */
        for (size_t i = 0; i < lowered.expression_count; ++i) {
            const BoneIrExpression *expression = &lowered.expressions[i];
            if ((expression->kind == BONE_IR_EXPR_MATCH
                    && expression->as.match_expr.arms.count != 0)
                || (expression->kind == BONE_IR_EXPR_TRY
                    && expression->as.try_expr.arms.count != 0)) {
                if (bone_ir_type(&lowerer, (BoneType){.kind = BONE_TYPE_BOOL})
                    == BONE_IR_NONE) valid = false;
                break;
            }
        }
    }
    bool kept = !valid || lowerer.failed
        || bone_ir_check_dropped_values(&lowered, diagnostics);
    if (valid && !lowerer.failed) valid = bone_ir_analyze_ownership(&lowered, diagnostics);
    valid = valid && kept;
    if (valid && !lowerer.failed) valid = bone_ir_check_recursion(&lowered, diagnostics);
    bone_ir_free_maps(&lowerer);
    if (!valid || lowerer.failed) {
        if (!bone_diagnostics_has_errors(diagnostics)) {
            bone_ir_error(diagnostics, "invalid frontend metadata or allocation failure in IR lowering");
        }
        bone_ir_free(&lowered);
        return false;
    }
    *ir = lowered;
    return true;
}

bool bone_ir_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    const BoneContractTable *contracts,
    BoneIr *ir,
    BoneDiagnostics *diagnostics
) {
    return bone_ir_lower_scoped(source, syntax, hir, types, effects, contracts,
        NULL, 0, ir, diagnostics);
}
