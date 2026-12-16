#include "bone/diagnostic.h"
#include "bone/lexer.h"
#include "bone/parser.h"
#include "bone/source.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

static bool span_text_equal(const BoneSource *source, BoneSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static void check_ast_links(const BoneSyntaxTree *tree) {
    for (size_t index = 0; index < tree->item_count; ++index) {
        CHECK(tree->items[index].body == BONE_AST_NONE
            || tree->items[index].body < tree->expression_count);
        CHECK(tree->items[index].first_parameter == BONE_AST_NONE
            || tree->items[index].first_parameter < tree->parameter_count);
        CHECK(tree->items[index].return_type_id == BONE_AST_NONE
            || tree->items[index].return_type_id < tree->type_count);
        CHECK(tree->items[index].representation_type == BONE_AST_NONE
            || tree->items[index].representation_type < tree->type_count);
        CHECK(tree->items[index].first_field == BONE_AST_NONE
            || tree->items[index].first_field < tree->field_count);
        CHECK(tree->items[index].first_variant == BONE_AST_NONE
            || tree->items[index].first_variant < tree->variant_count);
        CHECK(tree->items[index].first_member == BONE_AST_NONE
            || tree->items[index].first_member < tree->capability_member_count);
        CHECK(tree->items[index].capability_source == BONE_AST_NONE
            || tree->items[index].capability_source < tree->parameter_count);
        CHECK(tree->items[index].first_contract == BONE_AST_NONE
            || tree->items[index].first_contract < tree->contract_clause_count);
        CHECK(tree->items[index].first_type_parameter == BONE_AST_NONE
            || tree->items[index].first_type_parameter < tree->type_parameter_count);
    }
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const BoneExpr *expression = &tree->expressions[index];
        switch (expression->kind) {
            case BONE_EXPR_UNARY:
                CHECK(expression->as.unary.operand < tree->expression_count);
                break;
            case BONE_EXPR_BINARY:
                CHECK(expression->as.binary.left < tree->expression_count);
                CHECK(expression->as.binary.right < tree->expression_count);
                break;
            case BONE_EXPR_CALL:
                CHECK(expression->as.call.callee < tree->expression_count);
                CHECK(expression->as.call.first_argument == BONE_AST_NONE
                    || expression->as.call.first_argument < tree->argument_count);
                break;
            case BONE_EXPR_TYPE_APPLICATION:
                CHECK(expression->as.type_application.base < tree->expression_count);
                CHECK(expression->as.type_application.first_argument
                    < tree->type_argument_count);
                break;
            case BONE_EXPR_FIELD:
                CHECK(expression->as.field.base < tree->expression_count);
                break;
            case BONE_EXPR_TUPLE:
                CHECK(expression->as.tuple.first_element < tree->argument_count);
                break;
            case BONE_EXPR_RECORD:
                CHECK(expression->as.record.type < tree->expression_count);
                CHECK(expression->as.record.first_field == BONE_AST_NONE
                    || expression->as.record.first_field < tree->argument_count);
                break;
            case BONE_EXPR_IF:
                CHECK(expression->as.if_expr.condition < tree->expression_count);
                CHECK(expression->as.if_expr.then_branch < tree->expression_count);
                CHECK(expression->as.if_expr.else_branch < tree->expression_count);
                break;
            case BONE_EXPR_MATCH:
                CHECK(expression->as.match_expr.scrutinee < tree->expression_count);
                CHECK(expression->as.match_expr.first_arm == BONE_AST_NONE
                    || expression->as.match_expr.first_arm < tree->match_arm_count);
                break;
            case BONE_EXPR_BLOCK:
                CHECK(expression->as.block.first_statement == BONE_AST_NONE
                    || expression->as.block.first_statement < tree->statement_count);
                break;
            case BONE_EXPR_TRY:
                CHECK(expression->as.try_expr.call < tree->expression_count);
                CHECK(expression->as.try_expr.first_arm == BONE_AST_NONE
                    || expression->as.try_expr.first_arm < tree->match_arm_count);
                /* Arms belong to a recover block (which a rejected program
                   may have left empty). */
                CHECK(expression->as.try_expr.has_recover
                    || expression->as.try_expr.first_arm == BONE_AST_NONE);
                break;
            case BONE_EXPR_OLD:
                CHECK(expression->as.old_expression < tree->expression_count);
                break;
            default:
                break;
        }
    }
    for (size_t index = 0; index < tree->argument_count; ++index) {
        CHECK(tree->arguments[index].value < tree->expression_count);
        CHECK(tree->arguments[index].next == BONE_AST_NONE
            || tree->arguments[index].next < tree->argument_count);
    }
    for (size_t index = 0; index < tree->statement_count; ++index) {
        const BoneStatement *statement = &tree->statements[index];
        CHECK(statement->next == BONE_AST_NONE || statement->next < tree->statement_count);
        if (statement->kind == BONE_STATEMENT_LET
            || statement->kind == BONE_STATEMENT_VAR) {
            CHECK(statement->as.let_statement.value == BONE_AST_NONE
                || statement->as.let_statement.value < tree->expression_count);
            CHECK(statement->as.let_statement.type_id == BONE_AST_NONE
                || statement->as.let_statement.type_id < tree->type_count);
        } else if (statement->kind == BONE_STATEMENT_ASSIGNMENT) {
            CHECK(statement->as.assignment.target < tree->expression_count);
            CHECK(statement->as.assignment.value < tree->expression_count);
        } else if (statement->kind == BONE_STATEMENT_LOOP
            || statement->kind == BONE_STATEMENT_WHILE) {
            CHECK((statement->kind == BONE_STATEMENT_LOOP
                    && statement->as.loop_statement.condition == BONE_AST_NONE)
                || (statement->kind == BONE_STATEMENT_WHILE
                    && statement->as.loop_statement.condition < tree->expression_count));
            CHECK(statement->as.loop_statement.body < tree->expression_count);
            CHECK(statement->as.loop_statement.first_invariant == BONE_AST_NONE
                || statement->as.loop_statement.first_invariant
                    < tree->loop_invariant_count);
            CHECK(statement->as.loop_statement.decreases == BONE_AST_NONE
                || statement->as.loop_statement.decreases < tree->expression_count);
        } else if (statement->kind == BONE_STATEMENT_BREAK
            || statement->kind == BONE_STATEMENT_CONTINUE
            || statement->kind == BONE_STATEMENT_UNREACHABLE) {
            CHECK(statement->as.expression == BONE_AST_NONE);
        } else if (statement->kind == BONE_STATEMENT_FAIL) {
            CHECK(statement->as.fail_statement.error < tree->expression_count);
        } else {
            CHECK(statement->as.expression < tree->expression_count);
        }
    }
    for (size_t index = 0; index < tree->loop_invariant_count; ++index) {
        CHECK(tree->loop_invariants[index].expression < tree->expression_count);
        CHECK(tree->loop_invariants[index].next == BONE_AST_NONE
            || tree->loop_invariants[index].next < tree->loop_invariant_count);
    }
    for (size_t index = 0; index < tree->parameter_count; ++index) {
        CHECK(tree->parameters[index].type_id < tree->type_count);
        CHECK(tree->parameters[index].next == BONE_AST_NONE
            || tree->parameters[index].next < tree->parameter_count);
    }
    for (size_t index = 0; index < tree->effect_count; ++index) {
        CHECK(!tree->effects[index].is_fails
            || tree->effects[index].error_type < tree->type_count);
        CHECK(tree->effects[index].next == BONE_AST_NONE
            || tree->effects[index].next < tree->effect_count);
    }
    for (size_t index = 0; index < tree->type_count; ++index) {
        CHECK(tree->types[index].first_argument == BONE_AST_NONE
            || tree->types[index].first_argument < tree->type_argument_count);
        if (tree->types[index].kind == BONE_SYNTAX_TYPE_FUNCTION) {
            CHECK(tree->types[index].return_type < tree->type_count);
            CHECK(tree->types[index].first_effect == BONE_AST_NONE
                || tree->types[index].first_effect < tree->effect_count);
        }
    }
    for (size_t index = 0; index < tree->type_argument_count; ++index) {
        CHECK(tree->type_arguments[index].type < tree->type_count);
        CHECK(tree->type_arguments[index].next == BONE_AST_NONE
            || tree->type_arguments[index].next < tree->type_argument_count);
    }
    for (size_t index = 0; index < tree->type_parameter_count; ++index) {
        CHECK(tree->type_parameters[index].owner_item < tree->item_count);
        CHECK(tree->type_parameters[index].next == BONE_AST_NONE
            || tree->type_parameters[index].next < tree->type_parameter_count);
    }
    for (size_t index = 0; index < tree->field_count; ++index) {
        CHECK(tree->fields[index].type < tree->type_count);
        CHECK(tree->fields[index].next == BONE_AST_NONE
            || tree->fields[index].next < tree->field_count);
    }
    for (size_t index = 0; index < tree->variant_count; ++index) {
        CHECK(tree->variants[index].first_field == BONE_AST_NONE
            || tree->variants[index].first_field < tree->field_count);
        CHECK(tree->variants[index].next == BONE_AST_NONE
            || tree->variants[index].next < tree->variant_count);
    }
    for (size_t index = 0; index < tree->pattern_count; ++index) {
        CHECK(tree->patterns[index].first_binding == BONE_AST_NONE
            || tree->patterns[index].first_binding < tree->pattern_binding_count);
    }
    for (size_t index = 0; index < tree->pattern_binding_count; ++index) {
        CHECK(tree->pattern_bindings[index].pattern < tree->pattern_count);
        CHECK(tree->pattern_bindings[index].next == BONE_AST_NONE
            || tree->pattern_bindings[index].next < tree->pattern_binding_count);
    }
    for (size_t index = 0; index < tree->match_arm_count; ++index) {
        CHECK(tree->match_arms[index].pattern < tree->pattern_count);
        CHECK(tree->match_arms[index].guard == BONE_AST_NONE
            || tree->match_arms[index].guard < tree->expression_count);
        CHECK(tree->match_arms[index].value < tree->expression_count);
        CHECK(tree->match_arms[index].next == BONE_AST_NONE
            || tree->match_arms[index].next < tree->match_arm_count);
    }
    for (size_t index = 0; index < tree->effect_count; ++index) {
        const BoneEffect *effect = &tree->effects[index];
        CHECK(effect->next == BONE_AST_NONE || effect->next < tree->effect_count);
        CHECK((effect->owner_kind == BONE_EFFECT_OWNER_ITEM
                && effect->owner < tree->item_count)
            || (effect->owner_kind == BONE_EFFECT_OWNER_CAPABILITY_MEMBER
                && effect->owner < tree->capability_member_count)
            || (effect->owner_kind == BONE_EFFECT_OWNER_TRAIT_METHOD
                && effect->owner < tree->trait_method_count)
            || (effect->owner_kind == BONE_EFFECT_OWNER_TYPE
                && effect->owner < tree->type_count));
    }
    for (size_t index = 0; index < tree->capability_member_count; ++index) {
        CHECK(tree->capability_members[index].first_parameter == BONE_AST_NONE
            || tree->capability_members[index].first_parameter < tree->parameter_count);
        CHECK(tree->capability_members[index].return_type_id < tree->type_count);
        CHECK(tree->capability_members[index].first_effect == BONE_AST_NONE
            || tree->capability_members[index].first_effect < tree->effect_count);
        CHECK(tree->capability_members[index].body == BONE_AST_NONE
            || tree->capability_members[index].body < tree->expression_count);
        CHECK(tree->capability_members[index].next == BONE_AST_NONE
            || tree->capability_members[index].next < tree->capability_member_count);
        CHECK(tree->capability_members[index].first_contract == BONE_AST_NONE
            || tree->capability_members[index].first_contract
                < tree->contract_clause_count);
    }
    for (size_t index = 0; index < tree->trait_method_count; ++index) {
        CHECK(tree->trait_methods[index].return_type_id < tree->type_count);
        CHECK(tree->trait_methods[index].next == BONE_AST_NONE
            || tree->trait_methods[index].next < tree->trait_method_count);
        CHECK(tree->trait_methods[index].owner_item < tree->item_count);
    }
    for (size_t index = 0; index < tree->contract_clause_count; ++index) {
        CHECK(tree->contract_clauses[index].first_condition == BONE_AST_NONE
            || tree->contract_clauses[index].first_condition
                < tree->contract_condition_count);
        CHECK(tree->contract_clauses[index].next == BONE_AST_NONE
            || tree->contract_clauses[index].next < tree->contract_clause_count);
    }
    for (size_t index = 0; index < tree->contract_condition_count; ++index) {
        const BoneContractCondition *condition = &tree->contract_conditions[index];
        CHECK(condition->owner_clause < tree->contract_clause_count);
        /* A `fails` line is either a guard (an error expression and a
           condition, no pattern) or an error pattern (no error, no
           condition); a refined type's predicate may name the error a
           failed construction fails with; every other condition is an
           expression alone. */
        bool line = condition->owner_clause < tree->contract_clause_count
            && tree->contract_clauses[condition->owner_clause].kind == BONE_CONTRACT_FAILS;
        bool refinement = condition->owner_clause < tree->contract_clause_count
            && tree->contract_clauses[condition->owner_clause].kind == BONE_CONTRACT_REQUIRES
            && tree->contract_clauses[condition->owner_clause].owner_kind
                == BONE_CONTRACT_OWNER_TYPE;
        if (refinement) {
            CHECK(condition->pattern == BONE_AST_NONE);
            CHECK(condition->error == BONE_AST_NONE
                || condition->error < tree->expression_count);
            CHECK(condition->expression < tree->expression_count);
        } else if (line && condition->pattern == BONE_AST_NONE) {
            CHECK(condition->error < tree->expression_count);
            CHECK(condition->expression < tree->expression_count);
        } else if (line) {
            CHECK(condition->pattern < tree->pattern_count);
            CHECK(condition->error == BONE_AST_NONE);
            CHECK(condition->expression == BONE_AST_NONE);
        } else {
            CHECK(condition->pattern == BONE_AST_NONE);
            CHECK(condition->error == BONE_AST_NONE);
            CHECK(condition->expression < tree->expression_count);
        }
        CHECK(tree->contract_conditions[index].next == BONE_AST_NONE
            || tree->contract_conditions[index].next < tree->contract_condition_count);
    }
}

