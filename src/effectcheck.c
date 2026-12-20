#include "bone/effectcheck.h"
#include "bone/contract.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef enum {
    BONE_EFFECT_WALK_GRAPH,
    BONE_EFFECT_WALK_INFER,
    BONE_EFFECT_WALK_VALIDATE,
    BONE_EFFECT_WALK_RECORD,
} BoneEffectWalkMode;

typedef struct {
    BoneDefId from;
    BoneDefId to;
    size_t next_outgoing;
    size_t next_incoming;
} BoneEffectEdge;

typedef struct {
    BoneExprId expression;
    bool exiting;
} BoneEffectExpressionEntry;

typedef struct {
    size_t node;
    bool exiting;
} BoneEffectProvenanceEntry;

typedef struct {
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    const BoneTypeTable *types;
    BoneEffectTable *effects;
    BoneDiagnostics *diagnostics;
    /* Per expression, the walk that last visited it; a walk starts with
       ++walk. */
    size_t *visited;
    size_t walk;
    unsigned char *reported_substitutions;
    BoneEffectEdge *edges;
    size_t *first_outgoing;
    size_t *first_incoming;
    size_t edge_count;
    size_t edge_capacity;
    BoneDefId current_function;
    BoneCapabilityMemberId current_member;
    BoneTraitMethodId current_trait_method;
    BoneEffectWalkMode mode;
    size_t depth;
    bool depth_reported;
    bool allocation_failed;
} BoneEffectChecker;

void bone_effect_table_init(BoneEffectTable *table) {
    memset(table, 0, sizeof(*table));
}

void bone_effect_table_free(BoneEffectTable *table) {
    for (size_t index = 0; index < table->function_count; ++index) {
        free(table->functions[index].atoms);
    }
    for (size_t index = 0; index < table->capability_member_count; ++index) {
        free(table->capability_members[index].atoms);
    }
    for (size_t index = 0; index < table->trait_method_count; ++index) {
        free(table->trait_methods[index].atoms);
    }
    free(table->functions);
    free(table->capability_members);
    free(table->trait_methods);
    free(table->call_instantiations);
    free(table->call_arguments);
    free(table->call_rows);
    memset(table, 0, sizeof(*table));
}

const BoneEffectCallInstantiation *bone_effect_call_instantiation(
    const BoneEffectTable *table,
    BoneExprId call
) {
    if (table == NULL
        || table->call_instantiation_count > table->call_instantiation_capacity
        || call >= table->call_instantiation_count
        || table->call_instantiations == NULL
        || table->call_instantiations[call].call == BONE_AST_NONE) return NULL;
    return &table->call_instantiations[call];
}

static bool bone_effect_call_slice(
    const BoneEffectTable *table,
    BoneExprId call,
    bool row,
    const BoneEffectAtom **atoms,
    size_t *count
) {
    if (atoms == NULL || count == NULL) return false;
    *atoms = NULL;
    *count = 0;
    const BoneEffectCallInstantiation *entry
        = bone_effect_call_instantiation(table, call);
    if (entry == NULL) return false;
    size_t offset = row ? entry->row_offset : entry->argument_offset;
    size_t length = row ? entry->row_count : entry->argument_count;
    size_t arena_count = row ? table->call_row_count : table->call_argument_count;
    size_t arena_capacity = row ? table->call_row_capacity : table->call_argument_capacity;
    const BoneEffectAtom *arena = row ? table->call_rows : table->call_arguments;
    if (arena_count > arena_capacity || offset > arena_count
        || length > arena_count - offset
        || ((arena_capacity != 0) != (arena != NULL))) return false;
    *atoms = length == 0 ? NULL : arena + offset;
    *count = length;
    return true;
}

bool bone_effect_call_arguments(
    const BoneEffectTable *table,
    BoneExprId call,
    const BoneEffectAtom **atoms,
    size_t *count
) {
    return bone_effect_call_slice(table, call, false, atoms, count);
}

bool bone_effect_call_row(
    const BoneEffectTable *table,
    BoneExprId call,
    const BoneEffectAtom **atoms,
    size_t *count
) {
    return bone_effect_call_slice(table, call, true, atoms, count);
}

static int bone_effect_path_next_byte(const BoneSource *source, BoneSpan span, size_t *cursor) {
    while (*cursor < span.end) {
        unsigned char byte = (unsigned char)source->text[*cursor];
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
            ++*cursor;
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '/') {
            *cursor += 2;
            while (*cursor < span.end
                && source->text[*cursor] != '\r'
                && source->text[*cursor] != '\n') {
                ++*cursor;
            }
            continue;
        }
        if (byte == '/' && *cursor + 1 < span.end && source->text[*cursor + 1] == '*') {
            *cursor += 2;
            size_t depth = 1;
            while (*cursor < span.end && depth != 0) {
                if (*cursor + 1 < span.end
                    && source->text[*cursor] == '/'
                    && source->text[*cursor + 1] == '*') {
                    ++depth;
                    *cursor += 2;
                } else if (*cursor + 1 < span.end
                    && source->text[*cursor] == '*'
                    && source->text[*cursor + 1] == '/') {
                    --depth;
                    *cursor += 2;
                } else {
                    ++*cursor;
                }
            }
            continue;
        }
        ++*cursor;
        return (int)byte;
    }
    return -1;
}

static bool bone_effect_span_equal(const BoneSource *source, BoneSpan left, BoneSpan right) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = bone_effect_path_next_byte(source, left, &left_cursor);
        int right_byte = bone_effect_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

/* Appends the path at span to text, as compactly as the checker compares it. */
static void bone_effect_append_path(
    const BoneSource *source, BoneSpan span, char *text, size_t size, size_t *length
) {
    size_t cursor = span.start;
    for (int byte = bone_effect_path_next_byte(source, span, &cursor); byte >= 0;
            byte = bone_effect_path_next_byte(source, span, &cursor)) {
        if (*length + 1 < size) text[(*length)++] = (char)byte;
    }
    text[*length] = '\0';
}

static void bone_effect_append_text(const char *part, char *text, size_t size, size_t *length) {
    for (; *part != '\0'; ++part) {
        if (*length + 1 < size) text[(*length)++] = *part;
    }
    text[*length] = '\0';
}

/* An effect as a row writes it: its name, and its authority in angle
   brackets. */
static void bone_effect_append_atom(
    const BoneSource *source, const BoneEffectAtom *atom, char *text, size_t size, size_t *length
) {
    bone_effect_append_path(source, atom->name, text, size, length);
    if (atom->argument_kind == BONE_EFFECT_ATOM_NO_ARGUMENT) return;
    bone_effect_append_text("<", text, size, length);
    bone_effect_append_path(source, atom->argument, text, size, length);
    bone_effect_append_text(">", text, size, length);
}

static bool bone_effect_span_text_equal(
    const BoneSource *source,
    BoneSpan span,
    const char *text
) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool bone_effect_authority_free_atom(
    const BoneEffectChecker *checker,
    const BoneEffect *effect
) {
    return !effect->has_argument
        && (bone_effect_span_text_equal(checker->source, effect->name, "panic")
            || bone_effect_span_text_equal(checker->source, effect->name, "diverge"));
}

