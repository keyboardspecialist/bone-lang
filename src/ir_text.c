#define _POSIX_C_SOURCE 200809L

#include "ir_text.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * The IR as text, for comparing it with the IR compiler/ builds in Bone
 * (compiler/ir_text.bone prints the same form; tests/compiler_ir.py compares
 * them). Nothing here is part of the compiler.
 *
 * What is numbered differently in the two compilers is named instead:
 * - a position is `F:O`, the file of the build (its index, or `p` for the
 *   prelude) and the byte offset in that file;
 * - a definition, callable, local, field, variant, generic parameter or
 *   effect parameter is `name@position` of where it is written (a capture
 *   adds `^` and the position of its lambda; the receiver of a capability
 *   operation is `$self@` the operation's position); an obligation is its
 *   kind and the position of its line;
 * - a type is written out in full;
 * - a cycle is the least key of its callables, and the effects of a row
 *   are in the order of their text.
 * Each record starts at the beginning of a line and its order among the
 * others does not count; what it holds is indented below it. With
 * `with_prelude` false, the records of what the prelude declares are left
 * out.
 */

typedef struct {
    FILE *out;
    const BoneIr *ir;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    size_t prelude_start;
    bool skip_prelude;
    /* The first snapshot of the obligation being written. */
    size_t snapshot_base;
    /* By cycle number: its least key, built on first use. */
    char **cycle_keys;
} Printer;

static void text(Printer *p, const char *string) { fputs(string, p->out); }

static void number(Printer *p, size_t value) { fprintf(p->out, "%zu", value); }

/* The bytes, with those a line or a list could not hold escaped. */
static void escaped(Printer *p, const char *bytes, size_t length) {
    for (size_t index = 0; index < length; ++index) {
        unsigned char byte = (unsigned char)bytes[index];
        if (byte <= 0x20 || byte == 0x7f || byte == '\\' || byte == '"') {
            fprintf(p->out, "\\x%02x", byte);
        } else {
            fputc(byte, p->out);
        }
    }
}

static void name(Printer *p, const char *string) {
    escaped(p, string, string == NULL ? 0 : strlen(string));
}

static void position(Printer *p, size_t offset) {
    const BoneIr *ir = p->ir;
    if (offset >= p->prelude_start) {
        fprintf(p->out, "p:%zu", offset - p->prelude_start);
        return;
    }
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (offset >= ir->files[index].aggregate_start
            && offset <= ir->files[index].aggregate_end) {
            fprintf(p->out, "%zu:%zu", index, offset - ir->files[index].aggregate_start);
            return;
        }
    }
    fprintf(p->out, "?:%zu", offset);
}

static void span(Printer *p, BoneSpan at) {
    position(p, at.start);
    fprintf(p->out, "+%zu", at.end - at.start);
}

static bool in_prelude(const Printer *p, size_t offset) { return offset >= p->prelude_start; }

static void span_name(Printer *p, BoneSpan at) {
    escaped(p, p->ir->source_bytes + at.start, at.end - at.start);
}

static void definition_key(Printer *p, BoneIrDefinitionId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    name(p, p->ir->definitions[id].name);
    text(p, "@");
    position(p, p->ir->definitions[id].span.start);
}

static void callable_key(Printer *p, BoneIrCallableId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    name(p, p->ir->callables[id].name);
    text(p, "@");
    position(p, p->ir->callables[id].span.start);
}

static BoneIrCallableId receiver_of(const Printer *p, BoneIrLocalId local) {
    for (size_t index = 0; index < p->ir->callable_count; ++index) {
        if (p->ir->callables[index].receiver == local) return index;
    }
    return BONE_IR_NONE;
}

static void local_key(Printer *p, BoneIrLocalId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    if (id >= p->hir->local_count) {
        text(p, "$self@");
        BoneIrCallableId callable = receiver_of(p, id);
        if (callable == BONE_IR_NONE) text(p, "?");
        else position(p, p->ir->callables[callable].span.start);
        return;
    }
    const BoneHirLocal *local = &p->hir->locals[id];
    span_name(p, local->name);
    text(p, "@");
    position(p, local->name.start);
    if (local->kind == BONE_LOCAL_CAPTURE) {
        text(p, "^");
        position(p, p->ir->definitions[local->owner].span.start);
    }
}

static void field_key(Printer *p, BoneIrFieldId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    span_name(p, p->syntax->fields[id].name);
    text(p, "@");
    position(p, p->syntax->fields[id].name.start);
}

static void variant_key(Printer *p, BoneIrVariantId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    span_name(p, p->syntax->variants[id].name);
    text(p, "@");
    position(p, p->syntax->variants[id].name.start);
}

static void generic_key(Printer *p, BoneIrGenericParameterId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    span_name(p, p->syntax->type_parameters[id].name);
    text(p, "@");
    position(p, p->syntax->type_parameters[id].name.start);
}

static void effect_parameter_key(Printer *p, BoneIrEffectParameterId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    span_name(p, p->syntax->effect_parameters[id].name);
    text(p, "@");
    position(p, p->syntax->effect_parameters[id].name.start);
}

