#ifndef BONE_IR_H
#define BONE_IR_H

#include "bone/contract.h"
#include "bone/intrinsic.h"
#include "bone/package.h"

#include <stdbool.h>
#include <stdint.h>

/* Explicitly unstable compiler-internal interpreter IR; not a serialized ABI. */
typedef size_t BoneIrTypeId;
typedef size_t BoneIrDefinitionId;
typedef size_t BoneIrCallableId;
typedef size_t BoneIrLocalId;
typedef size_t BoneIrFieldId;
typedef size_t BoneIrVariantId;
typedef size_t BoneIrExpressionId;
typedef size_t BoneIrPlaceId;
typedef size_t BoneIrStatementId;
typedef size_t BoneIrArmId;
typedef size_t BoneIrPatternId;
typedef size_t BoneIrSnapshotId;
typedef size_t BoneIrMemberId;
typedef size_t BoneIrEvidenceId;
typedef size_t BoneIrGenericParameterId;
typedef size_t BoneIrEffectParameterId;

#define BONE_IR_NONE SIZE_MAX

typedef struct {
    size_t offset;
    size_t count;
} BoneIrSlice;

typedef enum {
    BONE_IR_TYPE_INT64,
    BONE_IR_TYPE_BOOL,
    BONE_IR_TYPE_TEXT,
    BONE_IR_TYPE_UNIT,
    BONE_IR_TYPE_NEVER,
    BONE_IR_TYPE_NOMINAL,
    BONE_IR_TYPE_TUPLE,
    BONE_IR_TYPE_FUNCTION,
    BONE_IR_TYPE_PARAMETER,
    BONE_IR_TYPE_SELF,
} BoneIrTypeKind;

typedef struct {
    BoneIrTypeKind kind;
    BoneIrDefinitionId definition;
    size_t argument_offset;
    size_t argument_count;
    size_t parameter_offset;
    size_t parameter_count;
    size_t parameter_access_offset;
    BoneIrTypeId result;
    BoneIrSlice effects;
    BoneIrEffectParameterId effect_parameter;
} BoneIrType;

typedef enum {
    BONE_IR_AUTHORITY_NONE,
    BONE_IR_AUTHORITY_LOCAL,
    BONE_IR_AUTHORITY_SELF,
} BoneIrAuthorityKind;

typedef struct {
    /* "fails" for `fails<E>`, whose error type E is error_type. */
    char *name;
    BoneIrAuthorityKind authority_kind;
    BoneIrLocalId authority;
    /* BONE_IR_NONE for every effect other than `fails<E>`. */
    BoneIrTypeId error_type;
} BoneIrEffect;

typedef struct {
    BoneIrDefinitionId owner;
    char *name;
    size_t ordinal;
    BoneIrDefinitionId trait_bound;
} BoneIrGenericParameter;

typedef struct {
    BoneIrDefinitionId owner;
    char *name;
    size_t ordinal;
} BoneIrEffectParameter;

typedef enum {
    BONE_IR_DEFINITION_RECORD,
    BONE_IR_DEFINITION_ENUM,
    BONE_IR_DEFINITION_DISTINCT,
    BONE_IR_DEFINITION_REFINED,
    BONE_IR_DEFINITION_CAPABILITY,
    BONE_IR_DEFINITION_FUNCTION,
    BONE_IR_DEFINITION_TRAIT,
    BONE_IR_DEFINITION_IMPLEMENTATION,
    BONE_IR_DEFINITION_TEST,
} BoneIrDefinitionKind;

typedef struct {
    BoneIrDefinitionKind kind;
    BoneSemanticId semantic_id;
    char *name;
    BoneSpan span;
    BoneIrCallableId callable;
    BoneIrTypeId declared_type;
    BoneIrTypeId representation;
    /* The trait an implementation implements, or the interface a capability
       implements; BONE_IR_NONE otherwise. */
    BoneIrDefinitionId implementation_trait;
    BoneIrTypeId implementation_target;
    BoneIrSlice fields;
    BoneIrSlice variants;
    BoneIrSlice members;
    BoneIrSlice generic_parameters;
    BoneIrSlice effect_parameters;
    BoneIrLocalId capability_source;
    bool is_entrypoint;
    /* Declared by a package the root package depends on: its tests are not
       the root's, and its @entry is not the program's. */
    bool in_dependency;
    /* What the compiler supplies for a prelude declaration marked @intrinsic:
       the body of a function, whose callable then has none, or the values of
       a type, which is a record without fields. BONE_INTRINSIC_NONE otherwise. */
    BoneIntrinsic intrinsic;
} BoneIrDefinition;

