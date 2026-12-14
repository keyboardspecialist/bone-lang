#include "sol/effectcheck.h"
#include "sol/contract.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef enum {
    SOL_EFFECT_WALK_GRAPH,
    SOL_EFFECT_WALK_INFER,
    SOL_EFFECT_WALK_VALIDATE,
    SOL_EFFECT_WALK_RECORD,
} SolEffectWalkMode;

typedef struct {
    SolDefId from;
    SolDefId to;
    size_t next_outgoing;
    size_t next_incoming;
} SolEffectEdge;

typedef struct {
    SolExprId expression;
    bool exiting;
} SolEffectExpressionEntry;

typedef struct {
    size_t node;
    bool exiting;
} SolEffectProvenanceEntry;

typedef struct {
    const SolSource *source;
    const SolSyntaxTree *syntax;
    const SolHirModule *hir;
    const SolTypeTable *types;
    SolEffectTable *effects;
    SolDiagnostics *diagnostics;
    unsigned char *visited;
    unsigned char *reported_substitutions;
    SolEffectEdge *edges;
    size_t *first_outgoing;
    size_t *first_incoming;
    SolDefId *expression_owners;
    size_t edge_count;
    size_t edge_capacity;
    SolDefId current_function;
    SolCapabilityMemberId current_member;
    SolTraitMethodId current_trait_method;
    SolEffectWalkMode mode;
    size_t depth;
    bool depth_reported;
    bool malformed;
    bool allocation_failed;
} SolEffectChecker;

void sol_effect_table_init(SolEffectTable *table) {
    memset(table, 0, sizeof(*table));
}

