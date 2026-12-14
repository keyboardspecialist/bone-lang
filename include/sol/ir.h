#ifndef SOL_IR_H
#define SOL_IR_H

#include "sol/contract.h"
#include "sol/intrinsic.h"
#include "sol/package.h"

#include <stdbool.h>
#include <stdint.h>

/* Explicitly unstable compiler-internal interpreter IR; not a serialized ABI. */
typedef size_t SolIrTypeId;
typedef size_t SolIrDefinitionId;
typedef size_t SolIrCallableId;
typedef size_t SolIrLocalId;
typedef size_t SolIrFieldId;
typedef size_t SolIrVariantId;
typedef size_t SolIrExpressionId;
typedef size_t SolIrPlaceId;
typedef size_t SolIrStatementId;
typedef size_t SolIrArmId;
typedef size_t SolIrPatternId;
typedef size_t SolIrSnapshotId;
typedef size_t SolIrMemberId;
typedef size_t SolIrEvidenceId;
typedef size_t SolIrGenericParameterId;
typedef size_t SolIrEffectParameterId;

#define SOL_IR_NONE SIZE_MAX

typedef struct {
    size_t offset;
    size_t count;
} SolIrSlice;

typedef enum {
    SOL_IR_TYPE_INT64,
    SOL_IR_TYPE_BOOL,
    SOL_IR_TYPE_TEXT,
    SOL_IR_TYPE_UNIT,
    SOL_IR_TYPE_NEVER,
    SOL_IR_TYPE_NOMINAL,
    SOL_IR_TYPE_TUPLE,
    SOL_IR_TYPE_FUNCTION,
    SOL_IR_TYPE_PARAMETER,
    SOL_IR_TYPE_SELF,
} SolIrTypeKind;

typedef struct {
    SolIrTypeKind kind;
    SolIrDefinitionId definition;
    size_t argument_offset;
    size_t argument_count;
    size_t parameter_offset;
    size_t parameter_count;
    size_t parameter_access_offset;
    SolIrTypeId result;
    SolIrSlice effects;
    SolIrEffectParameterId effect_parameter;
} SolIrType;

typedef enum {
    SOL_IR_AUTHORITY_NONE,
    SOL_IR_AUTHORITY_LOCAL,
    SOL_IR_AUTHORITY_SELF,
} SolIrAuthorityKind;

typedef struct {
    /* "fails" for `fails<E>`, whose error type E is error_type. */
    char *name;
    SolIrAuthorityKind authority_kind;
    SolIrLocalId authority;
    /* SOL_IR_NONE for every effect other than `fails<E>`. */
    SolIrTypeId error_type;
} SolIrEffect;

typedef struct {
    SolIrDefinitionId owner;
    char *name;
    size_t ordinal;
    SolIrDefinitionId trait_bound;
} SolIrGenericParameter;

typedef struct {
    SolIrDefinitionId owner;
    char *name;
    size_t ordinal;
} SolIrEffectParameter;

typedef enum {
    SOL_IR_DEFINITION_RECORD,
    SOL_IR_DEFINITION_ENUM,
    SOL_IR_DEFINITION_DISTINCT,
    SOL_IR_DEFINITION_REFINED,
    SOL_IR_DEFINITION_CAPABILITY,
    SOL_IR_DEFINITION_FUNCTION,
    SOL_IR_DEFINITION_TRAIT,
    SOL_IR_DEFINITION_IMPLEMENTATION,
    SOL_IR_DEFINITION_TEST,
} SolIrDefinitionKind;