typedef enum {
    BONE_IR_CALLABLE_FUNCTION,
    BONE_IR_CALLABLE_CAPABILITY,
    BONE_IR_CALLABLE_TRAIT_REQUIREMENT,
    BONE_IR_CALLABLE_TRAIT_IMPLEMENTATION,
    BONE_IR_CALLABLE_TEST,
    /* A lambda's body: a function of its own, whose parameters follow the
       values it captured (`captures`). It belongs to the callable whose body
       contains it (`lambda_owner`) and shares that callable's type and
       effect-row parameters. */
    BONE_IR_CALLABLE_LAMBDA,
} BoneIrCallableKind;

typedef struct {
    BoneIrCallableKind kind;
    BoneIrDefinitionId owner;
    char *name;
    BoneSpan span;
    BoneIrSlice parameters;
    BoneIrTypeId result;
    BoneIrExpressionId body;
    BoneIrSlice effects;
    BoneIrEffectParameterId effect_parameter;
    BoneIrSlice generic_parameters;
    BoneIrSlice effect_parameters;
    BoneIrLocalId receiver;
    BoneAccessMode receiver_access;
    BoneIrLocalId capability_source;
    BoneIrAuthorityKind result_authority_kind;
    BoneIrLocalId result_authority;
    /* For a method of an implementation, the trait method it implements; for
       an operation of a capability that implements an interface, the
       interface's operation; BONE_IR_NONE otherwise. */
    BoneIrCallableId requirement;
    /* The obligations a call to the callable checks, in the order they are
       checked (indices into BoneIr.obligation_ids): for an implementation
       method its trait method's clauses first, then its own. A trait
       method's clauses read the trait method's parameter locals, which are
       bound to the implementation's parameters by position. */
    BoneIrSlice contracts;
    /* For a lambda: the function, test, capability operation or method
       whose body or contracts contain it (BONE_IR_NONE in a refined type's
       predicate), and the locals its body reads the captured values from,
       in the order of the lambda expression's captures (indices into
       BoneIr.roots). BONE_IR_NONE and empty otherwise. */
    BoneIrCallableId lambda_owner;
    BoneIrSlice captures;
    /* Nonzero when the callable is recursive: it lies on a cycle of calls
       (see bone_ir_check_recursion), and every callable on the same cycle
       has the same number. Zero otherwise. */
    size_t cycle;
    /* For a lambda on a cycle: the lambdas of its cycle it may be entered on
       top of at run time, those from which the graph has a path to it
       through lambdas alone (indices into BoneIr.lambda_predecessors), and
       whether it lies on a cycle of lambdas alone itself, which only a
       function that declares `diverge` may contain; such a lambda stops
       when it is entered again before a function of its cycle is. Empty
       and false otherwise. */
    BoneIrSlice lambda_predecessors;
    bool lambda_reenters;
} BoneIrCallable;

typedef struct {
    BoneIrCallableId callable;
} BoneIrMember;

typedef struct {
    BoneIrDefinitionId trait;
    BoneIrCallableId requirement;
    BoneIrDefinitionId implementation;
    BoneIrCallableId method;
    BoneIrTypeId type;
    /* Invocation binding target; BONE_IR_NONE for immediate method evidence. */
    BoneIrGenericParameterId binding;
    /* Caller parameter used when forwarded; otherwise BONE_IR_NONE. Evidence
       forwarded with no parameter is `Self` in a trait's own clauses: the
       implementation whose obligation is being checked. */
    BoneIrGenericParameterId parameter;
    bool forwarded;
} BoneIrDispatchEvidence;

typedef enum {
    BONE_IR_LOCAL_PARAMETER,
    BONE_IR_LOCAL_BINDING,
    BONE_IR_LOCAL_PATTERN,
    /* A lambda's copy of a captured value: immutable, and set before the
       lambda's parameters when it is called. */
    BONE_IR_LOCAL_CAPTURE,
} BoneIrLocalKind;

typedef struct {
    BoneIrLocalKind kind;
    BoneIrDefinitionId owner;
    char *name;
    BoneIrTypeId type;
    BoneAccessMode access;
    BoneIrSlice capability_roots;
    BoneIrSlice operation_roots;
    bool mutable;
} BoneIrLocal;