static void bone_effect_error(
    BoneEffectChecker *checker,
    const char *code,
    BoneSpan span,
    const char *message
) {
    bone_diagnostics_add(
        checker->diagnostics,
        code,
        BONE_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static bool bone_effect_atom_equal(
    const BoneEffectChecker *checker,
    const BoneEffectAtom *left,
    const BoneEffectAtom *right
) {
    /* Two `fails<E>` atoms are the same effect when their error types are,
       wherever each was declared or inferred. */
    if (left->argument_kind == BONE_EFFECT_ATOM_ERROR
        || right->argument_kind == BONE_EFFECT_ATOM_ERROR) {
        return left->argument_kind == right->argument_kind
            && left->error.kind == right->error.kind
            && left->error.definition == right->error.definition;
    }
    if (left->argument_kind != right->argument_kind
        || !bone_effect_span_equal(checker->source, left->name, right->name)) {
        return false;
    }
    switch (left->argument_kind) {
        case BONE_EFFECT_ATOM_STATIC_PATH:
            return bone_effect_span_equal(checker->source, left->argument, right->argument);
        case BONE_EFFECT_ATOM_PARAMETER:
            return left->parameter == right->parameter;
        case BONE_EFFECT_ATOM_NO_ARGUMENT:
        case BONE_EFFECT_ATOM_SELF:
            return true;
        case BONE_EFFECT_ATOM_ERROR:
            break;
    }
    return false;
}

static bool bone_effect_row_append(
    BoneEffectChecker *checker,
    BoneEffectRow *row,
    BoneEffectAtom atom
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (bone_effect_atom_equal(checker, &row->atoms[index], &atom)) return true;
    }
    if (row->count == SIZE_MAX / sizeof(*row->atoms)) {
        checker->allocation_failed = true;
        return false;
    }
    if (!bone_resource_charge_arena(1)) {
        checker->allocation_failed = true;
        return false;
    }
    BoneEffectAtom *grown = realloc(row->atoms, (row->count + 1) * sizeof(*row->atoms));
    if (grown == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    row->atoms = grown;
    row->atoms[row->count++] = atom;
    return true;
}

static bool bone_effect_parameter_is_capability(
    BoneEffectChecker *checker,
    BoneParameterId parameter_id
) {
    const BoneParameter *parameter = &checker->syntax->parameters[parameter_id];
    BoneType type = checker->types->declared_types[parameter->type_id];
    return type.kind == BONE_TYPE_NOMINAL
        && type.definition < checker->syntax->item_count
        && checker->syntax->items[type.definition].kind == BONE_ITEM_CAPABILITY;
}

static BoneParameterId bone_effect_find_parameter(
    BoneEffectChecker *checker,
    BoneParameterId parameter_id,
    BoneSpan name
) {
    while (parameter_id != BONE_AST_NONE) {
        const BoneParameter *parameter = &checker->syntax->parameters[parameter_id];
        if (bone_effect_span_equal(checker->source, parameter->name, name)
            && bone_effect_parameter_is_capability(checker, parameter_id)) {
            return parameter_id;
        }
        parameter_id = parameter->next;
    }
    return BONE_AST_NONE;
}

static BoneEffectAtom bone_effect_normalize_atom(
    BoneEffectChecker *checker,
    const BoneEffect *effect,
    BoneParameterId first_parameter,
    bool member
) {
    BoneEffectAtom atom = {
        .name = effect->name,
        .argument = effect->argument,
        .span = effect->span,
        .argument_kind = BONE_EFFECT_ATOM_NO_ARGUMENT,
        .parameter = BONE_AST_NONE,
    };
    if (!effect->has_argument) return atom;
    if (member && bone_effect_span_text_equal(checker->source, effect->argument, "Self")) {
        atom.argument_kind = BONE_EFFECT_ATOM_SELF;
        return atom;
    }
    BoneParameterId parameter = bone_effect_find_parameter(
        checker,
        first_parameter,
        effect->argument
    );
    if (parameter != BONE_AST_NONE) {
        atom.argument_kind = BONE_EFFECT_ATOM_PARAMETER;
        atom.parameter = parameter;
    } else {
        atom.argument_kind = BONE_EFFECT_ATOM_STATIC_PATH;
    }
    return atom;
}

static bool bone_effect_syntax_equal(
    const BoneEffectChecker *checker,
    const BoneEffect *left,
    const BoneEffect *right
) {
    return left->is_pure == right->is_pure
        && left->has_argument == right->has_argument
        && bone_effect_span_equal(checker->source, left->name, right->name)
        && (!left->has_argument
            || bone_effect_span_equal(checker->source, left->argument, right->argument));
}

static void bone_effect_validate_and_normalize_row(
    BoneEffectChecker *checker,
    BoneEffectId first_effect,
    BoneSpan owner_span,
    BoneParameterId first_parameter,
    bool member,
    BoneEffectRow *row
) {
    BoneEffectId effect_id = first_effect;
    size_t count = 0;
    bool saw_pure = false;
    while (effect_id != BONE_AST_NONE) {
        ++count;
        const BoneEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->is_pure) saw_pure = true;
        if (effect->is_pure && effect->has_argument) {
            bone_effect_error(
                checker,
                "BONE-EFFECT-001",
                effect->span,
                "pure cannot have an effect argument"
            );
        }
        BoneEffectId previous = first_effect;
        while (previous != effect_id) {
            if (bone_effect_syntax_equal(
                checker,
                &checker->syntax->effects[previous],
                effect
            )) {
                bone_effect_error(
                    checker,
                    "BONE-EFFECT-001",
                    effect->span,
                    "duplicate effect in function row"
                );
                break;
            }
            previous = checker->syntax->effects[previous].next;
        }
        if (!effect->is_pure) {
            BoneEffectResolution resolution = checker->hir->effect_resolutions[effect_id];
            if (resolution.kind == BONE_EFFECT_RESOLUTION_PARAMETER) {
                if (effect->has_argument) {
                    bone_effect_error(
                        checker,
                        "BONE-EFFECT-008",
                        effect->span,
                        "an effect-row parameter cannot have an authority argument"
                    );
                }
                row->effect_parameter = resolution.target;
                effect_id = effect->next;
                continue;
            }
            if (effect->is_fails) {
                /* `fails<E>` needs no authority; the type checker has
                   resolved and validated E. */
                bone_effect_row_append(checker, row, (BoneEffectAtom){
                    .name = effect->name,
                    .argument = effect->argument,
                    .span = effect->span,
                    .argument_kind = BONE_EFFECT_ATOM_ERROR,
                    .parameter = BONE_AST_NONE,
                    .error = checker->types->declared_types[effect->error_type],
                });
                effect_id = effect->next;
                continue;
            }
            BoneEffectAtom atom = bone_effect_normalize_atom(
                checker,
                effect,
                first_parameter,
                member
            );
            if (!effect->has_argument && !bone_effect_authority_free_atom(checker, effect)) {
                bone_effect_error(
                    checker,
                    "BONE-EFFECT-010",
                    effect->span,
                    "effect requires an explicit lexical capability authority"
                );
            } else if (atom.argument_kind == BONE_EFFECT_ATOM_STATIC_PATH) {
                bone_effect_error(
                    checker,
                    "BONE-EFFECT-010",
                    effect->argument,
                    "static authority is unavailable; use a lexical capability parameter"
                );
            }
            bone_effect_row_append(checker, row, atom);
        }
        effect_id = effect->next;
    }
    if (saw_pure && count > 1) {
        bone_effect_error(
            checker,
            "BONE-EFFECT-001",
            owner_span,
            "pure cannot be combined with other effects"
        );
    }
}

static bool bone_effect_capability_origin(
    BoneEffectChecker *checker,
    BoneExprId expression_id,
    BoneProvenanceId *provenance_id
) {
    BoneProvenanceId origin = checker->types->expression_capability_origins[expression_id];
    BoneType type = checker->types->expressions[expression_id];
    if (type.kind != BONE_TYPE_NOMINAL
        || type.definition >= checker->syntax->item_count
        || checker->syntax->items[type.definition].kind != BONE_ITEM_CAPABILITY
        || origin == BONE_PROVENANCE_NONE) {
        return false;
    }
    *provenance_id = origin;
    return true;
}

static BoneExprId bone_effect_find_actual_argument(
    BoneEffectChecker *checker,
    BoneParameterId first_parameter,
    BoneParameterId required_parameter,
    BoneArgumentId argument_id
) {
    /* Argument i supplies parameter i. */
    BoneParameterId parameter_id = first_parameter;
    while (argument_id != BONE_AST_NONE && parameter_id != BONE_AST_NONE) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        if (parameter_id == required_parameter) return argument->value;
        argument_id = argument->next;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    return BONE_AST_NONE;
}

static bool bone_effect_instantiate_atom(
    BoneEffectChecker *checker,
    const BoneExpr *call,
    const BoneEffectAtom *required,
    BoneParameterId first_parameter,
    BoneProvenanceId receiver_provenance,
    BoneEffectAtom *instantiated,
    BoneProvenance *roots
) {
    *instantiated = *required;
    *roots = (BoneProvenance){0};
    if (required->argument_kind == BONE_EFFECT_ATOM_NO_ARGUMENT
        || required->argument_kind == BONE_EFFECT_ATOM_STATIC_PATH) {
        return true;
    }
    if (required->argument_kind == BONE_EFFECT_ATOM_SELF) {
        (void)bone_type_provenance(checker->types, receiver_provenance, roots);
        instantiated->argument_kind = BONE_EFFECT_ATOM_PARAMETER;
        return true;
    }
    BoneExprId actual = bone_effect_find_actual_argument(
        checker,
        first_parameter,
        required->parameter,
        call->as.call.first_argument
    );
    BoneProvenanceId caller_provenance = BONE_PROVENANCE_NONE;
    if (!bone_effect_capability_origin(checker, actual, &caller_provenance)) {
        if (!checker->reported_substitutions[actual]) {
            bone_effect_error(
                checker,
                "BONE-EFFECT-003",
                checker->syntax->expressions[actual].span,
                "effect-bearing arguments must have known capability parameter authority"
            );
            checker->reported_substitutions[actual] = 1;
        }
        return false;
    }
    instantiated->argument_kind = BONE_EFFECT_ATOM_PARAMETER;
    (void)bone_type_provenance(checker->types, caller_provenance, roots);
    return true;
}

typedef enum {
    BONE_EFFECT_CALL_NONE,
    BONE_EFFECT_CALL_FUNCTION,
    BONE_EFFECT_CALL_SIGNATURE,
    BONE_EFFECT_CALL_MEMBER,
    BONE_EFFECT_CALL_TRAIT_METHOD,
} BoneEffectCallKind;

typedef struct {
    BoneEffectCallKind kind;
    size_t target;
    BoneParameterId first_parameter;
    BoneProvenanceId receiver_provenance;
} BoneEffectCall;

static BoneEffectCall bone_effect_resolve_call(
    BoneEffectChecker *checker,
    const BoneExpr *call
) {
    BoneEffectCall result = {
        .kind = BONE_EFFECT_CALL_NONE,
        .target = BONE_AST_NONE,
        .first_parameter = BONE_AST_NONE,
        .receiver_provenance = BONE_PROVENANCE_NONE,
    };
    BoneExprId callee_id = call->as.call.callee;
    BoneResolution resolution = bone_type_path_resolution(
        checker->hir, checker->types, callee_id);
    BoneType callee_type = checker->types->expressions[callee_id];
    if (callee_type.kind == BONE_TYPE_FUNCTION
        && callee_type.definition < checker->syntax->item_count
        && checker->syntax->items[callee_type.definition].kind == BONE_ITEM_FUNCTION) {
        result.kind = BONE_EFFECT_CALL_FUNCTION;
        result.target = callee_type.definition;
        result.first_parameter = checker->syntax->items[result.target].first_parameter;
    } else if (resolution.kind == BONE_RESOLUTION_DEFINITION
        && resolution.target < checker->syntax->item_count
        && checker->syntax->items[resolution.target].kind == BONE_ITEM_FUNCTION) {
        result.kind = BONE_EFFECT_CALL_FUNCTION;
        result.target = resolution.target;
        result.first_parameter = checker->syntax->items[result.target].first_parameter;
    } else if (callee_type.kind == BONE_TYPE_FUNCTION_SIGNATURE
        && callee_type.definition < checker->types->function_type_count) {
        result.kind = BONE_EFFECT_CALL_SIGNATURE;
        result.target = callee_type.definition;
    } else if (callee_type.kind == BONE_TYPE_CAPABILITY_OPERATION
        && callee_type.definition < checker->syntax->capability_member_count) {
        result.kind = BONE_EFFECT_CALL_MEMBER;
        result.target = callee_type.definition;
        result.first_parameter = checker->syntax->capability_members[result.target].first_parameter;
        result.receiver_provenance
            = checker->types->expression_operation_origins[callee_id];
    } else if (callee_type.kind == BONE_TYPE_TRAIT_METHOD) {
        BoneExprId call_id = (BoneExprId)(call - checker->syntax->expressions);
        const BoneMethodResolution *method = bone_type_method_resolution(
            checker->types, call_id
        );
        result.kind = BONE_EFFECT_CALL_TRAIT_METHOD;
        result.target = method->kind == BONE_METHOD_RESOLUTION_REQUIREMENT
            ? method->requirement : method->method;
        result.first_parameter
            = checker->syntax->trait_methods[result.target].first_parameter;
    }
    return result;
}

static void bone_effect_add_edge(
    BoneEffectChecker *checker,
    BoneDefId from,
    BoneDefId to
) {
    if (checker->edge_count == checker->edge_capacity) {
        size_t capacity = checker->edge_capacity == 0 ? 16 : checker->edge_capacity * 2;
        if (capacity < checker->edge_capacity
            || capacity > SIZE_MAX / sizeof(*checker->edges)) {
            checker->allocation_failed = true;
            return;
        }
        if (!bone_resource_charge_arena(capacity - checker->edge_capacity)) {
            checker->allocation_failed = true;
            return;
        }
        BoneEffectEdge *grown = realloc(checker->edges, capacity * sizeof(*checker->edges));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return;
        }
        checker->edges = grown;
        checker->edge_capacity = capacity;
    }
    size_t edge = checker->edge_count++;
    checker->edges[edge] = (BoneEffectEdge){
        .from = from,
        .to = to,
        .next_outgoing = checker->first_outgoing[from],
        .next_incoming = checker->first_incoming[to],
    };
    checker->first_outgoing[from] = edge;
    checker->first_incoming[to] = edge;
}