typedef struct {
    SolIrDefinitionKind kind;
    SolSemanticId semantic_id;
    char *name;
    SolSpan span;
    SolIrCallableId callable;
    SolIrTypeId declared_type;
    SolIrTypeId representation;
    /* The trait an implementation implements, or the interface a capability
       implements; SOL_IR_NONE otherwise. */
    SolIrDefinitionId implementation_trait;
    SolIrTypeId implementation_target;
    SolIrSlice fields;
    SolIrSlice variants;
    SolIrSlice members;
    SolIrSlice generic_parameters;
    SolIrSlice effect_parameters;
    SolIrLocalId capability_source;
    bool is_entrypoint;
    /* Declared by a package the root package depends on: its tests are not
       the root's, and its @entry is not the program's. */
    bool in_dependency;
    /* What the compiler supplies for a prelude declaration marked @intrinsic:
       the body of a function, whose callable then has none, or the values of
       a type, which is a record without fields. SOL_INTRINSIC_NONE otherwise. */
    SolIntrinsic intrinsic;
} SolIrDefinition;

typedef enum {
    SOL_IR_CALLABLE_FUNCTION,
    SOL_IR_CALLABLE_CAPABILITY,
    SOL_IR_CALLABLE_TRAIT_REQUIREMENT,
    SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION,
    SOL_IR_CALLABLE_TEST,
} SolIrCallableKind;

typedef struct {
    SolIrCallableKind kind;
    SolIrDefinitionId owner;
    char *name;
    SolSpan span;
    SolIrSlice parameters;
    SolIrTypeId result;
    SolIrExpressionId body;
    SolIrSlice effects;
    SolIrEffectParameterId effect_parameter;
    SolIrSlice generic_parameters;
    SolIrSlice effect_parameters;
    SolIrLocalId receiver;
    SolAccessMode receiver_access;
    SolIrLocalId capability_source;
    SolIrAuthorityKind result_authority_kind;
    SolIrLocalId result_authority;
    /* For a method of an implementation, the trait method it implements; for
       an operation of a capability that implements an interface, the
       interface's operation; SOL_IR_NONE otherwise. */
    SolIrCallableId requirement;
    /* The obligations a call to the callable checks, in the order they are
       checked (indices into SolIr.obligation_ids): for an implementation
       method its trait method's clauses first, then its own. A trait
       method's clauses read the trait method's parameter locals, which are
       bound to the implementation's parameters by position. */
    SolIrSlice contracts;
    /* Nonzero when the callable is recursive: it lies on a cycle of calls
       (see sol_ir_check_recursion), and every callable on the same cycle
       has the same number. Zero otherwise. */
    size_t cycle;
} SolIrCallable;

typedef struct {
    SolIrCallableId callable;
} SolIrMember;

typedef struct {
    SolIrDefinitionId trait;
    SolIrCallableId requirement;
    SolIrDefinitionId implementation;
    SolIrCallableId method;
    SolIrTypeId type;
    /* Invocation binding target; SOL_IR_NONE for immediate method evidence. */
    SolIrGenericParameterId binding;
    /* Caller parameter used when forwarded; otherwise SOL_IR_NONE. Evidence
       forwarded with no parameter is `Self` in a trait's own clauses: the
       implementation whose obligation is being checked. */
    SolIrGenericParameterId parameter;
    bool forwarded;
} SolIrDispatchEvidence;

typedef enum {
    SOL_IR_LOCAL_PARAMETER,
    SOL_IR_LOCAL_BINDING,
    SOL_IR_LOCAL_PATTERN,
} SolIrLocalKind;

typedef struct {
    SolIrLocalKind kind;
    SolIrDefinitionId owner;
    char *name;
    SolIrTypeId type;
    SolAccessMode access;
    SolIrSlice capability_roots;
    SolIrSlice operation_roots;
    bool mutable;
} SolIrLocal;

typedef struct {
    SolIrDefinitionId owner;
    char *name;
    SolIrTypeId type;
} SolIrField;

typedef struct {
    SolIrDefinitionId owner;
    char *name;
    SolIrSlice fields;
} SolIrVariant;

typedef enum {
    SOL_IR_PLACE_ROOT_LOCAL,
    SOL_IR_PLACE_ROOT_TEMPORARY,
} SolIrPlaceRootKind;