void sol_effect_table_free(SolEffectTable *table) {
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

const SolEffectCallInstantiation *sol_effect_call_instantiation(
    const SolEffectTable *table,
    SolExprId call
) {
    if (table == NULL
        || table->call_instantiation_count > table->call_instantiation_capacity
        || call >= table->call_instantiation_count
        || table->call_instantiations == NULL
        || table->call_instantiations[call].call == SOL_AST_NONE) return NULL;
    return &table->call_instantiations[call];
}

static bool sol_effect_call_slice(
    const SolEffectTable *table,
    SolExprId call,
    bool row,
    const SolEffectAtom **atoms,
    size_t *count
) {
    if (atoms == NULL || count == NULL) return false;
    *atoms = NULL;
    *count = 0;
    const SolEffectCallInstantiation *entry
        = sol_effect_call_instantiation(table, call);
    if (entry == NULL) return false;
    size_t offset = row ? entry->row_offset : entry->argument_offset;
    size_t length = row ? entry->row_count : entry->argument_count;
    size_t arena_count = row ? table->call_row_count : table->call_argument_count;
    size_t arena_capacity = row ? table->call_row_capacity : table->call_argument_capacity;
    const SolEffectAtom *arena = row ? table->call_rows : table->call_arguments;
    if (arena_count > arena_capacity || offset > arena_count
        || length > arena_count - offset
        || ((arena_capacity != 0) != (arena != NULL))) return false;
    *atoms = length == 0 ? NULL : arena + offset;
    *count = length;
    return true;
}

bool sol_effect_call_arguments(
    const SolEffectTable *table,
    SolExprId call,
    const SolEffectAtom **atoms,
    size_t *count
) {
    return sol_effect_call_slice(table, call, false, atoms, count);
}

bool sol_effect_call_row(
    const SolEffectTable *table,
    SolExprId call,
    const SolEffectAtom **atoms,
    size_t *count
) {
    return sol_effect_call_slice(table, call, true, atoms, count);
}

static int sol_effect_path_next_byte(const SolSource *source, SolSpan span, size_t *cursor) {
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

static bool sol_effect_span_equal(const SolSource *source, SolSpan left, SolSpan right) {
    size_t left_cursor = left.start;
    size_t right_cursor = right.start;
    for (;;) {
        int left_byte = sol_effect_path_next_byte(source, left, &left_cursor);
        int right_byte = sol_effect_path_next_byte(source, right, &right_cursor);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

static bool sol_effect_span_text_equal(
    const SolSource *source,
    SolSpan span,
    const char *text
) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static bool sol_effect_authority_free_atom(
    const SolEffectChecker *checker,
    const SolEffect *effect
) {
    return !effect->has_argument
        && (sol_effect_span_text_equal(checker->source, effect->name, "panic")
            || sol_effect_span_text_equal(checker->source, effect->name, "diverge"));
}

static void sol_effect_error(
    SolEffectChecker *checker,
    const char *code,
    SolSpan span,
    const char *message
) {
    sol_diagnostics_add(
        checker->diagnostics,
        code,
        SOL_SEVERITY_ERROR,
        span,
        "%s",
        message
    );
}

static bool sol_effect_atom_equal(
    const SolEffectChecker *checker,
    const SolEffectAtom *left,
    const SolEffectAtom *right
) {
    /* Two `fails<E>` atoms are the same effect when their error types are,
       wherever each was declared or inferred. */
    if (left->argument_kind == SOL_EFFECT_ATOM_ERROR
        || right->argument_kind == SOL_EFFECT_ATOM_ERROR) {
        return left->argument_kind == right->argument_kind
            && left->error.kind == right->error.kind
            && left->error.definition == right->error.definition;
    }
    if (left->argument_kind != right->argument_kind
        || !sol_effect_span_equal(checker->source, left->name, right->name)) {
        return false;
    }
    switch (left->argument_kind) {
        case SOL_EFFECT_ATOM_STATIC_PATH:
            return sol_effect_span_equal(checker->source, left->argument, right->argument);
        case SOL_EFFECT_ATOM_PARAMETER:
            return left->parameter == right->parameter;
        case SOL_EFFECT_ATOM_NO_ARGUMENT:
        case SOL_EFFECT_ATOM_SELF:
            return true;
        case SOL_EFFECT_ATOM_ERROR:
            break;
    }
    return false;
}

static bool sol_effect_row_append(
    SolEffectChecker *checker,
    SolEffectRow *row,
    SolEffectAtom atom
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (sol_effect_atom_equal(checker, &row->atoms[index], &atom)) return true;
    }
    if (row->count == SIZE_MAX / sizeof(*row->atoms)) {
        checker->allocation_failed = true;
        return false;
    }
    if (!sol_resource_charge_arena(1)) {
        checker->allocation_failed = true;
        return false;
    }
    SolEffectAtom *grown = realloc(row->atoms, (row->count + 1) * sizeof(*row->atoms));
    if (grown == NULL) {
        checker->allocation_failed = true;
        return false;
    }
    row->atoms = grown;
    row->atoms[row->count++] = atom;
    return true;
}

static bool sol_effect_parameter_is_capability(
    SolEffectChecker *checker,
    SolParameterId parameter_id
) {
    if (parameter_id >= checker->syntax->parameter_count) {
        checker->malformed = true;
        return false;
    }
    const SolParameter *parameter = &checker->syntax->parameters[parameter_id];
    if (parameter->type_id >= checker->types->declared_type_count) {
        checker->malformed = true;
        return false;
    }
    SolType type = checker->types->declared_types[parameter->type_id];
    return type.kind == SOL_TYPE_NOMINAL
        && type.definition < checker->syntax->item_count
        && checker->syntax->items[type.definition].kind == SOL_ITEM_CAPABILITY;
}

static SolParameterId sol_effect_find_parameter(
    SolEffectChecker *checker,
    SolParameterId parameter_id,
    SolSpan name
) {
    size_t traversed = 0;
    while (parameter_id != SOL_AST_NONE) {
        if (parameter_id >= checker->syntax->parameter_count
            || traversed++ >= checker->syntax->parameter_count) {
            checker->malformed = true;
            return SOL_AST_NONE;
        }
        const SolParameter *parameter = &checker->syntax->parameters[parameter_id];
        if (sol_effect_span_equal(checker->source, parameter->name, name)
            && sol_effect_parameter_is_capability(checker, parameter_id)) {
            return parameter_id;
        }
        parameter_id = parameter->next;
    }
    return SOL_AST_NONE;
}

static SolEffectAtom sol_effect_normalize_atom(
    SolEffectChecker *checker,
    const SolEffect *effect,
    SolParameterId first_parameter,
    bool member
) {
    SolEffectAtom atom = {
        .name = effect->name,
        .argument = effect->argument,
        .span = effect->span,
        .argument_kind = SOL_EFFECT_ATOM_NO_ARGUMENT,
        .parameter = SOL_AST_NONE,
    };
    if (!effect->has_argument) return atom;
    if (member && sol_effect_span_text_equal(checker->source, effect->argument, "Self")) {
        atom.argument_kind = SOL_EFFECT_ATOM_SELF;
        return atom;
    }
    SolParameterId parameter = sol_effect_find_parameter(
        checker,
        first_parameter,
        effect->argument
    );
    if (parameter != SOL_AST_NONE) {
        atom.argument_kind = SOL_EFFECT_ATOM_PARAMETER;
        atom.parameter = parameter;
    } else {
        atom.argument_kind = SOL_EFFECT_ATOM_STATIC_PATH;
    }
    return atom;
}

static bool sol_effect_syntax_equal(
    const SolEffectChecker *checker,
    const SolEffect *left,
    const SolEffect *right
) {
    return left->is_pure == right->is_pure
        && left->has_argument == right->has_argument
        && sol_effect_span_equal(checker->source, left->name, right->name)
        && (!left->has_argument
            || sol_effect_span_equal(checker->source, left->argument, right->argument));
}

static void sol_effect_validate_and_normalize_row(
    SolEffectChecker *checker,
    SolEffectId first_effect,
    SolSpan owner_span,
    SolEffectOwnerKind owner_kind,
    size_t owner,
    SolParameterId first_parameter,
    bool member,
    SolEffectRow *row
) {
    SolEffectId effect_id = first_effect;
    size_t count = 0;
    bool saw_pure = false;
    while (effect_id != SOL_AST_NONE) {
        if (effect_id >= checker->syntax->effect_count
            || count++ >= checker->syntax->effect_count) {
            checker->malformed = true;
            return;
        }
        const SolEffect *effect = &checker->syntax->effects[effect_id];
        if (effect->owner_kind != owner_kind || effect->owner != owner) {
            checker->malformed = true;
            return;
        }
        if (effect->is_pure) saw_pure = true;
        if (effect->is_pure && effect->has_argument) {
            sol_effect_error(
                checker,
                "SOL-EFFECT-001",
                effect->span,
                "pure cannot have an effect argument"
            );
        }
        SolEffectId previous = first_effect;
        size_t previous_count = 0;
        while (previous != effect_id) {
            if (previous >= checker->syntax->effect_count
                || previous_count++ >= checker->syntax->effect_count) {
                checker->malformed = true;
                return;
            }
            if (sol_effect_syntax_equal(
                checker,
                &checker->syntax->effects[previous],
                effect
            )) {
                sol_effect_error(
                    checker,
                    "SOL-EFFECT-001",
                    effect->span,
                    "duplicate effect in function row"
                );
                break;
            }
            previous = checker->syntax->effects[previous].next;
        }
        if (!effect->is_pure) {
            SolEffectResolution resolution = checker->hir->effect_resolutions[effect_id];
            if (resolution.kind == SOL_EFFECT_RESOLUTION_PARAMETER) {
                if (effect->has_argument) {
                    sol_effect_error(
                        checker,
                        "SOL-EFFECT-008",
                        effect->span,
                        "an effect-row parameter cannot have an authority argument"
                    );
                }
                if (row->effect_parameter != SOL_AST_NONE
                    && row->effect_parameter != resolution.target) {
                    checker->malformed = true;
                    return;
                }
                row->effect_parameter = resolution.target;
                effect_id = effect->next;
                continue;
            }
            if (effect->is_fails) {
                /* `fails<E>` needs no authority; the type checker has
                   resolved and validated E. */
                if (effect->error_type >= checker->types->declared_type_count) {
                    checker->malformed = true;
                    return;
                }
                sol_effect_row_append(checker, row, (SolEffectAtom){
                    .name = effect->name,
                    .argument = effect->argument,
                    .span = effect->span,
                    .argument_kind = SOL_EFFECT_ATOM_ERROR,
                    .parameter = SOL_AST_NONE,
                    .error = checker->types->declared_types[effect->error_type],
                });
                effect_id = effect->next;
                continue;
            }
            SolEffectAtom atom = sol_effect_normalize_atom(
                checker,
                effect,
                first_parameter,
                member
            );
            if (!effect->has_argument && !sol_effect_authority_free_atom(checker, effect)) {
                sol_effect_error(
                    checker,
                    "SOL-EFFECT-010",
                    effect->span,
                    "effect requires an explicit lexical capability authority"
                );
            } else if (atom.argument_kind == SOL_EFFECT_ATOM_STATIC_PATH) {
                sol_effect_error(
                    checker,
                    "SOL-EFFECT-010",
                    effect->argument,
                    "static authority is unavailable; use a lexical capability parameter"
                );
            }
            sol_effect_row_append(checker, row, atom);
        }
        effect_id = effect->next;
    }
    if (saw_pure && count > 1) {
        sol_effect_error(
            checker,
            "SOL-EFFECT-001",
            owner_span,
            "pure cannot be combined with other effects"
        );
    }
}

static bool sol_effect_capability_origin(
    SolEffectChecker *checker,
    SolExprId expression_id,
    SolProvenanceId *provenance_id
) {
    if (expression_id >= checker->syntax->expression_count) {
        checker->malformed = true;
        return false;
    }
    SolProvenanceId origin = checker->types->expression_capability_origins[expression_id];
    SolType type = checker->types->expressions[expression_id];
    if (type.kind != SOL_TYPE_NOMINAL
        || type.definition >= checker->syntax->item_count
        || checker->syntax->items[type.definition].kind != SOL_ITEM_CAPABILITY
        || origin == SOL_PROVENANCE_NONE) {
        return false;
    }
    *provenance_id = origin;
    return true;
}

static SolExprId sol_effect_find_actual_argument(
    SolEffectChecker *checker,
    SolParameterId first_parameter,
    SolParameterId required_parameter,
    SolArgumentId argument_id
) {
    /* Argument i supplies parameter i. */
    SolParameterId parameter_id = first_parameter;
    size_t traversed = 0;
    while (argument_id != SOL_AST_NONE && parameter_id != SOL_AST_NONE) {
        if (argument_id >= checker->syntax->argument_count
            || parameter_id >= checker->syntax->parameter_count
            || traversed++ >= checker->syntax->argument_count) {
            checker->malformed = true;
            return SOL_AST_NONE;
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        if (parameter_id == required_parameter) return argument->value;
        argument_id = argument->next;
        parameter_id = checker->syntax->parameters[parameter_id].next;
    }
    return SOL_AST_NONE;
}

static bool sol_effect_instantiate_atom(
    SolEffectChecker *checker,
    const SolExpr *call,
    const SolEffectAtom *required,
    SolParameterId first_parameter,
    SolProvenanceId receiver_provenance,
    SolEffectAtom *instantiated,
    SolProvenance *roots
) {
    *instantiated = *required;
    *roots = (SolProvenance){0};
    if (required->argument_kind == SOL_EFFECT_ATOM_NO_ARGUMENT
        || required->argument_kind == SOL_EFFECT_ATOM_STATIC_PATH) {
        return true;
    }
    if (required->argument_kind == SOL_EFFECT_ATOM_SELF) {
        if (!sol_type_provenance(checker->types, receiver_provenance, roots)) {
            checker->malformed = true;
            return false;
        }
        instantiated->argument_kind = SOL_EFFECT_ATOM_PARAMETER;
        return true;
    }
    SolExprId actual = SOL_AST_NONE;
    if (required->argument_kind == SOL_EFFECT_ATOM_PARAMETER) {
        actual = sol_effect_find_actual_argument(
            checker,
            first_parameter,
            required->parameter,
            call->as.call.first_argument
        );
        if (actual == SOL_AST_NONE) {
            if (!checker->malformed) checker->malformed = true;
            return false;
        }
    }
    if (actual == SOL_AST_NONE) {
        checker->malformed = true;
        return false;
    }
    SolProvenanceId caller_provenance = SOL_PROVENANCE_NONE;
    if (!sol_effect_capability_origin(checker, actual, &caller_provenance)) {
        if (checker->malformed) return false;
        if (!checker->reported_substitutions[actual]) {
            sol_effect_error(
                checker,
                "SOL-EFFECT-003",
                checker->syntax->expressions[actual].span,
                "effect-bearing arguments must have known capability parameter authority"
            );
            checker->reported_substitutions[actual] = 1;
        }
        return false;
    }
    instantiated->argument_kind = SOL_EFFECT_ATOM_PARAMETER;
    if (!sol_type_provenance(checker->types, caller_provenance, roots)) {
        checker->malformed = true;
        return false;
    }
    return true;
}

typedef enum {
    SOL_EFFECT_CALL_NONE,
    SOL_EFFECT_CALL_FUNCTION,
    SOL_EFFECT_CALL_SIGNATURE,
    SOL_EFFECT_CALL_MEMBER,
    SOL_EFFECT_CALL_TRAIT_METHOD,
} SolEffectCallKind;

typedef struct {
    SolEffectCallKind kind;
    size_t target;
    SolParameterId first_parameter;
    SolProvenanceId receiver_provenance;
} SolEffectCall;

static SolEffectCall sol_effect_resolve_call(
    SolEffectChecker *checker,
    const SolExpr *call
) {
    SolEffectCall result = {
        .kind = SOL_EFFECT_CALL_NONE,
        .target = SOL_AST_NONE,
        .first_parameter = SOL_AST_NONE,
        .receiver_provenance = SOL_PROVENANCE_NONE,
    };
    SolExprId callee_id = call->as.call.callee;
    if (callee_id >= checker->syntax->expression_count) {
        checker->malformed = true;
        return result;
    }
    SolResolution resolution = sol_type_path_resolution(
        checker->hir, checker->types, callee_id);
    SolType callee_type = checker->types->expressions[callee_id];
    if (callee_type.kind == SOL_TYPE_FUNCTION
        && callee_type.definition < checker->syntax->item_count
        && checker->syntax->items[callee_type.definition].kind == SOL_ITEM_FUNCTION) {
        result.kind = SOL_EFFECT_CALL_FUNCTION;
        result.target = callee_type.definition;
        result.first_parameter = checker->syntax->items[result.target].first_parameter;
    } else if (resolution.kind == SOL_RESOLUTION_DEFINITION
        && resolution.target < checker->syntax->item_count
        && checker->syntax->items[resolution.target].kind == SOL_ITEM_FUNCTION) {
        result.kind = SOL_EFFECT_CALL_FUNCTION;
        result.target = resolution.target;
        result.first_parameter = checker->syntax->items[result.target].first_parameter;
    } else if (callee_type.kind == SOL_TYPE_FUNCTION_SIGNATURE
        && callee_type.definition < checker->types->function_type_count) {
        result.kind = SOL_EFFECT_CALL_SIGNATURE;
        result.target = callee_type.definition;
    } else if (callee_type.kind == SOL_TYPE_CAPABILITY_OPERATION
        && callee_type.definition < checker->syntax->capability_member_count) {
        result.kind = SOL_EFFECT_CALL_MEMBER;
        result.target = callee_type.definition;
        result.first_parameter = checker->syntax->capability_members[result.target].first_parameter;
        result.receiver_provenance
            = checker->types->expression_operation_origins[callee_id];
    } else if (callee_type.kind == SOL_TYPE_TRAIT_METHOD) {
        SolExprId call_id = (SolExprId)(call - checker->syntax->expressions);
        const SolMethodResolution *method = sol_type_method_resolution(
            checker->types, call_id
        );
        if (method == NULL || method->method >= checker->syntax->trait_method_count) {
            checker->malformed = true;
        } else {
            result.kind = SOL_EFFECT_CALL_TRAIT_METHOD;
            result.target = method->kind == SOL_METHOD_RESOLUTION_REQUIREMENT
                ? method->requirement : method->method;
            result.first_parameter
                = checker->syntax->trait_methods[result.target].first_parameter;
        }
    }
    return result;
}

static void sol_effect_add_edge(
    SolEffectChecker *checker,
    SolDefId from,
    SolDefId to
) {
    if (checker->edge_count == checker->edge_capacity) {
        size_t capacity = checker->edge_capacity == 0 ? 16 : checker->edge_capacity * 2;
        if (capacity < checker->edge_capacity
            || capacity > SIZE_MAX / sizeof(*checker->edges)) {
            checker->allocation_failed = true;
            return;
        }
        if (!sol_resource_charge_arena(capacity - checker->edge_capacity)) {
            checker->allocation_failed = true;
            return;
        }
        SolEffectEdge *grown = realloc(checker->edges, capacity * sizeof(*checker->edges));
        if (grown == NULL) {
            checker->allocation_failed = true;
            return;
        }
        checker->edges = grown;
        checker->edge_capacity = capacity;
    }
    size_t edge = checker->edge_count++;
    checker->edges[edge] = (SolEffectEdge){
        .from = from,
        .to = to,
        .next_outgoing = checker->first_outgoing[from],
        .next_incoming = checker->first_incoming[to],
    };
    checker->first_outgoing[from] = edge;
    checker->first_incoming[to] = edge;
}

static bool sol_effect_row_contains(
    const SolEffectChecker *checker,
    const SolEffectRow *row,
    const SolEffectAtom *atom
) {
    for (size_t index = 0; index < row->count; ++index) {
        if (sol_effect_atom_equal(checker, &row->atoms[index], atom)) return true;
    }
    return false;
}

static bool sol_effect_callback_row(
    SolEffectChecker *checker,
    SolExprId expression,
    const SolEffectAtom **atoms,
    size_t *count,
    SolEffectParameterId *tail,
    SolDefId *exact
) {
    *atoms = NULL;
    *count = 0;
    *tail = SOL_AST_NONE;
    *exact = SOL_AST_NONE;
    if (expression >= checker->types->expression_count) {
        checker->malformed = true;
        return false;
    }
    SolType type = checker->types->expressions[expression];
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) {
            checker->malformed = true;
            return false;
        }
        const SolFunctionType *function = &checker->types->function_types[type.definition];
        *atoms = function->effects.atoms;
        *count = function->effects.count;
        *tail = function->effect_parameter;
        return true;
    }
    if (type.kind == SOL_TYPE_FUNCTION) {
        if (type.definition >= checker->effects->function_count) {
            checker->malformed = true;
            return false;
        }
        const SolEffectRow *row = &checker->effects->functions[type.definition];
        *atoms = row->atoms;
        *count = row->count;
        *tail = row->effect_parameter;
        *exact = type.definition;
        return true;
    }
    if (type.kind == SOL_TYPE_CAPABILITY_OPERATION) {
        if (type.definition >= checker->effects->capability_member_count) {
            checker->malformed = true;
            return false;
        }
        const SolEffectRow *row = &checker->effects->capability_members[type.definition];
        *atoms = row->atoms;
        *count = row->count;
        *tail = row->effect_parameter;
        return true;
    }
    return false;
}

static void sol_effect_graph_callback_dependencies(
    SolEffectChecker *checker,
    const SolExpr *call,
    SolDefId function
) {
    const SolSyntaxItem *item = &checker->syntax->items[function];
    if (item->first_effect_parameter == SOL_AST_NONE) return;
    SolParameterId parameter = item->first_parameter;
    while (parameter != SOL_AST_NONE) {
        SolType type = checker->types->declared_types[
            checker->syntax->parameters[parameter].type_id
        ];
        if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE
            && type.definition < checker->types->function_type_count
            && checker->types->function_types[type.definition].effect_parameter
                == item->first_effect_parameter) {
            SolExprId actual = sol_effect_find_actual_argument(
                checker, item->first_parameter, parameter, call->as.call.first_argument
            );
            const SolEffectAtom *atoms;
            size_t count;
            SolEffectParameterId tail;
            SolDefId exact;
            if (actual != SOL_AST_NONE && sol_effect_callback_row(
                checker, actual, &atoms, &count, &tail, &exact
            ) && exact != SOL_AST_NONE) {
                sol_effect_add_edge(checker, checker->current_function, exact);
            }
        }
        parameter = checker->syntax->parameters[parameter].next;
    }
}

static bool sol_effect_infer_call_row(
    SolEffectChecker *checker,
    const SolExpr *call,
    SolDefId function,
    SolEffectRow *arguments,
    SolEffectRow *row
) {
    const SolSyntaxItem *item = &checker->syntax->items[function];
    const SolEffectRow *declared = &checker->effects->functions[function];
    SolEffectParameterId parameter_id = item->first_effect_parameter;
    row->effect_parameter = SOL_AST_NONE;
    arguments->effect_parameter = SOL_AST_NONE;
    for (size_t index = 0; index < declared->count; ++index) {
        sol_effect_row_append(checker, row, declared->atoms[index]);
    }
    bool determined = false;
    SolParameterId parameter = item->first_parameter;
    while (parameter != SOL_AST_NONE) {
        SolType type = checker->types->declared_types[
            checker->syntax->parameters[parameter].type_id
        ];
        if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE
            && type.definition < checker->types->function_type_count) {
            const SolFunctionType *expected = &checker->types->function_types[type.definition];
            if (expected->effect_parameter == parameter_id) {
                SolExprId actual = sol_effect_find_actual_argument(
                    checker, item->first_parameter, parameter, call->as.call.first_argument
                );
                const SolEffectAtom *actual_atoms;
                size_t actual_count;
                SolEffectParameterId actual_tail;
                SolDefId exact;
                if (actual == SOL_AST_NONE || !sol_effect_callback_row(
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
                    if (actual_atoms[atom].argument_kind == SOL_EFFECT_ATOM_PARAMETER
                        || actual_atoms[atom].argument_kind == SOL_EFFECT_ATOM_SELF) {
                        if (checker->mode == SOL_EFFECT_WALK_RECORD) {
                            sol_effect_error(
                                checker,
                                "SOL-EFFECT-007",
                                checker->syntax->expressions[actual].span,
                                "effect-row arguments must be authority-independent closed sets"
                            );
                        }
                        continue;
                    }
                    SolEffectRow fixed = {
                        .atoms = expected->effects.atoms,
                        .count = expected->effects.count,
                        .effect_parameter = SOL_AST_NONE,
                    };
                    if (!sol_effect_row_contains(checker, &fixed, &actual_atoms[atom])) {
                        sol_effect_row_append(checker, arguments, actual_atoms[atom]);
                        sol_effect_row_append(checker, row, actual_atoms[atom]);
                    }
                }
                if (actual_tail != SOL_AST_NONE) {
                    SolEffectParameterId owner_tail = checker->syntax->items[
                        checker->current_function
                    ].first_effect_parameter;
                    if (actual_tail != owner_tail) {
                        checker->malformed = true;
                    } else if (row->effect_parameter != SOL_AST_NONE
                        && row->effect_parameter != actual_tail) {
                        checker->malformed = true;
                    } else {
                        row->effect_parameter = actual_tail;
                        arguments->effect_parameter = actual_tail;
                    }
                }
            }
        }
        parameter = checker->syntax->parameters[parameter].next;
    }
    if (!determined && checker->mode == SOL_EFFECT_WALK_RECORD) {
        sol_effect_error(
            checker,
            "SOL-EFFECT-008",
            call->span,
            "effect-row argument cannot be inferred from a callback parameter"
        );
    }
    return determined;
}

static bool sol_effect_append_call_atoms(
    SolEffectChecker *checker,
    bool row,
    const SolEffectAtom *atoms,
    size_t count,
    size_t *offset
) {
    SolEffectTable *table = checker->effects;
    SolEffectAtom **arena = row ? &table->call_rows : &table->call_arguments;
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
        if (!sol_resource_charge_arena(grown_capacity - *capacity)) {
            checker->allocation_failed = true;
            return false;
        }
        SolEffectAtom *grown = realloc(*arena, grown_capacity * sizeof(**arena));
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

static void sol_effect_record_call(
    SolEffectChecker *checker,
    const SolExpr *call,
    SolDefId function,
    const SolEffectRow *arguments,
    const SolEffectRow *row
) {
    SolExprId call_id = (SolExprId)(call - checker->syntax->expressions);
    if (call_id >= checker->effects->call_instantiation_count
        || checker->effects->call_instantiations[call_id].call != SOL_AST_NONE) {
        checker->malformed = true;
        return;
    }
    size_t argument_offset;
    size_t row_offset;
    if (!sol_effect_append_call_atoms(
            checker, false, arguments->atoms, arguments->count, &argument_offset
        ) || !sol_effect_append_call_atoms(
            checker, true, row->atoms, row->count, &row_offset
        )) return;
    checker->effects->call_instantiations[call_id] = (SolEffectCallInstantiation){
        .call = call_id,
        .function = function,
        .parameter = row->effect_parameter,
        .argument_offset = argument_offset,
        .argument_count = arguments->count,
        .row_offset = row_offset,
        .row_count = row->count,
    };
}

static void sol_effect_process_call(SolEffectChecker *checker, const SolExpr *call) {
    SolEffectCall resolved = sol_effect_resolve_call(checker, call);
    if (resolved.kind == SOL_EFFECT_CALL_NONE || checker->malformed) return;
    if (checker->mode == SOL_EFFECT_WALK_GRAPH) {
        if (resolved.kind == SOL_EFFECT_CALL_FUNCTION) {
            sol_effect_add_edge(checker, checker->current_function, resolved.target);
            sol_effect_graph_callback_dependencies(checker, call, resolved.target);
        }
        return;
    }
    SolEffectRow instantiated_arguments = {.effect_parameter = SOL_AST_NONE};
    SolEffectRow instantiated_row = {.effect_parameter = SOL_AST_NONE};
    bool polymorphic = resolved.kind == SOL_EFFECT_CALL_FUNCTION
        && checker->effects->functions[resolved.target].effect_parameter != SOL_AST_NONE;
    if (polymorphic) {
        sol_effect_infer_call_row(
            checker,
            call,
            resolved.target,
            &instantiated_arguments,
            &instantiated_row
        );
        if (checker->mode == SOL_EFFECT_WALK_RECORD) {
            sol_effect_record_call(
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
    } else if (checker->mode == SOL_EFFECT_WALK_RECORD) {
        return;
    }
    const SolEffectAtom *required_atoms;
    size_t required_count;
    if (polymorphic) {
        required_atoms = instantiated_row.atoms;
        required_count = instantiated_row.count;
    } else if (resolved.kind == SOL_EFFECT_CALL_FUNCTION) {
        required_atoms = checker->effects->functions[resolved.target].atoms;
        required_count = checker->effects->functions[resolved.target].count;
    } else if (resolved.kind == SOL_EFFECT_CALL_SIGNATURE) {
        required_atoms = checker->types->function_types[resolved.target].effects.atoms;
        required_count = checker->types->function_types[resolved.target].effects.count;
    } else if (resolved.kind == SOL_EFFECT_CALL_MEMBER) {
        required_atoms = checker->effects->capability_members[resolved.target].atoms;
        required_count = checker->effects->capability_members[resolved.target].count;
    } else {
        required_atoms = checker->effects->trait_methods[resolved.target].atoms;
        required_count = checker->effects->trait_methods[resolved.target].count;
    }
    SolEffectRow *caller = checker->current_trait_method != SOL_AST_NONE
        ? &checker->effects->trait_methods[checker->current_trait_method]
        : checker->current_member == SOL_AST_NONE
            ? &checker->effects->functions[checker->current_function]
            : &checker->effects->capability_members[checker->current_member];
    SolEffectParameterId required_tail = polymorphic
        ? instantiated_row.effect_parameter
        : resolved.kind == SOL_EFFECT_CALL_SIGNATURE
            ? checker->types->function_types[resolved.target].effect_parameter
            : SOL_AST_NONE;
    if (required_tail != SOL_AST_NONE) {
        if (caller->effect_parameter != required_tail
            && checker->mode == SOL_EFFECT_WALK_VALIDATE) {
            sol_effect_error(
                checker,
                "SOL-EFFECT-008",
                call->span,
                "an unresolved callee row must be present in the caller's declared row"
            );
        }
    }
    for (size_t index = 0; index < required_count; ++index) {
        SolEffectAtom instantiated;
        SolProvenance roots;
        /* Whether a caller may let a callee's failure through is the type
           checker's rule (a `try`, and fails<E> where it propagates): a
           recovered failure is not an effect of the caller. */
        if (required_atoms[index].argument_kind == SOL_EFFECT_ATOM_ERROR) continue;
        if (!sol_effect_instantiate_atom(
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
        if (instantiated.argument_kind == SOL_EFFECT_ATOM_PARAMETER && roots.count == 0) {
            continue;
        }
        size_t instance_count = roots.count == 0 ? 1 : roots.count;
        for (size_t instance = 0; instance < instance_count; ++instance) {
            if (roots.count != 0) {
                SolParameterId root = roots.roots[instance];
                instantiated.parameter = root;
                instantiated.argument = checker->syntax->parameters[root].name;
            }
            if (checker->mode == SOL_EFFECT_WALK_INFER) {
                sol_effect_row_append(checker, caller, instantiated);
                continue;
            }
            bool found = false;
            for (size_t declared = 0; declared < caller->count; ++declared) {
                const SolEffectAtom *allowed = &caller->atoms[declared];
                bool derived_self = checker->current_member != SOL_AST_NONE
                    && allowed->argument_kind == SOL_EFFECT_ATOM_SELF
                    && instantiated.argument_kind == SOL_EFFECT_ATOM_PARAMETER
                    && instantiated.parameter == checker->syntax->items[
                        checker->syntax->capability_members[
                            checker->current_member
                        ].owner_item
                    ].capability_source
                    && sol_effect_span_equal(
                        checker->source,
                        allowed->name,
                        instantiated.name
                    );
                if (derived_self
                    || sol_effect_atom_equal(checker, allowed, &instantiated)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                sol_effect_error(
                    checker,
                    "SOL-EFFECT-002",
                    call->span,
                    "call performs an effect not declared by the caller"
                );
            }
        }
    }
    free(instantiated_arguments.atoms);
    free(instantiated_row.atoms);
}

static void sol_effect_expression(SolEffectChecker *checker, SolExprId expression_id);

static void sol_effect_panic(SolEffectChecker *checker, const SolStatement *statement) {
    if (checker->mode == SOL_EFFECT_WALK_GRAPH
        || checker->mode == SOL_EFFECT_WALK_RECORD) return;
    SolEffectRow *row = checker->current_trait_method != SOL_AST_NONE
        ? &checker->effects->trait_methods[checker->current_trait_method]
        : checker->current_member != SOL_AST_NONE
            ? &checker->effects->capability_members[checker->current_member]
            : &checker->effects->functions[checker->current_function];
    SolEffectAtom atom = {
        .name = {statement->span.start, statement->span.start + 5},
        .span = {statement->span.start, statement->span.start + 5},
        .argument_kind = SOL_EFFECT_ATOM_NO_ARGUMENT,
        .parameter = SOL_AST_NONE,
    };
    if (checker->mode == SOL_EFFECT_WALK_INFER) {
        sol_effect_row_append(checker, row, atom);
    } else if (!sol_effect_row_contains(checker, row, &atom)) {
        sol_effect_error(checker, "SOL-EFFECT-002", statement->span,
            "panic statement performs an effect not declared by the caller");
    }
}

static bool sol_effect_span_within(SolSpan inner, SolSpan outer) {
    return inner.start >= outer.start && inner.end <= outer.end;
}

/*
 * Whether the expression is written inside code that is already checked for
 * purity as a whole: a match or recover guard, a contract or refinement
 * predicate, the error of a `fails` line, or the body of another quantifier.
 */
static bool sol_effect_span_checked_pure(const SolSyntaxTree *syntax, SolExprId expression) {
    SolSpan span = syntax->expressions[expression].span;
    for (size_t arm = 0; arm < syntax->match_arm_count; ++arm) {
        SolExprId guard = syntax->match_arms[arm].guard;
        if (guard < syntax->expression_count
            && sol_effect_span_within(span, syntax->expressions[guard].span)) return true;
    }
    for (size_t index = 0; index < syntax->contract_condition_count; ++index) {
        SolExprId parts[2] = {
            syntax->contract_conditions[index].expression,
            syntax->contract_conditions[index].error,
        };
        for (size_t part = 0; part < 2; ++part) {
            if (parts[part] < syntax->expression_count && sol_effect_span_within(
                    span, syntax->expressions[parts[part]].span)) return true;
        }
    }
    for (size_t index = 0; index < syntax->expression_count; ++index) {
        const SolExpr *outer = &syntax->expressions[index];
        if (index != expression && outer->kind == SOL_EXPR_ITERATION
            && outer->as.iteration.kind != SOL_ITERATION_FOR
            && outer->as.iteration.body < syntax->expression_count
            && sol_effect_span_within(span,
                syntax->expressions[outer->as.iteration.body].span)) return true;
    }
    for (size_t index = 0; index < syntax->statement_count; ++index) {
        const SolStatement *loop = &syntax->statements[index];
        if (loop->kind != SOL_STATEMENT_LOOP && loop->kind != SOL_STATEMENT_WHILE) continue;
        /* Loop invariants and measures are predicates too. */
        if (loop->as.loop_statement.decreases < syntax->expression_count
            && sol_effect_span_within(span,
                syntax->expressions[loop->as.loop_statement.decreases].span)) return true;
        if (sol_effect_span_within(span, loop->as.loop_statement.invariant_span)) return true;
    }
    return false;
}

static void sol_effect_arguments(SolEffectChecker *checker, SolArgumentId argument_id) {
    size_t traversed = 0;
    while (argument_id != SOL_AST_NONE) {
        if (argument_id >= checker->syntax->argument_count
            || traversed++ >= checker->syntax->argument_count) {
            checker->malformed = true;
            return;
        }
        const SolArgument *argument = &checker->syntax->arguments[argument_id];
        sol_effect_expression(checker, argument->value);
        argument_id = argument->next;
    }
}

static void sol_effect_expression(SolEffectChecker *checker, SolExprId expression_id) {
    if (expression_id >= checker->syntax->expression_count) {
        checker->malformed = true;
        return;
    }
    if (checker->visited[expression_id]) return;
    if (checker->depth >= 256) {
        if (!checker->depth_reported) {
            sol_effect_error(
                checker,
                "SOL-EFFECT-004",
                checker->syntax->expressions[expression_id].span,
                "expression structure exceeds the effect-checking limit of 256"
            );
            checker->depth_reported = true;
        }
        return;
    }
    checker->visited[expression_id] = 1;
    ++checker->depth;
    const SolExpr *expression = &checker->syntax->expressions[expression_id];
    switch (expression->kind) {
        case SOL_EXPR_UNARY:
            sol_effect_expression(checker, expression->as.unary.operand);
            break;
        case SOL_EXPR_BINARY:
            sol_effect_expression(checker, expression->as.binary.left);
            sol_effect_expression(checker, expression->as.binary.right);
            break;
        case SOL_EXPR_CALL:
            sol_effect_process_call(checker, expression);
            sol_effect_expression(checker, expression->as.call.callee);
            sol_effect_arguments(checker, expression->as.call.first_argument);
            break;
        case SOL_EXPR_TYPE_APPLICATION:
            sol_effect_expression(checker, expression->as.type_application.base);
            break;
        case SOL_EXPR_TUPLE:
            sol_effect_arguments(checker, expression->as.tuple.first_element);
            break;
        case SOL_EXPR_FIELD:
            sol_effect_expression(checker, expression->as.field.base);
            break;
        case SOL_EXPR_RECORD:
            sol_effect_expression(checker, expression->as.record.type);
            sol_effect_arguments(checker, expression->as.record.first_field);
            break;
        case SOL_EXPR_RECORD_UPDATE:
            sol_effect_expression(checker, expression->as.record_update.base);
            sol_effect_arguments(checker, expression->as.record_update.first_field);
            break;
        case SOL_EXPR_IF:
            sol_effect_expression(checker, expression->as.if_expr.condition);
            sol_effect_expression(checker, expression->as.if_expr.then_branch);
            sol_effect_expression(checker, expression->as.if_expr.else_branch);
            break;
        case SOL_EXPR_MATCH: {
            sol_effect_expression(checker, expression->as.match_expr.scrutinee);
            SolMatchArmId arm_id = expression->as.match_expr.first_arm;
            size_t traversed = 0;
            while (arm_id != SOL_AST_NONE) {
                if (arm_id >= checker->syntax->match_arm_count
                    || traversed++ >= checker->syntax->match_arm_count) {
                    checker->malformed = true;
                    break;
                }
                const SolMatchArm *arm = &checker->syntax->match_arms[arm_id];
                if (arm->guard != SOL_AST_NONE
                    && checker->mode == SOL_EFFECT_WALK_VALIDATE) {
                    SolEffectWalkMode saved_mode = checker->mode;
                    checker->mode = SOL_EFFECT_WALK_RECORD;
                    sol_effect_expression(checker, arm->guard);
                    checker->mode = saved_mode;
                }
                sol_effect_expression(checker, arm->value);
                arm_id = arm->next;
            }
            break;
        }
        case SOL_EXPR_BLOCK: {
            SolStatementId statement_id = expression->as.block.first_statement;
            size_t traversed = 0;
            while (statement_id != SOL_AST_NONE) {
                if (statement_id >= checker->syntax->statement_count
                    || traversed++ >= checker->syntax->statement_count) {
                    checker->malformed = true;
                    break;
                }
                const SolStatement *statement = &checker->syntax->statements[statement_id];
                SolExprId value = statement->kind == SOL_STATEMENT_LOOP
                        || statement->kind == SOL_STATEMENT_WHILE
                    ? statement->as.loop_statement.body
                    : statement->kind == SOL_STATEMENT_BREAK
                            || statement->kind == SOL_STATEMENT_CONTINUE
                        ? SOL_AST_NONE
                    : statement->kind == SOL_STATEMENT_LET
                        || statement->kind == SOL_STATEMENT_VAR
                    ? statement->as.let_statement.value
                    : statement->kind == SOL_STATEMENT_ASSIGNMENT
                        ? statement->as.assignment.value
                    : statement->kind == SOL_STATEMENT_FAIL
                        ? statement->as.fail_statement.error
                    : statement->kind == SOL_STATEMENT_PANIC
                        ? statement->as.panic_statement.message
                    : statement->kind == SOL_STATEMENT_UNREACHABLE
                        ? SOL_AST_NONE
                    : statement->kind == SOL_STATEMENT_REQUIRE
                        ? statement->as.require_statement.fallback_block
                        : statement->as.expression;
                if (statement->kind == SOL_STATEMENT_ASSIGNMENT) {
                    sol_effect_expression(checker, statement->as.assignment.target);
                } else if (statement->kind == SOL_STATEMENT_WHILE) {
                    sol_effect_expression(
                        checker, statement->as.loop_statement.condition
                    );
                } else if (statement->kind == SOL_STATEMENT_REQUIRE) {
                    sol_effect_expression(
                        checker, statement->as.require_statement.condition
                    );
                }
                if (value != SOL_AST_NONE) sol_effect_expression(checker, value);
                if (statement->kind == SOL_STATEMENT_PANIC) {
                    sol_effect_panic(checker, statement);
                }
                statement_id = statement->next;
            }
            break;
        }
        case SOL_EXPR_TRY: {
            sol_effect_expression(checker, expression->as.try_expr.call);
            SolMatchArmId arm_id = expression->as.try_expr.first_arm;
            size_t traversed = 0;
            while (arm_id != SOL_AST_NONE) {
                if (arm_id >= checker->syntax->match_arm_count
                    || traversed++ >= checker->syntax->match_arm_count) {
                    checker->malformed = true;
                    break;
                }
                const SolMatchArm *arm = &checker->syntax->match_arms[arm_id];
                if (arm->guard != SOL_AST_NONE
                    && checker->mode == SOL_EFFECT_WALK_VALIDATE) {
                    SolEffectWalkMode saved_mode = checker->mode;
                    checker->mode = SOL_EFFECT_WALK_RECORD;
                    sol_effect_expression(checker, arm->guard);
                    checker->mode = saved_mode;
                }
                sol_effect_expression(checker, arm->value);
                arm_id = arm->next;
            }
            break;
        }
        case SOL_EXPR_COLLECTION:
            sol_effect_arguments(checker, expression->as.collection.first_element);
            break;
        case SOL_EXPR_ITERATION:
            sol_effect_expression(checker, expression->as.iteration.source);
            if (expression->as.iteration.range_end != SOL_AST_NONE) {
                sol_effect_expression(checker, expression->as.iteration.range_end);
            }
            sol_effect_expression(checker, expression->as.iteration.body);
            break;
        case SOL_EXPR_RESULT:
        case SOL_EXPR_OLD:
            checker->malformed = true;
            break;
        default:
            break;
    }
    --checker->depth;
}

static void sol_effect_walk_function(
    SolEffectChecker *checker,
    SolDefId function,
    SolEffectWalkMode mode
) {
    const SolSyntaxItem *item = &checker->syntax->items[function];
    if (item->body == SOL_AST_NONE) return;
    memset(
        checker->visited,
        0,
        checker->syntax->expression_count * sizeof(*checker->visited)
    );
    checker->current_function = function;
    checker->current_member = SOL_AST_NONE;
    checker->current_trait_method = SOL_AST_NONE;
    checker->mode = mode;
    checker->depth = 0;
    sol_effect_expression(checker, item->body);
}

static void sol_effect_walk_member(
    SolEffectChecker *checker,
    SolCapabilityMemberId member_id
) {
    const SolCapabilityMember *member = &checker->syntax->capability_members[member_id];
    if (member->body == SOL_AST_NONE) return;
    memset(
        checker->visited,
        0,
        checker->syntax->expression_count * sizeof(*checker->visited)
    );
    checker->current_function = member->owner_item;
    checker->current_member = member_id;
    checker->current_trait_method = SOL_AST_NONE;
    checker->mode = SOL_EFFECT_WALK_VALIDATE;
    checker->depth = 0;
    sol_effect_expression(checker, member->body);
}

static void sol_effect_walk_trait_method(
    SolEffectChecker *checker,
    SolTraitMethodId method_id
) {
    const SolTraitMethod *method = &checker->syntax->trait_methods[method_id];
    if (method->body == SOL_AST_NONE) return;
    memset(checker->visited, 0,
        checker->syntax->expression_count * sizeof(*checker->visited));
    checker->current_function = method->owner_item;
    checker->current_member = SOL_AST_NONE;
    checker->current_trait_method = method_id;
    checker->mode = SOL_EFFECT_WALK_VALIDATE;
    checker->depth = 0;
    sol_effect_expression(checker, method->body);
}

static bool sol_effect_schedule_owned_expression(
    SolEffectChecker *checker,
    SolDefId owner,
    SolExprId expression,
    unsigned char *states,
    SolEffectExpressionEntry *stack,
    size_t *stack_count
) {
    if (expression >= checker->syntax->expression_count) return false;
    if (states[expression] != 0) return false;
    states[expression] = 1;
    checker->expression_owners[expression] = owner;
    stack[(*stack_count)++] = (SolEffectExpressionEntry){
        .expression = expression,
    };
    return true;
}

static bool sol_effect_schedule_argument_expressions(
    SolEffectChecker *checker,
    SolDefId owner,
    SolExprId parent,
    SolArgumentId argument,
    unsigned char *states,
    SolExprId *argument_owners,
    SolEffectExpressionEntry *stack,
    size_t *stack_count
) {
    while (argument != SOL_AST_NONE) {
        if (argument_owners[argument] != SOL_AST_NONE) return false;
        argument_owners[argument] = parent;
        const SolArgument *current = &checker->syntax->arguments[argument];
        if (!sol_effect_schedule_owned_expression(
            checker,
            owner,
            current->value,
            states,
            stack,
            stack_count
        )) {
            return false;
        }
        argument = current->next;
    }
    return true;
}

static bool sol_effect_build_expression_owners(SolEffectChecker *checker) {
    size_t count = checker->syntax->expression_count;
    if (checker->syntax->item_count
            > SIZE_MAX - checker->syntax->capability_member_count
        || checker->syntax->item_count + checker->syntax->capability_member_count
            > SIZE_MAX - checker->syntax->trait_method_count
        || count > SIZE_MAX / sizeof(*checker->expression_owners)
        || count > SIZE_MAX / 2
        || count * 2 > SIZE_MAX / sizeof(SolEffectExpressionEntry)
        || checker->syntax->argument_count > SIZE_MAX / sizeof(SolExprId)
        || checker->syntax->statement_count > SIZE_MAX / sizeof(SolExprId)
        || checker->syntax->match_arm_count > SIZE_MAX / sizeof(SolExprId)) {
        return false;
    }
    size_t declared_roots = checker->syntax->item_count
        + checker->syntax->capability_member_count
        + checker->syntax->trait_method_count;
    /* Two roots for each contract line: its predicate and, for a `fails`
       guard line, its error. */
    if (checker->syntax->contract_condition_count > (SIZE_MAX - declared_roots) / 2) {
        return false;
    }
    declared_roots += 2 * checker->syntax->contract_condition_count;
    if (declared_roots > SIZE_MAX - count) return false;
    checker->expression_owners = malloc(count * sizeof(*checker->expression_owners));
    unsigned char *states = calloc(count, sizeof(*states));
    SolEffectExpressionEntry *stack = count == 0
        ? NULL
        : malloc(count * 2 * sizeof(*stack));
    SolExprId *argument_owners = malloc(
        checker->syntax->argument_count * sizeof(*argument_owners)
    );
    SolExprId *statement_owners = malloc(
        checker->syntax->statement_count * sizeof(*statement_owners)
    );
    SolExprId *arm_owners = malloc(
        checker->syntax->match_arm_count * sizeof(*arm_owners)
    );
    if ((count != 0
            && (checker->expression_owners == NULL || states == NULL || stack == NULL))
        || (checker->syntax->argument_count != 0 && argument_owners == NULL)
        || (checker->syntax->statement_count != 0 && statement_owners == NULL)
        || (checker->syntax->match_arm_count != 0 && arm_owners == NULL)) {
        free(states);
        free(stack);
        free(argument_owners);
        free(statement_owners);
        free(arm_owners);
        checker->allocation_failed = true;
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        checker->expression_owners[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->argument_count; ++index) {
        argument_owners[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->statement_count; ++index) {
        statement_owners[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < checker->syntax->match_arm_count; ++index) {
        arm_owners[index] = SOL_AST_NONE;
    }
    for (size_t root = 0; root < declared_roots + count; ++root) {
        SolDefId owner = SOL_AST_NONE;
        SolExprId root_expression;
        if (root < checker->syntax->item_count) {
            const SolSyntaxItem *item = &checker->syntax->items[root];
            if ((item->kind != SOL_ITEM_FUNCTION && item->kind != SOL_ITEM_TEST)
                || item->body == SOL_AST_NONE) continue;
            owner = root;
            root_expression = item->body;
        } else if (root < checker->syntax->item_count
            + checker->syntax->capability_member_count) {
            const SolCapabilityMember *member = &checker->syntax->capability_members[
                root - checker->syntax->item_count
            ];
            if (member->body == SOL_AST_NONE) continue;
            owner = member->owner_item;
            root_expression = member->body;
        } else if (root < checker->syntax->item_count
            + checker->syntax->capability_member_count
            + checker->syntax->trait_method_count) {
            const SolTraitMethod *method = &checker->syntax->trait_methods[
                root - checker->syntax->item_count
                    - checker->syntax->capability_member_count
            ];
            if (method->body == SOL_AST_NONE) continue;
            owner = method->owner_item;
            root_expression = method->body;
        } else if (root < declared_roots) {
            size_t slot = root - checker->syntax->item_count
                - checker->syntax->capability_member_count
                - checker->syntax->trait_method_count;
            const SolContractCondition *condition
                = &checker->syntax->contract_conditions[slot / 2];
            const SolContractClause *clause
                = &checker->syntax->contract_clauses[condition->owner_clause];
            owner = clause->owner_kind == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER
                ? checker->syntax->capability_members[clause->owner].owner_item
                : clause->owner_kind == SOL_CONTRACT_OWNER_TRAIT_METHOD
                ? checker->syntax->trait_methods[clause->owner].owner_item
                : clause->owner;
            /* Only a `fails` guard line has an error, and only a `fails`
               line that is an error pattern has no predicate. */
            root_expression = slot % 2 == 0 ? condition->expression : condition->error;
            if (root_expression == SOL_AST_NONE) continue;
        } else {
            root_expression = root - declared_roots;
            if (states[root_expression] != 0) continue;
        }
        size_t stack_count = 0;
        if (!sol_effect_schedule_owned_expression(
            checker,
            owner,
            root_expression,
            states,
            stack,
            &stack_count
        )) {
            goto invalid;
        }
        while (stack_count != 0) {
            SolEffectExpressionEntry entry = stack[--stack_count];
            SolExprId expression_id = entry.expression;
            if (entry.exiting) {
                states[expression_id] = 2;
                continue;
            }
            stack[stack_count++] = (SolEffectExpressionEntry){
                .expression = expression_id,
                .exiting = true,
            };
            const SolExpr *expression = &checker->syntax->expressions[expression_id];
            bool valid = true;
            switch (expression->kind) {
                case SOL_EXPR_UNARY:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.unary.operand,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_BINARY:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.binary.left,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.binary.right,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_CALL:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.call.callee,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_argument_expressions(
                        checker,
                        owner,
                        expression_id,
                        expression->as.call.first_argument,
                        states,
                        argument_owners,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_TYPE_APPLICATION:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.type_application.base,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_TUPLE:
                    valid = sol_effect_schedule_argument_expressions(
                        checker,
                        owner,
                        expression_id,
                        expression->as.tuple.first_element,
                        states,
                        argument_owners,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_FIELD:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.field.base,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_RECORD:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.record.type,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_argument_expressions(
                        checker,
                        owner,
                        expression_id,
                        expression->as.record.first_field,
                        states,
                        argument_owners,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_RECORD_UPDATE:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.record_update.base,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_argument_expressions(
                        checker,
                        owner,
                        expression_id,
                        expression->as.record_update.first_field,
                        states,
                        argument_owners,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_IF:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.if_expr.condition,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.if_expr.then_branch,
                        states,
                        stack,
                        &stack_count
                    ) && sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.if_expr.else_branch,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_MATCH: {
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.match_expr.scrutinee,
                        states,
                        stack,
                        &stack_count
                    );
                    SolMatchArmId arm = expression->as.match_expr.first_arm;
                    while (valid && arm != SOL_AST_NONE) {
                        if (arm_owners[arm] != SOL_AST_NONE) {
                            valid = false;
                            break;
                        }
                        arm_owners[arm] = expression_id;
                        const SolMatchArm *match_arm
                            = &checker->syntax->match_arms[arm];
                        if (match_arm->guard != SOL_AST_NONE) {
                            valid = sol_effect_schedule_owned_expression(
                                checker,
                                owner,
                                match_arm->guard,
                                states,
                                stack,
                                &stack_count
                            );
                        }
                        valid = valid && sol_effect_schedule_owned_expression(
                            checker,
                            owner,
                            match_arm->value,
                            states,
                            stack,
                            &stack_count
                        );
                        arm = match_arm->next;
                    }
                    break;
                }
                case SOL_EXPR_BLOCK: {
                    SolStatementId statement = expression->as.block.first_statement;
                    while (valid && statement != SOL_AST_NONE) {
                        if (statement_owners[statement] != SOL_AST_NONE) {
                            valid = false;
                            break;
                        }
                        statement_owners[statement] = expression_id;
                        const SolStatement *current = &checker->syntax->statements[statement];
                        SolExprId value = current->kind == SOL_STATEMENT_LOOP
                                || current->kind == SOL_STATEMENT_WHILE
                            ? current->as.loop_statement.body
                            : current->kind == SOL_STATEMENT_BREAK
                                    || current->kind == SOL_STATEMENT_CONTINUE
                                ? SOL_AST_NONE
                            : current->kind == SOL_STATEMENT_LET
                                || current->kind == SOL_STATEMENT_VAR
                            ? current->as.let_statement.value
                            : current->kind == SOL_STATEMENT_ASSIGNMENT
                                ? current->as.assignment.value
                            : current->kind == SOL_STATEMENT_FAIL
                                ? current->as.fail_statement.error
                            : current->kind == SOL_STATEMENT_PANIC
                                ? current->as.panic_statement.message
                            : current->kind == SOL_STATEMENT_UNREACHABLE
                                ? SOL_AST_NONE
                            : current->kind == SOL_STATEMENT_REQUIRE
                                ? current->as.require_statement.fallback_block
                                : current->as.expression;
                        if (current->kind == SOL_STATEMENT_ASSIGNMENT) {
                            valid = sol_effect_schedule_owned_expression(
                                checker, owner, current->as.assignment.target,
                                states, stack, &stack_count);
                        } else if (current->kind == SOL_STATEMENT_WHILE) {
                            valid = sol_effect_schedule_owned_expression(
                                checker, owner,
                                current->as.loop_statement.condition,
                                states, stack, &stack_count);
                        } else if (current->kind == SOL_STATEMENT_REQUIRE) {
                            valid = sol_effect_schedule_owned_expression(
                                checker, owner,
                                current->as.require_statement.condition,
                                states, stack, &stack_count);
                        }
                        if (valid && (current->kind == SOL_STATEMENT_LOOP
                                || current->kind == SOL_STATEMENT_WHILE)) {
                            SolLoopInvariantId invariant
                                = current->as.loop_statement.first_invariant;
                            size_t invariant_count = 0;
                            while (valid && invariant != SOL_AST_NONE) {
                                if (invariant >= checker->syntax->loop_invariant_count
                                    || invariant_count++
                                        >= checker->syntax->loop_invariant_count) {
                                    valid = false;
                                    break;
                                }
                                const SolLoopInvariant *invariant_entry
                                    = &checker->syntax->loop_invariants[invariant];
                                valid = sol_effect_schedule_owned_expression(
                                    checker, owner, invariant_entry->expression,
                                    states, stack, &stack_count);
                                invariant = invariant_entry->next;
                            }
                            SolExprId decreases
                                = current->as.loop_statement.decreases;
                            if (valid && decreases != SOL_AST_NONE) {
                                valid = sol_effect_schedule_owned_expression(
                                    checker, owner, decreases,
                                    states, stack, &stack_count);
                            }
                        }
                        valid = valid && (value == SOL_AST_NONE
                            || sol_effect_schedule_owned_expression(
                            checker,
                            owner,
                            value,
                            states,
                            stack,
                            &stack_count
                        ));
                        statement = current->next;
                    }
                    break;
                }
                case SOL_EXPR_TRY: {
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.try_expr.call,
                        states,
                        stack,
                        &stack_count
                    );
                    SolMatchArmId arm = expression->as.try_expr.first_arm;
                    while (valid && arm != SOL_AST_NONE) {
                        if (arm_owners[arm] != SOL_AST_NONE) {
                            valid = false;
                            break;
                        }
                        arm_owners[arm] = expression_id;
                        const SolMatchArm *recover_arm
                            = &checker->syntax->match_arms[arm];
                        if (recover_arm->guard != SOL_AST_NONE) {
                            valid = sol_effect_schedule_owned_expression(
                                checker,
                                owner,
                                recover_arm->guard,
                                states,
                                stack,
                                &stack_count
                            );
                        }
                        valid = valid && sol_effect_schedule_owned_expression(
                            checker,
                            owner,
                            recover_arm->value,
                            states,
                            stack,
                            &stack_count
                        );
                        arm = recover_arm->next;
                    }
                    break;
                }
                case SOL_EXPR_OLD:
                    valid = sol_effect_schedule_owned_expression(
                        checker,
                        owner,
                        expression->as.old_expression,
                        states,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_COLLECTION:
                    valid = sol_effect_schedule_argument_expressions(
                        checker,
                        owner,
                        expression_id,
                        expression->as.collection.first_element,
                        states,
                        argument_owners,
                        stack,
                        &stack_count
                    );
                    break;
                case SOL_EXPR_ITERATION:
                    valid = sol_effect_schedule_owned_expression(
                        checker, owner, expression->as.iteration.source,
                        states, stack, &stack_count
                    ) && (expression->as.iteration.range_end == SOL_AST_NONE
                        || sol_effect_schedule_owned_expression(
                            checker, owner, expression->as.iteration.range_end,
                            states, stack, &stack_count
                        )) && sol_effect_schedule_owned_expression(
                        checker, owner, expression->as.iteration.body,
                        states, stack, &stack_count
                    );
                    break;
                default:
                    break;
            }
            if (!valid) goto invalid;
        }
    }
    free(states);
    free(stack);
    free(argument_owners);
    free(statement_owners);
    free(arm_owners);
    return true;

invalid:
    free(states);
    free(stack);
    free(argument_owners);
    free(statement_owners);
    free(arm_owners);
    return false;
}

static bool sol_effect_allocate_table(SolEffectChecker *checker) {
    size_t function_count = checker->syntax->item_count;
    size_t member_count = checker->syntax->capability_member_count;
    size_t trait_method_count = checker->syntax->trait_method_count;
    if (!sol_resource_charge_arena(function_count)
        || !sol_resource_charge_arena(member_count)
        || !sol_resource_charge_arena(trait_method_count)
        || !sol_resource_charge_arena(checker->syntax->expression_count)) {
        checker->allocation_failed = true;
        return false;
    }
    SolEffectRow *functions = calloc(function_count, sizeof(*functions));
    SolEffectRow *members = calloc(member_count, sizeof(*members));
    SolEffectRow *trait_methods = calloc(trait_method_count, sizeof(*trait_methods));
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
        functions[index].effect_parameter = SOL_AST_NONE;
    }
    for (size_t index = 0; index < member_count; ++index) {
        members[index].effect_parameter = SOL_AST_NONE;
    }
    for (size_t index = 0; index < trait_method_count; ++index) {
        trait_methods[index].effect_parameter = SOL_AST_NONE;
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
        checker->effects->call_instantiations[index].call = SOL_AST_NONE;
        checker->effects->call_instantiations[index].function = SOL_AST_NONE;
        checker->effects->call_instantiations[index].parameter = SOL_AST_NONE;
    }
    return true;
}

static bool sol_effect_prepare_graph(SolEffectChecker *checker) {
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
        checker->first_outgoing[index] = SOL_AST_NONE;
        checker->first_incoming[index] = SOL_AST_NONE;
    }
    for (size_t index = 0; index < count; ++index) {
        if (checker->syntax->items[index].kind == SOL_ITEM_FUNCTION
            || checker->syntax->items[index].kind == SOL_ITEM_TEST) {
            sol_effect_walk_function(checker, index, SOL_EFFECT_WALK_GRAPH);
        }
    }
    return !checker->malformed && !checker->allocation_failed;
}

static size_t *sol_effect_find_components(
    SolEffectChecker *checker,
    size_t *component_count_out
) {
    size_t count = checker->syntax->item_count;
    if (count > SIZE_MAX / sizeof(SolDefId)
        || count > SIZE_MAX / sizeof(size_t)) {
        checker->allocation_failed = true;
        return NULL;
    }
    unsigned char *state = calloc(count, sizeof(*state));
    size_t *component = malloc(count * sizeof(*component));
    SolDefId *order = count == 0 ? NULL : malloc(count * sizeof(*order));
    SolDefId *stack = count == 0 ? NULL : malloc(count * sizeof(*stack));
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
    for (size_t index = 0; index < count; ++index) component[index] = SOL_AST_NONE;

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
            if (edge == SOL_AST_NONE) {
                SolDefId finished = stack[top];
                state[finished] = 2;
                order[order_count++] = finished;
                --stack_count;
                continue;
            }
            edge_stack[top] = checker->edges[edge].next_outgoing;
            SolDefId target = checker->edges[edge].to;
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
        SolDefId root = order[--order_count];
        if (component[root] != SOL_AST_NONE) continue;
        size_t stack_count = 1;
        stack[0] = root;
        component[root] = component_count;
        while (stack_count != 0) {
            SolDefId current = stack[--stack_count];
            size_t edge = checker->first_incoming[current];
            while (edge != SOL_AST_NONE) {
                SolDefId source = checker->edges[edge].from;
                if (component[source] == SOL_AST_NONE) {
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

static void sol_effect_infer_functions(
    SolEffectChecker *checker,
    const size_t *components,
    size_t component_count
) {
    size_t count = checker->syntax->item_count;
    if (component_count == SIZE_MAX
        || component_count > SIZE_MAX / sizeof(size_t)
        || count > SIZE_MAX / sizeof(SolDefId)) {
        checker->allocation_failed = true;
        return;
    }
    size_t *component_offsets = calloc(component_count + 1, sizeof(*component_offsets));
    size_t *component_cursors = component_count == 0
        ? NULL : malloc(component_count * sizeof(*component_cursors));
    SolDefId *component_members = count == 0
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
    for (SolDefId index = 0; index < count; ++index) {
        size_t component = components[index];
        component_members[component_cursors[component]++] = index;
    }
    for (size_t index = 0; index < count; ++index) {
        const SolSyntaxItem *item = &checker->syntax->items[index];
        if ((item->kind == SOL_ITEM_FUNCTION || item->kind == SOL_ITEM_TEST)
            && !item->has_effect_clause
            && !item->is_public) {
            checker->effects->functions[index].inferred = true;
            /* The errors an inferred function can fail with were inferred
               from its body by the type checker. */
            const SolType *errors = NULL;
            size_t error_count = 0;
            if (index >= checker->types->function_error_count
                || !sol_type_error_set(checker->types,
                    checker->types->function_errors[index], &errors, &error_count)) {
                checker->malformed = true;
                break;
            }
            for (size_t error = 0; error < error_count; ++error) {
                sol_effect_row_append(checker, &checker->effects->functions[index],
                    (SolEffectAtom){
                        .name = item->name,
                        .span = item->name,
                        .argument_kind = SOL_EFFECT_ATOM_ERROR,
                        .parameter = SOL_AST_NONE,
                        .error = errors[error],
                    });
            }
        }
    }

    while (component_count != 0 && !checker->malformed
        && !checker->allocation_failed) {
        size_t component = --component_count;
        bool changed;
        do {
            changed = false;
            for (size_t member = component_offsets[component];
                member < component_offsets[component + 1];
                ++member) {
                SolDefId index = component_members[member];
                const SolSyntaxItem *item = &checker->syntax->items[index];
                if ((item->kind != SOL_ITEM_FUNCTION && item->kind != SOL_ITEM_TEST)
                    || item->has_effect_clause || item->is_public) {
                    continue;
                }
                SolEffectRow *row = &checker->effects->functions[index];
                size_t previous_count = row->count;
                sol_effect_walk_function(checker, index, SOL_EFFECT_WALK_INFER);
                if (row->count != previous_count) changed = true;
            }
        } while (changed && !checker->malformed && !checker->allocation_failed);
    }
    free(component_offsets);
    free(component_cursors);
    free(component_members);
}

static void sol_effect_validate_function_coercions(SolEffectChecker *checker) {
    for (size_t index = 0; index < checker->types->function_coercion_count; ++index) {
        const SolFunctionCoercion *coercion
            = &checker->types->function_coercions[index];
        SolType actual = checker->types->expressions[coercion->expression];
        const SolEffectAtom *actual_atoms;
        size_t actual_count;
        if (actual.kind == SOL_TYPE_FUNCTION) {
            actual_atoms = checker->effects->functions[actual.definition].atoms;
            actual_count = checker->effects->functions[actual.definition].count;
        } else if (actual.kind == SOL_TYPE_CAPABILITY_OPERATION) {
            actual_atoms = checker->effects->capability_members[actual.definition].atoms;
            actual_count = checker->effects->capability_members[actual.definition].count;
        } else {
            checker->malformed = true;
            return;
        }
        const SolFunctionType *expected_function = &checker->types->function_types[
            coercion->expected.definition
        ];
        const SolEffectSet *expected = &expected_function->effects;
        bool reported = false;
        for (size_t atom = 0; atom < actual_count; ++atom) {
            if (actual_atoms[atom].argument_kind == SOL_EFFECT_ATOM_PARAMETER
                || actual_atoms[atom].argument_kind == SOL_EFFECT_ATOM_SELF) {
                if (!reported) {
                    sol_effect_error(
                        checker,
                        "SOL-EFFECT-007",
                        checker->syntax->expressions[coercion->expression].span,
                        "function value has authority-dependent effects that a closed callback type cannot represent"
                    );
                    reported = true;
                }
                continue;
            }
            bool found = false;
            for (size_t candidate = 0; candidate < expected->count; ++candidate) {
                if (sol_effect_atom_equal(
                    checker,
                    &actual_atoms[atom],
                    &expected->atoms[candidate]
                )) {
                    found = true;
                    break;
                }
            }
            if (!found && expected_function->effect_parameter == SOL_AST_NONE
                && !reported) {
                sol_effect_error(
                    checker,
                    "SOL-EFFECT-006",
                    checker->syntax->expressions[coercion->expression].span,
                    "function value performs effects not permitted by the expected callback type"
                );
                reported = true;
            }
        }
    }
}

static bool sol_effect_type_uses_parameter(
    const SolEffectChecker *checker,
    SolType type,
    SolEffectParameterId parameter,
    size_t depth
) {
    if (depth >= 256) return true;
    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE) {
        if (type.definition >= checker->types->function_type_count) return true;
        const SolFunctionType *function = &checker->types->function_types[type.definition];
        if (function->effect_parameter == parameter
            || sol_effect_type_uses_parameter(
                checker, function->result, parameter, depth + 1
            )) return true;
        for (size_t index = 0; index < function->parameter_count; ++index) {
            if (sol_effect_type_uses_parameter(
                checker, function->parameters[index], parameter, depth + 1
            )) return true;
        }
        return false;
    }
    if (type.kind != SOL_TYPE_APPLICATION) return false;
    const SolType *arguments = NULL;
    size_t count = 0;
    if (!sol_type_application_arguments(
        checker->types, type, &arguments, &count
    )) return true;
    for (size_t index = 0; index < count; ++index) {
        if (sol_effect_type_uses_parameter(
            checker, arguments[index], parameter, depth + 1
        )) return true;
    }
    return false;
}

bool sol_effect_check(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    SolEffectTable *effects,
    SolDiagnostics *diagnostics
) {
    if (diagnostics == NULL) return false;
    if (source == NULL || source->text == NULL || syntax == NULL || hir == NULL || types == NULL
        || effects == NULL) {
        sol_diagnostics_add(
            diagnostics,
            "SOL-INTERNAL-004",
            SOL_SEVERITY_ERROR,
            (SolSpan){0},
            "null compiler input passed to effect checking"
        );
        return false;
    }
    SolEffectChecker checker = {
        .source = source,
        .syntax = syntax,
        .hir = hir,
        .types = types,
        .effects = effects,
        .diagnostics = diagnostics,
        .current_member = SOL_AST_NONE,
        .current_trait_method = SOL_AST_NONE,
    };
    bool valid_inputs = effects->functions == NULL && effects->function_count == 0
        && effects->capability_members == NULL && effects->capability_member_count == 0
        && effects->trait_methods == NULL && effects->trait_method_count == 0
        && effects->call_instantiations == NULL
        && effects->call_instantiation_count == 0
        && effects->call_instantiation_capacity == 0
        && effects->call_arguments == NULL && effects->call_argument_count == 0
        && effects->call_argument_capacity == 0
        && effects->call_rows == NULL && effects->call_row_count == 0
        && effects->call_row_capacity == 0;
    if (!valid_inputs) {
        sol_effect_error(
            &checker,
            "SOL-INTERNAL-004",
            (SolSpan){0},
            "non-empty output table passed to effect checking"
        );
        return false;
    }
    if (!sol_effect_build_expression_owners(&checker)
        || !sol_effect_allocate_table(&checker)) {
        free(checker.expression_owners);
        return false;
    }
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
            const SolSyntaxItem *item = &syntax->items[index];
            if (item->kind != SOL_ITEM_FUNCTION && item->kind != SOL_ITEM_TEST) continue;
            SolEffectRow *row = &effects->functions[index];
            sol_effect_validate_and_normalize_row(
                &checker,
                item->first_effect,
                item->span,
                SOL_EFFECT_OWNER_ITEM,
                index,
                item->first_parameter,
                false,
                row
            );
            if (item->first_effect_parameter != SOL_AST_NONE) {
                SolEffectParameterId effect_parameter = item->first_effect_parameter;
                bool input_determined = false;
                SolParameterId parameter = item->first_parameter;
                while (parameter != SOL_AST_NONE) {
                    SolType type = types->declared_types[
                        syntax->parameters[parameter].type_id
                    ];
                    if (type.kind == SOL_TYPE_FUNCTION_SIGNATURE
                        && type.definition < types->function_type_count
                        && types->function_types[type.definition].effect_parameter
                            == effect_parameter) input_determined = true;
                    parameter = syntax->parameters[parameter].next;
                }
                bool output_use = sol_effect_type_uses_parameter(
                    &checker,
                    types->definitions[index],
                    effect_parameter,
                    0
                );
                if (!item->has_effect_clause || row->effect_parameter != effect_parameter) {
                    sol_effect_error(
                        &checker,
                        "SOL-EFFECT-008",
                        syntax->effect_parameters[effect_parameter].name,
                        "an effect parameter must occur in its owning function's explicit row"
                    );
                }
                if (!input_determined || output_use) {
                    sol_effect_error(
                        &checker,
                        "SOL-EFFECT-008",
                        syntax->effect_parameters[effect_parameter].name,
                        output_use
                            ? "an effect parameter cannot occur in a result type"
                            : "an effect parameter must be determined by a callback parameter"
                    );
                }
            } else if (row->effect_parameter != SOL_AST_NONE) {
                checker.malformed = true;
            }
            if (item->is_public && !item->has_effect_clause) {
                sol_effect_error(
                    &checker,
                    "SOL-EFFECT-005",
                    item->span,
                    "public functions must declare an explicit effects clause"
                );
            }
        }
        for (size_t index = 0; index < syntax->capability_member_count; ++index) {
            const SolCapabilityMember *member = &syntax->capability_members[index];
            SolEffectRow *row = &effects->capability_members[index];
            sol_effect_validate_and_normalize_row(
                &checker,
                member->first_effect,
                member->span,
                SOL_EFFECT_OWNER_CAPABILITY_MEMBER,
                index,
                member->first_parameter,
                true,
                row
            );
            if (!member->has_effect_clause) {
                sol_effect_error(
                    &checker,
                    "SOL-EFFECT-005",
                    member->span,
                    "capability members must declare an explicit effects clause"
                );
            }
        }
        for (size_t index = 0; index < syntax->trait_method_count; ++index) {
            const SolTraitMethod *method = &syntax->trait_methods[index];
            SolEffectRow *row = &effects->trait_methods[index];
            sol_effect_validate_and_normalize_row(
                &checker,
                method->first_effect,
                method->span,
                SOL_EFFECT_OWNER_TRAIT_METHOD,
                index,
                method->first_parameter,
                false,
                row
            );
            if (!method->has_effect_clause) {
                sol_effect_error(&checker, "SOL-EFFECT-005", method->span,
                    "trait and implementation methods require explicit effects");
            }
            SolEffectId syntax_effect = method->first_effect;
            while (syntax_effect != SOL_AST_NONE) {
                const SolEffect *entry = &syntax->effects[syntax_effect];
                bool dependent = entry->has_argument && !entry->is_fails
                    && sol_effect_span_text_equal(source, entry->argument, "Self");
                SolParameterId parameter = method->first_parameter;
                while (!dependent && parameter != SOL_AST_NONE) {
                    dependent = entry->has_argument && !entry->is_fails
                        && sol_effect_span_equal(
                        source, entry->argument, syntax->parameters[parameter].name
                    );
                    parameter = syntax->parameters[parameter].next;
                }
                if (dependent) {
                    sol_effect_error(&checker, "SOL-EFFECT-009", entry->span,
                        "trait method effects cannot depend on parameters or Self");
                }
                syntax_effect = entry->next;
            }
            for (size_t atom = 0; atom < row->count; ++atom) {
                if (row->atoms[atom].argument_kind == SOL_EFFECT_ATOM_PARAMETER
                    || row->atoms[atom].argument_kind == SOL_EFFECT_ATOM_SELF) {
                    sol_effect_error(&checker, "SOL-EFFECT-009", row->atoms[atom].span,
                        "trait method effects cannot depend on parameters or Self");
                }
            }
        }
        for (SolDefId item = 0; item < syntax->item_count; ++item) {
            if (syntax->items[item].kind != SOL_ITEM_IMPLEMENTATION
                || hir->trait_resolutions[item].kind != SOL_RESOLUTION_DEFINITION) continue;
            SolDefId trait = hir->trait_resolutions[item].target;
            SolTraitMethodId method = syntax->items[item].first_trait_method;
            while (method != SOL_AST_NONE) {
                SolTraitMethodId requirement = syntax->items[trait].first_trait_method;
                while (requirement != SOL_AST_NONE && !sol_effect_span_equal(
                    source, syntax->trait_methods[requirement].name,
                    syntax->trait_methods[method].name
                )) requirement = syntax->trait_methods[requirement].next;
                /* An implementation method may do less than the trait's
                   method, never more: a call through a bound is charged the
                   trait's row. */
                if (requirement != SOL_AST_NONE) {
                    const SolEffectRow *actual = &effects->trait_methods[method];
                    const SolEffectRow *expected = &effects->trait_methods[requirement];
                    for (size_t atom = 0; atom < actual->count; ++atom) {
                        if (!sol_effect_row_contains(&checker, expected, &actual->atoms[atom])) {
                            sol_effect_error(&checker, "SOL-EFFECT-009", actual->atoms[atom].span,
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
        for (SolDefId item = 0; item < syntax->item_count; ++item) {
            if (syntax->items[item].kind != SOL_ITEM_CAPABILITY
                || hir->trait_resolutions[item].kind != SOL_RESOLUTION_DEFINITION) continue;
            SolDefId interface = hir->trait_resolutions[item].target;
            for (SolCapabilityMemberId member = syntax->items[item].first_member;
                member != SOL_AST_NONE; member = syntax->capability_members[member].next) {
                SolCapabilityMemberId required = syntax->items[interface].first_member;
                while (required != SOL_AST_NONE && !sol_effect_span_equal(source,
                    syntax->capability_members[required].name,
                    syntax->capability_members[member].name)) {
                    required = syntax->capability_members[required].next;
                }
                if (required == SOL_AST_NONE) continue;
                const SolEffectRow *actual = &effects->capability_members[member];
                for (size_t atom = 0; atom < actual->count; ++atom) {
                    SolEffectAtom mapped = actual->atoms[atom];
                    if (mapped.argument_kind == SOL_EFFECT_ATOM_PARAMETER) {
                        SolParameterId from = syntax->capability_members[member].first_parameter;
                        SolParameterId to = syntax->capability_members[required].first_parameter;
                        while (from != SOL_AST_NONE && to != SOL_AST_NONE
                            && from != mapped.parameter) {
                            from = syntax->parameters[from].next;
                            to = syntax->parameters[to].next;
                        }
                        mapped.parameter = from == SOL_AST_NONE ? SOL_AST_NONE : to;
                    }
                    if (!sol_effect_row_contains(&checker,
                        &effects->capability_members[required], &mapped)) {
                        sol_effect_error(&checker, "SOL-EFFECT-011", actual->atoms[atom].span,
                            "an operation cannot have an effect the interface's operation "
                            "does not declare");
                    }
                }
            }
        }
    }

    if (!checker.malformed && !checker.allocation_failed
        && sol_effect_prepare_graph(&checker)) {
        size_t component_count = 0;
        size_t *components = sol_effect_find_components(&checker, &component_count);
        if (!checker.allocation_failed) {
            sol_effect_infer_functions(&checker, components, component_count);
            if (!checker.malformed && !checker.allocation_failed) {
                sol_effect_validate_function_coercions(&checker);
            }
            if (!checker.malformed && !checker.allocation_failed) {
                for (SolExprId expression = 0;
                    expression < syntax->expression_count;
                    ++expression) {
                    if (syntax->expressions[expression].kind != SOL_EXPR_CALL) continue;
                    SolDefId owner = checker.expression_owners[expression];
                    if (owner >= syntax->item_count) {
                        checker.malformed = true;
                        break;
                    }
                    checker.current_function = owner;
                    checker.current_member = SOL_AST_NONE;
                    checker.current_trait_method = SOL_AST_NONE;
                    checker.mode = SOL_EFFECT_WALK_RECORD;
                    sol_effect_process_call(&checker, &syntax->expressions[expression]);
                }
            }
        }
        free(components);
        if (!checker.malformed && !checker.allocation_failed) {
            for (size_t index = 0; index < syntax->item_count; ++index) {
                const SolSyntaxItem *item = &syntax->items[index];
                if (item->kind == SOL_ITEM_FUNCTION && item->has_effect_clause) {
                    sol_effect_walk_function(&checker, index, SOL_EFFECT_WALK_VALIDATE);
                }
            }
            for (size_t index = 0; index < syntax->capability_member_count; ++index) {
                if (syntax->capability_members[index].body != SOL_AST_NONE) {
                    sol_effect_walk_member(&checker, index);
                }
            }
            for (size_t index = 0; index < syntax->trait_method_count; ++index) {
                if (syntax->trait_methods[index].body != SOL_AST_NONE) {
                    sol_effect_walk_trait_method(&checker, index);
                }
            }
            for (size_t arm = 0; arm < syntax->match_arm_count; ++arm) {
                if (syntax->match_arms[arm].guard != SOL_AST_NONE
                    && !sol_contract_validate_guard(source, syntax, hir, types,
                        effects, syntax->match_arms[arm].guard, diagnostics)) {
                    checker.malformed = diagnostics->allocation_failed;
                    break;
                }
            }
            /* The body of a quantifier is as pure as a guard. One written in
               a guard, a contract or another quantifier is checked with it. */
            for (size_t index = 0; index < syntax->expression_count; ++index) {
                const SolExpr *quantifier = &syntax->expressions[index];
                if (quantifier->kind != SOL_EXPR_ITERATION
                    || quantifier->as.iteration.kind == SOL_ITERATION_FOR
                    || sol_effect_span_checked_pure(syntax, index)) continue;
                if (!sol_contract_validate_guard(source, syntax, hir, types, effects,
                        quantifier->as.iteration.body, diagnostics)) {
                    checker.malformed = diagnostics->allocation_failed;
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
    free(checker.expression_owners);
    if (checker.malformed) {
        sol_effect_error(
            &checker,
            "SOL-INTERNAL-004",
            (SolSpan){0},
            "malformed syntax encountered during effect checking"
        );
    }
    return !checker.malformed
        && !checker.allocation_failed
        && !diagnostics->allocation_failed;
}