static bool bone_effect_row_contains(
    const BoneEffectChecker *checker,
    const BoneEffectRow *row,
    const BoneEffectAtom *atom
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (bone_effect_atom_equal(checker, &row->atoms[index], atom)) return true;
    }
    return false;
}

static bool bone_effect_callback_row(
    BoneEffectChecker *checker,
    BoneExprId expression,
    const BoneEffectAtom **atoms,
    size_t *count,
    BoneEffectParameterId *tail,
    BoneDefId *exact
) {
    *atoms = NULL;
    *count = 0;
    *tail = BONE_AST_NONE;
    *exact = BONE_AST_NONE;
    BoneType type = checker->types->expressions[expression];
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        const BoneFunctionType *function = &checker->types->function_types[type.definition];
        *atoms = function->effects.atoms;
        *count = function->effects.count;
        *tail = function->effect_parameter;
        return true;
    }
    if (type.kind == BONE_TYPE_FUNCTION) {
        const BoneEffectRow *row = &checker->effects->functions[type.definition];
        *atoms = row->atoms;
        *count = row->count;
        *tail = row->effect_parameter;
        *exact = type.definition;
        return true;
    }
    if (type.kind == BONE_TYPE_CAPABILITY_OPERATION) {
        const BoneEffectRow *row = &checker->effects->capability_members[type.definition];
        *atoms = row->atoms;
        *count = row->count;
        *tail = row->effect_parameter;
        return true;
    }
    return false;
}

static void bone_effect_graph_callback_dependencies(
    BoneEffectChecker *checker,
    const BoneExpr *call,
    BoneDefId function
) {
    const BoneSyntaxItem *item = &checker->syntax->items[function];
    if (item->first_effect_parameter == BONE_AST_NONE) return;
    BoneParameterId parameter = item->first_parameter;
    while (parameter != BONE_AST_NONE) {
        BoneType type = checker->types->declared_types[
            checker->syntax->parameters[parameter].type_id
        ];
        if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE
            && type.definition < checker->types->function_type_count
            && checker->types->function_types[type.definition].effect_parameter
                == item->first_effect_parameter) {
            BoneExprId actual = bone_effect_find_actual_argument(
                checker, item->first_parameter, parameter, call->as.call.first_argument
            );
            const BoneEffectAtom *atoms;
            size_t count;
            BoneEffectParameterId tail;
            BoneDefId exact;
            if (actual != BONE_AST_NONE && bone_effect_callback_row(
                checker, actual, &atoms, &count, &tail, &exact
            ) && exact != BONE_AST_NONE) {
                bone_effect_add_edge(checker, checker->current_function, exact);
            }
        }
        parameter = checker->syntax->parameters[parameter].next;
    }
}

static bool bone_effect_infer_call_row(
    BoneEffectChecker *checker,
    const BoneExpr *call,
    BoneDefId function,
    BoneEffectRow *arguments,
    BoneEffectRow *row
) {
    const BoneSyntaxItem *item = &checker->syntax->items[function];
    const BoneEffectRow *declared = &checker->effects->functions[function];
    BoneEffectParameterId parameter_id = item->first_effect_parameter;
    row->effect_parameter = BONE_AST_NONE;
    arguments->effect_parameter = BONE_AST_NONE;
    for (size_t index = 0; index < declared->count; ++index) {
        bone_effect_row_append(checker, row, declared->atoms[index]);
    }
    bool determined = false;
    BoneParameterId parameter = item->first_parameter;
    while (parameter != BONE_AST_NONE) {
        BoneType type = checker->types->declared_types[
            checker->syntax->parameters[parameter].type_id
        ];
        if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE
            && type.definition < checker->types->function_type_count) {
            const BoneFunctionType *expected = &checker->types->function_types[type.definition];
            if (expected->effect_parameter == parameter_id) {
                BoneExprId actual = bone_effect_find_actual_argument(
                    checker, item->first_parameter, parameter, call->as.call.first_argument
                );
                const BoneEffectAtom *actual_atoms;
                size_t actual_count;
                BoneEffectParameterId actual_tail;
                BoneDefId exact;
                if (actual == BONE_AST_NONE || !bone_effect_callback_row(
                    checker,
                    actual,
                    &actual_atoms,
                    &actual_count,
                    &actual_tail,
                    &exact
                )) {
                    parameter = checker->syntax->parameters[parameter].next;
                    continue;
                }
                determined = true;
                for (size_t atom = 0; atom < actual_count; ++atom) {
                    if (actual_atoms[atom].argument_kind == BONE_EFFECT_ATOM_PARAMETER
                        || actual_atoms[atom].argument_kind == BONE_EFFECT_ATOM_SELF) {
                        if (checker->mode == BONE_EFFECT_WALK_RECORD) {
                            bone_effect_error(
                                checker,
                                "BONE-EFFECT-007",
                                checker->syntax->expressions[actual].span,
                                "effect-row arguments must be authority-independent closed sets"
                            );
                        }
                        continue;
                    }
                    BoneEffectRow fixed = {
                        .atoms = expected->effects.atoms,
                        .count = expected->effects.count,
                        .effect_parameter = BONE_AST_NONE,
                    };
                    if (!bone_effect_row_contains(checker, &fixed, &actual_atoms[atom])) {
                        bone_effect_row_append(checker, arguments, actual_atoms[atom]);
                        bone_effect_row_append(checker, row, actual_atoms[atom]);
                    }
                }
                if (actual_tail != BONE_AST_NONE) {
                    row->effect_parameter = actual_tail;
                    arguments->effect_parameter = actual_tail;
                }
            }
        }
        parameter = checker->syntax->parameters[parameter].next;
    }
    if (!determined && checker->mode == BONE_EFFECT_WALK_RECORD) {
        bone_effect_error(
            checker,
            "BONE-EFFECT-008",
            call->span,
            "effect-row argument cannot be inferred from a callback parameter"
        );
    }
    return determined;
}