static void test_valid_declarations(void) {
    static const char source_text[] =
        "module demo.main\n"
        "use core.Text\n"
        "@stable(\"demo.User.v1\")\n"
        "public record User { name: Text, }\n"
        "enum GreetError { invalid(field: Text), }\n"
        "capability Clock {\n"
        "    function now() -> Int64\n"
        "    effects { clock.read<Self> }\n"
        "}\n"
        "public function greet(user: User, clock: capability Clock) -> Text\n"
        "effects { clock.read<clock>, fails<GreetError> }\n"
        "requires { true }\n"
        "ensures { true } {\n"
        "    return user.name\n"
        "}\n";

    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "valid.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 1);
    if (tree.import_count == 1) {
        CHECK(span_text_equal(&source, bone_import_span(tree.imports[0]), "core.Text"));
    }
    CHECK(tree.item_count == 4);
    if (tree.item_count == 4) {
        CHECK(span_text_equal(&source, tree.items[0].stable_identity,
            "\"demo.User.v1\""));
        CHECK(tree.items[1].stable_identity.start
            == tree.items[1].stable_identity.end);
    }
    /* `fails<GreetError>` is the second atom of greet's effect row. */
    if (tree.item_count == 4 && tree.items[3].first_effect < tree.effect_count) {
        const BoneEffect *first = &tree.effects[tree.items[3].first_effect];
        CHECK(!first->is_fails);
        CHECK(first->next < tree.effect_count);
        if (first->next < tree.effect_count) {
            const BoneEffect *second = &tree.effects[first->next];
            CHECK(second->is_fails && !second->is_pure && second->has_argument);
            CHECK(span_text_equal(&source, second->name, "fails"));
            CHECK(span_text_equal(&source, second->argument, "GreetError"));
            CHECK(span_text_equal(&source, second->span, "fails<GreetError>"));
            CHECK(second->error_type < tree.type_count);
            CHECK(second->next == BONE_AST_NONE);
        }
    }
    CHECK(tree.capability_member_count == 1);
    CHECK(tree.items[2].first_member == 0);
    if (tree.capability_member_count == 1) {
        const BoneCapabilityMember *member = &tree.capability_members[0];
        CHECK(member->owner_item == 2);
        CHECK(member->first_effect < tree.effect_count);
        CHECK(member->return_type_id < tree.type_count);
        CHECK(member->next == BONE_AST_NONE);
    }

    size_t covered = 0;
    for (size_t index = 0; index + 1 < tokens.count; ++index) {
        CHECK(tokens.items[index].span.start == covered);
        covered = tokens.items[index].span.end;
    }
    CHECK(covered == source.length);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_retained_imports(void) {
    static const char source_text[] =
        "module imports\n"
        "use core.Text\n"
        "use application.models.User\n"
        "function value() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "imports.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 2);
    if (tree.import_count == 2) {
        CHECK(span_text_equal(&source, bone_import_span(tree.imports[0]), "core.Text"));
        CHECK(span_text_equal(&source, bone_import_span(tree.imports[1]), "application.models.User"));
    }
    CHECK(tree.item_count == 1);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_malformed_imports(void) {
    static const char source_text[] =
        "module malformed_imports\n"
        "use Symbol\n"
        "use core.\n"
        "function recovered() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "malformed_imports.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 0);
    CHECK(tree.item_count == 1);
    if (tree.item_count == 1) {
        CHECK(span_text_equal(&source, tree.items[0].name, "recovered"));
    }
    CHECK(diagnostics.count == 2);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_generic_syntax_and_comparison_disambiguation(void) {
    static const char source_text[] =
        "module generic_syntax\n"
        "record Box<T,> { value: T, }\n"
        "enum Either<L, R,> { left(value: L), right(value: R), }\n"
        "function identity<T,>(value: T) -> T { return value }\n"
        "function sample(a: Int64, b: Int64, c: Int64) -> Bool {\n"
        "    let box = Box<Int64> { value = identity<Int64>(1), }\n"
        "    let left = Either<Int64, Text,>.left(value = box.value)\n"
        "    return a < b && b > c\n"
        "}\n"
        "function function_head(\n"
        "    callback: function(Int64) -> Int64 effects { pure },\n"
        ") -> Int64 {\n"
        "    return identity<function(Int64) -> Int64 effects { pure }>(callback)(1)\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "generic_syntax.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.type_parameter_count == 4);
    size_t applications = 0;
    size_t comparisons = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        applications += tree.expressions[index].kind == BONE_EXPR_TYPE_APPLICATION ? 1 : 0;
        comparisons += tree.expressions[index].kind == BONE_EXPR_BINARY
            && (tree.expressions[index].as.binary.operator_kind == BONE_TOKEN_LESS
                || tree.expressions[index].as.binary.operator_kind == BONE_TOKEN_GREATER)
            ? 1
            : 0;
    }
    CHECK(applications == 4);
    CHECK(comparisons == 2);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_unsupported_generic_syntax(void) {
    static const char source_text[] =
        "module unsupported_generics\n"
        "record Bounded<T: Bound> {}\n"
        "function defaulted<T = Int64>(value: T) -> T { return value }\n"
        "capability Generic<T> {}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "unsupported_generics.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    size_t unsupported = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        unsupported += strcmp(diagnostics.items[index].code, "BONE-PARSE-018") == 0 ? 1 : 0;
    }
    CHECK(unsupported == 3);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_effect_row_generic_syntax(void) {
    static const char text[] =
        "module row_syntax\n"
        "function identity<T>(value: T) -> T effects { pure } { return value }\n"
        "function apply<T, effects E>(value: T, callback: function(T) -> T effects E) -> T\n"
        "effects { E, service.fixed } { return callback(value) }\n"
        "function retain<effects E>(callback: function() -> Int64 effects E) -> Int64\n"
        "effects { E } { return identity<function() -> Int64 effects E>(callback)() }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "row_syntax.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.effect_parameter_count == 2);
    CHECK(tree.items[1].first_effect_parameter == 0);
    CHECK(tree.effect_parameters[0].owner_item == 1);
    CHECK(tree.items[2].first_effect_parameter == 1);
    CHECK(tree.effect_parameters[1].owner_item == 2);
    bool found_tail = false;
    for (BoneTypeId type = 0; type < tree.type_count; ++type) {
        if (tree.types[type].has_effect_tail) {
            found_tail = true;
            CHECK(span_text_equal(&source, tree.types[type].effect_tail, "E"));
        }
    }
    CHECK(found_tail);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char invalid[] =
        "module invalid_rows\n"
        "record Bad<effects E> {}\n"
        "function order<effects E, T>(value: T) -> T { return value }\n"
        "function many<effects E, effects F>() -> Int64 { return 1 }\n";
    CHECK(bone_source_from_text(&source, "invalid_rows.bone", invalid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    size_t unsupported = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        unsupported += strcmp(diagnostics.items[index].code, "BONE-PARSE-018") == 0;
    }
    CHECK(unsupported >= 3);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_generic_lookahead_recovery_and_spans(void) {
    static const char valid_text[] =
        "module generic_lookahead\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function comparisons(a: Int64, b: Int64, c: Int64) -> Bool {\n"
        "    let value = identity<Option<Int64>>(some(1))\n"
        "    return a<b && b>c\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "generic_lookahead.bone", valid_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    size_t applications = 0;
    size_t comparisons = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const BoneExpr *expression = &tree.expressions[index];
        if (expression->kind == BONE_EXPR_TYPE_APPLICATION) {
            ++applications;
            CHECK(span_text_equal(&source, expression->span, "identity<Option<Int64>>"));
        }
        comparisons += expression->kind == BONE_EXPR_BINARY
            && (expression->as.binary.operator_kind == BONE_TOKEN_LESS
                || expression->as.binary.operator_kind == BONE_TOKEN_GREATER)
            ? 1
            : 0;
    }
    CHECK(applications == 1);
    CHECK(comparisons == 2);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed_text[] =
        "module malformed_application\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function sample() -> Int64 { return identity<Int64(1) }\n";
    CHECK(bone_source_from_text(&source, "malformed_application.bone", malformed_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    size_t malformed = 0;
    size_t calls = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        malformed += strcmp(diagnostics.items[index].code, "BONE-PARSE-019") == 0 ? 1 : 0;
    }
    for (size_t index = 0; index < tree.expression_count; ++index) {
        calls += tree.expressions[index].kind == BONE_EXPR_CALL ? 1 : 0;
    }
    /* `identity<Int64(1)` is the comparison `identity < Int64(1)`: a `<`
       is only a type argument list when it closes before a call. */
    CHECK(malformed == 0);
    CHECK(calls == 1);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char nested_bound_text[] =
        "module nested_bound\n"
        "record Bounded<T: Option<Outcome<Int64, Text>>> {}\n"
        "function following() -> Int64 { return 1 }\n";
    CHECK(bone_source_from_text(&source, "nested_bound.bone", nested_bound_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(strcmp(diagnostics.items[0].code, "BONE-PARSE-018") == 0);
    }
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_missing_module(void) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "missing.bone", "record Value { value: Int64, }\n"));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count >= 1);
    if (diagnostics.count >= 1) {
        CHECK(strcmp(diagnostics.items[0].code, "BONE-PARSE-004") == 0);
    }

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_nested_and_unterminated_comments(void) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    CHECK(bone_source_from_text(&source, "comments.bone", "/* outer /* inner */"));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(strcmp(diagnostics.items[0].code, "BONE-LEX-003") == 0);
    }

    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_clause_order(void) {
    static const char source_text[] =
        "module ordering\n"
        "function value() -> Int64\n"
        "ensures { true }\n"
        "effects { pure } { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "ordering.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "BONE-PARSE-009") == 0;
    }
    CHECK(found);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_structured_contract_syntax(void) {
    static const char source_text[] =
        "module contracts\n"
        "capability Gate {\n"
        "    function permit(value: Int64) -> Bool\n"
        "    requires { value > 0 }\n"
        "    ensures { result == old(value) }\n"
        "}\n"
        "function check(value: Int64, ready: Bool) -> Bool\n"
        "effects { fails<Bool> }\n"
        "requires {\n"
        "    value > 0, ready\n"
        "}\n"
        "ensures {\n"
        "    result == ready\n"
        "    old(value) == value\n"
        "}\n"
        "fails {\n"
        "    true when value > 9\n"
        "    Bool\n"
        "} { return ready }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "contracts.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.contract_clause_count == 5);
    CHECK(tree.contract_condition_count == 8);
    if (tree.item_count == 2 && tree.capability_member_count == 1
        && tree.contract_clause_count == 5 && tree.contract_condition_count == 8) {
        CHECK(tree.items[0].first_contract == BONE_AST_NONE);
        CHECK(tree.capability_members[0].first_contract == 0);
        CHECK(tree.items[1].first_contract == 2);
        CHECK(tree.contract_clauses[0].kind == BONE_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[0].owner_kind
            == BONE_CONTRACT_OWNER_CAPABILITY_MEMBER);
        CHECK(tree.contract_clauses[0].owner == 0);
        CHECK(tree.contract_clauses[1].kind == BONE_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[2].next == 3);
        CHECK(tree.contract_clauses[2].owner_kind == BONE_CONTRACT_OWNER_ITEM);
        CHECK(tree.contract_clauses[2].owner == 1);
        CHECK(tree.contract_clauses[3].kind == BONE_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[3].next == 4);
        CHECK(tree.contract_clauses[4].kind == BONE_CONTRACT_FAILS);
        CHECK(tree.contract_clauses[4].owner_kind == BONE_CONTRACT_OWNER_ITEM);
        CHECK(tree.contract_clauses[4].owner == 1);
        CHECK(tree.contract_clauses[4].next == BONE_AST_NONE);
        CHECK(tree.contract_clauses[4].first_condition == 6);
        /* Only the lines of the `fails` clause have an error or an error
           pattern, and only a pattern line lacks a condition. */
        for (size_t index = 0; index < 6; ++index) {
            CHECK(tree.contract_conditions[index].pattern == BONE_AST_NONE);
            CHECK(tree.contract_conditions[index].error == BONE_AST_NONE);
            CHECK(tree.contract_conditions[index].expression != BONE_AST_NONE);
        }
        const BoneContractCondition *guard = &tree.contract_conditions[6];
        const BoneContractCondition *bare = &tree.contract_conditions[7];
        CHECK(guard->owner_clause == 4 && guard->next == 7);
        CHECK(guard->pattern == BONE_AST_NONE);
        CHECK(guard->error < tree.expression_count);
        CHECK(guard->expression < tree.expression_count);
        CHECK(span_text_equal(&source, guard->span, "true when value > 9"));
        if (guard->error < tree.expression_count
            && guard->expression < tree.expression_count) {
            CHECK(tree.expressions[guard->error].kind == BONE_EXPR_BOOL);
            CHECK(span_text_equal(&source, tree.expressions[guard->error].span, "true"));
            CHECK(span_text_equal(&source, tree.expressions[guard->expression].span,
                "value > 9"));
        }
        CHECK(bare->owner_clause == 4 && bare->next == BONE_AST_NONE);
        CHECK(bare->pattern < tree.pattern_count);
        CHECK(bare->error == BONE_AST_NONE);
        CHECK(bare->expression == BONE_AST_NONE);
        CHECK(span_text_equal(&source, bare->span, "Bool"));
        if (bare->pattern < tree.pattern_count) {
            CHECK(span_text_equal(&source, tree.patterns[bare->pattern].span, "Bool"));
        }
    }
    size_t old_count = 0;
    size_t result_count = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        old_count += tree.expressions[index].kind == BONE_EXPR_OLD ? 1 : 0;
        result_count += tree.expressions[index].kind == BONE_EXPR_RESULT ? 1 : 0;
    }
    CHECK(old_count == 2);
    CHECK(result_count == 2);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_contract_diagnostics_and_recovery(void) {
    static const char source_text[] =
        "module malformed_contracts\n"
        "function malformed(value: Int64) -> Bool\n"
        "requires {\n"
        "    old(value)\n"
        "    result\n"
        "    value > 0 when true\n"
        "    true false\n"
        "}\n"
        "requires { true }\n"
        "{ return true }\n"
        "function recovered() -> Bool { return true }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "malformed_contracts.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.contract_clause_count == 2);
    /* `when` belongs to `fails` lines: here it ends one condition, is
       itself reported, and the parser carries on with what follows it. */
    CHECK(tree.contract_condition_count == 8);
    size_t contextual = 0;
    size_t duplicates = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        contextual += strcmp(diagnostics.items[index].code, "BONE-PARSE-017") == 0 ? 1 : 0;
        duplicates += strcmp(diagnostics.items[index].code, "BONE-PARSE-008") == 0 ? 1 : 0;
    }
    CHECK(contextual >= 4);
    CHECK(duplicates == 1);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "BONE-PARSE-008") == 0) {
            CHECK(strcmp(diagnostics.items[index].message,
                "a function has one requires clause; "
                "write each condition on its own line in it") == 0);
        }
    }
    CHECK(tree.items[0].first_contract == 0);
    CHECK(tree.contract_clauses[0].next == 1);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* A bare `return` returns `()`: its value begins on the line of `return`,
   so `return` before a line break or `}` has none. */
static void test_bare_return(void) {
    static const char source_text[] =
        "module bare\n"
        "function f(flag: Bool) -> () {\n"
        "    if flag { return }\n"
        "    return\n"
        "    f(true)\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "bare.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(diagnostics.count == 0);
    size_t returns = 0;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        const BoneStatement *statement = &tree.statements[index];
        if (statement->kind != BONE_STATEMENT_RETURN) continue;
        ++returns;
        CHECK(tree.expressions[statement->as.expression].kind == BONE_EXPR_UNIT);
        /* The statement after the bare return is its own statement. */
        if (returns == 2) {
            CHECK(statement->next != BONE_AST_NONE);
        }
    }
    CHECK(returns == 2);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static size_t parse_diagnostic_count(const char *text, const char *code);
static bool parse_has_code(const char *text, const char *code);

/* A test whose pattern binds names is a binding test, accepted as a
   conjunct of a condition and rejected as the operand of another operator. */
static void test_binding_tests(void) {
    static const char accepted[] =
        "module binding\n"
        "function f(a: Option<Int64>, b: Option<Int64>) -> Bool {\n"
        "    if a is some(x) && (b is some(y)) && x < y { return true }\n"
        "    return a is some(x) && x > 0\n"
        "}\n";
    CHECK(parse_diagnostic_count(accepted, "BONE-PARSE-034") == 0);
    CHECK(parse_has_code(accepted, NULL));
    CHECK(parse_diagnostic_count(
        "module binding\nfunction f(a: Option<Int64>) -> Bool { return !(a is some(x)) }\n",
        "BONE-PARSE-034") == 1);
    CHECK(parse_diagnostic_count(
        "module binding\nfunction f(a: Option<Int64>) -> Bool {\n"
        "    return a is some(x) && x > 0 || a is none\n}\n",
        "BONE-PARSE-034") == 1);
    CHECK(parse_diagnostic_count(
        "module binding\nfunction f(a: Option<Int64>) -> Int64 { return (a is some(x)) + 1 }\n",
        "BONE-PARSE-034") == 1);
}

static void test_contract_rollback(void) {
    static const char source_text[] =
        "module contract_rollback\n"
        "function broken() -> Bool requires { true }\n"
        "function recovered() -> Bool { return true }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "contract_rollback.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.contract_clause_count == 0);
    CHECK(tree.contract_condition_count == 0);
    CHECK(tree.items[0].first_contract == BONE_AST_NONE);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_capability_contract_rollback(void) {
    static const char source_text[] =
        "module capability_contract_rollback\n"
        "capability Gate {\n"
        "    function broken() -> Bool requires { true } effects\n"
        "    function recovered() -> Bool requires { true }\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "capability_contract_rollback.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.capability_member_count == 1);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    if (tree.capability_member_count == 1 && tree.contract_clause_count == 1) {
        CHECK(tree.capability_members[0].first_contract == 0);
        CHECK(tree.contract_clauses[0].owner == 0);
    }
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_carriage_return_positions(void) {
    BoneSource source;
    CHECK(bone_source_from_text(&source, "cr.bone", "module first\rrecord Value {}\r"));
    BonePosition position = bone_source_position(&source, 13);
    CHECK(position.line == 2);
    CHECK(position.column == 1);
    bone_source_free(&source);
}

