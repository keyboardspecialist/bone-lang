#include "bone/parser.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef enum {
    BONE_PARSER_CONTRACT_NONE,
    BONE_PARSER_CONTRACT_REQUIRES,
    BONE_PARSER_CONTRACT_ENSURES,
    BONE_PARSER_CONTRACT_FAILS,
} BoneParserContractContext;

/* The predicate outside a contract clause being parsed, innermost first: the
   body of a quantifier, a `match` or `recover` guard, or a loop's `invariant`
   or `decreases` clause. */
typedef enum {
    BONE_PARSER_PREDICATE_NONE,
    BONE_PARSER_PREDICATE_QUANTIFIER,
    BONE_PARSER_PREDICATE_MATCH_GUARD,
    BONE_PARSER_PREDICATE_RECOVER_GUARD,
    BONE_PARSER_PREDICATE_INVARIANT,
    BONE_PARSER_PREDICATE_DECREASES,
} BoneParserPredicate;

typedef struct {
    const BoneSource *source;
    const BoneTokens *tokens;
    BoneSyntaxTree *tree;
    BoneDiagnostics *diagnostics;
    size_t cursor;
    size_t type_depth;
    size_t expression_depth;
    size_t loop_depth;
    /* One past the index of an 'if' token that begins an expression statement
       and may therefore omit 'else'; zero when there is none. */
    size_t statement_if;
    BoneParserContractContext contract_context;
    /* One past the index of the token that begins the value of the `match`
       or `recover` arm being parsed; zero outside an arm value. */
    size_t arm_value_start;
    bool suppress_record_literal;
    /* Parsing the pattern of an `is` test where a record literal is
       suppressed: a `{` after its name is the block that follows. */
    bool suppress_record_pattern;
    /* Parsing a predicate other than a contract clause, which is as pure
       as one: the statements that stop or repeat are not allowed there. */
    BoneParserPredicate predicate;
    /* The declaration being parsed is annotated @intrinsic: the compiler
       supplies its implementation, so a function has no body. */
    bool intrinsic_declaration;
    /* Inside a capability that implements an interface: its operations
       take no `requires`, since the interface's is the whole precondition. */
    bool implementing_interface;
    /* The token that begins the call argument being parsed, and the operand
       of an `inout` written there with its marker, which the argument takes
       when the operand is the whole argument. */
    size_t argument_start;
    BoneExprId marked_argument;
    BoneSpan argument_marker;
    /* The lambdas of the declaration being parsed, which become items after
       it (see BoneSyntaxItem.is_lambda), innermost first. */
    BoneSyntaxItem *lambdas;
    size_t lambda_count;
    size_t lambda_capacity;
    /* Parsing a lambda written in a contract clause, whose body cannot read
       the clause's `result` or `old(...)`. */
    bool lambda_in_contract;
    bool allocation_failed;
} BoneParser;

void bone_syntax_tree_init(BoneSyntaxTree *tree) {
    memset(tree, 0, sizeof(*tree));
}

void bone_syntax_tree_free(BoneSyntaxTree *tree) {
    free(tree->imports);
    free(tree->items);
    free(tree->expressions);
    free(tree->statements);
    free(tree->loop_invariants);
    free(tree->arguments);
    free(tree->parameters);
    free(tree->types);
    free(tree->type_arguments);
    free(tree->type_parameters);
    free(tree->effect_parameters);
    free(tree->fields);
    free(tree->variants);
    free(tree->patterns);
    free(tree->pattern_bindings);
    free(tree->match_arms);
    free(tree->effects);
    free(tree->capability_members);
    free(tree->trait_methods);
    free(tree->contract_clauses);
    free(tree->contract_conditions);
    free(tree->list_ends);
    memset(tree, 0, sizeof(*tree));
}

static size_t bone_parser_significant_index(BoneParser *parser) {
    while (parser->cursor < parser->tokens->count
        && bone_token_is_trivia(parser->tokens->items[parser->cursor].kind)) {
        ++parser->cursor;
    }
    return parser->cursor;
}

static BoneToken bone_parser_current(BoneParser *parser) {
    size_t index = bone_parser_significant_index(parser);
    if (index >= parser->tokens->count) {
        return (BoneToken){
            .kind = BONE_TOKEN_EOF,
            .span = {.start = parser->source->length, .end = parser->source->length},
        };
    }
    return parser->tokens->items[index];
}

static BoneTokenKind bone_parser_kind(BoneParser *parser) {
    return bone_parser_current(parser).kind;
}

static BoneTokenKind bone_parser_peek_kind(BoneParser *parser, size_t distance) {
    size_t index = bone_parser_significant_index(parser);
    while (index < parser->tokens->count) {
        BoneTokenKind kind = parser->tokens->items[index].kind;
        if (!bone_token_is_trivia(kind)) {
            if (distance == 0) {
                return kind;
            }
            --distance;
        }
        ++index;
    }
    return BONE_TOKEN_EOF;
}

/* Whether the significant token `distance` after the current one is an
   identifier spelled `text`: a word with meaning only in that position. */
static bool bone_parser_peek_word(BoneParser *parser, size_t distance, const char *text) {
    size_t index = bone_parser_significant_index(parser);
    while (index < parser->tokens->count) {
        BoneToken token = parser->tokens->items[index];
        if (!bone_token_is_trivia(token.kind)) {
            if (distance == 0) {
                return token.kind == BONE_TOKEN_IDENTIFIER
                    && bone_token_text_equal(parser->source, token, text);
            }
            --distance;
        }
        ++index;
    }
    return false;
}

static BoneToken bone_parser_advance(BoneParser *parser) {
    BoneToken token = bone_parser_current(parser);
    if (parser->cursor < parser->tokens->count) {
        ++parser->cursor;
    }
    return token;
}

/* The end of the last token consumed: a parenthesized expression's own span
   leaves out its parentheses, so source text is cut at tokens instead. */
static size_t bone_parser_consumed_end(const BoneParser *parser) {
    size_t index = parser->cursor;
    while (index > 0 && bone_token_is_trivia(parser->tokens->items[index - 1].kind)) --index;
    return index == 0 ? 0 : parser->tokens->items[index - 1].span.end;
}

static bool bone_parser_match(BoneParser *parser, BoneTokenKind kind) {
    if (bone_parser_kind(parser) != kind) {
        return false;
    }
    bone_parser_advance(parser);
    return true;
}

static void bone_parser_error(BoneParser *parser, const char *code, BoneToken token, const char *message) {
    bone_diagnostics_add(
        parser->diagnostics,
        code,
        BONE_SEVERITY_ERROR,
        token.span,
        "%s; found %s",
        message,
        bone_token_kind_name(token.kind)
    );
}

static bool bone_parser_expect(BoneParser *parser, BoneTokenKind kind, const char *message) {
    BoneToken token = bone_parser_current(parser);
    if (token.kind == kind) {
        bone_parser_advance(parser);
        return true;
    }
    bone_parser_error(parser, "BONE-PARSE-001", token, message);
    return false;
}

static bool bone_parser_expect_identifier_text(
    BoneParser *parser,
    const char *text,
    const char *message
) {
    BoneToken token = bone_parser_current(parser);
    if (token.kind == BONE_TOKEN_IDENTIFIER
        && bone_token_text_equal(parser->source, token, text)) {
        bone_parser_advance(parser);
        return true;
    }
    bone_parser_error(parser, "BONE-PARSE-016", token, message);
    if (token.kind != BONE_TOKEN_EOF) bone_parser_advance(parser);
    return false;
}

static bool bone_parser_add_item(BoneParser *parser, BoneSyntaxItem item) {
    if (parser->tree->item_count == parser->tree->item_capacity) {
        if (parser->tree->item_capacity > SIZE_MAX / 2) {
            parser->allocation_failed = true;
            return false;
        }
        size_t capacity = parser->tree->item_capacity == 0 ? 8 : parser->tree->item_capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*parser->tree->items)) {
            parser->allocation_failed = true;
            return false;
        }
        if (!bone_resource_charge_arena(capacity - parser->tree->item_capacity)) {
            parser->allocation_failed = true;
            return false;
        }
        BoneSyntaxItem *items = realloc(parser->tree->items, capacity * sizeof(*items));
        if (items == NULL) {
            parser->allocation_failed = true;
            return false;
        }
        parser->tree->items = items;
        parser->tree->item_capacity = capacity;
    }
    parser->tree->items[parser->tree->item_count++] = item;
    return true;
}

static void *bone_parser_grow(
    BoneParser *parser,
    void *items,
    size_t *capacity,
    size_t element_size
) {
    if (*capacity > SIZE_MAX / 2) {
        parser->allocation_failed = true;
        return NULL;
    }
    size_t new_capacity = *capacity == 0 ? 32 : *capacity * 2;
    if (new_capacity > SIZE_MAX / element_size) {
        parser->allocation_failed = true;
        return NULL;
    }
    if (!bone_resource_charge_arena(new_capacity - *capacity)) {
        parser->allocation_failed = true;
        return NULL;
    }
    void *grown = realloc(items, new_capacity * element_size);
    if (grown == NULL) {
        parser->allocation_failed = true;
        return NULL;
    }
    *capacity = new_capacity;
    return grown;
}

/* Consumes the closing delimiter of a comma-separated list after an item or a
   trailing comma, recording its token index for the formatter's trailing-comma
   rule. */
static bool bone_parser_match_list_end(BoneParser *parser, BoneTokenKind closing) {
    if (!bone_parser_match(parser, closing)) return false;
    BoneSyntaxTree *tree = parser->tree;
    if (tree->list_end_count == tree->list_end_capacity) {
        size_t *list_ends = bone_parser_grow(
            parser,
            tree->list_ends,
            &tree->list_end_capacity,
            sizeof(*tree->list_ends)
        );
        if (list_ends == NULL) return true;
        tree->list_ends = list_ends;
    }
    tree->list_ends[tree->list_end_count++] = parser->cursor - 1;
    return true;
}

static bool bone_parser_add_import(BoneParser *parser, BoneImport import) {
    if (parser->tree->import_count == parser->tree->import_capacity) {
        BoneImport *imports = bone_parser_grow(
            parser,
            parser->tree->imports,
            &parser->tree->import_capacity,
            sizeof(*parser->tree->imports)
        );
        if (imports == NULL) return false;
        parser->tree->imports = imports;
    }
    parser->tree->imports[parser->tree->import_count++] = import;
    return true;
}

static BoneExprId bone_parser_add_expression(BoneParser *parser, BoneExpr expression) {
    if (parser->tree->expression_count == parser->tree->expression_capacity) {
        BoneExpr *expressions = bone_parser_grow(
            parser,
            parser->tree->expressions,
            &parser->tree->expression_capacity,
            sizeof(*parser->tree->expressions)
        );
        if (expressions == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->expressions = expressions;
    }
    BoneExprId id = parser->tree->expression_count++;
    parser->tree->expressions[id] = expression;
    return id;
}

static BoneStatementId bone_parser_add_statement(BoneParser *parser, BoneStatement statement) {
    if (parser->tree->statement_count == parser->tree->statement_capacity) {
        BoneStatement *statements = bone_parser_grow(
            parser,
            parser->tree->statements,
            &parser->tree->statement_capacity,
            sizeof(*parser->tree->statements)
        );
        if (statements == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->statements = statements;
    }
    BoneStatementId id = parser->tree->statement_count++;
    parser->tree->statements[id] = statement;
    return id;
}

static BoneLoopInvariantId bone_parser_add_loop_invariant(
    BoneParser *parser,
    BoneLoopInvariant invariant
) {
    if (parser->tree->loop_invariant_count == parser->tree->loop_invariant_capacity) {
        BoneLoopInvariant *invariants = bone_parser_grow(
            parser,
            parser->tree->loop_invariants,
            &parser->tree->loop_invariant_capacity,
            sizeof(*parser->tree->loop_invariants)
        );
        if (invariants == NULL) return BONE_AST_NONE;
        parser->tree->loop_invariants = invariants;
    }
    BoneLoopInvariantId id = parser->tree->loop_invariant_count++;
    parser->tree->loop_invariants[id] = invariant;
    return id;
}

static BoneArgumentId bone_parser_add_argument(BoneParser *parser, BoneArgument argument) {
    if (parser->tree->argument_count == parser->tree->argument_capacity) {
        BoneArgument *arguments = bone_parser_grow(
            parser,
            parser->tree->arguments,
            &parser->tree->argument_capacity,
            sizeof(*parser->tree->arguments)
        );
        if (arguments == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->arguments = arguments;
    }
    BoneArgumentId id = parser->tree->argument_count++;
    parser->tree->arguments[id] = argument;
    return id;
}

static BoneParameterId bone_parser_add_parameter(BoneParser *parser, BoneParameter parameter) {
    if (parser->tree->parameter_count == parser->tree->parameter_capacity) {
        BoneParameter *parameters = bone_parser_grow(
            parser,
            parser->tree->parameters,
            &parser->tree->parameter_capacity,
            sizeof(*parser->tree->parameters)
        );
        if (parameters == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->parameters = parameters;
    }
    BoneParameterId id = parser->tree->parameter_count++;
    parser->tree->parameters[id] = parameter;
    return id;
}

static BoneTypeId bone_parser_add_type(BoneParser *parser, BoneSyntaxType type) {
    if (parser->tree->type_count == parser->tree->type_capacity) {
        BoneSyntaxType *types = bone_parser_grow(
            parser,
            parser->tree->types,
            &parser->tree->type_capacity,
            sizeof(*parser->tree->types)
        );
        if (types == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->types = types;
    }
    BoneTypeId id = parser->tree->type_count++;
    parser->tree->types[id] = type;
    return id;
}

static bool bone_parser_effect_clause(
    BoneParser *parser,
    BoneEffectOwnerKind owner_kind,
    size_t owner,
    BoneEffectId *first_effect
);
static bool bone_parser_is_declaration_start(BoneTokenKind kind);

static BoneTypeArgumentId bone_parser_add_type_argument(
    BoneParser *parser,
    BoneTypeArgument argument
) {
    if (parser->tree->type_argument_count == parser->tree->type_argument_capacity) {
        BoneTypeArgument *arguments = bone_parser_grow(
            parser,
            parser->tree->type_arguments,
            &parser->tree->type_argument_capacity,
            sizeof(*parser->tree->type_arguments)
        );
        if (arguments == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->type_arguments = arguments;
    }
    BoneTypeArgumentId id = parser->tree->type_argument_count++;
    parser->tree->type_arguments[id] = argument;
    return id;
}

static BoneTypeParameterId bone_parser_add_type_parameter(
    BoneParser *parser,
    BoneTypeParameter parameter
) {
    if (parser->tree->type_parameter_count == parser->tree->type_parameter_capacity) {
        BoneTypeParameter *parameters = bone_parser_grow(
            parser,
            parser->tree->type_parameters,
            &parser->tree->type_parameter_capacity,
            sizeof(*parser->tree->type_parameters)
        );
        if (parameters == NULL) return BONE_AST_NONE;
        parser->tree->type_parameters = parameters;
    }
    BoneTypeParameterId id = parser->tree->type_parameter_count++;
    parser->tree->type_parameters[id] = parameter;
    return id;
}

static BoneEffectParameterId bone_parser_add_effect_parameter(
    BoneParser *parser,
    BoneEffectParameter parameter
) {
    if (parser->tree->effect_parameter_count == parser->tree->effect_parameter_capacity) {
        BoneEffectParameter *parameters = bone_parser_grow(
            parser,
            parser->tree->effect_parameters,
            &parser->tree->effect_parameter_capacity,
            sizeof(*parser->tree->effect_parameters)
        );
        if (parameters == NULL) return BONE_AST_NONE;
        parser->tree->effect_parameters = parameters;
    }
    BoneEffectParameterId id = parser->tree->effect_parameter_count++;
    parser->tree->effect_parameters[id] = parameter;
    return id;
}

static BoneFieldId bone_parser_add_field(BoneParser *parser, BoneField field) {
    if (parser->tree->field_count == parser->tree->field_capacity) {
        BoneField *fields = bone_parser_grow(
            parser,
            parser->tree->fields,
            &parser->tree->field_capacity,
            sizeof(*parser->tree->fields)
        );
        if (fields == NULL) {
            return BONE_AST_NONE;
        }
        parser->tree->fields = fields;
    }
    BoneFieldId id = parser->tree->field_count++;
    parser->tree->fields[id] = field;
    return id;
}

static BoneVariantId bone_parser_add_variant(BoneParser *parser, BoneVariant variant) {
    if (parser->tree->variant_count == parser->tree->variant_capacity) {
        BoneVariant *variants = bone_parser_grow(
            parser,
            parser->tree->variants,
            &parser->tree->variant_capacity,
            sizeof(*parser->tree->variants)
        );
        if (variants == NULL) return BONE_AST_NONE;
        parser->tree->variants = variants;
    }
    BoneVariantId id = parser->tree->variant_count++;
    parser->tree->variants[id] = variant;
    return id;
}

static BonePatternId bone_parser_add_pattern(BoneParser *parser, BonePattern pattern) {
    if (parser->tree->pattern_count == parser->tree->pattern_capacity) {
        BonePattern *patterns = bone_parser_grow(
            parser,
            parser->tree->patterns,
            &parser->tree->pattern_capacity,
            sizeof(*parser->tree->patterns)
        );
        if (patterns == NULL) return BONE_AST_NONE;
        parser->tree->patterns = patterns;
    }
    BonePatternId id = parser->tree->pattern_count++;
    parser->tree->patterns[id] = pattern;
    return id;
}

static BonePatternBindingId bone_parser_add_pattern_binding(
    BoneParser *parser,
    BonePatternBinding binding
) {
    if (parser->tree->pattern_binding_count == parser->tree->pattern_binding_capacity) {
        BonePatternBinding *bindings = bone_parser_grow(
            parser,
            parser->tree->pattern_bindings,
            &parser->tree->pattern_binding_capacity,
            sizeof(*parser->tree->pattern_bindings)
        );
        if (bindings == NULL) return BONE_AST_NONE;
        parser->tree->pattern_bindings = bindings;
    }
    BonePatternBindingId id = parser->tree->pattern_binding_count++;
    parser->tree->pattern_bindings[id] = binding;
    return id;
}

static BoneMatchArmId bone_parser_add_match_arm(BoneParser *parser, BoneMatchArm arm) {
    if (parser->tree->match_arm_count == parser->tree->match_arm_capacity) {
        BoneMatchArm *arms = bone_parser_grow(
            parser,
            parser->tree->match_arms,
            &parser->tree->match_arm_capacity,
            sizeof(*parser->tree->match_arms)
        );
        if (arms == NULL) return BONE_AST_NONE;
        parser->tree->match_arms = arms;
    }
    BoneMatchArmId id = parser->tree->match_arm_count++;
    parser->tree->match_arms[id] = arm;
    return id;
}

static BoneEffectId bone_parser_add_effect(BoneParser *parser, BoneEffect effect) {
    if (parser->tree->effect_count == parser->tree->effect_capacity) {
        BoneEffect *effects = bone_parser_grow(
            parser,
            parser->tree->effects,
            &parser->tree->effect_capacity,
            sizeof(*parser->tree->effects)
        );
        if (effects == NULL) return BONE_AST_NONE;
        parser->tree->effects = effects;
    }
    BoneEffectId id = parser->tree->effect_count++;
    parser->tree->effects[id] = effect;
    return id;
}

static BoneCapabilityMemberId bone_parser_add_capability_member(
    BoneParser *parser,
    BoneCapabilityMember member
) {
    if (parser->tree->capability_member_count == parser->tree->capability_member_capacity) {
        BoneCapabilityMember *members = bone_parser_grow(
            parser,
            parser->tree->capability_members,
            &parser->tree->capability_member_capacity,
            sizeof(*parser->tree->capability_members)
        );
        if (members == NULL) return BONE_AST_NONE;
        parser->tree->capability_members = members;
    }
    BoneCapabilityMemberId id = parser->tree->capability_member_count++;
    parser->tree->capability_members[id] = member;
    return id;
}

static BoneTraitMethodId bone_parser_add_trait_method(
    BoneParser *parser,
    BoneTraitMethod method
) {
    if (parser->tree->trait_method_count == parser->tree->trait_method_capacity) {
        BoneTraitMethod *methods = bone_parser_grow(
            parser,
            parser->tree->trait_methods,
            &parser->tree->trait_method_capacity,
            sizeof(*parser->tree->trait_methods)
        );
        if (methods == NULL) return BONE_AST_NONE;
        parser->tree->trait_methods = methods;
    }
    BoneTraitMethodId id = parser->tree->trait_method_count++;
    parser->tree->trait_methods[id] = method;
    return id;
}

static BoneContractClauseId bone_parser_add_contract_clause(
    BoneParser *parser,
    BoneContractClause clause
) {
    if (parser->tree->contract_clause_count == parser->tree->contract_clause_capacity) {
        BoneContractClause *clauses = bone_parser_grow(
            parser,
            parser->tree->contract_clauses,
            &parser->tree->contract_clause_capacity,
            sizeof(*parser->tree->contract_clauses)
        );
        if (clauses == NULL) return BONE_AST_NONE;
        parser->tree->contract_clauses = clauses;
    }
    BoneContractClauseId id = parser->tree->contract_clause_count++;
    parser->tree->contract_clauses[id] = clause;
    return id;
}

static BoneContractConditionId bone_parser_add_contract_condition(
    BoneParser *parser,
    BoneContractCondition condition
) {
    if (parser->tree->contract_condition_count
        == parser->tree->contract_condition_capacity) {
        BoneContractCondition *conditions = bone_parser_grow(
            parser,
            parser->tree->contract_conditions,
            &parser->tree->contract_condition_capacity,
            sizeof(*parser->tree->contract_conditions)
        );
        if (conditions == NULL) return BONE_AST_NONE;
        parser->tree->contract_conditions = conditions;
    }
    BoneContractConditionId id = parser->tree->contract_condition_count++;
    parser->tree->contract_conditions[id] = condition;
    return id;
}

static bool bone_parser_path_components(
    BoneParser *parser,
    BoneSpan *span,
    const char *description,
    size_t *component_count,
    bool *complete
) {
    BoneToken first = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, description)) {
        if (component_count != NULL) *component_count = 0;
        if (complete != NULL) *complete = false;
        return false;
    }
    size_t components = 1;
    bool valid = true;
    BoneToken last = first;
    while (bone_parser_match(parser, BONE_TOKEN_DOT)) {
        last = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a path component after '.'")) {
            valid = false;
            break;
        }
        ++components;
    }
    *span = (BoneSpan){.start = first.span.start, .end = last.span.end};
    if (component_count != NULL) *component_count = components;
    if (complete != NULL) *complete = valid;
    return true;
}

static bool bone_parser_path(BoneParser *parser, BoneSpan *span, const char *description) {
    return bone_parser_path_components(parser, span, description, NULL, NULL);
}

static bool bone_parser_type(BoneParser *parser, BoneSpan *span, BoneTypeId *type_id);

static bool bone_parser_type_arguments(BoneParser *parser, BoneTypeArgumentId *first_argument) {
    *first_argument = BONE_AST_NONE;
    if (!bone_parser_match(parser, BONE_TOKEN_LESS)) {
        return true;
    }
    if (bone_parser_match(parser, BONE_TOKEN_GREATER)) {
        BoneToken greater = parser->tokens->items[parser->cursor - 1];
        bone_parser_error(
            parser,
            "BONE-PARSE-006",
            greater,
            "generic argument lists cannot be empty"
        );
        return false;
    }
    BoneTypeArgumentId last_argument = BONE_AST_NONE;
    for (;;) {
        BoneTypeId type;
        if (!bone_parser_type(parser, NULL, &type)) {
            return false;
        }
        BoneTypeArgumentId argument = bone_parser_add_type_argument(parser, (BoneTypeArgument){
            .type = type,
            .next = BONE_AST_NONE,
        });
        if (argument == BONE_AST_NONE) {
            return false;
        }
        if (*first_argument == BONE_AST_NONE) {
            *first_argument = argument;
        } else {
            parser->tree->type_arguments[last_argument].next = argument;
        }
        last_argument = argument;
        if (bone_parser_match_list_end(parser, BONE_TOKEN_GREATER)) {
            return true;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between generic arguments")) {
            return false;
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_GREATER)) {
            return true;
        }
    }
}

static bool bone_parser_type(BoneParser *parser, BoneSpan *span, BoneTypeId *type_id) {
    BoneToken first = bone_parser_current(parser);
    if (first.kind == BONE_TOKEN_BORROW || first.kind == BONE_TOKEN_INOUT) {
        bone_parser_error(parser, "BONE-PARSE-021", first,
            "borrow and inout are allowed only as callable parameter qualifiers");
        bone_parser_advance(parser);
        return bone_parser_type(parser, span, type_id);
    }
    if (parser->type_depth >= 256) {
        bone_diagnostics_add(
            parser->diagnostics,
            "BONE-PARSE-010",
            BONE_SEVERITY_ERROR,
            bone_parser_current(parser).span,
            "type nesting exceeds the compiler limit of 256"
        );
        return false;
    }
    ++parser->type_depth;

    bool parsed;
    BoneSyntaxTypeKind kind;
    BoneSpan name = {0};
    BoneTypeArgumentId first_argument = BONE_AST_NONE;
    BoneTypeId return_type = BONE_AST_NONE;
    BoneEffectId first_effect = BONE_AST_NONE;
    BoneSpan effect_tail = {0};
    bool has_effect_tail = false;
    bool is_capability = false;
    BoneTypeId reserved = BONE_AST_NONE;
    if (bone_parser_kind(parser) == BONE_TOKEN_FUNCTION
        && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_LEFT_PAREN) {
        bone_parser_advance(parser);
        kind = BONE_SYNTAX_TYPE_FUNCTION;
        reserved = bone_parser_add_type(parser, (BoneSyntaxType){
            .kind = BONE_SYNTAX_TYPE_FUNCTION,
            .first_argument = BONE_AST_NONE,
            .return_type = BONE_AST_NONE,
            .first_effect = BONE_AST_NONE,
        });
        parsed = reserved != BONE_AST_NONE
            && bone_parser_expect(
                parser,
                BONE_TOKEN_LEFT_PAREN,
                "expected '(' after 'function' in function type"
            );
        BoneTypeArgumentId last_argument = BONE_AST_NONE;
        if (parsed && !bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
            for (;;) {
                BoneAccessMode access = BONE_ACCESS_OWNED;
                if (bone_parser_match(parser, BONE_TOKEN_BORROW)) access = BONE_ACCESS_SHARED;
                else if (bone_parser_match(parser, BONE_TOKEN_INOUT)) {
                    access = BONE_ACCESS_EXCLUSIVE;
                }
                BoneTypeId parameter_type;
                if (!bone_parser_type(parser, NULL, &parameter_type)) {
                    parsed = false;
                    break;
                }
                BoneTypeArgumentId argument = bone_parser_add_type_argument(
                    parser,
                    (BoneTypeArgument){
                        .type = parameter_type, .next = BONE_AST_NONE, .access = access
                    }
                );
                if (argument == BONE_AST_NONE) {
                    parsed = false;
                    break;
                }
                if (first_argument == BONE_AST_NONE) first_argument = argument;
                else parser->tree->type_arguments[last_argument].next = argument;
                last_argument = argument;
                if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
                if (!bone_parser_expect(
                    parser,
                    BONE_TOKEN_COMMA,
                    "expected ',' or ')' after function parameter type"
                )) {
                    parsed = false;
                    break;
                }
                if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
            }
        }
        parsed = parsed && bone_parser_expect(
            parser,
            BONE_TOKEN_ARROW,
            "expected '->' after function parameter types"
        );
        parsed = parsed && bone_parser_type(parser, NULL, &return_type);
        parsed = parsed && bone_parser_expect(
            parser,
            BONE_TOKEN_EFFECTS,
            "expected 'effects' after function return type"
        );
        if (parsed && bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER) {
            effect_tail = bone_parser_advance(parser).span;
            has_effect_tail = true;
        } else {
            parsed = parsed && bone_parser_effect_clause(
                parser,
                BONE_EFFECT_OWNER_TYPE,
                reserved,
                &first_effect
            );
        }
    } else if (bone_parser_match(parser, BONE_TOKEN_LEFT_PAREN)) {
        if (bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
            kind = BONE_SYNTAX_TYPE_UNIT;
            parsed = true;
        } else {
            bool named = bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER
                && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_COLON;
            if (named) {
                bone_parser_error(parser, "BONE-PARSE-024", bone_parser_current(parser),
                    "tuple type elements cannot be named");
                bone_parser_advance(parser);
                bone_parser_advance(parser);
            }
            BoneTypeId element = BONE_AST_NONE;
            parsed = bone_parser_type(parser, NULL, &element);
            if (parsed && bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
                BoneToken closing = parser->tokens->items[parser->cursor - 1];
                --parser->type_depth;
                if (span != NULL) {
                    *span = (BoneSpan){.start = first.span.start, .end = closing.span.end};
                }
                if (type_id != NULL) *type_id = element;
                return true;
            }

            kind = BONE_SYNTAX_TYPE_TUPLE;
            size_t arity = 1;
            BoneTypeArgumentId last_argument = parsed
                ? bone_parser_add_type_argument(
                    parser,
                    (BoneTypeArgument){.type = element, .next = BONE_AST_NONE}
                )
                : BONE_AST_NONE;
            first_argument = last_argument;
            parsed = parsed && last_argument != BONE_AST_NONE
                && bone_parser_expect(parser, BONE_TOKEN_COMMA,
                    "expected ',' or ')' after tuple type element");
            if (parsed && bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
                bone_parser_error(parser, "BONE-PARSE-024",
                    parser->tokens->items[parser->cursor - 1],
                    "single-element tuple types are reserved");
            } else {
                while (parsed) {
                    named = bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER
                        && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_COLON;
                    if (named) {
                        bone_parser_error(parser, "BONE-PARSE-024", bone_parser_current(parser),
                            "tuple type elements cannot be named");
                        bone_parser_advance(parser);
                        bone_parser_advance(parser);
                    }
                    if (!bone_parser_type(parser, NULL, &element)) {
                        parsed = false;
                        break;
                    }
                    BoneTypeArgumentId argument = bone_parser_add_type_argument(
                        parser,
                        (BoneTypeArgument){.type = element, .next = BONE_AST_NONE}
                    );
                    if (argument == BONE_AST_NONE) {
                        parsed = false;
                        break;
                    }
                    parser->tree->type_arguments[last_argument].next = argument;
                    last_argument = argument;
                    ++arity;
                    if (arity == 17) {
                        bone_parser_error(parser, "BONE-PARSE-024", bone_parser_current(parser),
                            "tuple types cannot contain more than 16 elements");
                    }
                    if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
                    if (!bone_parser_expect(parser, BONE_TOKEN_COMMA,
                        "expected ',' between tuple type elements")) {
                        parsed = false;
                        break;
                    }
                    if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
                }
            }
        }
    } else {
        kind = BONE_SYNTAX_TYPE_PATH;
        is_capability = bone_parser_match(parser, BONE_TOKEN_CAPABILITY);
        parsed = bone_parser_path(parser, &name, "expected a type name")
            && bone_parser_type_arguments(parser, &first_argument);
    }
    --parser->type_depth;
    if (parsed) {
        size_t last_index = parser->cursor;
        do {
            --last_index;
        } while (last_index > 0
            && bone_token_is_trivia(parser->tokens->items[last_index].kind));
        BoneToken last = parser->tokens->items[last_index];
        BoneSpan type_span = {.start = first.span.start, .end = last.span.end};
        BoneSyntaxType type = {
            .kind = kind,
            .span = type_span,
            .name = name,
            .first_argument = first_argument,
            .return_type = return_type,
            .first_effect = first_effect,
            .effect_tail = effect_tail,
            .has_effect_tail = has_effect_tail,
            .is_capability = is_capability,
            .owner_item = parser->tree->item_count,
        };
        BoneTypeId parsed_type = reserved;
        if (reserved == BONE_AST_NONE) parsed_type = bone_parser_add_type(parser, type);
        else parser->tree->types[reserved] = type;
        if (parsed_type == BONE_AST_NONE) {
            return false;
        }
        if (span != NULL) {
            *span = type_span;
        }
        if (type_id != NULL) {
            *type_id = parsed_type;
        }
    }
    return parsed;
}

static BoneExprId bone_parser_expression(BoneParser *parser, unsigned int minimum_precedence);
static BoneExprId bone_parser_block_expression(BoneParser *parser);

typedef struct {
    BoneArgumentId first;
    BoneToken closing;
    bool closed;
} BoneParsedArguments;

static BoneExprId bone_parser_nested_expression(BoneParser *parser, unsigned int minimum_precedence) {
    bool previous_suppression = parser->suppress_record_literal;
    parser->suppress_record_literal = false;
    BoneExprId expression = bone_parser_expression(parser, minimum_precedence);
    parser->suppress_record_literal = previous_suppression;
    return expression;
}

/* The levels of `==`, `!=` and `is`, and of `<`, `<=`, `>` and `>=`. */
#define BONE_PARSER_EQUALITY_PRECEDENCE 3u
#define BONE_PARSER_ORDER_PRECEDENCE 4u

static unsigned int bone_parser_binary_precedence(BoneTokenKind kind) {
    switch (kind) {
        case BONE_TOKEN_PIPE_PIPE: return 1;
        case BONE_TOKEN_AMP_AMP: return 2;
        case BONE_TOKEN_EQUAL_EQUAL:
        case BONE_TOKEN_BANG_EQUAL: return BONE_PARSER_EQUALITY_PRECEDENCE;
        case BONE_TOKEN_LESS:
        case BONE_TOKEN_LESS_EQUAL:
        case BONE_TOKEN_GREATER:
        case BONE_TOKEN_GREATER_EQUAL: return BONE_PARSER_ORDER_PRECEDENCE;
        case BONE_TOKEN_PLUS:
        case BONE_TOKEN_MINUS: return 5;
        case BONE_TOKEN_STAR:
        case BONE_TOKEN_SLASH:
        case BONE_TOKEN_PERCENT: return 6;
        default: return 0;
    }
}

static bool bone_parser_has_line_break(BoneParser *parser, size_t start, size_t end) {
    for (size_t index = start; index < end; ++index) {
        char byte = parser->source->text[index];
        if (byte == '\n' || byte == '\r') {
            return true;
        }
    }
    return false;
}

/*
 * Whether the item at the cursor is separated from the one before it in a
 * braced sequence (statements, `match` and `recover` arms, effects): it
 * starts a new line, or, where `comma` allows it, follows a ',', which is
 * consumed. The closing brace needs no separator.
 */
static bool bone_parser_separated(BoneParser *parser, bool comma) {
    if (comma && bone_parser_match(parser, BONE_TOKEN_COMMA)) return true;
    BoneToken next = bone_parser_current(parser);
    if (next.kind == BONE_TOKEN_RIGHT_BRACE || next.kind == BONE_TOKEN_EOF) return true;
    size_t index = parser->cursor;
    while (index != 0 && bone_token_is_trivia(parser->tokens->items[index - 1].kind)) {
        --index;
    }
    size_t previous_end = index == 0 ? 0 : parser->tokens->items[index - 1].span.end;
    return bone_parser_has_line_break(parser, previous_end, next.span.start);
}

/*
 * Reports an item that was not separated from the one before it, at its
 * first token. Only a sequence without any other error since it began at
 * diagnostic count `errors` is checked, so a malformed item, or the tokens
 * error recovery resumes at, are not also blamed for a missing separator.
 */
static void bone_parser_require_separator(
    BoneParser *parser,
    bool separated,
    size_t errors,
    BoneToken start,
    const char *message
) {
    if (!separated && parser->diagnostics->count == errors) {
        bone_parser_error(parser, "BONE-PARSE-001", start, message);
    }
}

static size_t bone_parser_next_significant(const BoneParser *parser, size_t index) {
    while (index < parser->tokens->count
        && bone_token_is_trivia(parser->tokens->items[index].kind)) {
        ++index;
    }
    return index;
}

typedef enum {
    BONE_TYPE_LOOKAHEAD_NONE,
    BONE_TYPE_LOOKAHEAD_VALID,
} BoneTypeLookaheadKind;

typedef struct {
    BoneTypeLookaheadKind kind;
    size_t closing;
} BoneTypeLookahead;

static BoneTokenKind bone_parser_lookahead_kind(const BoneParser *parser, size_t *index) {
    *index = bone_parser_next_significant(parser, *index);
    return *index < parser->tokens->count
        ? parser->tokens->items[*index].kind
        : BONE_TOKEN_EOF;
}

static bool bone_parser_lookahead_type(const BoneParser *parser, size_t *index, size_t depth);

static bool bone_parser_lookahead_type_list(
    const BoneParser *parser,
    size_t *index,
    BoneTokenKind closing,
    size_t depth
) {
    if (bone_parser_lookahead_kind(parser, index) == closing) {
        ++*index;
        return true;
    }
    for (;;) {
        if (!bone_parser_lookahead_type(parser, index, depth + 1)) return false;
        BoneTokenKind kind = bone_parser_lookahead_kind(parser, index);
        if (kind == closing) {
            ++*index;
            return true;
        }
        if (kind != BONE_TOKEN_COMMA) return false;
        ++*index;
        if (bone_parser_lookahead_kind(parser, index) == closing) {
            ++*index;
            return true;
        }
    }
}

static bool bone_parser_lookahead_type(const BoneParser *parser, size_t *index, size_t depth) {
    if (depth >= 256) return false;
    BoneTokenKind kind = bone_parser_lookahead_kind(parser, index);
    if (kind == BONE_TOKEN_BORROW || kind == BONE_TOKEN_INOUT) {
        ++*index;
        return bone_parser_lookahead_type(parser, index, depth + 1);
    }
    if (kind == BONE_TOKEN_FUNCTION) {
        ++*index;
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_LEFT_PAREN) return false;
        ++*index;
        if (!bone_parser_lookahead_type_list(
            parser,
            index,
            BONE_TOKEN_RIGHT_PAREN,
            depth
        )) return false;
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_ARROW) return false;
        ++*index;
        if (!bone_parser_lookahead_type(parser, index, depth + 1)) return false;
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_EFFECTS) return false;
        ++*index;
        if (bone_parser_lookahead_kind(parser, index) == BONE_TOKEN_IDENTIFIER) {
            ++*index;
            return true;
        }
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_LEFT_BRACE) return false;
        size_t braces = 0;
        do {
            kind = bone_parser_lookahead_kind(parser, index);
            if (kind == BONE_TOKEN_EOF) return false;
            if (kind == BONE_TOKEN_LEFT_BRACE) ++braces;
            if (kind == BONE_TOKEN_RIGHT_BRACE) --braces;
            ++*index;
        } while (braces != 0);
        return true;
    }
    if (kind == BONE_TOKEN_LEFT_PAREN) {
        ++*index;
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_RIGHT_PAREN) return false;
        ++*index;
        return true;
    }
    if (kind == BONE_TOKEN_CAPABILITY) {
        ++*index;
        kind = bone_parser_lookahead_kind(parser, index);
    }
    if (kind != BONE_TOKEN_IDENTIFIER) return false;
    ++*index;
    while (bone_parser_lookahead_kind(parser, index) == BONE_TOKEN_DOT) {
        ++*index;
        if (bone_parser_lookahead_kind(parser, index) != BONE_TOKEN_IDENTIFIER) return false;
        ++*index;
    }
    if (bone_parser_lookahead_kind(parser, index) == BONE_TOKEN_LESS) {
        ++*index;
        if (!bone_parser_lookahead_type_list(
            parser,
            index,
            BONE_TOKEN_GREATER,
            depth
        )) return false;
    }
    return true;
}

