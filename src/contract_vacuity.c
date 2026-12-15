#include "sol/contract_vacuity.h"

#include "sol/parser.h"

#include <stdint.h>
#include <string.h>

/* A top-level function and the file it is declared in. */
typedef struct {
    const SolDeclarationIndex *index;
    const SolIndexFile *file;
    const SolSyntaxItem *item;
} Function;

/*
 * `x.value` for x `result` or a parameter whose declared type is a refined
 * type of the package, together with that type's predicate.
 */
typedef struct {
    bool is_result;
    SolSpan name;
    const SolIndexFile *type_file;
    const SolSyntaxItem *type;
    SolExprId predicate;
} Subject;

static bool text_is(const SolSource *source, SolSpan span, const char *text) {
    size_t length = strlen(text);
    return span.end - span.start == length && memcmp(source->text + span.start, text, length) == 0;
}

static bool text_equal(const SolSource *left, SolSpan left_span, const SolSource *right,
    SolSpan right_span) {
    size_t length = left_span.end - left_span.start;
    return length == right_span.end - right_span.start
        && memcmp(left->text + left_span.start, right->text + right_span.start, length) == 0;
}

static bool is_parameter_name(const Function *function, SolSpan name) {
    const SolSyntaxTree *tree = &function->file->tree;
    for (SolParameterId parameter = function->item->first_parameter;
         parameter != SOL_AST_NONE && parameter < tree->parameter_count;
         parameter = tree->parameters[parameter].next) {
        if (text_equal(&function->file->source, tree->parameters[parameter].name,
            &function->file->source, name)) return true;
    }
    return false;
}

/* Whether any token of span is `result`, `old` or a parameter's name. */
static bool mentions_call(const Function *function, SolSpan span) {
    const SolTokens *tokens = &function->file->tokens;
    for (size_t index = sol_declaration_token_at(tokens, span.start);
         index < tokens->count && tokens->items[index].span.start < span.end; ++index) {
        const SolToken *token = &tokens->items[index];
        if (token->kind != SOL_TOKEN_IDENTIFIER) continue;
        if (text_is(&function->file->source, token->span, "result")
            || text_is(&function->file->source, token->span, "old")
            || is_parameter_name(function, token->span)) return true;
    }
    return false;
}

static bool is_type_parameter_name(const Function *function, const SolSource *source,
    SolSpan name) {
    const SolSyntaxTree *tree = &function->file->tree;
    for (SolTypeParameterId parameter = function->item->first_type_parameter;
         parameter != SOL_AST_NONE && parameter < tree->type_parameter_count;
         parameter = tree->type_parameters[parameter].next) {
        if (text_equal(&function->file->source, tree->type_parameters[parameter].name,
            source, name)) return true;
    }
    return false;
}

static bool module_is(const char *module, const SolSource *source, SolSpan span) {
    return text_is(source, span, module);
}

/* Whether function's file can name the declaration by its bare name. */
static bool names_bare(const Function *function, const SolIndexDeclaration *declaration) {
    if (strcmp(function->file->module, declaration->module) == 0) return true;
    const SolSyntaxTree *tree = &function->file->tree;
    for (size_t position = 0; position < tree->import_count; ++position) {
        const SolImport *import = &tree->imports[position];
        if (module_is(declaration->module, &function->file->source, import->module)
            && text_is(&function->file->source, import->name, declaration->name)) return true;
    }
    return false;
}

/*
 * The refined type of the package that type names, when exactly one does:
 * a type spelled `a.b.T` must be T of module a.b, a bare `T` must be
 * declared in the function's module or imported by name.
 */