typedef struct {
    BoneIrDefinitionId owner;
    char *name;
    BoneIrTypeId type;
} BoneIrField;

typedef struct {
    BoneIrDefinitionId owner;
    char *name;
    BoneIrSlice fields;
} BoneIrVariant;

typedef enum {
    BONE_IR_PLACE_ROOT_LOCAL,
    BONE_IR_PLACE_ROOT_TEMPORARY,
} BoneIrPlaceRootKind;

typedef enum {
    BONE_IR_PROJECTION_FIELD,
    BONE_IR_PROJECTION_TUPLE_FIELD,
    /* `base[index]`: an element of a list or the value a map holds for a
       key; `index` is the expression for the index or key. */
    BONE_IR_PROJECTION_INDEX,
    /* `base.value`: the underlying value of a distinct or refined value. */
    BONE_IR_PROJECTION_VALUE,
} BoneIrProjectionKind;

typedef struct {
    BoneIrProjectionKind kind;
    BoneIrTypeId type;
    BoneIrFieldId field;
    size_t ordinal;
    BoneIrExpressionId index;
    BoneSpan span;
} BoneIrProjection;

typedef struct {
    BoneIrPlaceRootKind root_kind;
    BoneIrLocalId local;
    BoneIrExpressionId temporary;
    BoneIrTypeId type;
    BoneIrSlice projections;
    BoneSpan root_span;
} BoneIrPlace;

typedef enum {
    BONE_IR_EXPR_INTEGER,
    BONE_IR_EXPR_STRING,
    BONE_IR_EXPR_BOOL,
    BONE_IR_EXPR_UNIT,
    BONE_IR_EXPR_PLACE,
    BONE_IR_EXPR_DEFINITION,
    BONE_IR_EXPR_REFINEMENT_SELF,
    BONE_IR_EXPR_UNARY,
    BONE_IR_EXPR_BINARY,
    BONE_IR_EXPR_CALL,
    BONE_IR_EXPR_RECORD,
    BONE_IR_EXPR_TUPLE,
    BONE_IR_EXPR_VARIANT,
    BONE_IR_EXPR_IF,
    BONE_IR_EXPR_MATCH,
    BONE_IR_EXPR_BLOCK,
    BONE_IR_EXPR_TRY,
    BONE_IR_EXPR_RESULT,
    BONE_IR_EXPR_SNAPSHOT_READ,
    BONE_IR_EXPR_COMPILE_TIME_HEAD,
    BONE_IR_EXPR_BOUND_OPERATION,
    /* A list or map built from its elements. */
    BONE_IR_EXPR_COLLECTION,
    /* A `for` loop (the expression of a BONE_IR_STATEMENT_FOR) or a quantifier. */
    BONE_IR_EXPR_ITERATION,
    /* A lambda: a function value of `callable`, a BONE_IR_CALLABLE_LAMBDA,
       holding copies of the values of `captures` (indices into BoneIr.roots
       of the enclosing body's locals), taken in order when it is evaluated. */
    BONE_IR_EXPR_LAMBDA,
} BoneIrExpressionKind;

typedef enum {
    BONE_IR_LOCAL_USE_NONE,
    BONE_IR_LOCAL_USE_COPY,
    BONE_IR_LOCAL_USE_MOVE,
    BONE_IR_LOCAL_USE_SHARED,
    BONE_IR_LOCAL_USE_EXCLUSIVE,
    BONE_IR_LOCAL_USE_UPDATE,
} BoneIrLocalUse;

typedef enum {
    BONE_IR_CALL_FUNCTION,
    BONE_IR_CALL_CALLBACK,
    BONE_IR_CALL_CAPABILITY,
    BONE_IR_CALL_METHOD,
    BONE_IR_CALL_ENUM_CONSTRUCTOR,
    BONE_IR_CALL_DISTINCT_CONSTRUCTOR,
} BoneIrCallKind;

typedef struct {
    size_t formal;
    BoneIrExpressionId value;
    BoneAccessMode access;
} BoneIrOperand;

/* The bytes of a text literal, owned by the IR. A literal may hold a NUL,
   `"\u{0}"`; bytes[length] is a NUL as well. */
typedef struct {
    char *bytes;
    size_t length;
} BoneIrText;