static void test_type_depth_limit(void) {
    char source_text[4096];
    size_t used = (size_t)snprintf(
        source_text,
        sizeof(source_text),
        "module depth\nrecord Deep { value: "
    );
    for (size_t index = 0; index < 300 && used + 2 < sizeof(source_text); ++index) {
        source_text[used++] = 'A';
        source_text[used++] = '<';
    }
    source_text[used++] = 'Z';
    for (size_t index = 0; index < 300 && used + 1 < sizeof(source_text); ++index) {
        source_text[used++] = '>';
    }
    source_text[used++] = ',';
    source_text[used++] = '}';
    source_text[used] = '\0';

    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "depth.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "BONE-PARSE-010") == 0;
    }
    CHECK(found);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_declaration_recovery(void) {
    static const char source_text[] =
        "module recovery\n"
        "record Broken { value: Int64\n"
        "function recovered() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "recovery.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    if (tree.item_count == 1) {
        CHECK(tree.items[0].kind == BONE_ITEM_FUNCTION);
        BoneToken name = {.span = tree.items[0].name};
        CHECK(bone_token_text_equal(&source, name, "recovered"));
    }

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_expression_ast(void) {
    static const char source_text[] =
        "module expressions\n"
        "record Pair { left: Int64, right: Int64, }\n"
        "function choose(a: Int64, b: Int64, ready: Bool) -> Pair\n"
        "effects { fails<Error> } {\n"
        "    let pair = Pair { left = a + b * 2, right = b, }\n"
        "    return if ready {\n"
        "        try checked(value = pair) recover {\n"
        "            invalid(field) if a > 0 => pair\n"
        "            Error => { fail Error.invalid(field = \"again\") }\n"
        "        }\n"
        "    } else {\n"
        "        try checked(value = pair)\n"
        "    }\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "expressions.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    check_ast_links(&tree);

    if (tree.item_count == 2) {
        BoneExprId body_id = tree.items[1].body;
        CHECK(body_id != BONE_AST_NONE);
        if (body_id != BONE_AST_NONE) {
            BoneExpr *body = &tree.expressions[body_id];
            CHECK(body->kind == BONE_EXPR_BLOCK);
            BoneStatementId let_id = body->as.block.first_statement;
            CHECK(let_id != BONE_AST_NONE);
            if (let_id != BONE_AST_NONE) {
                BoneStatement *let_statement = &tree.statements[let_id];
                CHECK(let_statement->kind == BONE_STATEMENT_LET);
                BoneExpr *record = &tree.expressions[let_statement->as.let_statement.value];
                CHECK(record->kind == BONE_EXPR_RECORD);
                BoneArgumentId left_field = record->as.record.first_field;
                CHECK(left_field != BONE_AST_NONE);
                if (left_field != BONE_AST_NONE) {
                    BoneExpr *sum = &tree.expressions[tree.arguments[left_field].value];
                    CHECK(sum->kind == BONE_EXPR_BINARY);
                    CHECK(sum->as.binary.operator_kind == BONE_TOKEN_PLUS);
                    BoneExpr *product = &tree.expressions[sum->as.binary.right];
                    CHECK(product->kind == BONE_EXPR_BINARY);
                    CHECK(product->as.binary.operator_kind == BONE_TOKEN_STAR);
                }

                BoneStatementId return_id = let_statement->next;
                CHECK(return_id != BONE_AST_NONE);
                if (return_id != BONE_AST_NONE) {
                    BoneStatement *return_statement = &tree.statements[return_id];
                    CHECK(return_statement->kind == BONE_STATEMENT_RETURN);
                    BoneExpr *if_expression = &tree.expressions[return_statement->as.expression];
                    CHECK(if_expression->kind == BONE_EXPR_IF);
                    BoneExpr *then_block = &tree.expressions[if_expression->as.if_expr.then_branch];
                    BoneStatementId then_statement_id = then_block->as.block.first_statement;
                    CHECK(then_statement_id != BONE_AST_NONE);
                    if (then_statement_id != BONE_AST_NONE) {
                        /* `try call recover { arm arm }`: a guarded arm, then
                           one whose body fails in turn. */
                        BoneExprId try_id = tree.statements[then_statement_id].as.expression;
                        const BoneExpr *recovered = &tree.expressions[try_id];
                        CHECK(recovered->kind == BONE_EXPR_TRY);
                        CHECK(recovered->as.try_expr.has_recover);
                        CHECK(tree.expressions[recovered->as.try_expr.call].kind
                            == BONE_EXPR_CALL);
                        CHECK(recovered->span.start
                            < tree.expressions[recovered->as.try_expr.call].span.start);
                        BoneMatchArmId first_arm = recovered->as.try_expr.first_arm;
                        CHECK(first_arm < tree.match_arm_count);
                        if (first_arm < tree.match_arm_count) {
                            const BoneMatchArm *guarded = &tree.match_arms[first_arm];
                            CHECK(guarded->guard != BONE_AST_NONE);
                            CHECK(tree.patterns[guarded->pattern].kind == BONE_PATTERN_VARIANT);
                            CHECK(guarded->next < tree.match_arm_count);
                            if (guarded->next < tree.match_arm_count) {
                                const BoneMatchArm *second = &tree.match_arms[guarded->next];
                                CHECK(second->guard == BONE_AST_NONE);
                                CHECK(second->next == BONE_AST_NONE);
                                const BoneExpr *arm_body = &tree.expressions[second->value];
                                CHECK(arm_body->kind == BONE_EXPR_BLOCK);
                                BoneStatementId fail_id = arm_body->as.block.first_statement;
                                CHECK(fail_id < tree.statement_count);
                                if (fail_id < tree.statement_count) {
                                    CHECK(tree.statements[fail_id].kind == BONE_STATEMENT_FAIL);
                                    CHECK(tree.expressions[tree.statements[fail_id]
                                        .as.fail_statement.error].kind == BONE_EXPR_CALL);
                                }
                            }
                        }
                    }
                    /* `try call` without a recover block has no arms. */
                    BoneExpr *else_block = &tree.expressions[if_expression->as.if_expr.else_branch];
                    BoneStatementId else_statement_id = else_block->as.block.first_statement;
                    CHECK(else_statement_id != BONE_AST_NONE);
                    if (else_statement_id != BONE_AST_NONE) {
                        const BoneExpr *propagated
                            = &tree.expressions[tree.statements[else_statement_id].as.expression];
                        CHECK(propagated->kind == BONE_EXPR_TRY);
                        CHECK(!propagated->as.try_expr.has_recover);
                        CHECK(propagated->as.try_expr.first_arm == BONE_AST_NONE);
                        CHECK(tree.expressions[propagated->as.try_expr.call].kind
                            == BONE_EXPR_CALL);
                    }
                }
            }
        }
    }

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_expression_recovery(void) {
    static const char source_text[] =
        "module recovery.expression\n"
        "function broken() -> Int64 { return 1 + }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "expression_recovery.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    check_ast_links(&tree);
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "BONE-PARSE-011") == 0;
    }
    CHECK(found);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_nested_record_condition(void) {
    static const char source_text[] =
        "module condition\n"
        "record Pair { left: Int64, right: Int64, }\n"
        "function compare() -> Int64 {\n"
        "    return if equal(Pair { left = 1, right = 2, }, Pair { left = 1, right = 2, }) {\n"
        "        1\n"
        "    } else {\n"
        "        0\n"
        "    }\n"
        "}\n"
        "function block_condition() -> Int64 {\n"
        "    return if { Pair { left = 1, right = 2, } } {\n"
        "        1\n"
        "    } else {\n"
        "        0\n"
        "    }\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "condition.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_expression_depth_limit(void) {
    char source_text[16384];
    size_t used = (size_t)snprintf(
        source_text,
        sizeof(source_text),
        "module expression_depth\nfunction deep(value: Bool) -> Int64 { return "
    );
    for (size_t index = 0; index < 300; ++index) {
        used += (size_t)snprintf(source_text + used, sizeof(source_text) - used, "if value { 1 } else ");
    }
    snprintf(source_text + used, sizeof(source_text) - used, "1 }\n");

    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "expression_depth.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "BONE-PARSE-013") == 0;
    }
    CHECK(found);
    check_ast_links(&tree);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_malformed_expression_delimiters(void) {
    static const char source_text[] =
        "module malformed\n"
        "function broken() -> Int64 { return call(1, }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "malformed.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    check_ast_links(&tree);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_root_capability_member_body(void) {
    static const char source_text[] =
        "module capability_body\n"
        "capability Clock { function now() -> Int64 { return 1 } }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "capability_body.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.capability_member_count == 1 && tree.expression_count != 0);
    CHECK(tree.capability_members[0].body != BONE_AST_NONE);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_derived_capability_syntax(void) {
    static const char source_text[] =
        "module derived_capability\n"
        "capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> }\n"
        "}\n"
        "capability ReadFileSystem from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> } {\n"
        "        return source.read(path)\n"
        "    }\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "derived_capability.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].capability_source == BONE_AST_NONE);
    CHECK(tree.items[1].capability_source < tree.parameter_count);
    CHECK(tree.capability_member_count == 2);
    CHECK(tree.capability_members[0].body == BONE_AST_NONE);
    CHECK(tree.capability_members[1].body < tree.expression_count);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_derived_capability_requires_member_bodies(void) {
    static const char source_text[] =
        "module malformed_derived_capability\n"
        "capability FileSystem {}\n"
        "capability ReadFileSystem from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { pure }\n"
        "}\n"
        "function recovered() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "malformed_derived.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "BONE-PARSE-001") == 0;
    }
    CHECK(found);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_failed_function_parameter_rollback(void) {
    static const char source_text[] =
        "module parameter_recovery\n"
        "function broken(value: Int64) ->\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "parameter_recovery.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    if (tree.item_count == 1) {
        CHECK(tree.items[0].first_parameter == 0);
    }
    check_ast_links(&tree);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_function_types(void) {
    static const char source_text[] =
        "module function_types\n"
        "record Holder {\n"
        "    callback: function(Int64, Bool,) -> Text effects {\n"
        "        clock.read\n"
        "        network.call<Primary>\n"
        "    },\n"
        "}\n"
        "function keep(\n"
        "    callback: function(\n"
        "        function() -> Int64 effects { pure },\n"
        "    ) -> Text effects { memory.allocate },\n"
        ") -> function(\n"
        "    function() -> Int64 effects { pure },\n"
        ") -> Text effects { memory.allocate } { return callback }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "function_types.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    size_t function_type_count = 0;
    size_t type_effect_count = 0;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind == BONE_SYNTAX_TYPE_FUNCTION) ++function_type_count;
    }
    for (size_t index = 0; index < tree.effect_count; ++index) {
        if (tree.effects[index].owner_kind == BONE_EFFECT_OWNER_TYPE) {
            ++type_effect_count;
            CHECK(tree.types[tree.effects[index].owner].kind == BONE_SYNTAX_TYPE_FUNCTION);
        }
    }
    CHECK(function_type_count == 5);
    CHECK(type_effect_count == 6);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_function_type_requires_effects(void) {
    static const char source_text[] =
        "module function_type_recovery\n"
        "function broken(callback: function(Int64) -> Bool) -> Bool { return true }\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "function_type_recovery.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_function_type_recovery_skips_nested_function(void) {
    static const char source_text[] =
        "module nested_function_type_recovery\n"
        "function broken(\n"
        "    value Int64,\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Bool { return true }\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "nested_recovery.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    CHECK(tree.type_count == 2);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* The removed `handle … with` handlers: `handle` is an ordinary name again;
   `with` stays reserved for record update. */
static void test_handle_is_an_identifier(void) {
    static const char source_text[] =
        "module handle_name\n"
        "function sample(value: Int64) -> Int64 {\n"
        "    let handle = value + 1\n"
        "    return handle\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "handle.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_malformed_handle_expressions(void) {
    static const char *cases[] = {
        "module malformed_handle\ncapability Clock { function read() -> Int64 effects { clock.read<Self> } }\n"
        "capability Fixed { function read() -> Int64 effects { pure } { return 1 } }\n"
        "function bad(clock: capability Clock, fixed: capability Fixed) -> Int64 {\n"
        "    return handle clock.read<clock> with fixed { clock.read() }\n}\n",
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read with a { 1 } }\n",
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read<a> a { 1 } }\n",
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read<a> with a 1 }\n",
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        BoneSource source;
        BoneTokens tokens;
        BoneDiagnostics diagnostics;
        BoneSyntaxTree tree;
        CHECK(bone_source_from_text(&source, "malformed_handle.bone", cases[index]));
        bone_tokens_init(&tokens);
        bone_diagnostics_init(&diagnostics);
        bone_syntax_tree_init(&tree);
        CHECK(bone_lex(&source, &tokens, &diagnostics));
        CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
        CHECK(bone_diagnostics_has_errors(&diagnostics));
        check_ast_links(&tree);
        bone_syntax_tree_free(&tree);
        bone_diagnostics_free(&diagnostics);
        bone_tokens_free(&tokens);
        bone_source_free(&source);
    }
}

static void test_trait_and_implementation_syntax(void) {
    static const char text[] =
        "module traits\n"
        "trait Show { function show(self: Self) -> Text effects { pure } }\n"
        "implementation Show for Int64 {\n"
        " function show(self: Self) -> Text effects { pure } { return \"ok\" }\n"
        "}\n"
        "function bounded<T: Show>(value: T) -> Text effects { pure } { return value.show() }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "traits.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 3);
    CHECK(tree.trait_method_count == 2);
    CHECK(tree.items[0].kind == BONE_ITEM_TRAIT);
    CHECK(tree.items[1].kind == BONE_ITEM_IMPLEMENTATION);
    CHECK(tree.type_parameters[0].bound.start != tree.type_parameters[0].bound.end);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_malformed_trait_method_recovery(void) {
    static const char text[] =
        "module trait_recovery\n"
        "trait Recover {\n"
        " function broken(self: Self) -> effects { pure }\n"
        " function good(self: Self) -> Text effects { pure }\n"
        "}\n"
        "function after() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "trait_recovery.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].kind == BONE_ITEM_TRAIT);
    CHECK(tree.items[1].kind == BONE_ITEM_FUNCTION);
    CHECK(tree.trait_method_count == 1);
    CHECK(span_text_equal(&source, tree.trait_methods[0].name, "good"));
    CHECK(tree.parameter_count == 1);
    CHECK(tree.type_count == 3);
    CHECK(tree.effect_count == 1);
    CHECK(tree.expression_count == 2);
    CHECK(tree.statement_count == 1);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_trait_method_authority_rejected(void) {
    static const char text[] =
        "module trait_authority\n"
        "trait Authority {\n"
        " function bad(self: Self) -> Text authority { result derives_from Self } effects { pure }\n"
        " function good(self: Self) -> Text effects { pure }\n"
        "}\n"
        "implementation Authority for Int64 {\n"
        " function bad(self: Self) -> Text authority { result derives_from Self } effects { pure } { return \"bad\" }\n"
        " function good(self: Self) -> Text effects { pure } { return \"good\" }\n"
        "}\n"
        "function after() -> Int64 { return 1 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "trait_authority.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    size_t authority_errors = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        authority_errors += strcmp(diagnostics.items[index].code, "BONE-PARSE-019") == 0;
    }
    CHECK(authority_errors == 2);
    CHECK(tree.item_count == 3);
    CHECK(tree.trait_method_count == 4);
    CHECK(tree.items[0].kind == BONE_ITEM_TRAIT);
    CHECK(tree.items[1].kind == BONE_ITEM_IMPLEMENTATION);
    CHECK(tree.items[2].kind == BONE_ITEM_FUNCTION);
    CHECK(tree.parameter_count == 4);
    CHECK(tree.effect_count == 4);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_type_declaration_syntax(void) {
    static const char text[] =
        "module type_declarations\n"
        "public type UserId = distinct Int64\n"
        "type NonEmpty<T> = refined List<T> where value.size > 0\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "type_declarations.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[0].flavor == BONE_TYPE_DECLARATION_DISTINCT);
    CHECK(tree.items[0].first_contract == BONE_AST_NONE);
    CHECK(tree.items[1].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[1].flavor == BONE_TYPE_DECLARATION_REFINED);
    CHECK(tree.items[1].first_type_parameter == 0);
    CHECK(tree.items[1].first_contract == 0);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    CHECK(tree.contract_clauses[0].kind == BONE_CONTRACT_REQUIRES);
    CHECK(tree.contract_clauses[0].owner_kind == BONE_CONTRACT_OWNER_TYPE);
    CHECK(tree.contract_clauses[0].owner == 1);
    CHECK(tree.contract_conditions[0].pattern == BONE_AST_NONE);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static size_t parse_diagnostic_count(const char *text, const char *code);

/* `fails error` after a refinement predicate stores the error expression on
   the refinement's single condition; without it the condition has none. */
static void test_refined_fails_syntax(void) {
    static const char text[] =
        "module refined_fails\n"
        "enum MoneyError { negative(amount: Int64) }\n"
        "type Cents = refined Int64 where self >= 0 fails MoneyError.negative(self)\n"
        "type Plain = refined Int64 where self >= 0\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "refined_fails.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 3);
    CHECK(tree.items[1].flavor == BONE_TYPE_DECLARATION_REFINED);
    CHECK(tree.items[2].flavor == BONE_TYPE_DECLARATION_REFINED);
    BoneContractClauseId cents = tree.items[1].first_contract;
    BoneContractClauseId plain = tree.items[2].first_contract;
    CHECK(cents < tree.contract_clause_count && plain < tree.contract_clause_count);
    if (cents < tree.contract_clause_count && plain < tree.contract_clause_count) {
        CHECK(tree.contract_clauses[cents].kind == BONE_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[cents].owner_kind == BONE_CONTRACT_OWNER_TYPE);
        const BoneContractCondition *with_error =
            &tree.contract_conditions[tree.contract_clauses[cents].first_condition];
        CHECK(with_error->next == BONE_AST_NONE);
        CHECK(with_error->error < tree.expression_count);
        CHECK(with_error->expression < tree.expression_count);
        if (with_error->error < tree.expression_count) {
            CHECK(span_text_equal(&source, tree.expressions[with_error->error].span,
                "MoneyError.negative(self)"));
        }
        const BoneContractCondition *without_error =
            &tree.contract_conditions[tree.contract_clauses[plain].first_condition];
        CHECK(without_error->error == BONE_AST_NONE);
    }
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* @intrinsic applies to a function or to a `type`; on any other
   declaration it is a syntax error (whether the name is allowed at all is
   the resolver's business). */
static void test_intrinsic_annotation_placement(void) {
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") record R { a: Int64 }\n",
        "BONE-PARSE-028") == 1);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") enum E { a }\n",
        "BONE-PARSE-028") == 1);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") type D = distinct Int64\n",
        "BONE-PARSE-028") == 0);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\")\n"
        "function length(text: Text) -> Int64 effects { pure }\n",
        "BONE-PARSE-028") == 0);
}