static bool refined_subject(const Function *function, SolTypeId type, Subject *subject) {
    const SolSyntaxTree *tree = &function->file->tree;
    const SolSource *source = &function->file->source;
    if (type == SOL_AST_NONE || type >= tree->type_count) return false;
    const SolSyntaxType *written = &tree->types[type];
    if (written->kind != SOL_SYNTAX_TYPE_PATH || written->first_argument != SOL_AST_NONE) {
        return false;
    }
    SolSpan prefix = {written->name.start, written->name.start};
    SolSpan name = written->name;
    for (size_t cursor = name.end; cursor > name.start; --cursor) {
        if (source->text[cursor - 1] == '.') {
            prefix.end = cursor - 1;
            name.start = cursor;
            break;
        }
    }
    if (prefix.end == prefix.start && is_type_parameter_name(function, source, name)) {
        return false;
    }
    size_t found = 0;
    const SolDeclarationIndex *index = function->index;
    for (size_t position = 0; position < index->declaration_count; ++position) {
        const SolIndexDeclaration *declaration = &index->declarations[position];
        const SolSyntaxItem *item = sol_declaration_item(index, declaration);
        const SolIndexFile *file = &index->files[declaration->file];
        if (item->kind != SOL_ITEM_TYPE || item->flavor != SOL_TYPE_DECLARATION_REFINED
            || !text_equal(&file->source, item->name, source, name)) continue;
        if (prefix.end != prefix.start ? !module_is(declaration->module, source, prefix)
            : !names_bare(function, declaration)) continue;
        if (++found > 1) return false;
        subject->type_file = file;
        subject->type = item;
    }
    if (found != 1 || subject->type->first_type_parameter != SOL_AST_NONE) return false;
    const SolSyntaxTree *type_tree = &subject->type_file->tree;
    SolContractClauseId clause = subject->type->first_contract;
    if (clause == SOL_AST_NONE || clause >= type_tree->contract_clause_count) return false;
    SolContractConditionId condition = type_tree->contract_clauses[clause].first_condition;
    if (condition == SOL_AST_NONE || condition >= type_tree->contract_condition_count) {
        return false;
    }
    subject->predicate = type_tree->contract_conditions[condition].expression;
    return subject->predicate != SOL_AST_NONE;
}

static const SolExpr *expression(const SolIndexFile *file, SolExprId id) {
    return id < file->tree.expression_count ? &file->tree.expressions[id] : NULL;
}

/* `x.value` in the function's condition, for the subject x. */
static bool is_subject(const Function *function, const Subject *subject, SolExprId id) {
    const SolExpr *field = expression(function->file, id);
    if (field == NULL || field->kind != SOL_EXPR_FIELD
        || !text_is(&function->file->source, field->as.field.name, "value")) return false;
    const SolExpr *base = expression(function->file, field->as.field.base);
    if (base == NULL) return false;
    if (subject->is_result) return base->kind == SOL_EXPR_RESULT;
    return base->kind == SOL_EXPR_PATH
        && text_equal(&function->file->source, base->as.name, &function->file->source,
            subject->name);
}

static bool is_self(const Subject *subject, SolExprId id) {
    const SolExpr *path = expression(subject->type_file, id);
    return path != NULL && path->kind == SOL_EXPR_PATH
        && text_is(&subject->type_file->source, path->as.name, "self");
}

/* An Int64 literal, `7` or `-7`. */
static bool literal(const SolIndexFile *file, SolExprId id, int64_t *value) {
    const SolExpr *node = expression(file, id);
    bool negative = false;
    if (node != NULL && node->kind == SOL_EXPR_UNARY
        && node->as.unary.operator_kind == SOL_TOKEN_MINUS) {
        negative = true;
        node = expression(file, node->as.unary.operand);
    }
    if (node == NULL || node->kind != SOL_EXPR_INTEGER) return false;
    uint64_t magnitude = 0;
    for (size_t cursor = node->span.start; cursor < node->span.end; ++cursor) {
        char digit = file->source.text[cursor];
        if (digit == '_') continue;
        if (digit < '0' || digit > '9') return false;
        if (magnitude > (UINT64_MAX - 9) / 10) return false;
        magnitude = magnitude * 10 + (uint64_t)(digit - '0');
    }
    if (magnitude > (uint64_t)INT64_MAX + (negative ? 1u : 0u)) return false;
    if (!negative) *value = (int64_t)magnitude;
    else if (magnitude == (uint64_t)INT64_MAX + 1u) *value = INT64_MIN;
    else *value = -(int64_t)magnitude;
    return true;
}