static bool bone_effect_append_call_atoms(
    BoneEffectChecker *checker,
    bool row,
    const BoneEffectAtom *atoms,
    size_t count,
    size_t *offset
) {
    BoneEffectTable *table = checker->effects;
    BoneEffectAtom **arena = row ? &table->call_rows : &table->call_arguments;
    size_t *arena_count = row ? &table->call_row_count : &table->call_argument_count;
    size_t *capacity = row ? &table->call_row_capacity : &table->call_argument_capacity;
    *offset = *arena_count;
    if (count > SIZE_MAX - *arena_count) {
        checker->allocation_failed = true;
        return false;
    }
    size_t required = *arena_count + count;
    if (required > *capacity) {
        size_t grown_capacity = *capacity == 0 ? 16 : *capacity;
        while (grown_capacity < required) {
            if (grown_capacity > SIZE_MAX / 2) {
                checker->allocation_failed = true;
                return false;
            }
            grown_capacity *= 2;
        }
        if (grown_capacity > SIZE_MAX / sizeof(**arena)) {
            checker->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(grown_capacity - *capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        BoneEffectAtom *grown = realloc(*arena, grown_capacity * sizeof(**arena));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return false;
        }
        *arena = grown;
        *capacity = grown_capacity;
    }
    if (count != 0) memcpy(*arena + *arena_count, atoms, count * sizeof(*atoms));
    *arena_count = required;
    return true;
}

static void bone_effect_record_call(
    BoneEffectChecker *checker,
    const BoneExpr *call,
    BoneDefId function,
    const BoneEffectRow *arguments,
    const BoneEffectRow *row
) {
    BoneExprId call_id = (BoneExprId)(call - checker->syntax->expressions);
    size_t argument_offset;
    size_t row_offset;
    if (!bone_effect_append_call_atoms(
            checker, false, arguments->atoms, arguments->count, &argument_offset
        ) || !bone_effect_append_call_atoms(
            checker, true, row->atoms, row->count, &row_offset
        )) return;
    checker->effects->call_instantiations[call_id] = (BoneEffectCallInstantiation){
        .call = call_id,
        .function = function,
        .parameter = row->effect_parameter,
        .argument_offset = argument_offset,
        .argument_count = arguments->count,
        .row_offset = row_offset,
        .row_count = row->count,
    };
}

static void bone_effect_process_call(BoneEffectChecker *checker, const BoneExpr *call) {
    BoneEffectCall resolved = bone_effect_resolve_call(checker, call);
    if (resolved.kind == BONE_EFFECT_CALL_NONE) return;
    if (checker->mode == BONE_EFFECT_WALK_GRAPH) {
        if (resolved.kind == BONE_EFFECT_CALL_FUNCTION) {
            bone_effect_add_edge(checker, checker->current_function, resolved.target);
            bone_effect_graph_callback_dependencies(checker, call, resolved.target);
        }
        return;
    }
    BoneEffectRow instantiated_arguments = {.effect_parameter = BONE_AST_NONE};
    BoneEffectRow instantiated_row = {.effect_parameter = BONE_AST_NONE};
    /* A call of a function with an effect-row parameter of its own. A
       lambda's row may end in the row parameter of its function, which the
       call requires as it is. */
    bool polymorphic = resolved.kind == BONE_EFFECT_CALL_FUNCTION
        && checker->syntax->items[resolved.target].first_effect_parameter != BONE_AST_NONE;
    if (polymorphic) {
        bone_effect_infer_call_row(
            checker,
            call,
            resolved.target,
            &instantiated_arguments,
            &instantiated_row
        );
        if (checker->mode == BONE_EFFECT_WALK_RECORD) {
            bone_effect_record_call(
                checker,
                call,
                resolved.target,
                &instantiated_arguments,
                &instantiated_row
            );
            free(instantiated_arguments.atoms);
            free(instantiated_row.atoms);
            return;
        }
    } else if (checker->mode == BONE_EFFECT_WALK_RECORD) {
        return;
    }
    const BoneEffectAtom *required_atoms;
    size_t required_count;
    if (polymorphic) {
        required_atoms = instantiated_row.atoms;
        required_count = instantiated_row.count;
    } else if (resolved.kind == BONE_EFFECT_CALL_FUNCTION) {
        required_atoms = checker->effects->functions[resolved.target].atoms;
        required_count = checker->effects->functions[resolved.target].count;
    } else if (resolved.kind == BONE_EFFECT_CALL_SIGNATURE) {
        required_atoms = checker->types->function_types[resolved.target].effects.atoms;
        required_count = checker->types->function_types[resolved.target].effects.count;
    } else if (resolved.kind == BONE_EFFECT_CALL_MEMBER) {
        required_atoms = checker->effects->capability_members[resolved.target].atoms;
        required_count = checker->effects->capability_members[resolved.target].count;
    } else {
        required_atoms = checker->effects->trait_methods[resolved.target].atoms;
        required_count = checker->effects->trait_methods[resolved.target].count;
    }
    BoneEffectRow *caller = checker->current_trait_method != BONE_AST_NONE
        ? &checker->effects->trait_methods[checker->current_trait_method]
        : checker->current_member == BONE_AST_NONE
            ? &checker->effects->functions[checker->current_function]
            : &checker->effects->capability_members[checker->current_member];
    BoneEffectParameterId required_tail = polymorphic
        ? instantiated_row.effect_parameter
        : resolved.kind == BONE_EFFECT_CALL_SIGNATURE
            ? checker->types->function_types[resolved.target].effect_parameter
            : resolved.kind == BONE_EFFECT_CALL_FUNCTION
                ? checker->effects->functions[resolved.target].effect_parameter
                : BONE_AST_NONE;
    if (required_tail != BONE_AST_NONE) {
        /* An inferred lambda calls an open callback of its function: its row
           ends in that function's row parameter. */
        if (checker->mode == BONE_EFFECT_WALK_INFER
            && checker->current_member == BONE_AST_NONE
            && checker->current_trait_method == BONE_AST_NONE
            && checker->syntax->items[checker->current_function].is_lambda
            && caller->effect_parameter == BONE_AST_NONE) {
            caller->effect_parameter = required_tail;
        }
        if (caller->effect_parameter != required_tail
            && checker->mode == BONE_EFFECT_WALK_VALIDATE) {
            bone_effect_error(
                checker,
                "BONE-EFFECT-008",
                call->span,
                "an unresolved callee row must be present in the caller's declared row"
            );
        }
    }
    char undeclared[16][128];
    size_t undeclared_count = 0;
    for (size_t index = 0; index < required_count; ++index) {
        BoneEffectAtom instantiated;
        BoneProvenance roots;
        /* Whether a caller may let a callee's failure through is the type
           checker's rule (a `try`, and fails<E> where it propagates): a
           recovered failure is not an effect of the caller. */
        if (required_atoms[index].argument_kind == BONE_EFFECT_ATOM_ERROR) continue;
        if (!bone_effect_instantiate_atom(
            checker,
            call,
            &required_atoms[index],
            resolved.first_parameter,
            resolved.receiver_provenance,
            &instantiated,
            &roots
        )) {
            continue;
        }
        /* An effect on a capability built from nothing is no effect: it
           holds no authority. */
        if (instantiated.argument_kind == BONE_EFFECT_ATOM_PARAMETER && roots.count == 0) {
            continue;
        }
        size_t instance_count = roots.count == 0 ? 1 : roots.count;
        for (size_t instance = 0; instance < instance_count; ++instance) {
            if (roots.count != 0) {
                BoneParameterId root = roots.roots[instance];
                instantiated.parameter = root;
                instantiated.argument = checker->syntax->parameters[root].name;
            }
            if (checker->mode == BONE_EFFECT_WALK_INFER) {
                bone_effect_row_append(checker, caller, instantiated);
                continue;
            }
            bool found = false;
            for (size_t declared = 0; declared < caller->count; ++declared) {
                const BoneEffectAtom *allowed = &caller->atoms[declared];
                bool derived_self = checker->current_member != BONE_AST_NONE
                    && allowed->argument_kind == BONE_EFFECT_ATOM_SELF
                    && instantiated.argument_kind == BONE_EFFECT_ATOM_PARAMETER
                    && instantiated.parameter == checker->syntax->items[
                        checker->syntax->capability_members[
                            checker->current_member
                        ].owner_item
                    ].capability_source
                    && bone_effect_span_equal(
                        checker->source,
                        allowed->name,
                        instantiated.name
                    );
                if (derived_self
                    || bone_effect_atom_equal(checker, allowed, &instantiated)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                char atom[128];
                size_t atom_length = 0;
                atom[0] = '\0';
                bone_effect_append_atom(checker->source, &instantiated, atom, sizeof(atom), &atom_length);
                bool listed = false;
                for (size_t at = 0; at < undeclared_count && !listed; ++at) {
                    listed = strcmp(undeclared[at], atom) == 0;
                }
                if (!listed && undeclared_count < sizeof(undeclared) / sizeof(undeclared[0])) {
                    memcpy(undeclared[undeclared_count++], atom, atom_length + 1);
                }
            }
        }
    }
    if (undeclared_count != 0) {
        /* One error at the call, naming the effects in the callee's order. */
        char message[256];
        size_t length = 0;
        message[0] = '\0';
        bone_effect_append_text("call performs ", message, sizeof(message), &length);
        for (size_t at = 0; at < undeclared_count; ++at) {
            if (at != 0) {
                bone_effect_append_text(at + 1 == undeclared_count ? " and " : ", ",
                    message, sizeof(message), &length);
            }
            bone_effect_append_text(undeclared[at], message, sizeof(message), &length);
        }
        bone_effect_append_text(", which ", message, sizeof(message), &length);
        if (checker->current_trait_method != BONE_AST_NONE) {
            bone_effect_append_path(checker->source,
                checker->syntax->trait_methods[checker->current_trait_method].name,
                message, sizeof(message), &length);
        } else if (checker->current_member != BONE_AST_NONE) {
            bone_effect_append_path(checker->source,
                checker->syntax->capability_members[checker->current_member].name,
                message, sizeof(message), &length);
        } else if (checker->syntax->items[checker->current_function].is_lambda) {
            bone_effect_append_text("the lambda", message, sizeof(message), &length);
        } else {
            bone_effect_append_path(checker->source,
                checker->syntax->items[checker->current_function].name,
                message, sizeof(message), &length);
        }
        bone_effect_append_text(" does not declare", message, sizeof(message), &length);
        bone_effect_error(checker, "BONE-EFFECT-002", call->span, message);
    }
    free(instantiated_arguments.atoms);
    free(instantiated_row.atoms);
}

static void bone_effect_expression(BoneEffectChecker *checker, BoneExprId expression_id);

static void bone_effect_panic(BoneEffectChecker *checker, const BoneStatement *statement) {
    if (checker->mode == BONE_EFFECT_WALK_GRAPH
        || checker->mode == BONE_EFFECT_WALK_RECORD) return;
    BoneEffectRow *row = checker->current_trait_method != BONE_AST_NONE
        ? &checker->effects->trait_methods[checker->current_trait_method]
        : checker->current_member != BONE_AST_NONE
            ? &checker->effects->capability_members[checker->current_member]
            : &checker->effects->functions[checker->current_function];
    BoneEffectAtom atom = {
        .name = {statement->span.start, statement->span.start + 5},
        .span = {statement->span.start, statement->span.start + 5},
        .argument_kind = BONE_EFFECT_ATOM_NO_ARGUMENT,
        .parameter = BONE_AST_NONE,
    };
    if (checker->mode == BONE_EFFECT_WALK_INFER) {
        bone_effect_row_append(checker, row, atom);
    } else if (!bone_effect_row_contains(checker, row, &atom)) {
        bone_effect_error(checker, "BONE-EFFECT-002", statement->span,
            "panic statement performs an effect not declared by the caller");
    }
}

static void bone_effect_arguments(BoneEffectChecker *checker, BoneArgumentId argument_id) {
    while (argument_id != BONE_AST_NONE) {
        const BoneArgument *argument = &checker->syntax->arguments[argument_id];
        bone_effect_expression(checker, argument->value);
        argument_id = argument->next;
    }
}

static void bone_effect_expression(BoneEffectChecker *checker, BoneExprId expression_id) {
    if (checker->visited[expression_id] == checker->walk) return;
    if (checker->depth >= 256) {
        if (!checker->depth_reported) {
            bone_effect_error(
                checker,
                "BONE-EFFECT-004",
                checker->syntax->expressions[expression_id].span,
                "expression structure exceeds the effect-checking limit of 256"
            );
            checker->depth_reported = true;
        }
        return;
    }
    checker->visited[expression_id] = checker->walk;
    ++checker->depth;
    const BoneExpr *expression = &checker->syntax->expressions[expression_id];
    switch (expression->kind) {
        case BONE_EXPR_UNARY:
            bone_effect_expression(checker, expression->as.unary.operand);
            break;
        case BONE_EXPR_BINARY:
            bone_effect_expression(checker, expression->as.binary.left);
            bone_effect_expression(checker, expression->as.binary.right);
            break;
        case BONE_EXPR_CALL:
            bone_effect_process_call(checker, expression);
            bone_effect_expression(checker, expression->as.call.callee);
            bone_effect_arguments(checker, expression->as.call.first_argument);
            break;
        case BONE_EXPR_TYPE_APPLICATION:
            bone_effect_expression(checker, expression->as.type_application.base);
            break;
        case BONE_EXPR_TUPLE:
            bone_effect_arguments(checker, expression->as.tuple.first_element);
            break;
        case BONE_EXPR_FIELD:
            bone_effect_expression(checker, expression->as.field.base);
            break;
        case BONE_EXPR_RECORD:
            bone_effect_expression(checker, expression->as.record.type);
            bone_effect_arguments(checker, expression->as.record.first_field);
            break;
        case BONE_EXPR_RECORD_UPDATE:
            bone_effect_expression(checker, expression->as.record_update.base);
            bone_effect_arguments(checker, expression->as.record_update.first_field);
            break;
        case BONE_EXPR_IF:
            bone_effect_expression(checker, expression->as.if_expr.condition);
            bone_effect_expression(checker, expression->as.if_expr.then_branch);
            bone_effect_expression(checker, expression->as.if_expr.else_branch);
            break;
        case BONE_EXPR_MATCH: {
            bone_effect_expression(checker, expression->as.match_expr.scrutinee);
            BoneMatchArmId arm_id = expression->as.match_expr.first_arm;
            while (arm_id != BONE_AST_NONE) {
                const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
                if (arm->guard != BONE_AST_NONE
                    && checker->mode == BONE_EFFECT_WALK_VALIDATE) {
                    BoneEffectWalkMode saved_mode = checker->mode;
                    checker->mode = BONE_EFFECT_WALK_RECORD;
                    bone_effect_expression(checker, arm->guard);
                    checker->mode = saved_mode;
                }
                bone_effect_expression(checker, arm->value);
                arm_id = arm->next;
            }
            break;
        }
        case BONE_EXPR_BLOCK: {
            BoneStatementId statement_id = expression->as.block.first_statement;
            while (statement_id != BONE_AST_NONE) {
                const BoneStatement *statement = &checker->syntax->statements[statement_id];
                BoneExprId value = statement->kind == BONE_STATEMENT_LOOP
                        || statement->kind == BONE_STATEMENT_WHILE
                    ? statement->as.loop_statement.body
                    : statement->kind == BONE_STATEMENT_BREAK
                            || statement->kind == BONE_STATEMENT_CONTINUE
                        ? BONE_AST_NONE
                    : statement->kind == BONE_STATEMENT_LET
                        || statement->kind == BONE_STATEMENT_VAR
                    ? statement->as.let_statement.value
                    : statement->kind == BONE_STATEMENT_ASSIGNMENT
                        ? statement->as.assignment.value
                    : statement->kind == BONE_STATEMENT_FAIL
                        ? statement->as.fail_statement.error
                    : statement->kind == BONE_STATEMENT_PANIC
                        ? statement->as.panic_statement.message
                    : statement->kind == BONE_STATEMENT_UNREACHABLE
                        ? BONE_AST_NONE
                    : statement->kind == BONE_STATEMENT_REQUIRE
                        ? statement->as.require_statement.fallback_block
                        : statement->as.expression;
                if (statement->kind == BONE_STATEMENT_ASSIGNMENT) {
                    bone_effect_expression(checker, statement->as.assignment.target);
                } else if (statement->kind == BONE_STATEMENT_WHILE) {
                    bone_effect_expression(
                        checker, statement->as.loop_statement.condition
                    );
                } else if (statement->kind == BONE_STATEMENT_REQUIRE) {
                    bone_effect_expression(
                        checker, statement->as.require_statement.condition
                    );
                } else if (statement->kind == BONE_STATEMENT_LET
                    && statement->as.let_statement.else_block != BONE_AST_NONE) {
                    bone_effect_expression(
                        checker, statement->as.let_statement.else_block
                    );
                }
                if (value != BONE_AST_NONE) bone_effect_expression(checker, value);
                if (statement->kind == BONE_STATEMENT_PANIC) {
                    bone_effect_panic(checker, statement);
                }
                statement_id = statement->next;
            }
            break;
        }
        case BONE_EXPR_TRY: {
            bone_effect_expression(checker, expression->as.try_expr.call);
            BoneMatchArmId arm_id = expression->as.try_expr.first_arm;
            while (arm_id != BONE_AST_NONE) {
                const BoneMatchArm *arm = &checker->syntax->match_arms[arm_id];
                if (arm->guard != BONE_AST_NONE
                    && checker->mode == BONE_EFFECT_WALK_VALIDATE) {
                    BoneEffectWalkMode saved_mode = checker->mode;
                    checker->mode = BONE_EFFECT_WALK_RECORD;
                    bone_effect_expression(checker, arm->guard);
                    checker->mode = saved_mode;
                }
                bone_effect_expression(checker, arm->value);
                arm_id = arm->next;
            }
            break;
        }
        case BONE_EXPR_COLLECTION:
            bone_effect_arguments(checker, expression->as.collection.first_element);
            break;
        case BONE_EXPR_ITERATION:
            bone_effect_expression(checker, expression->as.iteration.source);
            if (expression->as.iteration.range_end != BONE_AST_NONE) {
                bone_effect_expression(checker, expression->as.iteration.range_end);
            }
            bone_effect_expression(checker, expression->as.iteration.body);
            break;
        default:
            break;
    }
    --checker->depth;
}

static void bone_effect_walk_function(
    BoneEffectChecker *checker,
    BoneDefId function,
    BoneEffectWalkMode mode
) {
    const BoneSyntaxItem *item = &checker->syntax->items[function];
    if (item->body == BONE_AST_NONE) return;
    ++checker->walk;
    checker->current_function = function;
    checker->current_member = BONE_AST_NONE;
    checker->current_trait_method = BONE_AST_NONE;
    checker->mode = mode;
    checker->depth = 0;
    bone_effect_expression(checker, item->body);
}

static void bone_effect_walk_member(
    BoneEffectChecker *checker,
    BoneCapabilityMemberId member_id
) {
    const BoneCapabilityMember *member = &checker->syntax->capability_members[member_id];
    if (member->body == BONE_AST_NONE) return;
    ++checker->walk;
    checker->current_function = member->owner_item;
    checker->current_member = member_id;
    checker->current_trait_method = BONE_AST_NONE;
    checker->mode = BONE_EFFECT_WALK_VALIDATE;
    checker->depth = 0;
    bone_effect_expression(checker, member->body);
}

static void bone_effect_walk_trait_method(
    BoneEffectChecker *checker,
    BoneTraitMethodId method_id
) {
    const BoneTraitMethod *method = &checker->syntax->trait_methods[method_id];
    if (method->body == BONE_AST_NONE) return;
    ++checker->walk;
    checker->current_function = method->owner_item;
    checker->current_member = BONE_AST_NONE;
    checker->current_trait_method = method_id;
    checker->mode = BONE_EFFECT_WALK_VALIDATE;
    checker->depth = 0;
    bone_effect_expression(checker, method->body);
}

static bool bone_effect_allocate_table(BoneEffectChecker *checker) {
    size_t function_count = checker->syntax->item_count;
    size_t member_count = checker->syntax->capability_member_count;
    size_t trait_method_count = checker->syntax->trait_method_count;
    if (!bone_resource_charge_arena(function_count)
        || !bone_resource_charge_arena(member_count)
        || !bone_resource_charge_arena(trait_method_count)
        || !bone_resource_charge_arena(checker->syntax->expression_count)) {
        checker->allocation_failed = true;
        return false;
    }
    BoneEffectRow *functions = calloc(function_count, sizeof(*functions));
    BoneEffectRow *members = calloc(member_count, sizeof(*members));
    BoneEffectRow *trait_methods = calloc(trait_method_count, sizeof(*trait_methods));
    if ((function_count != 0 && functions == NULL)
        || (member_count != 0 && members == NULL)
        || (trait_method_count != 0 && trait_methods == NULL)) {
        free(functions);
        free(members);
        free(trait_methods);
        checker->allocation_failed = true;
        return false;
    }
    checker->effects->functions = functions;
    checker->effects->function_count = function_count;
    checker->effects->capability_members = members;
    checker->effects->capability_member_count = member_count;
    checker->effects->trait_methods = trait_methods;
    checker->effects->trait_method_count = trait_method_count;
    for (size_t index = 0; index < function_count; ++index) {
        functions[index].effect_parameter = BONE_AST_NONE;
    }
    for (size_t index = 0; index < member_count; ++index) {
        members[index].effect_parameter = BONE_AST_NONE;
    }
    for (size_t index = 0; index < trait_method_count; ++index) {
        trait_methods[index].effect_parameter = BONE_AST_NONE;
    }
    checker->effects->call_instantiations = calloc(
        checker->syntax->expression_count,
        sizeof(*checker->effects->call_instantiations)
    );
    if (checker->syntax->expression_count != 0
        && checker->effects->call_instantiations == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    checker->effects->call_instantiation_count = checker->syntax->expression_count;
    checker->effects->call_instantiation_capacity = checker->syntax->expression_count;
    for (size_t index = 0; index < checker->syntax->expression_count; ++index) {
        checker->effects->call_instantiations[index].call = BONE_AST_NONE;
        checker->effects->call_instantiations[index].function = BONE_AST_NONE;
        checker->effects->call_instantiations[index].parameter = BONE_AST_NONE;
    }
    return true;
}

static bool bone_effect_prepare_graph(BoneEffectChecker *checker) {
    size_t count = checker->syntax->item_count;
    if (count > SIZE_MAX / sizeof(*checker->first_outgoing)) {
        checker->allocation_failed = true;
        return false;
    }
    checker->first_outgoing = malloc(count * sizeof(*checker->first_outgoing));
    checker->first_incoming = malloc(count * sizeof(*checker->first_incoming));
    if (count != 0
        && (checker->first_outgoing == NULL || checker->first_incoming == NULL)) {
        checker->allocation_failed = true;
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        checker->first_outgoing[index] = BONE_AST_NONE;
        checker->first_incoming[index] = BONE_AST_NONE;
    }
    for (size_t index = 0; index < count; ++index) {
        if (checker->syntax->items[index].kind == BONE_ITEM_FUNCTION
            || checker->syntax->items[index].kind == BONE_ITEM_TEST) {
            bone_effect_walk_function(checker, index, BONE_EFFECT_WALK_GRAPH);
        }
    }
    return !checker->allocation_failed;
}

static size_t *bone_effect_find_components(
    BoneEffectChecker *checker,
    size_t *component_count_out
) {
    size_t count = checker->syntax->item_count;
    if (count > SIZE_MAX / sizeof(BoneDefId)
        || count > SIZE_MAX / sizeof(size_t)) {
        checker->allocation_failed = true;
        return NULL;
    }
    unsigned char *state = calloc(count, sizeof(*state));
    size_t *component = malloc(count * sizeof(*component));
    BoneDefId *order = count == 0 ? NULL : malloc(count * sizeof(*order));
    BoneDefId *stack = count == 0 ? NULL : malloc(count * sizeof(*stack));
    size_t *edge_stack = count == 0 ? NULL : malloc(count * sizeof(*edge_stack));
    if (count != 0 && (state == NULL || component == NULL || order == NULL
            || stack == NULL || edge_stack == NULL)) {
        free(state);
        free(component);
        free(order);
        free(stack);
        free(edge_stack);
        checker->allocation_failed = true;
        return NULL;
    }
    for (size_t index = 0; index < count; ++index) component[index] = BONE_AST_NONE;

    size_t order_count = 0;
    for (size_t root = 0; root < count; ++root) {
        if (state[root] != 0) continue;
        size_t stack_count = 1;
        stack[0] = root;
        edge_stack[0] = checker->first_outgoing[root];
        state[root] = 1;
        while (stack_count != 0) {
            size_t top = stack_count - 1;
            size_t edge = edge_stack[top];
            if (edge == BONE_AST_NONE) {
                BoneDefId finished = stack[top];
                state[finished] = 2;
                order[order_count++] = finished;
                --stack_count;
                continue;
            }
            edge_stack[top] = checker->edges[edge].next_outgoing;
            BoneDefId target = checker->edges[edge].to;
            if (state[target] == 0) {
                state[target] = 1;
                stack[stack_count] = target;
                edge_stack[stack_count] = checker->first_outgoing[target];
                ++stack_count;
            }
        }
    }

    size_t component_count = 0;
    while (order_count != 0) {
        BoneDefId root = order[--order_count];
        if (component[root] != BONE_AST_NONE) continue;
        size_t stack_count = 1;
        stack[0] = root;
        component[root] = component_count;
        while (stack_count != 0) {
            BoneDefId current = stack[--stack_count];
            size_t edge = checker->first_incoming[current];
            while (edge != BONE_AST_NONE) {
                BoneDefId source = checker->edges[edge].from;
                if (component[source] == BONE_AST_NONE) {
                    component[source] = component_count;
                    stack[stack_count++] = source;
                }
                edge = checker->edges[edge].next_incoming;
            }
        }
        ++component_count;
    }

    free(state);
    free(order);
    free(stack);
    free(edge_stack);
    *component_count_out = component_count;
    return component;
}

static void bone_effect_infer_functions(
    BoneEffectChecker *checker,
    const size_t *components,
    size_t component_count
) {
    size_t count = checker->syntax->item_count;
    if (component_count == SIZE_MAX
        || component_count > SIZE_MAX / sizeof(size_t)
        || count > SIZE_MAX / sizeof(BoneDefId)) {
        checker->allocation_failed = true;
        return;
    }
    size_t *component_offsets = calloc(component_count + 1, sizeof(*component_offsets));
    size_t *component_cursors = component_count == 0
        ? NULL : malloc(component_count * sizeof(*component_cursors));
    BoneDefId *component_members = count == 0
        ? NULL : malloc(count * sizeof(*component_members));
    if (component_offsets == NULL || (component_count != 0 && component_cursors == NULL)
        || (count != 0 && component_members == NULL)) {
        free(component_offsets);
        free(component_cursors);
        free(component_members);
        checker->allocation_failed = true;
        return;
    }
    for (size_t index = 0; index < count; ++index) {
        ++component_offsets[components[index] + 1];
    }
    for (size_t component = 0; component < component_count; ++component) {
        component_offsets[component + 1] += component_offsets[component];
        component_cursors[component] = component_offsets[component];
    }
    for (BoneDefId index = 0; index < count; ++index) {
        size_t component = components[index];
        component_members[component_cursors[component]++] = index;
    }
    for (size_t index = 0; index < count; ++index) {
        const BoneSyntaxItem *item = &checker->syntax->items[index];
        if ((item->kind == BONE_ITEM_FUNCTION || item->kind == BONE_ITEM_TEST)
            && !item->has_effect_clause
            && !item->is_public) {
            checker->effects->functions[index].inferred = true;
            /* The errors an inferred function can fail with were inferred
               from its body by the type checker. */
            const BoneType *errors = NULL;
            size_t error_count = 0;
            (void)bone_type_error_set(checker->types,
                checker->types->function_errors[index], &errors, &error_count);
            for (size_t error = 0; error < error_count; ++error) {
                bone_effect_row_append(checker, &checker->effects->functions[index],
                    (BoneEffectAtom){
                        .name = item->name,
                        .span = item->name,
                        .argument_kind = BONE_EFFECT_ATOM_ERROR,
                        .parameter = BONE_AST_NONE,
                        .error = errors[error],
                    });
            }
        }
    }

    while (component_count != 0 && !checker->allocation_failed) {
        size_t component = --component_count;
        bool changed;
        do {
            changed = false;
            for (size_t member = component_offsets[component];
                member < component_offsets[component + 1];
                ++member) {
                BoneDefId index = component_members[member];
                const BoneSyntaxItem *item = &checker->syntax->items[index];
                if ((item->kind != BONE_ITEM_FUNCTION && item->kind != BONE_ITEM_TEST)
                    || item->has_effect_clause || item->is_public) {
                    continue;
                }
                BoneEffectRow *row = &checker->effects->functions[index];
                size_t previous_count = row->count;
                BoneEffectParameterId previous_tail = row->effect_parameter;
                bone_effect_walk_function(checker, index, BONE_EFFECT_WALK_INFER);
                if (row->count != previous_count || row->effect_parameter != previous_tail) {
                    changed = true;
                }
            }
        } while (changed && !checker->allocation_failed);
    }
    free(component_offsets);
    free(component_cursors);
    free(component_members);
}

static void bone_effect_validate_function_coercions(BoneEffectChecker *checker) {
    for (size_t index = 0; index < checker->types->function_coercion_count; ++index) {
        const BoneFunctionCoercion *coercion
            = &checker->types->function_coercions[index];
        BoneType actual = checker->types->expressions[coercion->expression];
        const BoneEffectAtom *actual_atoms;
        size_t actual_count;
        BoneEffectParameterId actual_tail = BONE_AST_NONE;
        if (actual.kind == BONE_TYPE_FUNCTION) {
            actual_atoms = checker->effects->functions[actual.definition].atoms;
            actual_count = checker->effects->functions[actual.definition].count;
            actual_tail = checker->effects->functions[actual.definition].effect_parameter;
        } else {
            actual_atoms = checker->effects->capability_members[actual.definition].atoms;
            actual_count = checker->effects->capability_members[actual.definition].count;
        }
        const BoneFunctionType *expected_function = &checker->types->function_types[
            coercion->expected.definition
        ];
        const BoneEffectSet *expected = &expected_function->effects;
        bool reported = false;
        /* A lambda that calls an open callback has that callback's row, which
           only the same row parameter can hold. */
        if (actual_tail != BONE_AST_NONE && expected_function->effect_parameter == BONE_AST_NONE) {
            bone_effect_error(
                checker,
                "BONE-EFFECT-006",
                checker->syntax->expressions[coercion->expression].span,
                "function value performs effects not permitted by the expected callback type"
            );
            reported = true;
        }
        for (size_t atom = 0; atom < actual_count; ++atom) {
            if (actual_atoms[atom].argument_kind == BONE_EFFECT_ATOM_PARAMETER
                || actual_atoms[atom].argument_kind == BONE_EFFECT_ATOM_SELF) {
                if (!reported) {
                    bone_effect_error(
                        checker,
                        "BONE-EFFECT-007",
                        checker->syntax->expressions[coercion->expression].span,
                        "function value has authority-dependent effects that a closed callback type cannot represent"
                    );
                    reported = true;
                }
                continue;
            }
            bool found = false;
            for (size_t candidate = 0; candidate < expected->count; ++candidate) {
                if (bone_effect_atom_equal(
                    checker,
                    &actual_atoms[atom],
                    &expected->atoms[candidate]
                )) {
                    found = true;
                    break;
                }
            }
            if (!found && expected_function->effect_parameter == BONE_AST_NONE
                && !reported) {
                bone_effect_error(
                    checker,
                    "BONE-EFFECT-006",
                    checker->syntax->expressions[coercion->expression].span,
                    "function value performs effects not permitted by the expected callback type"
                );
                reported = true;
            }
        }
    }
}

static bool bone_effect_type_uses_parameter(
    const BoneEffectChecker *checker,
    BoneType type,
    BoneEffectParameterId parameter,
    size_t depth
) {
    if (depth >= 256) return true;
    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) return true;
        const BoneFunctionType *function = &checker->types->function_types[type.definition];
        if (function->effect_parameter == parameter
            || bone_effect_type_uses_parameter(
                checker, function->result, parameter, depth + 1
            )) return true;
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (bone_effect_type_uses_parameter(
                checker, function->parameters[index], parameter, depth + 1
            )) return true;
        }
        return false;
    }
    if (type.kind != BONE_TYPE_APPLICATION) return false;
    const BoneType *arguments = NULL;
    size_t count = 0;
    if (!bone_type_application_arguments(
        checker->types, type, &arguments, &count
    )) return true;
    for (size_t index = 0; index < count; ++index) {
        if (bone_effect_type_uses_parameter(
            checker, arguments[index], parameter, depth + 1
        )) return true;
    }
    return false;
}

