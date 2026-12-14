#ifndef SOL_AST_H
#define SOL_AST_H

#include "sol/source.h"
#include "sol/token.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef size_t SolExprId;
typedef size_t SolStatementId;
typedef size_t SolArgumentId;
typedef size_t SolParameterId;
typedef size_t SolTypeId;
typedef size_t SolTypeArgumentId;
typedef size_t SolTypeParameterId;
typedef size_t SolEffectParameterId;
typedef size_t SolFieldId;
typedef size_t SolVariantId;
typedef size_t SolPatternId;
typedef size_t SolPatternBindingId;
typedef size_t SolMatchArmId;
typedef size_t SolEffectId;
typedef size_t SolCapabilityMemberId;
typedef size_t SolTraitMethodId;
typedef size_t SolContractClauseId;
typedef size_t SolContractConditionId;
typedef size_t SolLoopInvariantId;

#define SOL_AST_NONE SIZE_MAX

typedef enum {
    SOL_ACCESS_OWNED,
    SOL_ACCESS_SHARED,
    SOL_ACCESS_EXCLUSIVE,
} SolAccessMode;

typedef enum {
    SOL_EXPR_ERROR,
    SOL_EXPR_INTEGER,
    SOL_EXPR_STRING,
    SOL_EXPR_BOOL,
    SOL_EXPR_UNIT,
    SOL_EXPR_PATH,
    SOL_EXPR_UNARY,
    SOL_EXPR_BINARY,
    SOL_EXPR_CALL,
    SOL_EXPR_FIELD,
    SOL_EXPR_TUPLE,
    SOL_EXPR_RECORD,
    SOL_EXPR_IF,
    SOL_EXPR_MATCH,
    SOL_EXPR_BLOCK,
    SOL_EXPR_TRY,
    SOL_EXPR_HANDLE,
    SOL_EXPR_RESULT,
    SOL_EXPR_OLD,
    SOL_EXPR_TYPE_APPLICATION,
    /* `[a, b]`, `[]`: a list; `[k: v]`, `[:]`: a map. */
    SOL_EXPR_COLLECTION,
    /* A `for` loop (the expression of a SOL_STATEMENT_FOR) or a quantifier. */
    SOL_EXPR_ITERATION,
    /* `base with { field = value, ... }`: a copy of the record `base` with
       the named fields replaced. */
    SOL_EXPR_RECORD_UPDATE,
} SolExprKind;

/*
 * What is done with each element of the list, map or range an iteration
 * visits: a `for` loop runs its body; `all` and `any` test a condition and
 * stop at the first element that decides the answer; `count` counts the
 * elements for which it holds; `sum` adds an Int64 expression over them.
 */
typedef enum {
    SOL_ITERATION_FOR,
    SOL_ITERATION_ALL,
    SOL_ITERATION_ANY,
    SOL_ITERATION_COUNT,
    SOL_ITERATION_SUM,
} SolIterationKind;

typedef struct {
    SolExprKind kind;
    SolSpan span;
    union {
        bool bool_value;
        SolSpan name;
        struct {
            SolTokenKind operator_kind;
            SolExprId operand;
        } unary;
        /* Also `left[right]`, with SOL_TOKEN_LEFT_BRACKET as the operator. */
        struct {
            SolExprId left;
            SolTokenKind operator_kind;
            SolExprId right;
        } binary;
        /* receiver_marker is the `inout` written before a method call to
           mark its receiver; empty (start == end) when there is none. */
        struct {
            SolExprId callee;
            SolArgumentId first_argument;
            SolSpan receiver_marker;
        } call;
        struct {
            SolExprId base;
            SolTypeArgumentId first_argument;
        } type_application;
        struct {
            SolExprId base;
            SolSpan name;
        } field;
        struct {
            SolArgumentId first_element;
        } tuple;
        struct {
            SolExprId type;
            SolArgumentId first_field;
        } record;
        struct {
            SolExprId base;
            SolArgumentId first_field;
        } record_update;
        struct {
            SolExprId condition;
            SolExprId then_branch;
            SolExprId else_branch;
        } if_expr;
        /* `value is pattern` is a match with is_test set and two arms:
           the pattern, which binds no names, with the value true, then `_`
           with false. */
        struct {
            SolExprId scrutinee;
            SolMatchArmId first_arm;
            bool is_test;
        } match_expr;
        struct {
            SolStatementId first_statement;
        } block;
        /* `try call` or `try call recover { arms }`; the arms use the match
           arm arena and first_arm is SOL_AST_NONE without a recover block. */
        struct {
            SolExprId call;
            SolMatchArmId first_arm;
            bool has_recover;
        } try_expr;
        SolExprId old_expression;
        /* The elements of a list in written order, or for a map its keys
           and values alternating, a key before its value. */
        struct {
            SolArgumentId first_element;
            bool is_map;
        } collection;
        /* `pattern in source { body }`, or `pattern in source .. range_end
           { body }` over the integers from source up to but not including
           range_end (then SOL_AST_NONE otherwise). The pattern is a name or
           `_`, or for a map `(key, value)`. */
        struct {
            SolIterationKind kind;
            SolPatternId pattern;
            SolExprId source;
            SolExprId range_end;
            SolExprId body;
        } iteration;
        struct {
            SolSpan effect_name;
            SolExprId authority;
            SolExprId provider;
            SolExprId body;
        } handle;
    } as;
} SolExpr;