static BoneTypeLookahead bone_parser_expression_type_arguments(BoneParser *parser) {
    size_t index = bone_parser_next_significant(parser, parser->cursor);
    if (index >= parser->tokens->count
        || parser->tokens->items[index].kind != BONE_TOKEN_LESS) {
        return (BoneTypeLookahead){0};
    }
    ++index;
    if (!bone_parser_lookahead_type(parser, &index, 0)) {
        return (BoneTypeLookahead){0};
    }
    for (;;) {
        BoneTokenKind kind = bone_parser_lookahead_kind(parser, &index);
        if (kind == BONE_TOKEN_GREATER) {
            size_t closing = index++;
            kind = bone_parser_lookahead_kind(parser, &index);
            if (kind == BONE_TOKEN_LEFT_PAREN || kind == BONE_TOKEN_DOT
                || kind == BONE_TOKEN_LEFT_BRACE) {
                return (BoneTypeLookahead){BONE_TYPE_LOOKAHEAD_VALID, closing};
            }
            return (BoneTypeLookahead){0};
        }
        if (kind == BONE_TOKEN_COMMA) {
            ++index;
            if (bone_parser_lookahead_kind(parser, &index) == BONE_TOKEN_GREATER) continue;
            /* `f(a < b, 1)`: a comparison followed by another argument. */
            if (!bone_parser_lookahead_type(parser, &index, 0)) {
                return (BoneTypeLookahead){0};
            }
            continue;
        }
        /* Anything else, such as the `(` of `a < f(b)`, is a comparison. */
        return (BoneTypeLookahead){0};
    }
}

static BoneParsedArguments bone_parser_argument_list(BoneParser *parser, BoneTokenKind closing) {
    BoneArgumentId first = BONE_AST_NONE;
    BoneArgumentId last = BONE_AST_NONE;
    if (bone_parser_match(parser, closing)) {
        return (BoneParsedArguments){
            .first = first,
            .closing = parser->tokens->items[parser->cursor - 1],
            .closed = true,
        };
    }

    for (;;) {
        BoneSpan name = {0};
        bool is_named = bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER
            && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_EQUAL;
        if (is_named) {
            name = bone_parser_advance(parser).span;
            bone_parser_advance(parser);
        }

        size_t enclosing_start = parser->argument_start;
        BoneExprId enclosing_marked = parser->marked_argument;
        BoneSpan enclosing_marker = parser->argument_marker;
        parser->argument_start = bone_parser_significant_index(parser);
        parser->marked_argument = BONE_AST_NONE;
        BoneExprId value = bone_parser_nested_expression(parser, 1);
        BoneSpan marker = {0};
        if (parser->marked_argument != BONE_AST_NONE) {
            if (parser->marked_argument == value) {
                marker = parser->argument_marker;
            } else {
                bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-031",
                    BONE_SEVERITY_ERROR, parser->argument_marker,
                    "'inout' must be written before a whole argument");
            }
        }
        parser->argument_start = enclosing_start;
        parser->marked_argument = enclosing_marked;
        parser->argument_marker = enclosing_marker;
        BoneArgumentId argument = bone_parser_add_argument(parser, (BoneArgument){
            .name = name,
            .value = value,
            .next = BONE_AST_NONE,
            .inout_marker = marker,
            .is_named = is_named,
        });
        if (argument == BONE_AST_NONE) {
            return (BoneParsedArguments){.first = first, .closing = bone_parser_current(parser)};
        }
        if (first == BONE_AST_NONE) {
            first = argument;
        } else {
            parser->tree->arguments[last].next = argument;
        }
        last = argument;

        if (bone_parser_match_list_end(parser, closing)) {
            return (BoneParsedArguments){
                .first = first,
                .closing = parser->tokens->items[parser->cursor - 1],
                .closed = true,
            };
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between arguments")) {
            return (BoneParsedArguments){.first = first, .closing = bone_parser_current(parser)};
        }
        if (bone_parser_match_list_end(parser, closing)) {
            return (BoneParsedArguments){
                .first = first,
                .closing = parser->tokens->items[parser->cursor - 1],
                .closed = true,
            };
        }
    }
}

static BoneParsedArguments bone_parser_record_fields(BoneParser *parser) {
    BoneArgumentId first = BONE_AST_NONE;
    BoneArgumentId last = BONE_AST_NONE;
    if (bone_parser_match(parser, BONE_TOKEN_RIGHT_BRACE)) {
        return (BoneParsedArguments){
            .first = first,
            .closing = parser->tokens->items[parser->cursor - 1],
            .closed = true,
        };
    }

    for (;;) {
        BoneToken field = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a record field name")) {
            return (BoneParsedArguments){.first = first, .closing = bone_parser_current(parser)};
        }
        BoneExprId value;
        if (bone_parser_match(parser, BONE_TOKEN_EQUAL)) {
            value = bone_parser_nested_expression(parser, 1);
        } else {
            value = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_PATH,
                .span = field.span,
                .as.name = field.span,
            });
        }

        BoneArgumentId argument = bone_parser_add_argument(parser, (BoneArgument){
            .name = field.span,
            .value = value,
            .next = BONE_AST_NONE,
            .is_named = true,
        });
        if (argument == BONE_AST_NONE) {
            return (BoneParsedArguments){.first = first, .closing = bone_parser_current(parser)};
        }
        if (first == BONE_AST_NONE) {
            first = argument;
        } else {
            parser->tree->arguments[last].next = argument;
        }
        last = argument;

        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) {
            return (BoneParsedArguments){
                .first = first,
                .closing = parser->tokens->items[parser->cursor - 1],
                .closed = true,
            };
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between record fields")) {
            return (BoneParsedArguments){.first = first, .closing = bone_parser_current(parser)};
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) {
            return (BoneParsedArguments){
                .first = first,
                .closing = parser->tokens->items[parser->cursor - 1],
                .closed = true,
            };
        }
    }
}

static BonePatternId bone_parser_pattern_depth(
    BoneParser *parser,
    size_t depth,
    bool bare_binding
);

/*
 * In a `fails` clause, whether the token at the cursor begins the next guard
 * line rather than continuing the expression that ended at `previous_end`:
 * it starts a new line, and that line has a `when`. A `-` there would
 * otherwise be read as a subtraction (`-1 when …` is a guard whose error is a
 * negative number).
 */
static bool bone_parser_at_next_fails_guard(BoneParser *parser, size_t previous_end);

/*
 * In the value of a `match` or `recover` arm, whether the `-` at the cursor
 * begins the next arm rather than continuing the value that ended at
 * `previous_end`: it starts a new line outside any bracket the value opened.
 * The arm `-1 => …` would otherwise be read as a subtraction.
 */
static bool bone_parser_at_next_arm(BoneParser *parser, size_t previous_end) {
    if (parser->arm_value_start == 0) return false;
    if (!bone_parser_has_line_break(
            parser, previous_end, bone_parser_current(parser).span.start)) {
        return false;
    }
    size_t depth = 0;
    for (size_t index = parser->arm_value_start - 1; index < parser->cursor; ++index) {
        BoneTokenKind kind = parser->tokens->items[index].kind;
        if (kind == BONE_TOKEN_LEFT_PAREN || kind == BONE_TOKEN_LEFT_BRACE
            || kind == BONE_TOKEN_LEFT_BRACKET) {
            ++depth;
        } else if ((kind == BONE_TOKEN_RIGHT_PAREN || kind == BONE_TOKEN_RIGHT_BRACE
                || kind == BONE_TOKEN_RIGHT_BRACKET) && depth != 0) {
            --depth;
        }
    }
    return depth == 0;
}

static bool bone_parser_at_next_fails_guard(BoneParser *parser, size_t previous_end) {
    if (parser->contract_context != BONE_PARSER_CONTRACT_FAILS) return false;
    BoneToken first = bone_parser_current(parser);
    if (!bone_parser_has_line_break(parser, previous_end, first.span.start)) return false;
    size_t mark = parser->cursor;
    size_t depth = 0;
    size_t end = first.span.start;
    bool guard = false;
    for (;;) {
        BoneToken token = bone_parser_current(parser);
        if (token.kind == BONE_TOKEN_EOF) break;
        if (depth == 0 && (token.kind == BONE_TOKEN_COMMA
                || (end != first.span.start
                    && bone_parser_has_line_break(parser, end, token.span.start)))) {
            break;
        }
        if (token.kind == BONE_TOKEN_WHEN && depth == 0) {
            guard = true;
            break;
        }
        if (token.kind == BONE_TOKEN_LEFT_PAREN || token.kind == BONE_TOKEN_LEFT_BRACE
            || token.kind == BONE_TOKEN_LEFT_BRACKET) {
            ++depth;
        } else if (token.kind == BONE_TOKEN_RIGHT_PAREN
            || token.kind == BONE_TOKEN_RIGHT_BRACE
            || token.kind == BONE_TOKEN_RIGHT_BRACKET) {
            if (depth == 0) break;
            --depth;
        }
        end = token.span.end;
        bone_parser_advance(parser);
    }
    parser->cursor = mark;
    return guard;
}

static bool bone_parser_pattern_child(
    BoneParser *parser,
    BonePatternBindingId *first,
    BonePatternBindingId *last,
    BonePatternId pattern,
    BoneSpan field
) {
    if (pattern == BONE_AST_NONE) return false;
    BonePatternBindingId child = bone_parser_add_pattern_binding(
        parser,
        (BonePatternBinding){
            .pattern = pattern,
            .field = field,
            .next = BONE_AST_NONE,
        }
    );
    if (child == BONE_AST_NONE) return false;
    if (*first == BONE_AST_NONE) *first = child;
    else parser->tree->pattern_bindings[*last].next = child;
    *last = child;
    return true;
}

/* Whether a token is an Int64 literal: decimal, hexadecimal or a
   character, `'a'`. */
static bool bone_parser_integer_literal(BoneTokenKind kind) {
    return kind == BONE_TOKEN_INTEGER || kind == BONE_TOKEN_CHARACTER;
}