typedef enum {
    SOL_IR_PROJECTION_FIELD,
    SOL_IR_PROJECTION_TUPLE_FIELD,
    /* `base[index]`: an element of a list or the value a map holds for a
       key; `index` is the expression for the index or key. */
    SOL_IR_PROJECTION_INDEX,
    /* `base.value`: the underlying value of a distinct or refined value. */
    SOL_IR_PROJECTION_VALUE,
} SolIrProjectionKind;

typedef struct {
    SolIrProjectionKind kind;
    SolIrTypeId type;
    SolIrFieldId field;
    size_t ordinal;
    SolIrExpressionId index;
    SolSpan span;
} SolIrProjection;

typedef struct {
    SolIrPlaceRootKind root_kind;
    SolIrLocalId local;
    SolIrExpressionId temporary;
    SolIrTypeId type;
    SolIrSlice projections;
    SolSpan root_span;
} SolIrPlace;

typedef enum {
    SOL_IR_EXPR_INTEGER,
    SOL_IR_EXPR_STRING,
    SOL_IR_EXPR_BOOL,
    SOL_IR_EXPR_UNIT,
    SOL_IR_EXPR_PLACE,
    SOL_IR_EXPR_DEFINITION,
    SOL_IR_EXPR_REFINEMENT_SELF,
    SOL_IR_EXPR_UNARY,
    SOL_IR_EXPR_BINARY,
    SOL_IR_EXPR_CALL,
    SOL_IR_EXPR_RECORD,
    SOL_IR_EXPR_TUPLE,
    SOL_IR_EXPR_VARIANT,
    SOL_IR_EXPR_IF,
    SOL_IR_EXPR_MATCH,
    SOL_IR_EXPR_BLOCK,
    SOL_IR_EXPR_TRY,
    SOL_IR_EXPR_RESULT,
    SOL_IR_EXPR_SNAPSHOT_READ,
    SOL_IR_EXPR_COMPILE_TIME_HEAD,
    SOL_IR_EXPR_BOUND_OPERATION,
    /* A list or map built from its elements. */
    SOL_IR_EXPR_COLLECTION,
    /* A `for` loop (the expression of a SOL_IR_STATEMENT_FOR) or a quantifier. */
    SOL_IR_EXPR_ITERATION,
} SolIrExpressionKind;

typedef enum {
    SOL_IR_LOCAL_USE_NONE,
    SOL_IR_LOCAL_USE_COPY,
    SOL_IR_LOCAL_USE_MOVE,
    SOL_IR_LOCAL_USE_SHARED,
    SOL_IR_LOCAL_USE_EXCLUSIVE,
    SOL_IR_LOCAL_USE_UPDATE,
} SolIrLocalUse;

typedef enum {
    SOL_IR_CALL_FUNCTION,
    SOL_IR_CALL_CALLBACK,
    SOL_IR_CALL_CAPABILITY,
    SOL_IR_CALL_METHOD,
    SOL_IR_CALL_ENUM_CONSTRUCTOR,
    SOL_IR_CALL_DISTINCT_CONSTRUCTOR,
} SolIrCallKind;

typedef struct {
    size_t formal;
    SolIrExpressionId value;
    SolAccessMode access;
} SolIrOperand;