typedef struct {
    BoneIrExpressionKind kind;
    BoneIrLocalUse local_use;
    BoneSpan span;
    BoneIrTypeId type;
    BoneIrSlice capability_roots;
    BoneIrSlice operation_roots;
    union {
        int64_t integer;
        BoneIrText string;
        bool boolean;
        BoneIrPlaceId place;
        BoneIrDefinitionId definition;
        struct { BoneTokenKind operator_kind; BoneIrExpressionId operand; } unary;
        struct {
            BoneIrExpressionId left;
            BoneTokenKind operator_kind;
            BoneIrExpressionId right;
        } binary;
        struct {
            BoneIrCallKind kind;
            BoneIrCallableId callable;
            BoneIrExpressionId callee;
            BoneIrExpressionId receiver;
            BoneAccessMode receiver_access;
            BoneIrVariantId variant;
            BoneIrDefinitionId definition;
            BoneIrSlice operands;
            BoneIrSlice type_arguments;
            BoneIrSlice effects;
            BoneIrEffectParameterId effect_parameter;
            BoneIrSlice evidence;
        } call;
        /* A record built from its fields in declaration order. With a
           `base`, a record update (`base with { ... }`): `base` is evaluated
           first, then `fields`, which name only the fields that change.
           When `base` is a distinct or refined value over the record,
           `wrapper` is that type's definition (BONE_IR_NONE otherwise): the
           update changes the record it wraps, has the base's type, and
           checks a refined type's predicate as its construction does. */
        struct {
            BoneIrDefinitionId definition;
            BoneIrSlice fields;
            BoneIrExpressionId base;
            BoneIrDefinitionId wrapper;
        } record;
        struct { BoneIrSlice operands; } tuple;
        /* The elements of a list in order, or the keys and values of a map
           alternating, a key before its value. A later entry with a key equal
           to an earlier one replaces that entry's value. */
        struct { BoneIrSlice operands; bool is_map; } collection;
        /*
         * `pattern in source { body }`, over the elements of a list or the
         * entries of a map, or with `range_end` over the integers from
         * `source` up to but not including it. What is gone through is
         * evaluated once, before the first iteration, which fixes the number
         * of iterations. The pattern always matches: it binds `bindings`
         * afresh for each element (a map entry is matched as the tuple
         * `(key, value)`), and `cleanup` lists them for release. A `for` loop
         * runs the body for each element; `all` and `any` stop at the first
         * element that decides them; `count` and `sum` visit every element.
         */
        struct {
            BoneIterationKind kind;
            BoneIrExpressionId source;
            BoneIrExpressionId range_end;
            BoneIrPatternId pattern;
            BoneIrSlice bindings;
            BoneIrSlice cleanup;
            BoneIrExpressionId body;
        } iteration;
        struct { BoneIrVariantId variant; } variant;
        struct { BoneIrExpressionId receiver; BoneIrCallableId callable; } operation;
        struct { BoneIrCallableId callable; BoneIrSlice captures; } lambda;
        /* `cleanup` lists the names the binding tests of the condition bind
           (see BoneIrArm), released after the then-branch, or before the
           else-branch for those bound when the condition was false. */
        struct {
            BoneIrExpressionId condition;
            BoneIrExpressionId then_branch;
            BoneIrExpressionId else_branch;
            BoneIrSlice cleanup;
        } if_expr;
        /* `test` marks `value is pattern`: the first arm is the pattern,
           with the value `true` and, for a binding test, the conjuncts after
           it (`true && …`); the second arm is `_ => false`. */
        struct { BoneIrExpressionId scrutinee; BoneIrSlice arms; bool test; } match_expr;
        struct { BoneIrSlice statements; BoneIrSlice cleanup; } block;
        /* `try call [recover { arms }]`. `success` is the arm among `arms`
           that takes the result of a call that returned, or BONE_IR_NONE:
           then the value of that call is the value of the expression. Every
           other arm applies to a failure whose error has exactly the type of
           the arm's pattern and matches it; a failure no arm applies to
           propagates. */
        struct {
            BoneIrExpressionId call;
            BoneIrSlice arms;
            BoneIrArmId success;
        } try_expr;
        BoneIrSnapshotId snapshot;
    } as;
} BoneIrExpression;