static const char *clause_kind(BoneContractClauseKind kind) {
    switch (kind) {
        case BONE_CONTRACT_REQUIRES: return "requires";
        case BONE_CONTRACT_ENSURES: return "ensures";
        case BONE_CONTRACT_FAILS: return "fails";
        case BONE_CONTRACT_DECREASES: return "decreases";
    }
    return "?";
}

static void obligation_key(Printer *p, size_t id) {
    const BoneIrObligation *obligation = &p->ir->obligations[id];
    text(p, clause_kind(obligation->kind));
    text(p, "@");
    position(p, obligation->span.start);
}

static const char *access(BoneAccessMode mode) {
    switch (mode) {
        case BONE_ACCESS_OWNED: return "o";
        case BONE_ACCESS_SHARED: return "b";
        case BONE_ACCESS_EXCLUSIVE: return "x";
    }
    return "?";
}

/* An effect as text, in a buffer the caller frees. */
static char *effect_text(Printer *p, const BoneIrEffect *effect);

static void type(Printer *p, BoneIrTypeId id);

static int compare_texts(const void *left, const void *right) {
    return strcmp(*(char *const *)left, *(char *const *)right);
}

/* The effects of a row, in the order of their text. */
static void effects(Printer *p, BoneIrSlice slice) {
    char **texts = calloc(slice.count + 1, sizeof(*texts));
    if (texts == NULL) abort();
    for (size_t index = 0; index < slice.count; ++index) {
        texts[index] = effect_text(p, &p->ir->effects[slice.offset + index]);
    }
    qsort(texts, slice.count, sizeof(*texts), compare_texts);
    text(p, "{");
    for (size_t index = 0; index < slice.count; ++index) {
        if (index != 0) text(p, ",");
        text(p, texts[index]);
        free(texts[index]);
    }
    text(p, "}");
    free(texts);
}

static void type(Printer *p, BoneIrTypeId id) {
    if (id == BONE_IR_NONE) {
        text(p, "-");
        return;
    }
    const BoneIrType *entry = &p->ir->types[id];
    switch (entry->kind) {
        case BONE_IR_TYPE_INT64: text(p, "Int64"); return;
        case BONE_IR_TYPE_BOOL: text(p, "Bool"); return;
        case BONE_IR_TYPE_TEXT: text(p, "Text"); return;
        case BONE_IR_TYPE_UNIT: text(p, "()"); return;
        case BONE_IR_TYPE_NEVER: text(p, "Never"); return;
        case BONE_IR_TYPE_PARAMETER:
            text(p, "'");
            generic_key(p, entry->definition);
            return;
        case BONE_IR_TYPE_SELF:
            text(p, "Self:");
            definition_key(p, entry->definition);
            return;
        case BONE_IR_TYPE_NOMINAL:
        case BONE_IR_TYPE_TUPLE:
            if (entry->kind == BONE_IR_TYPE_NOMINAL) {
                definition_key(p, entry->definition);
                if (entry->argument_count == 0) return;
            }
            text(p, entry->kind == BONE_IR_TYPE_TUPLE ? "(" : "<");
            for (size_t index = 0; index < entry->argument_count; ++index) {
                if (index != 0) text(p, ",");
                type(p, p->ir->type_ids[entry->argument_offset + index]);
            }
            text(p, entry->kind == BONE_IR_TYPE_TUPLE ? ")" : ">");
            return;
        case BONE_IR_TYPE_FUNCTION:
            text(p, "fn:");
            definition_key(p, entry->definition);
            text(p, "(");
            for (size_t index = 0; index < entry->parameter_count; ++index) {
                if (index != 0) text(p, ",");
                text(p, access(p->ir->accesses[entry->parameter_access_offset + index]));
                text(p, ":");
                type(p, p->ir->type_ids[entry->parameter_offset + index]);
            }
            text(p, ")->");
            type(p, entry->result);
            effects(p, entry->effects);
            text(p, "|");
            effect_parameter_key(p, entry->effect_parameter);
            return;
    }
}

static char *effect_text(Printer *p, const BoneIrEffect *effect) {
    char *buffer = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&buffer, &length);
    if (out == NULL) abort();
    FILE *saved = p->out;
    p->out = out;
    name(p, effect->name);
    if (effect->error_type != BONE_IR_NONE) {
        text(p, "<");
        type(p, effect->error_type);
        text(p, ">");
    } else if (effect->authority_kind == BONE_IR_AUTHORITY_LOCAL) {
        text(p, "<");
        local_key(p, effect->authority);
        text(p, ">");
    } else if (effect->authority_kind == BONE_IR_AUTHORITY_SELF) {
        text(p, "<self>");
    }
    p->out = saved;
    fclose(out);
    return buffer;
}

static void locals(Printer *p, const BoneIrLocalId *ids, BoneIrSlice slice) {
    text(p, "[");
    for (size_t index = 0; index < slice.count; ++index) {
        if (index != 0) text(p, ",");
        local_key(p, ids[slice.offset + index]);
    }
    text(p, "]");
}

static void indent(Printer *p, size_t depth) {
    for (size_t index = 0; index < depth; ++index) text(p, "  ");
}