typedef struct {
    SolIrExpressionKind kind;
    SolIrLocalUse local_use;
    SolSpan span;
    SolIrTypeId type;
    SolIrSlice capability_roots;
    SolIrSlice operation_roots;
    union {
        int64_t integer;
        char *string;
        bool boolean;
        SolIrPlaceId place;
        SolIrDefinitionId definition;
        struct { SolTokenKind operator_kind; SolIrExpressionId operand; } unary;
        struct {
            SolIrExpressionId left;
            SolTokenKind operator_kind;
            SolIrExpressionId right;
        } binary;
        struct {
            SolIrCallKind kind;
            SolIrCallableId callable;
            SolIrExpressionId callee;
            SolIrExpressionId receiver;
            SolAccessMode receiver_access;
            SolIrVariantId variant;
            SolIrDefinitionId definition;
            SolIrSlice operands;
            SolIrSlice type_arguments;
            SolIrSlice effects;
            SolIrEffectParameterId effect_parameter;
            SolIrSlice evidence;
        } call;
        /* A record built from its fields in declaration order. With a
           `base`, a record update (`base with { ... }`): `base` is evaluated
           first, then `fields`, which name only the fields that change.
           When `base` is a distinct or refined value over the record,
           `wrapper` is that type's definition (SOL_IR_NONE otherwise): the
           update changes the record it wraps, has the base's type, and
           checks a refined type's predicate as its construction does. */
        struct {
            SolIrDefinitionId definition;
            SolIrSlice fields;
            SolIrExpressionId base;
            SolIrDefinitionId wrapper;
        } record;
        struct { SolIrSlice operands; } tuple;
        /* The elements of a list in order, or the keys and values of a map
           alternating, a key before its value. A later entry with a key equal
           to an earlier one replaces that entry's value. */
        struct { SolIrSlice operands; bool is_map; } collection;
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
            SolIterationKind kind;
            SolIrExpressionId source;
            SolIrExpressionId range_end;
            SolIrPatternId pattern;
            SolIrSlice bindings;
            SolIrSlice cleanup;
            SolIrExpressionId body;
        } iteration;
        struct { SolIrVariantId variant; } variant;
        struct { SolIrExpressionId receiver; SolIrCallableId callable; } operation;
        struct {
            SolIrExpressionId condition;
            SolIrExpressionId then_branch;
            SolIrExpressionId else_branch;
        } if_expr;
        struct { SolIrExpressionId scrutinee; SolIrSlice arms; } match_expr;
        struct { SolIrSlice statements; SolIrSlice cleanup; } block;
        /* `try call [recover { arms }]`. `success` is the arm among `arms`
           that takes the result of a call that returned, or SOL_IR_NONE:
           then the value of that call is the value of the expression. Every
           other arm applies to a failure whose error has exactly the type of
           the arm's pattern and matches it; a failure no arm applies to
           propagates. */
        struct {
            SolIrExpressionId call;
            SolIrSlice arms;
            SolIrArmId success;
        } try_expr;
        SolIrSnapshotId snapshot;
    } as;
} SolIrExpression;

typedef enum {
    SOL_IR_STATEMENT_LET,
    SOL_IR_STATEMENT_ASSIGNMENT,
    SOL_IR_STATEMENT_RETURN,
    SOL_IR_STATEMENT_EXPRESSION,
    SOL_IR_STATEMENT_LOOP,
    SOL_IR_STATEMENT_WHILE,
    SOL_IR_STATEMENT_BREAK,
    SOL_IR_STATEMENT_CONTINUE,
    SOL_IR_STATEMENT_PANIC,
    SOL_IR_STATEMENT_UNREACHABLE,
    SOL_IR_STATEMENT_REQUIRE,
    /* `fail expression`: the function ends with that error. */
    SOL_IR_STATEMENT_FAIL,
    /* A `for` loop: `expression` is its SOL_IR_EXPR_ITERATION. */
    SOL_IR_STATEMENT_FOR,
} SolIrStatementKind;

typedef struct {
    SolIrStatementKind kind;
    SolSpan span;
    SolIrLocalId local;
    SolIrExpressionId target;
    SolIrExpressionId expression;
    SolIrExpressionId condition;
    SolTokenKind operator_kind;
    SolIrSlice loop_obligations;
} SolIrStatement;

typedef enum {
    SOL_IR_PATTERN_WILDCARD,
    SOL_IR_PATTERN_BOOL,
    SOL_IR_PATTERN_BINDING,
    SOL_IR_PATTERN_VARIANT,
    SOL_IR_PATTERN_RECORD,
    SOL_IR_PATTERN_TUPLE,
    SOL_IR_PATTERN_INTEGER,
    SOL_IR_PATTERN_TEXT,
} SolIrPatternKind;