static void test_invalid_type_declarations_and_recovery(void) {
    static const char text[] =
        "module invalid_types\n"
        "type Bounded<T: Trait> = distinct T\n"
        "type Effectful<effects E> = distinct Int64\n"
        "type Defaulted<T = Int64> = distinct T\n"
        "type Inline = distinct refined Int64\n"
        "type Using = distinct Int64 using value\n"
        "type DistinctWhere = distinct Int64 where true\n"
        "type Missing = refined Int64 where\n"
        "type Recovered<T> = refined T where true\n"
        "function after() -> Bool { return true }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "invalid_types.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 5);
    CHECK(tree.items[0].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[1].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[2].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[3].kind == BONE_ITEM_TYPE);
    CHECK(tree.items[4].kind == BONE_ITEM_FUNCTION);
    CHECK(span_text_equal(&source, tree.items[3].name, "Recovered"));
    CHECK(tree.type_parameter_count == 3);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_recursive_pattern_syntax(void) {
    static const char valid[] =
        "module patterns\n"
        "function select(value: Int64, ready: Bool) -> Int64 { return match value { "
        "some((left, Pair { first, second = some(inner) }, _)) "
        "if ready && left == inner => left, "
        "Pair { first = _, second } => second, true => 1, bare => bare } }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "patterns.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.match_arm_count == 4);
    CHECK(tree.pattern_count > tree.match_arm_count);
    CHECK(tree.pattern_binding_count != 0);
    bool tuple = false;
    bool record = false;
    bool binding = false;
    for (size_t index = 0; index < tree.pattern_count; ++index) {
        tuple = tuple || tree.patterns[index].kind == BONE_PATTERN_TUPLE;
        record = record || tree.patterns[index].kind == BONE_PATTERN_RECORD;
        binding = binding || tree.patterns[index].kind == BONE_PATTERN_BINDING;
    }
    CHECK(tuple && record && binding);
    bool nested_bare_binding = false;
    for (size_t index = 0; index < tree.pattern_count; ++index) {
        nested_bare_binding = nested_bare_binding
            || (tree.patterns[index].kind == BONE_PATTERN_BINDING
                && span_text_equal(&source, tree.patterns[index].name, "inner"));
    }
    CHECK(nested_bare_binding);
    CHECK(tree.match_arms[0].guard < tree.expression_count);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed[] =
        "module bad_patterns\n"
        "test \"unit\" match true { () => 0, true => 1 }\n"
        "test \"singleton\" match true { (item,) => 0, false => 1 }\n"
        "test \"large\" match true { "
        "(a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q) => 0, true => 1 }\n"
        "test \"separator\" match true { (left right) => 0, false => 1 }\n"
        "function recovered() -> Int64 { return 1 }\n";
    CHECK(bone_source_from_text(&source, "bad_patterns.bone", malformed));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bool recovered = false;
    for (size_t index = 0; index < tree.item_count; ++index) {
        recovered = recovered || span_text_equal(&source, tree.items[index].name, "recovered");
    }
    CHECK(recovered);
    CHECK(diagnostics.count == 4);
    CHECK(tree.item_count == 5);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_callable_access_syntax(void) {
    static const char valid[] =
        "module access\n"
        "function access_values(left: borrow Text, right: inout Text, "
        "callback: function(borrow Text, inout Text) -> () effects { pure }) "
        "-> () effects { pure } { () }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "access.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(tree.parameter_count == 3);
    CHECK(tree.parameters[0].access == BONE_ACCESS_SHARED);
    CHECK(tree.parameters[1].access == BONE_ACCESS_EXCLUSIVE);
    BoneTypeId callback = tree.parameters[2].type_id;
    CHECK(tree.types[callback].kind == BONE_SYNTAX_TYPE_FUNCTION);
    BoneTypeArgumentId argument = tree.types[callback].first_argument;
    CHECK(tree.type_arguments[argument].access == BONE_ACCESS_SHARED);
    argument = tree.type_arguments[argument].next;
    CHECK(tree.type_arguments[argument].access == BONE_ACCESS_EXCLUSIVE);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char invalid[] =
        "module invalid_access\n"
        "record Bad { field: borrow Text }\n"
        "enum BadEnum { item(value: inout Text) }\n"
        "type BadAlias = distinct borrow Text\n"
        "record BadGeneric { field: Option<borrow Text> }\n"
        "capability Parent { function read() -> Int64 effects { pure } }\n"
        "capability Child from source: borrow capability Parent "
        "{ function read() -> Int64 effects { pure } { return source.read() } }\n"
        "function bad(value: Text, callback: function() -> borrow Text "
        "effects { pure }) -> inout Text effects { pure } { value }\n";
    CHECK(bone_source_from_text(&source, "invalid_access.bone", invalid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    size_t invalid_access = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        invalid_access += strcmp(diagnostics.items[index].code, "BONE-PARSE-021") == 0;
    }
    CHECK(invalid_access == 7);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static bool parse_has_code(const char *text, const char *code) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "parsed.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    bone_parse(&source, &tokens, &tree, &diagnostics);
    bool found = code == NULL ? !bone_diagnostics_has_errors(&diagnostics) : false;
    for (size_t index = 0; code != NULL && index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, code) == 0;
    }
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
    return found;
}

/* `region` and `modify` are not keywords: the old block forms no longer parse
   as statements, and both words are ordinary names. */
static void test_region_and_modify_are_names(void) {
    CHECK(parse_has_code("module bad\nfunction f() -> () { region outer { let value = 1 } }\n",
        "BONE-PARSE-001"));
    CHECK(parse_has_code("module bad\nfunction f(value: Int64) -> Int64 "
        "{ modify value { value += 1 } return value }\n", "BONE-PARSE-001"));
    CHECK(parse_has_code("module names\nfunction region(modify: Int64) -> Int64 "
        "{ let region = modify\nvar modify_copy = region\nmodify_copy += 1\n"
        "return modify_copy }\n", NULL));
}

/* A `var` binding is initialized where it is declared, with or without a
   stated type. */
static void test_var_requires_initializer(void) {
    CHECK(parse_has_code("module typed\nfunction f(flag: Bool) -> Int64 "
        "{ var value: Int64 = if flag { 1 } else { 2 }\nvalue += 1\nreturn value }\n",
        NULL));
    CHECK(parse_has_code("module bad\nfunction f() -> Int64 "
        "{ var value: Int64\nvalue = 1\nreturn value }\n", "BONE-PARSE-001"));
    CHECK(parse_has_code("module bad\nfunction f() -> () { var value: Int64 }\n",
        "BONE-PARSE-001"));
}

static void test_mutable_statement_syntax(void) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "mutable.bone",
        "module mutable\nrecord Pair { left: Int64, right: Int64 }\n"
        "function named(value: Int64) -> Int64 { return value }\n"
        "function f() -> Int64 { var value = Pair { left = 1, right = 2 }\n"
        "let observed = named(value = value.left)\nvalue = Pair { left = observed, "
        "right = 3 }\nreturn value.right }\n"));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    size_t variables = 0;
    size_t assignments = 0;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        variables += tree.statements[index].kind == BONE_STATEMENT_VAR;
        assignments += tree.statements[index].kind == BONE_STATEMENT_ASSIGNMENT;
    }
    CHECK(variables == 1);
    CHECK(assignments == 1);
    CHECK(tree.argument_count == 5);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_projected_mutation_frontend(void) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    static const char valid[] =
        "module mutation\nfunction f() -> Int64 { "
        "var pending: Int64 = 0\nvar value = 1\nvalue += 2\nvalue -= 3\nvalue *= 4\n"
        "value /= 5\nvalue %= 6\nvalue = 7\nreturn value }\n";
    CHECK(bone_source_from_text(&source, "mutation.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    size_t compound_tokens = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        BoneTokenKind kind = tokens.items[index].kind;
        compound_tokens += kind == BONE_TOKEN_PLUS_EQUAL || kind == BONE_TOKEN_MINUS_EQUAL
            || kind == BONE_TOKEN_STAR_EQUAL || kind == BONE_TOKEN_SLASH_EQUAL
            || kind == BONE_TOKEN_PERCENT_EQUAL;
    }
    CHECK(compound_tokens == 5);
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    size_t typed_vars = 0;
    size_t initialized_vars = 0;
    size_t assignments = 0;
    bool saw_compounds[5] = {false};
    for (size_t index = 0; index < tree.statement_count; ++index) {
        const BoneStatement *statement = &tree.statements[index];
        if (statement->kind == BONE_STATEMENT_VAR) {
            CHECK(statement->as.let_statement.value != BONE_AST_NONE);
            if (statement->as.let_statement.type_id != BONE_AST_NONE) ++typed_vars;
            else ++initialized_vars;
        } else if (statement->kind == BONE_STATEMENT_ASSIGNMENT) {
            ++assignments;
            if (statement->as.assignment.operator_kind >= BONE_TOKEN_PLUS_EQUAL
                && statement->as.assignment.operator_kind <= BONE_TOKEN_PERCENT_EQUAL) {
                saw_compounds[statement->as.assignment.operator_kind
                    - BONE_TOKEN_PLUS_EQUAL] = true;
            }
        }
    }
    CHECK(typed_vars == 1);
    CHECK(initialized_vars == 1);
    CHECK(assignments == 6);
    for (size_t index = 0; index < 5; ++index) CHECK(saw_compounds[index]);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed[] =
        "module bad\n"
        "function annotated() -> () { let value: Int64 = 1 }\n"
        "function missing() -> () { var value }\n";
    CHECK(bone_source_from_text(&source, "bad_mutation.bone", malformed));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_loop_statement_syntax(void) {
    static const char valid[] =
        "module loops\n"
        "function run(ready: Bool) -> () { "
        "while ready invariant { ready\nready == true } decreases { 1 } "
        "{ if ready { continue } else { break } }\n"
        "loop invariant { ready } { while ready { break }\nbreak } }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "loops.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    size_t loop_keywords = 0;
    size_t clause_keywords = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        BoneTokenKind kind = tokens.items[index].kind;
        loop_keywords += kind == BONE_TOKEN_LOOP || kind == BONE_TOKEN_WHILE
            || kind == BONE_TOKEN_BREAK || kind == BONE_TOKEN_CONTINUE;
        clause_keywords += kind == BONE_TOKEN_INVARIANT || kind == BONE_TOKEN_DECREASES;
    }
    CHECK(loop_keywords == 7);
    CHECK(clause_keywords == 3);
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    size_t loops = 0;
    size_t whiles = 0;
    size_t breaks = 0;
    size_t continues = 0;
    size_t invariants = 0;
    bool checked_decreases = false;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        const BoneStatement *statement = &tree.statements[index];
        loops += statement->kind == BONE_STATEMENT_LOOP;
        whiles += statement->kind == BONE_STATEMENT_WHILE;
        breaks += statement->kind == BONE_STATEMENT_BREAK;
        continues += statement->kind == BONE_STATEMENT_CONTINUE;
        if (statement->kind == BONE_STATEMENT_LOOP) {
            CHECK(statement->as.loop_statement.condition == BONE_AST_NONE);
        } else if (statement->kind == BONE_STATEMENT_WHILE) {
            CHECK(statement->as.loop_statement.condition < tree.expression_count);
            CHECK(tree.expressions[statement->as.loop_statement.condition].kind
                == BONE_EXPR_PATH);
        } else if (statement->kind == BONE_STATEMENT_BREAK
            || statement->kind == BONE_STATEMENT_CONTINUE) {
            CHECK(statement->next == BONE_AST_NONE);
            CHECK(statement->as.expression == BONE_AST_NONE);
        }
        if (statement->kind == BONE_STATEMENT_LOOP
            || statement->kind == BONE_STATEMENT_WHILE) {
            BoneLoopInvariantId invariant
                = statement->as.loop_statement.first_invariant;
            while (invariant != BONE_AST_NONE) {
                CHECK(invariant < tree.loop_invariant_count);
                if (invariant >= tree.loop_invariant_count) break;
                const BoneLoopInvariant *entry = &tree.loop_invariants[invariant];
                CHECK(entry->expression < tree.expression_count);
                CHECK(entry->span.start >= statement->as.loop_statement.invariant_span.start);
                CHECK(entry->span.end <= statement->as.loop_statement.invariant_span.end);
                ++invariants;
                invariant = entry->next;
            }
            if (statement->as.loop_statement.decreases != BONE_AST_NONE) {
                CHECK(statement->kind == BONE_STATEMENT_WHILE);
                CHECK(span_text_equal(&source,
                    statement->as.loop_statement.decreases_span,
                    "decreases { 1 }"));
                CHECK(tree.expressions[statement->as.loop_statement.decreases].kind
                    == BONE_EXPR_INTEGER);
                checked_decreases = true;
            }
        }
    }
    CHECK(loops == 1);
    CHECK(whiles == 2);
    CHECK(breaks == 3);
    CHECK(continues == 1);
    CHECK(invariants == 3);
    CHECK(checked_decreases);
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed[] =
        "module bad_loops\n"
        "function outside() -> () { break continue }\n"
        "function payload() -> () { loop { break 1 } }\n"
        "function nonfinal() -> () { loop { continue let value = 1 } }\n"
        "function missing_body(ready: Bool) -> () { while ready }\n"
        "function empty_invariant() -> () { loop invariant {} {} }\n"
        "function empty_decreases() -> () { loop decreases {} {} }\n"
        "function many_decreases() -> () { loop decreases { 1, 2 } {} }\n"
        "function duplicate() -> () { loop invariant { true } invariant { true } {} }\n"
        "function order() -> () { loop decreases { 1 } invariant { true } {} }\n"
        "function separator() -> () { loop invariant { true false } {} }\n"
        "function trailing() -> () { loop invariant { true, } {} }\n";
    CHECK(bone_source_from_text(&source, "bad_loops.bone", malformed));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count >= 12);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_failure_statement_syntax(void) {
    static const char valid[] =
        "module failures\n"
        "function guard(ready: Bool, message: Text) -> () {\n"
        "panic message\n"
        "unreachable\n"
        "require ready else { panic \"required\" }\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "failures.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    size_t keywords[3] = {0};
    for (size_t index = 0; index < tokens.count; ++index) {
        BoneTokenKind kind = tokens.items[index].kind;
        keywords[0] += kind == BONE_TOKEN_REQUIRE;
        keywords[1] += kind == BONE_TOKEN_PANIC;
        keywords[2] += kind == BONE_TOKEN_UNREACHABLE;
    }
    CHECK(keywords[0] == 1);
    CHECK(keywords[1] == 2);
    CHECK(keywords[2] == 1);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_REQUIRE), "require") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_PANIC), "panic") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_UNREACHABLE), "unreachable") == 0);
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));

    BoneStatementId panic_id = BONE_AST_NONE;
    BoneStatementId unreachable_id = BONE_AST_NONE;
    BoneStatementId require_id = BONE_AST_NONE;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind == BONE_STATEMENT_PANIC
            && panic_id == BONE_AST_NONE) panic_id = index;
        if (tree.statements[index].kind == BONE_STATEMENT_UNREACHABLE) {
            unreachable_id = index;
        }
        if (tree.statements[index].kind == BONE_STATEMENT_REQUIRE) require_id = index;
    }
    CHECK(panic_id < tree.statement_count);
    CHECK(unreachable_id < tree.statement_count);
    CHECK(require_id < tree.statement_count);
    if (panic_id < tree.statement_count) {
        CHECK(tree.statements[panic_id].as.panic_statement.message
            < tree.expression_count);
    }
    if (unreachable_id < tree.statement_count) {
        CHECK(span_text_equal(&source, tree.statements[unreachable_id].span,
            "unreachable"));
    }
    if (require_id < tree.statement_count) {
        BoneStatement *statement = &tree.statements[require_id];
        CHECK(statement->as.require_statement.condition < tree.expression_count);
        CHECK(statement->as.require_statement.fallback_block < tree.expression_count);
        CHECK(tree.expressions[statement->as.require_statement.fallback_block].kind
            == BONE_EXPR_BLOCK);
    }
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed[] =
        "module bad_failures\n"
        "function missing_panic() -> () { panic }\n"
        "function missing_else() -> () { require true {} }\n"
        "function nonblock_fallback() -> () { require true else panic \"bad\" }\n"
        "function expression_position() -> () { return panic \"bad\" }\n";
    CHECK(bone_source_from_text(&source, "bad_failures.bone", malformed));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* Lexes and parses `text`; returns how many diagnostics carry `code`. */