/* One alternative of a pattern: a pattern without a `|` at its top. */
static BonePatternId bone_parser_alternative(
    BoneParser *parser,
    size_t depth,
    bool bare_binding
) {
    if (depth >= 64) {
        bone_parser_error(parser, "BONE-PARSE-016", bone_parser_current(parser),
            "pattern nesting is too deep");
        return BONE_AST_NONE;
    }
    BoneToken token = bone_parser_current(parser);
    if (token.kind == BONE_TOKEN_TRUE || token.kind == BONE_TOKEN_FALSE) {
        bone_parser_advance(parser);
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_BOOL,
            .span = token.span,
            .bool_value = token.kind == BONE_TOKEN_TRUE,
            .first_binding = BONE_AST_NONE,
        });
    }
    /* A literal pattern; `-` belongs to the literal, as in `-1`. */
    if (token.kind == BONE_TOKEN_STRING || bone_parser_integer_literal(token.kind)
        || (token.kind == BONE_TOKEN_MINUS
            && bone_parser_integer_literal(bone_parser_peek_kind(parser, 1)))) {
        bone_parser_advance(parser);
        BoneToken literal = token;
        if (token.kind == BONE_TOKEN_MINUS) literal = bone_parser_advance(parser);
        BonePatternId low = bone_parser_add_pattern(parser, (BonePattern){
            .kind = token.kind == BONE_TOKEN_STRING ? BONE_PATTERN_TEXT : BONE_PATTERN_INTEGER,
            .span = {.start = token.span.start, .end = literal.span.end},
            .first_binding = BONE_AST_NONE,
        });
        BoneTokenKind separator = bone_parser_kind(parser);
        if (token.kind == BONE_TOKEN_STRING || low == BONE_AST_NONE
            || (separator != BONE_TOKEN_DOT_DOT && separator != BONE_TOKEN_DOT_DOT_EQUAL)) {
            return low;
        }
        /* A range, `low .. high` or `low ..= high`: both bounds are Int64
           literals. */
        BoneToken range = bone_parser_advance(parser);
        BoneToken high = bone_parser_current(parser);
        bool negative = high.kind == BONE_TOKEN_MINUS
            && bone_parser_integer_literal(bone_parser_peek_kind(parser, 1));
        if (!bone_parser_integer_literal(high.kind) && !negative) {
            bone_parser_error(parser, "BONE-PARSE-016", high,
                "a range bound is an Int64 literal");
            return BONE_AST_NONE;
        }
        bone_parser_advance(parser);
        BoneToken high_literal = negative ? bone_parser_advance(parser) : high;
        if (separator == BONE_TOKEN_DOT_DOT && high_literal.kind == BONE_TOKEN_CHARACTER) {
            /* `'a' .. 'z'` would leave out `'z'`. */
            bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-016", BONE_SEVERITY_ERROR,
                range.span, "a range written with '..' leaves out its high bound; "
                "write '..=' to include a character bound");
        }
        BonePatternId upper = bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_INTEGER,
            .span = {.start = high.span.start, .end = high_literal.span.end},
            .first_binding = BONE_AST_NONE,
        });
        BonePatternBindingId first = BONE_AST_NONE;
        BonePatternBindingId last = BONE_AST_NONE;
        if (upper == BONE_AST_NONE
            || !bone_parser_pattern_child(parser, &first, &last, low, (BoneSpan){0})
            || !bone_parser_pattern_child(parser, &first, &last, upper, (BoneSpan){0})) {
            return BONE_AST_NONE;
        }
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_RANGE,
            .span = {.start = token.span.start, .end = high_literal.span.end},
            .first_binding = first,
            .bool_value = separator == BONE_TOKEN_DOT_DOT_EQUAL,
        });
    }
    if (token.kind == BONE_TOKEN_LEFT_PAREN) {
        BoneToken opening = bone_parser_advance(parser);
        if (bone_parser_kind(parser) == BONE_TOKEN_RIGHT_PAREN) {
            bone_parser_error(parser, "BONE-PARSE-016", bone_parser_current(parser),
                "unit is not a pattern");
            bone_parser_advance(parser);
            return BONE_AST_NONE;
        }
        BonePatternBindingId first = BONE_AST_NONE;
        BonePatternBindingId last = BONE_AST_NONE;
        size_t count = 0;
        for (;;) {
            BonePatternId element = bone_parser_pattern_depth(parser, depth + 1, true);
            if (!bone_parser_pattern_child(parser, &first, &last, element, (BoneSpan){0})) {
                return BONE_AST_NONE;
            }
            ++count;
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
                if (count == 1) {
                    bone_parser_error(parser, "BONE-PARSE-016", opening,
                        "singleton tuple patterns are reserved");
                    return BONE_AST_NONE;
                }
                break;
            }
            if (!bone_parser_expect(parser, BONE_TOKEN_COMMA,
                "expected ',' between tuple pattern elements")) return BONE_AST_NONE;
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
                if (count == 1) {
                    bone_parser_error(parser, "BONE-PARSE-016", opening,
                        "singleton tuple patterns are reserved");
                    return BONE_AST_NONE;
                }
                break;
            }
        }
        BoneToken closing = parser->tokens->items[parser->cursor - 1];
        if (count > 16) {
            bone_parser_error(parser, "BONE-PARSE-016", opening,
                "tuple patterns cannot contain more than 16 elements");
            return BONE_AST_NONE;
        }
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_TUPLE,
            .span = {.start = opening.span.start, .end = closing.span.end},
            .first_binding = first,
        });
    }
    if (token.kind != BONE_TOKEN_IDENTIFIER) {
        bone_parser_error(parser, "BONE-PARSE-016", token, "expected a match pattern");
        if (token.kind != BONE_TOKEN_EOF) bone_parser_advance(parser);
        return BONE_AST_NONE;
    }
    bone_parser_advance(parser);
    if (bone_token_text_equal(parser->source, token, "_")) {
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_WILDCARD,
            .span = token.span,
            .first_binding = BONE_AST_NONE,
        });
    }

    BonePatternBindingId first_binding = BONE_AST_NONE;
    BonePatternBindingId last_binding = BONE_AST_NONE;
    size_t end = token.span.end;
    /* A `(` or `{` that begins a line does not continue the pattern. */
    if (bone_parser_has_line_break(
            parser, token.span.end, bone_parser_current(parser).span.start)) {
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = bare_binding ? BONE_PATTERN_BINDING : BONE_PATTERN_VARIANT,
            .span = token.span,
            .name = token.span,
            .first_binding = BONE_AST_NONE,
        });
    }
    if (!(depth == 0 && parser->suppress_record_pattern)
        && bone_parser_match(parser, BONE_TOKEN_LEFT_BRACE)) {
        while (!bone_parser_match(parser, BONE_TOKEN_RIGHT_BRACE)) {
            BoneToken field = bone_parser_current(parser);
            if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
                "expected a record pattern field")) return BONE_AST_NONE;
            BonePatternId child;
            if (bone_parser_match(parser, BONE_TOKEN_EQUAL)) {
                child = bone_parser_pattern_depth(parser, depth + 1, true);
            } else {
                child = bone_parser_add_pattern(parser, (BonePattern){
                    .kind = BONE_PATTERN_BINDING,
                    .span = field.span,
                    .name = field.span,
                    .first_binding = BONE_AST_NONE,
                });
            }
            if (!bone_parser_pattern_child(
                parser, &first_binding, &last_binding, child, field.span
            )) return BONE_AST_NONE;
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) break;
            if (!bone_parser_expect(parser, BONE_TOKEN_COMMA,
                "expected ',' between record pattern fields")) return BONE_AST_NONE;
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) break;
        }
        end = parser->tokens->items[parser->cursor - 1].span.end;
        return bone_parser_add_pattern(parser, (BonePattern){
            .kind = BONE_PATTERN_RECORD,
            .span = {.start = token.span.start, .end = end},
            .name = token.span,
            .first_binding = first_binding,
        });
    }
    bool positional = bone_parser_match(parser, BONE_TOKEN_LEFT_PAREN);
    if (positional) {
        if (!bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
            for (;;) {
                BonePatternId child = bone_parser_pattern_depth(parser, depth + 1, true);
                if (!bone_parser_pattern_child(parser, &first_binding, &last_binding,
                    child, (BoneSpan){0})) return BONE_AST_NONE;
                if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
                if (!bone_parser_expect(
                    parser,
                    BONE_TOKEN_COMMA,
                    "expected ',' between pattern bindings"
                )) {
                    return BONE_AST_NONE;
                }
                if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) break;
            }
        }
        end = parser->tokens->items[parser->cursor - 1].span.end;
    }
    return bone_parser_add_pattern(parser, (BonePattern){
        .kind = positional || !bare_binding
            ? BONE_PATTERN_VARIANT : BONE_PATTERN_BINDING,
        .span = {.start = token.span.start, .end = end},
        .name = token.span,
        .first_binding = first_binding,
    });
}

/*
 * A pattern: one alternative, or several separated by `|`, `p | q`, which
 * stand together for one pattern wherever a pattern may. A `fails` line is
 * one pattern without alternatives.
 */
static BonePatternId bone_parser_pattern_depth(
    BoneParser *parser,
    size_t depth,
    bool bare_binding
) {
    BonePatternId first = bone_parser_alternative(parser, depth, bare_binding);
    BonePatternBindingId first_child = BONE_AST_NONE;
    BonePatternBindingId last_child = BONE_AST_NONE;
    BonePatternId last = first;
    while (last != BONE_AST_NONE) {
        BoneToken separator = bone_parser_current(parser);
        if (separator.kind == BONE_TOKEN_DOT_DOT || separator.kind == BONE_TOKEN_DOT_DOT_EQUAL) {
            bone_parser_error(parser, "BONE-PARSE-016", separator,
                "a range bound is an Int64 literal");
            return BONE_AST_NONE;
        }
        if (separator.kind != BONE_TOKEN_PIPE) break;
        if (parser->contract_context == BONE_PARSER_CONTRACT_FAILS) {
            bone_parser_error(parser, "BONE-PARSE-016", separator,
                "a fails line is one pattern without alternatives; write one line "
                "for each alternative");
            return BONE_AST_NONE;
        }
        if (first_child == BONE_AST_NONE && !bone_parser_pattern_child(
                parser, &first_child, &last_child, first, (BoneSpan){0})) {
            return BONE_AST_NONE;
        }
        bone_parser_advance(parser);
        last = bone_parser_alternative(parser, depth, bare_binding);
        if (!bone_parser_pattern_child(parser, &first_child, &last_child, last,
                (BoneSpan){0})) return BONE_AST_NONE;
    }
    if (first_child == BONE_AST_NONE) return first;
    return bone_parser_add_pattern(parser, (BonePattern){
        .kind = BONE_PATTERN_OR,
        .span = {
            .start = parser->tree->patterns[first].span.start,
            .end = parser->tree->patterns[last].span.end,
        },
        .first_binding = first_child,
    });
}

static BonePatternId bone_parser_pattern(BoneParser *parser) {
    return bone_parser_pattern_depth(parser, 0, false);
}

static void bone_parser_synchronize_match_arm(BoneParser *parser) {
    size_t remaining = parser->tokens->count;
    size_t parentheses = 0;
    size_t braces = 0;
    while (remaining-- != 0) {
        BoneTokenKind kind = bone_parser_kind(parser);
        if (kind == BONE_TOKEN_EOF) return;
        if (kind == BONE_TOKEN_LEFT_PAREN) {
            ++parentheses;
        } else if (kind == BONE_TOKEN_RIGHT_PAREN && parentheses != 0) {
            --parentheses;
        } else if (kind == BONE_TOKEN_LEFT_BRACE) {
            ++braces;
        } else if (kind == BONE_TOKEN_RIGHT_BRACE) {
            if (braces == 0) return;
            --braces;
        } else if (kind == BONE_TOKEN_FAT_ARROW
            && parentheses == 0 && braces == 0) {
            bone_parser_advance(parser);
            (void)bone_parser_nested_expression(parser, 1);
            bone_parser_match(parser, BONE_TOKEN_COMMA);
            return;
        }
        if (kind == BONE_TOKEN_COMMA && parentheses == 0 && braces == 0) {
            bone_parser_advance(parser);
            return;
        }
        bone_parser_advance(parser);
    }
}

static BoneMatchArmId bone_parser_arms(BoneParser *parser, bool recover);

static BoneExprId bone_parser_match_expression(BoneParser *parser) {
    BoneToken match_token = bone_parser_advance(parser);
    bool previous_suppression = parser->suppress_record_literal;
    parser->suppress_record_literal = true;
    BoneExprId scrutinee = bone_parser_expression(parser, 1);
    parser->suppress_record_literal = previous_suppression;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' after match value")) {
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = match_token.span,
        });
    }

    BoneMatchArmId first_arm = bone_parser_arms(parser, false);
    BoneToken closing = bone_parser_current(parser);
    bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE, "expected '}' after match arms");
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_MATCH,
        .span = {.start = match_token.span.start, .end = closing.span.end},
        .as.match_expr = {.scrutinee = scrutinee, .first_arm = first_arm},
    });
}

/*
 * The two patterns only a `recover` arm has, each naming a type in full:
 * `name: Type` binds a whole error of that type, or the call's result, and
 * `()` names the unit type without binding it.
 */
static bool bone_parser_at_typed_pattern(BoneParser *parser) {
    BoneTokenKind first = bone_parser_kind(parser);
    BoneTokenKind second = bone_parser_peek_kind(parser, 1);
    return (first == BONE_TOKEN_IDENTIFIER && second == BONE_TOKEN_COLON)
        || (first == BONE_TOKEN_LEFT_PAREN && second == BONE_TOKEN_RIGHT_PAREN);
}

static BonePatternId bone_parser_typed_pattern(BoneParser *parser) {
    BoneToken first = bone_parser_current(parser);
    BoneSpan name = {0};
    bool binding = first.kind == BONE_TOKEN_IDENTIFIER;
    if (binding) {
        name = bone_parser_advance(parser).span;
        bone_parser_advance(parser);
    }
    BoneSpan type_span = {0};
    BoneTypeId type_id = BONE_AST_NONE;
    if (!bone_parser_type(parser, &type_span, &type_id) || type_id == BONE_AST_NONE) {
        return BONE_AST_NONE;
    }
    return bone_parser_add_pattern(parser, (BonePattern){
        .kind = binding ? BONE_PATTERN_BINDING : BONE_PATTERN_WILDCARD,
        .span = {.start = first.span.start, .end = type_span.end},
        .name = name,
        .first_binding = BONE_AST_NONE,
        .has_type = true,
        .type_id = type_id,
    });
}

/* The arms of a `match` or `recover` block up to its closing brace: the
   first arm, or BONE_AST_NONE when there is none. */
static BoneMatchArmId bone_parser_arms(BoneParser *parser, bool recover) {
    BoneMatchArmId first_arm = BONE_AST_NONE;
    BoneMatchArmId last_arm = BONE_AST_NONE;
    size_t errors = parser->diagnostics->count;
    bool separated = true;
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        BoneToken start = bone_parser_current(parser);
        size_t cursor_mark = parser->cursor;
        size_t pattern_mark = parser->tree->pattern_count;
        size_t binding_mark = parser->tree->pattern_binding_count;
        bool typed = recover && bone_parser_at_typed_pattern(parser);
        BonePatternId pattern = typed
            ? bone_parser_typed_pattern(parser) : bone_parser_pattern(parser);
        if (typed && pattern != BONE_AST_NONE
            && bone_parser_kind(parser) == BONE_TOKEN_PIPE) {
            bone_parser_error(parser, "BONE-PARSE-016", bone_parser_current(parser),
                "'name: Type' and '()' name a whole type and are not alternatives; "
                "write one arm for each");
            pattern = BONE_AST_NONE;
        }
        /* After `is` a `||` is the Boolean operator; in an arm it is not. */
        if (pattern != BONE_AST_NONE && bone_parser_kind(parser) == BONE_TOKEN_PIPE_PIPE) {
            bone_parser_error(parser, "BONE-PARSE-016", bone_parser_current(parser),
                "'||' is not a pattern; separate alternatives with '|'");
            pattern = BONE_AST_NONE;
        }
        if (pattern == BONE_AST_NONE) {
            parser->tree->pattern_count = pattern_mark;
            parser->tree->pattern_binding_count = binding_mark;
            parser->cursor = cursor_mark;
            bone_parser_synchronize_match_arm(parser);
            continue;
        }
        BoneExprId guard = BONE_AST_NONE;
        if (bone_parser_match(parser, BONE_TOKEN_IF)) {
            BoneParserPredicate outer_predicate = parser->predicate;
            parser->predicate = recover
                ? BONE_PARSER_PREDICATE_RECOVER_GUARD : BONE_PARSER_PREDICATE_MATCH_GUARD;
            guard = bone_parser_expression(parser, 1);
            parser->predicate = outer_predicate;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_FAT_ARROW,
                "expected '=>' after match pattern")) {
            parser->tree->pattern_count = pattern_mark;
            parser->tree->pattern_binding_count = binding_mark;
            parser->cursor = cursor_mark;
            bone_parser_synchronize_match_arm(parser);
            continue;
        }
        size_t outer_arm_value = parser->arm_value_start;
        parser->arm_value_start = parser->cursor + 1;
        BoneExprId value = bone_parser_nested_expression(parser, 1);
        parser->arm_value_start = outer_arm_value;
        BoneSpan arm_span = {
            .start = parser->tree->patterns[pattern].span.start,
            .end = value == BONE_AST_NONE
                ? parser->tree->patterns[pattern].span.end
                : parser->tree->expressions[value].span.end,
        };
        BoneMatchArmId arm = bone_parser_add_match_arm(parser, (BoneMatchArm){
            .pattern = pattern,
            .guard = guard,
            .value = value,
            .span = arm_span,
            .next = BONE_AST_NONE,
        });
        if (arm == BONE_AST_NONE) break;
        if (first_arm == BONE_AST_NONE) first_arm = arm;
        else parser->tree->match_arms[last_arm].next = arm;
        last_arm = arm;
        bone_parser_require_separator(parser, separated, errors, start,
            "expected a newline or ',' between arms");
        separated = bone_parser_separated(parser, true);
    }
    return first_arm;
}

static BoneExprId bone_parser_parenthesized_expression(BoneParser *parser) {
    BoneToken opening = bone_parser_advance(parser);
    if (bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
        BoneToken closing = parser->tokens->items[parser->cursor - 1];
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_UNIT,
            .span = {.start = opening.span.start, .end = closing.span.end},
        });
    }

    BoneSpan name = {0};
    bool named = bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER
        && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_EQUAL;
    if (named) {
        name = bone_parser_advance(parser).span;
        bone_parser_advance(parser);
        bone_parser_error(parser, "BONE-PARSE-024",
                    (BoneToken){.kind = BONE_TOKEN_IDENTIFIER, .span = name},
            "tuple expression elements cannot be named");
    }
    BoneExprId value = bone_parser_nested_expression(parser, 1);
    if (bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
        /* A parenthesized expression spans its parentheses. */
        if (value != BONE_AST_NONE) {
            BoneToken closing = parser->tokens->items[parser->cursor - 1];
            parser->tree->expressions[value].span =
                (BoneSpan){.start = opening.span.start, .end = closing.span.end};
        }
        return value;
    }

    BoneArgumentId first_element = bone_parser_add_argument(parser, (BoneArgument){
        .name = name,
        .value = value,
        .next = BONE_AST_NONE,
        .is_named = named,
    });
    BoneArgumentId last_element = first_element;
    size_t arity = 1;
    bool valid = first_element != BONE_AST_NONE
        && bone_parser_expect(parser, BONE_TOKEN_COMMA,
            "expected ',' or ')' after tuple expression element");
    BoneToken closing = bone_parser_current(parser);
    if (valid && bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
        closing = parser->tokens->items[parser->cursor - 1];
        bone_parser_error(parser, "BONE-PARSE-024", closing,
            "single-element tuple expressions are reserved");
    } else {
        while (valid) {
            name = (BoneSpan){0};
            named = bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER
                && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_EQUAL;
            if (named) {
                name = bone_parser_advance(parser).span;
                bone_parser_advance(parser);
                bone_parser_error(parser, "BONE-PARSE-024",
                    (BoneToken){.kind = BONE_TOKEN_IDENTIFIER, .span = name},
                    "tuple expression elements cannot be named");
            }
            value = bone_parser_nested_expression(parser, 1);
            BoneArgumentId element = bone_parser_add_argument(parser, (BoneArgument){
                .name = name,
                .value = value,
                .next = BONE_AST_NONE,
                .is_named = named,
            });
            if (element == BONE_AST_NONE) break;
            parser->tree->arguments[last_element].next = element;
            last_element = element;
            ++arity;
            if (arity == 17) {
                bone_parser_error(parser, "BONE-PARSE-024", bone_parser_current(parser),
                    "tuple expressions cannot contain more than 16 elements");
            }
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
                closing = parser->tokens->items[parser->cursor - 1];
                break;
            }
            if (!bone_parser_expect(parser, BONE_TOKEN_COMMA,
                "expected ',' between tuple expression elements")) break;
            if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
                closing = parser->tokens->items[parser->cursor - 1];
                break;
            }
        }
    }
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_TUPLE,
        .span = {.start = opening.span.start, .end = closing.span.end},
        .as.tuple.first_element = first_element,
    });
}

/* `[a, b]`, `[]`, `[k: v]`, `[:]`. The first element decides which it is. */
static BoneExprId bone_parser_collection_expression(BoneParser *parser) {
    BoneToken opening = bone_parser_advance(parser);
    BoneArgumentId first = BONE_AST_NONE;
    BoneArgumentId last = BONE_AST_NONE;
    bool is_map = false;
    bool closed = false;
    if (bone_parser_kind(parser) == BONE_TOKEN_COLON
        && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_RIGHT_BRACKET) {
        bone_parser_advance(parser);
        bone_parser_advance(parser);
        is_map = true;
        closed = true;
    } else if (bone_parser_match(parser, BONE_TOKEN_RIGHT_BRACKET)) {
        closed = true;
    }
    for (size_t count = 0; !closed; ++count) {
        BoneExprId parts[2] = {bone_parser_nested_expression(parser, 1), BONE_AST_NONE};
        bool pair = bone_parser_kind(parser) == BONE_TOKEN_COLON;
        if (count == 0) is_map = pair;
        if (pair != is_map) {
            bone_parser_error(parser, "BONE-PARSE-029", bone_parser_current(parser),
                is_map ? "expected ':' and a value after the key of a map entry"
                    : "a list element cannot be followed by ':'; a map gives every "
                        "entry as 'key: value'");
        }
        if (pair) {
            bone_parser_advance(parser);
            parts[1] = bone_parser_nested_expression(parser, 1);
        }
        for (size_t part = 0; part < (is_map ? 2u : 1u); ++part) {
            if (parts[part] == BONE_AST_NONE) continue;
            BoneArgumentId argument = bone_parser_add_argument(parser, (BoneArgument){
                .value = parts[part],
                .next = BONE_AST_NONE,
            });
            if (argument == BONE_AST_NONE) break;
            if (first == BONE_AST_NONE) first = argument;
            else parser->tree->arguments[last].next = argument;
            last = argument;
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACKET)) break;
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA,
                is_map ? "expected ',' or ']' after a map entry"
                    : "expected ',' or ']' after a list element")) {
            return bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_ERROR,
                .span = {.start = opening.span.start,
                    .end = bone_parser_current(parser).span.start},
            });
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACKET)) break;
    }
    BoneToken closing = parser->tokens->items[parser->cursor - 1];
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_COLLECTION,
        .span = {.start = opening.span.start, .end = closing.span.end},
        .as.collection = {.first_element = first, .is_map = is_map},
    });
}

/*
 * The rest of a `for` loop or a quantifier after its first word:
 * `pattern in source { body }` or `pattern in from .. to { body }`. The
 * pattern is a name, `_`, a tuple of patterns such as `(key, value)`, or a
 * variant with its payload; the type checker requires it to match every
 * element. `in` is a word with meaning only here. The body of a quantifier
 * is one pure expression.
 */
static BoneExprId bone_parser_iteration(
    BoneParser *parser, BoneIterationKind kind, BoneToken keyword
) {
    BonePatternId pattern = BONE_AST_NONE;
    bool rejected = false;
    BoneToken binding = bone_parser_current(parser);
    if (binding.kind == BONE_TOKEN_LEFT_PAREN
        || (binding.kind == BONE_TOKEN_IDENTIFIER
            && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_LEFT_PAREN)) {
        pattern = bone_parser_alternative(parser, 1, true);
    } else if (binding.kind == BONE_TOKEN_IDENTIFIER
        && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_LEFT_BRACE) {
        bone_parser_error(parser, "BONE-PARSE-030", binding,
            "a record pattern does not name the elements of a loop; write a name "
            "and destructure it with 'let' in the body");
        pattern = bone_parser_pattern_depth(parser, 1, true);
        rejected = true;
    } else if (binding.kind == BONE_TOKEN_IDENTIFIER) {
        bone_parser_advance(parser);
        bool wildcard = bone_token_text_equal(parser->source, binding, "_");
        pattern = bone_parser_add_pattern(parser, (BonePattern){
            .kind = wildcard ? BONE_PATTERN_WILDCARD : BONE_PATTERN_BINDING,
            .span = binding.span,
            .name = wildcard ? (BoneSpan){0} : binding.span,
            .first_binding = BONE_AST_NONE,
        });
    } else {
        bone_parser_error(parser, "BONE-PARSE-030", binding,
            "expected a name, '_' or a tuple pattern such as '(key, value)' for "
            "what each element is called");
    }
    BoneToken in_token = bone_parser_current(parser);
    if (in_token.kind == BONE_TOKEN_IDENTIFIER
        && bone_token_text_equal(parser->source, in_token, "in")) {
        bone_parser_advance(parser);
    } else {
        bone_parser_error(parser, "BONE-PARSE-030", in_token,
            "expected 'in' and the list, map or range to go through");
        pattern = BONE_AST_NONE;
    }
    bool previous_suppression = parser->suppress_record_literal;
    parser->suppress_record_literal = true;
    BoneExprId source = pattern == BONE_AST_NONE ? BONE_AST_NONE
        : bone_parser_expression(parser, 1);
    BoneExprId range_end = BONE_AST_NONE;
    if (source != BONE_AST_NONE && bone_parser_kind(parser) == BONE_TOKEN_DOT_DOT_EQUAL) {
        bone_parser_error(parser, "BONE-PARSE-030", bone_parser_current(parser),
            "a range to go through is written 'low .. high'; '..=' only closes a range pattern");
    }
    if (source != BONE_AST_NONE && (bone_parser_match(parser, BONE_TOKEN_DOT_DOT)
            || bone_parser_match(parser, BONE_TOKEN_DOT_DOT_EQUAL))) {
        range_end = bone_parser_expression(parser, 1);
    }
    parser->suppress_record_literal = previous_suppression;
    size_t outer_loops = parser->loop_depth;
    BoneParserPredicate outer_predicate = parser->predicate;
    if (kind == BONE_ITERATION_FOR) {
        ++parser->loop_depth;
    } else {
        /* `break` and `continue` do not reach a loop around a quantifier. */
        parser->loop_depth = 0;
        parser->predicate = BONE_PARSER_PREDICATE_QUANTIFIER;
    }
    BoneExprId body = bone_parser_block_expression(parser);
    parser->loop_depth = outer_loops;
    parser->predicate = outer_predicate;
    size_t end = body == BONE_AST_NONE ? keyword.span.end
        : parser->tree->expressions[body].span.end;
    if (rejected || pattern == BONE_AST_NONE || source == BONE_AST_NONE
        || body == BONE_AST_NONE
        || parser->tree->expressions[body].kind != BONE_EXPR_BLOCK) {
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = {.start = keyword.span.start, .end = end},
        });
    }
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_ITERATION,
        .span = {.start = keyword.span.start, .end = end},
        .as.iteration = {
            .kind = kind,
            .pattern = pattern,
            .source = source,
            .range_end = range_end,
            .body = body,
        },
    });
}

/*
 * Whether the current identifier begins a quantifier: `all`, `any`, `count`
 * or `sum`, then a name, a tuple pattern such as `(a, b)` or a variant with
 * its payload, then `in`. None of the words is reserved; elsewhere each is an
 * ordinary name.
 */