typedef struct {
    SolIrPatternKind kind;
    SolIrTypeId type;
    SolSpan span;
    bool boolean;
    /* The value of a SOL_IR_PATTERN_INTEGER or SOL_IR_PATTERN_TEXT; text is
       the decoded literal, owned by the IR, and NULL for every other kind. */
    int64_t integer;
    char *text;
    SolIrVariantId variant;
    SolIrDefinitionId definition;
    SolIrLocalId binding;
    SolIrSlice children;
} SolIrPattern;

typedef struct {
    SolIrFieldId field;
    size_t ordinal;
    SolIrPatternId pattern;
} SolIrPatternChild;

typedef struct {
    SolIrPatternId pattern;
    SolIrExpressionId guard;
    SolIrSlice bindings;
    SolIrSlice cleanup;
    SolIrExpressionId body;
    SolSpan span;
} SolIrArm;

typedef struct {
    SolObligationId id;
    SolContractOwnerKind owner_kind;
    size_t owner;
    SolContractClauseKind kind;
    /* SOL_IR_NONE for a `fails` line without `when`. */
    SolIrExpressionId predicate;
    /* The error pattern of a `fails` line without `when` (its type is the
       error type the line is about); SOL_IR_NONE for every other line. */
    SolIrPatternId pattern;
    /* The error of a `fails` guard line, `<error> when <predicate>`: on
       entry, after `requires`, the guards are tried in order and the first
       whose predicate holds makes the callable fail with its error before
       the body runs. Also the error a refined type names with `fails`: a
       construction under `try` whose predicate does not hold fails with it.
       SOL_IR_NONE for every other line. */
    SolIrExpressionId error;
    /* The whole line: where a guard's failure is located. */
    SolSpan span;
    bool result_available;
    SolIrTypeId result_type;
    SolIrSlice snapshots;
} SolIrObligation;

typedef struct {
    SolIrSnapshotId id;
    SolObligationId obligation;
    SolIrExpressionId read;
    SolIrExpressionId operand;
    SolIrTypeId type;
} SolIrSnapshot;

typedef struct {
    size_t id;
    SolLoopObligationKind kind;
    SolIrStatementId loop_statement;
    SolIrCallableId callable;
    SolIrExpressionId expression;
    SolIrTypeId expression_type;
    SolSpan span;
} SolIrLoopObligation;

typedef struct {
    char *path;
    size_t aggregate_start;
    size_t aggregate_end;
} SolIrSourceFile;

typedef struct {
    char *source_path;
    char *source_bytes;
    size_t source_length;
    SolIrType *types;
    size_t type_count;
    SolIrTypeId *type_ids;
    size_t type_id_count;
    SolAccessMode *accesses;
    size_t access_count;
    SolIrDefinition *definitions;
    size_t definition_count;
    SolIrCallable *callables;
    size_t callable_count;
    SolIrMember *members;
    size_t member_count;
    SolIrDispatchEvidence *evidence;
    size_t evidence_count;
    SolIrLocal *locals;
    size_t local_count;
    SolIrField *fields;
    size_t field_count;
    SolIrVariant *variants;
    size_t variant_count;
    SolIrExpression *expressions;
    size_t expression_count;
    SolIrPlace *places;
    size_t place_count;
    SolIrProjection *projections;
    size_t projection_count;
    SolIrStatement *statements;
    size_t statement_count;
    SolIrStatementId *statement_ids;
    size_t statement_id_count;
    SolIrArm *arms;
    size_t arm_count;
    SolIrArmId *arm_ids;
    size_t arm_id_count;
    SolIrPattern *patterns;
    size_t pattern_count;
    SolIrPatternChild *pattern_children;
    size_t pattern_child_count;
    SolIrOperand *operands;
    size_t operand_count;
    SolIrLocalId *roots;
    size_t root_count;
    SolIrLocalId *cleanup_locals;
    size_t cleanup_local_count;
    SolIrEffect *effects;
    size_t effect_count;
    SolIrGenericParameter *generic_parameters;
    size_t generic_parameter_count;
    SolIrEffectParameter *effect_parameters;
    size_t effect_parameter_count;
    SolIrObligation *obligations;
    size_t obligation_count;
    SolObligationId *obligation_ids;
    size_t obligation_id_count;
    SolIrSnapshot *snapshots;
    size_t snapshot_count;
    SolIrLoopObligation *loop_obligations;
    size_t loop_obligation_count;
    SolIrSourceFile *files;
    size_t file_count;
    /* The last prelude_definition_count definitions are the standard prelude's. */
    size_t prelude_definition_count;
} SolIr;

