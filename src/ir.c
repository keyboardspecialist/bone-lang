#include "sol/ir.h"
#include "sol/lexer.h"
#include "sol/ownership.h"
#include "validated_ir_internal.h"


#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>


typedef struct {
    const SolSource *source;
    const SolSyntaxTree *syntax;
    const SolHirModule *hir;
    const SolTypeTable *types;
    const SolEffectTable *effects;
    const SolContractTable *contracts;
    const SolPackageFile *files;
    size_t file_count;
    SolIr *ir;
    SolDiagnostics *diagnostics;
    SolIrTypeId *application_types;
    SolIrTypeId *function_types;
    unsigned char *application_states;
    unsigned char *function_states;
    SolIrGenericParameterId *generic_parameters;
    SolIrCallableId *definition_callables;
    SolIrCallableId *member_callables;
    SolIrCallableId *method_callables;
    SolIrLocalId *parameter_locals;
    SolIrLocalId *binding_locals;
    SolIrLocalId *pattern_locals;
    unsigned char *pattern_states;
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
} SolIrLowerer;

static bool sol_ir_error(SolDiagnostics *diagnostics, const char *message) {
    if (diagnostics != NULL) {
        sol_diagnostics_add(diagnostics, "SOL-INTERNAL-006", SOL_SEVERITY_ERROR,
            (SolSpan){0}, "%s", message);
    }
    return false;
}

void sol_ir_init(SolIr *ir) {
    if (ir != NULL) memset(ir, 0, sizeof(*ir));
}

void sol_ir_free(SolIr *ir) {
    if (ir == NULL) return;
    free(ir->source_path);
    free(ir->source_bytes);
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
        SolIrExpression *expression = &ir->expressions[index];
        if (expression->kind == SOL_IR_EXPR_STRING) free(expression->as.string);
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
        free(ir->patterns[index].text);
    }
    free(ir->patterns);
    free(ir->pattern_children);
    free(ir->operands);
    free(ir->roots);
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

static bool sol_ir_empty(const SolIr *ir) {
    if (ir == NULL) return false;
    const unsigned char *bytes = (const unsigned char *)ir;
    for (size_t index = 0; index < sizeof(*ir); ++index) {
        if (bytes[index] != 0) return false;
    }
    return true;
}

static bool sol_ir_span_valid(const SolSource *source, SolSpan span) {
    return source != NULL && source->text != NULL
        && span.start <= span.end && span.end <= source->length;
}

static char *sol_ir_copy_text(const char *text, size_t length) {
    if (length == SIZE_MAX) return NULL;
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static void *sol_ir_allocate(size_t count, size_t size, bool zeroed) {
    if (count == 0) return NULL;
    if (size == 0 || count > SIZE_MAX / size) return NULL;
    if (!sol_resource_charge_arena(count)) return NULL;
    return zeroed ? calloc(count, size) : malloc(count * size);
}

static char *sol_ir_copy_span(const SolSource *source, SolSpan span) {
    if (!sol_ir_span_valid(source, span)) return NULL;
    return sol_ir_copy_text(source->text + span.start, span.end - span.start);
}

static bool sol_ir_grow(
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
        if (!sol_resource_charge_arena(grown_capacity - *capacity)) return false;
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

static bool sol_ir_append_place(SolIrLowerer *lowerer, SolIrPlace place,
    SolIrPlaceId *id) {
    SolIrPlace *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->places, &lowerer->ir->place_count,
        &lowerer->place_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = place;
    *id = lowerer->ir->place_count - 1;
    return true;
}

static bool sol_ir_append_projection(
    SolIrLowerer *lowerer, SolIrProjection projection
) {
    SolIrProjection *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->projections,
        &lowerer->ir->projection_count, &lowerer->projection_capacity, 1,
        sizeof(*entry), (void **)&entry)) return false;
    *entry = projection;
    return true;
}

static bool sol_ir_append_type_id(SolIrLowerer *lowerer, SolIrTypeId type) {
    SolIrTypeId *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->type_ids, &lowerer->ir->type_id_count,
        &lowerer->type_id_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = type;
    SolAccessMode *access = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->accesses, &lowerer->ir->access_count,
        &lowerer->access_capacity, 1, sizeof(*access), (void **)&access)) return false;
    *access = SOL_ACCESS_OWNED;
    return true;
}

static bool sol_ir_append_root(SolIrLowerer *lowerer, SolIrLocalId root) {
    SolIrLocalId *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->roots, &lowerer->ir->root_count,
        &lowerer->root_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = root;
    return true;
}

static bool sol_ir_append_cleanup_local(
    SolIrLowerer *lowerer, SolIrLocalId local
) {
    SolIrLocalId *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->cleanup_locals,
        &lowerer->ir->cleanup_local_count, &lowerer->cleanup_local_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = local;
    return true;
}

static bool sol_ir_append_member(SolIrLowerer *lowerer, SolIrCallableId callable) {
    SolIrMember *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->members, &lowerer->ir->member_count,
        &lowerer->member_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    entry->callable = callable;
    return true;
}

static bool sol_ir_append_statement_id(
    SolIrLowerer *lowerer, SolIrStatementId statement
) {
    SolIrStatementId *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->statement_ids,
        &lowerer->ir->statement_id_count, &lowerer->statement_id_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = statement;
    return true;
}

static bool sol_ir_append_arm_id(SolIrLowerer *lowerer, SolIrArmId arm) {
    SolIrArmId *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->arm_ids,
        &lowerer->ir->arm_id_count, &lowerer->arm_id_capacity,
        1, sizeof(*entry), (void **)&entry)) return false;
    *entry = arm;
    return true;
}

static SolIrSlice sol_ir_provenance(SolIrLowerer *lowerer, SolProvenanceId id) {
    SolIrSlice slice = {.offset = lowerer->ir->root_count};
    if (id == SOL_PROVENANCE_NONE) return slice;
    SolProvenance provenance;
    if (!sol_type_provenance(lowerer->types, id, &provenance)) {
        lowerer->failed = true;
        return slice;
    }
    for (size_t index = 0; index < provenance.count; ++index) {
        SolParameterId parameter = provenance.roots[index];
        if (parameter >= lowerer->syntax->parameter_count
            || lowerer->parameter_locals[parameter] == SOL_IR_NONE
            || !sol_ir_append_root(lowerer, lowerer->parameter_locals[parameter])) {
            lowerer->failed = true;
            return slice;
        }
        ++slice.count;
    }
    return slice;
}

static SolIrDefinitionKind sol_ir_definition_kind(const SolSyntaxItem *item) {
    switch (item->kind) {
        case SOL_ITEM_RECORD: return SOL_IR_DEFINITION_RECORD;
        case SOL_ITEM_ENUM: return SOL_IR_DEFINITION_ENUM;
        case SOL_ITEM_CAPABILITY: return SOL_IR_DEFINITION_CAPABILITY;
        case SOL_ITEM_FUNCTION: return SOL_IR_DEFINITION_FUNCTION;
        case SOL_ITEM_TRAIT: return SOL_IR_DEFINITION_TRAIT;
        case SOL_ITEM_IMPLEMENTATION: return SOL_IR_DEFINITION_IMPLEMENTATION;
        case SOL_ITEM_TEST: return SOL_IR_DEFINITION_TEST;
        case SOL_ITEM_TYPE:
            return item->flavor == SOL_TYPE_DECLARATION_REFINED
                ? SOL_IR_DEFINITION_REFINED : SOL_IR_DEFINITION_DISTINCT;
    }
    return SOL_IR_DEFINITION_FUNCTION;
}

static SolIrTypeId sol_ir_type(SolIrLowerer *lowerer, SolType type);
static bool sol_ir_decode_string(
    SolIrLowerer *lowerer, SolSpan span, char **output
);
static SolIrSlice sol_ir_effect_row(
    SolIrLowerer *lowerer, const SolEffectAtom *atoms, size_t count
);
static int sol_ir_effect_compare(const void *left_pointer, const void *right_pointer);

static SolIrTypeId sol_ir_add_type(SolIrLowerer *lowerer, SolIrType candidate) {
    for (size_t index = 0; index < lowerer->ir->type_count; ++index) {
        const SolIrType *existing = &lowerer->ir->types[index];
        if (existing->kind != candidate.kind || existing->definition != candidate.definition
            || existing->argument_count != candidate.argument_count
            || existing->parameter_count != candidate.parameter_count
            || existing->result != candidate.result
            || existing->effects.count != candidate.effects.count
            || existing->effect_parameter != candidate.effect_parameter) continue;
        bool equal = true;
        for (size_t argument = 0; equal && argument < candidate.argument_count; ++argument) {
            equal = lowerer->ir->type_ids[existing->argument_offset + argument]
                == lowerer->ir->type_ids[candidate.argument_offset + argument];
        }
        for (size_t parameter = 0; equal && parameter < candidate.parameter_count; ++parameter) {
            equal = lowerer->ir->type_ids[existing->parameter_offset + parameter]
                    == lowerer->ir->type_ids[candidate.parameter_offset + parameter]
                && lowerer->ir->accesses[existing->parameter_access_offset + parameter]
                    == lowerer->ir->accesses[
                        candidate.parameter_access_offset + parameter];
        }
        for (size_t effect = 0; equal && effect < candidate.effects.count; ++effect) {
            equal = sol_ir_effect_compare(
                &lowerer->ir->effects[existing->effects.offset + effect],
                &lowerer->ir->effects[candidate.effects.offset + effect]
            ) == 0;
        }
        if (equal) return index;
    }
    SolIrType *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->types, &lowerer->ir->type_count,
        &lowerer->type_capacity, 1, sizeof(*entry), (void **)&entry)) {
        lowerer->failed = true;
        return SOL_IR_NONE;
    }
    *entry = candidate;
    return lowerer->ir->type_count - 1;
}