static const char *operator_text(BoneTokenKind kind) {
    switch (kind) {
        case BONE_TOKEN_EOF: return "-";
        case BONE_TOKEN_LESS: return "<";
        case BONE_TOKEN_GREATER: return ">";
        case BONE_TOKEN_LESS_EQUAL: return "<=";
        case BONE_TOKEN_GREATER_EQUAL: return ">=";
        case BONE_TOKEN_EQUAL: return "=";
        case BONE_TOKEN_EQUAL_EQUAL: return "==";
        case BONE_TOKEN_BANG: return "!";
        case BONE_TOKEN_BANG_EQUAL: return "!=";
        case BONE_TOKEN_PLUS: return "+";
        case BONE_TOKEN_MINUS: return "-";
        case BONE_TOKEN_STAR: return "*";
        case BONE_TOKEN_SLASH: return "/";
        case BONE_TOKEN_PERCENT: return "%";
        case BONE_TOKEN_PLUS_EQUAL: return "+=";
        case BONE_TOKEN_MINUS_EQUAL: return "-=";
        case BONE_TOKEN_STAR_EQUAL: return "*=";
        case BONE_TOKEN_SLASH_EQUAL: return "/=";
        case BONE_TOKEN_PERCENT_EQUAL: return "%=";
        case BONE_TOKEN_AMP_AMP: return "&&";
        case BONE_TOKEN_PIPE_PIPE: return "||";
        default: return "?";
    }
}

static void expression(Printer *p, const char *label, BoneIrExpressionId id, size_t depth);
static void pattern(Printer *p, const char *label, BoneIrPatternId id, size_t depth);
static void statement(Printer *p, BoneIrStatementId id, size_t depth);

static void arms(Printer *p, BoneIrSlice slice, size_t depth) {
    for (size_t index = 0; index < slice.count; ++index) {
        const BoneIrArm *arm = &p->ir->arms[p->ir->arm_ids[slice.offset + index]];
        indent(p, depth);
        text(p, "arm ");
        span(p, arm->span);
        text(p, " bindings=");
        locals(p, p->ir->roots, arm->bindings);
        text(p, " cleanup=");
        locals(p, p->ir->cleanup_locals, arm->cleanup);
        text(p, "\n");
        pattern(p, "pattern", arm->pattern, depth + 1);
        expression(p, "guard", arm->guard, depth + 1);
        expression(p, "body", arm->body, depth + 1);
    }
}

/* Operands whose formal is a field are named by it. */
static void operands(Printer *p, BoneIrSlice slice, bool fields, size_t depth) {
    for (size_t index = 0; index < slice.count; ++index) {
        const BoneIrOperand *operand = &p->ir->operands[slice.offset + index];
        char label[64];
        snprintf(label, sizeof(label), "operand:%s:", access(operand->access));
        indent(p, depth);
        text(p, label);
        if (fields) field_key(p, operand->formal);
        else number(p, operand->formal);
        text(p, "\n");
        expression(p, "value", operand->value, depth + 1);
    }
}

static void place(Printer *p, BoneIrPlaceId id, size_t depth) {
    const BoneIrPlace *entry = &p->ir->places[id];
    indent(p, depth);
    text(p, "place ");
    if (entry->root_kind == BONE_IR_PLACE_ROOT_LOCAL) {
        text(p, "local=");
        local_key(p, entry->local);
    } else {
        text(p, "temporary");
    }
    text(p, " type=");
    type(p, entry->type);
    text(p, " root=");
    span(p, entry->root_span);
    text(p, "\n");
    if (entry->root_kind == BONE_IR_PLACE_ROOT_TEMPORARY) {
        expression(p, "temporary", entry->temporary, depth + 1);
    }
    for (size_t index = 0; index < entry->projections.count; ++index) {
        const BoneIrProjection *projection
            = &p->ir->projections[entry->projections.offset + index];
        indent(p, depth + 1);
        static const char *const kinds[] = {"field", "element", "index", "value"};
        text(p, "projection ");
        text(p, kinds[projection->kind]);
        text(p, " ");
        span(p, projection->span);
        text(p, " type=");
        type(p, projection->type);
        if (projection->kind == BONE_IR_PROJECTION_FIELD) {
            text(p, " field=");
            field_key(p, projection->field);
        } else if (projection->kind == BONE_IR_PROJECTION_TUPLE_FIELD) {
            text(p, " ordinal=");
            number(p, projection->ordinal);
        }
        text(p, "\n");
        if (projection->kind == BONE_IR_PROJECTION_INDEX) {
            expression(p, "index", projection->index, depth + 2);
        }
    }
}

static void evidence(Printer *p, BoneIrSlice slice, size_t depth) {
    for (size_t index = 0; index < slice.count; ++index) {
        const BoneIrDispatchEvidence *entry = &p->ir->evidence[slice.offset + index];
        indent(p, depth);
        text(p, "evidence trait=");
        definition_key(p, entry->trait);
        text(p, " requirement=");
        callable_key(p, entry->requirement);
        text(p, " implementation=");
        definition_key(p, entry->implementation);
        text(p, " method=");
        callable_key(p, entry->method);
        text(p, " type=");
        type(p, entry->type);
        text(p, " binding=");
        generic_key(p, entry->binding);
        text(p, " parameter=");
        generic_key(p, entry->parameter);
        text(p, entry->forwarded ? " forwarded" : "");
        text(p, "\n");
    }
}