typedef enum {
    BONE_IR_STATEMENT_LET,
    BONE_IR_STATEMENT_ASSIGNMENT,
    BONE_IR_STATEMENT_RETURN,
    BONE_IR_STATEMENT_EXPRESSION,
    BONE_IR_STATEMENT_LOOP,
    BONE_IR_STATEMENT_WHILE,
    BONE_IR_STATEMENT_BREAK,
    BONE_IR_STATEMENT_CONTINUE,
    BONE_IR_STATEMENT_PANIC,
    BONE_IR_STATEMENT_UNREACHABLE,
    BONE_IR_STATEMENT_REQUIRE,
    /* `fail expression`: the function ends with that error. */
    BONE_IR_STATEMENT_FAIL,
    /* A `for` loop: `expression` is its BONE_IR_EXPR_ITERATION. */
    BONE_IR_STATEMENT_FOR,
} BoneIrStatementKind;

typedef struct {
    BoneIrStatementKind kind;
    BoneSpan span;
    BoneIrLocalId local;
    BoneIrExpressionId target;
    BoneIrExpressionId expression;
    BoneIrExpressionId condition;
    BoneTokenKind operator_kind;
    BoneIrSlice loop_obligations;
    /* A destructuring `let`: `expression` is evaluated once and matched
       against `pattern`, which binds `bindings` (`local` is BONE_IR_NONE).
       BONE_IR_NONE for every other statement. */
    BoneIrPatternId pattern;
    BoneIrSlice bindings;
    /* `let pattern = expression else { … }`: the block, of the never type,
       that runs when the value does not match; otherwise BONE_IR_NONE. */
    BoneIrExpressionId else_block;
    /* A `while`: the names the binding tests of its condition bind,
       released after each run of the body and when the condition is false. */
    BoneIrSlice cleanup;
} BoneIrStatement;

typedef enum {
    BONE_IR_PATTERN_WILDCARD,
    BONE_IR_PATTERN_BOOL,
    BONE_IR_PATTERN_BINDING,
    BONE_IR_PATTERN_VARIANT,
    BONE_IR_PATTERN_RECORD,
    BONE_IR_PATTERN_TUPLE,
    BONE_IR_PATTERN_INTEGER,
    BONE_IR_PATTERN_TEXT,
    /* Alternatives: the children are tried in order, and the first that
       matches binds. */
    BONE_IR_PATTERN_OR,
    /* Two BONE_IR_PATTERN_INTEGER children, the low and the high bound,
       both included: `low .. high` is lowered to [low, high - 1]. */
    BONE_IR_PATTERN_RANGE,
} BoneIrPatternKind;

typedef struct {
    BoneIrPatternKind kind;
    BoneIrTypeId type;
    BoneSpan span;
    bool boolean;
    /* The value of a BONE_IR_PATTERN_INTEGER or BONE_IR_PATTERN_TEXT; text is
       the decoded literal, owned by the IR, and NULL for every other kind. */
    int64_t integer;
    BoneIrText text;
    BoneIrVariantId variant;
    BoneIrDefinitionId definition;
    /* A BONE_IR_PATTERN_BINDING's local, and its position among the
       bindings of the arm, loop or statement the pattern belongs to. */
    BoneIrLocalId binding;
    size_t slot;
    BoneIrSlice children;
} BoneIrPattern;

typedef struct {
    BoneIrFieldId field;
    size_t ordinal;
    BoneIrPatternId pattern;
} BoneIrPatternChild;

/*
 * An arm binds `bindings`, the names of its pattern, and releases `cleanup`
 * when it is done, or when its guard is false. A binding test (`e is
 * some(x)`) is a match whose first arm is the pattern; in the condition of
 * an `if` or `while`, or in a guard, that arm releases nothing, since its
 * names live on in the then-branch, the body or the arm's value: the `if`,
 * the `while` or the guarded arm lists them in its cleanup instead, first
 * those bound last. Released names that were never bound are skipped.
 */
typedef struct {
    BoneIrPatternId pattern;
    BoneIrExpressionId guard;
    BoneIrSlice bindings;
    BoneIrSlice cleanup;
    BoneIrExpressionId body;
    BoneSpan span;
} BoneIrArm;