bool bone_effect_check(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneEffectTable *effects,
    BoneDiagnostics *diagnostics
) {
    if (diagnostics == NULL) return false;
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-INTERNAL-004",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "null compiler input passed to effect checking"
        );
        return false;
    }
    BoneEffectChecker checker = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .diagnostics = diagnostics,
        .current_member = BONE_AST_NONE,
        .current_trait_method = BONE_AST_NONE,
        .walk = 1,
    };
    if (!bone_effect_allocate_table(&checker)) return false;
    checker.visited = calloc(syntax->expression_count, sizeof(*checker.visited));
    checker.reported_substitutions = calloc(
        syntax->expression_count,
        sizeof(*checker.reported_substitutions)
    );
    if (syntax->expression_count != 0
        && (checker.visited == NULL || checker.reported_substitutions == NULL)) {
        checker.allocation_failed = true;
    }

    if (!checker.allocation_failed) {
        for (size_t index = 0; index < syntax->item_count; ++index) {
            const BoneSyntaxItem *item = &syntax->items[index];
            if (item->kind != BONE_ITEM_FUNCTION && item->kind != BONE_ITEM_TEST) continue;
            BoneEffectRow *row = &effects->functions[index];
            bone_effect_validate_and_normalize_row(
                &checker,
                item->first_effect,
                item->span,
                item->first_parameter,
                false,
                row
            );
            if (item->first_effect_parameter != BONE_AST_NONE) {
                BoneEffectParameterId effect_parameter = item->first_effect_parameter;
                bool input_determined = false;
                BoneParameterId parameter = item->first_parameter;
                while (parameter != BONE_AST_NONE) {
                    BoneType type = types->declared_types[
                        syntax->parameters[parameter].type_id
                    ];
                    if (type.kind == BONE_TYPE_FUNCTION_SIGNATURE
                        && type.definition < types->function_type_count
                        && types->function_types[type.definition].effect_parameter
                            == effect_parameter) input_determined = true;
                    parameter = syntax->parameters[parameter].next;
                }
                bool output_use = bone_effect_type_uses_parameter(
                    &checker,
                    types->definitions[index],
                    effect_parameter,
                    0
                );
                if (!item->has_effect_clause || row->effect_parameter != effect_parameter) {
                    bone_effect_error(
                        &checker,
                        "BONE-EFFECT-008",
                        syntax->effect_parameters[effect_parameter].name,
                        "an effect parameter must occur in its owning function's explicit row"
                    );
                }
                if (!input_determined || output_use) {
                    bone_effect_error(
                        &checker,
                        "BONE-EFFECT-008",
                        syntax->effect_parameters[effect_parameter].name,
                        output_use
                            ? "an effect parameter cannot occur in a result type"
                            : "an effect parameter must be determined by a callback parameter"
                    );
                }
            }
            if (item->is_public && !item->has_effect_clause) {
                bone_effect_error(
                    &checker,
                    "BONE-EFFECT-005",
                    item->span,
                    "public functions must declare an explicit effects clause"
                );
            }
        }
        for (size_t index = 0; index < syntax->capability_member_count; ++index) {
            const BoneCapabilityMember *member = &syntax->capability_members[index];
            BoneEffectRow *row = &effects->capability_members[index];
            bone_effect_validate_and_normalize_row(
                &checker,
                member->first_effect,
                member->span,
                member->first_parameter,
                true,
                row
            );
            if (!member->has_effect_clause) {
                bone_effect_error(
                    &checker,
                    "BONE-EFFECT-005",
                    member->span,
                    "capability members must declare an explicit effects clause"
                );
            }
        }
        for (size_t index = 0; index < syntax->trait_method_count; ++index) {
            const BoneTraitMethod *method = &syntax->trait_methods[index];
            BoneEffectRow *row = &effects->trait_methods[index];
            bone_effect_validate_and_normalize_row(
                &checker,
                method->first_effect,
                method->span,
                method->first_parameter,
                false,
                row
            );
            if (!method->has_effect_clause) {
                bone_effect_error(&checker, "BONE-EFFECT-005", method->span,
                    "trait and implementation methods require explicit effects");
            }
            BoneEffectId syntax_effect = method->first_effect;
            while (syntax_effect != BONE_AST_NONE) {
                const BoneEffect *entry = &syntax->effects[syntax_effect];
                bool dependent = entry->has_argument && !entry->is_fails
                    && bone_effect_span_text_equal(source, entry->argument, "Self");
                BoneParameterId parameter = method->first_parameter;
                while (!dependent && parameter != BONE_AST_NONE) {
                    dependent = entry->has_argument && !entry->is_fails
                        && bone_effect_span_equal(
                        source, entry->argument, syntax->parameters[parameter].name
                    );
                    parameter = syntax->parameters[parameter].next;
                }
                if (dependent) {
                    bone_effect_error(&checker, "BONE-EFFECT-009", entry->span,
                        "trait method effects cannot depend on parameters or Self");
                }
                syntax_effect = entry->next;
            }
            for (size_t atom = 0; atom < row->count; ++atom) {
                if (row->atoms[atom].argument_kind == BONE_EFFECT_ATOM_PARAMETER
                    || row->atoms[atom].argument_kind == BONE_EFFECT_ATOM_SELF) {
                    bone_effect_error(&checker, "BONE-EFFECT-009", row->atoms[atom].span,
                        "trait method effects cannot depend on parameters or Self");
                }
            }
        }
        for (BoneDefId item = 0; item < syntax->item_count; ++item) {
            if (syntax->items[item].kind != BONE_ITEM_IMPLEMENTATION
                || hir->trait_resolutions[item].kind != BONE_RESOLUTION_DEFINITION) continue;
            BoneDefId trait = hir->trait_resolutions[item].target;
            BoneTraitMethodId method = syntax->items[item].first_trait_method;
            while (method != BONE_AST_NONE) {
                BoneTraitMethodId requirement = syntax->items[trait].first_trait_method;
                while (requirement != BONE_AST_NONE && !bone_effect_span_equal(
                    source, syntax->trait_methods[requirement].name,
                    syntax->trait_methods[method].name
                )) requirement = syntax->trait_methods[requirement].next;
                /* An implementation method may do less than the trait's
                   method, never more: a call through a bound is charged the
                   trait's row. */
                if (requirement != BONE_AST_NONE) {
                    const BoneEffectRow *actual = &effects->trait_methods[method];
                    const BoneEffectRow *expected = &effects->trait_methods[requirement];
                    for (size_t atom = 0; atom < actual->count; ++atom) {
                        if (!bone_effect_row_contains(&checker, expected, &actual->atoms[atom])) {
                            bone_effect_error(&checker, "BONE-EFFECT-009", actual->atoms[atom].span,
                                "an implementation method cannot have an effect the trait's "
                                "method does not declare");
                        }
                    }
                }
                method = syntax->trait_methods[method].next;
            }
        }
        /* An operation of a capability that implements an interface may do
           less than the interface's operation, never more: a call through
           the interface is charged the interface's row. Parameters are
           matched by position, and Self is the implementing capability. */
        for (BoneDefId item = 0; item < syntax->item_count; ++item) {
            if (syntax->items[item].kind != BONE_ITEM_CAPABILITY
                || hir->trait_resolutions[item].kind != BONE_RESOLUTION_DEFINITION) continue;
            BoneDefId interface = hir->trait_resolutions[item].target;
            for (BoneCapabilityMemberId member = syntax->items[item].first_member;
                member != BONE_AST_NONE; member = syntax->capability_members[member].next) {
                BoneCapabilityMemberId required = syntax->items[interface].first_member;
                while (required != BONE_AST_NONE && !bone_effect_span_equal(source,
                    syntax->capability_members[required].name,
                    syntax->capability_members[member].name)) {
                    required = syntax->capability_members[required].next;
                }
                if (required == BONE_AST_NONE) continue;
                const BoneEffectRow *actual = &effects->capability_members[member];
                for (size_t atom = 0; atom < actual->count; ++atom) {
                    BoneEffectAtom mapped = actual->atoms[atom];
                    if (mapped.argument_kind == BONE_EFFECT_ATOM_PARAMETER) {
                        BoneParameterId from = syntax->capability_members[member].first_parameter;
                        BoneParameterId to = syntax->capability_members[required].first_parameter;
                        while (from != BONE_AST_NONE && to != BONE_AST_NONE
                            && from != mapped.parameter) {
                            from = syntax->parameters[from].next;
                            to = syntax->parameters[to].next;
                        }
                        mapped.parameter = from == BONE_AST_NONE ? BONE_AST_NONE : to;
                    }
                    if (!bone_effect_row_contains(&checker,
                        &effects->capability_members[required], &mapped)) {
                        bone_effect_error(&checker, "BONE-EFFECT-011", actual->atoms[atom].span,
                            "an operation cannot have an effect the interface's operation "
                            "does not declare");
                    }
                }
            }
        }
    }

    if (!checker.allocation_failed
        && bone_effect_prepare_graph(&checker)) {
        size_t component_count = 0;
        size_t *components = bone_effect_find_components(&checker, &component_count);
        if (!checker.allocation_failed) {
            bone_effect_infer_functions(&checker, components, component_count);
            if (!checker.allocation_failed) {
                bone_effect_validate_function_coercions(&checker);
            }
            if (!checker.allocation_failed) {
                for (BoneExprId expression = 0;
                    expression < syntax->expression_count;
                    ++expression) {
                    if (syntax->expressions[expression].kind != BONE_EXPR_CALL) continue;
                    BoneDefId owner = hir->expression_owners[expression];
                    checker.current_function = owner;
                    checker.current_member = BONE_AST_NONE;
                    checker.current_trait_method = BONE_AST_NONE;
                    checker.mode = BONE_EFFECT_WALK_RECORD;
                    bone_effect_process_call(&checker, &syntax->expressions[expression]);
                }
            }
        }
        free(components);
        if (!checker.allocation_failed) {
            for (size_t index = 0; index < syntax->item_count; ++index) {
                const BoneSyntaxItem *item = &syntax->items[index];
                if (item->kind == BONE_ITEM_FUNCTION && item->has_effect_clause) {
                    bone_effect_walk_function(&checker, index, BONE_EFFECT_WALK_VALIDATE);
                }
            }
            for (size_t index = 0; index < syntax->capability_member_count; ++index) {
                if (syntax->capability_members[index].body != BONE_AST_NONE) {
                    bone_effect_walk_member(&checker, index);
                }
            }
            for (size_t index = 0; index < syntax->trait_method_count; ++index) {
                if (syntax->trait_methods[index].body != BONE_AST_NONE) {
                    bone_effect_walk_trait_method(&checker, index);
                }
            }
            for (size_t arm = 0; arm < syntax->match_arm_count; ++arm) {
                BoneExprId guard = syntax->match_arms[arm].guard;
                if (guard != BONE_AST_NONE
                    && !bone_contract_in_predicate(syntax,
                        syntax->expressions[guard].span, guard)
                    && !bone_contract_validate_guard(source, syntax, hir, types,
                        effects, syntax->match_arms[arm].guard, diagnostics)) {
                    break;
                }
            }
            /* The body of a quantifier is as pure as a guard. */
            for (size_t index = 0; index < syntax->expression_count; ++index) {
                const BoneExpr *quantifier = &syntax->expressions[index];
                if (quantifier->kind != BONE_EXPR_ITERATION
                    || quantifier->as.iteration.kind == BONE_ITERATION_FOR
                    || bone_contract_in_predicate(syntax, quantifier->span,
                        quantifier->as.iteration.body)) continue;
                if (!bone_contract_validate_guard(source, syntax, hir, types, effects,
                        quantifier->as.iteration.body, diagnostics)) {
                    break;
                }
            }
        }
    }

    free(checker.edges);
    free(checker.first_outgoing);
    free(checker.first_incoming);
    free(checker.visited);
    free(checker.reported_substitutions);
    return !checker.allocation_failed
        && !diagnostics->allocation_failed;
}