static void expression(Printer *p, const char *label, BoneIrExpressionId id, size_t depth) {
    if (id == BONE_IR_NONE) return;
    const BoneIr *ir = p->ir;
    const BoneIrExpression *entry = &ir->expressions[id];
    static const char *const kinds[] = {
        "integer", "text", "bool", "unit", "place", "definition", "refinement_self",
        "unary", "binary", "call", "record", "tuple", "variant", "if", "match", "block",
        "try", "result", "old", "head", "operation", "collection", "iteration", "lambda",
    };
    indent(p, depth);
    text(p, label);
    text(p, "=");
    text(p, kinds[entry->kind]);
    text(p, " ");
    span(p, entry->span);
    text(p, " ");
    type(p, entry->type);
    if (entry->capability_roots.count != 0) {
        text(p, " capabilities=");
        locals(p, ir->roots, entry->capability_roots);
    }
    if (entry->operation_roots.count != 0) {
        text(p, " operations=");
        locals(p, ir->roots, entry->operation_roots);
    }
    switch (entry->kind) {
        case BONE_IR_EXPR_INTEGER:
            fprintf(p->out, " %lld\n", (long long)entry->as.integer);
            return;
        case BONE_IR_EXPR_STRING:
            text(p, " \"");
            escaped(p, entry->as.string.bytes, entry->as.string.length);
            text(p, "\"\n");
            return;
        case BONE_IR_EXPR_BOOL:
            text(p, entry->as.boolean ? " true\n" : " false\n");
            return;
        case BONE_IR_EXPR_PLACE:
            text(p, "\n");
            place(p, entry->as.place, depth + 1);
            return;
        case BONE_IR_EXPR_DEFINITION:
        case BONE_IR_EXPR_REFINEMENT_SELF:
            text(p, " ");
            definition_key(p, entry->as.definition);
            text(p, "\n");
            return;
        case BONE_IR_EXPR_UNARY:
            text(p, " ");
            text(p, operator_text(entry->as.unary.operator_kind));
            text(p, "\n");
            expression(p, "operand", entry->as.unary.operand, depth + 1);
            return;
        case BONE_IR_EXPR_BINARY:
            text(p, " ");
            text(p, operator_text(entry->as.binary.operator_kind));
            text(p, "\n");
            expression(p, "left", entry->as.binary.left, depth + 1);
            expression(p, "right", entry->as.binary.right, depth + 1);
            return;
        case BONE_IR_EXPR_CALL: {
            static const char *const calls[] = {
                "function", "callback", "capability", "method", "enum", "distinct",
            };
            text(p, " ");
            text(p, calls[entry->as.call.kind]);
            text(p, " callable=");
            callable_key(p, entry->as.call.callable);
            text(p, " receiver=");
            text(p, access(entry->as.call.receiver_access));
            text(p, " variant=");
            variant_key(p, entry->as.call.variant);
            text(p, " definition=");
            definition_key(p, entry->as.call.definition);
            text(p, " arguments=[");
            for (size_t index = 0; index < entry->as.call.type_arguments.count; ++index) {
                if (index != 0) text(p, ",");
                type(p, ir->type_ids[entry->as.call.type_arguments.offset + index]);
            }
            text(p, "] effects=");
            effects(p, entry->as.call.effects);
            text(p, "|");
            effect_parameter_key(p, entry->as.call.effect_parameter);
            text(p, "\n");
            evidence(p, entry->as.call.evidence, depth + 1);
            expression(p, "callee", entry->as.call.callee, depth + 1);
            expression(p, "receiver", entry->as.call.receiver, depth + 1);
            operands(p, entry->as.call.operands,
                entry->as.call.kind == BONE_IR_CALL_ENUM_CONSTRUCTOR, depth + 1);
            return;
        }
        case BONE_IR_EXPR_RECORD: {
            text(p, " ");
            definition_key(p, entry->as.record.definition);
            text(p, " wrapper=");
            definition_key(p, entry->as.record.wrapper);
            text(p, "\n");
            expression(p, "base", entry->as.record.base, depth + 1);
            bool fields = ir->definitions[entry->as.record.definition].kind
                != BONE_IR_DEFINITION_CAPABILITY;
            operands(p, entry->as.record.fields, fields, depth + 1);
            return;
        }
        case BONE_IR_EXPR_TUPLE:
            text(p, "\n");
            operands(p, entry->as.tuple.operands, false, depth + 1);
            return;
        case BONE_IR_EXPR_COLLECTION:
            text(p, entry->as.collection.is_map ? " map\n" : " list\n");
            operands(p, entry->as.collection.operands, false, depth + 1);
            return;
        case BONE_IR_EXPR_VARIANT:
            text(p, " ");
            variant_key(p, entry->as.variant.variant);
            text(p, "\n");
            return;
        case BONE_IR_EXPR_IF:
            text(p, " cleanup=");
            locals(p, ir->cleanup_locals, entry->as.if_expr.cleanup);
            text(p, "\n");
            expression(p, "condition", entry->as.if_expr.condition, depth + 1);
            expression(p, "then", entry->as.if_expr.then_branch, depth + 1);
            expression(p, "else", entry->as.if_expr.else_branch, depth + 1);
            return;
        case BONE_IR_EXPR_MATCH:
            text(p, entry->as.match_expr.test ? " test\n" : "\n");
            expression(p, "scrutinee", entry->as.match_expr.scrutinee, depth + 1);
            arms(p, entry->as.match_expr.arms, depth + 1);
            return;
        case BONE_IR_EXPR_BLOCK:
            text(p, " cleanup=");
            locals(p, ir->cleanup_locals, entry->as.block.cleanup);
            text(p, "\n");
            for (size_t index = 0; index < entry->as.block.statements.count; ++index) {
                statement(p, ir->statement_ids[entry->as.block.statements.offset + index],
                    depth + 1);
            }
            return;
        case BONE_IR_EXPR_TRY: {
            text(p, " success=");
            size_t success = SIZE_MAX;
            for (size_t index = 0; index < entry->as.try_expr.arms.count; ++index) {
                if (ir->arm_ids[entry->as.try_expr.arms.offset + index]
                    == entry->as.try_expr.success) success = index;
            }
            if (success == SIZE_MAX) text(p, "-");
            else number(p, success);
            text(p, "\n");
            expression(p, "call", entry->as.try_expr.call, depth + 1);
            arms(p, entry->as.try_expr.arms, depth + 1);
            return;
        }
        case BONE_IR_EXPR_SNAPSHOT_READ:
            text(p, " ");
            number(p, entry->as.snapshot - p->snapshot_base);
            text(p, "\n");
            return;
        case BONE_IR_EXPR_BOUND_OPERATION:
            text(p, " ");
            callable_key(p, entry->as.operation.callable);
            text(p, "\n");
            expression(p, "receiver", entry->as.operation.receiver, depth + 1);
            return;
        case BONE_IR_EXPR_ITERATION: {
            static const char *const iterations[] = {"for", "all", "any", "count", "sum"};
            text(p, " ");
            text(p, iterations[entry->as.iteration.kind]);
            text(p, " bindings=");
            locals(p, ir->roots, entry->as.iteration.bindings);
            text(p, " cleanup=");
            locals(p, ir->cleanup_locals, entry->as.iteration.cleanup);
            text(p, "\n");
            expression(p, "source", entry->as.iteration.source, depth + 1);
            expression(p, "end", entry->as.iteration.range_end, depth + 1);
            pattern(p, "pattern", entry->as.iteration.pattern, depth + 1);
            expression(p, "body", entry->as.iteration.body, depth + 1);
            return;
        }
        case BONE_IR_EXPR_LAMBDA:
            text(p, " ");
            callable_key(p, entry->as.lambda.callable);
            text(p, " captures=");
            locals(p, ir->roots, entry->as.lambda.captures);
            text(p, "\n");
            return;
        default:
            text(p, "\n");
            return;
    }
}