static size_t parse_diagnostic_count(const char *text, const char *code) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "probe.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    size_t count = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        count += strcmp(diagnostics.items[index].code, code) == 0 ? 1 : 0;
        /* Every diagnostic names a place inside the source. */
        CHECK(diagnostics.items[index].span.start <= diagnostics.items[index].span.end);
        CHECK(diagnostics.items[index].span.end <= source.length);
    }
    check_ast_links(&tree);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
    return count;
}

/* Parses `text` and checks that its only diagnostic is a missing separator,
   reported at the first occurrence of `at` with a message containing
   `message`; with `at` NULL, that it has no diagnostic at all. */
static void check_separator(const char *text, const char *at, const char *message) {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "separators.bone", text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (at == NULL) {
        if (diagnostics.count != 0) bone_diagnostics_render_human(stderr, &source, &diagnostics);
        CHECK(diagnostics.count == 0);
    } else {
        CHECK(diagnostics.count == 1);
        if (diagnostics.count == 1) {
            CHECK(strcmp(diagnostics.items[0].code, "BONE-PARSE-001") == 0);
            CHECK(strstr(diagnostics.items[0].message, message) != NULL);
            CHECK(diagnostics.items[0].span.start == (size_t)(strstr(text, at) - text));
        }
    }
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* Statements are separated by newlines; `match` and `recover` arms and the
   entries of an effect row by a newline or a comma. */
static void test_sequence_separators(void) {
    static const char *statements = "expected a newline between statements";
    static const char *arms = "expected a newline or ',' between arms";
    static const char *effects = "expected a newline or ',' between effects";

    check_separator("module s\nfunction f() -> Int64 { let x = 1 return x }\n",
        "return", statements);
    /* A comma does not separate statements. */
    CHECK(parse_diagnostic_count(
        "module s\nfunction f() -> Int64 { let x = 1, return x }\n", "BONE-PARSE-011") == 1);
    check_separator("module s\nfunction f() -> Int64 { let x = 1\n    return x }\n",
        NULL, NULL);
    check_separator("module s\nfunction f() -> Int64 { return 1 }\n", NULL, NULL);
    check_separator("module s\nfunction f(b: Bool) -> Int64 { if b { return 1 } 2 }\n",
        "2 }", statements);
    check_separator("module s\nfunction f() -> Int64 { let x = { let y = 1 y } return x }\n",
        "y }", statements);

    check_separator("module s\nfunction f(b: Bool) -> Bool { match b { true => false false => true } }\n",
        "false =>", arms);
    check_separator("module s\nfunction f(b: Bool) -> Bool { match b { true => false, false => true } }\n",
        NULL, NULL);
    check_separator("module s\nfunction f(b: Bool) -> Bool { match b { true => false, false => true, } }\n",
        NULL, NULL);
    check_separator("module s\nfunction f(b: Bool) -> Bool {\n    match b {\n"
        "        true => false\n        false => true\n    }\n}\n", NULL, NULL);
    check_separator("module s\nenum E { a, b }\nfunction g() -> Int64 effects { fails<E> } { fail E.a }\n"
        "function f() -> Int64 { try g() recover { a => 1 b => 2 } }\n",
        "b => 2", arms);
    check_separator("module s\nenum E { a, b }\nfunction g() -> Int64 effects { fails<E> } { fail E.a }\n"
        "function f() -> Int64 { try g() recover { a => 1, b => 2 } }\n", NULL, NULL);

    check_separator("module s\nfunction f() -> () effects { panic diverge } { panic \"x\" }\n",
        "diverge", effects);
    check_separator("module s\nfunction f() -> () effects { panic, diverge } { panic \"x\" }\n",
        NULL, NULL);
    check_separator("module s\nfunction f() -> () effects {\n    panic\n    diverge\n} { panic \"x\" }\n",
        NULL, NULL);
    check_separator("module s\nfunction f(g: function() -> () effects { panic diverge }) -> () {}\n",
        "diverge", effects);

    /* A malformed statement is reported for what it is, not also for the
       separator in front of it. */
    CHECK(parse_diagnostic_count(
        "module s\nfunction f() -> () { let r = 0 .. 3 }\n", "BONE-PARSE-001") == 0);
    CHECK(parse_diagnostic_count(
        "module s\nfunction f() -> () { let r = 0 .. 3 }\n", "BONE-PARSE-011") == 1);
}

static void test_failure_effect_syntax(void) {
    static const char valid[] =
        "module failing\n"
        "enum E { a(n: Int64), b }\n"
        "function f(x: inout Int64, y: Int64,\n"
        "    g: function(Int64) -> Int64 effects { fails<E> }) -> Int64\n"
        "effects { fails<E>, fails<Int64>, panic }\n"
        "requires { y > 0 }\n"
        "ensures { result == x }\n"
        "fails {\n"
        "    E.a(y) when y > 5\n"
        "    a(n)\n"
        "    3 when y == 3, _\n"
        "}\n"
        "{\n"
        "    if y > 5 { fail E.a(y) }\n"
        "    let v = try g(y)\n"
        "    let w = try f(x, y, g) recover {\n"
        "        a(n) if n > 2 => n\n"
        "        b => { fail 3 }\n"
        "        Int64 => 0\n"
        "    }\n"
        "    return v + try x.f(y) recover { _ => 1 } + w\n"
        "}\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "failing.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    size_t keywords[5] = {0};
    for (size_t index = 0; index < tokens.count; ++index) {
        BoneTokenKind kind = tokens.items[index].kind;
        keywords[0] += kind == BONE_TOKEN_FAIL;
        keywords[1] += kind == BONE_TOKEN_TRY;
        keywords[2] += kind == BONE_TOKEN_RECOVER;
        keywords[3] += kind == BONE_TOKEN_FAILS;
        keywords[4] += kind == BONE_TOKEN_WHEN;
    }
    CHECK(keywords[0] == 2);
    CHECK(keywords[1] == 3);
    CHECK(keywords[2] == 2);
    CHECK(keywords[3] == 4);
    CHECK(keywords[4] == 2);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_FAIL), "fail") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_TRY), "try") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_RECOVER), "recover") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_FAILS), "fails") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_WHEN), "when") == 0);
    /* The names of the tokens after the removed `?` did not move. */
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_AT), "@") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_ARROW), "->") == 0);
    CHECK(strcmp(bone_token_kind_name(BONE_TOKEN_FAT_ARROW), "=>") == 0);
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    CHECK(tree.item_count == 2);

    /* `fails<E>` atoms: one in the callback's function type, two in f's row. */
    size_t error_atoms = 0;
    size_t function_type_atoms = 0;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind != BONE_SYNTAX_TYPE_FUNCTION) continue;
        BoneEffectId effect = tree.types[index].first_effect;
        CHECK(effect < tree.effect_count);
        if (effect < tree.effect_count) {
            CHECK(tree.effects[effect].is_fails);
            CHECK(span_text_equal(&source, tree.effects[effect].argument, "E"));
            ++function_type_atoms;
        }
    }
    CHECK(function_type_atoms == 1);
    for (size_t index = 0; index < tree.effect_count; ++index) {
        const BoneEffect *effect = &tree.effects[index];
        if (!effect->is_fails) continue;
        ++error_atoms;
        CHECK(!effect->is_pure && effect->has_argument);
        CHECK(span_text_equal(&source, effect->name, "fails"));
        CHECK(effect->error_type < tree.type_count);
        if (effect->error_type < tree.type_count) {
            CHECK(tree.types[effect->error_type].span.start == effect->argument.start);
            CHECK(tree.types[effect->error_type].span.end == effect->argument.end);
        }
    }
    CHECK(error_atoms == 3);
    if (tree.item_count == 2 && tree.items[1].first_effect < tree.effect_count) {
        const BoneEffect *first = &tree.effects[tree.items[1].first_effect];
        CHECK(first->is_fails && span_text_equal(&source, first->span, "fails<E>"));
        const BoneEffect *second = first->next < tree.effect_count
            ? &tree.effects[first->next] : first;
        CHECK(second->is_fails && span_text_equal(&source, second->span, "fails<Int64>"));
        const BoneEffect *third = second->next < tree.effect_count
            ? &tree.effects[second->next] : second;
        CHECK(!third->is_fails && span_text_equal(&source, third->name, "panic"));
        CHECK(third->next == BONE_AST_NONE);
    }

    /* requires, ensures, then the `fails` clause with its four lines. */
    CHECK(tree.contract_clause_count == 3);
    CHECK(tree.contract_condition_count == 6);
    if (tree.contract_clause_count == 3 && tree.contract_condition_count == 6) {
        CHECK(tree.contract_clauses[0].kind == BONE_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[1].kind == BONE_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[2].kind == BONE_CONTRACT_FAILS);
        CHECK(tree.contract_clauses[2].first_condition == 2);
        /* Guards and error patterns alternate: a guard has an error and a
           condition, a pattern line only its pattern. */
        static const char *const lines[4] = {
            "E.a(y) when y > 5", "a(n)", "3 when y == 3", "_",
        };
        static const char *const errors[4] = {"E.a(y)", NULL, "3", NULL};
        static const char *const conditions[4] = {"y > 5", NULL, "y == 3", NULL};
        static const char *const patterns[4] = {NULL, "a(n)", NULL, "_"};
        for (size_t line = 0; line < 4; ++line) {
            const BoneContractCondition *condition = &tree.contract_conditions[2 + line];
            CHECK(condition->owner_clause == 2);
            CHECK(condition->next == (line == 3 ? BONE_AST_NONE : 3 + line));
            CHECK(span_text_equal(&source, condition->span, lines[line]));
            if (errors[line] != NULL) {
                CHECK(condition->pattern == BONE_AST_NONE);
                CHECK(condition->error < tree.expression_count);
                CHECK(condition->expression < tree.expression_count);
                if (condition->error < tree.expression_count
                    && condition->expression < tree.expression_count) {
                    CHECK(span_text_equal(&source,
                        tree.expressions[condition->error].span, errors[line]));
                    CHECK(span_text_equal(&source,
                        tree.expressions[condition->expression].span, conditions[line]));
                }
            } else {
                CHECK(condition->error == BONE_AST_NONE);
                CHECK(condition->expression == BONE_AST_NONE);
                CHECK(condition->pattern < tree.pattern_count);
                if (condition->pattern < tree.pattern_count) {
                    CHECK(span_text_equal(&source,
                        tree.patterns[condition->pattern].span, patterns[line]));
                }
            }
        }
        if (tree.contract_conditions[2].error < tree.expression_count) {
            CHECK(tree.expressions[tree.contract_conditions[2].error].kind
                == BONE_EXPR_CALL);
        }
        if (tree.contract_conditions[3].pattern < tree.pattern_count) {
            const BonePattern *payload
                = &tree.patterns[tree.contract_conditions[3].pattern];
            CHECK(payload->kind == BONE_PATTERN_VARIANT);
            CHECK(payload->first_binding != BONE_AST_NONE);
            CHECK(!payload->has_type);
        }
        if (tree.contract_conditions[5].pattern < tree.pattern_count) {
            CHECK(tree.patterns[tree.contract_conditions[5].pattern].kind
                == BONE_PATTERN_WILDCARD);
        }
    }

    size_t fail_statements = 0;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind != BONE_STATEMENT_FAIL) continue;
        ++fail_statements;
        BoneExprId error = tree.statements[index].as.fail_statement.error;
        CHECK(error < tree.expression_count);
        CHECK(tree.statements[index].span.start < tree.expressions[error].span.start);
        CHECK(tree.statements[index].span.end == tree.expressions[error].span.end);
    }
    CHECK(fail_statements == 2);

    size_t plain = 0;
    size_t recovered = 0;
    size_t arms = 0;
    size_t guards = 0;
    BoneExprId recovered_try = BONE_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const BoneExpr *expression = &tree.expressions[index];
        if (expression->kind != BONE_EXPR_TRY) continue;
        CHECK(tree.expressions[expression->as.try_expr.call].kind == BONE_EXPR_CALL);
        CHECK(expression->span.start
            < tree.expressions[expression->as.try_expr.call].span.start);
        if (!expression->as.try_expr.has_recover) {
            ++plain;
            CHECK(expression->as.try_expr.first_arm == BONE_AST_NONE);
            CHECK(expression->span.end
                == tree.expressions[expression->as.try_expr.call].span.end);
            continue;
        }
        ++recovered;
        recovered_try = index;
        size_t steps = 0;
        for (BoneMatchArmId arm = expression->as.try_expr.first_arm;
            arm != BONE_AST_NONE && arm < tree.match_arm_count
                && steps++ < tree.match_arm_count;
            arm = tree.match_arms[arm].next) {
            ++arms;
            guards += tree.match_arms[arm].guard != BONE_AST_NONE ? 1 : 0;
            CHECK(tree.match_arms[arm].pattern < tree.pattern_count);
            CHECK(tree.match_arms[arm].value < tree.expression_count);
        }
    }
    CHECK(plain == 1);
    CHECK(recovered == 2);
    CHECK(arms == 4);
    CHECK(guards == 1);
    /* `try` binds tighter than `+`: the sum's operands are the tries. */
    CHECK(tree.expressions[recovered_try].span.end < source.length);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* Finds the `fails` clause of the only function that has one. */
static BoneContractClauseId find_fails_clause(const BoneSyntaxTree *tree) {
    for (size_t index = 0; index < tree->contract_clause_count; ++index) {
        if (tree->contract_clauses[index].kind == BONE_CONTRACT_FAILS) return index;
    }
    return BONE_AST_NONE;
}

static void test_fails_guard_lines(void) {
    static const char source_text[] =
        "module guards\n"
        "enum E { a(n: Int64), b }\n"
        "record R { code: Int64 }\n"
        "function f(x: Int64, y: Int64) -> Int64\n"
        "effects { fails<E>, fails<(Int64, Int64)>, fails<Int64>, fails<R> }\n"
        "fails {\n"
        "    b\n"
        "    -1 when x < 0\n"
        "    (x, y) when x > y\n"
        "    -2 when x == 1\n"
        "    R { code = x } when x == 7\n"
        "    (E.b) when y == 0\n"
        "    a(_)\n"
        "    E.a(x) when y > 1, _\n"
        "}\n"
        "{ return x }\n";
    /* Per line: its text, the error and condition of a guard, or the
       pattern of a pattern line. */
    static const struct {
        const char *line;
        const char *error;
        const char *condition;
        const char *pattern;
    } expected[] = {
        {"b", NULL, NULL, "b"},
        {"-1 when x < 0", "-1", "x < 0", NULL},
        {"(x, y) when x > y", "(x, y)", "x > y", NULL},
        {"-2 when x == 1", "-2", "x == 1", NULL},
        {"R { code = x } when x == 7", "R { code = x }", "x == 7", NULL},
        /* Parentheses group the error; the expression is what they hold. */
        {"(E.b) when y == 0", "E.b", "y == 0", NULL},
        {"a(_)", NULL, NULL, "a(_)"},
        {"E.a(x) when y > 1", "E.a(x)", "y > 1", NULL},
        {"_", NULL, NULL, "_"},
    };
    static const size_t expected_count = sizeof expected / sizeof expected[0];
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "guards.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    BoneContractClauseId clause = find_fails_clause(&tree);
    CHECK(clause != BONE_AST_NONE);
    size_t line = 0;
    BoneContractConditionId first_guard = BONE_AST_NONE;
    BoneContractConditionId first_pattern = BONE_AST_NONE;
    for (BoneContractConditionId condition_id = clause == BONE_AST_NONE
            ? BONE_AST_NONE : tree.contract_clauses[clause].first_condition;
        condition_id != BONE_AST_NONE && condition_id < tree.contract_condition_count
            && line < expected_count;
        condition_id = tree.contract_conditions[condition_id].next, ++line) {
        const BoneContractCondition *condition = &tree.contract_conditions[condition_id];
        CHECK(span_text_equal(&source, condition->span, expected[line].line));
        if (expected[line].error != NULL) {
            if (first_guard == BONE_AST_NONE) first_guard = condition_id;
            CHECK(condition->pattern == BONE_AST_NONE);
            CHECK(condition->error < tree.expression_count);
            CHECK(condition->expression < tree.expression_count);
            if (condition->error < tree.expression_count
                && condition->expression < tree.expression_count) {
                CHECK(span_text_equal(&source,
                    tree.expressions[condition->error].span, expected[line].error));
                CHECK(span_text_equal(&source,
                    tree.expressions[condition->expression].span,
                    expected[line].condition));
                CHECK(condition->span.start <= tree.expressions[condition->error].span.start);
                CHECK(condition->span.end
                    == tree.expressions[condition->expression].span.end);
            }
        } else {
            if (first_pattern == BONE_AST_NONE) first_pattern = condition_id;
            CHECK(condition->error == BONE_AST_NONE);
            CHECK(condition->expression == BONE_AST_NONE);
            CHECK(condition->pattern < tree.pattern_count);
            if (condition->pattern < tree.pattern_count) {
                CHECK(span_text_equal(&source,
                    tree.patterns[condition->pattern].span, expected[line].pattern));
                CHECK(!tree.patterns[condition->pattern].has_type);
            }
        }
    }
    CHECK(line == expected_count);
    /* The kinds of the errors: a tuple, a record literal, a variant call. */
    for (BoneContractConditionId condition_id = first_guard;
        condition_id != BONE_AST_NONE && condition_id < tree.contract_condition_count;
        condition_id = tree.contract_conditions[condition_id].next) {
        BoneExprId error = tree.contract_conditions[condition_id].error;
        if (error >= tree.expression_count) continue;
        if (span_text_equal(&source, tree.expressions[error].span, "(x, y)")) {
            CHECK(tree.expressions[error].kind == BONE_EXPR_TUPLE);
        } else if (span_text_equal(&source, tree.expressions[error].span, "R { code = x }")) {
            CHECK(tree.expressions[error].kind == BONE_EXPR_RECORD);
        } else if (span_text_equal(&source, tree.expressions[error].span, "E.a(x)")) {
            CHECK(tree.expressions[error].kind == BONE_EXPR_CALL);
        }
    }
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* The arm of the only `try … recover` whose pattern starts with `text`. */
static const BoneMatchArm *find_recover_arm(
    const BoneSource *source,
    const BoneSyntaxTree *tree,
    const char *text
) {
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const BoneExpr *expression = &tree->expressions[index];
        if (expression->kind != BONE_EXPR_TRY) continue;
        for (BoneMatchArmId arm = expression->as.try_expr.first_arm;
            arm != BONE_AST_NONE && arm < tree->match_arm_count;
            arm = tree->match_arms[arm].next) {
            const BonePattern *pattern = &tree->patterns[tree->match_arms[arm].pattern];
            if (span_text_equal(source, pattern->span, text)) return &tree->match_arms[arm];
        }
    }
    return NULL;
}