/*
 * Whether the condition expression equals the predicate expression with
 * `x.value` for `self`. Only operators, literals, fields and names are
 * compared; a name other than the subject must be declared in the type's
 * module, the function's module must be the same, and no parameter may
 * shadow it.
 */
static bool same(const Function *function, const Subject *subject, SolExprId condition,
    SolExprId predicate) {
    if (is_subject(function, subject, condition)) return is_self(subject, predicate);
    if (is_self(subject, predicate)) return false;
    const SolExpr *left = expression(function->file, condition);
    const SolExpr *right = expression(subject->type_file, predicate);
    if (left == NULL || right == NULL || left->kind != right->kind) return false;
    const SolSource *left_source = &function->file->source;
    const SolSource *right_source = &subject->type_file->source;
    switch (left->kind) {
        case SOL_EXPR_INTEGER: {
            int64_t left_value;
            int64_t right_value;
            return literal(function->file, condition, &left_value)
                && literal(subject->type_file, predicate, &right_value)
                && left_value == right_value;
        }
        case SOL_EXPR_BOOL:
            return left->as.bool_value == right->as.bool_value;
        case SOL_EXPR_PATH:
            return strcmp(function->file->module, subject->type_file->module) == 0
                && !is_parameter_name(function, left->as.name)
                && text_equal(left_source, left->as.name, right_source, right->as.name);
        case SOL_EXPR_UNARY:
            return left->as.unary.operator_kind == right->as.unary.operator_kind
                && same(function, subject, left->as.unary.operand, right->as.unary.operand);
        case SOL_EXPR_BINARY:
            return left->as.binary.operator_kind == right->as.binary.operator_kind
                && same(function, subject, left->as.binary.left, right->as.binary.left)
                && same(function, subject, left->as.binary.right, right->as.binary.right);
        case SOL_EXPR_FIELD:
            return text_equal(left_source, left->as.field.name, right_source,
                    right->as.field.name)
                && same(function, subject, left->as.field.base, right->as.field.base);
        default:
            return false;
    }
}

static SolTokenKind mirrored(SolTokenKind kind) {
    switch (kind) {
        case SOL_TOKEN_LESS: return SOL_TOKEN_GREATER;
        case SOL_TOKEN_GREATER: return SOL_TOKEN_LESS;
        case SOL_TOKEN_LESS_EQUAL: return SOL_TOKEN_GREATER_EQUAL;
        case SOL_TOKEN_GREATER_EQUAL: return SOL_TOKEN_LESS_EQUAL;
        default: return kind;
    }
}

static bool is_comparison(SolTokenKind kind) {
    return kind == SOL_TOKEN_LESS || kind == SOL_TOKEN_GREATER || kind == SOL_TOKEN_LESS_EQUAL
        || kind == SOL_TOKEN_GREATER_EQUAL || kind == SOL_TOKEN_EQUAL_EQUAL
        || kind == SOL_TOKEN_BANG_EQUAL;
}

/*
 * `s op c` or `c op s` for the subject s and an Int64 literal c, as `s op c`.
 * With function NULL the subject is the predicate's `self`.
 */
static bool bound(const Function *function, const Subject *subject, SolExprId id,
    SolTokenKind *kind, int64_t *value) {
    const SolIndexFile *file = function != NULL ? function->file : subject->type_file;
    const SolExpr *node = expression(file, id);
    if (node == NULL || node->kind != SOL_EXPR_BINARY
        || !is_comparison(node->as.binary.operator_kind)) return false;
    SolExprId operands[2] = {node->as.binary.left, node->as.binary.right};
    for (int side = 0; side < 2; ++side) {
        bool subject_here = function != NULL ? is_subject(function, subject, operands[side])
            : is_self(subject, operands[side]);
        if (subject_here && literal(file, operands[1 - side], value)) {
            *kind = side == 0 ? node->as.binary.operator_kind
                : mirrored(node->as.binary.operator_kind);
            return true;
        }
    }
    return false;
}