typedef struct {
    BoneObligationId id;
    BoneContractOwnerKind owner_kind;
    size_t owner;
    BoneContractClauseKind kind;
    /* BONE_IR_NONE for a `fails` line without `when`. */
    BoneIrExpressionId predicate;
    /* The error pattern of a `fails` line without `when` (its type is the
       error type the line is about); BONE_IR_NONE for every other line. */
    BoneIrPatternId pattern;
    /* The error of a `fails` guard line, `<error> when <predicate>`: on
       entry, after `requires`, the guards are tried in order and the first
       whose predicate holds makes the callable fail with its error before
       the body runs. Also the error a refined type names with `fails`: a
       construction under `try` whose predicate does not hold fails with it.
       BONE_IR_NONE for every other line. */
    BoneIrExpressionId error;
    /* The whole line: where a guard's failure is located. */
    BoneSpan span;
    bool result_available;
    BoneIrTypeId result_type;
    BoneIrSlice snapshots;
} BoneIrObligation;

typedef struct {
    BoneIrSnapshotId id;
    BoneObligationId obligation;
    BoneIrExpressionId read;
    BoneIrExpressionId operand;
    BoneIrTypeId type;
} BoneIrSnapshot;

typedef struct {
    size_t id;
    BoneLoopObligationKind kind;
    BoneIrStatementId loop_statement;
    BoneIrCallableId callable;
    BoneIrExpressionId expression;
    BoneIrTypeId expression_type;
    BoneSpan span;
} BoneIrLoopObligation;

typedef struct {
    char *path;
    size_t aggregate_start;
    size_t aggregate_end;
} BoneIrSourceFile;

typedef struct {
    char *source_path;
    char *source_bytes;
    size_t source_length;
    /* Offsets in source_bytes where each line begins, ascending; NULL when
       the source was not indexed. */
    size_t *line_starts;
    size_t line_count;
    BoneIrType *types;
    size_t type_count;
    BoneIrTypeId *type_ids;
    size_t type_id_count;
    BoneAccessMode *accesses;
    size_t access_count;
    BoneIrDefinition *definitions;
    size_t definition_count;
    BoneIrCallable *callables;
    size_t callable_count;
    BoneIrMember *members;
    size_t member_count;
    BoneIrDispatchEvidence *evidence;
    size_t evidence_count;
    BoneIrLocal *locals;
    size_t local_count;
    BoneIrField *fields;
    size_t field_count;
    BoneIrVariant *variants;
    size_t variant_count;
    BoneIrExpression *expressions;
    size_t expression_count;
    BoneIrPlace *places;
    size_t place_count;
    BoneIrProjection *projections;
    size_t projection_count;
    BoneIrStatement *statements;
    size_t statement_count;
    BoneIrStatementId *statement_ids;
    size_t statement_id_count;
    BoneIrArm *arms;
    size_t arm_count;
    BoneIrArmId *arm_ids;
    size_t arm_id_count;
    BoneIrPattern *patterns;
    size_t pattern_count;
    BoneIrPatternChild *pattern_children;
    size_t pattern_child_count;
    BoneIrOperand *operands;
    size_t operand_count;
    BoneIrLocalId *roots;
    size_t root_count;
    BoneIrCallableId *lambda_predecessors;
    size_t lambda_predecessor_count;
    BoneIrLocalId *cleanup_locals;
    size_t cleanup_local_count;
    BoneIrEffect *effects;
    size_t effect_count;
    BoneIrGenericParameter *generic_parameters;
    size_t generic_parameter_count;
    BoneIrEffectParameter *effect_parameters;
    size_t effect_parameter_count;
    BoneIrObligation *obligations;
    size_t obligation_count;
    BoneObligationId *obligation_ids;
    size_t obligation_id_count;
    BoneIrSnapshot *snapshots;
    size_t snapshot_count;
    BoneIrLoopObligation *loop_obligations;
    size_t loop_obligation_count;
    BoneIrSourceFile *files;
    size_t file_count;
    /* The last prelude_definition_count definitions are the standard prelude's. */
    size_t prelude_definition_count;
} BoneIr;

/*
 * The standard prelude's `Option<T>`, for hosts that exchange optional values
 * with a program: its definition and the `none` and `some` variants.
 */
typedef struct {
    BoneIrDefinitionId definition;
    BoneIrVariantId none;
    BoneIrVariantId some;
} BoneIrOption;

/* Whether the definition is one of the standard prelude's. */
bool bone_ir_definition_in_prelude(const BoneIr *ir, BoneIrDefinitionId definition);
/*
 * Whether a call of the callable can run the prelude's code: it is a prelude
 * function or capability operation, or implements one, whose clauses are the
 * prelude's.
 */
