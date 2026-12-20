#ifndef BONE_AST_H
#define BONE_AST_H

#include "bone/source.h"
#include "bone/token.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef size_t BoneExprId;
typedef size_t BoneStatementId;
typedef size_t BoneArgumentId;
typedef size_t BoneParameterId;
typedef size_t BoneTypeId;
typedef size_t BoneTypeArgumentId;
typedef size_t BoneTypeParameterId;
typedef size_t BoneEffectParameterId;
typedef size_t BoneFieldId;
typedef size_t BoneVariantId;
typedef size_t BonePatternId;
typedef size_t BonePatternBindingId;
typedef size_t BoneMatchArmId;
typedef size_t BoneEffectId;
typedef size_t BoneCapabilityMemberId;
typedef size_t BoneTraitMethodId;
typedef size_t BoneContractClauseId;
typedef size_t BoneContractConditionId;
typedef size_t BoneLoopInvariantId;

#define BONE_AST_NONE SIZE_MAX

typedef enum {
    BONE_ACCESS_OWNED,
    BONE_ACCESS_SHARED,
    BONE_ACCESS_EXCLUSIVE,
} BoneAccessMode;

typedef enum {
    BONE_EXPR_ERROR,
    BONE_EXPR_INTEGER,
    BONE_EXPR_STRING,
    BONE_EXPR_BOOL,
    BONE_EXPR_UNIT,
    BONE_EXPR_PATH,
    BONE_EXPR_UNARY,
    BONE_EXPR_BINARY,
    BONE_EXPR_CALL,
    BONE_EXPR_FIELD,
    BONE_EXPR_TUPLE,
    BONE_EXPR_RECORD,
    BONE_EXPR_IF,
    BONE_EXPR_MATCH,
    BONE_EXPR_BLOCK,
    BONE_EXPR_TRY,
    BONE_EXPR_RESULT,
    BONE_EXPR_OLD,
    BONE_EXPR_TYPE_APPLICATION,
    /* `[a, b]`, `[]`: a list; `[k: v]`, `[:]`: a map. */
    BONE_EXPR_COLLECTION,
    /* A `for` loop (the expression of a BONE_STATEMENT_FOR) or a quantifier. */
    BONE_EXPR_ITERATION,
    /* `base with { field = value, ... }`: a copy of the record `base` with
       the named fields replaced. */
    BONE_EXPR_RECORD_UPDATE,
    /* `function(x: Int64) -> Int64 { ... }`: an anonymous function. Its
       parameters, result, effects and body are those of the item it names
       (BoneSyntaxItem.is_lambda), which the parser adds after the
       declaration the lambda is written in. */
    BONE_EXPR_LAMBDA,
} BoneExprKind;

/*
 * What is done with each element of the list, map or range an iteration
 * visits: a `for` loop runs its body; `all` and `any` test a condition and
 * stop at the first element that decides the answer; `count` counts the
 * elements for which it holds; `sum` adds an Int64 expression over them.
 */
typedef enum {
    BONE_ITERATION_FOR,
    BONE_ITERATION_ALL,
    BONE_ITERATION_ANY,
    BONE_ITERATION_COUNT,
    BONE_ITERATION_SUM,
} BoneIterationKind;

typedef struct {
    BoneExprKind kind;
    BoneSpan span;
    union {
        bool bool_value;
        BoneSpan name;
        /* The token of an integer or text literal: its span takes in the
           parentheses around it, the token does not. */
        BoneSpan literal;
        struct {
            BoneTokenKind operator_kind;
            BoneExprId operand;
        } unary;
        /* Also `left[right]`, with BONE_TOKEN_LEFT_BRACKET as the operator. */
        struct {
            BoneExprId left;
            BoneTokenKind operator_kind;
            BoneExprId right;
        } binary;
        /* receiver_marker is the `inout` written before a method call to
           mark its receiver; empty (start == end) when there is none. */
        struct {
            BoneExprId callee;
            BoneArgumentId first_argument;
            BoneSpan receiver_marker;
        } call;
        struct {
            BoneExprId base;
            BoneTypeArgumentId first_argument;
        } type_application;
        struct {
            BoneExprId base;
            BoneSpan name;
        } field;
        struct {
            BoneArgumentId first_element;
        } tuple;
        struct {
            BoneExprId type;
            BoneArgumentId first_field;
        } record;
        struct {
            BoneExprId base;
            BoneArgumentId first_field;
        } record_update;
        struct {
            BoneExprId condition;
            BoneExprId then_branch;
            BoneExprId else_branch;
        } if_expr;
        /* `value is pattern` is a match with is_test set and two arms:
           the pattern with the value true, then `_` with false. A test
           whose pattern binds names (`binds`) is a binding test: the
           conjuncts written after it in an `&&` chain are conjoined to the
           value of its first arm, so they see its names. */
        struct {
            BoneExprId scrutinee;
            BoneMatchArmId first_arm;
            bool is_test;
            bool binds;
        } match_expr;
        struct {
            BoneStatementId first_statement;
        } block;
        /* `try call` or `try call recover { arms }`; the arms use the match
           arm arena and first_arm is BONE_AST_NONE without a recover block. */
        struct {
            BoneExprId call;
            BoneMatchArmId first_arm;
            bool has_recover;
        } try_expr;
        BoneExprId old_expression;
        /* The lambda's item. */
        size_t lambda_item;
        /* The elements of a list in written order, or for a map its keys
           and values alternating, a key before its value. */
        struct {
            BoneArgumentId first_element;
            bool is_map;
        } collection;
        /* `pattern in source { body }`, or `pattern in source .. range_end
           { body }` over the integers from source up to but not including
           range_end (then BONE_AST_NONE otherwise). The pattern is a name or
           `_`, or for a map `(key, value)`. */
        struct {
            BoneIterationKind kind;
            BonePatternId pattern;
            BoneExprId source;
            BoneExprId range_end;
            BoneExprId body;
        } iteration;
    } as;
} BoneExpr;