static bool bone_parser_at_quantifier(BoneParser *parser, BoneIterationKind *kind) {
    BoneToken token = bone_parser_current(parser);
    if (bone_token_text_equal(parser->source, token, "all")) *kind = BONE_ITERATION_ALL;
    else if (bone_token_text_equal(parser->source, token, "any")) *kind = BONE_ITERATION_ANY;
    else if (bone_token_text_equal(parser->source, token, "count")) *kind = BONE_ITERATION_COUNT;
    else if (bone_token_text_equal(parser->source, token, "sum")) *kind = BONE_ITERATION_SUM;
    else return false;
    size_t first = 1;
    if (bone_parser_peek_kind(parser, 1) == BONE_TOKEN_IDENTIFIER) {
        if (bone_parser_peek_kind(parser, 2) != BONE_TOKEN_LEFT_PAREN) {
            return bone_parser_peek_word(parser, 2, "in");
        }
        first = 2;
    }
    if (bone_parser_peek_kind(parser, first) != BONE_TOKEN_LEFT_PAREN) return false;
    /* `(a, b) in`: the word after the closing parenthesis decides. */
    size_t depth = 0;
    for (size_t distance = first; distance < 64; ++distance) {
        BoneTokenKind next = bone_parser_peek_kind(parser, distance);
        if (next == BONE_TOKEN_EOF) return false;
        if (next == BONE_TOKEN_LEFT_PAREN) ++depth;
        if (next == BONE_TOKEN_RIGHT_PAREN && --depth == 0) {
            return bone_parser_peek_word(parser, distance + 1, "in");
        }
    }
    return false;
}

static bool bone_parser_parameters(BoneParser *parser, bool retain,
    BoneParameterId *first_parameter);

/*
 * `function(x: Int64) -> Int64 effects { ... } { body }`, from `function`:
 * an anonymous function. Every parameter has a type, the result type is
 * written, and there is no name and no contract clause (BONE-PARSE-033).
 * Its item is kept until the declaration it is written in is added.
 */
/* After an error in a lambda, skips the rest of it: up to and including the
   block that ends it, or to the end of the line. */
static BoneExprId bone_parser_lambda_error(BoneParser *parser, BoneSpan span, size_t depth) {
    for (;;) {
        BoneTokenKind kind = bone_parser_kind(parser);
        if (kind == BONE_TOKEN_EOF || (depth == 0 && (kind == BONE_TOKEN_NEWLINE
                || kind == BONE_TOKEN_RIGHT_PAREN || kind == BONE_TOKEN_RIGHT_BRACKET
                || kind == BONE_TOKEN_RIGHT_BRACE || kind == BONE_TOKEN_COMMA))) break;
        bone_parser_advance(parser);
        if (kind == BONE_TOKEN_LEFT_PAREN || kind == BONE_TOKEN_LEFT_BRACKET) ++depth;
        else if (kind == BONE_TOKEN_LEFT_BRACE) ++depth;
        else if ((kind == BONE_TOKEN_RIGHT_PAREN || kind == BONE_TOKEN_RIGHT_BRACKET)
            && depth != 0) --depth;
        else if (kind == BONE_TOKEN_RIGHT_BRACE && depth != 0 && --depth == 0) break;
    }
    return bone_parser_add_expression(parser, (BoneExpr){.kind = BONE_EXPR_ERROR, .span = span});
}

static BoneExprId bone_parser_lambda(BoneParser *parser) {
    BoneToken keyword = bone_parser_advance(parser);
    BoneExpr error = {.kind = BONE_EXPR_ERROR, .span = keyword.span};
    if (bone_parser_kind(parser) == BONE_TOKEN_IDENTIFIER) {
        bone_parser_error(parser, "BONE-PARSE-033", bone_parser_current(parser),
            "a lambda has no name: declare a named function at the top level, "
            "or write 'function(' for a lambda");
        return bone_parser_lambda_error(parser, keyword.span, 0);
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_PAREN, "expected '(' after 'function'")) {
        return bone_parser_add_expression(parser, error);
    }
    for (size_t index = 0;; ++index) {
        BoneTokenKind kind = bone_parser_peek_kind(parser, index);
        if (kind != BONE_TOKEN_IDENTIFIER) break;
        BoneTokenKind next = bone_parser_peek_kind(parser, index + 1);
        if (next == BONE_TOKEN_COMMA || next == BONE_TOKEN_RIGHT_PAREN) {
            bone_parser_error(parser, "BONE-PARSE-033", bone_parser_current(parser),
                "every parameter of a lambda has a type: write 'name: Type'");
            return bone_parser_lambda_error(parser, keyword.span, 1);
        }
        break;
    }
    BoneParameterId first_parameter = BONE_AST_NONE;
    if (!bone_parser_parameters(parser, true, &first_parameter)) {
        return bone_parser_add_expression(parser, error);
    }
    if (bone_parser_kind(parser) != BONE_TOKEN_ARROW) {
        bone_parser_error(parser, "BONE-PARSE-033", bone_parser_current(parser),
            "a lambda writes its result type: 'function(...) -> Type { ... }'");
        return bone_parser_lambda_error(parser, keyword.span, 0);
    }
    bone_parser_advance(parser);
    BoneSpan return_type = {0};
    BoneTypeId return_type_id = BONE_AST_NONE;
    if (!bone_parser_type(parser, &return_type, &return_type_id)) {
        return bone_parser_add_expression(parser, error);
    }
    BoneEffectId first_effect = BONE_AST_NONE;
    bool has_effect_clause = false;
    if (bone_parser_kind(parser) == BONE_TOKEN_EFFECTS) {
        bone_parser_advance(parser);
        has_effect_clause = true;
        /* Its effects may name the row parameter of the declaration around it. */
        if (!bone_parser_effect_clause(parser, BONE_EFFECT_OWNER_ITEM,
                parser->tree->item_count, &first_effect)) {
            return bone_parser_add_expression(parser, error);
        }
    }
    BoneToken clause = bone_parser_current(parser);
    if (clause.kind == BONE_TOKEN_REQUIRES || clause.kind == BONE_TOKEN_ENSURES
        || clause.kind == BONE_TOKEN_FAILS || clause.kind == BONE_TOKEN_DECREASES
        || clause.kind == BONE_TOKEN_EFFECTS
        || (clause.kind == BONE_TOKEN_IDENTIFIER
            && bone_token_text_equal(parser->source, clause, "authority"))) {
        bone_parser_error(parser, "BONE-PARSE-033", clause,
            "a lambda has no contract, authority or decreases clause: declare a "
            "named function for one");
        return bone_parser_lambda_error(parser, keyword.span, 0);
    }
    /* The body is a function body of its own: loops, arms and contract
       clauses around the lambda do not reach into it. */
    size_t loop_depth = parser->loop_depth;
    size_t statement_if = parser->statement_if;
    size_t arm_value_start = parser->arm_value_start;
    size_t argument_start = parser->argument_start;
    bool suppress_record_literal = parser->suppress_record_literal;
    bool suppress_record_pattern = parser->suppress_record_pattern;
    BoneParserPredicate predicate = parser->predicate;
    bool lambda_in_contract = parser->lambda_in_contract;
    BoneParserContractContext contract_context = parser->contract_context;
    parser->lambda_in_contract = lambda_in_contract
        || contract_context != BONE_PARSER_CONTRACT_NONE;
    parser->contract_context = BONE_PARSER_CONTRACT_NONE;
    parser->loop_depth = 0;
    parser->statement_if = 0;
    parser->arm_value_start = 0;
    parser->argument_start = SIZE_MAX;
    parser->suppress_record_literal = false;
    parser->suppress_record_pattern = false;
    parser->predicate = BONE_PARSER_PREDICATE_NONE;
    BoneExprId body = bone_parser_kind(parser) == BONE_TOKEN_LEFT_BRACE
        ? bone_parser_block_expression(parser) : BONE_AST_NONE;
    if (body == BONE_AST_NONE) {
        bone_parser_error(parser, "BONE-PARSE-001", bone_parser_current(parser),
            "expected the body of the lambda");
    }
    parser->loop_depth = loop_depth;
    parser->statement_if = statement_if;
    parser->arm_value_start = arm_value_start;
    parser->argument_start = argument_start;
    parser->suppress_record_literal = suppress_record_literal;
    parser->suppress_record_pattern = suppress_record_pattern;
    parser->predicate = predicate;
    parser->lambda_in_contract = lambda_in_contract;
    parser->contract_context = contract_context;
    if (body == BONE_AST_NONE) return bone_parser_add_expression(parser, error);
    BoneSpan span = {keyword.span.start, parser->tree->expressions[body].span.end};
    BoneExprId expression = bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_LAMBDA,
        .span = span,
        .as.lambda_item = BONE_AST_NONE,
    });
    if (expression == BONE_AST_NONE) return BONE_AST_NONE;
    if (parser->lambda_count == parser->lambda_capacity) {
        BoneSyntaxItem *lambdas = bone_parser_grow(parser, parser->lambdas,
            &parser->lambda_capacity, sizeof(*lambdas));
        if (lambdas == NULL) return BONE_AST_NONE;
        parser->lambdas = lambdas;
    }
    parser->lambdas[parser->lambda_count++] = (BoneSyntaxItem){
        .kind = BONE_ITEM_FUNCTION,
        .name = keyword.span,
        .span = span,
        .body = body,
        .first_parameter = first_parameter,
        .return_type = return_type,
        .return_type_id = return_type_id,
        .first_field = BONE_AST_NONE,
        .first_variant = BONE_AST_NONE,
        .first_effect = first_effect,
        .has_effect_clause = has_effect_clause,
        .first_contract = BONE_AST_NONE,
        .representation_type = BONE_AST_NONE,
        .first_member = BONE_AST_NONE,
        .result_authority_parameter = BONE_AST_NONE,
        .capability_source = BONE_AST_NONE,
        .first_type_parameter = BONE_AST_NONE,
        .first_effect_parameter = BONE_AST_NONE,
        .implementation_type = BONE_AST_NONE,
        .first_trait_method = BONE_AST_NONE,
        .is_lambda = true,
        .lambda_owner = parser->tree->item_count,
        .lambda_expression = expression,
    };
    return expression;
}

static BoneExprId bone_parser_primary_expression(BoneParser *parser) {
    BoneToken token = bone_parser_current(parser);
    if (bone_parser_integer_literal(token.kind)) {
        bone_parser_advance(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_INTEGER,
            .span = token.span,
            .as.literal = token.span,
        });
    }
    if (token.kind == BONE_TOKEN_STRING) {
        bone_parser_advance(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_STRING,
            .span = token.span,
            .as.literal = token.span,
        });
    }
    if (token.kind == BONE_TOKEN_TRUE || token.kind == BONE_TOKEN_FALSE) {
        bone_parser_advance(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_BOOL,
            .span = token.span,
            .as.bool_value = token.kind == BONE_TOKEN_TRUE,
        });
    }
    if (token.kind == BONE_TOKEN_IDENTIFIER
        && parser->contract_context != BONE_PARSER_CONTRACT_NONE
        && bone_token_text_equal(parser->source, token, "result")) {
        bone_parser_advance(parser);
        if (parser->contract_context != BONE_PARSER_CONTRACT_ENSURES) {
            bone_parser_error(
                parser,
                "BONE-PARSE-017",
                token,
                "'result' is only available in ensures clauses"
            );
        }
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_RESULT,
            .span = token.span,
        });
    }
    if (token.kind == BONE_TOKEN_IDENTIFIER
        && parser->contract_context != BONE_PARSER_CONTRACT_NONE
        && bone_token_text_equal(parser->source, token, "old")) {
        bone_parser_advance(parser);
        if (parser->contract_context != BONE_PARSER_CONTRACT_ENSURES) {
            bone_parser_error(
                parser,
                "BONE-PARSE-017",
                token,
                "'old' is only available in ensures clauses"
            );
        }
        if (!bone_parser_expect(
            parser,
            BONE_TOKEN_LEFT_PAREN,
            "expected '(' after 'old'"
        )) {
            return bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_ERROR,
                .span = token.span,
            });
        }
        BoneExprId operand = bone_parser_nested_expression(parser, 1);
        BoneToken closing = bone_parser_current(parser);
        bone_parser_expect(parser, BONE_TOKEN_RIGHT_PAREN, "expected ')' after old expression");
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_OLD,
            .span = {.start = token.span.start, .end = closing.span.end},
            .as.old_expression = operand,
        });
    }
    BoneIterationKind quantifier;
    if (token.kind == BONE_TOKEN_IDENTIFIER && bone_parser_at_quantifier(parser, &quantifier)) {
        bone_parser_advance(parser);
        return bone_parser_iteration(parser, quantifier, token);
    }
    if (token.kind == BONE_TOKEN_LEFT_BRACKET) {
        return bone_parser_collection_expression(parser);
    }
    if (token.kind == BONE_TOKEN_FUNCTION) {
        return bone_parser_lambda(parser);
    }
    if (token.kind == BONE_TOKEN_IDENTIFIER && parser->lambda_in_contract
        && (bone_token_text_equal(parser->source, token, "result")
            || bone_token_text_equal(parser->source, token, "old"))) {
        bone_diagnostics_add(parser->diagnostics, "BONE-CONTRACT-003", BONE_SEVERITY_ERROR,
            token.span, "'%.*s' is not available inside a lambda, even one written in a "
            "contract", (int)(token.span.end - token.span.start),
            parser->source->text + token.span.start);
        bone_parser_advance(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = token.span,
        });
    }
    if (token.kind == BONE_TOKEN_IDENTIFIER) {
        bone_parser_advance(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_PATH,
            .span = token.span,
            .as.name = token.span,
        });
    }
    if (token.kind == BONE_TOKEN_LEFT_BRACE) {
        return bone_parser_block_expression(parser);
    }
    if (token.kind == BONE_TOKEN_LEFT_PAREN) {
        return bone_parser_parenthesized_expression(parser);
    }
    if (token.kind == BONE_TOKEN_IF) {
        bool statement_if = parser->statement_if == bone_parser_significant_index(parser) + 1;
        parser->statement_if = 0;
        BoneToken if_token = bone_parser_advance(parser);
        bool previous_suppression = parser->suppress_record_literal;
        parser->suppress_record_literal = true;
        BoneExprId condition = bone_parser_expression(parser, 1);
        parser->suppress_record_literal = previous_suppression;
        BoneExprId then_branch = bone_parser_block_expression(parser);
        BoneExprId else_branch = BONE_AST_NONE;
        if (!bone_parser_match(parser, BONE_TOKEN_ELSE)) {
            if (statement_if && then_branch != BONE_AST_NONE) {
                /* Statement 'if' without 'else' means 'else { () }': the same
                   tree an explicit unit block yields, with empty spans. */
                size_t offset = parser->tree->expressions[then_branch].span.end;
                BoneSpan span = {.start = offset, .end = offset};
                BoneExprId unit = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_UNIT,
                    .span = span,
                });
                BoneStatementId statement = bone_parser_add_statement(parser, (BoneStatement){
                    .kind = BONE_STATEMENT_EXPRESSION,
                    .span = span,
                    .next = BONE_AST_NONE,
                    .as.expression = unit,
                });
                else_branch = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_BLOCK,
                    .span = span,
                    .as.block.first_statement = statement,
                });
            } else {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-012",
                    bone_parser_current(parser),
                    "an expression-valued 'if' requires an 'else' branch"
                );
                else_branch = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_ERROR,
                    .span = bone_parser_current(parser).span,
                });
            }
        } else if (bone_parser_kind(parser) == BONE_TOKEN_IF) {
            if (statement_if) {
                parser->statement_if = bone_parser_significant_index(parser) + 1;
            }
            else_branch = bone_parser_nested_expression(parser, 1);
        } else {
            else_branch = bone_parser_block_expression(parser);
        }
        size_t end = then_branch == BONE_AST_NONE
            ? if_token.span.end
            : parser->tree->expressions[then_branch].span.end;
        if (else_branch != BONE_AST_NONE) {
            end = parser->tree->expressions[else_branch].span.end;
        }
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_IF,
            .span = {.start = if_token.span.start, .end = end},
            .as.if_expr = {
                .condition = condition,
                .then_branch = then_branch,
                .else_branch = else_branch,
            },
        });
    }
    if (token.kind == BONE_TOKEN_MATCH) {
        return bone_parser_match_expression(parser);
    }

    bone_parser_error(parser, "BONE-PARSE-011", token, "expected an expression");
    if (token.kind != BONE_TOKEN_EOF
        && token.kind != BONE_TOKEN_RIGHT_BRACE
        && token.kind != BONE_TOKEN_RIGHT_PAREN
        && token.kind != BONE_TOKEN_COMMA) {
        bone_parser_advance(parser);
    }
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_ERROR,
        .span = token.span,
    });
}

static BoneExprId bone_parser_postfix_expression(BoneParser *parser) {
    BoneExprId expression = bone_parser_primary_expression(parser);
    while (expression != BONE_AST_NONE) {
        BoneTokenKind kind = bone_parser_kind(parser);
        BoneExprKind expression_kind = parser->tree->expressions[expression].kind;
        bool path_like = expression_kind == BONE_EXPR_PATH
            || expression_kind == BONE_EXPR_FIELD
            || expression_kind == BONE_EXPR_TYPE_APPLICATION;
        BoneTypeLookahead type_arguments = kind == BONE_TOKEN_LESS && path_like
            ? bone_parser_expression_type_arguments(parser)
            : (BoneTypeLookahead){0};
        if (type_arguments.kind == BONE_TYPE_LOOKAHEAD_VALID) {
            BoneTypeArgumentId first_argument;
            if (!bone_parser_type_arguments(parser, &first_argument)) break;
            size_t end = parser->tokens->items[type_arguments.closing].span.end;
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_TYPE_APPLICATION,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = end,
                },
                .as.type_application = {
                    .base = expression,
                    .first_argument = first_argument,
                },
            });
        } else if (kind == BONE_TOKEN_LEFT_PAREN
            /* On a new line `(` begins a parenthesized expression, not a call. */
            && !bone_parser_has_line_break(
                parser,
                parser->tree->expressions[expression].span.end,
                bone_parser_current(parser).span.start
            )) {
            bone_parser_advance(parser);
            BoneParsedArguments arguments = bone_parser_argument_list(parser, BONE_TOKEN_RIGHT_PAREN);
            if (!arguments.closed) {
                expression = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_ERROR,
                    .span = {
                        .start = parser->tree->expressions[expression].span.start,
                        .end = arguments.closing.span.end,
                    },
                });
                break;
            }
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_CALL,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = arguments.closing.span.end,
                },
                .as.call = {.callee = expression, .first_argument = arguments.first},
            });
        } else if (kind == BONE_TOKEN_LEFT_BRACKET
            /* On a new line `[` begins a list, not an index. */
            && !bone_parser_has_line_break(
                parser,
                parser->tree->expressions[expression].span.end,
                bone_parser_current(parser).span.start
            )) {
            bone_parser_advance(parser);
            BoneExprId index = bone_parser_nested_expression(parser, 1);
            BoneToken closing = bone_parser_current(parser);
            if (!bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACKET,
                    "expected ']' after the index")) {
                expression = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_ERROR,
                    .span = {
                        .start = parser->tree->expressions[expression].span.start,
                        .end = closing.span.start,
                    },
                });
                break;
            }
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_BINARY,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = closing.span.end,
                },
                .as.binary = {
                    .left = expression,
                    .operator_kind = BONE_TOKEN_LEFT_BRACKET,
                    .right = index,
                },
            });
        } else if (kind == BONE_TOKEN_DOT) {
            bone_parser_advance(parser);
            BoneToken name = bone_parser_current(parser);
            if (name.kind != BONE_TOKEN_IDENTIFIER && name.kind != BONE_TOKEN_INTEGER) {
                bone_parser_error(parser, "BONE-PARSE-001", name,
                    "expected a field name or tuple index after '.'");
                return expression;
            }
            bone_parser_advance(parser);
            if (name.kind == BONE_TOKEN_INTEGER && name.span.end - name.span.start > 1
                && parser->source->text[name.span.start] == '0') {
                bone_parser_error(parser, "BONE-PARSE-024", name,
                    "tuple projection indices cannot contain leading zeros");
            }
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_FIELD,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = name.span.end,
                },
                .as.field = {.base = expression, .name = name.span},
            });
        } else if (kind == BONE_TOKEN_LEFT_BRACE
            && !parser->suppress_record_literal
            && !bone_parser_has_line_break(
                parser,
                parser->tree->expressions[expression].span.end,
                bone_parser_current(parser).span.start
            )) {
            if (expression_kind != BONE_EXPR_PATH && expression_kind != BONE_EXPR_FIELD
                && expression_kind != BONE_EXPR_TYPE_APPLICATION) {
                break;
            }
            bone_parser_advance(parser);
            BoneParsedArguments fields = bone_parser_record_fields(parser);
            if (!fields.closed) {
                expression = bone_parser_add_expression(parser, (BoneExpr){
                    .kind = BONE_EXPR_ERROR,
                    .span = {
                        .start = parser->tree->expressions[expression].span.start,
                        .end = fields.closing.span.end,
                    },
                });
                break;
            }
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_RECORD,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = fields.closing.span.end,
                },
                .as.record = {.type = expression, .first_field = fields.first},
            });
        } else if (kind == BONE_TOKEN_WITH
            && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_LEFT_BRACE) {
            /* `base with { field = value, ... }`: `with` is a keyword, so
               the braces are the update's fields even where a record
               literal is not allowed, as in an `if` condition. */
            bone_parser_advance(parser);
            BoneToken open = bone_parser_advance(parser);
            BoneParsedArguments fields = bone_parser_record_fields(parser);
            if (fields.closed && fields.first == BONE_AST_NONE) {
                bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-001",
                    BONE_SEVERITY_ERROR, open.span, "a record update names at least one field");
            }
            expression = bone_parser_add_expression(parser, (BoneExpr){
                .kind = fields.closed && fields.first != BONE_AST_NONE
                    ? BONE_EXPR_RECORD_UPDATE : BONE_EXPR_ERROR,
                .span = {
                    .start = parser->tree->expressions[expression].span.start,
                    .end = fields.closing.span.end,
                },
                .as.record_update = {.base = expression, .first_field = fields.first},
            });
            if (!fields.closed) break;
        } else {
            break;
        }
    }
    return expression;
}

/* `inout` before a call argument passes it to an inout parameter; before a
   method call, `inout counter.bump()`, it marks the call's receiver. A call
   result is never a place, so the two cannot be confused. */
static BoneExprId bone_parser_inout_expression(BoneParser *parser) {
    bool at_argument = bone_parser_significant_index(parser) == parser->argument_start;
    BoneToken marker = bone_parser_advance(parser);
    BoneExprId operand = bone_parser_postfix_expression(parser);
    if (operand == BONE_AST_NONE) return operand;
    BoneExpr *expression = &parser->tree->expressions[operand];
    if (expression->kind == BONE_EXPR_CALL
        && parser->tree->expressions[expression->as.call.callee].kind == BONE_EXPR_FIELD) {
        expression->as.call.receiver_marker = marker.span;
        expression->span.start = marker.span.start;
    } else if (at_argument) {
        parser->marked_argument = operand;
        parser->argument_marker = marker.span;
    } else if (expression->kind != BONE_EXPR_ERROR) {
        bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-031", BONE_SEVERITY_ERROR,
            marker.span, "'inout' must be written before a call argument or a method call");
    }
    return operand;
}

/* `try call` and `try call recover { arms }`, or the same with a record
   update `base with { ... }` for the call. `try` covers exactly the one
   operation it is written before, the outermost of its operand: in `try
   load(id) with { ... }` that is the update, not the call to `load`. */
static BoneExprId bone_parser_try_expression(BoneParser *parser) {
    BoneToken try_token = bone_parser_advance(parser);
    BoneExprId call = bone_parser_kind(parser) == BONE_TOKEN_INOUT
        ? bone_parser_inout_expression(parser)
        : bone_parser_postfix_expression(parser);
    if (call == BONE_AST_NONE || (parser->tree->expressions[call].kind != BONE_EXPR_CALL
            && parser->tree->expressions[call].kind != BONE_EXPR_RECORD_UPDATE)) {
        if (call == BONE_AST_NONE
            || parser->tree->expressions[call].kind != BONE_EXPR_ERROR) {
            bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-027", BONE_SEVERITY_ERROR,
                try_token.span,
                "'try' must be written directly before a call or a record update");
        }
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = {
                .start = try_token.span.start,
                .end = call == BONE_AST_NONE ? try_token.span.end
                    : parser->tree->expressions[call].span.end,
            },
        });
    }
    size_t end = parser->tree->expressions[call].span.end;
    BoneMatchArmId first_arm = BONE_AST_NONE;
    bool has_recover = bone_parser_match(parser, BONE_TOKEN_RECOVER);
    if (has_recover) {
        BoneToken recover_token = parser->tokens->items[parser->cursor - 1];
        end = recover_token.span.end;
        if (bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' after 'recover'")) {
            if (bone_parser_kind(parser) == BONE_TOKEN_RIGHT_BRACE) {
                bone_parser_error(parser, "BONE-PARSE-027", bone_parser_current(parser),
                    "a recover block needs at least one arm");
            }
            first_arm = bone_parser_arms(parser, true);
            BoneToken closing = bone_parser_current(parser);
            bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE,
                "expected '}' after recover arms");
            end = closing.span.end;
        }
    }
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_TRY,
        .span = {.start = try_token.span.start, .end = end},
        .as.try_expr = {.call = call, .first_arm = first_arm, .has_recover = has_recover},
    });
}

static void bone_parser_reject_binding_tests(BoneParser *parser, BoneExprId id);