bool bone_ir_callable_in_prelude(const BoneIr *ir, BoneIrCallableId callable);
/*
 * Whether offset lies in the standard prelude's source rather than in one of
 * the program's files. A runtime error there is reported at the call that
 * entered the prelude (specification, Runtime errors).
 */
bool bone_ir_offset_in_prelude(const BoneIr *ir, size_t offset);
/* The least offset in the prelude's source, or SIZE_MAX when there is none. */
size_t bone_ir_prelude_start(const BoneIr *ir);
/* The public prelude definition with this name, or BONE_IR_NONE. */
BoneIrDefinitionId bone_ir_prelude_definition(const BoneIr *ir, const char *name);
/* Finds the prelude's Option; false when the IR carries no such prelude enum. */
bool bone_ir_prelude_option(const BoneIr *ir, BoneIrOption *option);
/* Whether type is an instantiation Option<T>; stores T in *payload when it is. */
bool bone_ir_type_option_payload(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *payload);

/* Whether type is an instantiation List<T> of the standard prelude's list;
   stores T in *element when it is and element is not NULL. */
bool bone_ir_type_list_element(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *element);
/* Whether type is the standard prelude's Bytes. */
bool bone_ir_type_is_bytes(const BoneIr *ir, BoneIrTypeId type);
/* Whether type is an instantiation Map<K, V>; stores K and V when it is. */
bool bone_ir_type_map_entry(const BoneIr *ir, BoneIrTypeId type, BoneIrTypeId *key,
    BoneIrTypeId *value);

/* Whether evaluating the expression can change what the local holds: it can
   run an assignment to a place in the local, or pass one as `inout`. Static,
   and errs toward yes: when an allocation fails it answers yes and sets
   *failed, unless failed is NULL. */
bool bone_ir_expression_assigns(const BoneIr *ir, BoneIrExpressionId expression,
    BoneIrLocalId local, bool *failed);

/* Whether `construct`, a block whose last statement is the expression
   `branch`, or an `if`, `match` or `try` with the branch `branch`, drops the
   branch's value: the construct is in statement position and has type ()
   while the branch has a value of another type, which is released and
   replaced by (). */
bool bone_ir_drops_value(const BoneIr *ir, BoneIrExpressionId construct,
    BoneIrExpressionId branch);

void bone_ir_init(BoneIr *ir);
void bone_ir_free(BoneIr *ir);
bool bone_ir_lower(
    const BoneSource *source,
    const BoneSyntaxTree *syntax,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    const BoneEffectTable *effects,
    const BoneContractTable *contracts,
    BoneIr *ir,
    BoneDiagnostics *diagnostics
);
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
);

/*
 * Finds the recursive callables, numbers their cycles (BoneIrCallable.cycle),
 * and reports with BONE-CONTRACT-006 every one on a cycle that neither
 * declares `decreases` nor has the `diverge` effect, unless the cycle only
 * ever recurses on a part of a parameter (specification, Recursion), or
 * with BONE-CONTRACT-007 when the search for those parts reaches its limit.
 * False only when memory runs out.
 */
bool bone_ir_check_recursion(BoneIr *ir, BoneDiagnostics *diagnostics);

/* The `decreases` measure of a callable, or NULL when it has none. */
const BoneIrObligation *bone_ir_callable_measure(const BoneIr *ir, BoneIrCallableId callable);

/* What `Self` dispatch selects in a trait method's clauses checked for the
   implementation method `callable`: the method of the same implementation
   that implements `requirement`. BONE_IR_NONE when there is none. */
BoneIrCallableId bone_ir_self_method(const BoneIr *ir, BoneIrCallableId callable,
    BoneIrCallableId requirement);

/* The operation that runs when `operation` is called on a capability whose
   value is of definition `capability`: the operation itself, or the one that
   implements it when `operation` is an interface's. BONE_IR_NONE otherwise. */
BoneIrCallableId bone_ir_capability_operation(const BoneIr *ir,
    BoneIrDefinitionId capability, BoneIrCallableId operation);

/* A capability of definition `actual` is accepted where one of `expected` is
   expected: the same capability, or one that implements it. */
bool bone_ir_capability_accepts(const BoneIr *ir, BoneIrDefinitionId expected,
    BoneIrDefinitionId actual);

#endif