/* inout_marker is the `inout` written before a call argument; empty
   (start == end) when there is none. */
typedef struct {
    SolSpan name;
    SolExprId value;
    SolArgumentId next;
    SolSpan inout_marker;
    bool is_named;
} SolArgument;

typedef enum {
    SOL_STATEMENT_LET,
    SOL_STATEMENT_VAR,
    SOL_STATEMENT_ASSIGNMENT,
    SOL_STATEMENT_RETURN,
    SOL_STATEMENT_EXPRESSION,
    SOL_STATEMENT_LOOP,
    SOL_STATEMENT_WHILE,
    SOL_STATEMENT_BREAK,
    SOL_STATEMENT_CONTINUE,
    SOL_STATEMENT_PANIC,
    SOL_STATEMENT_UNREACHABLE,
    SOL_STATEMENT_REQUIRE,
    SOL_STATEMENT_FAIL,
    /* `for pattern in source { body }`: as.expression is its
       SOL_EXPR_ITERATION of kind SOL_ITERATION_FOR. */
    SOL_STATEMENT_FOR,
} SolStatementKind;

typedef struct {
    SolStatementKind kind;
    SolSpan span;
    SolStatementId next;
    union {
        struct {
            SolSpan name;
            SolExprId value;
            SolTypeId type_id;
        } let_statement;
        struct {
            SolExprId target;
            SolExprId value;
            SolTokenKind operator_kind;
        } assignment;
        struct {
            SolExprId condition;
            /* Source-order linked list; SOL_AST_NONE when no invariant clause exists. */
            SolLoopInvariantId first_invariant;
            /* Full clause spans, or {0, 0} when the corresponding clause is absent. */
            SolSpan invariant_span;
            SolExprId decreases;
            SolSpan decreases_span;
            SolExprId body;
        } loop_statement;
        struct {
            SolExprId message;
        } panic_statement;
        struct {
            SolExprId error;
        } fail_statement;
        struct {
            SolExprId condition;
            SolExprId fallback_block;
        } require_statement;
        SolExprId expression;
    } as;
} SolStatement;

typedef struct {
    SolExprId expression;
    SolSpan span;
    SolLoopInvariantId next;
} SolLoopInvariant;

typedef struct {
    SolSpan name;
    SolSpan type;
    SolTypeId type_id;
    SolParameterId next;
    SolAccessMode access;
} SolParameter;

typedef enum {
    SOL_SYNTAX_TYPE_PATH,
    SOL_SYNTAX_TYPE_UNIT,
    SOL_SYNTAX_TYPE_FUNCTION,
    SOL_SYNTAX_TYPE_TUPLE,
} SolSyntaxTypeKind;

typedef struct {
    SolSyntaxTypeKind kind;
    SolSpan span;
    SolSpan name;
    SolTypeArgumentId first_argument;
    SolTypeId return_type;
    SolEffectId first_effect;
    /* Open callback-row tail spelling; resolved declaration-owned in HIR. */
    SolSpan effect_tail;
    bool has_effect_tail;
    bool is_capability;
    size_t owner_item;
} SolSyntaxType;

typedef enum {
    SOL_EFFECT_OWNER_ITEM,
    SOL_EFFECT_OWNER_CAPABILITY_MEMBER,
    SOL_EFFECT_OWNER_TRAIT_METHOD,
    SOL_EFFECT_OWNER_TYPE,
} SolEffectOwnerKind;

typedef struct {
    SolTypeId type;
    SolTypeArgumentId next;
    /* Meaningful only for parameters of SOL_SYNTAX_TYPE_FUNCTION. */
    SolAccessMode access;
} SolTypeArgument;

typedef struct {
    SolSpan name;
    SolSpan bound;
    SolTypeParameterId next;
    size_t owner_item;
} SolTypeParameter;