static BoneExprId bone_parser_unary_expression(BoneParser *parser) {
    BoneToken operator_token = bone_parser_current(parser);
    if (operator_token.kind == BONE_TOKEN_TRY) return bone_parser_try_expression(parser);
    if (operator_token.kind == BONE_TOKEN_INOUT) return bone_parser_inout_expression(parser);
    if (operator_token.kind != BONE_TOKEN_BANG && operator_token.kind != BONE_TOKEN_MINUS) {
        return bone_parser_postfix_expression(parser);
    }
    bone_parser_advance(parser);
    BoneExprId operand = bone_parser_expression(parser, 7);
    bone_parser_reject_binding_tests(parser, operand);
    size_t end = operand == BONE_AST_NONE
        ? operator_token.span.end
        : parser->tree->expressions[operand].span.end;
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_UNARY,
        .span = {.start = operator_token.span.start, .end = end},
        .as.unary = {.operator_kind = operator_token.kind, .operand = operand},
    });
}

/*
 * `value is pattern`, at the cursor's `is`: a match whose first arm is the
 * pattern with the value true and whose second is `_` with false. A pattern
 * that binds names makes a binding test (see bone_parser_conjoin).
 */
static BoneExprId bone_parser_is_test(BoneParser *parser, BoneExprId value) {
    BoneToken is_token = bone_parser_advance(parser);
    size_t start = value == BONE_AST_NONE
        ? is_token.span.start : parser->tree->expressions[value].span.start;
    size_t pattern_mark = parser->tree->pattern_count;
    bool previous_suppression = parser->suppress_record_pattern;
    parser->suppress_record_pattern = parser->suppress_record_literal;
    BonePatternId pattern = bone_parser_pattern(parser);
    parser->suppress_record_pattern = previous_suppression;
    if (pattern == BONE_AST_NONE || value == BONE_AST_NONE) {
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = {.start = start, .end = is_token.span.end},
        });
    }
    bool binds = false;
    for (size_t index = pattern_mark; index < parser->tree->pattern_count; ++index) {
        binds = binds || parser->tree->patterns[index].kind == BONE_PATTERN_BINDING;
    }
    BoneSpan pattern_span = parser->tree->patterns[pattern].span;
    BoneExprId matched = bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_BOOL,
        .span = pattern_span,
        .as.bool_value = true,
    });
    BoneExprId unmatched = bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_BOOL,
        .span = is_token.span,
        .as.bool_value = false,
    });
    BonePatternId otherwise = bone_parser_add_pattern(parser, (BonePattern){
        .kind = BONE_PATTERN_WILDCARD,
        .span = is_token.span,
        .first_binding = BONE_AST_NONE,
    });
    if (matched == BONE_AST_NONE || unmatched == BONE_AST_NONE
        || otherwise == BONE_AST_NONE) return BONE_AST_NONE;
    BoneMatchArmId first_arm = bone_parser_add_match_arm(parser, (BoneMatchArm){
        .pattern = pattern,
        .guard = BONE_AST_NONE,
        .value = matched,
        .span = pattern_span,
        .next = BONE_AST_NONE,
    });
    BoneMatchArmId second_arm = bone_parser_add_match_arm(parser, (BoneMatchArm){
        .pattern = otherwise,
        .guard = BONE_AST_NONE,
        .value = unmatched,
        .span = is_token.span,
        .next = BONE_AST_NONE,
    });
    if (first_arm == BONE_AST_NONE || second_arm == BONE_AST_NONE) return BONE_AST_NONE;
    parser->tree->match_arms[first_arm].next = second_arm;
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_MATCH,
        .span = {.start = start, .end = pattern_span.end},
        .as.match_expr = {
            .scrutinee = value, .first_arm = first_arm, .is_test = true, .binds = binds,
        },
    });
}

/* Whether the last conjunct of an `&&` chain is a binding test, or a binding
   test absorbs the conjuncts after it: then a conjunct added to the chain
   goes into that test's first arm. */
static bool bone_parser_ends_in_binding_test(const BoneParser *parser, BoneExprId id) {
    while (id != BONE_AST_NONE) {
        const BoneExpr *expression = &parser->tree->expressions[id];
        if (expression->kind == BONE_EXPR_MATCH && expression->as.match_expr.binds) {
            return true;
        }
        if (expression->kind != BONE_EXPR_BINARY
            || expression->as.binary.operator_kind != BONE_TOKEN_AMP_AMP) return false;
        id = expression->as.binary.right;
    }
    return false;
}

/*
 * `left && right`. When the chain `left` ends in a binding test, `right`
 * becomes part of the value of the test's first arm, after the conjuncts it
 * already absorbed: `a is some(x) && x > 0` is `match a { some(x) => true &&
 * x > 0, _ => false }`, so the names a test binds are visible in the
 * conjuncts after it, which are evaluated only when it matched.
 */
static BoneExprId bone_parser_conjoin(BoneParser *parser, BoneExprId left,
    BoneToken operator_token, BoneExprId right) {
    size_t end = right == BONE_AST_NONE
        ? operator_token.span.end : parser->tree->expressions[right].span.end;
    if (left == BONE_AST_NONE || right == BONE_AST_NONE
        || !bone_parser_ends_in_binding_test(parser, left)) {
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_BINARY,
            .span = {
                .start = left == BONE_AST_NONE
                    ? operator_token.span.start
                    : parser->tree->expressions[left].span.start,
                .end = end,
            },
            .as.binary = {
                .left = left,
                .operator_kind = operator_token.kind,
                .right = right,
            },
        });
    }
    BoneExpr *expression = &parser->tree->expressions[left];
    if (expression->kind == BONE_EXPR_BINARY) {
        BoneExprId inner = bone_parser_conjoin(parser, expression->as.binary.right,
            operator_token, right);
        expression = &parser->tree->expressions[left];
        expression->as.binary.right = inner;
        expression->span.end = end;
        return left;
    }
    BoneMatchArmId arm = expression->as.match_expr.first_arm;
    BoneExprId value = bone_parser_conjoin(parser, parser->tree->match_arms[arm].value,
        operator_token, right);
    expression = &parser->tree->expressions[left];
    expression->span.end = end;
    parser->tree->match_arms[arm].value = value;
    return left;
}

/* A binding test whose names could be unbound where they are read: one that
   is a conjunct of the operand of an operator other than `&&`. */
static void bone_parser_reject_binding_tests(BoneParser *parser, BoneExprId id) {
    while (id != BONE_AST_NONE) {
        const BoneExpr *expression = &parser->tree->expressions[id];
        if (expression->kind == BONE_EXPR_BINARY
            && expression->as.binary.operator_kind == BONE_TOKEN_AMP_AMP) {
            bone_parser_reject_binding_tests(parser, expression->as.binary.left);
            id = expression->as.binary.right;
            continue;
        }
        if (expression->kind != BONE_EXPR_MATCH || !expression->as.match_expr.binds) return;
        bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-034", BONE_SEVERITY_ERROR,
            parser->tree->patterns[parser->tree->match_arms[
                expression->as.match_expr.first_arm].pattern].span,
            "a test that binds names must be a condition or a conjunct of one, "
            "not the operand of '!', '||' or another operator; use 'match' or "
            "'let ... else'");
        id = parser->tree->match_arms[expression->as.match_expr.first_arm].value;
    }
}

static BoneExprId bone_parser_expression(BoneParser *parser, unsigned int minimum_precedence) {
    if (parser->expression_depth >= 256) {
        bone_diagnostics_add(
            parser->diagnostics,
            "BONE-PARSE-013",
            BONE_SEVERITY_ERROR,
            bone_parser_current(parser).span,
            "expression nesting exceeds the compiler limit of 256"
        );
        BoneToken token = bone_parser_current(parser);
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = token.span,
        });
    }
    ++parser->expression_depth;

    BoneExprId left = bone_parser_unary_expression(parser);
    /* The last comparison that produced left, BONE_TOKEN_EOF when none did:
       `is` does not chain with any comparison, itself included. */
    BoneTokenKind comparison = BONE_TOKEN_EOF;
    for (;;) {
        BoneToken operator_token = bone_parser_current(parser);
        unsigned int precedence = operator_token.kind == BONE_TOKEN_IS
            ? BONE_PARSER_EQUALITY_PRECEDENCE
            : bone_parser_binary_precedence(operator_token.kind);
        if (precedence < minimum_precedence || precedence == 0) {
            break;
        }
        bool compares = precedence == BONE_PARSER_EQUALITY_PRECEDENCE
            || precedence == BONE_PARSER_ORDER_PRECEDENCE;
        if (compares && comparison != BONE_TOKEN_EOF
            && (operator_token.kind == BONE_TOKEN_IS || comparison == BONE_TOKEN_IS)) {
            bone_parser_error(parser, "BONE-PARSE-001", operator_token,
                "'is' does not chain with another comparison; add parentheses");
        }
        if (compares) comparison = operator_token.kind;
        if (operator_token.kind == BONE_TOKEN_IS) {
            left = bone_parser_is_test(parser, left);
            continue;
        }
        if (operator_token.kind == BONE_TOKEN_MINUS && left != BONE_AST_NONE
            && (bone_parser_at_next_arm(parser, parser->tree->expressions[left].span.end)
                || bone_parser_at_next_fails_guard(
                    parser, parser->tree->expressions[left].span.end))) {
            break;
        }
        bone_parser_advance(parser);
        BoneExprId right = bone_parser_expression(parser, precedence + 1);
        if (operator_token.kind == BONE_TOKEN_AMP_AMP) {
            left = bone_parser_conjoin(parser, left, operator_token, right);
            continue;
        }
        bone_parser_reject_binding_tests(parser, left);
        bone_parser_reject_binding_tests(parser, right);
        size_t end = right == BONE_AST_NONE
            ? operator_token.span.end
            : parser->tree->expressions[right].span.end;
        left = bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_BINARY,
            .span = {
                .start = left == BONE_AST_NONE
                    ? operator_token.span.start
                    : parser->tree->expressions[left].span.start,
                .end = end,
            },
            .as.binary = {
                .left = left,
                .operator_kind = operator_token.kind,
                .right = right,
            },
        });
    }

    --parser->expression_depth;
    return left;
}

static bool bone_parser_assignment_operator(BoneTokenKind kind) {
    return kind == BONE_TOKEN_EQUAL || kind == BONE_TOKEN_PLUS_EQUAL
        || kind == BONE_TOKEN_MINUS_EQUAL || kind == BONE_TOKEN_STAR_EQUAL
        || kind == BONE_TOKEN_SLASH_EQUAL || kind == BONE_TOKEN_PERCENT_EQUAL;
}

static BoneSpan bone_parser_loop_invariant_clause(
    BoneParser *parser,
    BoneToken keyword,
    BoneLoopInvariantId *first_invariant
) {
    BoneToken opening = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE,
            "expected an invariant block")) {
        return (BoneSpan){.start = keyword.span.start, .end = keyword.span.end};
    }
    BoneLoopInvariantId last = BONE_AST_NONE;
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        if (bone_parser_match(parser, BONE_TOKEN_COMMA)) {
            bone_parser_error(parser, "BONE-PARSE-020",
                parser->tokens->items[parser->cursor - 1],
                "expected an invariant expression before ','");
            continue;
        }
        size_t before = bone_parser_significant_index(parser);
        bool previous_suppression = parser->suppress_record_literal;
        parser->suppress_record_literal = true;
        BoneExprId expression = bone_parser_expression(parser, 1);
        parser->suppress_record_literal = previous_suppression;
        if (expression == BONE_AST_NONE) break;
        BoneSpan expression_span = parser->tree->expressions[expression].span;
        BoneLoopInvariantId invariant = bone_parser_add_loop_invariant(
            parser,
            (BoneLoopInvariant){
                .expression = expression,
                .span = expression_span,
                .next = BONE_AST_NONE,
            }
        );
        if (invariant == BONE_AST_NONE) break;
        if (*first_invariant == BONE_AST_NONE) *first_invariant = invariant;
        else parser->tree->loop_invariants[last].next = invariant;
        last = invariant;

        BoneToken next = bone_parser_current(parser);
        if (next.kind == BONE_TOKEN_RIGHT_BRACE || next.kind == BONE_TOKEN_EOF) continue;
        if (bone_parser_match(parser, BONE_TOKEN_COMMA)) {
            if (bone_parser_kind(parser) == BONE_TOKEN_RIGHT_BRACE) {
                bone_parser_error(parser, "BONE-PARSE-020", bone_parser_current(parser),
                    "expected an invariant expression after ','");
            }
            continue;
        }
        if (!bone_parser_has_line_break(parser, expression_span.end, next.span.start)) {
            bone_parser_error(parser, "BONE-PARSE-020", next,
                "expected a newline or ',' between invariant expressions");
        }
        if (bone_parser_significant_index(parser) <= before
            && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
            bone_parser_advance(parser);
        }
    }
    BoneToken closing = bone_parser_current(parser);
    if (*first_invariant == BONE_AST_NONE) {
        bone_parser_error(parser, "BONE-PARSE-020", closing,
            "an invariant block requires at least one expression");
    }
    bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE,
        "expected '}' after invariant expressions");
    return (BoneSpan){
        .start = keyword.span.start,
        .end = closing.kind == BONE_TOKEN_RIGHT_BRACE ? closing.span.end : opening.span.end,
    };
}

static BoneSpan bone_parser_loop_decreases_clause(
    BoneParser *parser,
    BoneToken keyword,
    BoneExprId *decreases
) {
    BoneToken opening = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE,
            "expected a decreases block")) {
        return (BoneSpan){.start = keyword.span.start, .end = keyword.span.end};
    }
    if (bone_parser_kind(parser) == BONE_TOKEN_RIGHT_BRACE) {
        bone_parser_error(parser, "BONE-PARSE-020", bone_parser_current(parser),
            "a decreases block requires exactly one expression");
    } else if (bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        bool previous_suppression = parser->suppress_record_literal;
        parser->suppress_record_literal = true;
        *decreases = bone_parser_expression(parser, 1);
        parser->suppress_record_literal = previous_suppression;
    }
    if (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        bone_parser_error(parser, "BONE-PARSE-020", bone_parser_current(parser),
            "a decreases block contains exactly one expression");
        while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
            && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
            bone_parser_advance(parser);
        }
    }
    BoneToken closing = bone_parser_current(parser);
    bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE,
        "expected '}' after decreases expression");
    return (BoneSpan){
        .start = keyword.span.start,
        .end = closing.kind == BONE_TOKEN_RIGHT_BRACE ? closing.span.end : opening.span.end,
    };
}

/*
 * Whether what follows `let` or `var` is a pattern rather than one name: a
 * tuple, a literal, or a name followed by the payload of a variant, the
 * fields of a record or another alternative.
 */
static bool bone_parser_at_let_pattern(BoneParser *parser) {
    BoneTokenKind first = bone_parser_kind(parser);
    if (first == BONE_TOKEN_IDENTIFIER) {
        BoneTokenKind second = bone_parser_peek_kind(parser, 1);
        return second == BONE_TOKEN_LEFT_PAREN || second == BONE_TOKEN_LEFT_BRACE;
    }
    return first == BONE_TOKEN_LEFT_PAREN || bone_parser_integer_literal(first)
        || first == BONE_TOKEN_STRING || first == BONE_TOKEN_TRUE
        || first == BONE_TOKEN_FALSE || first == BONE_TOKEN_MINUS;
}

static BoneStatementId bone_parser_statement(BoneParser *parser) {
    BoneToken start = bone_parser_current(parser);
    /* The statements the specification's Contract purity rejects in every
       predicate: a contract clause, a refinement, the body of a quantifier, a
       `match` or `recover` guard and a loop's `invariant` and `decreases`, at
       any depth; a lambda's body is a function body of its own and clears
       them. Every other impure statement is left to the contract checks. A
       statement reported here is reported once: a `break` outside a loop, or
       in a loop's own clauses, is not also BONE-PARSE-001. The message names
       the innermost predicate; a contract clause holds the others. */
    BoneParserPredicate predicate = parser->predicate;
    bool forbidden = (parser->contract_context != BONE_PARSER_CONTRACT_NONE
            || predicate != BONE_PARSER_PREDICATE_NONE)
        && (start.kind == BONE_TOKEN_RETURN || start.kind == BONE_TOKEN_FAIL
            || start.kind == BONE_TOKEN_PANIC || start.kind == BONE_TOKEN_LOOP
            || start.kind == BONE_TOKEN_WHILE || start.kind == BONE_TOKEN_FOR
            || start.kind == BONE_TOKEN_BREAK || start.kind == BONE_TOKEN_CONTINUE);
    if (forbidden) {
        bone_parser_error(parser, "BONE-PARSE-022", start,
            predicate == BONE_PARSER_PREDICATE_QUANTIFIER
                ? "this statement is not allowed in the body of a quantifier"
            : predicate == BONE_PARSER_PREDICATE_MATCH_GUARD
                ? "this statement is not allowed in a match guard"
            : predicate == BONE_PARSER_PREDICATE_RECOVER_GUARD
                ? "this statement is not allowed in a recover guard"
            : predicate == BONE_PARSER_PREDICATE_INVARIANT
                ? "this statement is not allowed in a loop invariant"
            : predicate == BONE_PARSER_PREDICATE_DECREASES
                ? "this statement is not allowed in a loop's decreases clause"
                : "this statement is not allowed in contract or refinement predicates");
    }
    BoneStatement statement = {
        .next = BONE_AST_NONE,
        .as.expression = BONE_AST_NONE,
    };
    if (bone_parser_kind(parser) == BONE_TOKEN_LET
        || bone_parser_kind(parser) == BONE_TOKEN_VAR) {
        bool mutable = bone_parser_kind(parser) == BONE_TOKEN_VAR;
        BoneToken keyword = bone_parser_advance(parser);
        BoneToken name = bone_parser_current(parser);
        BonePatternId pattern = BONE_AST_NONE;
        if (bone_parser_at_let_pattern(parser)) {
            /* At the top of a `let` pattern a bare name binds. */
            pattern = bone_parser_pattern_depth(parser, 0, true);
            if (mutable && pattern != BONE_AST_NONE) {
                bone_diagnostics_add(parser->diagnostics, "BONE-PARSE-032",
                    BONE_SEVERITY_ERROR,
                    (BoneSpan){keyword.span.start,
                        parser->tree->patterns[pattern].span.end},
                    "'var' declares one name; destructure with 'let' and copy "
                    "the parts into a 'var'");
            }
            name.span = (BoneSpan){0};
        } else {
            bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
                mutable ? "expected a binding name after 'var'"
                        : "expected a binding name after 'let'");
        }
        BoneExprId value = BONE_AST_NONE;
        BoneTypeId type_id = BONE_AST_NONE;
        BoneSpan type_span = {0};
        /* `let name: Type = value` states the type the value is expected
           to have. */
        if (bone_parser_match(parser, BONE_TOKEN_COLON)) {
            bone_parser_type(parser, &type_span, &type_id);
        }
        bone_parser_expect(parser, BONE_TOKEN_EQUAL,
            mutable ? "a var binding must be initialized"
                : type_id != BONE_AST_NONE ? "expected '=' after the binding's type"
                : "expected '=' after binding name");
        value = bone_parser_expression(parser, 1);
        BoneExprId else_block = BONE_AST_NONE;
        if (bone_parser_match(parser, BONE_TOKEN_ELSE)) {
            else_block = bone_parser_block_expression(parser);
        }
        statement.kind = mutable ? BONE_STATEMENT_VAR : BONE_STATEMENT_LET;
        statement.as.let_statement.name = name.span;
        statement.as.let_statement.value = value;
        statement.as.let_statement.type_id = type_id;
        statement.as.let_statement.pattern = pattern;
        statement.as.let_statement.else_block = else_block;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = else_block != BONE_AST_NONE
                ? parser->tree->expressions[else_block].span.end
                : value != BONE_AST_NONE ? parser->tree->expressions[value].span.end
                : type_id != BONE_AST_NONE ? type_span.end
                : pattern != BONE_AST_NONE ? parser->tree->patterns[pattern].span.end
                : name.span.end,
        };
    } else if (bone_parser_match(parser, BONE_TOKEN_PANIC)) {
        BoneExprId message = bone_parser_expression(parser, 1);
        statement.kind = BONE_STATEMENT_PANIC;
        statement.as.panic_statement.message = message;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = message == BONE_AST_NONE ? start.span.end
                : parser->tree->expressions[message].span.end,
        };
    } else if (bone_parser_match(parser, BONE_TOKEN_FAIL)) {
        BoneExprId error = bone_parser_expression(parser, 1);
        statement.kind = BONE_STATEMENT_FAIL;
        statement.as.fail_statement.error = error;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = error == BONE_AST_NONE ? start.span.end
                : parser->tree->expressions[error].span.end,
        };
    } else if (bone_parser_match(parser, BONE_TOKEN_UNREACHABLE)) {
        statement.kind = BONE_STATEMENT_UNREACHABLE;
        statement.span = start.span;
    } else if (bone_parser_match(parser, BONE_TOKEN_REQUIRE)) {
        bool previous_suppression = parser->suppress_record_literal;
        parser->suppress_record_literal = true;
        BoneExprId condition = bone_parser_expression(parser, 1);
        parser->suppress_record_literal = previous_suppression;
        bone_parser_expect(parser, BONE_TOKEN_ELSE,
            "expected 'else' after require condition");
        BoneExprId fallback = bone_parser_block_expression(parser);
        statement.kind = BONE_STATEMENT_REQUIRE;
        statement.as.require_statement.condition = condition;
        statement.as.require_statement.fallback_block = fallback;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = fallback == BONE_AST_NONE ? start.span.end
                : parser->tree->expressions[fallback].span.end,
        };
    } else if (bone_parser_match(parser, BONE_TOKEN_RETURN)) {
        /* The value begins on the line of `return`; a bare `return` (at the
           end of a line or before `}`) returns `()`, written as a unit with
           an empty span after the keyword. */
        BoneToken next = bone_parser_current(parser);
        BoneExprId value;
        if (next.kind == BONE_TOKEN_RIGHT_BRACE || next.kind == BONE_TOKEN_EOF
            || bone_parser_has_line_break(parser, start.span.end, next.span.start)) {
            value = bone_parser_add_expression(parser, (BoneExpr){
                .kind = BONE_EXPR_UNIT,
                .span = {.start = start.span.end, .end = start.span.end},
            });
        } else {
            value = bone_parser_expression(parser, 1);
        }
        statement.kind = BONE_STATEMENT_RETURN;
        statement.as.expression = value;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = value == BONE_AST_NONE ? start.span.end : parser->tree->expressions[value].span.end,
        };
    } else if (bone_parser_kind(parser) == BONE_TOKEN_FOR) {
        bone_parser_advance(parser);
        BoneExprId loop = bone_parser_iteration(parser, BONE_ITERATION_FOR, start);
        statement.kind = BONE_STATEMENT_FOR;
        statement.as.expression = loop;
        statement.span = loop == BONE_AST_NONE ? start.span
            : parser->tree->expressions[loop].span;
    } else if (bone_parser_kind(parser) == BONE_TOKEN_LOOP
        || bone_parser_kind(parser) == BONE_TOKEN_WHILE) {
        bool conditional = bone_parser_kind(parser) == BONE_TOKEN_WHILE;
        bone_parser_advance(parser);
        ++parser->loop_depth;
        BoneExprId condition = BONE_AST_NONE;
        BoneLoopInvariantId first_invariant = BONE_AST_NONE;
        BoneSpan invariant_span = {0};
        BoneExprId decreases = BONE_AST_NONE;
        BoneSpan decreases_span = {0};
        if (conditional) {
            bool previous_suppression = parser->suppress_record_literal;
            parser->suppress_record_literal = true;
            condition = bone_parser_expression(parser, 1);
            parser->suppress_record_literal = previous_suppression;
        }
        bool saw_invariant = false;
        bool saw_decreases = false;
        while (bone_parser_kind(parser) == BONE_TOKEN_INVARIANT
            || bone_parser_kind(parser) == BONE_TOKEN_DECREASES) {
            BoneToken clause = bone_parser_advance(parser);
            if (clause.kind == BONE_TOKEN_INVARIANT) {
                if (saw_invariant) {
                    bone_parser_error(parser, "BONE-PARSE-020", clause,
                        "a loop may have at most one invariant clause");
                }
                if (saw_decreases) {
                    bone_parser_error(parser, "BONE-PARSE-020", clause,
                        "invariant must precede decreases");
                }
                BoneLoopInvariantId parsed = BONE_AST_NONE;
                BoneParserPredicate outer_predicate = parser->predicate;
                parser->predicate = BONE_PARSER_PREDICATE_INVARIANT;
                BoneSpan span = bone_parser_loop_invariant_clause(parser, clause, &parsed);
                parser->predicate = outer_predicate;
                if (!saw_invariant) {
                    first_invariant = parsed;
                    invariant_span = span;
                }
                saw_invariant = true;
            } else {
                if (saw_decreases) {
                    bone_parser_error(parser, "BONE-PARSE-020", clause,
                        "a loop may have at most one decreases clause");
                }
                BoneExprId parsed = BONE_AST_NONE;
                BoneParserPredicate outer_predicate = parser->predicate;
                parser->predicate = BONE_PARSER_PREDICATE_DECREASES;
                BoneSpan span = bone_parser_loop_decreases_clause(parser, clause, &parsed);
                parser->predicate = outer_predicate;
                if (!saw_decreases) {
                    decreases = parsed;
                    decreases_span = span;
                }
                saw_decreases = true;
            }
        }
        BoneExprId body = bone_parser_block_expression(parser);
        --parser->loop_depth;
        statement.kind = conditional ? BONE_STATEMENT_WHILE : BONE_STATEMENT_LOOP;
        statement.as.loop_statement.condition = condition;
        statement.as.loop_statement.first_invariant = first_invariant;
        statement.as.loop_statement.invariant_span = invariant_span;
        statement.as.loop_statement.decreases = decreases;
        statement.as.loop_statement.decreases_span = decreases_span;
        statement.as.loop_statement.body = body;
        statement.span = (BoneSpan){
            .start = start.span.start,
            .end = body == BONE_AST_NONE ? start.span.end
                : parser->tree->expressions[body].span.end,
        };
    } else if (bone_parser_kind(parser) == BONE_TOKEN_BREAK
        || bone_parser_kind(parser) == BONE_TOKEN_CONTINUE) {
        bool is_break = bone_parser_kind(parser) == BONE_TOKEN_BREAK;
        bone_parser_advance(parser);
        statement.kind = is_break ? BONE_STATEMENT_BREAK : BONE_STATEMENT_CONTINUE;
        statement.span = start.span;
        if (parser->loop_depth == 0 && !forbidden) {
            bone_parser_error(
                parser,
                "BONE-PARSE-001",
                start,
                is_break ? "'break' is only valid inside a loop"
                         : "'continue' is only valid inside a loop"
            );
        }
        if (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE) {
            bone_parser_error(
                parser,
                "BONE-PARSE-001",
                bone_parser_current(parser),
                is_break ? "'break' must be the final statement in its block"
                         : "'continue' must be the final statement in its block"
            );
        }
    } else {
        parser->statement_if = bone_parser_kind(parser) == BONE_TOKEN_IF
            ? bone_parser_significant_index(parser) + 1 : 0;
        BoneExprId value = bone_parser_expression(parser, 1);
        BoneTokenKind operator_kind = bone_parser_kind(parser);
        if (bone_parser_assignment_operator(operator_kind)) {
            bone_parser_advance(parser);
            BoneExprId rhs = bone_parser_expression(parser, 1);
            statement.kind = BONE_STATEMENT_ASSIGNMENT;
            statement.as.assignment.target = value;
            statement.as.assignment.value = rhs;
            statement.as.assignment.operator_kind = operator_kind;
            statement.span = (BoneSpan){
                .start = value == BONE_AST_NONE ? start.span.start
                    : parser->tree->expressions[value].span.start,
                .end = rhs == BONE_AST_NONE ? start.span.end
                    : parser->tree->expressions[rhs].span.end,
            };
        } else {
            statement.kind = BONE_STATEMENT_EXPRESSION;
            statement.as.expression = value;
            statement.span = value == BONE_AST_NONE ? start.span
                : parser->tree->expressions[value].span;
        }
    }
    return bone_parser_add_statement(parser, statement);
}