/* Narrows [low, high] by the predicate's Int64 bounds on `self`. */
static void predicate_bounds(const Subject *subject, SolExprId id, int64_t *low,
    int64_t *high) {
    const SolExpr *node = expression(subject->type_file, id);
    if (node == NULL) return;
    if (node->kind == SOL_EXPR_BINARY && node->as.binary.operator_kind == SOL_TOKEN_AMP_AMP) {
        predicate_bounds(subject, node->as.binary.left, low, high);
        predicate_bounds(subject, node->as.binary.right, low, high);
        return;
    }
    SolTokenKind kind;
    int64_t value;
    if (!bound(NULL, subject, id, &kind, &value)) return;
    if ((kind == SOL_TOKEN_GREATER_EQUAL || kind == SOL_TOKEN_EQUAL_EQUAL) && value > *low) {
        *low = value;
    }
    if (kind == SOL_TOKEN_GREATER && value != INT64_MAX && value + 1 > *low) *low = value + 1;
    if ((kind == SOL_TOKEN_LESS_EQUAL || kind == SOL_TOKEN_EQUAL_EQUAL) && value < *high) {
        *high = value;
    }
    if (kind == SOL_TOKEN_LESS && value != INT64_MIN && value - 1 < *high) *high = value - 1;
}

static bool matches_conjunct(const Function *function, const Subject *subject,
    SolExprId condition, SolExprId predicate) {
    const SolExpr *node = expression(subject->type_file, predicate);
    if (node != NULL && node->kind == SOL_EXPR_BINARY
        && node->as.binary.operator_kind == SOL_TOKEN_AMP_AMP) {
        return matches_conjunct(function, subject, condition, node->as.binary.left)
            || matches_conjunct(function, subject, condition, node->as.binary.right);
    }
    return same(function, subject, condition, predicate);
}

static bool representation_is_int64(const Subject *subject) {
    const SolSyntaxTree *tree = &subject->type_file->tree;
    SolTypeId type = subject->type->representation_type;
    return type < tree->type_count && tree->types[type].kind == SOL_SYNTAX_TYPE_PATH
        && text_is(&subject->type_file->source, tree->types[type].name, "Int64");
}

/* Whether every value of the subject's type satisfies the condition. */
static bool implied(const Function *function, const Subject *subject, SolExprId condition) {
    if (matches_conjunct(function, subject, condition, subject->predicate)) return true;
    SolTokenKind kind;
    int64_t value;
    if (!representation_is_int64(subject)
        || !bound(function, subject, condition, &kind, &value)) return false;
    int64_t low = INT64_MIN;
    int64_t high = INT64_MAX;
    predicate_bounds(subject, subject->predicate, &low, &high);
    switch (kind) {
        case SOL_TOKEN_GREATER_EQUAL: return value <= low;
        case SOL_TOKEN_GREATER: return value < low;
        case SOL_TOKEN_LESS_EQUAL: return value >= high;
        case SOL_TOKEN_LESS: return value > high;
        case SOL_TOKEN_EQUAL_EQUAL: return low == value && high == value;
        case SOL_TOKEN_BANG_EQUAL: return value < low || value > high;
        default: return false;
    }
}

/*
 * Whether each `&&` operand of the condition is implied by one subject's
 * type. *named is the type that implied the first operand, or NULL once two
 * operands needed different types.
 */
static bool implied_by_types(const Function *function, const Subject *subjects, size_t count,
    SolExprId condition, const Subject **named, bool *first) {
    const SolExpr *node = expression(function->file, condition);
    if (node == NULL) return false;
    if (node->kind == SOL_EXPR_BINARY && node->as.binary.operator_kind == SOL_TOKEN_AMP_AMP) {
        return implied_by_types(function, subjects, count, node->as.binary.left, named, first)
            && implied_by_types(function, subjects, count, node->as.binary.right, named,
                first);
    }
    for (size_t position = 0; position < count; ++position) {
        if (!implied(function, &subjects[position], condition)) continue;
        if (*first) *named = &subjects[position];
        else if (*named != NULL && (*named)->type != subjects[position].type) *named = NULL;
        *first = false;
        return true;
    }
    return false;
}