/* inout_marker is the `inout` written before a call argument; empty
   (start == end) when there is none. */
typedef struct {
    BoneSpan name;
    BoneExprId value;
    BoneArgumentId next;
    BoneSpan inout_marker;
    bool is_named;
} BoneArgument;

typedef enum {
    BONE_STATEMENT_LET,
    BONE_STATEMENT_VAR,
    BONE_STATEMENT_ASSIGNMENT,
    BONE_STATEMENT_RETURN,
    BONE_STATEMENT_EXPRESSION,
    BONE_STATEMENT_LOOP,
    BONE_STATEMENT_WHILE,
    BONE_STATEMENT_BREAK,
    BONE_STATEMENT_CONTINUE,
    BONE_STATEMENT_PANIC,
    BONE_STATEMENT_UNREACHABLE,
    BONE_STATEMENT_REQUIRE,
    BONE_STATEMENT_FAIL,
    /* `for pattern in source { body }`: as.expression is its
       BONE_EXPR_ITERATION of kind BONE_ITERATION_FOR. */
    BONE_STATEMENT_FOR,
} BoneStatementKind;

typedef struct {
    BoneStatementKind kind;
    BoneSpan span;
    BoneStatementId next;
    union {
        /* `let name = value`, or with a pattern in place of the name,
           `let (a, b) = value`: then `pattern` is set and `name` is empty;
           otherwise `pattern` is BONE_AST_NONE. `let p = value else { … }`
           sets `else_block`, which runs when the value does not match. */
        struct {
            BoneSpan name;
            BoneExprId value;
            BoneTypeId type_id;
            BonePatternId pattern;
            BoneExprId else_block;
        } let_statement;
        struct {
            BoneExprId target;
            BoneExprId value;
            BoneTokenKind operator_kind;
        } assignment;
        struct {
            BoneExprId condition;
            /* Source-order linked list; BONE_AST_NONE when no invariant clause exists. */
            BoneLoopInvariantId first_invariant;
            /* Full clause spans, or {0, 0} when the corresponding clause is absent. */
            BoneSpan invariant_span;
            BoneExprId decreases;
            BoneSpan decreases_span;
            BoneExprId body;
        } loop_statement;
        struct {
            BoneExprId message;
        } panic_statement;
        struct {
            BoneExprId error;
        } fail_statement;
        struct {
            BoneExprId condition;
            BoneExprId fallback_block;
        } require_statement;
        BoneExprId expression;
    } as;
} BoneStatement;

typedef struct {
    BoneExprId expression;
    BoneSpan span;
    BoneLoopInvariantId next;
} BoneLoopInvariant;

typedef struct {
    BoneSpan name;
    BoneSpan type;
    BoneTypeId type_id;
    BoneParameterId next;
    BoneAccessMode access;
} BoneParameter;

typedef enum {
    BONE_SYNTAX_TYPE_PATH,
    BONE_SYNTAX_TYPE_UNIT,
    BONE_SYNTAX_TYPE_FUNCTION,
    BONE_SYNTAX_TYPE_TUPLE,
} BoneSyntaxTypeKind;

typedef struct {
    BoneSyntaxTypeKind kind;
    BoneSpan span;
    BoneSpan name;
    BoneTypeArgumentId first_argument;
    BoneTypeId return_type;
    BoneEffectId first_effect;
    /* Open callback-row tail spelling; resolved declaration-owned in HIR. */
    BoneSpan effect_tail;
    bool has_effect_tail;
    bool is_capability;
    size_t owner_item;
} BoneSyntaxType;

typedef enum {
    BONE_EFFECT_OWNER_ITEM,
    BONE_EFFECT_OWNER_CAPABILITY_MEMBER,
    BONE_EFFECT_OWNER_TRAIT_METHOD,
    BONE_EFFECT_OWNER_TYPE,
} BoneEffectOwnerKind;

typedef struct {
    BoneTypeId type;
    BoneTypeArgumentId next;
    /* Meaningful only for parameters of BONE_SYNTAX_TYPE_FUNCTION. */
    BoneAccessMode access;
} BoneTypeArgument;

typedef struct {
    BoneSpan name;
    BoneSpan bound;
    BoneTypeParameterId next;
    size_t owner_item;
} BoneTypeParameter;