static BoneExprId bone_parser_block_expression(BoneParser *parser) {
    BoneToken opening = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected a block")) {
        return bone_parser_add_expression(parser, (BoneExpr){
            .kind = BONE_EXPR_ERROR,
            .span = opening.span,
        });
    }
    bool previous_suppression = parser->suppress_record_literal;
    parser->suppress_record_literal = false;
    BoneStatementId first = BONE_AST_NONE;
    BoneStatementId last = BONE_AST_NONE;
    size_t errors = parser->diagnostics->count;
    bool separated = true;
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        BoneToken start = bone_parser_current(parser);
        size_t before = bone_parser_significant_index(parser);
        BoneStatementId statement = bone_parser_statement(parser);
        if (statement != BONE_AST_NONE) {
            if (first == BONE_AST_NONE) {
                first = statement;
            } else {
                parser->tree->statements[last].next = statement;
            }
            last = statement;
        }
        bone_parser_require_separator(parser, separated, errors, start,
            "expected a newline between statements");
        separated = bone_parser_separated(parser, false);
        bone_parser_significant_index(parser);
        if (parser->cursor <= before && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
            bone_parser_advance(parser);
        }
    }
    BoneToken closing = bone_parser_current(parser);
    bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE, "expected '}' after block");
    parser->suppress_record_literal = previous_suppression;
    return bone_parser_add_expression(parser, (BoneExpr){
        .kind = BONE_EXPR_BLOCK,
        .span = {.start = opening.span.start, .end = closing.span.end},
        .as.block.first_statement = first,
    });
}

static bool bone_parser_balanced_block(BoneParser *parser, const char *description) {
    BoneToken opening = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, description)) {
        return false;
    }
    size_t depth = 1;
    while (depth > 0 && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        BoneTokenKind kind = bone_parser_advance(parser).kind;
        if (kind == BONE_TOKEN_LEFT_BRACE) {
            ++depth;
        } else if (kind == BONE_TOKEN_RIGHT_BRACE) {
            --depth;
        }
    }
    if (depth != 0) {
        bone_diagnostics_add(
            parser->diagnostics,
            "BONE-PARSE-002",
            BONE_SEVERITY_ERROR,
            opening.span,
            "unterminated block"
        );
        return false;
    }
    return true;
}

/*
 * Whether the `fails` line at the cursor is a guard, `<error> when
 * <condition>`, rather than an error pattern. A pattern is `true`, `false`, a
 * parenthesized list, or a name optionally followed by one parenthesized or
 * braced list. A line that is exactly that and is not followed by `when` is
 * a pattern; every other line is a guard, whose error is an expression.
 */
static bool bone_parser_at_fails_guard(BoneParser *parser) {
    size_t mark = parser->cursor;
    BoneToken first = bone_parser_current(parser);
    bool shaped = first.kind == BONE_TOKEN_IDENTIFIER || first.kind == BONE_TOKEN_TRUE
        || first.kind == BONE_TOKEN_FALSE || first.kind == BONE_TOKEN_LEFT_PAREN;
    size_t end = first.span.end;
    if (shaped) {
        if (first.kind != BONE_TOKEN_LEFT_PAREN) bone_parser_advance(parser);
        BoneTokenKind opening = bone_parser_kind(parser);
        bool list = first.kind == BONE_TOKEN_LEFT_PAREN
            || (first.kind == BONE_TOKEN_IDENTIFIER
                && (opening == BONE_TOKEN_LEFT_PAREN || opening == BONE_TOKEN_LEFT_BRACE)
                && !bone_parser_has_line_break(
                    parser, first.span.end, bone_parser_current(parser).span.start));
        size_t depth = 0;
        while (list) {
            BoneToken token = bone_parser_current(parser);
            if (token.kind == BONE_TOKEN_EOF) break;
            bone_parser_advance(parser);
            end = token.span.end;
            if (token.kind == BONE_TOKEN_LEFT_PAREN || token.kind == BONE_TOKEN_LEFT_BRACE
                || token.kind == BONE_TOKEN_LEFT_BRACKET) {
                ++depth;
            } else if (token.kind == BONE_TOKEN_RIGHT_PAREN
                || token.kind == BONE_TOKEN_RIGHT_BRACE
                || token.kind == BONE_TOKEN_RIGHT_BRACKET) {
                if (--depth == 0) break;
            }
        }
    }
    BoneToken next = bone_parser_current(parser);
    bool guard = !shaped || next.kind == BONE_TOKEN_WHEN
        || (next.kind != BONE_TOKEN_COMMA && next.kind != BONE_TOKEN_RIGHT_BRACE
            && next.kind != BONE_TOKEN_EOF && next.kind != BONE_TOKEN_PIPE
            && !bone_parser_has_line_break(parser, end, next.span.start));
    parser->cursor = mark;
    return guard;
}

static bool bone_parser_contract_clause(
    BoneParser *parser,
    BoneContractClauseKind kind,
    BoneContractOwnerKind owner_kind,
    size_t owner,
    BoneToken clause_token,
    BoneContractClauseId *clause_id
) {
    BoneToken opening = bone_parser_current(parser);
    if (!bone_parser_expect(
        parser,
        BONE_TOKEN_LEFT_BRACE,
        "expected a block after the function clause"
    )) {
        return false;
    }
    BoneContractClauseId clause = bone_parser_add_contract_clause(
        parser,
        (BoneContractClause){
            .kind = kind,
            .span = {.start = clause_token.span.start, .end = opening.span.end},
            .first_condition = BONE_AST_NONE,
            .next = BONE_AST_NONE,
            .owner_kind = owner_kind,
            .owner = owner,
        }
    );
    if (clause == BONE_AST_NONE) return false;
    *clause_id = clause;

    BoneParserContractContext previous_context = parser->contract_context;
    parser->contract_context = kind == BONE_CONTRACT_REQUIRES || kind == BONE_CONTRACT_DECREASES
        ? BONE_PARSER_CONTRACT_REQUIRES
        : kind == BONE_CONTRACT_FAILS ? BONE_PARSER_CONTRACT_FAILS
        : BONE_PARSER_CONTRACT_ENSURES;
    BoneContractConditionId last_condition = BONE_AST_NONE;
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        if (bone_parser_match(parser, BONE_TOKEN_COMMA)) {
            bone_parser_error(
                parser,
                "BONE-PARSE-017",
                parser->tokens->items[parser->cursor - 1],
                "expected a contract condition before ','"
            );
            continue;
        }
        BoneToken first = bone_parser_current(parser);
        size_t before = bone_parser_significant_index(parser);
        /* A `fails` line is a guard, `<error> when <condition>`, or an error
           pattern for what the body may fail with. */
        BonePatternId pattern = BONE_AST_NONE;
        BoneExprId error = BONE_AST_NONE;
        bool conditioned = kind != BONE_CONTRACT_FAILS;
        size_t line_end = first.span.end;
        if (kind == BONE_CONTRACT_FAILS && bone_parser_at_fails_guard(parser)) {
            error = bone_parser_expression(parser, 1);
            if (error == BONE_AST_NONE) {
                parser->contract_context = previous_context;
                return false;
            }
            line_end = bone_parser_consumed_end(parser);
            conditioned = bone_parser_expect(parser, BONE_TOKEN_WHEN,
                "expected 'when' and a condition after the error of a fails line");
            if (!conditioned) {
                parser->contract_context = previous_context;
                return false;
            }
        } else if (kind == BONE_CONTRACT_FAILS) {
            pattern = bone_parser_pattern(parser);
            if (pattern == BONE_AST_NONE) {
                parser->contract_context = previous_context;
                return false;
            }
            line_end = bone_parser_consumed_end(parser);
        }
        BoneExprId expression = conditioned ? bone_parser_expression(parser, 1) : BONE_AST_NONE;
        if (conditioned && expression == BONE_AST_NONE) {
            parser->contract_context = previous_context;
            return false;
        }
        if (conditioned) line_end = bone_parser_consumed_end(parser);
        BoneContractConditionId condition = bone_parser_add_contract_condition(
            parser,
            (BoneContractCondition){
                .span = {.start = first.span.start, .end = line_end},
                .expression = expression,
                .pattern = pattern,
                .error = error,
                .next = BONE_AST_NONE,
                .owner_clause = clause,
            }
        );
        if (condition == BONE_AST_NONE) {
            parser->contract_context = previous_context;
            return false;
        }
        if (parser->tree->contract_clauses[clause].first_condition == BONE_AST_NONE) {
            parser->tree->contract_clauses[clause].first_condition = condition;
        } else {
            parser->tree->contract_conditions[last_condition].next = condition;
        }
        last_condition = condition;

        BoneToken next = bone_parser_current(parser);
        if (next.kind == BONE_TOKEN_RIGHT_BRACE || next.kind == BONE_TOKEN_EOF) continue;
        if (bone_parser_match(parser, BONE_TOKEN_COMMA)) continue;
        if (!bone_parser_has_line_break(parser, line_end, next.span.start)) {
            bone_parser_error(
                parser,
                "BONE-PARSE-017",
                next,
                "expected a newline or ',' between contract conditions"
            );
        }
        if (bone_parser_significant_index(parser) <= before
            && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
            bone_parser_advance(parser);
        }
    }
    BoneToken closing = bone_parser_current(parser);
    /* With a fails clause every error must match a line, so an empty one
       would forbid failing: say that by not declaring `fails<E>` instead. */
    if (kind == BONE_CONTRACT_FAILS && last_condition == BONE_AST_NONE
        && closing.kind == BONE_TOKEN_RIGHT_BRACE) {
        bone_parser_error(
            parser,
            "BONE-PARSE-017",
            closing,
            "a fails clause needs at least one line"
        );
    }
    if (kind == BONE_CONTRACT_DECREASES && closing.kind == BONE_TOKEN_RIGHT_BRACE
        && (last_condition == BONE_AST_NONE
            || parser->tree->contract_clauses[clause].first_condition != last_condition)) {
        bone_parser_error(
            parser,
            "BONE-PARSE-020",
            closing,
            "a decreases block contains exactly one expression"
        );
    }
    bool closed = bone_parser_expect(
        parser,
        BONE_TOKEN_RIGHT_BRACE,
        "expected '}' after contract conditions"
    );
    parser->tree->contract_clauses[clause].span.end = closing.span.end;
    parser->contract_context = previous_context;
    return closed;
}

static bool bone_parser_effect_clause(
    BoneParser *parser,
    BoneEffectOwnerKind owner_kind,
    size_t owner,
    BoneEffectId *first_effect
) {
    *first_effect = BONE_AST_NONE;
    BoneEffectId last_effect = BONE_AST_NONE;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected an effects block")) {
        return false;
    }
    size_t errors = parser->diagnostics->count;
    bool separated = true;
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        BoneToken first = bone_parser_current(parser);
        bool is_pure = bone_parser_match(parser, BONE_TOKEN_PURE);
        BoneSpan name = first.span;
        bool panic_effect = !is_pure && bone_parser_match(parser, BONE_TOKEN_PANIC);
        bool fails_effect = !is_pure && !panic_effect
            && bone_parser_match(parser, BONE_TOKEN_FAILS);
        if (!is_pure && !panic_effect && !fails_effect
            && !bone_parser_path(parser, &name, "expected an effect name")) {
            return false;
        }
        BoneSpan argument = {0};
        bool has_argument = false;
        BoneTypeId error_type = BONE_AST_NONE;
        size_t end = name.end;
        if (fails_effect) {
            /* `fails<E>`: the argument is a type, not an authority. */
            has_argument = true;
            if (!bone_parser_expect(parser, BONE_TOKEN_LESS,
                    "expected '<' and an error type after 'fails'")
                || !bone_parser_type(parser, &argument, &error_type)) return false;
            BoneToken closing = bone_parser_current(parser);
            if (!bone_parser_expect(parser, BONE_TOKEN_GREATER,
                    "expected '>' after the error type")) return false;
            end = closing.span.end;
        } else if (bone_parser_match(parser, BONE_TOKEN_LESS)) {
            has_argument = true;
            if (!bone_parser_path(parser, &argument, "expected an effect argument")) {
                return false;
            }
            BoneToken closing = bone_parser_current(parser);
            if (!bone_parser_expect(
                parser,
                BONE_TOKEN_GREATER,
                "expected '>' after effect argument"
            )) {
                return false;
            }
            end = closing.span.end;
        }
        BoneEffectId effect = bone_parser_add_effect(parser, (BoneEffect){
            .name = name,
            .argument = argument,
            .span = {.start = first.span.start, .end = end},
            .next = BONE_AST_NONE,
            .owner_kind = owner_kind,
            .owner = owner,
            .is_pure = is_pure,
            .has_argument = has_argument,
            .is_fails = fails_effect,
            .error_type = error_type,
        });
        if (effect == BONE_AST_NONE) return false;
        if (*first_effect == BONE_AST_NONE) *first_effect = effect;
        else parser->tree->effects[last_effect].next = effect;
        last_effect = effect;
        bone_parser_require_separator(parser, separated, errors, first,
            "expected a newline or ',' between effects");
        separated = bone_parser_separated(parser, true);
    }
    return bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE, "expected '}' after effects");
}

static bool bone_parser_named_type_list(
    BoneParser *parser,
    BoneTokenKind closing,
    bool retain_fields,
    BoneFieldId *first_field
) {
    *first_field = BONE_AST_NONE;
    BoneFieldId last_field = BONE_AST_NONE;
    if (bone_parser_match(parser, closing)) {
        return true;
    }
    for (;;) {
        BoneToken name = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a name")) {
            return false;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COLON, "expected ':' after the name")) {
            return false;
        }
        BoneSpan type_span;
        BoneTypeId type_id;
        if (!bone_parser_type(parser, &type_span, &type_id)) {
            return false;
        }
        if (retain_fields) {
            BoneFieldId field = bone_parser_add_field(parser, (BoneField){
                .name = name.span,
                .span = {.start = name.span.start, .end = type_span.end},
                .type = type_id,
                .next = BONE_AST_NONE,
            });
            if (field == BONE_AST_NONE) {
                return false;
            }
            if (*first_field == BONE_AST_NONE) {
                *first_field = field;
            } else {
                parser->tree->fields[last_field].next = field;
            }
            last_field = field;
        }
        if (bone_parser_match_list_end(parser, closing)) {
            return true;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between entries")) {
            return false;
        }
        if (bone_parser_match_list_end(parser, closing)) {
            return true;
        }
    }
}

static bool bone_parser_parameters(
    BoneParser *parser,
    bool retain,
    BoneParameterId *first_parameter
) {
    *first_parameter = BONE_AST_NONE;
    BoneParameterId last_parameter = BONE_AST_NONE;
    if (bone_parser_match(parser, BONE_TOKEN_RIGHT_PAREN)) {
        return true;
    }
    for (;;) {
        BoneToken name = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a parameter name")) {
            return false;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COLON, "expected ':' after the parameter name")) {
            return false;
        }
        BoneAccessMode access = BONE_ACCESS_OWNED;
        if (bone_parser_match(parser, BONE_TOKEN_BORROW)) access = BONE_ACCESS_SHARED;
        else if (bone_parser_match(parser, BONE_TOKEN_INOUT)) access = BONE_ACCESS_EXCLUSIVE;
        BoneSpan type;
        BoneTypeId type_id;
        if (!bone_parser_type(parser, &type, &type_id)) {
            return false;
        }
        if (retain) {
            BoneParameterId parameter = bone_parser_add_parameter(parser, (BoneParameter){
                .name = name.span,
                .type = type,
                .type_id = type_id,
                .next = BONE_AST_NONE,
                .access = access,
            });
            if (parameter == BONE_AST_NONE) {
                return false;
            }
            if (*first_parameter == BONE_AST_NONE) {
                *first_parameter = parameter;
            } else {
                parser->tree->parameters[last_parameter].next = parameter;
            }
            last_parameter = parameter;
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
            return true;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between parameters")) {
            return false;
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_PAREN)) {
            return true;
        }
    }
}

static bool bone_parser_generic_parameters(
    BoneParser *parser,
    bool type_supported,
    bool effect_supported,
    const char *refusal,
    BoneTypeParameterId *first_parameter,
    BoneEffectParameterId *first_effect_parameter
) {
    /* A declaration that takes no generic parameters, a trait, a
       capability or a member of one, passes `refusal`, which says so. */
    *first_parameter = BONE_AST_NONE;
    *first_effect_parameter = BONE_AST_NONE;
    if (!bone_parser_match(parser, BONE_TOKEN_LESS)) return true;
    BoneToken opening = parser->tokens->items[parser->cursor - 1];
    if (!type_supported && !effect_supported) {
        bone_parser_error(
            parser,
            "BONE-PARSE-018",
            opening,
            refusal
        );
    }
    if (bone_parser_match(parser, BONE_TOKEN_GREATER)) {
        bone_parser_error(
            parser,
            "BONE-PARSE-018",
            parser->tokens->items[parser->cursor - 1],
            "generic parameter lists cannot be empty"
        );
        return true;
    }
    BoneTypeParameterId last = BONE_AST_NONE;
    bool saw_effect = false;
    for (;;) {
        bool is_effect = bone_parser_match(parser, BONE_TOKEN_EFFECTS);
        if (is_effect && saw_effect) {
            bone_parser_error(
                parser, "BONE-PARSE-018", bone_parser_current(parser),
                "a function takes at most one effect-row parameter"
            );
        }
        if (!is_effect && saw_effect) {
            bone_parser_error(
                parser, "BONE-PARSE-018", bone_parser_current(parser),
                "type parameters must precede the effect parameter"
            );
        }
        BoneToken name = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a generic parameter name")) {
            return false;
        }
        if (bone_token_text_equal(parser->source, name, "_")) {
            bone_parser_error(
                parser,
                "BONE-PARSE-018",
                name,
                "'_' is not a generic parameter name"
            );
        }
        BoneSpan bound = {0};
        if (bone_parser_match(parser, BONE_TOKEN_COLON)) {
            BoneToken bound_name = bone_parser_current(parser);
            if (!bone_parser_expect(
                parser,
                BONE_TOKEN_IDENTIFIER,
                "expected a trait name after ':'"
            )) return false;
            bound = bound_name.span;
            if (is_effect || !type_supported || !effect_supported) {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-018",
                    bound_name,
                    is_effect ? "an effect-row parameter has no trait bound"
                        : "only a function's type parameter may carry a trait bound"
                );
                bound = (BoneSpan){0};
                size_t nested = 0;
                while (bone_parser_kind(parser) != BONE_TOKEN_EOF) {
                    BoneTokenKind kind = bone_parser_kind(parser);
                    if (kind == BONE_TOKEN_LESS) {
                        ++nested;
                    } else if (kind == BONE_TOKEN_GREATER) {
                        if (nested == 0) break;
                        --nested;
                    } else if (kind == BONE_TOKEN_COMMA && nested == 0) {
                        break;
                    }
                    bone_parser_advance(parser);
                }
            }
        }
        if (bone_parser_kind(parser) == BONE_TOKEN_EQUAL) {
            bone_parser_error(
                parser,
                "BONE-PARSE-018",
                bone_parser_current(parser),
                "a generic parameter has no default"
            );
            size_t nested = 0;
            while (bone_parser_kind(parser) != BONE_TOKEN_EOF) {
                BoneTokenKind kind = bone_parser_kind(parser);
                if (kind == BONE_TOKEN_LESS) {
                    ++nested;
                } else if (kind == BONE_TOKEN_GREATER) {
                    if (nested == 0) break;
                    --nested;
                } else if (kind == BONE_TOKEN_COMMA && nested == 0) {
                    break;
                }
                bone_parser_advance(parser);
            }
        }
        if (is_effect && !effect_supported) {
            bone_parser_error(
                parser, "BONE-PARSE-018", name,
                "only a function may take an effect-row parameter"
            );
        } else if (is_effect && !saw_effect) {
            BoneEffectParameterId parameter = bone_parser_add_effect_parameter(
                parser,
                (BoneEffectParameter){
                    .name = name.span,
                    .next = BONE_AST_NONE,
                    .owner_item = parser->tree->item_count,
                }
            );
            if (parameter == BONE_AST_NONE) return false;
            *first_effect_parameter = parameter;
        } else if (!is_effect && type_supported) {
            BoneTypeParameterId parameter = bone_parser_add_type_parameter(
                parser,
                (BoneTypeParameter){
                    .name = name.span,
                    .bound = bound,
                    .next = BONE_AST_NONE,
                    .owner_item = parser->tree->item_count,
                }
            );
            if (parameter == BONE_AST_NONE) return false;
            if (*first_parameter == BONE_AST_NONE) *first_parameter = parameter;
            else parser->tree->type_parameters[last].next = parameter;
            last = parameter;
        }
        saw_effect = saw_effect || is_effect;
        if (bone_parser_match_list_end(parser, BONE_TOKEN_GREATER)) return true;
        if (!bone_parser_expect(
            parser,
            BONE_TOKEN_COMMA,
            "expected ',' between generic parameters"
        )) return false;
        if (bone_parser_match_list_end(parser, BONE_TOKEN_GREATER)) return true;
    }
}