/*
 * The standard prelude's `Option<T>`, for hosts that exchange optional values
 * with a program: its definition and the `none` and `some` variants.
 */
typedef struct {
    SolIrDefinitionId definition;
    SolIrVariantId none;
    SolIrVariantId some;
} SolIrOption;

/* The public prelude definition with this name, or SOL_IR_NONE. */
SolIrDefinitionId sol_ir_prelude_definition(const SolIr *ir, const char *name);
/* Finds the prelude's Option; false when the IR carries no such prelude enum. */
bool sol_ir_prelude_option(const SolIr *ir, SolIrOption *option);
/* Whether type is an instantiation Option<T>; stores T in *payload when it is. */
bool sol_ir_type_option_payload(const SolIr *ir, SolIrTypeId type, SolIrTypeId *payload);

/* Whether type is an instantiation List<T> of the standard prelude's list;
   stores T in *element when it is and element is not NULL. */
bool sol_ir_type_list_element(const SolIr *ir, SolIrTypeId type, SolIrTypeId *element);
/* Whether type is an instantiation Map<K, V>; stores K and V when it is. */
bool sol_ir_type_map_entry(const SolIr *ir, SolIrTypeId type, SolIrTypeId *key,
    SolIrTypeId *value);

/* Whether evaluating the expression can change what the local holds: it can
   run an assignment to a place in the local, or pass one as `inout`. Static,
   and errs toward yes. */
bool sol_ir_expression_assigns(const SolIr *ir, SolIrExpressionId expression,
    SolIrLocalId local);

void sol_ir_init(SolIr *ir);
void sol_ir_free(SolIr *ir);
bool sol_ir_lower(
    const SolSource *source,
    const SolSyntaxTree *syntax,
    const SolHirModule *hir,
    const SolTypeTable *types,
    const SolEffectTable *effects,
    const SolContractTable *contracts,
    SolIr *ir,
    SolDiagnostics *diagnostics
);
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
);
bool sol_ir_validate(const SolIr *ir, SolDiagnostics *diagnostics);

/*
 * Finds the recursive callables, numbers their cycles (SolIrCallable.cycle),
 * and reports with SOL-CONTRACT-006 every one on a cycle that neither
 * declares `decreases` nor has the `diverge` effect, unless the cycle only
 * ever recurses on a part of a parameter (specification, Recursion). False
 * only when memory runs out.
 */
bool sol_ir_check_recursion(SolIr *ir, SolDiagnostics *diagnostics);

/* The `decreases` measure of a callable, or NULL when it has none. */
const SolIrObligation *sol_ir_callable_measure(const SolIr *ir, SolIrCallableId callable);

/* What `Self` dispatch selects in a trait method's clauses checked for the
   implementation method `callable`: the method of the same implementation
   that implements `requirement`. SOL_IR_NONE when there is none. */
SolIrCallableId sol_ir_self_method(const SolIr *ir, SolIrCallableId callable,
    SolIrCallableId requirement);

/* The operation that runs when `operation` is called on a capability whose
   value is of definition `capability`: the operation itself, or the one that
   implements it when `operation` is an interface's. SOL_IR_NONE otherwise. */
SolIrCallableId sol_ir_capability_operation(const SolIr *ir,
    SolIrDefinitionId capability, SolIrCallableId operation);

/* A capability of definition `actual` is accepted where one of `expected` is
   expected: the same capability, or one that implements it. */
bool sol_ir_capability_accepts(const SolIr *ir, SolIrDefinitionId expected,
    SolIrDefinitionId actual);

#endif
