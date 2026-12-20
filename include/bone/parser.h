#ifndef BONE_PARSER_H
#define BONE_PARSER_H

#include "bone/ast.h"
#include "bone/diagnostic.h"
#include "bone/token.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    BONE_ITEM_RECORD,
    BONE_ITEM_ENUM,
    BONE_ITEM_TYPE,
    BONE_ITEM_CAPABILITY,
    BONE_ITEM_FUNCTION,
    BONE_ITEM_TRAIT,
    BONE_ITEM_IMPLEMENTATION,
    BONE_ITEM_TEST,
} BoneItemKind;

typedef enum {
    BONE_TYPE_DECLARATION_NONE,
    BONE_TYPE_DECLARATION_DISTINCT,
    BONE_TYPE_DECLARATION_REFINED,
} BoneTypeDeclarationFlavor;

typedef struct {
    BoneItemKind kind;
    BoneTypeDeclarationFlavor flavor;
    BoneSpan name;
    BoneSpan span;
    /* Quoted token for @stable("..."); empty when no stable identity is declared. */
    BoneSpan stable_identity;
    /* Quoted token of @intrinsic("..."), naming the implementation the
       compiler supplies; empty for an ordinary declaration. Only the standard
       prelude may use it. A function then has no body, and a type is a record
       without fields whose values the compiler builds. */
    BoneSpan intrinsic;
    bool is_public;
    bool is_entrypoint;
    BoneExprId body;
    BoneParameterId first_parameter;
    BoneSpan return_type;
    BoneTypeId return_type_id;
    BoneFieldId first_field;
    BoneVariantId first_variant;
    BoneEffectId first_effect;
    bool has_effect_clause;
    BoneContractClauseId first_contract;
    BoneTypeId representation_type;
    BoneCapabilityMemberId first_member;
    BoneParameterId result_authority_parameter;
    BoneParameterId capability_source;
    BoneTypeParameterId first_type_parameter;
    BoneEffectParameterId first_effect_parameter;
    /* The trait an implementation implements, or the interface a capability
       implements (empty when it implements none). */
    BoneSpan trait_name;
    BoneTypeId implementation_type;
    BoneTraitMethodId first_trait_method;
    /*
     * A lambda (BONE_EXPR_LAMBDA) is a function item without a name or
     * contract clauses, placed after the declaration that contains it:
     * lambda_owner is that declaration, whose type and effect-row parameters
     * its types use, and lambda_expression the expression that creates it.
     * Its name is the span of its `function` keyword. Both are meaningful
     * only when is_lambda is set.
     */
    bool is_lambda;
    size_t lambda_owner;
    BoneExprId lambda_expression;
} BoneSyntaxItem;

/*
 * One imported declaration. `use a.b.C` gives one; the grouped form
 * `use a.b.{C, D}` gives one per name, in written order, all with the same
 * module and group.
 */
typedef struct {
    BoneSpan module; /* `a.b` */
    BoneSpan name;   /* `C` */
    BoneSpan group;  /* `{C, D}` of a grouped import; empty for a single one */
} BoneImport;

/* Where a diagnostic about an import points: `a.b.C`, or a name of a group. */
static inline BoneSpan bone_import_span(BoneImport import) {
    if (import.group.end != import.group.start) return import.name;
    return (BoneSpan){import.module.start, import.name.end};
}

typedef struct {
    BoneSpan module_name;
    /*
     * The last prelude_item_count items are the standard prelude's
     * (bone/prelude.h), declared in module prelude_module_name. Zero for a tree
     * parsed from one source; the package loader appends the prelude.
     */
    size_t prelude_item_count;
    BoneSpan prelude_module_name;
    BoneImport *imports;
    size_t import_count;
    size_t import_capacity;
    BoneSyntaxItem *items;
    size_t item_count;
    size_t item_capacity;
    BoneExpr *expressions;
    size_t expression_count;
    size_t expression_capacity;
    BoneStatement *statements;
    size_t statement_count;
    size_t statement_capacity;
    BoneLoopInvariant *loop_invariants;
    size_t loop_invariant_count;
    size_t loop_invariant_capacity;
    BoneArgument *arguments;
    size_t argument_count;
    size_t argument_capacity;
    BoneParameter *parameters;
    size_t parameter_count;
    size_t parameter_capacity;
    BoneSyntaxType *types;
    size_t type_count;
    size_t type_capacity;
    BoneTypeArgument *type_arguments;
    size_t type_argument_count;
    size_t type_argument_capacity;
    BoneTypeParameter *type_parameters;
    size_t type_parameter_count;
    size_t type_parameter_capacity;
    BoneEffectParameter *effect_parameters;
    size_t effect_parameter_count;
    size_t effect_parameter_capacity;
    BoneField *fields;
    size_t field_count;
    size_t field_capacity;
    BoneVariant *variants;
    size_t variant_count;
    size_t variant_capacity;
    BonePattern *patterns;
    size_t pattern_count;
    size_t pattern_capacity;
    BonePatternBinding *pattern_bindings;
    size_t pattern_binding_count;
    size_t pattern_binding_capacity;
    BoneMatchArm *match_arms;
    size_t match_arm_count;
    size_t match_arm_capacity;
    BoneEffect *effects;
    size_t effect_count;
    size_t effect_capacity;
    BoneCapabilityMember *capability_members;
    size_t capability_member_count;
    size_t capability_member_capacity;
    BoneTraitMethod *trait_methods;
    size_t trait_method_count;
    size_t trait_method_capacity;
    BoneContractClause *contract_clauses;
    size_t contract_clause_count;
    size_t contract_clause_capacity;
    BoneContractCondition *contract_conditions;
    size_t contract_condition_count;
    size_t contract_condition_capacity;
    /*
     * Token indices of the closing delimiters of the comma-separated lists
     * whose canonical form ends with a trailing comma when the list spans
     * lines. They index the token sequence this tree was parsed from, so the
     * package loader does not carry them into a merged tree.
     */
    size_t *list_ends;
    size_t list_end_count;
    size_t list_end_capacity;
} BoneSyntaxTree;

void bone_syntax_tree_init(BoneSyntaxTree *tree);
void bone_syntax_tree_free(BoneSyntaxTree *tree);
bool bone_parse(
    const BoneSource *source,
    const BoneTokens *tokens,
    BoneSyntaxTree *tree,
    BoneDiagnostics *diagnostics
);
/* Whether the token at index begins a line on which a top-level declaration
   may begin: it is in column 1 and is `public`, `private`, `@`, `record`,
   `enum`, `type`, `capability`, `trait`, `implementation`, `test`, or
   `function` not followed by `(`. */
bool bone_parse_resumes_at(const BoneSource *source, const BoneTokens *tokens, size_t index);
/* Keeps, of the lexical and syntax errors of one file from first on, in the
   order they were found, only the first of each region between lines
   bone_parse_resumes_at; an error at the first token of such a line is in
   the region before it. */
void bone_parse_first_error_per_region(
    const BoneSource *source,
    const BoneTokens *tokens,
    BoneDiagnostics *diagnostics,
    size_t first
);

#endif