static void test_recover_typed_patterns(void) {
    static const char source_text[] =
        "module typed\n"
        "enum E { a(n: Int64), b }\n"
        "function g(x: Int64) -> Int64 effects { fails<E>, fails<Text> } { return x }\n"
        "function f(x: Int64) -> Int64 {\n"
        "    let first = try g(x) recover {\n"
        "        whole: E => 1\n"
        "        _: Text => 2\n"
        "        () => 3\n"
        "        pair: (Int64, Text) => 4\n"
        "        missing: Option<Int64> => 5\n"
        "        b => 6\n"
        "        a(n) => n\n"
        "    }\n"
        "    return match x { value => value }\n"
        "}\n";
    /* Per typed arm: its pattern, kind, name and written type. */
    static const struct {
        const char *pattern;
        BonePatternKind kind;
        const char *name;
        const char *type;
    } expected[] = {
        {"whole: E", BONE_PATTERN_BINDING, "whole", "E"},
        {"_: Text", BONE_PATTERN_BINDING, "_", "Text"},
        {"()", BONE_PATTERN_WILDCARD, NULL, "()"},
        {"pair: (Int64, Text)", BONE_PATTERN_BINDING, "pair", "(Int64, Text)"},
        {"missing: Option<Int64>", BONE_PATTERN_BINDING, "missing", "Option<Int64>"},
    };
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "typed.bone", source_text));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    if (bone_diagnostics_has_errors(&diagnostics)) {
        bone_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    for (size_t index = 0; index < sizeof expected / sizeof expected[0]; ++index) {
        const BoneMatchArm *arm = find_recover_arm(&source, &tree, expected[index].pattern);
        CHECK(arm != NULL);
        if (arm == NULL) continue;
        const BonePattern *pattern = &tree.patterns[arm->pattern];
        CHECK(pattern->kind == expected[index].kind);
        CHECK(pattern->has_type);
        CHECK(pattern->first_binding == BONE_AST_NONE);
        CHECK(arm->span.start == pattern->span.start);
        if (expected[index].name != NULL) {
            CHECK(span_text_equal(&source, pattern->name, expected[index].name));
        } else {
            CHECK(pattern->name.start == 0 && pattern->name.end == 0);
        }
        CHECK(pattern->type_id < tree.type_count);
        if (pattern->type_id < tree.type_count) {
            CHECK(span_text_equal(&source, tree.types[pattern->type_id].span,
                expected[index].type));
            CHECK(tree.types[pattern->type_id].span.end == pattern->span.end);
        }
    }
    /* Untyped arms are as before. */
    const BoneMatchArm *variant = find_recover_arm(&source, &tree, "a(n)");
    const BoneMatchArm *bare = find_recover_arm(&source, &tree, "b");
    CHECK(variant != NULL && bare != NULL);
    if (bare != NULL) CHECK(!tree.patterns[bare->pattern].has_type);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    /* `name: Type` is not a pattern of a match arm. */
    CHECK(parse_diagnostic_count(
        "module typed_match\n"
        "function f(x: Int64) -> Int64 { return match x { value: Int64 => value } }\n",
        "BONE-PARSE-001") == 1);
}

static void test_failure_effect_diagnostics(void) {
    /* Clauses come as effects, requires, ensures, fails, each at most once. */
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function ordered(value: Int64) -> Bool effects { fails<Int64> }\n"
        "requires { true } ensures { true } fails { Int64 } { return true }\n",
        "BONE-PARSE-009") == 0);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 } ensures { true }\n"
        "{ return true }\n",
        "BONE-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 } requires { true }\n"
        "{ return true }\n",
        "BONE-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 }\n"
        "effects { fails<Int64> } { return true }\n",
        "BONE-PARSE-009") == 1);
    /* `authority` comes before every other clause. */
    CHECK(parse_diagnostic_count(
        "module order\n"
        "capability Files { operation read() -> Int64 }\n"
        "function late(files: capability Files) -> capability Files effects { pure }\n"
        "authority { result derives_from files } { return files }\n",
        "BONE-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "capability Files { operation read() -> Int64 }\n"
        "function first(files: capability Files) -> capability Files\n"
        "authority { result derives_from files } effects { pure } { return files }\n",
        "BONE-PARSE-009") == 0);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function twice(value: Int64) -> Bool effects { fails<Int64> }\n"
        "fails { Int64 } fails { Int64 } { return true }\n",
        "BONE-PARSE-008") == 1);

    /* `try` goes directly before a call, and `recover` needs an arm. */
    static const char misplaced_try[] =
        "module tries\n"
        "function f(x: Int64) -> Int64 {\n"
        "    let a = try x\n"
        "    let b = try f(x) recover { }\n"
        "    let c = try f(x).y\n"
        "    let d = try f(x) + 1\n"
        "    let e = try x.f(1) recover { _ if x > 0 => 1, Int64 => 2 }\n"
        "    return 1\n"
        "}\n";
    CHECK(parse_diagnostic_count(misplaced_try, "BONE-PARSE-027") == 3);
    CHECK(parse_diagnostic_count(misplaced_try, "BONE-PARSE-011") == 0);
    CHECK(parse_diagnostic_count(
        "module tries\n"
        "function f(x: Int64) -> Int64 { return try f(x) recover { Int64 => } }\n",
        "BONE-PARSE-011") == 1);

    /* The condition and the error of a guard see the entry state only. */
    CHECK(parse_diagnostic_count(
        "module entry_state\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when result == 1, 2 when old(value) == 1 } { return 1 }\n",
        "BONE-PARSE-017") == 2);
    CHECK(parse_diagnostic_count(
        "module entry_state\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { result when value > 1, old(value) when value > 2 } { return 1 }\n",
        "BONE-PARSE-017") == 2);
    CHECK(parse_diagnostic_count(
        "module separators\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when value > 0 Int64 } { return 1 }\n",
        "BONE-PARSE-017") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_condition\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when } { return 1 }\n",
        "BONE-PARSE-011") == 1);
    /* A line that is not exactly a pattern is a guard and needs `when`. */
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { value + 1 } { return 1 }\n",
        "BONE-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "enum E { a }\n"
        "function f(value: Int64) -> Int64 effects { fails<E> }\n"
        "fails { E.a } { return 1 }\n",
        "BONE-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { Int64 Int64 } { return 1 }\n",
        "BONE-PARSE-001") == 1);
    /* A new line that has a `when` starts the next guard even when it
       begins with `(`, also after a pattern line that is a bare name. */
    CHECK(parse_diagnostic_count(
        "module tuple_guard_after_name\n"
        "enum E { b }\n"
        "function f(x: Int64, y: Int64) -> Int64\n"
        "effects { fails<E>, fails<(Int64, Int64)> }\n"
        "fails {\n"
        "    b\n"
        "    (x, y) when x > y\n"
        "} { return x }\n",
        "BONE-PARSE-001") == 0);
    CHECK(parse_diagnostic_count(
        "module pattern_lines\n"
        "enum E { a(n: Int64), b }\n"
        "function f(value: Int64) -> Int64 effects { fails<E> }\n"
        "fails { a(_), b } { return 1 }\n",
        "BONE-PARSE-001") == 0);
    /* `when` belongs to `fails` lines; the removed outcome qualifiers are
       no longer contract syntax. */
    CHECK(parse_diagnostic_count(
        "module foreign_when\n"
        "function f(value: Int64) -> Int64 requires { value > 0 when true } { return 1 }\n",
        "BONE-PARSE-017") >= 1);
    CHECK(parse_diagnostic_count(
        "module qualifiers\n"
        "function f(value: Int64) -> Int64 ensures { success => true } { return 1 }\n",
        "BONE-PARSE-017") >= 1);
    /* A refinement's `fails` takes the error a failed construction fails
       with; it cannot be left empty or run into the next declaration. */
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n",
        "BONE-PARSE-011") == 1);
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n"
        "function f() -> Int64 { return 1 }\n",
        "BONE-PARSE-011") == 1);
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n"
        "type Q = distinct Int64\n",
        "BONE-PARSE-011") == 1);
    CHECK(parse_has_code(
        "module refinement\n"
        "enum E { negative }\n"
        "type P = refined Int64 where self >= 0 fails E.negative\n",
        NULL));

    /* `fails` needs its error type, and `fail` its error. */
    CHECK(parse_diagnostic_count(
        "module atom\nfunction f() -> Int64 effects { fails } { return 1 }\n",
        "BONE-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module atom\nfunction f() -> Int64 effects { fails<> } { return 1 }\n",
        "BONE-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module statement\nfunction f() -> Int64 { fail }\n",
        "BONE-PARSE-011") == 1);
    /* A predicate has no statements that leave the function. */
    CHECK(parse_diagnostic_count(
        "module predicate\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "requires { if value > 0 { true } else { fail 1 } } { return 1 }\n",
        "BONE-PARSE-022") == 1);

    /* The five new words are reserved everywhere a name is expected. */
    static const char *const words[5] = {"fail", "try", "recover", "fails", "when"};
    for (size_t word = 0; word < 5; ++word) {
        char text[256];
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction %s() -> Int64 { return 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f(%s: Int64) -> Int64 { return 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nrecord R { %s: Int64 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f() -> Int64 { let %s = 1\nreturn 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") >= 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f(x: Int64) -> Int64 { return x.%s }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 1);
    }

    /* A malformed hexadecimal literal is one token and one diagnostic. */
    static const char *const malformed[] = {"0x", "0xg", "0x_1", "0x1_", "0x1__2", "0x12z"};
    for (size_t index = 0; index < sizeof(malformed) / sizeof(malformed[0]); ++index) {
        char text[128];
        (void)snprintf(text, sizeof(text),
            "module hex\nfunction f() -> Int64 { return %s }\n", malformed[index]);
        CHECK(parse_diagnostic_count(text, "BONE-LEX-004") == 1);
    }
    CHECK(parse_diagnostic_count(
        "module hex\nfunction f() -> Int64 { return 0x0 + 0xFF_ff + 0x1_2_3 }\n",
        "BONE-LEX-004") == 0);

    /* A literal's bytes are well-formed UTF-8: no stray continuation byte,
       overlong encoding, surrogate or truncated sequence. */
    static const char *const ill_formed[] = {"a\xff", "\x80", "\xc0\xaf", "\xed\xa0\x80",
        "\xe2\x82", "\xf4\x90\x80\x80"};
    for (size_t index = 0; index < sizeof(ill_formed) / sizeof(ill_formed[0]); ++index) {
        char text[128];
        (void)snprintf(text, sizeof(text),
            "module utf\nfunction f() -> Text { return \"%s\" }\n", ill_formed[index]);
        CHECK(parse_diagnostic_count(text, "BONE-LEX-007") >= 1);
    }
    CHECK(parse_diagnostic_count(
        "module utf\nfunction f() -> Text { return \"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\" }\n",
        "BONE-LEX-007") == 0);

    /* A raw text literal is well-formed UTF-8 too, and ends at `)`, its
       delimiter and `"`; `R` before anything but `"` is a name. */
    CHECK(parse_diagnostic_count(
        "module raw\nfunction f() -> Text { return R\"x(\xff)\")x\" }\n", "BONE-LEX-007") == 1);
    CHECK(parse_diagnostic_count(
        "module raw\nfunction f() -> Text { return R\"x(a)\" }\n", "BONE-LEX-002") == 1);
    CHECK(parse_diagnostic_count(
        "module raw\nfunction f(R: Text) -> Text { return R + R\"(\")\" + R }\n", "BONE-LEX-002")
        == 0);

    /* A character literal holds one character or escape. */
    static const char *const characters[] = {"''", "'ab'", "'a", "'e\xcc\x81'"};
    for (size_t index = 0; index < sizeof(characters) / sizeof(characters[0]); ++index) {
        char text[128];
        (void)snprintf(text, sizeof(text),
            "module character\nfunction f() -> Int64 { return %s }\n", characters[index]);
        CHECK(parse_diagnostic_count(text, "BONE-LEX-005") == 1);
    }
    CHECK(parse_diagnostic_count(
        "module character\nfunction f() -> Int64 { return '\\'' + '\"' + '\xc3\xa9' + '\\u{1F600}' }\n",
        "BONE-LEX-005") == 0);

    /* `?` is no token any more. */
    static const char question[] =
        "module question\nfunction f(x: Int64) -> Int64 { return x? }\n";
    CHECK(parse_diagnostic_count(question, "BONE-LEX-001") == 1);
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    CHECK(bone_source_from_text(&source, "question.bone", question));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    size_t invalid = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        if (tokens.items[index].kind != BONE_TOKEN_INVALID) continue;
        ++invalid;
        CHECK(span_text_equal(&source, tokens.items[index].span, "?"));
    }
    CHECK(invalid == 1);
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(span_text_equal(&source, diagnostics.items[0].span, "?"));
    }
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

static void test_tuple_syntax(void) {
    static const char valid[] =
        "module tuples\n"
        "function pair(value: Int64, flag: Bool) -> ((Int64, Bool,), ()) {\n"
        "let grouped = (((value)))\n"
        "let nested = ((grouped, flag,), ((), value))\n"
        "let projected = nested.0.1\n"
        "return (projected, (),)\n"
        "}\n"
        "function wide(value: Int64) -> Int64 { return "
        "(value,value,value,value,value,value,value,value,"
        "value,value,value,value,value,value,value,value,).15 }\n";
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    CHECK(bone_source_from_text(&source, "tuples.bone", valid));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);

    size_t tuples = 0;
    size_t numeric_fields = 0;
    BoneExprId first_tuple = BONE_AST_NONE;
    BoneExprId second_tuple = BONE_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const BoneExpr *expression = &tree.expressions[index];
        if (expression->kind == BONE_EXPR_TUPLE) {
            if (first_tuple == BONE_AST_NONE) first_tuple = index;
            else if (second_tuple == BONE_AST_NONE) second_tuple = index;
            ++tuples;
        } else if (expression->kind == BONE_EXPR_FIELD
            && (span_text_equal(&source, expression->as.field.name, "0")
                || span_text_equal(&source, expression->as.field.name, "1")
                || span_text_equal(&source, expression->as.field.name, "15"))) {
            ++numeric_fields;
        }
    }
    CHECK(tuples == 5);
    CHECK(numeric_fields == 3);
    size_t tuple_types = 0;
    BoneTypeId first_tuple_type = BONE_AST_NONE;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind == BONE_SYNTAX_TYPE_TUPLE) {
            if (first_tuple_type == BONE_AST_NONE) first_tuple_type = index;
            ++tuple_types;
        }
    }
    CHECK(tuple_types == 2);

    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);

    static const char malformed[] =
        "module bad_tuples\n"
        "function expression_singleton() -> () { let bad = (1,) }\n"
        "function type_singleton(value: (Int64,)) -> () {}\n"
        "function named(value: (left: Int64, Bool)) -> () { let bad = (left = 1, 2) }\n"
        "function too_many() -> () { let bad = "
        "(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17) }\n"
        "function too_many_types(value: "
        "(Int64,Int64,Int64,Int64,Int64,Int64,Int64,Int64,Int64,"
        "Int64,Int64,Int64,Int64,Int64,Int64,Int64,Int64)) -> () {}\n"
        "function leading_zero(value: (Int64, Int64)) -> Int64 { return value.00 }\n"
        "function delimiter() -> () { let bad = (1, 2] }\n"
        "function recovered() -> () { let good = (1, 2,) }\n";
    CHECK(bone_source_from_text(&source, "bad_tuples.bone", malformed));
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&tree);
    CHECK(bone_lex(&source, &tokens, &diagnostics));
    CHECK(bone_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    size_t tuple_errors = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        tuple_errors += strcmp(diagnostics.items[index].code, "BONE-PARSE-024") == 0;
    }
    CHECK(tuple_errors >= 7);
    bool recovered = false;
    for (size_t index = 0; index < tree.item_count; ++index) {
        recovered = recovered || span_text_equal(&source, tree.items[index].name, "recovered");
    }
    CHECK(recovered);
    bone_syntax_tree_free(&tree);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
}