static void pattern(Printer *p, const char *label, BoneIrPatternId id, size_t depth) {
    if (id == BONE_IR_NONE) return;
    const BoneIrPattern *entry = &p->ir->patterns[id];
    static const char *const kinds[] = {
        "wildcard", "bool", "binding", "variant", "record", "tuple", "integer", "text",
        "or", "range",
    };
    indent(p, depth);
    text(p, label);
    text(p, "=");
    text(p, kinds[entry->kind]);
    text(p, " ");
    span(p, entry->span);
    text(p, " ");
    type(p, entry->type);
    switch (entry->kind) {
        case BONE_IR_PATTERN_BOOL: text(p, entry->boolean ? " true" : " false"); break;
        case BONE_IR_PATTERN_INTEGER: fprintf(p->out, " %lld", (long long)entry->integer); break;
        case BONE_IR_PATTERN_TEXT:
            text(p, " \"");
            escaped(p, entry->text.bytes, entry->text.length);
            text(p, "\"");
            break;
        case BONE_IR_PATTERN_VARIANT:
            text(p, " ");
            variant_key(p, entry->variant);
            break;
        case BONE_IR_PATTERN_RECORD:
            text(p, " ");
            definition_key(p, entry->definition);
            break;
        case BONE_IR_PATTERN_BINDING:
            text(p, " ");
            local_key(p, entry->binding);
            text(p, " slot=");
            number(p, entry->slot);
            break;
        default: break;
    }
    text(p, "\n");
    for (size_t index = 0; index < entry->children.count; ++index) {
        const BoneIrPatternChild *child
            = &p->ir->pattern_children[entry->children.offset + index];
        indent(p, depth + 1);
        text(p, "child");
        if (child->field != BONE_IR_NONE) {
            text(p, " field=");
            field_key(p, child->field);
        }
        if (child->ordinal != BONE_IR_NONE) {
            text(p, " ordinal=");
            number(p, child->ordinal);
        }
        text(p, "\n");
        pattern(p, "pattern", child->pattern, depth + 2);
    }
}