static bool bone_parser_function(
    BoneParser *parser,
    bool member,
    bool member_has_body,
    BoneEffectOwnerKind member_effect_owner,
    size_t effect_owner,
    BoneSpan *name,
    BoneSpan *whole,
    BoneExprId *body,
    BoneParameterId *first_parameter,
    BoneSpan *return_type,
    BoneTypeId *return_type_id,
    BoneEffectId *first_effect,
    bool *has_effect_clause,
    BoneContractClauseId *first_contract,
    bool *result_authority_from_self,
    BoneParameterId *result_authority_parameter,
    BoneTypeParameterId *first_type_parameter,
    BoneEffectParameterId *first_effect_parameter
) {
    *body = BONE_AST_NONE;
    *first_parameter = BONE_AST_NONE;
    *return_type = (BoneSpan){0};
    *return_type_id = BONE_AST_NONE;
    *first_effect = BONE_AST_NONE;
    *has_effect_clause = false;
    *first_contract = BONE_AST_NONE;
    *result_authority_from_self = false;
    *result_authority_parameter = BONE_AST_NONE;
    *first_type_parameter = BONE_AST_NONE;
    *first_effect_parameter = BONE_AST_NONE;
    BoneToken function_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_FUNCTION, "expected 'function'")) {
        return false;
    }
    BoneToken function_name = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a function name")) {
        return false;
    }
    *name = function_name.span;
    /* A member of a trait, an implementation or a capability has no
       generic parameters. */
    const char *refusal = !member ? NULL
        : member_effect_owner == BONE_EFFECT_OWNER_CAPABILITY_MEMBER
        ? "a capability operation has no type parameters and no effect-row parameter"
        : member_has_body
        ? "an implementation method has no type parameters and no effect-row parameter"
        : "a trait method has no type parameters and no effect-row parameter";
    if (!bone_parser_generic_parameters(
        parser, !member, !member, refusal, first_type_parameter, first_effect_parameter
    )) return false;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_PAREN, "expected '(' after the function name")) {
        return false;
    }
    if (!bone_parser_parameters(parser, true, first_parameter)) {
        return false;
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_ARROW, "expected '->' after function parameters")) {
        return false;
    }
    if (!bone_parser_type(parser, return_type, return_type_id)) {
        return false;
    }

    unsigned int last_clause = 0;
    bool seen[6] = {false, false, false, false, false, false};
    BoneContractClauseId last_contract = BONE_AST_NONE;
    for (;;) {
        BoneTokenKind kind = bone_parser_kind(parser);
        BoneToken current = bone_parser_current(parser);
        if (kind == BONE_TOKEN_IDENTIFIER
            && bone_token_text_equal(parser->source, current, "authority")) {
            bone_parser_advance(parser);
            if (last_clause != 0) {
                bone_diagnostics_add(
                    parser->diagnostics,
                    "BONE-PARSE-009",
                    BONE_SEVERITY_ERROR,
                    current.span,
                    "function clauses must be ordered as authority, effects, requires, ensures, fails, decreases"
                );
            }
            if (member && member_effect_owner == BONE_EFFECT_OWNER_TRAIT_METHOD) {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-019",
                    current,
                    "trait and implementation methods cannot declare authority clauses"
                );
                if (!bone_parser_balanced_block(parser, "expected an authority clause")) {
                    return false;
                }
                continue;
            }
            if (*result_authority_from_self
                || *result_authority_parameter != BONE_AST_NONE) {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-016",
                    current,
                    "duplicate return authority clause"
                );
            }
            bool valid_authority = bone_parser_expect(
                parser,
                BONE_TOKEN_LEFT_BRACE,
                "expected '{' after authority"
            );
            valid_authority = valid_authority && bone_parser_expect_identifier_text(
                parser,
                "result",
                "expected 'result' in return authority clause"
            );
            valid_authority = valid_authority && bone_parser_expect_identifier_text(
                parser,
                "derives_from",
                "expected 'derives_from' in return authority clause"
            );
            BoneToken authority_source = bone_parser_current(parser);
            valid_authority = valid_authority && bone_parser_expect(
                parser,
                BONE_TOKEN_IDENTIFIER,
                "expected an authority source"
            );
            valid_authority = valid_authority && bone_parser_expect(
                parser,
                BONE_TOKEN_RIGHT_BRACE,
                "expected '}' after authority"
            );
            if (!valid_authority) {
                while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
                    && bone_parser_kind(parser) != BONE_TOKEN_EOF
                    && !bone_parser_is_declaration_start(bone_parser_kind(parser))) {
                    bone_parser_advance(parser);
                }
                bone_parser_match(parser, BONE_TOKEN_RIGHT_BRACE);
                return false;
            }
            const BoneSyntaxType *authority_type
                = &parser->tree->types[*return_type_id];
            bool direct_capability = authority_type->kind == BONE_SYNTAX_TYPE_PATH
                && authority_type->is_capability
                && authority_type->first_argument == BONE_AST_NONE;
            if (!direct_capability) {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-016",
                    current,
                    "return authority requires a direct capability result type"
                );
            }
            if (member) {
                if (!bone_token_text_equal(parser->source, authority_source, "Self")) {
                    bone_parser_error(
                        parser,
                        "BONE-PARSE-016",
                        authority_source,
                        "capability-member result authority must derive from Self"
                    );
                } else {
                    *result_authority_from_self = direct_capability;
                }
            } else {
                BoneParameterId parameter = *first_parameter;
                size_t traversed = 0;
                while (parameter != BONE_AST_NONE) {
                    if (parameter >= parser->tree->parameter_count
                        || traversed++ >= parser->tree->parameter_count) {
                        parameter = BONE_AST_NONE;
                        break;
                    }
                    size_t parameter_length = parser->tree->parameters[parameter].name.end
                        - parser->tree->parameters[parameter].name.start;
                    size_t source_length = authority_source.span.end
                        - authority_source.span.start;
                    if (parameter_length == source_length
                        && memcmp(
                            parser->source->text
                                + parser->tree->parameters[parameter].name.start,
                            parser->source->text + authority_source.span.start,
                            source_length
                        ) == 0) break;
                    parameter = parser->tree->parameters[parameter].next;
                }
                if (parameter == BONE_AST_NONE) {
                    bone_parser_error(
                        parser,
                        "BONE-PARSE-016",
                        authority_source,
                        "return authority source must name a function parameter"
                    );
                } else {
                    const BoneSyntaxType *parameter_type = &parser->tree->types[
                        parser->tree->parameters[parameter].type_id
                    ];
                    bool capability_parameter
                        = parameter_type->kind == BONE_SYNTAX_TYPE_PATH
                        && parameter_type->is_capability
                        && parameter_type->first_argument == BONE_AST_NONE;
                    if (!capability_parameter) {
                        bone_parser_error(
                            parser,
                            "BONE-PARSE-016",
                            authority_source,
                            "return authority source must be a capability parameter"
                        );
                    }
                    *result_authority_parameter = direct_capability
                            && capability_parameter
                        ? parameter
                        : BONE_AST_NONE;
                }
            }
            continue;
        }
        unsigned int clause = 0;
        if (kind == BONE_TOKEN_EFFECTS) clause = 1;
        if (kind == BONE_TOKEN_REQUIRES) clause = 2;
        if (kind == BONE_TOKEN_ENSURES) clause = 3;
        if (kind == BONE_TOKEN_FAILS) clause = 4;
        if (kind == BONE_TOKEN_DECREASES) clause = 5;
        if (clause == 0) break;

        BoneToken clause_token = bone_parser_advance(parser);
        if (seen[clause]) {
            bone_diagnostics_add(
                parser->diagnostics,
                "BONE-PARSE-008",
                BONE_SEVERITY_ERROR,
                clause_token.span,
                clause == 2
                    ? "a function has one requires clause; "
                      "write each condition on its own line in it"
                : clause == 3
                    ? "a function has one ensures clause; "
                      "write each condition on its own line in it"
                    : "duplicate function clause"
            );
        }
        if (clause < last_clause) {
            bone_diagnostics_add(
                parser->diagnostics,
                "BONE-PARSE-009",
                BONE_SEVERITY_ERROR,
                clause_token.span,
                "function clauses must be ordered as authority, effects, requires, ensures, fails, decreases"
            );
        }
        seen[clause] = true;
        last_clause = clause;
        if (clause == 1) {
            *has_effect_clause = true;
            if (!bone_parser_effect_clause(
                parser,
                member ? member_effect_owner : BONE_EFFECT_OWNER_ITEM,
                effect_owner,
                first_effect
            )) return false;
        } else {
            if (clause == 2 && member && member_has_body
                && (member_effect_owner == BONE_EFFECT_OWNER_TRAIT_METHOD
                    || parser->implementing_interface)) {
                /* A caller that sees only the trait or the interface cannot
                   know about an extra requirement: its `requires` is the
                   whole precondition of every implementation. */
                bone_parser_error(
                    parser,
                    "BONE-PARSE-019",
                    clause_token,
                    member_effect_owner == BONE_EFFECT_OWNER_TRAIT_METHOD
                        ? "an implementation method cannot declare requires; "
                          "state the precondition on the trait method"
                        : "an operation of a capability that implements an interface "
                          "cannot declare requires; state the precondition on the "
                          "interface's operation"
                );
                if (!bone_parser_balanced_block(parser, "expected a requires clause")) {
                    return false;
                }
                continue;
            }
            if (clause == 5 && member && !member_has_body
                && member_effect_owner == BONE_EFFECT_OWNER_TRAIT_METHOD) {
                /* A measure bounds recursion through a body; a trait's
                   declaration has none. */
                bone_parser_error(
                    parser,
                    "BONE-PARSE-019",
                    clause_token,
                    "only a declaration with a body can declare decreases"
                );
                if (!bone_parser_balanced_block(parser, "expected a decreases clause")) {
                    return false;
                }
                continue;
            }
            BoneContractClauseId contract;
            if (!bone_parser_contract_clause(
                parser,
                clause == 2 ? BONE_CONTRACT_REQUIRES
                    : clause == 3 ? BONE_CONTRACT_ENSURES
                    : clause == 4 ? BONE_CONTRACT_FAILS : BONE_CONTRACT_DECREASES,
                !member ? BONE_CONTRACT_OWNER_ITEM
                    : member_effect_owner == BONE_EFFECT_OWNER_TRAIT_METHOD
                    ? BONE_CONTRACT_OWNER_TRAIT_METHOD : BONE_CONTRACT_OWNER_CAPABILITY_MEMBER,
                effect_owner,
                clause_token,
                &contract
            )) return false;
            if (*first_contract == BONE_AST_NONE) *first_contract = contract;
            else parser->tree->contract_clauses[last_contract].next = contract;
            last_contract = contract;
        }
    }

    if (bone_parser_kind(parser) == BONE_TOKEN_LEFT_BRACE) {
        *body = bone_parser_block_expression(parser);
        if (*body == BONE_AST_NONE) {
            return false;
        }
    } else if (!member && parser->intrinsic_declaration) {
        /* The compiler supplies the implementation. */
    } else if (!member || member_has_body) {
        bone_parser_error(
            parser,
            "BONE-PARSE-001",
            bone_parser_current(parser),
            member ? "an operation of a capability that implements an interface or is "
                     "built on a source must have a body"
                   : "expected a function body"
        );
        return false;
    } else if (member && seen[5] && member_effect_owner != BONE_EFFECT_OWNER_TRAIT_METHOD) {
        /* A measure bounds recursion through a body; an operation of an
           interface has none. */
        bone_parser_error(parser, "BONE-PARSE-019", function_token,
            "only a declaration with a body can declare decreases");
    }

    *whole = (BoneSpan){.start = function_token.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

static bool bone_parser_type_declaration(
    BoneParser *parser,
    BoneSpan *name,
    BoneSpan *whole,
    BoneTypeDeclarationFlavor *flavor,
    BoneTypeId *representation_type,
    BoneContractClauseId *first_contract,
    BoneTypeParameterId *first_type_parameter
) {
    BoneEffectParameterId unsupported_effect;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken name_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a type name")) return false;
    *name = name_token.span;
    if (!bone_parser_generic_parameters(
        parser, true, false, NULL, first_type_parameter, &unsupported_effect
    )) return false;
    if (!bone_parser_expect(parser, BONE_TOKEN_EQUAL, "expected '=' after the type name")) {
        return false;
    }
    BoneToken flavor_token = bone_parser_current(parser);
    if (bone_parser_match(parser, BONE_TOKEN_DISTINCT)) {
        *flavor = BONE_TYPE_DECLARATION_DISTINCT;
    } else if (bone_parser_match(parser, BONE_TOKEN_REFINED)) {
        *flavor = BONE_TYPE_DECLARATION_REFINED;
    } else {
        bone_parser_error(
            parser,
            "BONE-PARSE-001",
            flavor_token,
            "expected 'distinct' or 'refined' after '='"
        );
        return false;
    }
    if (!bone_parser_type(parser, NULL, representation_type)) return false;

    size_t end = parser->tree->types[*representation_type].span.end;
    *first_contract = BONE_AST_NONE;
    if (*flavor == BONE_TYPE_DECLARATION_REFINED) {
        BoneToken where_token = bone_parser_current(parser);
        if (!bone_parser_expect(
            parser, BONE_TOKEN_WHERE, "expected 'where' after the refined representation"
        )) return false;
        if (bone_parser_is_declaration_start(bone_parser_kind(parser))) {
            bone_parser_error(
                parser,
                "BONE-PARSE-011",
                bone_parser_current(parser),
                "expected a refinement predicate"
            );
            return false;
        }
        BoneParserContractContext previous_context = parser->contract_context;
        parser->contract_context = BONE_PARSER_CONTRACT_REQUIRES;
        size_t predicate_start = bone_parser_current(parser).span.start;
        BoneExprId predicate = bone_parser_expression(parser, 1);
        parser->contract_context = previous_context;
        if (predicate == BONE_AST_NONE
            || parser->tree->expressions[predicate].kind == BONE_EXPR_ERROR) {
            return false;
        }
        end = bone_parser_consumed_end(parser);
        /* `fails error`: what `try Type(value)` fails with when the
           predicate does not hold. */
        BoneExprId error = BONE_AST_NONE;
        if (bone_parser_match(parser, BONE_TOKEN_FAILS)) {
            if (bone_parser_is_declaration_start(bone_parser_kind(parser))
                || bone_parser_kind(parser) == BONE_TOKEN_EOF) {
                bone_parser_error(
                    parser,
                    "BONE-PARSE-011",
                    bone_parser_current(parser),
                    "expected the error a failed refinement fails with"
                );
                return false;
            }
            parser->contract_context = BONE_PARSER_CONTRACT_REQUIRES;
            error = bone_parser_expression(parser, 1);
            parser->contract_context = previous_context;
            if (error == BONE_AST_NONE
                || parser->tree->expressions[error].kind == BONE_EXPR_ERROR) {
                return false;
            }
            end = bone_parser_consumed_end(parser);
        }
        BoneContractClauseId clause = bone_parser_add_contract_clause(
            parser,
            (BoneContractClause){
                .kind = BONE_CONTRACT_REQUIRES,
                .span = {.start = where_token.span.start, .end = end},
                .first_condition = BONE_AST_NONE,
                .next = BONE_AST_NONE,
                .owner_kind = BONE_CONTRACT_OWNER_TYPE,
                .owner = parser->tree->item_count,
            }
        );
        if (clause == BONE_AST_NONE) return false;
        BoneContractConditionId condition = bone_parser_add_contract_condition(
            parser,
            (BoneContractCondition){
                .pattern = BONE_AST_NONE,
                .error = error,
                .span = {
                    .start = predicate_start,
                    .end = end,
                },
                .expression = predicate,
                .next = BONE_AST_NONE,
                .owner_clause = clause,
            }
        );
        if (condition == BONE_AST_NONE) return false;
        parser->tree->contract_clauses[clause].first_condition = condition;
        *first_contract = clause;
    } else if (bone_parser_kind(parser) == BONE_TOKEN_WHERE) {
        bone_parser_error(
            parser,
            "BONE-PARSE-001",
            bone_parser_current(parser),
            "distinct type declarations cannot have refinement predicates"
        );
        return false;
    }
    BoneToken trailing = bone_parser_current(parser);
    if (trailing.kind == BONE_TOKEN_IDENTIFIER
        && bone_token_text_equal(parser->source, trailing, "using")) {
        bone_parser_error(
            parser,
            "BONE-PARSE-001",
            trailing,
            "'using' is not part of Bone; a refined type states its predicate after 'where'"
        );
        return false;
    }
    *whole = (BoneSpan){.start = opening.span.start, .end = end};
    return true;
}

/* `type Name<T, ...>` under @intrinsic: a type whose values the compiler
   builds. It has no fields a program can name. */
static bool bone_parser_intrinsic_type(
    BoneParser *parser,
    BoneSpan *name,
    BoneSpan *whole,
    BoneTypeParameterId *first_type_parameter
) {
    BoneEffectParameterId unsupported_effect;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken name_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a type name")) return false;
    *name = name_token.span;
    if (!bone_parser_generic_parameters(
        parser, true, false, NULL, first_type_parameter, &unsupported_effect
    )) return false;
    *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

static bool bone_parser_record(
    BoneParser *parser,
    BoneSpan *name,
    BoneSpan *whole,
    BoneFieldId *first_field,
    BoneTypeParameterId *first_type_parameter
) {
    BoneEffectParameterId unsupported_effect;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken name_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a record name")) {
        return false;
    }
    *name = name_token.span;
    if (!bone_parser_generic_parameters(
        parser, true, false, NULL, first_type_parameter, &unsupported_effect
    )) return false;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' after the record name")) {
        return false;
    }
    if (!bone_parser_named_type_list(
        parser,
        BONE_TOKEN_RIGHT_BRACE,
        true,
        first_field
    )) {
        return false;
    }
    *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

static bool bone_parser_enum(
    BoneParser *parser,
    BoneSpan *name,
    BoneSpan *whole,
    BoneVariantId *first_variant,
    BoneTypeParameterId *first_type_parameter
) {
    BoneEffectParameterId unsupported_effect;
    *first_variant = BONE_AST_NONE;
    BoneVariantId last_variant = BONE_AST_NONE;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken name_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected an enum name")) {
        return false;
    }
    *name = name_token.span;
    if (!bone_parser_generic_parameters(
        parser, true, false, NULL, first_type_parameter, &unsupported_effect
    )) return false;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' after the enum name")) {
        return false;
    }
    if (bone_parser_match(parser, BONE_TOKEN_RIGHT_BRACE)) {
        *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
        return true;
    }
    for (;;) {
        BoneToken variant_name = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected an enum variant")) {
            return false;
        }
        BoneFieldId variant_fields = BONE_AST_NONE;
        size_t variant_end = variant_name.span.end;
        if (bone_parser_match(parser, BONE_TOKEN_LEFT_PAREN)
        ) {
            if (!bone_parser_named_type_list(
                parser,
                BONE_TOKEN_RIGHT_PAREN,
                true,
                &variant_fields
            )) {
                return false;
            }
            variant_end = parser->tokens->items[parser->cursor - 1].span.end;
        }
        BoneVariantId variant = bone_parser_add_variant(parser, (BoneVariant){
            .name = variant_name.span,
            .span = {.start = variant_name.span.start, .end = variant_end},
            .first_field = variant_fields,
            .next = BONE_AST_NONE,
            .owner_item = parser->tree->item_count,
        });
        if (variant == BONE_AST_NONE) return false;
        if (*first_variant == BONE_AST_NONE) {
            *first_variant = variant;
        } else {
            parser->tree->variants[last_variant].next = variant;
        }
        last_variant = variant;
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) {
            break;
        }
        if (!bone_parser_expect(parser, BONE_TOKEN_COMMA, "expected ',' between enum variants")) {
            return false;
        }
        if (bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE)) {
            break;
        }
    }
    *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

static bool bone_parser_capability(
    BoneParser *parser,
    BoneSpan *name,
    BoneSpan *whole,
    BoneSpan *interface_name,
    BoneCapabilityMemberId *first_member,
    BoneParameterId *source_parameter
) {
    *first_member = BONE_AST_NONE;
    *source_parameter = BONE_AST_NONE;
    *interface_name = (BoneSpan){0};
    BoneCapabilityMemberId last_member = BONE_AST_NONE;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken name_token = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected a capability name")) {
        return false;
    }
    *name = name_token.span;
    BoneTypeParameterId unsupported_parameters;
    BoneEffectParameterId unsupported_effect;
    if (!bone_parser_generic_parameters(
        parser, false, false, "a capability is not generic", &unsupported_parameters,
        &unsupported_effect
    )) return false;
    /* `capability Name: Interface from source: capability Type { … }`, both
       parts optional: the interface it implements, and the capability it is
       built on. */
    if (bone_parser_kind(parser) == BONE_TOKEN_COLON) {
        bone_parser_advance(parser);
        BoneToken declared = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
            "expected the name of the interface the capability implements")) return false;
        *interface_name = declared.span;
    }
    bool derived = false;
    BoneToken from = bone_parser_current(parser);
    if (from.kind == BONE_TOKEN_IDENTIFIER
        && bone_token_text_equal(parser->source, from, "from")) {
        derived = true;
        bone_parser_advance(parser);
        BoneToken source_name = bone_parser_current(parser);
        if (!bone_parser_expect(
                parser,
                BONE_TOKEN_IDENTIFIER,
                "expected a source name after 'from'"
            )
            || !bone_parser_expect(
                parser,
                BONE_TOKEN_COLON,
                "expected ':' after the capability source name"
            )) {
            return false;
        }
        BoneSpan source_type;
        BoneTypeId source_type_id;
        if (!bone_parser_type(parser, &source_type, &source_type_id)) return false;
        const BoneSyntaxType *type = &parser->tree->types[source_type_id];
        if (type->kind != BONE_SYNTAX_TYPE_PATH || !type->is_capability
            || type->first_argument != BONE_AST_NONE) {
            bone_parser_error(
                parser,
                "BONE-PARSE-016",
                from,
                "a capability's source must have a direct capability type"
            );
        }
        *source_parameter = bone_parser_add_parameter(parser, (BoneParameter){
            .name = source_name.span,
            .type = source_type,
            .type_id = source_type_id,
            .next = BONE_AST_NONE,
        });
        if (*source_parameter == BONE_AST_NONE) return false;
    }
    bool implementation = derived || interface_name->end != interface_name->start;
    parser->implementing_interface = interface_name->end != interface_name->start;
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' after the capability name")) {
        return false;
    }
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        size_t parameter_mark = parser->tree->parameter_count;
        size_t type_mark = parser->tree->type_count;
        size_t type_argument_mark = parser->tree->type_argument_count;
        size_t type_parameter_mark = parser->tree->type_parameter_count;
        size_t effect_parameter_mark = parser->tree->effect_parameter_count;
        size_t effect_mark = parser->tree->effect_count;
        size_t expression_mark = parser->tree->expression_count;
        size_t statement_mark = parser->tree->statement_count;
        size_t argument_mark = parser->tree->argument_count;
        size_t pattern_mark = parser->tree->pattern_count;
        size_t pattern_binding_mark = parser->tree->pattern_binding_count;
        size_t match_arm_mark = parser->tree->match_arm_count;
        size_t contract_clause_mark = parser->tree->contract_clause_count;
        size_t contract_condition_mark = parser->tree->contract_condition_count;
        BoneSpan member_name;
        BoneSpan member_span;
        BoneExprId member_body;
        BoneParameterId member_parameters;
        BoneSpan member_return_type;
        BoneTypeId member_return_type_id;
        BoneEffectId member_effects;
        bool member_has_effects;
        BoneContractClauseId member_contracts;
        bool member_result_authority_from_self;
        BoneParameterId member_result_authority_parameter;
        BoneTypeParameterId member_type_parameters;
        BoneEffectParameterId member_effect_parameter;
        if (!bone_parser_function(
            parser,
            true,
            implementation,
            BONE_EFFECT_OWNER_CAPABILITY_MEMBER,
            parser->tree->capability_member_count,
            &member_name,
            &member_span,
            &member_body,
            &member_parameters,
            &member_return_type,
            &member_return_type_id,
            &member_effects,
            &member_has_effects,
            &member_contracts,
            &member_result_authority_from_self,
            &member_result_authority_parameter,
            &member_type_parameters,
            &member_effect_parameter
        )) {
            parser->tree->parameter_count = parameter_mark;
            parser->tree->type_count = type_mark;
            parser->tree->type_argument_count = type_argument_mark;
            parser->tree->type_parameter_count = type_parameter_mark;
            parser->tree->effect_parameter_count = effect_parameter_mark;
            parser->tree->effect_count = effect_mark;
            parser->tree->expression_count = expression_mark;
            parser->tree->statement_count = statement_mark;
            parser->tree->argument_count = argument_mark;
            parser->tree->pattern_count = pattern_mark;
            parser->tree->pattern_binding_count = pattern_binding_mark;
            parser->tree->match_arm_count = match_arm_mark;
            parser->tree->contract_clause_count = contract_clause_mark;
            parser->tree->contract_condition_count = contract_condition_mark;
            if (bone_parser_kind(parser) != BONE_TOKEN_EOF
                && bone_parser_kind(parser) != BONE_TOKEN_FUNCTION
                && bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE) {
                bone_parser_advance(parser);
            }
        } else {
            BoneCapabilityMemberId member = bone_parser_add_capability_member(
                parser,
                (BoneCapabilityMember){
                    .name = member_name,
                    .span = member_span,
                    .first_parameter = member_parameters,
                    .return_type = member_return_type,
                    .return_type_id = member_return_type_id,
                    .first_effect = member_effects,
                    .first_contract = member_contracts,
                    .body = member_body,
                    .next = BONE_AST_NONE,
                    .owner_item = parser->tree->item_count,
                    .has_effect_clause = member_has_effects,
                    .result_authority_from_self = member_result_authority_from_self,
                }
            );
            if (member == BONE_AST_NONE) return false;
            if (*first_member == BONE_AST_NONE) *first_member = member;
            else parser->tree->capability_members[last_member].next = member;
            last_member = member;
        }
    }
    parser->implementing_interface = false;
    if (!bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE, "expected '}' after capability members")) {
        return false;
    }
    /* A capability is an interface, whose operations have no bodies, or an
       implementation, whose operations all have one. */
    bool bodies = false;
    bool bodiless = false;
    for (BoneCapabilityMemberId member = *first_member; member != BONE_AST_NONE;
        member = parser->tree->capability_members[member].next) {
        if (parser->tree->capability_members[member].body == BONE_AST_NONE) bodiless = true;
        else bodies = true;
    }
    if (bodies && bodiless) {
        bone_parser_error(parser, "BONE-PARSE-019", name_token,
            "a capability's operations either all have bodies or none has one");
    }
    *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

static void bone_parser_recover_trait_method(BoneParser *parser, size_t method_start) {
    parser->cursor = method_start;
    size_t braces = 0;
    size_t parentheses = 0;
    size_t brackets = 0;
    bool at_start = true;
    while (bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        BoneTokenKind kind = bone_parser_kind(parser);
        bool top_level = braces == 0 && parentheses == 0 && brackets == 0;
        if (kind == BONE_TOKEN_FUNCTION && top_level && !at_start) {
            return;
        }
        if (kind == BONE_TOKEN_RIGHT_BRACE && braces == 0
            && parentheses == 0 && brackets == 0) {
            return;
        }
        if (kind == BONE_TOKEN_LEFT_BRACE) {
            ++braces;
        } else if (kind == BONE_TOKEN_RIGHT_BRACE && braces != 0) {
            --braces;
        } else if (kind == BONE_TOKEN_LEFT_PAREN) {
            ++parentheses;
        } else if (kind == BONE_TOKEN_RIGHT_PAREN && parentheses != 0) {
            --parentheses;
        } else if (kind == BONE_TOKEN_LEFT_BRACKET) {
            ++brackets;
        } else if (kind == BONE_TOKEN_RIGHT_BRACKET && brackets != 0) {
            --brackets;
        }
        bone_parser_advance(parser);
        at_start = false;
    }
}