/* A parsed source whose first item is a function: the data layer tests look
   at the statements of its body in order. */
typedef struct {
    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree tree;
    bool clean;
} DataParse;

static void data_parse_open(DataParse *parse, const char *text) {
    CHECK(bone_source_from_text(&parse->source, "data.bone", text));
    bone_tokens_init(&parse->tokens);
    bone_diagnostics_init(&parse->diagnostics);
    bone_syntax_tree_init(&parse->tree);
    CHECK(bone_lex(&parse->source, &parse->tokens, &parse->diagnostics));
    bone_parse(&parse->source, &parse->tokens, &parse->tree, &parse->diagnostics);
    parse->clean = !bone_diagnostics_has_errors(&parse->diagnostics);
    if (parse->clean) {
        check_ast_links(&parse->tree);
    }
}

static void data_parse_close(DataParse *parse) {
    bone_syntax_tree_free(&parse->tree);
    bone_diagnostics_free(&parse->diagnostics);
    bone_tokens_free(&parse->tokens);
    bone_source_free(&parse->source);
}

/* The statement at a position in the body of the first item, or NULL. */
static const BoneStatement *data_statement(const DataParse *parse, size_t position) {
    if (parse->tree.item_count == 0) return NULL;
    BoneExprId body = parse->tree.items[0].body;
    if (body >= parse->tree.expression_count
        || parse->tree.expressions[body].kind != BONE_EXPR_BLOCK) return NULL;
    BoneStatementId id = parse->tree.expressions[body].as.block.first_statement;
    for (size_t index = 0; index < position && id != BONE_AST_NONE; ++index) {
        id = parse->tree.statements[id].next;
    }
    return id < parse->tree.statement_count ? &parse->tree.statements[id] : NULL;
}

/* The value of the `let` at a position in the body of the first item. */
static const BoneExpr *data_let_value(const DataParse *parse, size_t position) {
    const BoneStatement *statement = data_statement(parse, position);
    if (statement == NULL || (statement->kind != BONE_STATEMENT_LET
            && statement->kind != BONE_STATEMENT_VAR)) return NULL;
    BoneExprId value = statement->as.let_statement.value;
    return value < parse->tree.expression_count ? &parse->tree.expressions[value] : NULL;
}

static size_t data_argument_count(const BoneSyntaxTree *tree, BoneArgumentId first) {
    size_t count = 0;
    for (BoneArgumentId id = first; id != BONE_AST_NONE && count <= tree->argument_count;
        id = tree->arguments[id].next) ++count;
    return count;
}

static bool data_is_path(const DataParse *parse, BoneExprId id, const char *name) {
    return id < parse->tree.expression_count
        && parse->tree.expressions[id].kind == BONE_EXPR_PATH
        && span_text_equal(&parse->source, parse->tree.expressions[id].span, name);
}

static void test_collection_literal_syntax(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module lists\n"
        "function f(a: Int64, b: Int64) -> () {\n"
        "    let pair = [a, b]\n"
        "    let empty: List<Int64> = []\n"
        "    let stock = [\"apple\": a, \"pear\": b]\n"
        "    let none: Map<Text, Int64> = [:]\n"
        "    let trailing = [\n"
        "        a,\n"
        "        b,\n"
        "    ]\n"
        "}\n");
    CHECK(parse.clean);
    const BoneExpr *pair = data_let_value(&parse, 0);
    CHECK(pair != NULL && pair->kind == BONE_EXPR_COLLECTION);
    if (pair != NULL && pair->kind == BONE_EXPR_COLLECTION) {
        CHECK(!pair->as.collection.is_map);
        CHECK(data_argument_count(&parse.tree, pair->as.collection.first_element) == 2);
        BoneArgumentId first = pair->as.collection.first_element;
        CHECK(data_is_path(&parse, parse.tree.arguments[first].value, "a"));
        CHECK(data_is_path(&parse,
            parse.tree.arguments[parse.tree.arguments[first].next].value, "b"));
        CHECK(span_text_equal(&parse.source, pair->span, "[a, b]"));
    }
    const BoneExpr *empty = data_let_value(&parse, 1);
    CHECK(empty != NULL && empty->kind == BONE_EXPR_COLLECTION);
    if (empty != NULL && empty->kind == BONE_EXPR_COLLECTION) {
        CHECK(!empty->as.collection.is_map);
        CHECK(empty->as.collection.first_element == BONE_AST_NONE);
    }
    /* A map's arguments alternate key and value. */
    const BoneExpr *stock = data_let_value(&parse, 2);
    CHECK(stock != NULL && stock->kind == BONE_EXPR_COLLECTION);
    if (stock != NULL && stock->kind == BONE_EXPR_COLLECTION) {
        CHECK(stock->as.collection.is_map);
        CHECK(data_argument_count(&parse.tree, stock->as.collection.first_element) == 4);
        BoneArgumentId key = stock->as.collection.first_element;
        BoneArgumentId value = parse.tree.arguments[key].next;
        CHECK(parse.tree.expressions[parse.tree.arguments[key].value].kind
            == BONE_EXPR_STRING);
        CHECK(data_is_path(&parse, parse.tree.arguments[value].value, "a"));
    }
    const BoneExpr *none = data_let_value(&parse, 3);
    CHECK(none != NULL && none->kind == BONE_EXPR_COLLECTION);
    if (none != NULL && none->kind == BONE_EXPR_COLLECTION) {
        CHECK(none->as.collection.is_map);
        CHECK(none->as.collection.first_element == BONE_AST_NONE);
    }
    const BoneExpr *trailing = data_let_value(&parse, 4);
    CHECK(trailing != NULL && trailing->kind == BONE_EXPR_COLLECTION);
    if (trailing != NULL && trailing->kind == BONE_EXPR_COLLECTION) {
        CHECK(data_argument_count(&parse.tree, trailing->as.collection.first_element) == 2);
    }
    data_parse_close(&parse);

    /* One literal cannot mix list elements and map entries. */
    CHECK(parse_has_code("module mixed\nfunction f() -> () { let bad = [1, 2: 3] }\n",
        "BONE-PARSE-029"));
    CHECK(parse_has_code("module mixed\nfunction f() -> () { let bad = [1: 2, 3] }\n",
        "BONE-PARSE-029"));
}

static void test_index_syntax(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module indexing\n"
        "function f(xs: List<Int64>, grid: List<List<Int64>>, i: Int64, r: Int64, c: Int64)"
        " -> () {\n"
        "    let one = xs[i]\n"
        "    let cell = grid[r][c]\n"
        "    let shifted = xs[i + 1]\n"
        "}\n");
    CHECK(parse.clean);
    const BoneExpr *one = data_let_value(&parse, 0);
    CHECK(one != NULL && one->kind == BONE_EXPR_BINARY
        && one->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET);
    if (one != NULL && one->kind == BONE_EXPR_BINARY) {
        CHECK(data_is_path(&parse, one->as.binary.left, "xs"));
        CHECK(data_is_path(&parse, one->as.binary.right, "i"));
        CHECK(span_text_equal(&parse.source, one->span, "xs[i]"));
    }
    /* `grid[r][c]` indexes the result of `grid[r]`. */
    const BoneExpr *cell = data_let_value(&parse, 1);
    CHECK(cell != NULL && cell->kind == BONE_EXPR_BINARY
        && cell->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET);
    if (cell != NULL && cell->kind == BONE_EXPR_BINARY) {
        CHECK(data_is_path(&parse, cell->as.binary.right, "c"));
        const BoneExpr *row = &parse.tree.expressions[cell->as.binary.left];
        CHECK(row->kind == BONE_EXPR_BINARY
            && row->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET);
        if (row->kind == BONE_EXPR_BINARY) {
            CHECK(data_is_path(&parse, row->as.binary.left, "grid"));
            CHECK(data_is_path(&parse, row->as.binary.right, "r"));
        }
    }
    const BoneExpr *shifted = data_let_value(&parse, 2);
    CHECK(shifted != NULL && shifted->kind == BONE_EXPR_BINARY
        && shifted->as.binary.operator_kind == BONE_TOKEN_LEFT_BRACKET);
    if (shifted != NULL && shifted->kind == BONE_EXPR_BINARY) {
        const BoneExpr *index = &parse.tree.expressions[shifted->as.binary.right];
        CHECK(index->kind == BONE_EXPR_BINARY && index->as.binary.operator_kind == BONE_TOKEN_PLUS);
    }
    data_parse_close(&parse);

    /* A `[` on a new line starts a list literal, not an index. */
    data_parse_open(&parse,
        "module lines\n"
        "function f(xs: List<Int64>) -> () {\n"
        "    xs\n"
        "    [1, 2]\n"
        "}\n");
    const BoneStatement *first = data_statement(&parse, 0);
    const BoneStatement *second = data_statement(&parse, 1);
    CHECK(first != NULL && first->kind == BONE_STATEMENT_EXPRESSION
        && data_is_path(&parse, first->as.expression, "xs"));
    CHECK(second != NULL && second->kind == BONE_STATEMENT_EXPRESSION
        && second->as.expression < parse.tree.expression_count
        && parse.tree.expressions[second->as.expression].kind == BONE_EXPR_COLLECTION);
    data_parse_close(&parse);
}

/* The diagnostic with a code, or NULL. */
static const BoneDiagnostic *data_diagnostic(const DataParse *parse, const char *code) {
    for (size_t index = 0; index < parse->diagnostics.count; ++index) {
        if (strcmp(parse->diagnostics.items[index].code, code) == 0) {
            return &parse->diagnostics.items[index];
        }
    }
    return NULL;
}

/* A `(` or `{` that begins a line never continues the expression before it. */
static void test_newline_before_paren_and_brace(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module lines\n"
        "function f(g: Int64) -> (Int64, Int64) {\n"
        "    g\n"
        "    (1, 2)\n"
        "}\n");
    CHECK(parse.clean);
    const BoneStatement *first = data_statement(&parse, 0);
    const BoneStatement *second = data_statement(&parse, 1);
    CHECK(first != NULL && first->kind == BONE_STATEMENT_EXPRESSION
        && data_is_path(&parse, first->as.expression, "g"));
    CHECK(second != NULL && second->kind == BONE_STATEMENT_EXPRESSION
        && second->as.expression < parse.tree.expression_count
        && parse.tree.expressions[second->as.expression].kind == BONE_EXPR_TUPLE);
    data_parse_close(&parse);

    /* Inside brackets too: the `(` does not continue `g` as a call. */
    static const char inside[] =
        "module lines\n"
        "function f(g: Int64) -> Int64 {\n"
        "    return f(g\n"
        "    (1))\n"
        "}\n";
    data_parse_open(&parse, inside);
    const BoneDiagnostic *separator = data_diagnostic(&parse, "BONE-PARSE-001");
    CHECK(separator != NULL && separator->span.start == (size_t)(strstr(inside, "(1)") - inside));
    data_parse_close(&parse);

    /* A block statement may follow a statement that ends in a name. */
    data_parse_open(&parse,
        "module lines\n"
        "function f(y: Int64) -> () {\n"
        "    var x = 0\n"
        "    x = y\n"
        "    {\n"
        "        x += 1\n"
        "    }\n"
        "}\n");
    CHECK(parse.clean);
    const BoneStatement *assignment = data_statement(&parse, 1);
    const BoneStatement *block = data_statement(&parse, 2);
    CHECK(assignment != NULL && assignment->kind == BONE_STATEMENT_ASSIGNMENT
        && data_is_path(&parse, assignment->as.assignment.value, "y"));
    CHECK(block != NULL && block->kind == BONE_STATEMENT_EXPRESSION
        && block->as.expression < parse.tree.expression_count
        && parse.tree.expressions[block->as.expression].kind == BONE_EXPR_BLOCK);
    data_parse_close(&parse);

    /* A `{` on the line after a type name is a block, not a record literal. */
    data_parse_open(&parse,
        "module lines\n"
        "function make() -> Pair {\n"
        "    return Pair\n"
        "    {}\n"
        "}\n"
        "record Pair {}\n");
    CHECK(parse.clean);
    const BoneStatement *returned = data_statement(&parse, 0);
    const BoneStatement *after = data_statement(&parse, 1);
    CHECK(returned != NULL && returned->kind == BONE_STATEMENT_RETURN
        && data_is_path(&parse, returned->as.expression, "Pair"));
    CHECK(after != NULL && after->kind == BONE_STATEMENT_EXPRESSION
        && after->as.expression < parse.tree.expression_count
        && parse.tree.expressions[after->as.expression].kind == BONE_EXPR_BLOCK);
    data_parse_close(&parse);

    /* In a pattern, a `(` on the next line does not continue a variant. */
    static const char arm[] =
        "module lines\n"
        "function f(o: Option<Int64>) -> Int64 {\n"
        "    return match o {\n"
        "        some\n"
        "        (x) => x\n"
        "        _ => 0\n"
        "    }\n"
        "}\n";
    data_parse_open(&parse, arm);
    const BoneDiagnostic *arrow = data_diagnostic(&parse, "BONE-PARSE-001");
    CHECK(arrow != NULL && arrow->span.start == (size_t)(strstr(arm, "(x)") - arm));
    data_parse_close(&parse);
}

/* The iteration of a `for` statement at a position in the first item's body. */
static const BoneExpr *data_for_iteration(const DataParse *parse, size_t position) {
    const BoneStatement *statement = data_statement(parse, position);
    if (statement == NULL || statement->kind != BONE_STATEMENT_FOR
        || statement->as.expression >= parse->tree.expression_count) return NULL;
    const BoneExpr *iteration = &parse->tree.expressions[statement->as.expression];
    return iteration->kind == BONE_EXPR_ITERATION ? iteration : NULL;
}

static void test_for_statement_syntax(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module loops\n"
        "function f(xs: List<Int64>, m: Map<Text, Int64>, a: Int64, b: Int64) -> () {\n"
        "    for x in xs { }\n"
        "    for (k, v) in m { }\n"
        "    for i in a .. b { }\n"
        "    for _ in 0 .. length(xs) - 1 { break }\n"
        "}\n");
    CHECK(parse.clean);
    const BoneExpr *list = data_for_iteration(&parse, 0);
    CHECK(list != NULL);
    if (list != NULL) {
        CHECK(list->as.iteration.kind == BONE_ITERATION_FOR);
        CHECK(data_is_path(&parse, list->as.iteration.source, "xs"));
        CHECK(list->as.iteration.range_end == BONE_AST_NONE);
        const BonePattern *pattern = &parse.tree.patterns[list->as.iteration.pattern];
        CHECK(pattern->kind == BONE_PATTERN_BINDING);
        CHECK(span_text_equal(&parse.source, pattern->name, "x"));
        CHECK(parse.tree.expressions[list->as.iteration.body].kind == BONE_EXPR_BLOCK);
    }
    const BoneExpr *map = data_for_iteration(&parse, 1);
    CHECK(map != NULL);
    if (map != NULL) {
        CHECK(data_is_path(&parse, map->as.iteration.source, "m"));
        const BonePattern *pattern = &parse.tree.patterns[map->as.iteration.pattern];
        CHECK(pattern->kind == BONE_PATTERN_TUPLE);
        CHECK(span_text_equal(&parse.source, pattern->span, "(k, v)"));
    }
    const BoneExpr *range = data_for_iteration(&parse, 2);
    CHECK(range != NULL);
    if (range != NULL) {
        CHECK(data_is_path(&parse, range->as.iteration.source, "a"));
        CHECK(data_is_path(&parse, range->as.iteration.range_end, "b"));
    }
    /* `..` binds loosest: the end bound is the whole `length(xs) - 1`. */
    const BoneExpr *wildcard = data_for_iteration(&parse, 3);
    CHECK(wildcard != NULL);
    if (wildcard != NULL) {
        CHECK(parse.tree.patterns[wildcard->as.iteration.pattern].kind
            == BONE_PATTERN_WILDCARD);
        CHECK(wildcard->as.iteration.range_end < parse.tree.expression_count);
        if (wildcard->as.iteration.range_end < parse.tree.expression_count) {
            const BoneExpr *end = &parse.tree.expressions[wildcard->as.iteration.range_end];
            CHECK(end->kind == BONE_EXPR_BINARY && end->as.binary.operator_kind == BONE_TOKEN_MINUS);
        }
    }
    data_parse_close(&parse);

    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for x xs { } }\n",
        "BONE-PARSE-030"));
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for in xs { } }\n",
        "BONE-PARSE-030"));
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for 1 in xs { } }\n",
        "BONE-PARSE-030"));
}