typedef struct {
    SolSpan name;
    SolEffectParameterId next;
    size_t owner_item;
} SolEffectParameter;

typedef struct {
    SolSpan name;
    SolSpan span;
    SolTypeId type;
    SolFieldId next;
} SolField;

typedef struct {
    SolSpan name;
    SolSpan span;
    SolFieldId first_field;
    SolVariantId next;
    size_t owner_item;
} SolVariant;

typedef enum {
    SOL_PATTERN_WILDCARD,
    SOL_PATTERN_VARIANT,
    SOL_PATTERN_BOOL,
    SOL_PATTERN_BINDING,
    SOL_PATTERN_RECORD,
    SOL_PATTERN_TUPLE,
    /* An Int64 literal, `7` or `-1`: span covers the literal and its `-`. */
    SOL_PATTERN_INTEGER,
    /* A Text literal, `"add"`: span covers the quotes. */
    SOL_PATTERN_TEXT,
} SolPatternKind;

typedef struct {
    SolPatternKind kind;
    SolSpan span;
    SolSpan name;
    SolPatternBindingId first_binding;
    bool bool_value;
    /* A `recover` arm may name a type in full: `name: Type` is a
       SOL_PATTERN_BINDING and `()` a SOL_PATTERN_WILDCARD with has_type set
       and type_id the written type. type_id is meaningful only then. */
    bool has_type;
    SolTypeId type_id;
} SolPattern;

typedef struct {
    SolPatternId pattern;
    SolSpan field;
    SolPatternBindingId next;
} SolPatternBinding;

typedef struct {
    SolPatternId pattern;
    SolExprId guard;
    SolExprId value;
    SolSpan span;
    SolMatchArmId next;
} SolMatchArm;

typedef struct {
    SolSpan name;
    SolSpan argument;
    SolSpan span;
    SolEffectId next;
    SolEffectOwnerKind owner_kind;
    size_t owner;
    bool is_pure;
    bool has_argument;
    /* `fails<E>`: name is the keyword, argument the type's spelling and
       error_type the type E, which is meaningful only when is_fails. */
    bool is_fails;
    SolTypeId error_type;
} SolEffect;

typedef enum {
    SOL_CONTRACT_OWNER_ITEM,
    SOL_CONTRACT_OWNER_CAPABILITY_MEMBER,
    SOL_CONTRACT_OWNER_TYPE,
    /* A method of an `implementation` block; owner is its SolTraitMethodId. */
    SOL_CONTRACT_OWNER_TRAIT_METHOD,
} SolContractOwnerKind;

typedef enum {
    SOL_CONTRACT_REQUIRES,
    SOL_CONTRACT_ENSURES,
    SOL_CONTRACT_FAILS,
    /* The measure of a recursive function: one Int64 expression, the
       condition's `expression`. */
    SOL_CONTRACT_DECREASES,
} SolContractClauseKind;

typedef struct {
    SolContractClauseKind kind;
    SolSpan span;
    SolContractConditionId first_condition;
    SolContractClauseId next;
    SolContractOwnerKind owner_kind;
    size_t owner;
} SolContractClause;

/*
 * One line of a contract clause. A `fails` clause has two kinds of line:
 *   - a guard, `<error> when <condition>`: `error` and `expression` are set
 *     and `pattern` is SOL_AST_NONE;
 *   - an error pattern: `pattern` is set, `error` and `expression` are
 *     SOL_AST_NONE.
 */
typedef struct {
    SolSpan span;
    /* The predicate; for a `fails` guard line its `when` condition. */
    SolExprId expression;
    /* The error pattern of a `fails` line without `when`; else SOL_AST_NONE. */
    SolPatternId pattern;
    /* The error expression of a `fails` guard line; else SOL_AST_NONE. */
    SolExprId error;
    SolContractConditionId next;
    SolContractClauseId owner_clause;
} SolContractCondition;

typedef struct {
    SolSpan name;
    SolSpan span;
    SolParameterId first_parameter;
    SolSpan return_type;
    SolTypeId return_type_id;
    SolEffectId first_effect;
    SolContractClauseId first_contract;
    SolExprId body;
    SolCapabilityMemberId next;
    size_t owner_item;
    bool has_effect_clause;
    bool result_authority_from_self;
} SolCapabilityMember;

typedef struct {
    SolSpan name;
    SolSpan span;
    SolParameterId first_parameter;
    SolSpan return_type;
    SolTypeId return_type_id;
    SolEffectId first_effect;
    SolContractClauseId first_contract;
    SolExprId body;
    SolTraitMethodId next;
    size_t owner_item;
    bool has_effect_clause;
} SolTraitMethod;

#endif