static SolIrTypeId sol_ir_type(SolIrLowerer *lowerer, SolType type) {
    SolIrType candidate = {
        .definition = SOL_IR_NONE,
        .result = SOL_IR_NONE,
        .effect_parameter = SOL_IR_NONE,
        .argument_offset = lowerer->ir->type_id_count,
        .parameter_offset = lowerer->ir->type_id_count,
    };
    switch (type.kind) {
        case SOL_TYPE_INT64: candidate.kind = SOL_IR_TYPE_INT64; break;
        case SOL_TYPE_BOOL: candidate.kind = SOL_IR_TYPE_BOOL; break;
        case SOL_TYPE_TEXT: candidate.kind = SOL_IR_TYPE_TEXT; break;
        case SOL_TYPE_UNIT: candidate.kind = SOL_IR_TYPE_UNIT; break;
        case SOL_TYPE_NEVER: candidate.kind = SOL_IR_TYPE_NEVER; break;
        case SOL_TYPE_NOMINAL:
        case SOL_TYPE_FUNCTION:
            if (type.definition >= lowerer->hir->definition_count) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            candidate.kind = type.kind == SOL_TYPE_FUNCTION
                ? SOL_IR_TYPE_FUNCTION : SOL_IR_TYPE_NOMINAL;
            candidate.definition = type.definition;
            break;
        case SOL_TYPE_PARAMETER:
            if (type.definition >= lowerer->syntax->type_parameter_count
                || lowerer->generic_parameters == NULL
                || lowerer->generic_parameters[type.definition] == SOL_IR_NONE) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            candidate.kind = SOL_IR_TYPE_PARAMETER;
            candidate.definition = lowerer->generic_parameters[type.definition];
            break;
        case SOL_TYPE_SELF:
            candidate.kind = SOL_IR_TYPE_SELF;
            candidate.definition = type.definition;
            break;
        case SOL_TYPE_APPLICATION: {
            if (type.definition >= lowerer->types->type_application_count
                || lowerer->application_types == NULL) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            if (lowerer->application_types[type.definition] != SOL_IR_NONE) {
                return lowerer->application_types[type.definition];
            }
            if (lowerer->application_states[type.definition] == 1) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            lowerer->application_states[type.definition] = 1;
            const SolTypeApplication *application
                = &lowerer->types->type_applications[type.definition];
            const SolType *arguments = NULL;
            size_t count = 0;
            if (!sol_type_application_arguments(
                lowerer->types, type, &arguments, &count
            )) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            candidate.kind = application->constructor == SOL_TYPE_CONSTRUCTOR_TUPLE
                ? SOL_IR_TYPE_TUPLE : SOL_IR_TYPE_NOMINAL;
            candidate.definition = application->constructor == SOL_TYPE_CONSTRUCTOR_USER
                ? application->definition : SOL_IR_NONE;
            candidate.argument_count = count;
            SolIrTypeId *lowered_arguments = count == 0
                ? NULL : sol_ir_allocate(count, sizeof(*lowered_arguments), false);
            if (count != 0 && lowered_arguments == NULL) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            for (size_t index = 0; index < count; ++index) {
                lowered_arguments[index] = sol_ir_type(lowerer, arguments[index]);
                if (lowered_arguments[index] == SOL_IR_NONE) {
                    free(lowered_arguments);
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
            }
            candidate.argument_offset = lowerer->ir->type_id_count;
            for (size_t index = 0; index < count; ++index) {
                if (!sol_ir_append_type_id(lowerer, lowered_arguments[index])) {
                    free(lowered_arguments);
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
            }
            free(lowered_arguments);
            SolIrTypeId result = sol_ir_add_type(lowerer, candidate);
            lowerer->application_types[type.definition] = result;
            lowerer->application_states[type.definition] = 2;
            return result;
        }
        case SOL_TYPE_FUNCTION_SIGNATURE: {
            if (type.definition >= lowerer->types->function_type_count
                || lowerer->function_types == NULL) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            if (lowerer->function_types[type.definition] != SOL_IR_NONE) {
                return lowerer->function_types[type.definition];
            }
            if (lowerer->function_states[type.definition] == 1) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            lowerer->function_states[type.definition] = 1;
            const SolFunctionType *function = &lowerer->types->function_types[type.definition];
            candidate.kind = SOL_IR_TYPE_FUNCTION;
            candidate.parameter_count = function->parameter_count;
            SolIrTypeId *lowered_parameters = function->parameter_count == 0
                ? NULL : sol_ir_allocate(function->parameter_count,
                    sizeof(*lowered_parameters), false);
            if (function->parameter_count != 0 && lowered_parameters == NULL) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            for (size_t index = 0; index < function->parameter_count; ++index) {
                lowered_parameters[index] = sol_ir_type(lowerer, function->parameters[index]);
                if (lowered_parameters[index] == SOL_IR_NONE) {
                    free(lowered_parameters);
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
            }
            candidate.result = sol_ir_type(lowerer, function->result);
            candidate.effects = sol_ir_effect_row(
                lowerer, function->effects.atoms, function->effects.count
            );
            candidate.effect_parameter = function->effect_parameter;
            candidate.parameter_offset = lowerer->ir->type_id_count;
            candidate.parameter_access_offset = lowerer->ir->access_count;
            for (size_t index = 0; index < function->parameter_count; ++index) {
                if (!sol_ir_append_type_id(lowerer, lowered_parameters[index])) {
                    free(lowered_parameters);
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
                lowerer->ir->accesses[lowerer->ir->access_count - 1]
                    = function->accesses[index];
            }
            free(lowered_parameters);
            SolIrTypeId result = sol_ir_add_type(lowerer, candidate);
            lowerer->function_types[type.definition] = result;
            lowerer->function_states[type.definition] = 2;
            return result;
        }
        case SOL_TYPE_CAPABILITY_OPERATION: {
            if (type.definition >= lowerer->syntax->capability_member_count) {
                lowerer->failed = true;
                return SOL_IR_NONE;
            }
            const SolCapabilityMember *member
                = &lowerer->syntax->capability_members[type.definition];
            candidate.kind = SOL_IR_TYPE_FUNCTION;
            candidate.parameter_offset = lowerer->ir->type_id_count;
            candidate.parameter_access_offset = lowerer->ir->access_count;
            SolParameterId parameter = member->first_parameter;
            size_t traversed = 0;
            while (parameter != SOL_AST_NONE) {
                if (parameter >= lowerer->syntax->parameter_count
                    || traversed++ >= lowerer->syntax->parameter_count) {
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
                const SolParameter *entry = &lowerer->syntax->parameters[parameter];
                SolIrTypeId parameter_type = sol_ir_type(
                    lowerer, lowerer->types->declared_types[entry->type_id]);
                if (parameter_type == SOL_IR_NONE
                    || !sol_ir_append_type_id(lowerer, parameter_type)) {
                    lowerer->failed = true;
                    return SOL_IR_NONE;
                }
                lowerer->ir->accesses[lowerer->ir->access_count - 1] = entry->access;
                ++candidate.parameter_count;
                parameter = entry->next;
            }
            candidate.result = sol_ir_type(lowerer,
                lowerer->types->declared_types[member->return_type_id]);
            candidate.effects = sol_ir_effect_row(lowerer,
                lowerer->effects->capability_members[type.definition].atoms,
                lowerer->effects->capability_members[type.definition].count);
            if (candidate.result == SOL_IR_NONE || lowerer->failed) return SOL_IR_NONE;
            return sol_ir_add_type(lowerer, candidate);
        }
        default:
            lowerer->failed = true;
            return SOL_IR_NONE;
    }
    return sol_ir_add_type(lowerer, candidate);
}

static SolIrLocalId sol_ir_local_for_parameter(
    const SolIrLowerer *lowerer, SolParameterId parameter
) {
    return parameter < lowerer->syntax->parameter_count
        ? lowerer->parameter_locals[parameter] : SOL_IR_NONE;
}

static int sol_ir_effect_compare(const void *left_pointer, const void *right_pointer) {
    const SolIrEffect *left = left_pointer;
    const SolIrEffect *right = right_pointer;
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

static SolIrSlice sol_ir_effect_row(
    SolIrLowerer *lowerer, const SolEffectAtom *atoms, size_t count
) {
    /* Error types are interned first, so that no type is added while the
       row's entries are being filled in. */
    for (size_t index = 0; index < count; ++index) {
        if (atoms[index].argument_kind == SOL_EFFECT_ATOM_ERROR
            && sol_ir_type(lowerer, atoms[index].error) == SOL_IR_NONE) {
            lowerer->failed = true;
        }
    }
    SolIrSlice slice = {.offset = lowerer->ir->effect_count, .count = count};
    if (count == 0 || lowerer->failed) return slice;
    SolIrEffect *entries = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->effects, &lowerer->ir->effect_count,
        &lowerer->effect_capacity, count, sizeof(*entries), (void **)&entries)) {
        lowerer->failed = true;
        return slice;
    }
    for (size_t index = 0; index < count; ++index) {
        const SolEffectAtom *atom = &atoms[index];
        if (!sol_ir_span_valid(lowerer->source, atom->name)
            || !sol_ir_span_valid(lowerer->source, atom->argument)) {
            lowerer->failed = true;
            return slice;
        }
        entries[index].name = atom->argument_kind == SOL_EFFECT_ATOM_ERROR
            ? sol_ir_copy_text("fails", 5)
            : sol_ir_copy_span(lowerer->source, atom->name);
        entries[index].authority = SOL_IR_NONE;
        entries[index].error_type = SOL_IR_NONE;
        if (entries[index].name == NULL) {
            lowerer->failed = true;
            return slice;
        }
        if (atom->argument_kind == SOL_EFFECT_ATOM_ERROR) {
            entries[index].error_type = sol_ir_type(lowerer, atom->error);
        } else if (atom->argument_kind == SOL_EFFECT_ATOM_PARAMETER) {
            entries[index].authority_kind = SOL_IR_AUTHORITY_LOCAL;
            entries[index].authority = sol_ir_local_for_parameter(lowerer, atom->parameter);
            if (entries[index].authority == SOL_IR_NONE) lowerer->failed = true;
        } else if (atom->argument_kind == SOL_EFFECT_ATOM_SELF) {
            entries[index].authority_kind = SOL_IR_AUTHORITY_SELF;
        } else if (atom->argument_kind != SOL_EFFECT_ATOM_NO_ARGUMENT) {
            lowerer->failed = true;
        }
    }
    qsort(entries, count, sizeof(*entries), sol_ir_effect_compare);
    for (size_t index = 1; index < count; ++index) {
        if (sol_ir_effect_compare(&entries[index - 1], &entries[index]) >= 0) {
            lowerer->failed = true;
        }
    }
    return slice;
}

static SolIrSlice sol_ir_parameter_slice(
    SolIrLowerer *lowerer, SolParameterId parameter, bool skip_first
) {
    SolIrSlice slice = {.offset = lowerer->ir->root_count};
    if (skip_first && parameter != SOL_AST_NONE) {
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    size_t traversed = 0;
    while (parameter != SOL_AST_NONE) {
        if (parameter >= lowerer->syntax->parameter_count
            || traversed++ >= lowerer->syntax->parameter_count
            || lowerer->parameter_locals[parameter] == SOL_IR_NONE
            || !sol_ir_append_root(lowerer, lowerer->parameter_locals[parameter])) {
            lowerer->failed = true;
            break;
        }
        ++slice.count;
        parameter = lowerer->syntax->parameters[parameter].next;
    }
    return slice;
}

static bool sol_ir_allocate_maps(SolIrLowerer *lowerer) {
#define SOL_IR_MAP(field, count) \
    do { \
        if ((count) != 0) { \
            lowerer->field = sol_ir_allocate((count), sizeof(*lowerer->field), false); \
            if (lowerer->field == NULL) return false; \
            for (size_t index = 0; index < (count); ++index) lowerer->field[index] = SOL_IR_NONE; \
        } \
    } while (0)
    SOL_IR_MAP(application_types, lowerer->types->type_application_count);
    SOL_IR_MAP(function_types, lowerer->types->function_type_count);
    SOL_IR_MAP(generic_parameters, lowerer->syntax->type_parameter_count);
    SOL_IR_MAP(definition_callables, lowerer->syntax->item_count);
    SOL_IR_MAP(member_callables, lowerer->syntax->capability_member_count);
    SOL_IR_MAP(method_callables, lowerer->syntax->trait_method_count);
    SOL_IR_MAP(parameter_locals, lowerer->syntax->parameter_count);
    SOL_IR_MAP(binding_locals, lowerer->syntax->statement_count);
    SOL_IR_MAP(pattern_locals, lowerer->syntax->pattern_count);
#undef SOL_IR_MAP
    if (lowerer->types->type_application_count != 0) {
        lowerer->application_states = sol_ir_allocate(
            lowerer->types->type_application_count, 1, true);
        if (lowerer->application_states == NULL) return false;
    }
    if (lowerer->types->function_type_count != 0) {
        lowerer->function_states = sol_ir_allocate(
            lowerer->types->function_type_count, 1, true);
        if (lowerer->function_states == NULL) return false;
    }
    if (lowerer->syntax->pattern_count != 0) {
        lowerer->pattern_states = sol_ir_allocate(
            lowerer->syntax->pattern_count, 1, true);
        if (lowerer->pattern_states == NULL) return false;
    }
    return true;
}

static void sol_ir_free_maps(SolIrLowerer *lowerer) {
    free(lowerer->application_types);
    free(lowerer->function_types);
    free(lowerer->application_states);
    free(lowerer->function_states);
    free(lowerer->generic_parameters);
    free(lowerer->definition_callables);
    free(lowerer->member_callables);
    free(lowerer->method_callables);
    free(lowerer->parameter_locals);
    free(lowerer->binding_locals);
    free(lowerer->pattern_locals);
    free(lowerer->pattern_states);
}

static bool sol_ir_frontend_shape_valid(SolIrLowerer *lowerer) {
    const SolSyntaxTree *syntax = lowerer->syntax;
    const SolHirModule *hir = lowerer->hir;
    const SolTypeTable *types = lowerer->types;
    const SolEffectTable *effects = lowerer->effects;
    const SolContractTable *contracts = lowerer->contracts;
    if (!sol_syntax_contracts_validate(lowerer->source, syntax)
        || !sol_type_resolution_metadata_valid(lowerer->source, syntax, types)
        || hir->definition_count != syntax->item_count
        || hir->resolution_count != syntax->expression_count
        || hir->trait_resolution_count != syntax->item_count
        || hir->bound_resolution_count != syntax->type_parameter_count
        || hir->local_count > hir->local_capacity
        || (hir->definition_count != 0 && hir->definitions == NULL)
        || (hir->resolution_count != 0
            && (hir->resolutions == NULL || hir->expression_owners == NULL))
        || (hir->trait_resolution_count != 0 && hir->trait_resolutions == NULL)
        || (hir->bound_resolution_count != 0 && hir->bound_resolutions == NULL)
        || (hir->local_count != 0 && hir->locals == NULL)
        || types->expression_count != syntax->expression_count
        || types->local_count != hir->local_count
        || types->definition_count != syntax->item_count
        || types->declared_type_count != syntax->type_count
        || types->representation_count != syntax->item_count
        || types->implementation_target_count != syntax->item_count
        || types->call_instantiation_count != syntax->expression_count
        || types->method_resolution_count != syntax->expression_count
        || types->member_resolution_count != syntax->expression_count
        || types->pattern_resolution_count != syntax->pattern_count
        || types->pattern_child_resolution_count != syntax->pattern_binding_count
        || types->argument_resolution_count != syntax->argument_count
        || types->construction_count != syntax->expression_count
        || types->type_application_count > types->type_application_capacity
        || types->type_application_argument_count > types->type_application_argument_capacity
        || types->function_type_count > types->function_type_capacity
        || types->provenance_count > types->provenance_capacity
        || types->provenance_root_count > types->provenance_root_capacity
        || types->call_instantiation_argument_count
            > types->call_instantiation_argument_capacity
        || (types->expression_count != 0
            && (types->expressions == NULL
                || types->expression_capability_origins == NULL
                || types->expression_operation_origins == NULL
                || types->call_instantiations == NULL
                || types->method_resolutions == NULL || types->field_resolutions == NULL
                || types->variant_resolutions == NULL || types->constructions == NULL))
        || (types->local_count != 0 && (types->locals == NULL
                || types->local_capability_origins == NULL
                || types->local_operation_origins == NULL))
        || (types->definition_count != 0 && types->definitions == NULL)
        || (types->declared_type_count != 0 && types->declared_types == NULL)
        || (types->representation_count != 0 && types->representations == NULL)
        || (types->implementation_target_count != 0
            && types->implementation_targets == NULL)
        || (types->pattern_resolution_count != 0
            && (types->pattern_variant_resolutions == NULL
                || types->pattern_types == NULL))
        || (types->pattern_child_resolution_count != 0
            && (types->pattern_field_resolutions == NULL
                || types->pattern_tuple_ordinals == NULL))
        || (types->argument_resolution_count != 0
            && types->argument_field_resolutions == NULL)
        || (types->type_application_count != 0 && types->type_applications == NULL)
        || (types->type_application_argument_count != 0
            && types->type_application_arguments == NULL)
        || (types->function_type_count != 0 && types->function_types == NULL)
        || (types->provenance_count != 0 && types->provenances == NULL)
        || (types->provenance_root_count != 0 && types->provenance_roots == NULL)
        || effects->function_count != syntax->item_count
        || effects->capability_member_count != syntax->capability_member_count
        || effects->trait_method_count != syntax->trait_method_count
        || effects->call_instantiation_count != syntax->expression_count
        || effects->call_instantiation_count > effects->call_instantiation_capacity
        || effects->call_argument_count > effects->call_argument_capacity
        || effects->call_row_count > effects->call_row_capacity
        || (effects->function_count != 0 && effects->functions == NULL)
        || (effects->capability_member_count != 0 && effects->capability_members == NULL)
        || (effects->trait_method_count != 0 && effects->trait_methods == NULL)
        || (effects->call_instantiation_count != 0
            && effects->call_instantiations == NULL)
        || (effects->call_argument_count != 0 && effects->call_arguments == NULL)
        || (effects->call_row_count != 0 && effects->call_rows == NULL)
        || contracts->expression_count != syntax->expression_count
        || contracts->snapshot_count > contracts->snapshot_capacity
        || contracts->loop_obligation_count > contracts->loop_obligation_capacity
        || (contracts->obligation_count != 0 && contracts->obligations == NULL)
        || (contracts->snapshot_count != 0 && contracts->snapshots == NULL)
        || (contracts->loop_obligation_count != 0
            && contracts->loop_obligations == NULL)
        || (contracts->expression_count != 0 && contracts->expression_snapshots == NULL)) {
        return false;
    }
    for (size_t index = 0; index < types->type_application_count; ++index) {
        const SolTypeApplication *application = &types->type_applications[index];
        if (application->argument_offset > types->type_application_argument_count
            || application->argument_count > types->type_application_argument_count
                - application->argument_offset) return false;
    }
    for (size_t index = 0; index < types->function_type_count; ++index) {
        const SolFunctionType *function = &types->function_types[index];
        if ((function->parameter_count != 0
                && (function->parameters == NULL || function->accesses == NULL))
            || (function->effects.count != 0 && function->effects.atoms == NULL)) return false;
        for (size_t atom = 0; atom < function->effects.count; ++atom) {
            if (!sol_ir_span_valid(lowerer->source, function->effects.atoms[atom].name)
                || !sol_ir_span_valid(
                    lowerer->source, function->effects.atoms[atom].argument
                )) return false;
        }
    }
    for (size_t index = 0; index < types->provenance_count; ++index) {
        const SolProvenanceSet *set = &types->provenances[index];
        if (set->root_offset > types->provenance_root_count
            || set->root_count > types->provenance_root_count - set->root_offset) return false;
    }
    for (size_t index = 0; index < types->call_instantiation_count; ++index) {
        const SolCallInstantiation *call = &types->call_instantiations[index];
        if (call->function != SOL_AST_NONE
            && (call->function >= syntax->item_count
                || call->argument_offset > types->call_instantiation_argument_count
                || call->argument_count > types->call_instantiation_argument_count
                    - call->argument_offset)) return false;
    }
    for (size_t index = 0; index < types->method_resolution_count; ++index) {
        const SolMethodResolution *method = &types->method_resolutions[index];
        if ((int)method->kind < 0 || method->kind > SOL_METHOD_RESOLUTION_IMPLEMENTATION
            || (method->kind != SOL_METHOD_RESOLUTION_NONE
                && (method->call != index || method->trait >= syntax->item_count
                    || method->requirement >= syntax->trait_method_count
                    || method->method >= syntax->trait_method_count
                    || (method->kind == SOL_METHOD_RESOLUTION_IMPLEMENTATION
                        && method->implementation >= syntax->item_count)))) return false;
    }
    for (size_t index = 0; index < types->representation_count; ++index) {
        if (syntax->items[index].kind == SOL_ITEM_TYPE
            && types->representations[index].flavor == SOL_TYPE_DECLARATION_NONE) return false;
    }
    const SolEffectRow *rows[] = {
        effects->functions, effects->capability_members, effects->trait_methods,
    };
    const size_t counts[] = {
        effects->function_count, effects->capability_member_count,
        effects->trait_method_count,
    };
    for (size_t table = 0; table < 3; ++table) {
        for (size_t row = 0; row < counts[table]; ++row) {
            if (rows[table][row].count != 0 && rows[table][row].atoms == NULL) return false;
            for (size_t atom = 0; atom < rows[table][row].count; ++atom) {
                if (!sol_ir_span_valid(lowerer->source, rows[table][row].atoms[atom].name)
                    || !sol_ir_span_valid(
                        lowerer->source, rows[table][row].atoms[atom].argument
                    )) return false;
            }
        }
    }
    for (size_t index = 0; index < effects->call_instantiation_count; ++index) {
        const SolEffectCallInstantiation *call = &effects->call_instantiations[index];
        if (call->call != SOL_AST_NONE
            && (call->call != index || call->function >= syntax->item_count
                || call->argument_offset > effects->call_argument_count
                || call->argument_count > effects->call_argument_count - call->argument_offset
                || call->row_offset > effects->call_row_count
                || call->row_count > effects->call_row_count - call->row_offset)) return false;
    }
    for (size_t index = 0; index < contracts->obligation_count; ++index) {
        const SolObligation *obligation = &contracts->obligations[index];
        if (obligation->id != index
            || (obligation->predicate >= syntax->expression_count
                && !(obligation->kind == SOL_CONTRACT_FAILS
                    && obligation->predicate == SOL_AST_NONE))
            || (obligation->error != SOL_AST_NONE
                && obligation->error >= syntax->expression_count)
            || !sol_ir_span_valid(lowerer->source, obligation->span)
            || obligation->first_snapshot > contracts->snapshot_count
            || obligation->snapshot_count > contracts->snapshot_count
                - obligation->first_snapshot) return false;
    }
    for (size_t index = 0; index < contracts->snapshot_count; ++index) {
        const SolSnapshot *snapshot = &contracts->snapshots[index];
        if (snapshot->id != index || snapshot->obligation >= contracts->obligation_count
            || snapshot->old_expression >= syntax->expression_count
            || snapshot->operand >= syntax->expression_count) return false;
    }
    for (size_t index = 0; index < contracts->loop_obligation_count; ++index) {
        const SolLoopObligation *obligation = &contracts->loop_obligations[index];
        const SolLoopFact *fact = obligation->loop_statement < types->loop_fact_count
            ? &types->loop_facts[obligation->loop_statement] : NULL;
        if (obligation->id != index
            || (int)obligation->kind < 0
            || obligation->kind > SOL_LOOP_OBLIGATION_DECREASES_STRICT
            || obligation->loop_statement >= syntax->statement_count
            || (syntax->statements[obligation->loop_statement].kind
                    != SOL_STATEMENT_LOOP
                && syntax->statements[obligation->loop_statement].kind
                    != SOL_STATEMENT_WHILE)
            || obligation->expression >= syntax->expression_count
            || fact == NULL || !fact->is_loop
            || obligation->owner != fact->owner
            || obligation->owner_member != fact->owner_member
            || obligation->owner_trait_method != fact->owner_trait_method
            || !sol_ir_span_valid(lowerer->source, obligation->span)) return false;
    }
    return true;
}

static bool sol_ir_lower_locals(SolIrLowerer *lowerer) {
    size_t count = lowerer->hir->local_count;
    size_t bodyful_capabilities = 0;
    for (size_t index = 0; index < lowerer->syntax->capability_member_count;
        ++index) {
        bodyful_capabilities += lowerer->syntax->capability_members[index].body
            != SOL_AST_NONE;
    }
    if (bodyful_capabilities > SIZE_MAX - count) return false;
    size_t capacity = count + bodyful_capabilities;
    if (capacity != 0) {
        lowerer->ir->locals = sol_ir_allocate(capacity,
            sizeof(*lowerer->ir->locals), true);
        if (lowerer->ir->locals == NULL) return false;
    }
    lowerer->ir->local_count = count;
    for (size_t index = 0; index < count; ++index) {
        const SolHirLocal *source = &lowerer->hir->locals[index];
        SolIrLocal *local = &lowerer->ir->locals[index];
        local->owner = source->owner;
        local->access = source->access;
        local->mutable = source->mutable;
        SolSpan name = {0};
        if (source->kind == SOL_LOCAL_PARAMETER
            && source->syntax_id < lowerer->syntax->parameter_count) {
            local->kind = SOL_IR_LOCAL_PARAMETER;
            name = lowerer->syntax->parameters[source->syntax_id].name;
            lowerer->parameter_locals[source->syntax_id] = index;
        } else if (source->kind == SOL_LOCAL_BINDING
            && source->syntax_id < lowerer->syntax->statement_count) {
            local->kind = SOL_IR_LOCAL_BINDING;
            name = lowerer->syntax->statements[source->syntax_id].as.let_statement.name;
            lowerer->binding_locals[source->syntax_id] = index;
        } else if (source->kind == SOL_LOCAL_PATTERN
            && source->syntax_id < lowerer->syntax->pattern_count
            && lowerer->syntax->patterns[source->syntax_id].kind
                == SOL_PATTERN_BINDING) {
            local->kind = SOL_IR_LOCAL_PATTERN;
            name = lowerer->syntax->patterns[source->syntax_id].name;
            lowerer->pattern_locals[source->syntax_id] = index;
        } else {
            return false;
        }
        local->name = sol_ir_copy_span(lowerer->source, name);
        if (local->name == NULL) return false;
    }
    for (size_t index = 0; index < count; ++index) {
        SolIrLocal *local = &lowerer->ir->locals[index];
        local->type = sol_ir_type(lowerer, lowerer->types->locals[index]);
        local->capability_roots = sol_ir_provenance(
            lowerer, lowerer->types->local_capability_origins[index]
        );
        local->operation_roots = sol_ir_provenance(
            lowerer, lowerer->types->local_operation_origins[index]
        );
        if (local->name == NULL || local->type == SOL_IR_NONE) return false;
    }
    return !lowerer->failed;
}

/* Capability Self is an implicit receiver rather than a source parameter.
   Reserve one canonical parameter local per member so its signature can carry
   the exact receiver before the declared private source and parameters. */
static SolIrLocalId sol_ir_add_capability_receiver(SolIrLowerer *lowerer,
    SolIrDefinitionId owner) {
    if (owner >= lowerer->ir->definition_count
        || lowerer->ir->local_count >= lowerer->hir->local_count
            + lowerer->syntax->capability_member_count) {
        sol_ir_error(lowerer->diagnostics, "capability receiver local capacity is invalid");
        return SOL_IR_NONE;
    }
    SolIrLocal *local = &lowerer->ir->locals[lowerer->ir->local_count];
    local->owner = owner;
    local->kind = SOL_IR_LOCAL_PARAMETER;
    local->access = SOL_ACCESS_SHARED;
    local->mutable = false;
    local->name = sol_ir_copy_text("$self", 5);
    local->type = sol_ir_add_type(lowerer, (SolIrType){
        .kind = SOL_IR_TYPE_NOMINAL,
        .definition = owner,
        .result = SOL_IR_NONE,
        .effect_parameter = SOL_IR_NONE,
    });
    local->capability_roots = (SolIrSlice){0};
    local->operation_roots = (SolIrSlice){0};
    if (local->name == NULL || local->type == SOL_IR_NONE) {
        sol_ir_error(lowerer->diagnostics, "capability receiver local type is invalid");
        return SOL_IR_NONE;
    }
    return lowerer->ir->local_count++;
}

static bool sol_ir_lower_fields_variants(SolIrLowerer *lowerer) {
    size_t field_count = lowerer->syntax->field_count;
    size_t variant_count = lowerer->syntax->variant_count;
    if (field_count != 0) {
        lowerer->ir->fields = sol_ir_allocate(field_count, sizeof(*lowerer->ir->fields), true);
        if (lowerer->ir->fields == NULL) return false;
    }
    if (variant_count != 0) {
        lowerer->ir->variants = sol_ir_allocate(variant_count, sizeof(*lowerer->ir->variants), true);
        if (lowerer->ir->variants == NULL) return false;
    }
    lowerer->ir->field_count = field_count;
    lowerer->ir->variant_count = variant_count;
    for (size_t index = 0; index < variant_count; ++index) {
        const SolVariant *source = &lowerer->syntax->variants[index];
        SolIrVariant *variant = &lowerer->ir->variants[index];
        variant->owner = source->owner_item;
        variant->name = sol_ir_copy_span(lowerer->source, source->name);
        variant->fields.offset = source->first_field == SOL_AST_NONE
            ? field_count : source->first_field;
        SolFieldId field = source->first_field;
        while (field != SOL_AST_NONE) {
            if (field >= field_count || variant->fields.count++ >= field_count) return false;
            field = lowerer->syntax->fields[field].next;
        }
        if (variant->name == NULL) return false;
    }
    for (size_t definition = 0; definition < lowerer->syntax->item_count; ++definition) {
        const SolSyntaxItem *item = &lowerer->syntax->items[definition];
        SolFieldId field = item->kind == SOL_ITEM_RECORD ? item->first_field : SOL_AST_NONE;
        size_t traversed = 0;
        while (field != SOL_AST_NONE) {
            if (field >= field_count || traversed++ >= field_count) return false;
            lowerer->ir->fields[field].owner = definition;
            field = lowerer->syntax->fields[field].next;
        }
    }
    for (size_t variant = 0; variant < variant_count; ++variant) {
        SolFieldId field = lowerer->syntax->variants[variant].first_field;
        size_t traversed = 0;
        while (field != SOL_AST_NONE) {
            if (field >= field_count || traversed++ >= field_count) return false;
            lowerer->ir->fields[field].owner = lowerer->syntax->variants[variant].owner_item;
            field = lowerer->syntax->fields[field].next;
        }
    }
    for (size_t index = 0; index < field_count; ++index) {
        lowerer->ir->fields[index].name = sol_ir_copy_span(
            lowerer->source, lowerer->syntax->fields[index].name
        );
        lowerer->ir->fields[index].type = sol_ir_type(
            lowerer, lowerer->types->declared_types[lowerer->syntax->fields[index].type]
        );
        if (lowerer->ir->fields[index].name == NULL
            || lowerer->ir->fields[index].type == SOL_IR_NONE) return false;
    }
    return !lowerer->failed;
}

/*
 * The type `type` with every `Self` replaced by `target`. An implementation
 * method's signature names the implementing type, so a `Self` written in it
 * denotes that type, as it already does for the method's parameters.
 */
static SolIrTypeId sol_ir_replace_self(
    SolIrLowerer *lowerer, SolIrTypeId type_id, SolIrTypeId target, size_t depth
) {
    if (type_id == SOL_IR_NONE) return SOL_IR_NONE;
    if (type_id >= lowerer->ir->type_count || depth > lowerer->ir->type_count) {
        lowerer->failed = true;
        return SOL_IR_NONE;
    }
    SolIrType candidate = lowerer->ir->types[type_id];
    if (candidate.kind == SOL_IR_TYPE_SELF) return target;
    size_t count = candidate.argument_count + candidate.parameter_count;
    SolIrTypeId *replaced = count == 0
        ? NULL : sol_ir_allocate(count, sizeof(*replaced), false);
    if (count != 0 && replaced == NULL) {
        lowerer->failed = true;
        return SOL_IR_NONE;
    }
    bool changed = false;
    for (size_t index = 0; index < count; ++index) {
        SolIrTypeId original = index < candidate.argument_count
            ? lowerer->ir->type_ids[candidate.argument_offset + index]
            : lowerer->ir->type_ids[candidate.parameter_offset + index
                - candidate.argument_count];
        replaced[index] = sol_ir_replace_self(lowerer, original, target, depth + 1);
        if (replaced[index] == SOL_IR_NONE) {
            free(replaced);
            return SOL_IR_NONE;
        }
        changed = changed || replaced[index] != original;
    }
    SolIrTypeId result = sol_ir_replace_self(lowerer, candidate.result, target, depth + 1);
    if (lowerer->failed) {
        free(replaced);
        return SOL_IR_NONE;
    }
    if (!changed && result == candidate.result) {
        free(replaced);
        return type_id;
    }
    candidate.result = result;
    size_t parameter_accesses = candidate.parameter_access_offset;
    candidate.argument_offset = lowerer->ir->type_id_count;
    for (size_t index = 0; index < candidate.argument_count; ++index) {
        if (!sol_ir_append_type_id(lowerer, replaced[index])) {
            free(replaced);
            lowerer->failed = true;
            return SOL_IR_NONE;
        }
    }
    candidate.parameter_offset = lowerer->ir->type_id_count;
    candidate.parameter_access_offset = lowerer->ir->access_count;
    for (size_t index = 0; index < candidate.parameter_count; ++index) {
        if (!sol_ir_append_type_id(lowerer, replaced[candidate.argument_count + index])) {
            free(replaced);
            lowerer->failed = true;
            return SOL_IR_NONE;
        }
        lowerer->ir->accesses[lowerer->ir->access_count - 1]
            = lowerer->ir->accesses[parameter_accesses + index];
    }
    free(replaced);
    return sol_ir_add_type(lowerer, candidate);
}

static SolIrCallableId sol_ir_add_callable(
    SolIrLowerer *lowerer,
    SolIrCallableKind kind,
    SolIrDefinitionId owner,
    SolSpan name,
    SolSpan span,
    SolParameterId parameters,
    bool skip_first,
    SolType result,
    SolExprId body,
    const SolEffectRow *effects
) {
    SolIrCallable *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->callables, &lowerer->ir->callable_count,
        &lowerer->callable_capacity, 1, sizeof(*entry), (void **)&entry)) return SOL_IR_NONE;
    entry->kind = kind;
    entry->owner = owner;
    entry->name = sol_ir_copy_span(lowerer->source, name);
    entry->span = span;
    entry->receiver = SOL_IR_NONE;
    /* Capability members have an implicit Self receiver.  It is carried
       receiver-first rather than duplicated in the ordinary parameter
       slice. */
    entry->receiver_access = kind == SOL_IR_CALLABLE_CAPABILITY
            && body != SOL_IR_NONE
        ? SOL_ACCESS_SHARED : SOL_ACCESS_OWNED;
    entry->capability_source = SOL_IR_NONE;
    entry->result_authority = SOL_IR_NONE;
    entry->requirement = SOL_IR_NONE;
    if (skip_first && parameters != SOL_AST_NONE) {
        entry->receiver = sol_ir_local_for_parameter(lowerer, parameters);
        entry->receiver_access = lowerer->syntax->parameters[parameters].access;
    }
    entry->parameters = sol_ir_parameter_slice(lowerer, parameters, skip_first);
    entry->result = sol_ir_type(lowerer, result);
    entry->body = body == SOL_AST_NONE ? SOL_IR_NONE : body;
    entry->effects = sol_ir_effect_row(lowerer, effects->atoms, effects->count);
    entry->effect_parameter = effects->effect_parameter;
    if (owner < lowerer->ir->definition_count) {
        entry->generic_parameters = lowerer->ir->definitions[owner].generic_parameters;
        entry->effect_parameters = lowerer->ir->definitions[owner].effect_parameters;
        entry->capability_source = lowerer->ir->definitions[owner].capability_source;
    }
    if (entry->name == NULL || entry->result == SOL_IR_NONE || lowerer->failed) {
        return SOL_IR_NONE;
    }
    return lowerer->ir->callable_count - 1;
}

static SolIrTypeId sol_ir_callable_type(
    SolIrLowerer *lowerer, SolIrCallableId callable_id
) {
    if (callable_id >= lowerer->ir->callable_count) return SOL_IR_NONE;
    const SolIrCallable *callable = &lowerer->ir->callables[callable_id];
    SolIrType candidate = {
        .kind = SOL_IR_TYPE_FUNCTION,
        .definition = SOL_IR_NONE,
        .parameter_offset = lowerer->ir->type_id_count,
        .parameter_access_offset = lowerer->ir->access_count,
        .parameter_count = callable->parameters.count,
        .result = callable->result,
        .effects = callable->effects,
        .effect_parameter = callable->effect_parameter,
    };
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        SolIrLocalId local = lowerer->ir->roots[callable->parameters.offset + index];
        if (local >= lowerer->ir->local_count
            || !sol_ir_append_type_id(lowerer, lowerer->ir->locals[local].type)) {
            lowerer->failed = true;
            return SOL_IR_NONE;
        }
        lowerer->ir->accesses[lowerer->ir->access_count - 1]
            = lowerer->ir->locals[local].access;
    }
    return sol_ir_add_type(lowerer, candidate);
}

static bool sol_ir_lower_generic_metadata(SolIrLowerer *lowerer) {
    size_t definition_count = lowerer->syntax->item_count;
    if (lowerer->syntax->type_parameter_count != 0) {
        lowerer->ir->generic_parameters = sol_ir_allocate(
            lowerer->syntax->type_parameter_count,
            sizeof(*lowerer->ir->generic_parameters), true);
        if (lowerer->ir->generic_parameters == NULL) return false;
    }
    lowerer->ir->generic_parameter_count = lowerer->syntax->type_parameter_count;
    for (size_t index = 0; index < lowerer->syntax->type_parameter_count; ++index) {
        const SolTypeParameter *source = &lowerer->syntax->type_parameters[index];
        if (source->owner_item >= definition_count) return false;
        SolIrGenericParameter *parameter = &lowerer->ir->generic_parameters[index];
        parameter->owner = source->owner_item;
        parameter->name = sol_ir_copy_span(lowerer->source, source->name);
        parameter->trait_bound = SOL_IR_NONE;
        SolResolution bound = lowerer->hir->bound_resolutions[index];
        if (bound.kind == SOL_RESOLUTION_DEFINITION) parameter->trait_bound = bound.target;
        size_t ordinal = 0;
        SolTypeParameterId current
            = lowerer->syntax->items[source->owner_item].first_type_parameter;
        while (current != index) {
            if (current == SOL_AST_NONE || current >= lowerer->syntax->type_parameter_count
                || ordinal++ >= lowerer->syntax->type_parameter_count) return false;
            current = lowerer->syntax->type_parameters[current].next;
        }
        parameter->ordinal = ordinal;
        lowerer->generic_parameters[index] = index;
        if (parameter->name == NULL) return false;
    }
    if (lowerer->syntax->effect_parameter_count != 0) {
        lowerer->ir->effect_parameters = sol_ir_allocate(
            lowerer->syntax->effect_parameter_count,
            sizeof(*lowerer->ir->effect_parameters), true);
        if (lowerer->ir->effect_parameters == NULL) return false;
    }
    lowerer->ir->effect_parameter_count = lowerer->syntax->effect_parameter_count;
    for (size_t index = 0; index < lowerer->syntax->effect_parameter_count; ++index) {
        const SolEffectParameter *source = &lowerer->syntax->effect_parameters[index];
        if (source->owner_item >= definition_count) return false;
        lowerer->ir->effect_parameters[index] = (SolIrEffectParameter){
            .owner = source->owner_item,
            .name = sol_ir_copy_span(lowerer->source, source->name),
        };
        size_t ordinal = 0;
        SolEffectParameterId current
            = lowerer->syntax->items[source->owner_item].first_effect_parameter;
        while (current != index) {
            if (current == SOL_AST_NONE || current >= lowerer->syntax->effect_parameter_count
                || ordinal++ >= lowerer->syntax->effect_parameter_count) return false;
            current = lowerer->syntax->effect_parameters[current].next;
        }
        lowerer->ir->effect_parameters[index].ordinal = ordinal;
        if (lowerer->ir->effect_parameters[index].name == NULL) return false;
    }
    return true;
}

static bool sol_ir_lower_declarations(SolIrLowerer *lowerer) {
    size_t count = lowerer->syntax->item_count;
    if (count != 0) {
        lowerer->ir->definitions = sol_ir_allocate(count,
            sizeof(*lowerer->ir->definitions), true);
        if (lowerer->ir->definitions == NULL) return false;
    }
    lowerer->ir->definition_count = count;
    for (size_t index = 0; index < count; ++index) {
        const SolSyntaxItem *source = &lowerer->syntax->items[index];
        SolIrDefinition *definition = &lowerer->ir->definitions[index];
        definition->kind = sol_ir_definition_kind(source);
        definition->semantic_id = lowerer->hir->definitions[index].semantic_id;
        size_t file = lowerer->hir->item_files == NULL ? SOL_AST_NONE
            : lowerer->hir->item_files[index];
        definition->in_dependency = file < lowerer->hir->file_scope_count
            && lowerer->hir->file_scopes[file].package != 0;
        definition->is_entrypoint = source->is_entrypoint && !definition->in_dependency;
        definition->name = sol_ir_copy_span(lowerer->source, source->name);
        definition->span = source->span;
        definition->callable = SOL_IR_NONE;
        definition->declared_type = lowerer->types->definitions[index].kind
                == SOL_TYPE_UNKNOWN
            ? SOL_IR_NONE : sol_ir_type(lowerer, lowerer->types->definitions[index]);
        definition->representation = SOL_IR_NONE;
        definition->implementation_trait = SOL_IR_NONE;
        definition->implementation_target = SOL_IR_NONE;
        definition->capability_source = SOL_IR_NONE;
        if (source->capability_source != SOL_AST_NONE) {
            definition->capability_source = sol_ir_local_for_parameter(
                lowerer, source->capability_source);
            if (definition->capability_source == SOL_IR_NONE) return false;
        }
        definition->fields.offset = source->first_field == SOL_AST_NONE
            ? lowerer->syntax->field_count : source->first_field;
        definition->variants.offset = source->first_variant == SOL_AST_NONE
            ? lowerer->syntax->variant_count : source->first_variant;
        definition->members.offset = 0;
        definition->generic_parameters.offset = source->first_type_parameter == SOL_AST_NONE
            ? lowerer->ir->generic_parameter_count : source->first_type_parameter;
        definition->effect_parameters.offset = source->first_effect_parameter == SOL_AST_NONE
            ? lowerer->ir->effect_parameter_count : source->first_effect_parameter;
        SolTypeParameterId generic = source->first_type_parameter;
        while (generic != SOL_AST_NONE) {
            if (generic >= lowerer->syntax->type_parameter_count
                || definition->generic_parameters.count++
                    >= lowerer->syntax->type_parameter_count) return false;
            generic = lowerer->syntax->type_parameters[generic].next;
        }
        SolEffectParameterId effect_parameter = source->first_effect_parameter;
        while (effect_parameter != SOL_AST_NONE) {
            if (effect_parameter >= lowerer->syntax->effect_parameter_count
                || definition->effect_parameters.count++
                    >= lowerer->syntax->effect_parameter_count) return false;
            effect_parameter = lowerer->syntax->effect_parameters[effect_parameter].next;
        }
        SolFieldId field = source->first_field;
        while (field != SOL_AST_NONE) {
            if (field >= lowerer->syntax->field_count
                || definition->fields.count++ >= lowerer->syntax->field_count) return false;
            field = lowerer->syntax->fields[field].next;
        }
        SolVariantId variant = source->first_variant;
        while (variant != SOL_AST_NONE) {
            if (variant >= lowerer->syntax->variant_count
                || definition->variants.count++ >= lowerer->syntax->variant_count) return false;
            variant = lowerer->syntax->variants[variant].next;
        }
        if (source->kind == SOL_ITEM_TYPE) {
            definition->representation = sol_ir_type(
                lowerer, lowerer->types->representations[index].representation
            );
        }
        if (source->intrinsic.end > source->intrinsic.start + 1) {
            definition->intrinsic = sol_intrinsic_named(
                lowerer->source->text + source->intrinsic.start + 1,
                source->intrinsic.end - source->intrinsic.start - 2);
            /* The type checker rejected a name that selects nothing. */
            if (definition->intrinsic == SOL_INTRINSIC_NONE) return false;
        }
        if (source->kind == SOL_ITEM_IMPLEMENTATION) {
            SolResolution trait = lowerer->hir->trait_resolutions[index];
            if (trait.kind != SOL_RESOLUTION_DEFINITION
                || trait.target >= lowerer->syntax->item_count) return false;
            definition->implementation_trait = trait.target;
            definition->implementation_target = sol_ir_type(
                lowerer, lowerer->types->implementation_targets[index]
            );
        } else if (source->kind == SOL_ITEM_CAPABILITY
            && lowerer->hir->trait_resolutions[index].kind == SOL_RESOLUTION_DEFINITION) {
            definition->implementation_trait = lowerer->hir->trait_resolutions[index].target;
            definition->implementation_target = SOL_IR_NONE;
        } else {
            definition->implementation_trait = SOL_IR_NONE;
            definition->implementation_target = SOL_IR_NONE;
        }
        if (source->kind == SOL_ITEM_TEST) {
            free(definition->name);
            definition->name = NULL;
            if (!sol_ir_decode_string(lowerer, source->name, &definition->name)) return false;
        }
        if (definition->name == NULL) return false;
    }
    for (size_t index = 0; index < count; ++index) {
        const SolSyntaxItem *item = &lowerer->syntax->items[index];
        if (item->kind != SOL_ITEM_FUNCTION && item->kind != SOL_ITEM_TEST) continue;
        SolIrCallableKind kind = item->kind == SOL_ITEM_TEST
            ? SOL_IR_CALLABLE_TEST : SOL_IR_CALLABLE_FUNCTION;
        SolIrCallableId callable = sol_ir_add_callable(lowerer, kind,
            index, item->name, item->span, item->first_parameter, false,
            lowerer->types->definitions[index], item->body, &lowerer->effects->functions[index]);
        if (callable == SOL_IR_NONE) return false;
        if (item->kind == SOL_ITEM_TEST) {
            free(lowerer->ir->callables[callable].name);
            lowerer->ir->callables[callable].name = NULL;
            if (!sol_ir_decode_string(
                lowerer, item->name, &lowerer->ir->callables[callable].name
            )) return false;
        }
        lowerer->definition_callables[index] = callable;
        lowerer->ir->definitions[index].callable = callable;
        lowerer->ir->callables[callable].generic_parameters
            = lowerer->ir->definitions[index].generic_parameters;
        lowerer->ir->callables[callable].effect_parameters
            = lowerer->ir->definitions[index].effect_parameters;
        if (item->result_authority_parameter != SOL_AST_NONE) {
            lowerer->ir->callables[callable].result_authority_kind
                = SOL_IR_AUTHORITY_LOCAL;
            lowerer->ir->callables[callable].result_authority
                = sol_ir_local_for_parameter(lowerer, item->result_authority_parameter);
            if (lowerer->ir->callables[callable].result_authority == SOL_IR_NONE) return false;
        }
    }
    for (size_t index = 0; index < lowerer->syntax->capability_member_count; ++index) {
        const SolCapabilityMember *member = &lowerer->syntax->capability_members[index];
        SolIrLocalId receiver = member->body == SOL_AST_NONE ? SOL_IR_NONE
            : sol_ir_add_capability_receiver(lowerer, member->owner_item);
        if (member->body != SOL_AST_NONE && receiver == SOL_IR_NONE) return false;
        SolIrCallableId callable = sol_ir_add_callable(lowerer, SOL_IR_CALLABLE_CAPABILITY,
            member->owner_item, member->name, member->span, member->first_parameter, false,
            lowerer->types->declared_types[member->return_type_id], member->body,
            &lowerer->effects->capability_members[index]);
        SolIrDefinition *definition = &lowerer->ir->definitions[member->owner_item];
        if (definition->members.count == 0) definition->members.offset = lowerer->ir->member_count;
        if (callable == SOL_IR_NONE || !sol_ir_append_member(lowerer, callable)) return false;
        lowerer->ir->callables[callable].receiver = receiver;
        if (receiver != SOL_IR_NONE) {
            lowerer->ir->callables[callable].receiver_access = SOL_ACCESS_SHARED;
        }
        lowerer->member_callables[index] = callable;
        if (member->result_authority_from_self) {
            lowerer->ir->callables[callable].result_authority_kind
                = SOL_IR_AUTHORITY_SELF;
        }
        ++definition->members.count;
    }
    for (size_t index = 0; index < lowerer->syntax->trait_method_count; ++index) {
        const SolTraitMethod *method = &lowerer->syntax->trait_methods[index];
        SolIrCallableKind kind = lowerer->syntax->items[method->owner_item].kind
                == SOL_ITEM_IMPLEMENTATION
            ? SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION : SOL_IR_CALLABLE_TRAIT_REQUIREMENT;
        SolIrCallableId callable = sol_ir_add_callable(lowerer, kind, method->owner_item,
            method->name, method->span, method->first_parameter, true,
            lowerer->types->declared_types[method->return_type_id], method->body,
            &lowerer->effects->trait_methods[index]);
        SolIrDefinition *definition = &lowerer->ir->definitions[method->owner_item];
        if (definition->members.count == 0) definition->members.offset = lowerer->ir->member_count;
        if (callable == SOL_IR_NONE || !sol_ir_append_member(lowerer, callable)) return false;
        lowerer->method_callables[index] = callable;
        ++definition->members.count;
        if (kind == SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION) {
            SolIrTypeId result = sol_ir_replace_self(lowerer,
                lowerer->ir->callables[callable].result,
                definition->implementation_target, 0);
            if (result == SOL_IR_NONE) return false;
            lowerer->ir->callables[callable].result = result;
        }
    }
    /* Each implementation method implements the trait method of its name,
       and each operation of a capability that implements an interface the
       interface's operation of its name. */
    for (size_t index = 0; index < lowerer->ir->callable_count; ++index) {
        SolIrCallable *method = &lowerer->ir->callables[index];
        if (method->kind != SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION
            && method->kind != SOL_IR_CALLABLE_CAPABILITY) continue;
        SolIrDefinitionId trait = lowerer->ir->definitions[method->owner].implementation_trait;
        if (trait >= lowerer->ir->definition_count) continue;
        SolIrSlice requirements = lowerer->ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            SolIrCallableId requirement
                = lowerer->ir->members[requirements.offset + member].callable;
            if (strcmp(lowerer->ir->callables[requirement].name, method->name) == 0) {
                method->requirement = requirement;
            }
        }
    }
    return !lowerer->failed;
}

static bool sol_ir_append_evidence(
    SolIrLowerer *lowerer, SolIrDispatchEvidence evidence
) {
    SolIrDispatchEvidence *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->evidence, &lowerer->ir->evidence_count,
        &lowerer->evidence_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    *entry = evidence;
    return true;
}

static SolIrSlice sol_ir_method_evidence(
    SolIrLowerer *lowerer, const SolMethodResolution *method, SolExprId receiver
) {
    SolIrSlice slice = {.offset = lowerer->ir->evidence_count};
    if (method->kind == SOL_METHOD_RESOLUTION_IMPLEMENTATION) {
        SolIrTypeId target = method->implementation < lowerer->types->implementation_target_count
            ? sol_ir_type(lowerer,
                lowerer->types->implementation_targets[method->implementation])
            : SOL_IR_NONE;
        if (target == SOL_IR_NONE || !sol_ir_append_evidence(lowerer,
            (SolIrDispatchEvidence){
                .trait = method->trait,
                .requirement = lowerer->method_callables[method->requirement],
                .implementation = method->implementation,
                .method = lowerer->method_callables[method->method],
                .type = target,
                .binding = SOL_IR_NONE,
                .parameter = SOL_IR_NONE,
            })) {
            lowerer->failed = true;
            return slice;
        }
        slice.count = 1;
        return slice;
    }
    if (receiver >= lowerer->types->expression_count) {
        lowerer->failed = true;
        return slice;
    }
    SolType type = lowerer->types->expressions[receiver];
    if (type.kind == SOL_TYPE_SELF) {
        /* `Self` in a trait's own clauses: whichever implementation's
           obligation is being checked. */
        if (!sol_ir_append_evidence(lowerer, (SolIrDispatchEvidence){
            .trait = method->trait,
            .requirement = lowerer->method_callables[method->requirement],
            .implementation = SOL_IR_NONE,
            .method = SOL_IR_NONE,
            .type = SOL_IR_NONE,
            .binding = SOL_IR_NONE,
            .parameter = SOL_IR_NONE,
            .forwarded = true,
        })) {
            lowerer->failed = true;
            return slice;
        }
        slice.count = 1;
        return slice;
    }
    if (type.kind != SOL_TYPE_PARAMETER
        || type.definition >= lowerer->syntax->type_parameter_count
        || lowerer->generic_parameters[type.definition] == SOL_IR_NONE
        || !sol_ir_append_evidence(lowerer, (SolIrDispatchEvidence){
            .trait = method->trait,
            .requirement = lowerer->method_callables[method->requirement],
            .implementation = SOL_IR_NONE,
            .method = SOL_IR_NONE,
            .type = SOL_IR_NONE,
            .binding = SOL_IR_NONE,
            .parameter = lowerer->generic_parameters[type.definition],
            .forwarded = true,
        })) {
        lowerer->failed = true;
        return slice;
    }
    slice.count = 1;
    return slice;
}

static bool sol_ir_append_bound_evidence(
    SolIrLowerer *lowerer, SolIrExpression *call
) {
    if (call->as.call.callable == SOL_IR_NONE) return true;
    const SolIrCallable *target = &lowerer->ir->callables[call->as.call.callable];
    if (target->generic_parameters.count != call->as.call.type_arguments.count) return true;
    if (call->as.call.evidence.count == 0) {
        call->as.call.evidence.offset = lowerer->ir->evidence_count;
    }
    for (size_t ordinal = 0; ordinal < target->generic_parameters.count; ++ordinal) {
        SolIrGenericParameterId parameter = target->generic_parameters.offset + ordinal;
        SolIrDefinitionId trait = lowerer->ir->generic_parameters[parameter].trait_bound;
        if (trait == SOL_IR_NONE) continue;
        SolIrTypeId type_id = lowerer->ir->type_ids[
            call->as.call.type_arguments.offset + ordinal
        ];
        if (type_id >= lowerer->ir->type_count) return false;
        const SolIrType *type = &lowerer->ir->types[type_id];
        SolIrSlice requirements = lowerer->ir->definitions[trait].members;
        for (size_t member = 0; member < requirements.count; ++member) {
            SolIrCallableId requirement
                = lowerer->ir->members[requirements.offset + member].callable;
            SolIrDispatchEvidence evidence = {
                .trait = trait,
                .requirement = requirement,
                .implementation = SOL_IR_NONE,
                .method = SOL_IR_NONE,
                .type = SOL_IR_NONE,
                .binding = parameter,
                .parameter = SOL_IR_NONE,
            };
            if (type->kind == SOL_IR_TYPE_PARAMETER) {
                evidence.forwarded = true;
                evidence.parameter = type->definition;
                if (evidence.parameter >= lowerer->ir->generic_parameter_count
                    || lowerer->ir->generic_parameters[evidence.parameter].trait_bound
                        != trait) return false;
            } else {
                for (SolIrDefinitionId definition = 0;
                    definition < lowerer->ir->definition_count; ++definition) {
                    const SolIrDefinition *implementation
                        = &lowerer->ir->definitions[definition];
                    if (implementation->kind != SOL_IR_DEFINITION_IMPLEMENTATION
                        || implementation->implementation_trait != trait
                        || implementation->implementation_target != type_id) continue;
                    for (size_t candidate = 0;
                        candidate < implementation->members.count; ++candidate) {
                        SolIrCallableId method = lowerer->ir->members[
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
                    if (evidence.method != SOL_IR_NONE) break;
                }
                if (evidence.method == SOL_IR_NONE) return false;
            }
            if (!sol_ir_append_evidence(lowerer, evidence)) return false;
            ++call->as.call.evidence.count;
        }
    }
    return true;
}

static SolResolution sol_ir_callee_resolution(
    const SolIrLowerer *lowerer, SolExprId expression
) {
    while (expression < lowerer->syntax->expression_count
        && lowerer->syntax->expressions[expression].kind == SOL_EXPR_TYPE_APPLICATION) {
        expression = lowerer->syntax->expressions[expression].as.type_application.base;
    }
    if (expression >= lowerer->hir->resolution_count) {
        return (SolResolution){SOL_RESOLUTION_ERROR, SOL_AST_NONE};
    }
    return sol_type_path_resolution(lowerer->hir, lowerer->types, expression);
}

static bool sol_ir_append_operand(
    SolIrLowerer *lowerer, size_t formal, SolIrExpressionId value
) {
    SolIrOperand *operand = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->operands, &lowerer->ir->operand_count,
        &lowerer->operand_capacity, 1, sizeof(*operand), (void **)&operand)) return false;
    *operand = (SolIrOperand){.formal = formal, .value = value};
    return true;
}

static int sol_ir_operand_compare(const void *left_pointer, const void *right_pointer) {
    const SolIrOperand *left = left_pointer;
    const SolIrOperand *right = right_pointer;
    return left->formal < right->formal ? -1 : left->formal > right->formal;
}

/* Argument i supplies parameter i: the type checker accepts named arguments
   only in declaration order, after the positional ones. */
static SolIrSlice sol_ir_parameter_arguments(
    SolIrLowerer *lowerer, SolArgumentId argument, SolParameterId parameter
) {
    SolIrSlice slice = {.offset = lowerer->ir->operand_count};
    size_t traversed = 0;
    while (argument != SOL_AST_NONE || parameter != SOL_AST_NONE) {
        if (argument >= lowerer->syntax->argument_count
            || parameter >= lowerer->syntax->parameter_count
            || traversed >= lowerer->syntax->argument_count
            || !sol_ir_append_operand(lowerer, traversed,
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

static SolIrSlice sol_ir_field_arguments(
    SolIrLowerer *lowerer, SolArgumentId argument
) {
    SolIrSlice slice = {.offset = lowerer->ir->operand_count};
    size_t traversed = 0;
    while (argument != SOL_AST_NONE) {
        if (argument >= lowerer->syntax->argument_count
            || traversed++ >= lowerer->syntax->argument_count) {
            lowerer->failed = true;
            return slice;
        }
        SolFieldId field = lowerer->types->argument_field_resolutions[argument];
        if (field >= lowerer->syntax->field_count
            || !sol_ir_append_operand(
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
            sizeof(*lowerer->ir->operands), sol_ir_operand_compare);
    }
    return slice;
}

static SolIrSlice sol_ir_positional_arguments(
    SolIrLowerer *lowerer, SolArgumentId argument
) {
    SolIrSlice slice = {.offset = lowerer->ir->operand_count};
    size_t traversed = 0;
    while (argument != SOL_AST_NONE) {
        if (argument >= lowerer->syntax->argument_count
            || traversed >= lowerer->syntax->argument_count
            || !sol_ir_append_operand(lowerer, traversed,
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

static bool sol_ir_compile_time_head_used(
    const SolIrLowerer *lowerer, SolExprId expression
) {
    for (size_t index = 0; index < lowerer->syntax->expression_count; ++index) {
        const SolExpr *candidate = &lowerer->syntax->expressions[index];
        if ((candidate->kind == SOL_EXPR_CALL && candidate->as.call.callee == expression)
            || (candidate->kind == SOL_EXPR_RECORD
                && candidate->as.record.type == expression)
            || (candidate->kind == SOL_EXPR_TYPE_APPLICATION
                && candidate->as.type_application.base == expression)
            || (candidate->kind == SOL_EXPR_FIELD
                && candidate->as.field.base == expression)) return true;
    }
    return false;
}

static SolCapabilityMemberId sol_ir_bound_member(
    const SolIrLowerer *lowerer, const SolExpr *field
) {
    if (field->kind != SOL_EXPR_FIELD
        || field->as.field.base >= lowerer->types->expression_count) return SOL_AST_NONE;
    SolType base = lowerer->types->expressions[field->as.field.base];
    if (base.kind != SOL_TYPE_NOMINAL || base.definition >= lowerer->syntax->item_count
        || lowerer->syntax->items[base.definition].kind != SOL_ITEM_CAPABILITY) {
        return SOL_AST_NONE;
    }
    SolCapabilityMemberId member
        = lowerer->syntax->items[base.definition].first_member;
    size_t traversed = 0;
    while (member != SOL_AST_NONE) {
        if (member >= lowerer->syntax->capability_member_count
            || traversed++ >= lowerer->syntax->capability_member_count) return SOL_AST_NONE;
        const SolCapabilityMember *candidate
            = &lowerer->syntax->capability_members[member];
        size_t left = candidate->name.end - candidate->name.start;
        size_t right = field->as.field.name.end - field->as.field.name.start;
        if (left == right && memcmp(lowerer->source->text + candidate->name.start,
            lowerer->source->text + field->as.field.name.start, left) == 0) return member;
        member = candidate->next;
    }
    return SOL_AST_NONE;
}

static bool sol_ir_decode_string(
    SolIrLowerer *lowerer, SolSpan span, char **output
) {
    if (!sol_ir_span_valid(lowerer->source, span) || span.end - span.start < 2
        || lowerer->source->text[span.start] != '"'
        || lowerer->source->text[span.end - 1] != '"') return false;
    size_t capacity = span.end - span.start - 1;
    char *decoded = sol_ir_allocate(capacity, 1, false);
    if (decoded == NULL) return false;
    size_t count = 0;
    for (size_t index = span.start + 1; index + 1 < span.end; ++index) {
        char value = lowerer->source->text[index];
        if (value == '\\' && index + 2 < span.end) {
            value = lowerer->source->text[++index];
            if (value == 'n') value = '\n';
            else if (value == 'r') value = '\r';
            else if (value == 't') value = '\t';
        }
        decoded[count++] = value;
    }
    decoded[count] = '\0';
    *output = decoded;
    return true;
}

static bool sol_ir_append_instantiated_effect(
    SolIrLowerer *lowerer,
    SolIrSlice *slice,
    const char *name,
    SolIrAuthorityKind authority_kind,
    SolIrLocalId authority,
    SolIrTypeId error_type
) {
    SolIrEffect *entry = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->effects, &lowerer->ir->effect_count,
        &lowerer->effect_capacity, 1, sizeof(*entry), (void **)&entry)) return false;
    entry->name = sol_ir_copy_text(name, strlen(name));
    entry->authority_kind = authority_kind;
    entry->authority = authority;
    entry->error_type = error_type;
    if (entry->name == NULL) return false;
    ++slice->count;
    return true;
}

static bool sol_ir_call_actual(
    const SolIrLowerer *lowerer,
    const SolIrExpression *call,
    size_t formal,
    SolIrExpressionId *actual
) {
    for (size_t index = 0; index < call->as.call.operands.count; ++index) {
        const SolIrOperand *operand
            = &lowerer->ir->operands[call->as.call.operands.offset + index];
        if (operand->formal == formal) {
            *actual = operand->value;
            return true;
        }
    }
    return false;
}

static bool sol_ir_append_effect_provenance(
    SolIrLowerer *lowerer,
    SolIrSlice *slice,
    const char *name,
    SolProvenanceId provenance_id
) {
    SolProvenance provenance;
    /* No roots: the capability was built from nothing and holds no
       authority, so the effect is on nothing. */
    if (!sol_type_provenance(lowerer->types, provenance_id, &provenance)) return false;
    for (size_t index = 0; index < provenance.count; ++index) {
        SolIrLocalId root = sol_ir_local_for_parameter(lowerer, provenance.roots[index]);
        if (root == SOL_IR_NONE || !sol_ir_append_instantiated_effect(lowerer, slice,
            name, SOL_IR_AUTHORITY_LOCAL, root, SOL_IR_NONE)) return false;
    }
    return true;
}

static bool sol_ir_instantiate_call_effects(
    SolIrLowerer *lowerer, const SolExpr *source, SolIrExpression *call
) {
    SolIrSlice original = call->as.call.effects;
    if (original.count == 0) return true;
    SolIrEffect *staged = sol_ir_allocate(original.count, sizeof(*staged), false);
    if (staged == NULL) return false;
    memcpy(staged, lowerer->ir->effects + original.offset, original.count * sizeof(*staged));
    SolIrSlice instantiated = {.offset = lowerer->ir->effect_count};
    SolIrCallableId target = call->as.call.callable;
    for (size_t index = 0; index < original.count; ++index) {
        const SolIrEffect *effect = &staged[index];
        if (effect->authority_kind == SOL_IR_AUTHORITY_NONE) {
            if (!sol_ir_append_instantiated_effect(lowerer, &instantiated,
                effect->name, SOL_IR_AUTHORITY_NONE, SOL_IR_NONE,
                effect->error_type)) goto failed;
            continue;
        }
        if (effect->authority_kind == SOL_IR_AUTHORITY_SELF) {
            if (source->as.call.callee >= lowerer->types->expression_count
                || !sol_ir_append_effect_provenance(lowerer, &instantiated, effect->name,
                    lowerer->types->expression_operation_origins[
                        source->as.call.callee])) goto failed;
            continue;
        }
        bool substituted = false;
        if (target != SOL_IR_NONE && target < lowerer->ir->callable_count) {
            const SolIrCallable *callable = &lowerer->ir->callables[target];
            for (size_t formal = 0; formal < callable->parameters.count; ++formal) {
                if (lowerer->ir->roots[callable->parameters.offset + formal]
                    != effect->authority) continue;
                SolIrExpressionId actual;
                if (!sol_ir_call_actual(lowerer, call, formal, &actual)
                    || actual >= lowerer->types->expression_count
                    || !sol_ir_append_effect_provenance(lowerer, &instantiated,
                        effect->name,
                        lowerer->types->expression_capability_origins[actual])) goto failed;
                substituted = true;
                break;
            }
        }
        if (!substituted && !sol_ir_append_instantiated_effect(lowerer, &instantiated,
            effect->name, SOL_IR_AUTHORITY_LOCAL, effect->authority,
            SOL_IR_NONE)) goto failed;
    }
    free(staged);
    if (instantiated.count > 1) qsort(lowerer->ir->effects + instantiated.offset,
        instantiated.count, sizeof(*lowerer->ir->effects), sol_ir_effect_compare);
    size_t unique = 0;
    for (size_t index = 0; index < instantiated.count; ++index) {
        SolIrEffect *effect = &lowerer->ir->effects[instantiated.offset + index];
        if (unique != 0 && sol_ir_effect_compare(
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

static bool sol_ir_lower_call(
    SolIrLowerer *lowerer, SolExprId id, const SolExpr *source, SolIrExpression *output
) {
    output->as.call.callable = SOL_IR_NONE;
    output->as.call.receiver = SOL_IR_NONE;
    output->as.call.receiver_access = SOL_ACCESS_OWNED;
    output->as.call.variant = SOL_IR_NONE;
    output->as.call.definition = SOL_IR_NONE;
    output->as.call.effect_parameter = SOL_IR_NONE;
    output->as.call.callee = source->as.call.callee;
    SolResolution resolution = sol_ir_callee_resolution(lowerer, source->as.call.callee);
    const SolMethodResolution *method = &lowerer->types->method_resolutions[id];
    const SolTypeConstruction *construction = &lowerer->types->constructions[id];
    SolType callee_type = lowerer->types->expressions[source->as.call.callee];
    if (method->kind != SOL_METHOD_RESOLUTION_NONE) {
        if (method->method >= lowerer->syntax->trait_method_count
            || method->requirement >= lowerer->syntax->trait_method_count) {
            return false;
        }
        output->as.call.kind = SOL_IR_CALL_METHOD;
        output->as.call.callable = lowerer->method_callables[method->requirement];
        if (output->as.call.callable == SOL_IR_NONE) return false;
        const SolExpr *callee = &lowerer->syntax->expressions[source->as.call.callee];
        if (callee->kind != SOL_EXPR_FIELD) return false;
        output->as.call.receiver = callee->as.field.base;
        output->as.call.receiver_access
            = lowerer->syntax->parameters[
                lowerer->syntax->trait_methods[method->requirement].first_parameter
            ].access;
        output->as.call.evidence = sol_ir_method_evidence(
            lowerer, method, callee->as.field.base);
        SolParameterId parameter
            = lowerer->syntax->trait_methods[method->requirement].first_parameter;
        if (parameter != SOL_AST_NONE) parameter = lowerer->syntax->parameters[parameter].next;
        output->as.call.operands = sol_ir_parameter_arguments(
            lowerer, source->as.call.first_argument, parameter
        );
    } else if (construction->definition != SOL_AST_NONE) {
        output->as.call.kind = SOL_IR_CALL_DISTINCT_CONSTRUCTOR;
        output->as.call.definition = construction->definition;
        output->as.call.operands = sol_ir_positional_arguments(
            lowerer, source->as.call.first_argument
        );
    } else if (callee_type.kind == SOL_TYPE_VARIANT) {
        const SolVariantConstructor *variant = sol_type_variant_constructor(
            lowerer->types, callee_type
        );
        if (variant == NULL || variant->variant >= lowerer->syntax->variant_count) return false;
        output->as.call.kind = SOL_IR_CALL_ENUM_CONSTRUCTOR;
        output->as.call.variant = variant->variant;
        output->as.call.definition = lowerer->syntax->variants[variant->variant].owner_item;
        output->as.call.operands = sol_ir_field_arguments(
            lowerer, source->as.call.first_argument
        );
    } else if (callee_type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        output->as.call.kind = SOL_IR_CALL_CALLBACK;
        const SolFunctionType *function = &lowerer->types->function_types[callee_type.definition];
        output->as.call.effects = sol_ir_effect_row(
            lowerer, function->effects.atoms, function->effects.count);
        output->as.call.effect_parameter = function->effect_parameter;
        output->as.call.operands.offset = lowerer->ir->operand_count;
        SolArgumentId argument = source->as.call.first_argument;
        for (size_t formal = 0; formal < function->parameter_count; ++formal) {
            if (argument == SOL_AST_NONE || argument >= lowerer->syntax->argument_count
                || !sol_ir_append_operand(lowerer, formal,
                    lowerer->syntax->arguments[argument].value)) return false;
            lowerer->ir->operands[lowerer->ir->operand_count - 1].access
                = function->accesses[formal];
            ++output->as.call.operands.count;
            argument = lowerer->syntax->arguments[argument].next;
        }
        if (argument != SOL_AST_NONE) return false;
    } else if (callee_type.kind == SOL_TYPE_CAPABILITY_OPERATION) {
        if (callee_type.definition >= lowerer->syntax->capability_member_count) return false;
        output->as.call.kind = SOL_IR_CALL_CAPABILITY;
        output->as.call.receiver_access = SOL_ACCESS_SHARED;
        output->as.call.callable = lowerer->member_callables[callee_type.definition];
        output->as.call.operands = sol_ir_parameter_arguments(lowerer,
            source->as.call.first_argument,
            lowerer->syntax->capability_members[callee_type.definition].first_parameter);
    } else {
        SolDefId function = resolution.kind == SOL_RESOLUTION_DEFINITION
            ? resolution.target : callee_type.definition;
        if (function >= lowerer->syntax->item_count
            || lowerer->syntax->items[function].kind != SOL_ITEM_FUNCTION) return false;
        output->as.call.kind = SOL_IR_CALL_FUNCTION;
        output->as.call.callable = lowerer->definition_callables[function];
        output->as.call.operands = sol_ir_parameter_arguments(lowerer,
            source->as.call.first_argument, lowerer->syntax->items[function].first_parameter);
    }
    const SolCallInstantiation *instantiation
        = &lowerer->types->call_instantiations[id];
    if (instantiation->function != SOL_AST_NONE) {
        if (instantiation->argument_offset
                > lowerer->types->call_instantiation_argument_count
            || instantiation->argument_count
                > lowerer->types->call_instantiation_argument_count
                    - instantiation->argument_offset) return false;
        SolIrTypeId *arguments = instantiation->argument_count == 0 ? NULL
            : sol_ir_allocate(instantiation->argument_count, sizeof(*arguments), false);
        if (instantiation->argument_count != 0 && arguments == NULL) return false;
        for (size_t index = 0; index < instantiation->argument_count; ++index) {
            arguments[index] = sol_ir_type(lowerer,
                lowerer->types->call_instantiation_arguments[
                    instantiation->argument_offset + index
                ]);
            if (arguments[index] == SOL_IR_NONE) {
                free(arguments);
                return false;
            }
        }
        output->as.call.type_arguments.offset = lowerer->ir->type_id_count;
        for (size_t index = 0; index < instantiation->argument_count; ++index) {
            if (!sol_ir_append_type_id(lowerer, arguments[index])) {
                free(arguments);
                return false;
            }
            ++output->as.call.type_arguments.count;
        }
        free(arguments);
    } else {
        output->as.call.type_arguments.offset = lowerer->ir->type_id_count;
    }
    if (!sol_ir_append_bound_evidence(lowerer, output)) return false;
    const SolEffectCallInstantiation *effect
        = sol_effect_call_instantiation(lowerer->effects, id);
    if (effect != NULL) {
        if (effect->row_offset > lowerer->effects->call_row_count
            || effect->row_count > lowerer->effects->call_row_count - effect->row_offset) {
            return false;
        }
        output->as.call.effects = sol_ir_effect_row(lowerer,
            lowerer->effects->call_rows + effect->row_offset, effect->row_count);
        output->as.call.effect_parameter = effect->parameter;
    } else if (output->as.call.callable != SOL_IR_NONE) {
        output->as.call.effects = lowerer->ir->callables[output->as.call.callable].effects;
        output->as.call.effect_parameter
            = lowerer->ir->callables[output->as.call.callable].effect_parameter;
    }
    if (output->as.call.kind <= SOL_IR_CALL_METHOD
        && !sol_ir_instantiate_call_effects(lowerer, source, output)) return false;
    if (lowerer->failed) {
        sol_diagnostics_add(lowerer->diagnostics, "SOL-INTERNAL-006",
            SOL_SEVERITY_ERROR, source->span,
            "call %zu produced invalid semantic metadata", id);
    }
    return !lowerer->failed;
}

/* Whether the expression selects a part of its base: a record field, a tuple
   element, the underlying value of a distinct value, or `base[index]`. */
static bool sol_ir_is_projection(const SolIrLowerer *lowerer, SolExprId id) {
    if (id >= lowerer->syntax->expression_count) return false;
    const SolExpr *expression = &lowerer->syntax->expressions[id];
    if (expression->kind == SOL_EXPR_BINARY) {
        return expression->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET;
    }
    return expression->kind == SOL_EXPR_FIELD
        && (lowerer->types->field_resolutions[id] != SOL_AST_NONE
            || lowerer->types->tuple_projections[id] != SOL_AST_NONE
            || lowerer->types->value_projections[id]);
}

/*
 * Lowers a chain of projections to one place: its root, which is a local when
 * the chain starts at one and otherwise a temporary value, and one projection
 * per step, outermost last.
 */
static bool sol_ir_lower_place(
    SolIrLowerer *lowerer, SolExprId id, SolIrExpression *output
) {
    size_t expression_count = lowerer->syntax->expression_count;
    size_t chain_count = 0;
    SolExprId current = id;
    SolExprId *chain = sol_ir_allocate(expression_count, sizeof(*chain), false);
    if (chain == NULL) return false;
    while (sol_ir_is_projection(lowerer, current)) {
        if (chain_count >= expression_count) {
            free(chain);
            return false;
        }
        chain[chain_count++] = current;
        const SolExpr *step = &lowerer->syntax->expressions[current];
        current = step->kind == SOL_EXPR_FIELD ? step->as.field.base : step->as.binary.left;
    }
    if (current >= expression_count) {
        free(chain);
        return false;
    }
    SolIrPlace place = {
        .root_kind = SOL_IR_PLACE_ROOT_TEMPORARY,
        .local = SOL_IR_NONE,
        .temporary = current,
        .type = output->type,
        .projections = {lowerer->ir->projection_count, chain_count},
        .root_span = lowerer->syntax->expressions[current].span,
    };
    if (lowerer->syntax->expressions[current].kind == SOL_EXPR_PATH) {
        SolResolution root = lowerer->hir->resolutions[current];
        if (root.kind == SOL_RESOLUTION_LOCAL && root.target < lowerer->ir->local_count) {
            place.root_kind = SOL_IR_PLACE_ROOT_LOCAL;
            place.local = root.target;
            place.temporary = SOL_IR_NONE;
        }
    }
    for (size_t projection = chain_count; projection != 0; --projection) {
        SolExprId step_id = chain[projection - 1];
        const SolExpr *step = &lowerer->syntax->expressions[step_id];
        SolIrTypeId type = sol_ir_type(lowerer, lowerer->types->expressions[step_id]);
        SolIrProjection lowered = {
            .type = type,
            .field = SOL_IR_NONE,
            .ordinal = SOL_IR_NONE,
            .index = SOL_IR_NONE,
            .span = step->span,
        };
        bool valid = type != SOL_IR_NONE;
        if (step->kind == SOL_EXPR_BINARY) {
            lowered.kind = SOL_IR_PROJECTION_INDEX;
            lowered.index = step->as.binary.right;
        } else if (lowerer->types->value_projections[step_id]) {
            lowered.kind = SOL_IR_PROJECTION_VALUE;
        } else if (lowerer->types->tuple_projections[step_id] != SOL_AST_NONE) {
            lowered.kind = SOL_IR_PROJECTION_TUPLE_FIELD;
            lowered.ordinal = lowerer->types->tuple_projections[step_id];
            valid = valid && lowerer->types->field_resolutions[step_id] == SOL_AST_NONE;
        } else {
            lowered.kind = SOL_IR_PROJECTION_FIELD;
            lowered.field = lowerer->types->field_resolutions[step_id];
            valid = valid && lowered.field < lowerer->syntax->field_count;
        }
        if (!valid || !sol_ir_append_projection(lowerer, lowered)) {
            free(chain);
            return false;
        }
    }
    free(chain);
    output->kind = SOL_IR_EXPR_PLACE;
    return sol_ir_append_place(lowerer, place, &output->as.place);
}

static bool sol_ir_lower_expressions(SolIrLowerer *lowerer) {
    size_t count = lowerer->syntax->expression_count;
    if (count != 0) {
        lowerer->ir->expressions = sol_ir_allocate(count,
            sizeof(*lowerer->ir->expressions), true);
        if (lowerer->ir->expressions == NULL) return false;
    }
    lowerer->ir->expression_count = count;
    for (size_t id = 0; id < count; ++id) {
        const SolExpr *source = &lowerer->syntax->expressions[id];
        SolIrExpression *output = &lowerer->ir->expressions[id];
        output->as.place = SOL_IR_NONE;
        output->span = source->span;
        output->type = SOL_IR_NONE;
        SolType frontend_type = lowerer->types->expressions[id];
        bool transient_head = frontend_type.kind == SOL_TYPE_UNKNOWN
            || frontend_type.kind == SOL_TYPE_VARIANT
            || frontend_type.kind == SOL_TYPE_TRAIT_METHOD;
        if (!transient_head) {
            output->type = sol_ir_type(lowerer, lowerer->types->expressions[id]);
        }
        output->capability_roots = sol_ir_provenance(
            lowerer, lowerer->types->expression_capability_origins[id]
        );
        output->operation_roots = sol_ir_provenance(
            lowerer, lowerer->types->expression_operation_origins[id]
        );
        switch (source->kind) {
            case SOL_EXPR_INTEGER: {
                output->kind = SOL_IR_EXPR_INTEGER;
                /* Type checking rejected every out-of-range literal except
                   9223372036854775808 negated directly; that negation is
                   lowered to its value below, leaving this operand unused. */
                if (!sol_integer_literal_value(
                    lowerer->source, source->span, &output->as.integer)) {
                    output->as.integer = INT64_MIN;
                }
                break;
            }
            case SOL_EXPR_STRING:
                output->kind = SOL_IR_EXPR_STRING;
                if (!sol_ir_decode_string(lowerer, source->span, &output->as.string)) return false;
                break;
            case SOL_EXPR_BOOL:
                output->kind = SOL_IR_EXPR_BOOL;
                output->as.boolean = source->as.bool_value;
                break;
            case SOL_EXPR_UNIT: output->kind = SOL_IR_EXPR_UNIT; break;
            case SOL_EXPR_PATH: {
                SolResolution resolution = sol_type_path_resolution(
                    lowerer->hir, lowerer->types, id);
                if (resolution.kind == SOL_RESOLUTION_LOCAL) {
                    if (resolution.target >= lowerer->ir->local_count) return false;
                    output->kind = SOL_IR_EXPR_PLACE;
                    if (output->type == SOL_IR_NONE) {
                        output->type = lowerer->ir->locals[resolution.target].type;
                    }
                    SolIrPlace place = {
                        .root_kind = SOL_IR_PLACE_ROOT_LOCAL,
                        .local = resolution.target,
                        .temporary = SOL_IR_NONE,
                        .type = output->type,
                        .projections = {lowerer->ir->projection_count, 0},
                        .root_span = source->span,
                    };
                    if (!sol_ir_append_place(lowerer, place, &output->as.place)) {
                        return false;
                    }
                } else if (resolution.kind == SOL_RESOLUTION_REFINEMENT_SELF) {
                    output->kind = SOL_IR_EXPR_REFINEMENT_SELF;
                    output->as.definition = resolution.target;
                } else if (resolution.kind == SOL_RESOLUTION_DEFINITION) {
                    output->kind = SOL_IR_EXPR_DEFINITION;
                    output->as.definition = resolution.target;
                } else {
                    sol_diagnostics_add(lowerer->diagnostics, "SOL-INTERNAL-006",
                        SOL_SEVERITY_ERROR, source->span,
                        "unsupported path expression %zu resolution %d",
                        id, (int)resolution.kind);
                    return false;
                }
                break;
            }
            case SOL_EXPR_UNARY: {
                SolExprId operand = source->as.unary.operand;
                int64_t value = 0;
                if (source->as.unary.operator_kind == SOL_TOKEN_MINUS
                    && operand < lowerer->syntax->expression_count
                    && lowerer->syntax->expressions[operand].kind == SOL_EXPR_INTEGER
                    && !sol_integer_literal_value(lowerer->source,
                        lowerer->syntax->expressions[operand].span, &value)
                    && sol_negated_integer_literal_value(lowerer->source, source->span,
                        lowerer->syntax->expressions[operand].span, &value)) {
                    /* -9223372036854775808: its operand is not an Int64. */
                    output->kind = SOL_IR_EXPR_INTEGER;
                    output->as.integer = value;
                    break;
                }
                output->kind = SOL_IR_EXPR_UNARY;
                output->as.unary.operator_kind = source->as.unary.operator_kind;
                output->as.unary.operand = operand;
                break;
            }
            case SOL_EXPR_BINARY:
                if (source->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET) {
                    if (!sol_ir_lower_place(lowerer, id, output)) return false;
                    break;
                }
                output->kind = SOL_IR_EXPR_BINARY;
                output->as.binary.left = source->as.binary.left;
                output->as.binary.operator_kind = source->as.binary.operator_kind;
                output->as.binary.right = source->as.binary.right;
                break;
            case SOL_EXPR_CALL:
                output->kind = SOL_IR_EXPR_CALL;
                if (!sol_ir_lower_call(lowerer, id, source, output)) {
                    sol_diagnostics_add(lowerer->diagnostics, "SOL-INTERNAL-006",
                        SOL_SEVERITY_ERROR, source->span,
                        "failed to lower call expression %zu", id);
                    return false;
                }
                break;
            case SOL_EXPR_TYPE_APPLICATION:
                output->kind = SOL_IR_EXPR_COMPILE_TIME_HEAD;
                if (!sol_ir_compile_time_head_used(lowerer, id)) return false;
                break;
            case SOL_EXPR_FIELD:
                {
                SolCapabilityMemberId bound_member = sol_ir_bound_member(lowerer, source);
                if (sol_ir_is_projection(lowerer, id)) {
                    if (!sol_ir_lower_place(lowerer, id, output)) return false;
                } else if (lowerer->types->variant_resolutions[id] != SOL_AST_NONE
                    && lowerer->types->variant_resolutions[id]
                        < lowerer->syntax->variant_count
                    && lowerer->syntax->variants[
                        lowerer->types->variant_resolutions[id]
                    ].first_field == SOL_AST_NONE) {
                    output->kind = SOL_IR_EXPR_VARIANT;
                    output->as.variant.variant = lowerer->types->variant_resolutions[id];
                } else if ((frontend_type.kind == SOL_TYPE_CAPABILITY_OPERATION
                        && frontend_type.definition
                            < lowerer->syntax->capability_member_count)
                    || bound_member != SOL_AST_NONE) {
                    SolCapabilityMemberId member
                        = frontend_type.kind == SOL_TYPE_CAPABILITY_OPERATION
                        ? frontend_type.definition : bound_member;
                    output->kind = SOL_IR_EXPR_BOUND_OPERATION;
                    output->as.operation.receiver = source->as.field.base;
                    output->as.operation.callable
                        = lowerer->member_callables[member];
                    output->type = sol_ir_callable_type(
                        lowerer, output->as.operation.callable);
                    if (output->type == SOL_IR_NONE) return false;
                } else {
                    output->kind = SOL_IR_EXPR_COMPILE_TIME_HEAD;
                    if (!sol_ir_compile_time_head_used(lowerer, id)) return false;
                }
                break;
                }
            case SOL_EXPR_RECORD: {
                SolType type = lowerer->types->expressions[id];
                SolIrTypeId ir_type = sol_ir_type(lowerer, type);
                if (ir_type == SOL_IR_NONE) return false;
                output->kind = SOL_IR_EXPR_RECORD;
                output->as.record.definition = lowerer->ir->types[ir_type].definition;
                output->as.record.fields
                    = output->as.record.definition < lowerer->syntax->item_count
                        && lowerer->syntax->items[output->as.record.definition].kind
                            == SOL_ITEM_CAPABILITY
                    ? sol_ir_positional_arguments(lowerer, source->as.record.first_field)
                    : sol_ir_field_arguments(lowerer, source->as.record.first_field);
                output->as.record.base = SOL_IR_NONE;
                output->as.record.wrapper = SOL_IR_NONE;
                break;
            }
            case SOL_EXPR_RECORD_UPDATE: {
                SolIrTypeId ir_type = sol_ir_type(lowerer, frontend_type);
                if (ir_type == SOL_IR_NONE) return false;
                output->kind = SOL_IR_EXPR_RECORD;
                SolIrDefinitionId definition = lowerer->ir->types[ir_type].definition;
                output->as.record.wrapper = SOL_IR_NONE;
                if (definition < lowerer->ir->definition_count
                    && (lowerer->ir->definitions[definition].kind
                            == SOL_IR_DEFINITION_DISTINCT
                        || lowerer->ir->definitions[definition].kind
                            == SOL_IR_DEFINITION_REFINED)) {
                    SolIrTypeId wrapped
                        = lowerer->ir->definitions[definition].representation;
                    if (wrapped >= lowerer->ir->type_count) return false;
                    output->as.record.wrapper = definition;
                    definition = lowerer->ir->types[wrapped].definition;
                }
                output->as.record.definition = definition;
                output->as.record.fields = sol_ir_field_arguments(
                    lowerer, source->as.record_update.first_field);
                output->as.record.base = source->as.record_update.base;
                break;
            }
            case SOL_EXPR_TUPLE:
                output->kind = SOL_IR_EXPR_TUPLE;
                output->as.tuple.operands = sol_ir_positional_arguments(
                    lowerer, source->as.tuple.first_element);
                break;
            case SOL_EXPR_IF:
                output->kind = SOL_IR_EXPR_IF;
                output->as.if_expr.condition = source->as.if_expr.condition;
                output->as.if_expr.then_branch = source->as.if_expr.then_branch;
                output->as.if_expr.else_branch = source->as.if_expr.else_branch;
                break;
            case SOL_EXPR_MATCH: {
                output->kind = SOL_IR_EXPR_MATCH;
                output->as.match_expr.scrutinee = source->as.match_expr.scrutinee;
                output->as.match_expr.arms.offset = lowerer->ir->arm_id_count;
                SolMatchArmId arm = source->as.match_expr.first_arm;
                while (arm != SOL_AST_NONE) {
                    if (arm >= lowerer->syntax->match_arm_count
                        || output->as.match_expr.arms.count++
                            >= lowerer->syntax->match_arm_count
                        || !sol_ir_append_arm_id(lowerer, arm)) return false;
                    arm = lowerer->syntax->match_arms[arm].next;
                }
                break;
            }
            case SOL_EXPR_BLOCK: {
                output->kind = SOL_IR_EXPR_BLOCK;
                output->as.block.statements.offset = lowerer->ir->statement_id_count;
                output->as.block.cleanup.offset = lowerer->ir->cleanup_local_count;
                SolStatementId statement = source->as.block.first_statement;
                while (statement != SOL_AST_NONE) {
                    if (statement >= lowerer->syntax->statement_count
                        || output->as.block.statements.count++
                            >= lowerer->syntax->statement_count
                        || !sol_ir_append_statement_id(lowerer, statement)) {
                        return false;
                    }
                    if (lowerer->syntax->statements[statement].kind
                            == SOL_STATEMENT_LET
                        || lowerer->syntax->statements[statement].kind
                            == SOL_STATEMENT_VAR) {
                        SolIrLocalId local = lowerer->binding_locals[statement];
                        if (local == SOL_IR_NONE
                            || !sol_ir_append_cleanup_local(lowerer, local)) return false;
                        ++output->as.block.cleanup.count;
                    }
                    statement = lowerer->syntax->statements[statement].next;
                }
                break;
            }
            case SOL_EXPR_TRY: {
                output->kind = SOL_IR_EXPR_TRY;
                output->as.try_expr.call = source->as.try_expr.call;
                output->as.try_expr.arms.offset = lowerer->ir->arm_id_count;
                output->as.try_expr.success = SOL_IR_NONE;
                SolMatchArmId arm = source->as.try_expr.first_arm;
                while (arm != SOL_AST_NONE) {
                    if (arm >= lowerer->syntax->match_arm_count
                        || output->as.try_expr.arms.count++
                            >= lowerer->syntax->match_arm_count
                        || !sol_ir_append_arm_id(lowerer, arm)) return false;
                    SolPatternId pattern = lowerer->syntax->match_arms[arm].pattern;
                    if (pattern < lowerer->types->pattern_result_count
                        && lowerer->types->pattern_results[pattern]) {
                        if (output->as.try_expr.success != SOL_IR_NONE) return false;
                        output->as.try_expr.success = arm;
                    }
                    arm = lowerer->syntax->match_arms[arm].next;
                }
                break;
            }
            case SOL_EXPR_RESULT: output->kind = SOL_IR_EXPR_RESULT; break;
            case SOL_EXPR_OLD: {
                SolSnapshotId snapshot = lowerer->contracts->expression_snapshots[id];
                if (snapshot >= lowerer->contracts->snapshot_count) return false;
                output->kind = SOL_IR_EXPR_SNAPSHOT_READ;
                output->as.snapshot = snapshot;
                break;
            }
            case SOL_EXPR_COLLECTION:
                output->kind = SOL_IR_EXPR_COLLECTION;
                output->as.collection.is_map = source->as.collection.is_map;
                output->as.collection.operands = sol_ir_positional_arguments(
                    lowerer, source->as.collection.first_element);
                break;
            case SOL_EXPR_ITERATION:
                /* The pattern and what it binds are lowered with the other
                   patterns, in sol_ir_lower_statements_arms. */
                output->kind = SOL_IR_EXPR_ITERATION;
                output->as.iteration.kind = source->as.iteration.kind;
                output->as.iteration.source = source->as.iteration.source;
                output->as.iteration.range_end
                    = source->as.iteration.range_end == SOL_AST_NONE
                        ? SOL_IR_NONE : source->as.iteration.range_end;
                output->as.iteration.pattern = SOL_IR_NONE;
                output->as.iteration.body = source->as.iteration.body;
                break;
            case SOL_EXPR_ERROR: return false;
        }
        if (output->kind != SOL_IR_EXPR_COMPILE_TIME_HEAD && output->type == SOL_IR_NONE) {
            sol_diagnostics_add(lowerer->diagnostics, "SOL-INTERNAL-006",
                SOL_SEVERITY_ERROR, source->span,
                "expression %zu has no exact IR type (frontend kind %d)",
                id, (int)frontend_type.kind);
            return false;
        }
    }
    return !lowerer->failed;
}

static bool sol_ir_lower_pattern(
    SolIrLowerer *lowerer, SolPatternId source_id, SolIrPatternId *result
) {
    if (source_id >= lowerer->syntax->pattern_count
        || lowerer->pattern_states[source_id] != 0) return false;
    lowerer->pattern_states[source_id] = 1;
    const SolPattern *source = &lowerer->syntax->patterns[source_id];
    SolIrPattern *pattern = &lowerer->ir->patterns[source_id];
    /* An error pattern that names a whole error type matches every error of
       that type: its type is the test, the pattern itself a wildcard. */
    bool type_test = source_id < lowerer->types->pattern_type_test_count
        && lowerer->types->pattern_type_tests[source_id];
    switch (source->kind) {
        case SOL_PATTERN_WILDCARD: pattern->kind = SOL_IR_PATTERN_WILDCARD; break;
        case SOL_PATTERN_BOOL: pattern->kind = SOL_IR_PATTERN_BOOL; break;
        case SOL_PATTERN_BINDING: pattern->kind = SOL_IR_PATTERN_BINDING; break;
        case SOL_PATTERN_VARIANT:
            pattern->kind = type_test ? SOL_IR_PATTERN_WILDCARD : SOL_IR_PATTERN_VARIANT;
            break;
        case SOL_PATTERN_RECORD: pattern->kind = SOL_IR_PATTERN_RECORD; break;
        case SOL_PATTERN_TUPLE: pattern->kind = SOL_IR_PATTERN_TUPLE; break;
        case SOL_PATTERN_INTEGER: pattern->kind = SOL_IR_PATTERN_INTEGER; break;
        case SOL_PATTERN_TEXT: pattern->kind = SOL_IR_PATTERN_TEXT; break;
        default: return false;
    }
    pattern->type = sol_ir_type(lowerer, lowerer->types->pattern_types[source_id]);
    pattern->span = source->span;
    pattern->variant = SOL_IR_NONE;
    pattern->definition = SOL_IR_NONE;
    pattern->binding = SOL_IR_NONE;
    pattern->children.offset = lowerer->ir->pattern_child_count;
    if (pattern->type == SOL_IR_NONE || !sol_ir_span_valid(lowerer->source, source->span)
        || (int)source->kind < SOL_PATTERN_WILDCARD
        || source->kind > SOL_PATTERN_TEXT) return false;

    size_t child_count = 0;
    SolPatternBindingId child = source->first_binding;
    while (child != SOL_AST_NONE) {
        if (child >= lowerer->syntax->pattern_binding_count
            || child_count++ >= lowerer->syntax->pattern_binding_count) return false;
        child = lowerer->syntax->pattern_bindings[child].next;
    }
    bool aggregate = source->kind == SOL_PATTERN_VARIANT
        || source->kind == SOL_PATTERN_RECORD || source->kind == SOL_PATTERN_TUPLE;
    if (!aggregate && child_count != 0) return false;
    SolIrPatternChild *edges = NULL;
    if (!sol_ir_grow((void **)&lowerer->ir->pattern_children,
        &lowerer->ir->pattern_child_count, &lowerer->pattern_child_capacity,
        child_count, sizeof(*edges), (void **)&edges)) return false;
    pattern->children.count = child_count;

    const SolIrType *type = &lowerer->ir->types[pattern->type];
    if (source->kind == SOL_PATTERN_BINDING) {
        pattern->binding = lowerer->pattern_locals[source_id];
        if (pattern->binding == SOL_IR_NONE) return false;
    } else if (source->kind == SOL_PATTERN_BOOL) {
        if (type->kind != SOL_IR_TYPE_BOOL) return false;
        pattern->boolean = source->bool_value;
    } else if (source->kind == SOL_PATTERN_INTEGER) {
        if (type->kind != SOL_IR_TYPE_INT64 || !sol_integer_pattern_value(
            lowerer->source, source->span, &pattern->integer)) return false;
    } else if (source->kind == SOL_PATTERN_TEXT) {
        if (type->kind != SOL_IR_TYPE_TEXT
            || !sol_ir_decode_string(lowerer, source->span, &pattern->text)) return false;
    } else if (source->kind == SOL_PATTERN_VARIANT && type_test) {
        if (child_count != 0) return false;
    } else if (source->kind == SOL_PATTERN_VARIANT) {
        pattern->variant = lowerer->types->pattern_variant_resolutions[source_id];
        if (pattern->variant >= lowerer->ir->variant_count
            || type->kind != SOL_IR_TYPE_NOMINAL
            || lowerer->ir->variants[pattern->variant].owner != type->definition
            || lowerer->ir->variants[pattern->variant].fields.count != child_count) {
            return false;
        }
    } else if (source->kind == SOL_PATTERN_RECORD) {
        if (type->kind != SOL_IR_TYPE_NOMINAL
            || type->definition >= lowerer->ir->definition_count
            || lowerer->ir->definitions[type->definition].kind
                != SOL_IR_DEFINITION_RECORD) return false;
        pattern->definition = type->definition;
    } else if (source->kind == SOL_PATTERN_TUPLE) {
        if (type->kind != SOL_IR_TYPE_TUPLE
            || type->argument_count != child_count) return false;
    }

    child = source->first_binding;
    for (size_t index = 0; index < child_count; ++index) {
        const SolPatternBinding *source_edge
            = &lowerer->syntax->pattern_bindings[child];
        size_t edge_index = pattern->children.offset + index;
        lowerer->ir->pattern_children[edge_index].field = SOL_IR_NONE;
        lowerer->ir->pattern_children[edge_index].ordinal = SOL_IR_NONE;
        if (source->kind == SOL_PATTERN_RECORD) {
            lowerer->ir->pattern_children[edge_index].field
                = lowerer->types->pattern_field_resolutions[child];
            if (lowerer->ir->pattern_children[edge_index].field
                    >= lowerer->ir->field_count
                || lowerer->ir->fields[
                    lowerer->ir->pattern_children[edge_index].field].owner
                    != pattern->definition) return false;
            for (size_t previous = 0; previous < index; ++previous) {
                if (lowerer->ir->pattern_children[
                        pattern->children.offset + previous].field
                    == lowerer->ir->pattern_children[edge_index].field) return false;
            }
        } else if (source->kind == SOL_PATTERN_TUPLE) {
            lowerer->ir->pattern_children[edge_index].ordinal
                = lowerer->types->pattern_tuple_ordinals[child];
            if (lowerer->ir->pattern_children[edge_index].ordinal != index) return false;
        } else if (source->kind == SOL_PATTERN_VARIANT) {
            lowerer->ir->pattern_children[edge_index].ordinal = index;
        }
        SolIrPatternId child_pattern = SOL_IR_NONE;
        if (!sol_ir_lower_pattern(lowerer, source_edge->pattern,
                &child_pattern)) return false;
        lowerer->ir->pattern_children[edge_index].pattern = child_pattern;
        child = source_edge->next;
    }
    lowerer->pattern_states[source_id] = 2;
    *result = source_id;
    return true;
}

static bool sol_ir_collect_pattern_bindings(
    SolIrLowerer *lowerer, SolIrPatternId id, SolIrArm *arm, size_t depth
) {
    if (id >= lowerer->ir->pattern_count || depth >= 64) return false;
    const SolIrPattern *pattern = &lowerer->ir->patterns[id];
    if (pattern->kind == SOL_IR_PATTERN_BINDING) {
        if (!sol_ir_append_root(lowerer, pattern->binding)
            || !sol_ir_append_cleanup_local(lowerer, pattern->binding)) return false;
        ++arm->bindings.count;
        ++arm->cleanup.count;
    }
    for (size_t index = 0; index < pattern->children.count; ++index) {
        if (!sol_ir_collect_pattern_bindings(lowerer,
            lowerer->ir->pattern_children[pattern->children.offset + index].pattern,
            arm, depth + 1)) return false;
    }
    return true;
}

static bool sol_ir_lower_statements_arms(SolIrLowerer *lowerer) {
    size_t statement_count = lowerer->syntax->statement_count;
    size_t arm_count = lowerer->syntax->match_arm_count;
    if (statement_count != 0) {
        lowerer->ir->statements = sol_ir_allocate(statement_count,
            sizeof(*lowerer->ir->statements), true);
        if (lowerer->ir->statements == NULL) return false;
    }
    if (arm_count != 0) {
        lowerer->ir->arms = sol_ir_allocate(arm_count, sizeof(*lowerer->ir->arms), true);
        if (lowerer->ir->arms == NULL) return false;
    }
    if (lowerer->syntax->pattern_count != 0) {
        lowerer->ir->patterns = sol_ir_allocate(lowerer->syntax->pattern_count,
            sizeof(*lowerer->ir->patterns), true);
        if (lowerer->ir->patterns == NULL) return false;
    }
    lowerer->ir->statement_count = statement_count;
    lowerer->ir->arm_count = arm_count;
    lowerer->ir->pattern_count = lowerer->syntax->pattern_count;
    for (size_t index = 0; index < statement_count; ++index) {
        const SolStatement *source = &lowerer->syntax->statements[index];
        SolIrStatement *output = &lowerer->ir->statements[index];
        output->span = source->span;
        output->local = SOL_IR_NONE;
        output->target = SOL_IR_NONE;
        output->expression = SOL_IR_NONE;
        output->condition = SOL_IR_NONE;
        output->operator_kind = SOL_TOKEN_EOF;
        if (source->kind == SOL_STATEMENT_LET || source->kind == SOL_STATEMENT_VAR) {
            output->kind = SOL_IR_STATEMENT_LET;
            output->expression = source->as.let_statement.value;
            output->local = lowerer->binding_locals[index];
            if (output->local == SOL_IR_NONE) return false;
        } else if (source->kind == SOL_STATEMENT_ASSIGNMENT) {
            output->kind = SOL_IR_STATEMENT_ASSIGNMENT;
            output->target = source->as.assignment.target;
            output->expression = source->as.assignment.value;
            output->operator_kind = source->as.assignment.operator_kind;
        } else if (source->kind == SOL_STATEMENT_LOOP
            || source->kind == SOL_STATEMENT_WHILE) {
            output->kind = source->kind == SOL_STATEMENT_LOOP
                ? SOL_IR_STATEMENT_LOOP : SOL_IR_STATEMENT_WHILE;
            output->expression = source->as.loop_statement.body;
            output->condition = source->as.loop_statement.condition;
        } else if (source->kind == SOL_STATEMENT_BREAK
            || source->kind == SOL_STATEMENT_CONTINUE) {
            output->kind = source->kind == SOL_STATEMENT_BREAK
                ? SOL_IR_STATEMENT_BREAK : SOL_IR_STATEMENT_CONTINUE;
        } else if (source->kind == SOL_STATEMENT_PANIC) {
            output->kind = SOL_IR_STATEMENT_PANIC;
            output->expression = source->as.panic_statement.message;
        } else if (source->kind == SOL_STATEMENT_FAIL) {
            output->kind = SOL_IR_STATEMENT_FAIL;
            output->expression = source->as.fail_statement.error;
        } else if (source->kind == SOL_STATEMENT_UNREACHABLE) {
            output->kind = SOL_IR_STATEMENT_UNREACHABLE;
        } else if (source->kind == SOL_STATEMENT_REQUIRE) {
            output->kind = SOL_IR_STATEMENT_REQUIRE;
            output->condition = source->as.require_statement.condition;
            output->expression = source->as.require_statement.fallback_block;
        } else if (source->kind == SOL_STATEMENT_FOR) {
            output->kind = SOL_IR_STATEMENT_FOR;
            output->expression = source->as.expression;
        } else {
            output->kind = source->kind == SOL_STATEMENT_RETURN
                ? SOL_IR_STATEMENT_RETURN : SOL_IR_STATEMENT_EXPRESSION;
            output->expression = source->as.expression;
        }
    }
    for (size_t index = 0; index < arm_count; ++index) {
        const SolMatchArm *source = &lowerer->syntax->match_arms[index];
        SolIrArm *output = &lowerer->ir->arms[index];
        output->span = source->span;
        output->guard = source->guard == SOL_AST_NONE ? SOL_IR_NONE : source->guard;
        output->body = source->value;
        output->bindings.offset = lowerer->ir->root_count;
        output->cleanup.offset = lowerer->ir->cleanup_local_count;
        if (!sol_ir_lower_pattern(lowerer, source->pattern, &output->pattern)
            || !sol_ir_collect_pattern_bindings(lowerer, output->pattern,
                output, 0)) return false;
        for (size_t left = 0; left < output->cleanup.count / 2; ++left) {
            size_t right = output->cleanup.count - 1 - left;
            SolIrLocalId temporary = lowerer->ir->cleanup_locals[
                output->cleanup.offset + left];
            lowerer->ir->cleanup_locals[output->cleanup.offset + left]
                = lowerer->ir->cleanup_locals[output->cleanup.offset + right];
            lowerer->ir->cleanup_locals[output->cleanup.offset + right] = temporary;
        }
    }
    /* The pattern of a `for` loop or quantifier, and the names it binds. */
    for (size_t index = 0; index < lowerer->syntax->expression_count; ++index) {
        const SolExpr *source = &lowerer->syntax->expressions[index];
        if (source->kind != SOL_EXPR_ITERATION) continue;
        SolIrExpression *output = &lowerer->ir->expressions[index];
        SolIrArm bound = {
            .bindings = {lowerer->ir->root_count, 0},
            .cleanup = {lowerer->ir->cleanup_local_count, 0},
        };
        if (!sol_ir_lower_pattern(lowerer, source->as.iteration.pattern,
                &output->as.iteration.pattern)
            || !sol_ir_collect_pattern_bindings(lowerer, output->as.iteration.pattern,
                &bound, 0)) return false;
        /* Released in the reverse of the order they were bound in. */
        for (size_t left = 0; left < bound.cleanup.count / 2; ++left) {
            size_t right = bound.cleanup.count - 1 - left;
            SolIrLocalId temporary = lowerer->ir->cleanup_locals[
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
        SolPatternId pattern = lowerer->syntax->contract_conditions[index].pattern;
        SolIrPatternId lowered = SOL_IR_NONE;
        if (pattern != SOL_AST_NONE
            && !sol_ir_lower_pattern(lowerer, pattern, &lowered)) return false;
    }
    for (size_t index = 0; index < lowerer->ir->pattern_count; ++index) {
        if (lowerer->pattern_states[index] != 2) return false;
    }
    return true;
}

/* The callable whose own clause an obligation is, or SOL_IR_NONE for a type's. */
static SolIrCallableId sol_ir_obligation_callable(const SolIr *ir,
    const SolIrObligation *obligation) {
    if (obligation->owner_kind == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER
        || obligation->owner_kind == SOL_CONTRACT_OWNER_TRAIT_METHOD) return obligation->owner;
    if (obligation->owner_kind == SOL_CONTRACT_OWNER_ITEM
        && obligation->owner < ir->definition_count) {
        return ir->definitions[obligation->owner].callable;
    }
    return SOL_IR_NONE;
}

/* Every callable's obligations in checking order: an implementation method's
   trait method's clauses, or an operation's interface operation's clauses,
   then its own. */
static bool sol_ir_list_contracts(SolIrLowerer *lowerer) {
    SolIr *ir = lowerer->ir;
    size_t capacity = 0;
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        SolIrCallableId owner = sol_ir_obligation_callable(ir, &ir->obligations[index]);
        if (owner == SOL_IR_NONE) continue;
        ++capacity;
        for (size_t callable = 0; callable < ir->callable_count; ++callable) {
            if (ir->callables[callable].requirement == owner) ++capacity;
        }
    }
    if (capacity == 0) return true;
    ir->obligation_ids = sol_ir_allocate(capacity, sizeof(*ir->obligation_ids), false);
    if (ir->obligation_ids == NULL) return false;
    for (size_t callable = 0; callable < ir->callable_count; ++callable) {
        SolIrCallable *entry = &ir->callables[callable];
        entry->contracts.offset = ir->obligation_id_count;
        SolIrCallableId owners[2] = {entry->requirement, callable};
        for (size_t pass = 0; pass < 2; ++pass) {
            if (owners[pass] == SOL_IR_NONE) continue;
            for (size_t index = 0; index < ir->obligation_count; ++index) {
                if (sol_ir_obligation_callable(ir, &ir->obligations[index]) != owners[pass]) {
                    continue;
                }
                ir->obligation_ids[ir->obligation_id_count++] = index;
            }
        }
        entry->contracts.count = ir->obligation_id_count - entry->contracts.offset;
    }
    return true;
}

static bool sol_ir_lower_contracts(SolIrLowerer *lowerer) {
    size_t obligation_count = lowerer->contracts->obligation_count;
    size_t snapshot_count = lowerer->contracts->snapshot_count;
    size_t loop_obligation_count = lowerer->contracts->loop_obligation_count;
    if (obligation_count != 0) {
        lowerer->ir->obligations = sol_ir_allocate(obligation_count,
            sizeof(*lowerer->ir->obligations), true);
        if (lowerer->ir->obligations == NULL) return false;
    }
    if (snapshot_count != 0) {
        lowerer->ir->snapshots = sol_ir_allocate(snapshot_count,
            sizeof(*lowerer->ir->snapshots), true);
        if (lowerer->ir->snapshots == NULL) return false;
    }
    if (loop_obligation_count != 0) {
        lowerer->ir->loop_obligations = sol_ir_allocate(loop_obligation_count,
            sizeof(*lowerer->ir->loop_obligations), true);
        if (lowerer->ir->loop_obligations == NULL) return false;
    }
    lowerer->ir->obligation_count = obligation_count;
    lowerer->ir->snapshot_count = snapshot_count;
    lowerer->ir->loop_obligation_count = loop_obligation_count;
    for (size_t index = 0; index < obligation_count; ++index) {
        const SolObligation *source = &lowerer->contracts->obligations[index];
        SolIrObligation *output = &lowerer->ir->obligations[index];
        bool fails = source->kind == SOL_CONTRACT_FAILS;
        /* A line that names an error: a `fails` guard, or the predicate of a
           refined type with the error `try Type(value)` fails with. */
        bool guard = source->error != SOL_AST_NONE
            && (fails || source->owner_kind == SOL_CONTRACT_OWNER_TYPE);
        if (source->id != (SolObligationId)index
            || (source->predicate >= lowerer->syntax->expression_count
                && !(fails && !guard && source->predicate == SOL_AST_NONE))
            || (guard ? source->error >= lowerer->syntax->expression_count
                : source->error != SOL_AST_NONE)
            || (fails && !guard ? source->pattern >= lowerer->ir->pattern_count
                : source->pattern != SOL_AST_NONE)
            || source->first_snapshot > snapshot_count
            || source->snapshot_count > snapshot_count - source->first_snapshot) return false;
        output->id = source->id;
        output->owner_kind = source->owner_kind;
        output->owner = source->owner;
        if (source->owner_kind == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER) {
            if (source->owner >= lowerer->syntax->capability_member_count) return false;
            output->owner = lowerer->member_callables[source->owner];
        } else if (source->owner_kind == SOL_CONTRACT_OWNER_TRAIT_METHOD) {
            if (source->owner >= lowerer->syntax->trait_method_count) return false;
            output->owner = lowerer->method_callables[source->owner];
        } else if (source->owner_kind != SOL_CONTRACT_OWNER_ITEM
            && source->owner_kind != SOL_CONTRACT_OWNER_TYPE) {
            return false;
        }
        output->kind = source->kind;
        output->predicate = source->predicate == SOL_AST_NONE
            ? SOL_IR_NONE : source->predicate;
        output->pattern = fails && !guard ? source->pattern : SOL_IR_NONE;
        output->error = guard ? source->error : SOL_IR_NONE;
        output->span = source->span;
        output->result_available = source->result.available;
        output->result_type = source->result.available
            ? sol_ir_type(lowerer, source->result.type) : SOL_IR_NONE;
        output->snapshots = (SolIrSlice){
            .offset = source->first_snapshot,
            .count = source->snapshot_count,
        };
    }
    for (size_t index = 0; index < snapshot_count; ++index) {
        const SolSnapshot *source = &lowerer->contracts->snapshots[index];
        SolIrSnapshot *output = &lowerer->ir->snapshots[index];
        if (source->id != index || source->old_expression >= lowerer->syntax->expression_count
            || source->operand >= lowerer->syntax->expression_count
            || source->obligation >= obligation_count) return false;
        output->id = source->id;
        output->obligation = source->obligation;
        output->read = source->old_expression;
        output->operand = source->operand;
        output->type = sol_ir_type(lowerer, source->type);
        if (output->type == SOL_IR_NONE) return false;
    }
    for (size_t index = 0; index < loop_obligation_count; ++index) {
        const SolLoopObligation *source
            = &lowerer->contracts->loop_obligations[index];
        SolIrLoopObligation *output = &lowerer->ir->loop_obligations[index];
        if (source->id != index || source->loop_statement >= lowerer->ir->statement_count
            || source->expression >= lowerer->ir->expression_count) return false;
        SolIrCallableId callable = source->owner_member != SOL_AST_NONE
            ? source->owner_member < lowerer->syntax->capability_member_count
                ? lowerer->member_callables[source->owner_member] : SOL_IR_NONE
            : source->owner_trait_method != SOL_AST_NONE
                ? source->owner_trait_method < lowerer->syntax->trait_method_count
                    ? lowerer->method_callables[source->owner_trait_method] : SOL_IR_NONE
                : source->owner < lowerer->syntax->item_count
                    ? lowerer->definition_callables[source->owner] : SOL_IR_NONE;
        if (callable == SOL_IR_NONE || callable >= lowerer->ir->callable_count) return false;
        SolIrStatement *loop = &lowerer->ir->statements[source->loop_statement];
        if (loop->kind != SOL_IR_STATEMENT_LOOP
            && loop->kind != SOL_IR_STATEMENT_WHILE) return false;
        if (loop->loop_obligations.count == 0) {
            loop->loop_obligations.offset = index;
        } else if (loop->loop_obligations.offset + loop->loop_obligations.count
            != index) {
            return false;
        }
        ++loop->loop_obligations.count;
        *output = (SolIrLoopObligation){
            .id = source->id,
            .kind = source->kind,
            .loop_statement = source->loop_statement,
            .callable = callable,
            .expression = source->expression,
            .expression_type = sol_ir_type(lowerer, source->expression_type),
            .span = source->span,
        };
        if (output->expression_type == SOL_IR_NONE) return false;
    }
    return !lowerer->failed && sol_ir_list_contracts(lowerer);
}

static bool sol_ir_lower_files(SolIrLowerer *lowerer) {
    size_t count = lowerer->file_count == 0 ? 1 : lowerer->file_count;
    lowerer->ir->files = sol_ir_allocate(count, sizeof(*lowerer->ir->files), true);
    if (lowerer->ir->files == NULL) return false;
    lowerer->ir->file_count = count;
    if (lowerer->file_count == 0) {
        const char *path = lowerer->source->path == NULL ? "<unknown>" : lowerer->source->path;
        lowerer->ir->files[0].path = sol_ir_copy_text(path, strlen(path));
        lowerer->ir->files[0].aggregate_end = lowerer->source->length;
        return lowerer->ir->files[0].path != NULL;
    }
    size_t previous = 0;
    for (size_t index = 0; index < count; ++index) {
        const SolPackageFile *source = &lowerer->files[index];
        if (source->path == NULL || source->aggregate_start < previous
            || source->aggregate_start > source->aggregate_end
            || source->aggregate_end > lowerer->source->length) return false;
        lowerer->ir->files[index].path = sol_ir_copy_text(source->path, strlen(source->path));
        lowerer->ir->files[index].aggregate_start = source->aggregate_start;
        lowerer->ir->files[index].aggregate_end = source->aggregate_end;
        if (lowerer->ir->files[index].path == NULL) return false;
        previous = source->aggregate_end;
    }
    return true;
}

/* A capability of type `actual` is accepted where one of type `expected` is
   expected: the same capability, or one that implements it. */
bool sol_ir_capability_accepts(const SolIr *ir, SolIrDefinitionId expected,
    SolIrDefinitionId actual) {
    return expected == actual
        || (actual < ir->definition_count
            && ir->definitions[actual].kind == SOL_IR_DEFINITION_CAPABILITY
            && ir->definitions[actual].implementation_trait == expected);
}

SolIrDefinitionId sol_ir_prelude_definition(const SolIr *ir, const char *name) {
    if (ir == NULL || name == NULL
        || ir->prelude_definition_count > ir->definition_count) return SOL_IR_NONE;
    for (size_t index = ir->definition_count - ir->prelude_definition_count;
        index < ir->definition_count; ++index) {
        const SolIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != SOL_IR_DEFINITION_TEST && definition->name != NULL
            && strcmp(definition->name, name) == 0) return index;
    }
    return SOL_IR_NONE;
}

bool sol_ir_prelude_option(const SolIr *ir, SolIrOption *option) {
    if (option == NULL) return false;
    *option = (SolIrOption){SOL_IR_NONE, SOL_IR_NONE, SOL_IR_NONE};
    SolIrDefinitionId id = sol_ir_prelude_definition(ir, "Option");
    if (id == SOL_IR_NONE) return false;
    const SolIrDefinition *definition = &ir->definitions[id];
    if (definition->kind != SOL_IR_DEFINITION_ENUM
        || definition->generic_parameters.count != 1
        || definition->variants.offset > ir->variant_count
        || definition->variants.count > ir->variant_count - definition->variants.offset) {
        return false;
    }
    for (size_t index = 0; index < definition->variants.count; ++index) {
        SolIrVariantId variant = definition->variants.offset + index;
        const SolIrVariant *entry = &ir->variants[variant];
        if (entry->name == NULL) return false;
        if (strcmp(entry->name, "none") == 0 && entry->fields.count == 0) {
            option->none = variant;
        } else if (strcmp(entry->name, "some") == 0 && entry->fields.count == 1) {
            option->some = variant;
        }
    }
    if (option->none == SOL_IR_NONE || option->some == SOL_IR_NONE) return false;
    option->definition = id;
    return true;
}

bool sol_ir_type_option_payload(const SolIr *ir, SolIrTypeId type, SolIrTypeId *payload) {
    SolIrOption option;
    if (ir == NULL || type >= ir->type_count || !sol_ir_prelude_option(ir, &option)) {
        return false;
    }
    const SolIrType *entry = &ir->types[type];
    if (entry->kind != SOL_IR_TYPE_NOMINAL || entry->definition != option.definition
        || entry->argument_count != 1 || entry->argument_offset >= ir->type_id_count) {
        return false;
    }
    if (payload != NULL) *payload = ir->type_ids[entry->argument_offset];
    return true;
}

static bool sol_ir_type_collection(const SolIr *ir, SolIrTypeId type,
    SolIntrinsic intrinsic, size_t arity) {
    if (ir == NULL || type >= ir->type_count) return false;
    const SolIrType *entry = &ir->types[type];
    return entry->kind == SOL_IR_TYPE_NOMINAL && entry->definition < ir->definition_count
        && ir->definitions[entry->definition].intrinsic == intrinsic
        && entry->argument_count == arity
        && entry->argument_offset <= ir->type_id_count
        && arity <= ir->type_id_count - entry->argument_offset;
}

bool sol_ir_type_list_element(const SolIr *ir, SolIrTypeId type, SolIrTypeId *element) {
    if (!sol_ir_type_collection(ir, type, SOL_INTRINSIC_LIST, 1)) return false;
    if (element != NULL) *element = ir->type_ids[ir->types[type].argument_offset];
    return true;
}

bool sol_ir_type_map_entry(const SolIr *ir, SolIrTypeId type, SolIrTypeId *key,
    SolIrTypeId *value) {
    if (!sol_ir_type_collection(ir, type, SOL_INTRINSIC_MAP, 2)) return false;
    if (key != NULL) *key = ir->type_ids[ir->types[type].argument_offset];
    if (value != NULL) *value = ir->type_ids[ir->types[type].argument_offset + 1];
    return true;
}

bool sol_ir_lower_scoped(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    const SolEffectTable *effects,
    const SolContractTable *contracts,
    const SolPackageFile *files,
    size_t file_count,
    SolIr *ir,
    SolDiagnostics *diagnostics
) {
    if (source == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL || contracts == NULL || ir == NULL || diagnostics == NULL
        || (file_count != 0 && files == NULL)) {
        return sol_ir_error(diagnostics, "null compiler input passed to IR lowering");
    }
    if (!sol_ir_empty(ir)) return sol_ir_error(diagnostics, "IR lowering output must be empty");
    SolIr lowered;
    sol_ir_init(&lowered);
    SolIrLowerer lowerer = {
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
    bool valid = sol_ir_frontend_shape_valid(&lowerer);
    if (valid) {
        const char *path = source->path == NULL ? "<unknown>" : source->path;
        lowered.source_path = sol_ir_copy_text(path, strlen(path));
        lowered.source_bytes = sol_ir_copy_text(source->text, source->length);
        lowered.source_length = source->length;
        lowered.prelude_definition_count = syntax->prelude_item_count;
        valid = lowered.source_path != NULL && lowered.source_bytes != NULL;
    }
    if (valid && !sol_ir_allocate_maps(&lowerer)) valid = sol_ir_error(diagnostics, "IR map lowering failed");
    if (valid && !sol_ir_lower_generic_metadata(&lowerer)) valid = sol_ir_error(diagnostics, "IR generic metadata lowering failed");
    if (valid && !sol_ir_lower_locals(&lowerer)) valid = sol_ir_error(diagnostics, "IR local lowering failed");
    if (valid && !sol_ir_lower_fields_variants(&lowerer)) valid = sol_ir_error(diagnostics, "IR member lowering failed");
    if (valid && !sol_ir_lower_declarations(&lowerer)) valid = sol_ir_error(diagnostics, "IR declaration lowering failed");
    if (valid && !sol_ir_lower_expressions(&lowerer)) valid = sol_ir_error(diagnostics, "IR expression lowering failed");
    if (valid && !sol_ir_lower_statements_arms(&lowerer)) valid = sol_ir_error(diagnostics, "IR control-flow lowering failed");
    if (valid && !sol_ir_lower_contracts(&lowerer)) valid = sol_ir_error(diagnostics, "IR contract lowering failed");
    if (valid && !sol_ir_lower_files(&lowerer)) valid = sol_ir_error(diagnostics, "IR source-file lowering failed");
    if (valid && !lowerer.failed) {
        /* Pattern tests implicitly produce Bool, so intern that type only
           after all source types have received their stable IDs. */
        for (size_t i = 0; i < lowered.expression_count; ++i) {
            const SolIrExpression *expression = &lowered.expressions[i];
            if ((expression->kind == SOL_IR_EXPR_MATCH
                    && expression->as.match_expr.arms.count != 0)
                || (expression->kind == SOL_IR_EXPR_TRY
                    && expression->as.try_expr.arms.count != 0)) {
                if (sol_ir_type(&lowerer, (SolType){.kind = SOL_TYPE_BOOL})
                    == SOL_IR_NONE) valid = false;
                break;
            }
        }
    }
    if (valid && !lowerer.failed) valid = sol_ir_analyze_ownership(&lowered, diagnostics);
    if (valid && !lowerer.failed) valid = sol_ir_check_recursion(&lowered, diagnostics);
    sol_ir_free_maps(&lowerer);
    if (!valid || lowerer.failed) {
        if (!sol_diagnostics_has_errors(diagnostics)) {
            sol_ir_error(diagnostics, "invalid frontend metadata or allocation failure in IR lowering");
        }
        sol_ir_free(&lowered);
        return false;
    }
    *ir = lowered;
    return true;
}

bool sol_ir_lower(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    const SolEffectTable *effects,
    const SolContractTable *contracts,
    SolIr *ir,
    SolDiagnostics *diagnostics
) {
    return sol_ir_lower_scoped(source, syntax, hir, types, effects, contracts,
        NULL, 0, ir, diagnostics);
}