static bool bone_parser_trait_like(
    BoneParser *parser,
    bool implementation,
    BoneSpan *name,
    BoneSpan *whole,
    BoneSpan *trait_name,
    BoneTypeId *implementation_type,
    BoneTraitMethodId *first_method
) {
    *first_method = BONE_AST_NONE;
    *implementation_type = BONE_AST_NONE;
    *trait_name = (BoneSpan){0};
    BoneTraitMethodId last = BONE_AST_NONE;
    BoneToken opening = bone_parser_advance(parser);
    BoneToken declared = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
        implementation ? "expected a trait name after 'implementation'"
                       : "expected a trait name")) return false;
    *name = declared.span;
    if (implementation) {
        *trait_name = declared.span;
        if (!bone_parser_expect(parser, BONE_TOKEN_FOR, "expected 'for' after trait name")) {
            return false;
        }
        BoneSpan target;
        if (!bone_parser_type(parser, &target, implementation_type)) return false;
        *name = (BoneSpan){.start = opening.span.start, .end = target.end};
    } else if (bone_parser_kind(parser) == BONE_TOKEN_LESS) {
        BoneTypeParameterId unsupported;
        BoneEffectParameterId unsupported_effect;
        if (!bone_parser_generic_parameters(
            parser, false, false, "a trait is not generic", &unsupported, &unsupported_effect
        )) return false;
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_BRACE, "expected '{' before methods")) {
        return false;
    }
    while (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_BRACE
        && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        size_t method_start = bone_parser_significant_index(parser);
        size_t parameter_mark = parser->tree->parameter_count;
        size_t type_mark = parser->tree->type_count;
        size_t type_argument_mark = parser->tree->type_argument_count;
        size_t effect_mark = parser->tree->effect_count;
        size_t expression_mark = parser->tree->expression_count;
        size_t statement_mark = parser->tree->statement_count;
        size_t argument_mark = parser->tree->argument_count;
        size_t pattern_mark = parser->tree->pattern_count;
        size_t pattern_binding_mark = parser->tree->pattern_binding_count;
        size_t match_arm_mark = parser->tree->match_arm_count;
        size_t contract_clause_mark = parser->tree->contract_clause_count;
        size_t contract_condition_mark = parser->tree->contract_condition_count;
        BoneSpan method_name;
        BoneSpan method_span;
        BoneExprId body;
        BoneParameterId parameters;
        BoneSpan return_type;
        BoneTypeId return_type_id;
        BoneEffectId effects;
        bool has_effects;
        BoneContractClauseId contracts;
        bool result_self;
        BoneParameterId result_parameter;
        BoneTypeParameterId type_parameters;
        BoneEffectParameterId effect_parameter;
        size_t method_id = parser->tree->trait_method_count;
        bool parsed = bone_parser_function(
            parser,
            true,
            implementation,
            BONE_EFFECT_OWNER_TRAIT_METHOD,
            method_id,
            &method_name,
            &method_span,
            &body,
            &parameters,
            &return_type,
            &return_type_id,
            &effects,
            &has_effects,
            &contracts,
            &result_self,
            &result_parameter,
            &type_parameters,
            &effect_parameter
        );
        if (!parsed) {
            parser->tree->parameter_count = parameter_mark;
            parser->tree->type_count = type_mark;
            parser->tree->type_argument_count = type_argument_mark;
            parser->tree->effect_count = effect_mark;
            parser->tree->expression_count = expression_mark;
            parser->tree->statement_count = statement_mark;
            parser->tree->argument_count = argument_mark;
            parser->tree->pattern_count = pattern_mark;
            parser->tree->pattern_binding_count = pattern_binding_mark;
            parser->tree->match_arm_count = match_arm_mark;
            parser->tree->contract_clause_count = contract_clause_mark;
            parser->tree->contract_condition_count = contract_condition_mark;
            bone_parser_recover_trait_method(parser, method_start);
            continue;
        }
        if (!has_effects) {
            bone_parser_error(
                parser,
                "BONE-PARSE-019",
                (BoneToken){.kind = BONE_TOKEN_FUNCTION, .span = method_span},
                "trait and implementation methods require explicit effects"
            );
        }
        BoneTraitMethodId method = bone_parser_add_trait_method(parser, (BoneTraitMethod){
            .name = method_name,
            .span = method_span,
            .first_parameter = parameters,
            .return_type = return_type,
            .return_type_id = return_type_id,
            .first_effect = effects,
            .first_contract = contracts,
            .body = body,
            .next = BONE_AST_NONE,
            .owner_item = parser->tree->item_count,
            .has_effect_clause = has_effects,
        });
        if (method == BONE_AST_NONE) return false;
        if (*first_method == BONE_AST_NONE) *first_method = method;
        else parser->tree->trait_methods[last].next = method;
        last = method;
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_RIGHT_BRACE, "expected '}' after methods")) {
        return false;
    }
    *whole = (BoneSpan){.start = opening.span.start, .end = bone_parser_consumed_end(parser)};
    return true;
}

typedef enum {
    BONE_ANNOTATION_OTHER,
    BONE_ANNOTATION_STABLE,
    BONE_ANNOTATION_ENTRY,
    BONE_ANNOTATION_INTRINSIC,
} BoneAnnotationKind;

typedef struct {
    BoneAnnotationKind kind;
    BoneSpan argument;
    BoneSpan span;
} BoneParsedAnnotation;

static BoneParsedAnnotation bone_parser_annotation(BoneParser *parser) {
    bone_parser_advance(parser);
    BoneToken name = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected an annotation name")) {
        return (BoneParsedAnnotation){0};
    }
    if (bone_token_text_equal(parser->source, name, "entry")) {
        if (bone_parser_kind(parser) == BONE_TOKEN_LEFT_PAREN) {
            BoneToken opening = bone_parser_advance(parser);
            bone_diagnostics_add(
                parser->diagnostics,
                "BONE-PARSE-025",
                BONE_SEVERITY_ERROR,
                opening.span,
                "@entry does not accept arguments"
            );
            if (bone_parser_kind(parser) != BONE_TOKEN_RIGHT_PAREN) bone_parser_advance(parser);
            bone_parser_expect(parser, BONE_TOKEN_RIGHT_PAREN, "expected ')' after annotation");
        }
        return (BoneParsedAnnotation){
            .kind = BONE_ANNOTATION_ENTRY,
            .span = name.span,
        };
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_LEFT_PAREN, "expected '(' after annotation name")) {
        return (BoneParsedAnnotation){0};
    }
    BoneToken argument = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_STRING, "expected a string annotation argument")) {
        return (BoneParsedAnnotation){0};
    }
    if (parser->source->text[argument.span.start] == 'R') {
        /* An identity or intrinsic name is read as written. */
        bone_parser_error(parser, "BONE-PARSE-001", argument,
            "an annotation argument is a text in double quotes, not a raw text");
        return (BoneParsedAnnotation){0};
    }
    if (!bone_parser_expect(parser, BONE_TOKEN_RIGHT_PAREN, "expected ')' after annotation")) {
        return (BoneParsedAnnotation){0};
    }
    return (BoneParsedAnnotation){
        .kind = bone_token_text_equal(parser->source, name, "stable")
            ? BONE_ANNOTATION_STABLE
            : bone_token_text_equal(parser->source, name, "intrinsic")
                ? BONE_ANNOTATION_INTRINSIC : BONE_ANNOTATION_OTHER,
        .argument = argument.span,
        .span = name.span,
    };
}

static bool bone_parser_is_declaration_start(BoneTokenKind kind) {
    return kind == BONE_TOKEN_AT || kind == BONE_TOKEN_PUBLIC || kind == BONE_TOKEN_PRIVATE
        || kind == BONE_TOKEN_RECORD || kind == BONE_TOKEN_ENUM || kind == BONE_TOKEN_TYPE
        || kind == BONE_TOKEN_CAPABILITY || kind == BONE_TOKEN_TRAIT
        || kind == BONE_TOKEN_IMPLEMENTATION || kind == BONE_TOKEN_FUNCTION
        || kind == BONE_TOKEN_TEST;
}

static size_t bone_parse_next_significant(const BoneTokens *tokens, size_t index) {
    while (index < tokens->count && bone_token_is_trivia(tokens->items[index].kind)) ++index;
    return index;
}

bool bone_parse_resumes_at(const BoneSource *source, const BoneTokens *tokens, size_t index) {
    if (index >= tokens->count) return false;
    BoneTokenKind kind = tokens->items[index].kind;
    if (!bone_parser_is_declaration_start(kind)) return false;
    if (kind == BONE_TOKEN_FUNCTION) {
        size_t next = bone_parse_next_significant(tokens, index + 1);
        if (next < tokens->count && tokens->items[next].kind == BONE_TOKEN_LEFT_PAREN) return false;
    }
    size_t previous = index;
    while (previous > 0 && bone_token_is_trivia(tokens->items[previous - 1].kind)) --previous;
    if (previous == 0) return true;
    for (size_t at = tokens->items[previous - 1].span.end; at < tokens->items[index].span.start; ++at) {
        if (source->text[at] == '\n') return true;
    }
    return false;
}

static int bone_parse_error_order(const BoneDiagnostic *left, const BoneDiagnostic *right) {
    if (left->span.start != right->span.start) return left->span.start < right->span.start ? -1 : 1;
    int code = strcmp(left->code, right->code);
    return code != 0 ? code : strcmp(left->message, right->message);
}

void bone_parse_first_error_per_region(
    const BoneSource *source,
    const BoneTokens *tokens,
    BoneDiagnostics *diagnostics,
    size_t first
) {
    if (diagnostics->count <= first + 1) return;
    /* The region of an error is the number of lines bone_parse_resumes_at
       that begin at or before it; each region keeps its first error. */
    size_t *starts = malloc((tokens->count + 1) * sizeof(*starts));
    if (starts == NULL) {
        diagnostics->allocation_failed = true;
        return;
    }
    size_t start_count = 0;
    for (size_t token = 0; token < tokens->count; ++token) {
        if (bone_parse_resumes_at(source, tokens, token)) {
            starts[start_count++] = tokens->items[token].span.start;
        }
    }
    size_t kept = first;
    size_t *regions = malloc((diagnostics->count - first) * sizeof(*regions));
    if (regions == NULL) {
        free(starts);
        diagnostics->allocation_failed = true;
        return;
    }
    for (size_t index = first; index < diagnostics->count; ++index) {
        BoneDiagnostic error = diagnostics->items[index];
        size_t low = 0;
        size_t high = start_count;
        while (low < high) {
            size_t middle = low + (high - low) / 2;
            if (starts[middle] <= error.span.start) low = middle + 1; else high = middle;
        }
        size_t held = first;
        while (held < kept && regions[held - first] != low) ++held;
        if (held == kept) {
            regions[kept - first] = low;
            diagnostics->items[kept++] = error;
        } else if (bone_parse_error_order(&error, &diagnostics->items[held]) < 0) {
            diagnostics->items[held] = error;
        }
    }
    diagnostics->count = kept;
    free(regions);
    free(starts);
}

static void bone_parser_recover_declaration(BoneParser *parser, size_t failed_at) {
    bone_parser_significant_index(parser);
    if (parser->cursor <= failed_at && bone_parser_kind(parser) != BONE_TOKEN_EOF) {
        bone_parser_advance(parser);
    }
    while (bone_parser_kind(parser) != BONE_TOKEN_EOF
        && (!bone_parser_is_declaration_start(bone_parser_kind(parser))
            || (bone_parser_kind(parser) == BONE_TOKEN_FUNCTION
                && bone_parser_peek_kind(parser, 1) == BONE_TOKEN_LEFT_PAREN))) {
        bone_parser_advance(parser);
    }
}

static void bone_parser_declaration(BoneParser *parser) {
    size_t failed_at = bone_parser_significant_index(parser);
    size_t diagnostics_mark = parser->diagnostics->count;
    size_t parameter_mark = parser->tree->parameter_count;
    size_t type_mark = parser->tree->type_count;
    size_t type_argument_mark = parser->tree->type_argument_count;
    size_t type_parameter_mark = parser->tree->type_parameter_count;
    size_t effect_parameter_mark = parser->tree->effect_parameter_count;
    size_t field_mark = parser->tree->field_count;
    size_t variant_mark = parser->tree->variant_count;
    size_t effect_mark = parser->tree->effect_count;
    size_t capability_member_mark = parser->tree->capability_member_count;
    size_t trait_method_mark = parser->tree->trait_method_count;
    size_t expression_mark = parser->tree->expression_count;
    size_t statement_mark = parser->tree->statement_count;
    size_t argument_mark = parser->tree->argument_count;
    size_t pattern_mark = parser->tree->pattern_count;
    size_t pattern_binding_mark = parser->tree->pattern_binding_count;
    size_t match_arm_mark = parser->tree->match_arm_count;
    size_t contract_clause_mark = parser->tree->contract_clause_count;
    size_t contract_condition_mark = parser->tree->contract_condition_count;
    size_t start = bone_parser_current(parser).span.start;
    BoneSpan stable_identity = {0};
    BoneSpan intrinsic = {0};
    bool is_entrypoint = false;
    while (bone_parser_kind(parser) == BONE_TOKEN_AT) {
        BoneParsedAnnotation annotation = bone_parser_annotation(parser);
        if (annotation.kind == BONE_ANNOTATION_STABLE) {
            if (stable_identity.start != stable_identity.end) {
                bone_diagnostics_add(
                    parser->diagnostics,
                    "BONE-PARSE-020",
                    BONE_SEVERITY_ERROR,
                    annotation.argument,
                    "a declaration may have only one @stable annotation"
                );
            } else {
                stable_identity = annotation.argument;
            }
        } else if (annotation.kind == BONE_ANNOTATION_ENTRY) {
            if (is_entrypoint) {
                bone_diagnostics_add(
                    parser->diagnostics,
                    "BONE-PARSE-026",
                    BONE_SEVERITY_ERROR,
                    annotation.span,
                    "a declaration may have only one @entry annotation"
                );
            }
            is_entrypoint = true;
        } else if (annotation.kind == BONE_ANNOTATION_INTRINSIC) {
            if (intrinsic.start != intrinsic.end) {
                bone_diagnostics_add(
                    parser->diagnostics,
                    "BONE-PARSE-020",
                    BONE_SEVERITY_ERROR,
                    annotation.argument,
                    "a declaration may have only one @intrinsic annotation"
                );
            } else {
                intrinsic = annotation.argument;
            }
        }
    }
    parser->intrinsic_declaration = intrinsic.start != intrinsic.end;
    bool is_public = bone_parser_match(parser, BONE_TOKEN_PUBLIC);
    bool has_modifier = is_public;
    if (!is_public) {
        has_modifier = bone_parser_match(parser, BONE_TOKEN_PRIVATE);
    }

    BoneItemKind item_kind;
    BoneTypeDeclarationFlavor flavor = BONE_TYPE_DECLARATION_NONE;
    BoneSpan name = {0};
    BoneSpan whole = {0};
    BoneExprId body = BONE_AST_NONE;
    BoneParameterId first_parameter = BONE_AST_NONE;
    BoneSpan return_type = {0};
    BoneTypeId return_type_id = BONE_AST_NONE;
    BoneFieldId first_field = BONE_AST_NONE;
    BoneVariantId first_variant = BONE_AST_NONE;
    BoneEffectId first_effect = BONE_AST_NONE;
    bool has_effect_clause = false;
    BoneContractClauseId first_contract = BONE_AST_NONE;
    BoneTypeId representation_type = BONE_AST_NONE;
    bool result_authority_from_self = false;
    BoneParameterId result_authority_parameter = BONE_AST_NONE;
    BoneCapabilityMemberId first_member = BONE_AST_NONE;
    BoneParameterId capability_source = BONE_AST_NONE;
    BoneTypeParameterId first_type_parameter = BONE_AST_NONE;
    BoneEffectParameterId first_effect_parameter = BONE_AST_NONE;
    BoneSpan trait_name = {0};
    BoneTypeId implementation_type = BONE_AST_NONE;
    BoneTraitMethodId first_trait_method = BONE_AST_NONE;
    bool parsed = false;
    BoneTokenKind kind = bone_parser_kind(parser);
    if (kind == BONE_TOKEN_TYPE && parser->intrinsic_declaration) {
        item_kind = BONE_ITEM_RECORD;
        parsed = bone_parser_intrinsic_type(parser, &name, &whole, &first_type_parameter);
    } else if (kind == BONE_TOKEN_TYPE) {
        item_kind = BONE_ITEM_TYPE;
        parsed = bone_parser_type_declaration(
            parser,
            &name,
            &whole,
            &flavor,
            &representation_type,
            &first_contract,
            &first_type_parameter
        );
    } else if (kind == BONE_TOKEN_RECORD) {
        item_kind = BONE_ITEM_RECORD;
        parsed = bone_parser_record(
            parser,
            &name,
            &whole,
            &first_field,
            &first_type_parameter
        );
    } else if (kind == BONE_TOKEN_ENUM) {
        item_kind = BONE_ITEM_ENUM;
        parsed = bone_parser_enum(
            parser,
            &name,
            &whole,
            &first_variant,
            &first_type_parameter
        );
    } else if (kind == BONE_TOKEN_CAPABILITY) {
        item_kind = BONE_ITEM_CAPABILITY;
        parsed = bone_parser_capability(
            parser,
            &name,
            &whole,
            &trait_name,
            &first_member,
            &capability_source
        );
    } else if (kind == BONE_TOKEN_TRAIT || kind == BONE_TOKEN_IMPLEMENTATION) {
        bool implementation = kind == BONE_TOKEN_IMPLEMENTATION;
        item_kind = implementation ? BONE_ITEM_IMPLEMENTATION : BONE_ITEM_TRAIT;
        parsed = bone_parser_trait_like(
            parser,
            implementation,
            &name,
            &whole,
            &trait_name,
            &implementation_type,
            &first_trait_method
        );
    } else if (kind == BONE_TOKEN_FUNCTION) {
        item_kind = BONE_ITEM_FUNCTION;
        parsed = bone_parser_function(
            parser,
            false,
            false,
            BONE_EFFECT_OWNER_ITEM,
            parser->tree->item_count,
            &name,
            &whole,
            &body,
            &first_parameter,
            &return_type,
            &return_type_id,
            &first_effect,
            &has_effect_clause,
            &first_contract,
            &result_authority_from_self,
            &result_authority_parameter,
            &first_type_parameter,
            &first_effect_parameter
        );
    } else if (kind == BONE_TOKEN_TEST) {
        item_kind = BONE_ITEM_TEST;
        BoneToken test_token = bone_parser_advance(parser);
        BoneToken label = bone_parser_current(parser);
        if (stable_identity.start != stable_identity.end || is_entrypoint || has_modifier) {
            bone_diagnostics_add(
                parser->diagnostics,
                "BONE-PARSE-021",
                BONE_SEVERITY_ERROR,
                (BoneSpan){.start = start, .end = test_token.span.end},
                "test declarations do not accept annotations or modifiers"
            );
        }
        if (bone_parser_expect(parser, BONE_TOKEN_STRING, "expected a test label string")) {
            name = label.span;
            body = bone_parser_expression(parser, 1);
            if (body != BONE_AST_NONE) {
                whole = (BoneSpan){
                    .start = test_token.span.start,
                    .end = parser->tree->expressions[body].span.end,
                };
                parsed = true;
                is_public = false;
                stable_identity = (BoneSpan){0};
                is_entrypoint = false;
            }
        }
    } else {
        bone_parser_error(
            parser,
            "BONE-PARSE-003",
            bone_parser_current(parser),
            "expected a declaration"
        );
    }

    if (parsed && parser->intrinsic_declaration
        && item_kind != BONE_ITEM_FUNCTION && kind != BONE_TOKEN_TYPE) {
        bone_diagnostics_add(
            parser->diagnostics,
            "BONE-PARSE-028",
            BONE_SEVERITY_ERROR,
            intrinsic,
            "@intrinsic applies only to a function or to a type the compiler provides"
        );
        intrinsic = (BoneSpan){0};
    }
    parser->intrinsic_declaration = false;
    /* After a syntax error nothing more is reported, and parsing resumes at
       the next line where a declaration may begin. */
    bool resumes = parser->diagnostics->count > diagnostics_mark;
    size_t error_at = 0;
    if (resumes) {
        BoneDiagnostic *errors = parser->diagnostics->items;
        size_t first_error = diagnostics_mark;
        for (size_t index = diagnostics_mark + 1; index < parser->diagnostics->count; ++index) {
            if (bone_parse_error_order(&errors[index], &errors[first_error]) < 0) first_error = index;
        }
        errors[diagnostics_mark] = errors[first_error];
        parser->diagnostics->count = diagnostics_mark + 1;
        error_at = errors[diagnostics_mark].span.start;
        parsed = false;
    }
    if (parsed) {
        whole.start = start;
        bone_parser_add_item(parser, (BoneSyntaxItem){
            .kind = item_kind,
            .flavor = flavor,
            .name = name,
            .span = whole,
            .stable_identity = stable_identity,
            .intrinsic = intrinsic,
            .is_public = is_public,
            .is_entrypoint = is_entrypoint,
            .body = body,
            .first_parameter = first_parameter,
            .return_type = return_type,
            .return_type_id = return_type_id,
            .first_field = first_field,
            .first_variant = first_variant,
            .first_effect = first_effect,
            .has_effect_clause = has_effect_clause,
            .first_contract = first_contract,
            .representation_type = representation_type,
            .first_member = first_member,
            .result_authority_parameter = result_authority_parameter,
            .capability_source = capability_source,
            .first_type_parameter = first_type_parameter,
            .first_effect_parameter = first_effect_parameter,
            .trait_name = trait_name,
            .implementation_type = implementation_type,
            .first_trait_method = first_trait_method,
        });
        for (size_t index = 0; index < parser->lambda_count; ++index) {
            BoneSyntaxItem lambda = parser->lambdas[index];
            parser->tree->expressions[lambda.lambda_expression].as.lambda_item
                = parser->tree->item_count;
            if (!bone_parser_add_item(parser, lambda)) break;
        }
        parser->lambda_count = 0;
    } else {
        parser->lambda_count = 0;
        parser->tree->parameter_count = parameter_mark;
        parser->tree->type_count = type_mark;
        parser->tree->type_argument_count = type_argument_mark;
        parser->tree->type_parameter_count = type_parameter_mark;
        parser->tree->effect_parameter_count = effect_parameter_mark;
        parser->tree->field_count = field_mark;
        parser->tree->variant_count = variant_mark;
        parser->tree->effect_count = effect_mark;
        parser->tree->capability_member_count = capability_member_mark;
        parser->tree->trait_method_count = trait_method_mark;
        parser->tree->expression_count = expression_mark;
        parser->tree->statement_count = statement_mark;
        parser->tree->argument_count = argument_mark;
        parser->tree->pattern_count = pattern_mark;
        parser->tree->pattern_binding_count = pattern_binding_mark;
        parser->tree->match_arm_count = match_arm_mark;
        parser->tree->contract_clause_count = contract_clause_mark;
        parser->tree->contract_condition_count = contract_condition_mark;
        if (resumes) {
            size_t next = failed_at + 1;
            while (next < parser->tokens->count
                && (parser->tokens->items[next].span.start <= error_at
                    || !bone_parse_resumes_at(parser->source, parser->tokens, next))) {
                ++next;
            }
            parser->cursor = next;
        } else {
            bone_parser_recover_declaration(parser, failed_at);
        }
    }
}

/* The `{C, D}` of `use a.b.{C, D}`, from its `{`. */
static void bone_parser_use_group(BoneParser *parser, BoneSpan module) {
    BoneToken open = bone_parser_advance(parser);
    size_t group_start = parser->tree->import_count;
    if (bone_parser_kind(parser) == BONE_TOKEN_RIGHT_BRACE) {
        bone_parser_error(parser, "BONE-PARSE-001", bone_parser_current(parser),
            "an import group must name at least one declaration");
        bone_parser_advance(parser);
        return;
    }
    bool closed = false;
    while (!closed) {
        BoneToken name = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
                "expected a declaration name in the import group")
            || !bone_parser_add_import(parser, (BoneImport){.module = module, .name = name.span})) {
            break;
        }
        closed = bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE);
        if (!closed && !bone_parser_expect(parser, BONE_TOKEN_COMMA,
                "expected ',' or '}' in the import group")) break;
        if (!closed) closed = bone_parser_match_list_end(parser, BONE_TOKEN_RIGHT_BRACE);
    }
    if (!closed) {
        parser->tree->import_count = group_start;
        return;
    }
    BoneSpan group = {open.span.start, parser->tokens->items[parser->cursor - 1].span.end};
    for (size_t index = group_start; index < parser->tree->import_count; ++index) {
        parser->tree->imports[index].group = group;
    }
}

/*
 * `use a.b.C`, or the grouped form `use a.b.{C, D}`: one import per name. A
 * group names at least one declaration and may end with a comma.
 */
static void bone_parser_use(BoneParser *parser) {
    BoneToken first = bone_parser_current(parser);
    if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER, "expected an import path")) return;
    BoneSpan module = {first.span.start, first.span.start};
    BoneToken last = first;
    while (bone_parser_match(parser, BONE_TOKEN_DOT)) {
        if (bone_parser_kind(parser) == BONE_TOKEN_LEFT_BRACE) {
            module.end = last.span.end;
            bone_parser_use_group(parser, module);
            return;
        }
        module.end = last.span.end;
        last = bone_parser_current(parser);
        if (!bone_parser_expect(parser, BONE_TOKEN_IDENTIFIER,
                "expected a path component after '.'")) return;
    }
    if (module.end == module.start) {
        bone_parser_error(parser, "BONE-PARSE-001", first,
            "an import path must include a module and symbol");
        return;
    }
    bone_parser_add_import(parser, (BoneImport){.module = module, .name = last.span});
}

static void bone_parser_header(BoneParser *parser) {
    if (!bone_parser_match(parser, BONE_TOKEN_MODULE)) {
        bone_parser_error(
            parser,
            "BONE-PARSE-004",
            bone_parser_current(parser),
            "a Bone source file must begin with a module declaration"
        );
    } else {
        bone_parser_path(parser, &parser->tree->module_name, "expected a module path");
    }

    while (bone_parser_match(parser, BONE_TOKEN_USE)) bone_parser_use(parser);
}

bool bone_parse(
    const BoneSource *source,
    const BoneTokens *tokens,
    BoneSyntaxTree *tree,
    BoneDiagnostics *diagnostics
) {
    BoneParser parser = {
        .source = source,
        .tokens = tokens,
        .tree = tree,
        .diagnostics = diagnostics,
        .argument_start = SIZE_MAX,
        .marked_argument = BONE_AST_NONE,
    };
    bone_parser_header(&parser);
    while (bone_parser_kind(&parser) != BONE_TOKEN_EOF && !parser.allocation_failed) {
        bone_parser_declaration(&parser);
    }
    free(parser.lambdas);
    if (parser.allocation_failed) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-INTERNAL-001",
            BONE_SEVERITY_ERROR,
            (BoneSpan){0},
            "out of memory while constructing the syntax tree"
        );
        return false;
    }
    return !diagnostics->allocation_failed;
}