static void statement(Printer *p, BoneIrStatementId id, size_t depth) {
    const BoneIr *ir = p->ir;
    const BoneIrStatement *entry = &ir->statements[id];
    static const char *const kinds[] = {
        "let", "assign", "return", "expression", "loop", "while", "break", "continue",
        "panic", "unreachable", "require", "fail", "for",
    };
    indent(p, depth);
    text(p, "statement=");
    text(p, kinds[entry->kind]);
    text(p, " ");
    span(p, entry->span);
    if (entry->kind == BONE_IR_STATEMENT_LET) {
        text(p, " local=");
        local_key(p, entry->local);
        text(p, " bindings=");
        locals(p, ir->roots, entry->bindings);
    }
    if (entry->kind == BONE_IR_STATEMENT_ASSIGNMENT) {
        text(p, " ");
        text(p, operator_text(entry->operator_kind));
    }
    if (entry->kind == BONE_IR_STATEMENT_WHILE) {
        text(p, " cleanup=");
        locals(p, ir->cleanup_locals, entry->cleanup);
    }
    text(p, "\n");
    expression(p, "target", entry->target, depth + 1);
    expression(p, "condition", entry->condition, depth + 1);
    pattern(p, "pattern", entry->pattern, depth + 1);
    expression(p, "value", entry->expression, depth + 1);
    expression(p, "else", entry->else_block, depth + 1);
    static const char *const loops[] = {
        "invariant_entry", "invariant_preserved", "measure_nonnegative", "measure_decreases",
    };
    for (size_t index = 0; index < entry->loop_obligations.count; ++index) {
        const BoneIrLoopObligation *obligation
            = &ir->loop_obligations[entry->loop_obligations.offset + index];
        indent(p, depth + 1);
        text(p, "loop_obligation ");
        text(p, loops[obligation->kind]);
        text(p, " ");
        span(p, obligation->span);
        text(p, " callable=");
        callable_key(p, obligation->callable);
        text(p, " type=");
        type(p, obligation->expression_type);
        text(p, "\n");
        expression(p, "expression", obligation->expression, depth + 2);
    }
}

static void definitions(Printer *p) {
    const BoneIr *ir = p->ir;
    static const char *const kinds[] = {
        "record", "enum", "distinct", "refined", "capability", "function", "trait",
        "implementation", "test",
    };
    static const char *const intrinsics[] = {
        "-", "list", "map", "bytes", "text.length", "int.to_text", "int.bit_and",
        "int.bit_or", "int.bit_xor", "int.bit_not", "int.shift_left", "int.shift_right",
        "int.shift_right_logical", "text.to_int", "text.byte_length", "text.is_boundary",
        "text.slice", "text.find_from", "text.matches_at", "text.to_bytes", "bytes.length",
        "bytes.slice", "bytes.find_from", "bytes.to_text", "list.length", "map.length",
        "map.get", "map.remove",
    };
    for (size_t id = 0; id < ir->definition_count; ++id) {
        const BoneIrDefinition *entry = &ir->definitions[id];
        if (p->skip_prelude && in_prelude(p, entry->span.start)) continue;
        text(p, "definition ");
        definition_key(p, id);
        text(p, " ");
        text(p, kinds[entry->kind]);
        text(p, " ");
        span(p, entry->span);
        text(p, " callable=");
        callable_key(p, entry->callable);
        text(p, " declared=");
        type(p, entry->declared_type);
        text(p, " representation=");
        type(p, entry->representation);
        text(p, " trait=");
        definition_key(p, entry->implementation_trait);
        text(p, " target=");
        type(p, entry->implementation_target);
        text(p, " fields=[");
        for (size_t index = 0; index < entry->fields.count; ++index) {
            if (index != 0) text(p, ",");
            field_key(p, entry->fields.offset + index);
        }
        text(p, "] variants=[");
        for (size_t index = 0; index < entry->variants.count; ++index) {
            if (index != 0) text(p, ",");
            variant_key(p, entry->variants.offset + index);
        }
        text(p, "] members=[");
        for (size_t index = 0; index < entry->members.count; ++index) {
            if (index != 0) text(p, ",");
            callable_key(p, ir->members[entry->members.offset + index].callable);
        }
        text(p, "] generics=[");
        for (size_t index = 0; index < entry->generic_parameters.count; ++index) {
            if (index != 0) text(p, ",");
            generic_key(p, entry->generic_parameters.offset + index);
        }
        text(p, "] effect_parameters=[");
        for (size_t index = 0; index < entry->effect_parameters.count; ++index) {
            if (index != 0) text(p, ",");
            effect_parameter_key(p, entry->effect_parameters.offset + index);
        }
        text(p, "] source=");
        local_key(p, entry->capability_source);
        text(p, entry->is_entrypoint ? " entry" : "");
        text(p, entry->in_dependency ? " dependency" : "");
        text(p, " intrinsic=");
        text(p, intrinsics[entry->intrinsic]);
        text(p, "\n");
    }
}