typedef struct {
    BoneSpan name;
    BoneEffectParameterId next;
    size_t owner_item;
} BoneEffectParameter;

typedef struct {
    BoneSpan name;
    BoneSpan span;
    BoneTypeId type;
    BoneFieldId next;
} BoneField;

typedef struct {
    BoneSpan name;
    BoneSpan span;
    BoneFieldId first_field;
    BoneVariantId next;
    size_t owner_item;
} BoneVariant;

typedef enum {
    BONE_PATTERN_WILDCARD,
    BONE_PATTERN_VARIANT,
    BONE_PATTERN_BOOL,
    BONE_PATTERN_BINDING,
    BONE_PATTERN_RECORD,
    BONE_PATTERN_TUPLE,
    /* An Int64 literal, `7` or `-1`: span covers the literal and its `-`. */
    BONE_PATTERN_INTEGER,
    /* A Text literal, `"add"`: span covers the quotes. */
    BONE_PATTERN_TEXT,
    /* Alternatives, `p | q`: the children are the alternatives in order. */
    BONE_PATTERN_OR,
    /* An Int64 range, `0 .. 10` or `'a' ..= 'z'`: two BONE_PATTERN_INTEGER
       children, the low bound and the high bound, which the range includes
       when bool_value is set (`..=`) and does not include otherwise. */
    BONE_PATTERN_RANGE,
} BonePatternKind;

typedef struct {
    BonePatternKind kind;
    BoneSpan span;
    BoneSpan name;
    BonePatternBindingId first_binding;
    bool bool_value;
    /* A `recover` arm may name a type in full: `name: Type` is a
       BONE_PATTERN_BINDING and `()` a BONE_PATTERN_WILDCARD with has_type set
       and type_id the written type. type_id is meaningful only then. */
    bool has_type;
    BoneTypeId type_id;
} BonePattern;

typedef struct {
    BonePatternId pattern;
    BoneSpan field;
    BonePatternBindingId next;
} BonePatternBinding;

typedef struct {
    BonePatternId pattern;
    BoneExprId guard;
    BoneExprId value;
    BoneSpan span;
    BoneMatchArmId next;
} BoneMatchArm;

typedef struct {
    BoneSpan name;
    BoneSpan argument;
    BoneSpan span;
    BoneEffectId next;
    BoneEffectOwnerKind owner_kind;
    size_t owner;
    bool is_pure;
    bool has_argument;
    /* `fails<E>`: name is the keyword, argument the type's spelling and
       error_type the type E, which is meaningful only when is_fails. */
    bool is_fails;
    BoneTypeId error_type;
} BoneEffect;

typedef enum {
    BONE_CONTRACT_OWNER_ITEM,
    BONE_CONTRACT_OWNER_CAPABILITY_MEMBER,
    BONE_CONTRACT_OWNER_TYPE,
    /* A method of an `implementation` block; owner is its BoneTraitMethodId. */
    BONE_CONTRACT_OWNER_TRAIT_METHOD,
} BoneContractOwnerKind;

typedef enum {
    BONE_CONTRACT_REQUIRES,
    BONE_CONTRACT_ENSURES,
    BONE_CONTRACT_FAILS,
    /* The measure of a recursive function: one Int64 expression, the
       condition's `expression`. */
    BONE_CONTRACT_DECREASES,
} BoneContractClauseKind;

typedef struct {
    BoneContractClauseKind kind;
    BoneSpan span;
    BoneContractConditionId first_condition;
    BoneContractClauseId next;
    BoneContractOwnerKind owner_kind;
    size_t owner;
} BoneContractClause;

/*
 * One line of a contract clause. A `fails` clause has two kinds of line:
 *   - a guard, `<error> when <condition>`: `error` and `expression` are set
 *     and `pattern` is BONE_AST_NONE;
 *   - an error pattern: `pattern` is set, `error` and `expression` are
 *     BONE_AST_NONE.
 */
typedef struct {
    BoneSpan span;
    /* The predicate; for a `fails` guard line its `when` condition. */
    BoneExprId expression;
    /* The error pattern of a `fails` line without `when`; else BONE_AST_NONE. */
    BonePatternId pattern;
    /* The error expression of a `fails` guard line; else BONE_AST_NONE. */
    BoneExprId error;
    BoneContractConditionId next;
    BoneContractClauseId owner_clause;
} BoneContractCondition;

typedef struct {
    BoneSpan name;
    BoneSpan span;
    BoneParameterId first_parameter;
    BoneSpan return_type;
    BoneTypeId return_type_id;
    BoneEffectId first_effect;
    BoneContractClauseId first_contract;
    BoneExprId body;
    BoneCapabilityMemberId next;
    size_t owner_item;
    bool has_effect_clause;
    bool result_authority_from_self;
} BoneCapabilityMember;

typedef struct {
    BoneSpan name;
    BoneSpan span;
    BoneParameterId first_parameter;
    BoneSpan return_type;
    BoneTypeId return_type_id;
    BoneEffectId first_effect;
    BoneContractClauseId first_contract;
    BoneExprId body;
    BoneTraitMethodId next;
    size_t owner_item;
    bool has_effect_clause;
} BoneTraitMethod;

#endif