static void append_collapsed(SolText *out, const SolSource *source, SolSpan span) {
    bool space = false;
    for (size_t cursor = span.start; cursor < span.end; ++cursor) {
        char byte = source->text[cursor];
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
            space = true;
            continue;
        }
        if (space) sol_text_append(out, " ", 1);
        space = false;
        sol_text_append(out, &byte, 1);
    }
}

void sol_contract_vacuity_append(
    SolText *out,
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration
) {
    const SolSyntaxItem *item = sol_declaration_item(index, declaration);
    if (item->kind != SOL_ITEM_FUNCTION) return;
    Function function = {index, &index->files[declaration->file], item};
    const SolSyntaxTree *tree = &function.file->tree;

    /* `result` first, then each parameter of a refined type. */
    Subject subjects[16];
    size_t count = 0;
    Subject candidate = {.is_result = true};
    if (refined_subject(&function, item->return_type_id, &candidate)) {
        subjects[count++] = candidate;
    }
    for (SolParameterId parameter = item->first_parameter;
         parameter != SOL_AST_NONE && count < 16;
         parameter = tree->parameters[parameter].next) {
        candidate = (Subject){.name = tree->parameters[parameter].name};
        if (refined_subject(&function, tree->parameters[parameter].type_id, &candidate)) {
            subjects[count++] = candidate;
        }
    }

    for (SolContractClauseId clause = item->first_contract; clause != SOL_AST_NONE;
         clause = tree->contract_clauses[clause].next) {
        SolContractClauseKind kind = tree->contract_clauses[clause].kind;
        if (kind != SOL_CONTRACT_REQUIRES && kind != SOL_CONTRACT_ENSURES) continue;
        bool ensures = kind == SOL_CONTRACT_ENSURES;
        for (SolContractConditionId id = tree->contract_clauses[clause].first_condition;
             id != SOL_AST_NONE;
             id = tree->contract_conditions[id].next) {
            const SolContractCondition *condition = &tree->contract_conditions[id];
            const char *reason = NULL;
            const Subject *named = NULL;
            bool first = true;
            if (!mentions_call(&function, condition->span)) {
                reason = ensures ? "it mentions neither result nor a parameter"
                    : "it mentions no parameter";
            } else if (implied_by_types(&function, subjects, count, condition->expression,
                &named, &first)) {
                reason = "";
            }
            if (reason == NULL) continue;
            sol_text_append_string(out, "contracts: says nothing: ");
            sol_declaration_append_path(out, declaration);
            sol_text_append_string(out, ensures ? " ensures " : " requires ");
            append_collapsed(out, &function.file->source, condition->span);
            sol_text_append_string(out, ": ");
            if (*reason != '\0') {
                sol_text_append_string(out, reason);
            } else if (named != NULL) {
                sol_text_append_string(out, "the type ");
                sol_text_append(out, named->type_file->source.text + named->type->name.start,
                    named->type->name.end - named->type->name.start);
                sol_text_append_string(out, " states it");
            } else {
                sol_text_append_string(out, "the types of its operands state it");
            }
            sol_text_append(out, "\n", 1);
        }
    }
}

bool sol_contract_lacks_postcondition(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration
) {
    const SolSyntaxItem *item = sol_declaration_item(index, declaration);
    if (item->kind != SOL_ITEM_FUNCTION || !item->is_public) return false;
    const SolSyntaxTree *tree = &index->files[declaration->file].tree;
    for (SolContractClauseId clause = item->first_contract; clause != SOL_AST_NONE;
         clause = tree->contract_clauses[clause].next) {
        if (tree->contract_clauses[clause].kind == SOL_CONTRACT_ENSURES) return false;
    }
    SolTypeId result = item->return_type_id;
    if (result != SOL_AST_NONE && tree->types[result].kind != SOL_SYNTAX_TYPE_UNIT) return true;
    for (SolParameterId parameter = item->first_parameter;
         parameter != SOL_AST_NONE; parameter = tree->parameters[parameter].next) {
        if (tree->parameters[parameter].access == SOL_ACCESS_EXCLUSIVE) return true;
    }
    return false;
}