typedef void (*KeyWriter)(Printer *p, size_t id);

/* A key as text, in a buffer the caller frees. */
static char *key_text(Printer *p, KeyWriter writer, size_t id) {
    char *buffer = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&buffer, &length);
    if (out == NULL) abort();
    FILE *saved = p->out;
    p->out = out;
    writer(p, id);
    p->out = saved;
    fclose(out);
    return buffer;
}

static void callable_writer(Printer *p, size_t id) { callable_key(p, id); }
static void local_writer(Printer *p, size_t id) { local_key(p, id); }

/* The keys, sorted, as a list. */
static void sorted_keys(Printer *p, KeyWriter writer, const size_t *ids, size_t count) {
    char **texts = calloc(count + 1, sizeof(*texts));
    if (texts == NULL) abort();
    for (size_t index = 0; index < count; ++index) texts[index] = key_text(p, writer, ids[index]);
    qsort(texts, count, sizeof(*texts), compare_texts);
    text(p, "[");
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) text(p, ",");
        text(p, texts[index]);
        free(texts[index]);
    }
    text(p, "]");
    free(texts);
}

/* A cycle by the least key of its callables. */
static void cycle(Printer *p, size_t number) {
    if (number == 0) {
        text(p, "0");
        return;
    }
    const BoneIr *ir = p->ir;
    char *least = NULL;
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (ir->callables[index].cycle != number) continue;
        char *key = key_text(p, callable_writer, index);
        if (least == NULL || strcmp(key, least) < 0) {
            free(least);
            least = key;
        } else {
            free(key);
        }
    }
    text(p, least == NULL ? "?" : least);
    free(least);
}

static void callables(Printer *p) {
    const BoneIr *ir = p->ir;
    static const char *const kinds[] = {
        "function", "capability", "requirement", "method", "test", "lambda",
    };
    static const char *const authorities[] = {"none", "local", "self"};
    size_t *written = calloc(ir->local_count + 1, sizeof(*written));
    if (written == NULL) abort();
    for (size_t id = 0; id < ir->callable_count; ++id) {
        const BoneIrCallable *entry = &ir->callables[id];
        if (p->skip_prelude && in_prelude(p, entry->span.start)) continue;
        text(p, "callable ");
        callable_key(p, id);
        text(p, " ");
        text(p, kinds[entry->kind]);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " parameters=");
        locals(p, ir->roots, entry->parameters);
        text(p, " receiver=");
        local_key(p, entry->receiver);
        text(p, ":");
        text(p, access(entry->receiver_access));
        text(p, " result=");
        type(p, entry->result);
        text(p, " effects=");
        effects(p, entry->effects);
        text(p, "|");
        effect_parameter_key(p, entry->effect_parameter);
        text(p, " generics=[");
        for (size_t index = 0; index < entry->generic_parameters.count; ++index) {
            if (index != 0) text(p, ",");
            generic_key(p, entry->generic_parameters.offset + index);
        }
        text(p, "] effect_parameters=[");
        for (size_t index = 0; index < entry->effect_parameters.count; ++index) {
            if (index != 0) text(p, ",");
            effect_parameter_key(p, entry->effect_parameters.offset + index);
        }
        text(p, "] source=");
        local_key(p, entry->capability_source);
        text(p, " authority=");
        text(p, authorities[entry->result_authority_kind]);
        text(p, ":");
        local_key(p, entry->result_authority);
        text(p, " requirement=");
        callable_key(p, entry->requirement);
        text(p, " contracts=[");
        for (size_t index = 0; index < entry->contracts.count; ++index) {
            if (index != 0) text(p, ",");
            obligation_key(p, ir->obligation_ids[entry->contracts.offset + index]);
        }
        text(p, "] lambda_owner=");
        callable_key(p, entry->lambda_owner);
        text(p, " captures=");
        locals(p, ir->roots, entry->captures);
        text(p, " cycle=");
        cycle(p, entry->cycle);
        text(p, " predecessors=");
        sorted_keys(p, callable_writer, ir->lambda_predecessors + entry->lambda_predecessors.offset,
            entry->lambda_predecessors.count);
        text(p, entry->lambda_reenters ? " reenters" : "");
        if (entry->body != BONE_IR_NONE) {
            size_t count = 0;
            for (size_t local = 0; local < ir->local_count; ++local) {
                if ((ir->locals[local].owner == entry->owner || local == entry->receiver)
                    && bone_ir_expression_assigns(ir, entry->body, local, NULL)) {
                    written[count++] = local;
                }
            }
            text(p, " writes=");
            sorted_keys(p, local_writer, written, count);
        }
        text(p, "\n");
        expression(p, "body", entry->body, 1);
    }
    free(written);
}