static void test_quantifier_syntax(void) {
    static const BoneIterationKind kinds[] = {
        BONE_ITERATION_ALL, BONE_ITERATION_ANY, BONE_ITERATION_COUNT, BONE_ITERATION_SUM,
        BONE_ITERATION_ALL, BONE_ITERATION_SUM,
    };
    DataParse parse;
    data_parse_open(&parse,
        "module quantifiers\n"
        "function f(xs: List<Int64>, m: Map<Text, Int64>) -> () {\n"
        "    let every = all x in xs { x > 0 }\n"
        "    let some = any x in xs { x == 1 }\n"
        "    let large = count x in xs { x >= 90 }\n"
        "    let total = sum x in xs { x }\n"
        "    let entries = all (k, v) in m { v >= 0 }\n"
        "    let indexes = sum i in 0 .. length(xs) { xs[i] }\n"
        "}\n");
    CHECK(parse.clean);
    for (size_t position = 0; position < sizeof(kinds) / sizeof(kinds[0]); ++position) {
        const BoneExpr *value = data_let_value(&parse, position);
        CHECK(value != NULL && value->kind == BONE_EXPR_ITERATION);
        if (value == NULL || value->kind != BONE_EXPR_ITERATION) continue;
        CHECK(value->as.iteration.kind == kinds[position]);
        CHECK(parse.tree.expressions[value->as.iteration.body].kind == BONE_EXPR_BLOCK);
        BonePatternKind pattern = parse.tree.patterns[value->as.iteration.pattern].kind;
        CHECK(pattern == (position == 4 ? BONE_PATTERN_TUPLE : BONE_PATTERN_BINDING));
        CHECK((value->as.iteration.range_end != BONE_AST_NONE) == (position == 5));
    }
    data_parse_close(&parse);

    /* A quantifier body and a contract clause are predicates: the statements
       the specification lists are rejected at any depth in them, once, but
       not in the body of a lambda written there. */
    static const char *const statements[] = {
        "return false", "break", "continue", "while true { }", "loop { }",
        "for y in xs { }", "panic \"no\"", "fail E.bad",
    };
    for (size_t index = 0; index < sizeof(statements) / sizeof(statements[0]); ++index) {
        char text[256];
        snprintf(text, sizeof(text),
            "module bad\nfunction f(xs: List<Int64>) -> Bool "
            "{ return all x in xs { %s\nx > 0 } }\n", statements[index]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == 1);
        snprintf(text, sizeof(text),
            "module bad\nfunction f(xs: List<Int64>) -> Bool "
            "{ return all x in xs { if x > 0 { match x { _ => { %s } } }\nx > 0 } }\n",
            statements[index]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == 1);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 0);
        snprintf(text, sizeof(text),
            "module bad\nfunction f(xs: List<Int64>) -> Bool "
            "requires { { if true { %s }\ntrue } } { return true }\n",
            statements[index]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == 1);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 0);
        snprintf(text, sizeof(text),
            "module good\nfunction f(xs: List<Int64>) -> Bool "
            "requires { function() -> Bool { while true { %s } }() } { return true }\n",
            statements[index]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == 0);
        snprintf(text, sizeof(text),
            "module good\nfunction f(xs: List<Int64>) -> Bool "
            "{ return all x in xs { function() -> Bool { while true { %s } }() } }\n",
            statements[index]);
        CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == 0);
        /* A guard and a loop's own clauses are predicates too, also inside
           a loop, where `break` and `continue` would otherwise be allowed. */
        static const char *const places[] = {
            "while true { let y = match 1 { _ if { if true { %s }\ntrue } => 1 } }",
            "while true { let y = try g() recover { _: E if { if true { %s }\ntrue } => 1 } }",
            "while true invariant { { if true { %s }\ntrue } } { }",
            "while true decreases { { if true { %s }\n1 } } { }",
            "while true { let y = match 1 { _ if function() -> Bool { while true { %s } }() => 1 } }",
            "while true invariant { function() -> Bool { while true { %s } }() } { }",
        };
        for (size_t place = 0; place < sizeof(places) / sizeof(places[0]); ++place) {
            char body[160];
            snprintf(body, sizeof(body), places[place], statements[index]);
            snprintf(text, sizeof(text),
                "module m\nfunction f(xs: List<Int64>) -> () { %s }\n", body);
            CHECK(parse_diagnostic_count(text, "BONE-PARSE-022") == (place < 4 ? 1 : 0));
            CHECK(parse_diagnostic_count(text, "BONE-PARSE-001") == 0);
        }
    }
    /* Every other impure statement is left to the contract checks. */
    CHECK(parse_diagnostic_count("module checked\nfunction f() -> Bool "
        "requires { { if true { unreachable }\nrequire true else { }\ntrue } } "
        "{ return true }\n", "BONE-PARSE-022") == 0);
    /* `break` inside a quantifier inside a `for` does not reach the loop. */
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () "
        "{ for y in xs { let b = any x in xs { break\nx > 0 } } }\n", "BONE-PARSE-022"));
}

/* `in`, `all`, `any`, `count` and `sum` are not reserved words. */
static void test_iteration_words_are_names(void) {
    CHECK(parse_has_code(
        "module names\n"
        "function count(all: Int64, any: Int64) -> Int64 { return all + any }\n"
        "function sum(in: Int64) -> Int64 { return in }\n"
        "function f(xs: List<Int64>) -> Int64 {\n"
        "    var count = 0\n"
        "    var sum = count + 1\n"
        "    let in = sum\n"
        "    let all = [in, count]\n"
        "    let any = all[0]\n"
        "    for count in all { sum += count }\n"
        "    return sum + any + count(1, 2)\n"
        "}\n", NULL));
    /* `count (x)` without `in` is a call. */
    DataParse parse;
    data_parse_open(&parse,
        "module calls\n"
        "function f(x: Int64) -> () {\n"
        "    let a = count(x)\n"
        "    let b = sum\n"
        "}\n");
    CHECK(parse.clean);
    const BoneExpr *call = data_let_value(&parse, 0);
    CHECK(call != NULL && call->kind == BONE_EXPR_CALL);
    const BoneExpr *name = data_let_value(&parse, 1);
    CHECK(name != NULL && name->kind == BONE_EXPR_PATH);
    data_parse_close(&parse);
}

/* The pattern of the `let` at a position in the body of the first item. */
static const BonePattern *data_let_pattern(const DataParse *parse, size_t position) {
    const BoneStatement *statement = data_statement(parse, position);
    if (statement == NULL || statement->kind != BONE_STATEMENT_LET
        || statement->as.let_statement.pattern >= parse->tree.pattern_count) return NULL;
    return &parse->tree.patterns[statement->as.let_statement.pattern];
}

static void test_destructuring_syntax(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module shapes\n"
        "function f(p: (Int64, Int64), q: Point, o: Wrapped) -> () {\n"
        "    let (a, b) = p\n"
        "    let Point { x, y = _ } = q\n"
        "    let wrapped(v): Wrapped = o\n"
        "    let c = a\n"
        "    let some(d) = o else { return () }\n"
        "}\n");
    CHECK(parse.clean);
    const BonePattern *tuple = data_let_pattern(&parse, 0);
    CHECK(tuple != NULL && tuple->kind == BONE_PATTERN_TUPLE);
    if (tuple != NULL) {
        CHECK(span_text_equal(&parse.source, tuple->span, "(a, b)"));
        const BonePattern *first = &parse.tree.patterns[
            parse.tree.pattern_bindings[tuple->first_binding].pattern];
        CHECK(first->kind == BONE_PATTERN_BINDING);
    }
    const BonePattern *record = data_let_pattern(&parse, 1);
    CHECK(record != NULL && record->kind == BONE_PATTERN_RECORD);
    const BonePattern *variant = data_let_pattern(&parse, 2);
    CHECK(variant != NULL && variant->kind == BONE_PATTERN_VARIANT);
    const BoneStatement *typed = data_statement(&parse, 2);
    CHECK(typed != NULL && typed->as.let_statement.type_id != BONE_AST_NONE);
    const BoneStatement *plain = data_statement(&parse, 3);
    CHECK(plain != NULL && plain->as.let_statement.pattern == BONE_AST_NONE);
    CHECK(plain != NULL && span_text_equal(&parse.source, plain->as.let_statement.name, "c"));
    CHECK(plain != NULL && plain->as.let_statement.else_block == BONE_AST_NONE);
    const BoneStatement *otherwise = data_statement(&parse, 4);
    CHECK(otherwise != NULL && otherwise->as.let_statement.else_block != BONE_AST_NONE);
    CHECK(otherwise != NULL && span_text_equal(&parse.source, otherwise->span,
        "let some(d) = o else { return () }"));
    data_parse_close(&parse);

    CHECK(parse_has_code("module bad\nfunction f(p: (Int64, Int64)) -> () { var (a, b) = p }\n",
        "BONE-PARSE-032"));
    CHECK(parse_has_code("module bad\nfunction f(q: Point) -> () { var Point { x } = q }\n",
        "BONE-PARSE-032"));

    /* Loop and quantifier headers take tuple and variant patterns. */
    CHECK(parse_has_code("module loops\nfunction f(m: Map<Text, (Int64, Int64)>) -> Bool {\n"
        "    for (k, (a, _)) in m { }\n"
        "    return all some(x) in [Option.some(1)] { x > 0 }\n}\n", NULL));
    CHECK(parse_has_code("module bad\nfunction f(cells: List<Cell>) -> () {\n"
        "    for Cell { row } in cells { }\n}\n", "BONE-PARSE-030"));
    CHECK(parse_diagnostic_count("module bad\nfunction f(cells: List<Cell>) -> () {\n"
        "    for Cell { row } in cells { }\n}\n", "BONE-PARSE-030") == 1);
}

static void test_alternative_syntax(void) {
    DataParse parse;
    data_parse_open(&parse,
        "module shapes\n"
        "function f(p: (Int64, Int64)) -> () {\n"
        "    let (a, 0) | (0, a)\n"
        "        | (a, _) = p\n"
        "    let (b, some(1 | 2)) = q\n"
        "    let (-5 .. -1, c) = r\n"
        "}\n");
    CHECK(parse.clean);
    const BonePattern *top = data_let_pattern(&parse, 0);
    CHECK(top != NULL && top->kind == BONE_PATTERN_OR);
    if (top != NULL) {
        /* One node for the whole line, its alternatives in source order. */
        const char *texts[] = {"(a, 0)", "(0, a)", "(a, _)"};
        size_t count = 0;
        for (BonePatternBindingId child = top->first_binding; child != BONE_AST_NONE;
            child = parse.tree.pattern_bindings[child].next) {
            const BonePattern *alternative
                = &parse.tree.patterns[parse.tree.pattern_bindings[child].pattern];
            CHECK(count < 3 && alternative->kind == BONE_PATTERN_TUPLE
                && span_text_equal(&parse.source, alternative->span, texts[count]));
            ++count;
        }
        CHECK(count == 3);
    }
    const BonePattern *nested = data_let_pattern(&parse, 1);
    CHECK(nested != NULL && nested->kind == BONE_PATTERN_TUPLE);
    /* A range holds its two bounds, each a literal with its sign. */
    const BonePattern *ranged = data_let_pattern(&parse, 2);
    CHECK(ranged != NULL && ranged->kind == BONE_PATTERN_TUPLE);
    if (ranged != NULL) {
        const BonePattern *range = &parse.tree.patterns[
            parse.tree.pattern_bindings[ranged->first_binding].pattern];
        CHECK(range->kind == BONE_PATTERN_RANGE
            && span_text_equal(&parse.source, range->span, "-5 .. -1"));
        BonePatternBindingId low = range->first_binding;
        CHECK(low != BONE_AST_NONE);
        if (low != BONE_AST_NONE) {
            BonePatternBindingId high = parse.tree.pattern_bindings[low].next;
            const BonePattern *low_pattern
                = &parse.tree.patterns[parse.tree.pattern_bindings[low].pattern];
            CHECK(low_pattern->kind == BONE_PATTERN_INTEGER
                && span_text_equal(&parse.source, low_pattern->span, "-5"));
            CHECK(high != BONE_AST_NONE && span_text_equal(&parse.source,
                parse.tree.patterns[parse.tree.pattern_bindings[high].pattern].span, "-1"));
        }
    }
    data_parse_close(&parse);

    CHECK(parse_has_code("module bad\nfunction f(c: Color) -> Int64 {\n"
        "    return match c { red || green => 0\n _ => 1 }\n}\n", "BONE-PARSE-016"));
    CHECK(parse_has_code("module bad\nfunction f(v: Int64, n: Int64) -> Int64 {\n"
        "    return match v { 0 .. n => 0\n _ => 1 }\n}\n", "BONE-PARSE-016"));
    CHECK(parse_has_code("module ok\nfunction f(c: Color, d: Color) -> Bool {\n"
        "    return c is red || d is green | blue\n}\n", NULL));
    CHECK(parse_has_code("module bad\nfunction f(v: Int64) -> Int64 effects { fails<E> }\n"
        "fails {\n    a | b\n}\n{ return v }\n", "BONE-PARSE-016"));
    CHECK(parse_has_code("module bad\nfunction f(v: Int64) -> Int64 {\n"
        "    return try g(v) recover {\n        e: Problem | other => 0\n    }\n}\n",
        "BONE-PARSE-016"));
}

int main(void) {
    test_type_declaration_syntax();
    test_refined_fails_syntax();
    test_sequence_separators();
    test_intrinsic_annotation_placement();
    test_invalid_type_declarations_and_recovery();
    test_callable_access_syntax();
    test_valid_declarations();
    test_retained_imports();
    test_malformed_imports();
    test_generic_syntax_and_comparison_disambiguation();
    test_unsupported_generic_syntax();
    test_effect_row_generic_syntax();
    test_generic_lookahead_recovery_and_spans();
    test_missing_module();
    test_nested_and_unterminated_comments();
    test_clause_order();
    test_structured_contract_syntax();
    test_contract_diagnostics_and_recovery();
    test_bare_return();
    test_binding_tests();
    test_contract_rollback();
    test_capability_contract_rollback();
    test_carriage_return_positions();
    test_type_depth_limit();
    test_declaration_recovery();
    test_expression_ast();
    test_expression_recovery();
    test_nested_record_condition();
    test_expression_depth_limit();
    test_malformed_expression_delimiters();
    test_root_capability_member_body();
    test_derived_capability_syntax();
    test_derived_capability_requires_member_bodies();
    test_failed_function_parameter_rollback();
    test_function_types();
    test_function_type_requires_effects();
    test_function_type_recovery_skips_nested_function();
    test_handle_is_an_identifier();
    test_malformed_handle_expressions();
    test_trait_and_implementation_syntax();
    test_malformed_trait_method_recovery();
    test_trait_method_authority_rejected();
    test_region_and_modify_are_names();
    test_var_requires_initializer();
    test_mutable_statement_syntax();
    test_projected_mutation_frontend();
    test_loop_statement_syntax();
    test_failure_statement_syntax();
    test_failure_effect_syntax();
    test_failure_effect_diagnostics();
    test_fails_guard_lines();
    test_recover_typed_patterns();
    test_tuple_syntax();
    test_recursive_pattern_syntax();
    test_collection_literal_syntax();
    test_index_syntax();
    test_newline_before_paren_and_brace();
    test_for_statement_syntax();
    test_quantifier_syntax();
    test_iteration_words_are_names();
    test_destructuring_syntax();
    test_alternative_syntax();
    if (failures != 0) {
        fprintf(stderr, "%d frontend test failure(s)\n", failures);
        return 1;
    }
    puts("frontend tests passed");
    return 0;
}