static void tables(Printer *p) {
    const BoneIr *ir = p->ir;
    static const char *const kinds[] = {"parameter", "binding", "pattern", "capture"};
    for (size_t id = 0; id < ir->local_count; ++id) {
        const BoneIrLocal *entry = &ir->locals[id];
        if (p->skip_prelude && in_prelude(p, ir->definitions[entry->owner].span.start)) continue;
        text(p, "local ");
        local_key(p, id);
        text(p, " ");
        text(p, kinds[entry->kind]);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " name=");
        name(p, entry->name);
        text(p, " type=");
        type(p, entry->type);
        text(p, " access=");
        text(p, access(entry->access));
        text(p, entry->mutable ? " mutable" : "");
        text(p, " capabilities=");
        locals(p, ir->roots, entry->capability_roots);
        text(p, " operations=");
        locals(p, ir->roots, entry->operation_roots);
        text(p, "\n");
    }
    for (size_t id = 0; id < ir->field_count; ++id) {
        const BoneIrField *entry = &ir->fields[id];
        if (p->skip_prelude && in_prelude(p, p->syntax->fields[id].name.start)) continue;
        text(p, "field ");
        field_key(p, id);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " name=");
        name(p, entry->name);
        text(p, " type=");
        type(p, entry->type);
        text(p, "\n");
    }
    for (size_t id = 0; id < ir->variant_count; ++id) {
        const BoneIrVariant *entry = &ir->variants[id];
        if (p->skip_prelude && in_prelude(p, p->syntax->variants[id].name.start)) continue;
        text(p, "variant ");
        variant_key(p, id);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " name=");
        name(p, entry->name);
        text(p, " fields=[");
        for (size_t index = 0; index < entry->fields.count; ++index) {
            if (index != 0) text(p, ",");
            field_key(p, entry->fields.offset + index);
        }
        text(p, "]\n");
    }
    for (size_t id = 0; id < ir->generic_parameter_count; ++id) {
        const BoneIrGenericParameter *entry = &ir->generic_parameters[id];
        if (p->skip_prelude && in_prelude(p, p->syntax->type_parameters[id].name.start)) continue;
        text(p, "generic ");
        generic_key(p, id);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " name=");
        name(p, entry->name);
        text(p, " ordinal=");
        number(p, entry->ordinal);
        text(p, " bound=");
        definition_key(p, entry->trait_bound);
        text(p, "\n");
    }
    for (size_t id = 0; id < ir->effect_parameter_count; ++id) {
        const BoneIrEffectParameter *entry = &ir->effect_parameters[id];
        if (p->skip_prelude && in_prelude(p, p->syntax->effect_parameters[id].name.start)) {
            continue;
        }
        text(p, "effect_parameter ");
        effect_parameter_key(p, id);
        text(p, " owner=");
        definition_key(p, entry->owner);
        text(p, " name=");
        name(p, entry->name);
        text(p, " ordinal=");
        number(p, entry->ordinal);
        text(p, "\n");
    }
}

static void obligations(Printer *p) {
    const BoneIr *ir = p->ir;
    static const char *const owners[] = {"item", "capability", "type", "method"};
    for (size_t id = 0; id < ir->obligation_count; ++id) {
        const BoneIrObligation *entry = &ir->obligations[id];
        if (p->skip_prelude && in_prelude(p, entry->span.start)) continue;
        text(p, "obligation ");
        obligation_key(p, id);
        text(p, " ");
        span(p, entry->span);
        text(p, " owner=");
        text(p, owners[entry->owner_kind]);
        text(p, ":");
        if (entry->owner_kind == BONE_CONTRACT_OWNER_ITEM
            || entry->owner_kind == BONE_CONTRACT_OWNER_TYPE) {
            definition_key(p, entry->owner);
        } else {
            callable_key(p, entry->owner);
        }
        text(p, " result=");
        if (entry->result_available) type(p, entry->result_type);
        else text(p, "-");
        text(p, "\n");
        p->snapshot_base = entry->snapshots.offset;
        expression(p, "predicate", entry->predicate, 1);
        pattern(p, "pattern", entry->pattern, 1);
        expression(p, "error", entry->error, 1);
        for (size_t index = 0; index < entry->snapshots.count; ++index) {
            const BoneIrSnapshot *snapshot = &ir->snapshots[entry->snapshots.offset + index];
            text(p, "  snapshot ");
            number(p, index);
            text(p, " type=");
            type(p, snapshot->type);
            text(p, "\n");
            expression(p, "operand", snapshot->operand, 2);
        }
    }
}

bool bone_ir_text_render(FILE *out, const BoneIr *ir, const BoneSyntaxTree *syntax,
    const BoneHirModule *hir, bool with_prelude) {
    Printer p = {
        .out = out,
        .ir = ir,
        .syntax = syntax,
        .hir = hir,
        .prelude_start = bone_ir_prelude_start(ir),
        .skip_prelude = !with_prelude,
    };
    fputs("ir ", out);
    name(&p, ir->source_path);
    fprintf(out, " %zu %zu\n", ir->source_length, ir->prelude_definition_count);
    for (size_t index = 0; index < ir->file_count; ++index) {
        fprintf(out, "file %zu ", index);
        name(&p, ir->files[index].path);
        fprintf(out, " %zu %zu\n", ir->files[index].aggregate_start,
            ir->files[index].aggregate_end);
    }
    definitions(&p);
    callables(&p);
    tables(&p);
    obligations(&p);
    return ferror(out) == 0;
}
