#include "sol/diagnostic.h"
#include "sol/lexer.h"
#include "sol/parser.h"
#include "sol/source.h"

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

static bool span_text_equal(const SolSource *source, SolSpan span, const char *text) {
    size_t length = span.end - span.start;
    return strlen(text) == length
        && memcmp(source->text + span.start, text, length) == 0;
}

static void check_ast_links(const SolSyntaxTree *tree) {
    for (size_t index = 0; index < tree->item_count; ++index) {
        CHECK(tree->items[index].body == SOL_AST_NONE
            || tree->items[index].body < tree->expression_count);
        CHECK(tree->items[index].first_parameter == SOL_AST_NONE
            || tree->items[index].first_parameter < tree->parameter_count);
        CHECK(tree->items[index].return_type_id == SOL_AST_NONE
            || tree->items[index].return_type_id < tree->type_count);
        CHECK(tree->items[index].representation_type == SOL_AST_NONE
            || tree->items[index].representation_type < tree->type_count);
        CHECK(tree->items[index].first_field == SOL_AST_NONE
            || tree->items[index].first_field < tree->field_count);
        CHECK(tree->items[index].first_variant == SOL_AST_NONE
            || tree->items[index].first_variant < tree->variant_count);
        CHECK(tree->items[index].first_member == SOL_AST_NONE
            || tree->items[index].first_member < tree->capability_member_count);
        CHECK(tree->items[index].capability_source == SOL_AST_NONE
            || tree->items[index].capability_source < tree->parameter_count);
        CHECK(tree->items[index].first_contract == SOL_AST_NONE
            || tree->items[index].first_contract < tree->contract_clause_count);
        CHECK(tree->items[index].first_type_parameter == SOL_AST_NONE
            || tree->items[index].first_type_parameter < tree->type_parameter_count);
    }
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const SolExpr *expression = &tree->expressions[index];
        switch (expression->kind) {
            case SOL_EXPR_UNARY:
                CHECK(expression->as.unary.operand < tree->expression_count);
                break;
            case SOL_EXPR_BINARY:
                CHECK(expression->as.binary.left < tree->expression_count);
                CHECK(expression->as.binary.right < tree->expression_count);
                break;
            case SOL_EXPR_CALL:
                CHECK(expression->as.call.callee < tree->expression_count);
                CHECK(expression->as.call.first_argument == SOL_AST_NONE
                    || expression->as.call.first_argument < tree->argument_count);
                break;
            case SOL_EXPR_TYPE_APPLICATION:
                CHECK(expression->as.type_application.base < tree->expression_count);
                CHECK(expression->as.type_application.first_argument
                    < tree->type_argument_count);
                break;
            case SOL_EXPR_FIELD:
                CHECK(expression->as.field.base < tree->expression_count);
                break;
            case SOL_EXPR_TUPLE:
                CHECK(expression->as.tuple.first_element < tree->argument_count);
                break;
            case SOL_EXPR_RECORD:
                CHECK(expression->as.record.type < tree->expression_count);
                CHECK(expression->as.record.first_field == SOL_AST_NONE
                    || expression->as.record.first_field < tree->argument_count);
                break;
            case SOL_EXPR_IF:
                CHECK(expression->as.if_expr.condition < tree->expression_count);
                CHECK(expression->as.if_expr.then_branch < tree->expression_count);
                CHECK(expression->as.if_expr.else_branch < tree->expression_count);
                break;
            case SOL_EXPR_MATCH:
                CHECK(expression->as.match_expr.scrutinee < tree->expression_count);
                CHECK(expression->as.match_expr.first_arm == SOL_AST_NONE
                    || expression->as.match_expr.first_arm < tree->match_arm_count);
                break;
            case SOL_EXPR_BLOCK:
                CHECK(expression->as.block.first_statement == SOL_AST_NONE
                    || expression->as.block.first_statement < tree->statement_count);
                break;
            case SOL_EXPR_TRY:
                CHECK(expression->as.try_expr.call < tree->expression_count);
                CHECK(expression->as.try_expr.first_arm == SOL_AST_NONE
                    || expression->as.try_expr.first_arm < tree->match_arm_count);
                /* Arms belong to a recover block (which a rejected program
                   may have left empty). */
                CHECK(expression->as.try_expr.has_recover
                    || expression->as.try_expr.first_arm == SOL_AST_NONE);
                break;
            case SOL_EXPR_HANDLE:
                CHECK(expression->as.handle.authority < tree->expression_count);
                CHECK(expression->as.handle.provider < tree->expression_count);
                CHECK(expression->as.handle.body < tree->expression_count);
                CHECK(tree->expressions[expression->as.handle.body].kind == SOL_EXPR_BLOCK);
                break;
            case SOL_EXPR_OLD:
                CHECK(expression->as.old_expression < tree->expression_count);
                break;
            default:
                break;
        }
    }
    for (size_t index = 0; index < tree->argument_count; ++index) {
        CHECK(tree->arguments[index].value < tree->expression_count);
        CHECK(tree->arguments[index].next == SOL_AST_NONE
            || tree->arguments[index].next < tree->argument_count);
    }
    for (size_t index = 0; index < tree->statement_count; ++index) {
        const SolStatement *statement = &tree->statements[index];
        CHECK(statement->next == SOL_AST_NONE || statement->next < tree->statement_count);
        if (statement->kind == SOL_STATEMENT_LET
            || statement->kind == SOL_STATEMENT_VAR) {
            CHECK(statement->as.let_statement.value == SOL_AST_NONE
                || statement->as.let_statement.value < tree->expression_count);
            CHECK(statement->as.let_statement.type_id == SOL_AST_NONE
                || statement->as.let_statement.type_id < tree->type_count);
        } else if (statement->kind == SOL_STATEMENT_ASSIGNMENT) {
            CHECK(statement->as.assignment.target < tree->expression_count);
            CHECK(statement->as.assignment.value < tree->expression_count);
        } else if (statement->kind == SOL_STATEMENT_LOOP
            || statement->kind == SOL_STATEMENT_WHILE) {
            CHECK((statement->kind == SOL_STATEMENT_LOOP
                    && statement->as.loop_statement.condition == SOL_AST_NONE)
                || (statement->kind == SOL_STATEMENT_WHILE
                    && statement->as.loop_statement.condition < tree->expression_count));
            CHECK(statement->as.loop_statement.body < tree->expression_count);
            CHECK(statement->as.loop_statement.first_invariant == SOL_AST_NONE
                || statement->as.loop_statement.first_invariant
                    < tree->loop_invariant_count);
            CHECK(statement->as.loop_statement.decreases == SOL_AST_NONE
                || statement->as.loop_statement.decreases < tree->expression_count);
        } else if (statement->kind == SOL_STATEMENT_BREAK
            || statement->kind == SOL_STATEMENT_CONTINUE) {
            CHECK(statement->as.expression == SOL_AST_NONE);
        } else if (statement->kind == SOL_STATEMENT_FAIL) {
            CHECK(statement->as.fail_statement.error < tree->expression_count);
        } else {
            CHECK(statement->as.expression < tree->expression_count);
        }
    }
    for (size_t index = 0; index < tree->loop_invariant_count; ++index) {
        CHECK(tree->loop_invariants[index].expression < tree->expression_count);
        CHECK(tree->loop_invariants[index].next == SOL_AST_NONE
            || tree->loop_invariants[index].next < tree->loop_invariant_count);
    }
    for (size_t index = 0; index < tree->parameter_count; ++index) {
        CHECK(tree->parameters[index].type_id < tree->type_count);
        CHECK(tree->parameters[index].next == SOL_AST_NONE
            || tree->parameters[index].next < tree->parameter_count);
    }
    for (size_t index = 0; index < tree->effect_count; ++index) {
        CHECK(!tree->effects[index].is_fails
            || tree->effects[index].error_type < tree->type_count);
        CHECK(tree->effects[index].next == SOL_AST_NONE
            || tree->effects[index].next < tree->effect_count);
    }
    for (size_t index = 0; index < tree->type_count; ++index) {
        CHECK(tree->types[index].first_argument == SOL_AST_NONE
            || tree->types[index].first_argument < tree->type_argument_count);
        if (tree->types[index].kind == SOL_SYNTAX_TYPE_FUNCTION) {
            CHECK(tree->types[index].return_type < tree->type_count);
            CHECK(tree->types[index].first_effect == SOL_AST_NONE
                || tree->types[index].first_effect < tree->effect_count);
        }
    }
    for (size_t index = 0; index < tree->type_argument_count; ++index) {
        CHECK(tree->type_arguments[index].type < tree->type_count);
        CHECK(tree->type_arguments[index].next == SOL_AST_NONE
            || tree->type_arguments[index].next < tree->type_argument_count);
    }
    for (size_t index = 0; index < tree->type_parameter_count; ++index) {
        CHECK(tree->type_parameters[index].owner_item < tree->item_count);
        CHECK(tree->type_parameters[index].next == SOL_AST_NONE
            || tree->type_parameters[index].next < tree->type_parameter_count);
    }
    for (size_t index = 0; index < tree->field_count; ++index) {
        CHECK(tree->fields[index].type < tree->type_count);
        CHECK(tree->fields[index].next == SOL_AST_NONE
            || tree->fields[index].next < tree->field_count);
    }
    for (size_t index = 0; index < tree->variant_count; ++index) {
        CHECK(tree->variants[index].first_field == SOL_AST_NONE
            || tree->variants[index].first_field < tree->field_count);
        CHECK(tree->variants[index].next == SOL_AST_NONE
            || tree->variants[index].next < tree->variant_count);
    }
    for (size_t index = 0; index < tree->pattern_count; ++index) {
        CHECK(tree->patterns[index].first_binding == SOL_AST_NONE
            || tree->patterns[index].first_binding < tree->pattern_binding_count);
    }
    for (size_t index = 0; index < tree->pattern_binding_count; ++index) {
        CHECK(tree->pattern_bindings[index].pattern < tree->pattern_count);
        CHECK(tree->pattern_bindings[index].next == SOL_AST_NONE
            || tree->pattern_bindings[index].next < tree->pattern_binding_count);
    }
    for (size_t index = 0; index < tree->match_arm_count; ++index) {
        CHECK(tree->match_arms[index].pattern < tree->pattern_count);
        CHECK(tree->match_arms[index].guard == SOL_AST_NONE
            || tree->match_arms[index].guard < tree->expression_count);
        CHECK(tree->match_arms[index].value < tree->expression_count);
        CHECK(tree->match_arms[index].next == SOL_AST_NONE
            || tree->match_arms[index].next < tree->match_arm_count);
    }
    for (size_t index = 0; index < tree->effect_count; ++index) {
        const SolEffect *effect = &tree->effects[index];
        CHECK(effect->next == SOL_AST_NONE || effect->next < tree->effect_count);
        CHECK((effect->owner_kind == SOL_EFFECT_OWNER_ITEM
                && effect->owner < tree->item_count)
            || (effect->owner_kind == SOL_EFFECT_OWNER_CAPABILITY_MEMBER
                && effect->owner < tree->capability_member_count)
            || (effect->owner_kind == SOL_EFFECT_OWNER_TRAIT_METHOD
                && effect->owner < tree->trait_method_count)
            || (effect->owner_kind == SOL_EFFECT_OWNER_TYPE
                && effect->owner < tree->type_count));
    }
    for (size_t index = 0; index < tree->capability_member_count; ++index) {
        CHECK(tree->capability_members[index].first_parameter == SOL_AST_NONE
            || tree->capability_members[index].first_parameter < tree->parameter_count);
        CHECK(tree->capability_members[index].return_type_id < tree->type_count);
        CHECK(tree->capability_members[index].first_effect == SOL_AST_NONE
            || tree->capability_members[index].first_effect < tree->effect_count);
        CHECK(tree->capability_members[index].body == SOL_AST_NONE
            || tree->capability_members[index].body < tree->expression_count);
        CHECK(tree->capability_members[index].next == SOL_AST_NONE
            || tree->capability_members[index].next < tree->capability_member_count);
        CHECK(tree->capability_members[index].first_contract == SOL_AST_NONE
            || tree->capability_members[index].first_contract
                < tree->contract_clause_count);
    }
    for (size_t index = 0; index < tree->trait_method_count; ++index) {
        CHECK(tree->trait_methods[index].return_type_id < tree->type_count);
        CHECK(tree->trait_methods[index].next == SOL_AST_NONE
            || tree->trait_methods[index].next < tree->trait_method_count);
        CHECK(tree->trait_methods[index].owner_item < tree->item_count);
    }
    for (size_t index = 0; index < tree->contract_clause_count; ++index) {
        CHECK(tree->contract_clauses[index].first_condition == SOL_AST_NONE
            || tree->contract_clauses[index].first_condition
                < tree->contract_condition_count);
        CHECK(tree->contract_clauses[index].next == SOL_AST_NONE
            || tree->contract_clauses[index].next < tree->contract_clause_count);
    }
    for (size_t index = 0; index < tree->contract_condition_count; ++index) {
        const SolContractCondition *condition = &tree->contract_conditions[index];
        CHECK(condition->owner_clause < tree->contract_clause_count);
        /* A `fails` line is either a guard (an error expression and a
           condition, no pattern) or an error pattern (no error, no
           condition); a refined type's predicate may name the error a
           failed construction fails with; every other condition is an
           expression alone. */
        bool line = condition->owner_clause < tree->contract_clause_count
            && tree->contract_clauses[condition->owner_clause].kind == SOL_CONTRACT_FAILS;
        bool refinement = condition->owner_clause < tree->contract_clause_count
            && tree->contract_clauses[condition->owner_clause].kind == SOL_CONTRACT_REQUIRES
            && tree->contract_clauses[condition->owner_clause].owner_kind
                == SOL_CONTRACT_OWNER_TYPE;
        if (refinement) {
            CHECK(condition->pattern == SOL_AST_NONE);
            CHECK(condition->error == SOL_AST_NONE
                || condition->error < tree->expression_count);
            CHECK(condition->expression < tree->expression_count);
        } else if (line && condition->pattern == SOL_AST_NONE) {
            CHECK(condition->error < tree->expression_count);
            CHECK(condition->expression < tree->expression_count);
        } else if (line) {
            CHECK(condition->pattern < tree->pattern_count);
            CHECK(condition->error == SOL_AST_NONE);
            CHECK(condition->expression == SOL_AST_NONE);
        } else {
            CHECK(condition->pattern == SOL_AST_NONE);
            CHECK(condition->error == SOL_AST_NONE);
            CHECK(condition->expression < tree->expression_count);
        }
        CHECK(tree->contract_conditions[index].next == SOL_AST_NONE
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

    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "valid.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 1);
    if (tree.import_count == 1) {
        CHECK(span_text_equal(&source, sol_import_span(tree.imports[0]), "core.Text"));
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
        const SolEffect *first = &tree.effects[tree.items[3].first_effect];
        CHECK(!first->is_fails);
        CHECK(first->next < tree.effect_count);
        if (first->next < tree.effect_count) {
            const SolEffect *second = &tree.effects[first->next];
            CHECK(second->is_fails && !second->is_pure && second->has_argument);
            CHECK(span_text_equal(&source, second->name, "fails"));
            CHECK(span_text_equal(&source, second->argument, "GreetError"));
            CHECK(span_text_equal(&source, second->span, "fails<GreetError>"));
            CHECK(second->error_type < tree.type_count);
            CHECK(second->next == SOL_AST_NONE);
        }
    }
    CHECK(tree.capability_member_count == 1);
    CHECK(tree.items[2].first_member == 0);
    if (tree.capability_member_count == 1) {
        const SolCapabilityMember *member = &tree.capability_members[0];
        CHECK(member->owner_item == 2);
        CHECK(member->first_effect < tree.effect_count);
        CHECK(member->return_type_id < tree.type_count);
        CHECK(member->next == SOL_AST_NONE);
    }

    size_t covered = 0;
    for (size_t index = 0; index + 1 < tokens.count; ++index) {
        CHECK(tokens.items[index].span.start == covered);
        covered = tokens.items[index].span.end;
    }
    CHECK(covered == source.length);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_retained_imports(void) {
    static const char source_text[] =
        "module imports\n"
        "use core.Text\n"
        "use application.models.User\n"
        "function value() -> Int64 { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "imports.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 2);
    if (tree.import_count == 2) {
        CHECK(span_text_equal(&source, sol_import_span(tree.imports[0]), "core.Text"));
        CHECK(span_text_equal(&source, sol_import_span(tree.imports[1]), "application.models.User"));
    }
    CHECK(tree.item_count == 1);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_malformed_imports(void) {
    static const char source_text[] =
        "module malformed_imports\n"
        "use Symbol\n"
        "use core.\n"
        "function recovered() -> Int64 { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "malformed_imports.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.import_count == 0);
    CHECK(tree.item_count == 1);
    if (tree.item_count == 1) {
        CHECK(span_text_equal(&source, tree.items[0].name, "recovered"));
    }
    CHECK(diagnostics.count == 2);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "generic_syntax.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.type_parameter_count == 4);
    size_t applications = 0;
    size_t comparisons = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        applications += tree.expressions[index].kind == SOL_EXPR_TYPE_APPLICATION ? 1 : 0;
        comparisons += tree.expressions[index].kind == SOL_EXPR_BINARY
            && (tree.expressions[index].as.binary.operator_kind == SOL_TOKEN_LESS
                || tree.expressions[index].as.binary.operator_kind == SOL_TOKEN_GREATER)
            ? 1
            : 0;
    }
    CHECK(applications == 4);
    CHECK(comparisons == 2);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_unsupported_generic_syntax(void) {
    static const char source_text[] =
        "module unsupported_generics\n"
        "record Bounded<T: Bound> {}\n"
        "function defaulted<T = Int64>(value: T) -> T { return value }\n"
        "capability Generic<T> {}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "unsupported_generics.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    size_t unsupported = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        unsupported += strcmp(diagnostics.items[index].code, "SOL-PARSE-018") == 0 ? 1 : 0;
    }
    CHECK(unsupported == 3);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_effect_row_generic_syntax(void) {
    static const char text[] =
        "module row_syntax\n"
        "function identity<T>(value: T) -> T effects { pure } { return value }\n"
        "function apply<T, effects E>(value: T, callback: function(T) -> T effects E) -> T\n"
        "effects { E, service.fixed } { return callback(value) }\n"
        "function retain<effects E>(callback: function() -> Int64 effects E) -> Int64\n"
        "effects { E } { return identity<function() -> Int64 effects E>(callback)() }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "row_syntax.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.effect_parameter_count == 2);
    CHECK(tree.items[1].first_effect_parameter == 0);
    CHECK(tree.effect_parameters[0].owner_item == 1);
    CHECK(tree.items[2].first_effect_parameter == 1);
    CHECK(tree.effect_parameters[1].owner_item == 2);
    bool found_tail = false;
    for (SolTypeId type = 0; type < tree.type_count; ++type) {
        if (tree.types[type].has_effect_tail) {
            found_tail = true;
            CHECK(span_text_equal(&source, tree.types[type].effect_tail, "E"));
        }
    }
    CHECK(found_tail);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char invalid[] =
        "module invalid_rows\n"
        "record Bad<effects E> {}\n"
        "function order<effects E, T>(value: T) -> T { return value }\n"
        "function many<effects E, effects F>() -> Int64 { return 1 }\n";
    CHECK(sol_source_from_text(&source, "invalid_rows.sol", invalid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    size_t unsupported = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        unsupported += strcmp(diagnostics.items[index].code, "SOL-PARSE-018") == 0;
    }
    CHECK(unsupported >= 3);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_generic_lookahead_recovery_and_spans(void) {
    static const char valid_text[] =
        "module generic_lookahead\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function comparisons(a: Int64, b: Int64, c: Int64) -> Bool {\n"
        "    let value = identity<Option<Int64>>(some(1))\n"
        "    return a<b && b>c\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "generic_lookahead.sol", valid_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    size_t applications = 0;
    size_t comparisons = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const SolExpr *expression = &tree.expressions[index];
        if (expression->kind == SOL_EXPR_TYPE_APPLICATION) {
            ++applications;
            CHECK(span_text_equal(&source, expression->span, "identity<Option<Int64>>"));
        }
        comparisons += expression->kind == SOL_EXPR_BINARY
            && (expression->as.binary.operator_kind == SOL_TOKEN_LESS
                || expression->as.binary.operator_kind == SOL_TOKEN_GREATER)
            ? 1
            : 0;
    }
    CHECK(applications == 1);
    CHECK(comparisons == 2);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char malformed_text[] =
        "module malformed_application\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function sample() -> Int64 { return identity<Int64(1) }\n";
    CHECK(sol_source_from_text(&source, "malformed_application.sol", malformed_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    size_t malformed = 0;
    size_t calls = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        malformed += strcmp(diagnostics.items[index].code, "SOL-PARSE-019") == 0 ? 1 : 0;
    }
    for (size_t index = 0; index < tree.expression_count; ++index) {
        calls += tree.expressions[index].kind == SOL_EXPR_CALL ? 1 : 0;
    }
    /* `identity<Int64(1)` is the comparison `identity < Int64(1)`: a `<`
       is only a type argument list when it closes before a call. */
    CHECK(malformed == 0);
    CHECK(calls == 1);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char nested_bound_text[] =
        "module nested_bound\n"
        "record Bounded<T: Option<Outcome<Int64, Text>>> {}\n"
        "function following() -> Int64 { return 1 }\n";
    CHECK(sol_source_from_text(&source, "nested_bound.sol", nested_bound_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(strcmp(diagnostics.items[0].code, "SOL-PARSE-018") == 0);
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_missing_module(void) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "missing.sol", "record Value { value: Int64, }\n"));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count >= 1);
    if (diagnostics.count >= 1) {
        CHECK(strcmp(diagnostics.items[0].code, "SOL-PARSE-004") == 0);
    }

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_nested_and_unterminated_comments(void) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    CHECK(sol_source_from_text(&source, "comments.sol", "/* outer /* inner */"));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(strcmp(diagnostics.items[0].code, "SOL-LEX-003") == 0);
    }

    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_clause_order(void) {
    static const char source_text[] =
        "module ordering\n"
        "function value() -> Int64\n"
        "ensures { true }\n"
        "effects { pure } { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "ordering.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-009") == 0;
    }
    CHECK(found);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "contracts.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.contract_clause_count == 5);
    CHECK(tree.contract_condition_count == 8);
    if (tree.item_count == 2 && tree.capability_member_count == 1
        && tree.contract_clause_count == 5 && tree.contract_condition_count == 8) {
        CHECK(tree.items[0].first_contract == SOL_AST_NONE);
        CHECK(tree.capability_members[0].first_contract == 0);
        CHECK(tree.items[1].first_contract == 2);
        CHECK(tree.contract_clauses[0].kind == SOL_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[0].owner_kind
            == SOL_CONTRACT_OWNER_CAPABILITY_MEMBER);
        CHECK(tree.contract_clauses[0].owner == 0);
        CHECK(tree.contract_clauses[1].kind == SOL_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[2].next == 3);
        CHECK(tree.contract_clauses[2].owner_kind == SOL_CONTRACT_OWNER_ITEM);
        CHECK(tree.contract_clauses[2].owner == 1);
        CHECK(tree.contract_clauses[3].kind == SOL_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[3].next == 4);
        CHECK(tree.contract_clauses[4].kind == SOL_CONTRACT_FAILS);
        CHECK(tree.contract_clauses[4].owner_kind == SOL_CONTRACT_OWNER_ITEM);
        CHECK(tree.contract_clauses[4].owner == 1);
        CHECK(tree.contract_clauses[4].next == SOL_AST_NONE);
        CHECK(tree.contract_clauses[4].first_condition == 6);
        /* Only the lines of the `fails` clause have an error or an error
           pattern, and only a pattern line lacks a condition. */
        for (size_t index = 0; index < 6; ++index) {
            CHECK(tree.contract_conditions[index].pattern == SOL_AST_NONE);
            CHECK(tree.contract_conditions[index].error == SOL_AST_NONE);
            CHECK(tree.contract_conditions[index].expression != SOL_AST_NONE);
        }
        const SolContractCondition *guard = &tree.contract_conditions[6];
        const SolContractCondition *bare = &tree.contract_conditions[7];
        CHECK(guard->owner_clause == 4 && guard->next == 7);
        CHECK(guard->pattern == SOL_AST_NONE);
        CHECK(guard->error < tree.expression_count);
        CHECK(guard->expression < tree.expression_count);
        CHECK(span_text_equal(&source, guard->span, "true when value > 9"));
        if (guard->error < tree.expression_count
            && guard->expression < tree.expression_count) {
            CHECK(tree.expressions[guard->error].kind == SOL_EXPR_BOOL);
            CHECK(span_text_equal(&source, tree.expressions[guard->error].span, "true"));
            CHECK(span_text_equal(&source, tree.expressions[guard->expression].span,
                "value > 9"));
        }
        CHECK(bare->owner_clause == 4 && bare->next == SOL_AST_NONE);
        CHECK(bare->pattern < tree.pattern_count);
        CHECK(bare->error == SOL_AST_NONE);
        CHECK(bare->expression == SOL_AST_NONE);
        CHECK(span_text_equal(&source, bare->span, "Bool"));
        if (bare->pattern < tree.pattern_count) {
            CHECK(span_text_equal(&source, tree.patterns[bare->pattern].span, "Bool"));
        }
    }
    size_t old_count = 0;
    size_t result_count = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        old_count += tree.expressions[index].kind == SOL_EXPR_OLD ? 1 : 0;
        result_count += tree.expressions[index].kind == SOL_EXPR_RESULT ? 1 : 0;
    }
    CHECK(old_count == 2);
    CHECK(result_count == 2);
    check_ast_links(&tree);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "malformed_contracts.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.contract_clause_count == 2);
    /* `when` belongs to `fails` lines: here it ends one condition, is
       itself reported, and the parser carries on with what follows it. */
    CHECK(tree.contract_condition_count == 8);
    size_t contextual = 0;
    size_t duplicates = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        contextual += strcmp(diagnostics.items[index].code, "SOL-PARSE-017") == 0 ? 1 : 0;
        duplicates += strcmp(diagnostics.items[index].code, "SOL-PARSE-008") == 0 ? 1 : 0;
    }
    CHECK(contextual >= 4);
    CHECK(duplicates == 1);
    CHECK(tree.items[0].first_contract == 0);
    CHECK(tree.contract_clauses[0].next == 1);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_contract_rollback(void) {
    static const char source_text[] =
        "module contract_rollback\n"
        "function broken() -> Bool requires { true }\n"
        "function recovered() -> Bool { return true }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "contract_rollback.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.contract_clause_count == 0);
    CHECK(tree.contract_condition_count == 0);
    CHECK(tree.items[0].first_contract == SOL_AST_NONE);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_capability_contract_rollback(void) {
    static const char source_text[] =
        "module capability_contract_rollback\n"
        "capability Gate {\n"
        "    function broken() -> Bool requires { true } effects\n"
        "    function recovered() -> Bool requires { true }\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "capability_contract_rollback.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.capability_member_count == 1);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    if (tree.capability_member_count == 1 && tree.contract_clause_count == 1) {
        CHECK(tree.capability_members[0].first_contract == 0);
        CHECK(tree.contract_clauses[0].owner == 0);
    }
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_carriage_return_positions(void) {
    SolSource source;
    CHECK(sol_source_from_text(&source, "cr.sol", "module first\rrecord Value {}\r"));
    SolPosition position = sol_source_position(&source, 13);
    CHECK(position.line == 2);
    CHECK(position.column == 1);
    sol_source_free(&source);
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

    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "depth.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-010") == 0;
    }
    CHECK(found);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_declaration_recovery(void) {
    static const char source_text[] =
        "module recovery\n"
        "record Broken { value: Int64\n"
        "function recovered() -> Int64 { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "recovery.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    if (tree.item_count == 1) {
        CHECK(tree.items[0].kind == SOL_ITEM_FUNCTION);
        SolToken name = {.span = tree.items[0].name};
        CHECK(sol_token_text_equal(&source, name, "recovered"));
    }

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "expressions.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    check_ast_links(&tree);

    if (tree.item_count == 2) {
        SolExprId body_id = tree.items[1].body;
        CHECK(body_id != SOL_AST_NONE);
        if (body_id != SOL_AST_NONE) {
            SolExpr *body = &tree.expressions[body_id];
            CHECK(body->kind == SOL_EXPR_BLOCK);
            SolStatementId let_id = body->as.block.first_statement;
            CHECK(let_id != SOL_AST_NONE);
            if (let_id != SOL_AST_NONE) {
                SolStatement *let_statement = &tree.statements[let_id];
                CHECK(let_statement->kind == SOL_STATEMENT_LET);
                SolExpr *record = &tree.expressions[let_statement->as.let_statement.value];
                CHECK(record->kind == SOL_EXPR_RECORD);
                SolArgumentId left_field = record->as.record.first_field;
                CHECK(left_field != SOL_AST_NONE);
                if (left_field != SOL_AST_NONE) {
                    SolExpr *sum = &tree.expressions[tree.arguments[left_field].value];
                    CHECK(sum->kind == SOL_EXPR_BINARY);
                    CHECK(sum->as.binary.operator_kind == SOL_TOKEN_PLUS);
                    SolExpr *product = &tree.expressions[sum->as.binary.right];
                    CHECK(product->kind == SOL_EXPR_BINARY);
                    CHECK(product->as.binary.operator_kind == SOL_TOKEN_STAR);
                }

                SolStatementId return_id = let_statement->next;
                CHECK(return_id != SOL_AST_NONE);
                if (return_id != SOL_AST_NONE) {
                    SolStatement *return_statement = &tree.statements[return_id];
                    CHECK(return_statement->kind == SOL_STATEMENT_RETURN);
                    SolExpr *if_expression = &tree.expressions[return_statement->as.expression];
                    CHECK(if_expression->kind == SOL_EXPR_IF);
                    SolExpr *then_block = &tree.expressions[if_expression->as.if_expr.then_branch];
                    SolStatementId then_statement_id = then_block->as.block.first_statement;
                    CHECK(then_statement_id != SOL_AST_NONE);
                    if (then_statement_id != SOL_AST_NONE) {
                        /* `try call recover { arm arm }`: a guarded arm, then
                           one whose body fails in turn. */
                        SolExprId try_id = tree.statements[then_statement_id].as.expression;
                        const SolExpr *recovered = &tree.expressions[try_id];
                        CHECK(recovered->kind == SOL_EXPR_TRY);
                        CHECK(recovered->as.try_expr.has_recover);
                        CHECK(tree.expressions[recovered->as.try_expr.call].kind
                            == SOL_EXPR_CALL);
                        CHECK(recovered->span.start
                            < tree.expressions[recovered->as.try_expr.call].span.start);
                        SolMatchArmId first_arm = recovered->as.try_expr.first_arm;
                        CHECK(first_arm < tree.match_arm_count);
                        if (first_arm < tree.match_arm_count) {
                            const SolMatchArm *guarded = &tree.match_arms[first_arm];
                            CHECK(guarded->guard != SOL_AST_NONE);
                            CHECK(tree.patterns[guarded->pattern].kind == SOL_PATTERN_VARIANT);
                            CHECK(guarded->next < tree.match_arm_count);
                            if (guarded->next < tree.match_arm_count) {
                                const SolMatchArm *second = &tree.match_arms[guarded->next];
                                CHECK(second->guard == SOL_AST_NONE);
                                CHECK(second->next == SOL_AST_NONE);
                                const SolExpr *arm_body = &tree.expressions[second->value];
                                CHECK(arm_body->kind == SOL_EXPR_BLOCK);
                                SolStatementId fail_id = arm_body->as.block.first_statement;
                                CHECK(fail_id < tree.statement_count);
                                if (fail_id < tree.statement_count) {
                                    CHECK(tree.statements[fail_id].kind == SOL_STATEMENT_FAIL);
                                    CHECK(tree.expressions[tree.statements[fail_id]
                                        .as.fail_statement.error].kind == SOL_EXPR_CALL);
                                }
                            }
                        }
                    }
                    /* `try call` without a recover block has no arms. */
                    SolExpr *else_block = &tree.expressions[if_expression->as.if_expr.else_branch];
                    SolStatementId else_statement_id = else_block->as.block.first_statement;
                    CHECK(else_statement_id != SOL_AST_NONE);
                    if (else_statement_id != SOL_AST_NONE) {
                        const SolExpr *propagated
                            = &tree.expressions[tree.statements[else_statement_id].as.expression];
                        CHECK(propagated->kind == SOL_EXPR_TRY);
                        CHECK(!propagated->as.try_expr.has_recover);
                        CHECK(propagated->as.try_expr.first_arm == SOL_AST_NONE);
                        CHECK(tree.expressions[propagated->as.try_expr.call].kind
                            == SOL_EXPR_CALL);
                    }
                }
            }
        }
    }

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_expression_recovery(void) {
    static const char source_text[] =
        "module recovery.expression\n"
        "function broken() -> Int64 { return 1 + }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "expression_recovery.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    check_ast_links(&tree);
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-011") == 0;
    }
    CHECK(found);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "condition.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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

    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "expression_depth.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-013") == 0;
    }
    CHECK(found);
    check_ast_links(&tree);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_malformed_expression_delimiters(void) {
    static const char source_text[] =
        "module malformed\n"
        "function broken() -> Int64 { return call(1, }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "malformed.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    check_ast_links(&tree);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_root_capability_member_body(void) {
    static const char source_text[] =
        "module capability_body\n"
        "capability Clock { function now() -> Int64 { return 1 } }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "capability_body.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.capability_member_count == 1 && tree.expression_count != 0);
    CHECK(tree.capability_members[0].body != SOL_AST_NONE);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_derived_capability_syntax(void) {
    static const char source_text[] =
        "module derived_capability\n"
        "capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> }\n"
        "}\n"
        "capability ReadFileSystem derives_from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { filesystem.read<Self> } {\n"
        "        return source.read(path)\n"
        "    }\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "derived_capability.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].capability_source == SOL_AST_NONE);
    CHECK(tree.items[1].capability_source < tree.parameter_count);
    CHECK(tree.capability_member_count == 2);
    CHECK(tree.capability_members[0].body == SOL_AST_NONE);
    CHECK(tree.capability_members[1].body < tree.expression_count);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_derived_capability_requires_member_bodies(void) {
    static const char source_text[] =
        "module malformed_derived_capability\n"
        "capability FileSystem {}\n"
        "capability ReadFileSystem derives_from source: capability FileSystem {\n"
        "    function read(path: Text) -> Text effects { pure }\n"
        "}\n"
        "function recovered() -> Int64 { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "malformed_derived.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-001") == 0;
    }
    CHECK(found);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_failed_function_parameter_rollback(void) {
    static const char source_text[] =
        "module parameter_recovery\n"
        "function broken(value: Int64) ->\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "parameter_recovery.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    if (tree.item_count == 1) {
        CHECK(tree.items[0].first_parameter == 0);
    }
    check_ast_links(&tree);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_multiline_record_return_rejected(void) {
    static const char source_text[] =
        "module multiline_record\n"
        "record Pair {}\n"
        "function make() -> Pair {\n"
        "    return Pair\n"
        "    {}\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "multiline_record.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    bool found = false;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, "SOL-PARSE-015") == 0;
    }
    CHECK(found);

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "function_types.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    size_t function_type_count = 0;
    size_t type_effect_count = 0;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind == SOL_SYNTAX_TYPE_FUNCTION) ++function_type_count;
    }
    for (size_t index = 0; index < tree.effect_count; ++index) {
        if (tree.effects[index].owner_kind == SOL_EFFECT_OWNER_TYPE) {
            ++type_effect_count;
            CHECK(tree.types[tree.effects[index].owner].kind == SOL_SYNTAX_TYPE_FUNCTION);
        }
    }
    CHECK(function_type_count == 5);
    CHECK(type_effect_count == 6);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_function_type_requires_effects(void) {
    static const char source_text[] =
        "module function_type_recovery\n"
        "function broken(callback: function(Int64) -> Bool) -> Bool { return true }\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "function_type_recovery.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_function_type_recovery_skips_nested_function(void) {
    static const char source_text[] =
        "module nested_function_type_recovery\n"
        "function broken(\n"
        "    value Int64,\n"
        "    callback: function(Int64) -> Bool effects { pure },\n"
        ") -> Bool { return true }\n"
        "function recovered(actual: Int64) -> Int64 { return actual }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "nested_recovery.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 1);
    CHECK(tree.parameter_count == 1);
    CHECK(tree.type_count == 2);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_handle_expression_syntax(void) {
    static const char source_text[] =
        "module handle_syntax\n"
        "capability Clock { function read() -> Int64 effects { clock.read<Self> } }\n"
        "capability TestClock { function read() -> Int64 effects { pure } }\n"
        "function sample(clock: capability Clock, provider: capability TestClock) -> Int64 {\n"
        "    return handle clock.read<clock> with provider { clock.read() }\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "handle.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    size_t handlers = 0;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        if (tree.expressions[index].kind != SOL_EXPR_HANDLE) continue;
        const SolExpr *handler = &tree.expressions[index];
        CHECK(sol_token_text_equal(
            &source,
            (SolToken){.span = handler->as.handle.effect_name},
            "clock.read"
        ));
        CHECK(tree.expressions[handler->as.handle.body].kind == SOL_EXPR_BLOCK);
        ++handlers;
    }
    CHECK(handlers == 1);
    bool saw_handle = false;
    bool saw_with = false;
    for (size_t index = 0; index < tokens.count; ++index) {
        saw_handle = saw_handle || tokens.items[index].kind == SOL_TOKEN_HANDLE;
        saw_with = saw_with || tokens.items[index].kind == SOL_TOKEN_WITH;
    }
    CHECK(saw_handle);
    CHECK(saw_with);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_malformed_handle_expressions(void) {
    static const char *cases[] = {
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read with a { 1 } }\n",
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read<a> a { 1 } }\n",
        "module malformed_handle\nfunction bad(a: Int64) -> Int64 { return handle clock.read<a> with a 1 }\n",
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        SolSource source;
        SolTokens tokens;
        SolDiagnostics diagnostics;
        SolSyntaxTree tree;
        CHECK(sol_source_from_text(&source, "malformed_handle.sol", cases[index]));
        sol_tokens_init(&tokens);
        sol_diagnostics_init(&diagnostics);
        sol_syntax_tree_init(&tree);
        CHECK(sol_lex(&source, &tokens, &diagnostics));
        CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
        CHECK(sol_diagnostics_has_errors(&diagnostics));
        check_ast_links(&tree);
        sol_syntax_tree_free(&tree);
        sol_diagnostics_free(&diagnostics);
        sol_tokens_free(&tokens);
        sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "traits.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 3);
    CHECK(tree.trait_method_count == 2);
    CHECK(tree.items[0].kind == SOL_ITEM_TRAIT);
    CHECK(tree.items[1].kind == SOL_ITEM_IMPLEMENTATION);
    CHECK(tree.type_parameters[0].bound.start != tree.type_parameters[0].bound.end);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_malformed_trait_method_recovery(void) {
    static const char text[] =
        "module trait_recovery\n"
        "trait Recover {\n"
        " function broken(self: Self) -> effects { pure }\n"
        " function good(self: Self) -> Text effects { pure }\n"
        "}\n"
        "function after() -> Int64 { return 1 }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "trait_recovery.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].kind == SOL_ITEM_TRAIT);
    CHECK(tree.items[1].kind == SOL_ITEM_FUNCTION);
    CHECK(tree.trait_method_count == 1);
    CHECK(span_text_equal(&source, tree.trait_methods[0].name, "good"));
    CHECK(tree.parameter_count == 1);
    CHECK(tree.type_count == 3);
    CHECK(tree.effect_count == 1);
    CHECK(tree.expression_count == 2);
    CHECK(tree.statement_count == 1);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "trait_authority.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    size_t authority_errors = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        authority_errors += strcmp(diagnostics.items[index].code, "SOL-PARSE-019") == 0;
    }
    CHECK(authority_errors == 2);
    CHECK(tree.item_count == 3);
    CHECK(tree.trait_method_count == 4);
    CHECK(tree.items[0].kind == SOL_ITEM_TRAIT);
    CHECK(tree.items[1].kind == SOL_ITEM_IMPLEMENTATION);
    CHECK(tree.items[2].kind == SOL_ITEM_FUNCTION);
    CHECK(tree.parameter_count == 4);
    CHECK(tree.effect_count == 4);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_type_declaration_syntax(void) {
    static const char text[] =
        "module type_declarations\n"
        "public type UserId = distinct Int64\n"
        "type NonEmpty<T> = refined List<T> where value.size > 0\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "type_declarations.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 2);
    CHECK(tree.items[0].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[0].flavor == SOL_TYPE_DECLARATION_DISTINCT);
    CHECK(tree.items[0].first_contract == SOL_AST_NONE);
    CHECK(tree.items[1].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[1].flavor == SOL_TYPE_DECLARATION_REFINED);
    CHECK(tree.items[1].first_type_parameter == 0);
    CHECK(tree.items[1].first_contract == 0);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    CHECK(tree.contract_clauses[0].kind == SOL_CONTRACT_REQUIRES);
    CHECK(tree.contract_clauses[0].owner_kind == SOL_CONTRACT_OWNER_TYPE);
    CHECK(tree.contract_clauses[0].owner == 1);
    CHECK(tree.contract_conditions[0].pattern == SOL_AST_NONE);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "refined_fails.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 3);
    CHECK(tree.items[1].flavor == SOL_TYPE_DECLARATION_REFINED);
    CHECK(tree.items[2].flavor == SOL_TYPE_DECLARATION_REFINED);
    SolContractClauseId cents = tree.items[1].first_contract;
    SolContractClauseId plain = tree.items[2].first_contract;
    CHECK(cents < tree.contract_clause_count && plain < tree.contract_clause_count);
    if (cents < tree.contract_clause_count && plain < tree.contract_clause_count) {
        CHECK(tree.contract_clauses[cents].kind == SOL_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[cents].owner_kind == SOL_CONTRACT_OWNER_TYPE);
        const SolContractCondition *with_error =
            &tree.contract_conditions[tree.contract_clauses[cents].first_condition];
        CHECK(with_error->next == SOL_AST_NONE);
        CHECK(with_error->error < tree.expression_count);
        CHECK(with_error->expression < tree.expression_count);
        if (with_error->error < tree.expression_count) {
            CHECK(span_text_equal(&source, tree.expressions[with_error->error].span,
                "MoneyError.negative(self)"));
        }
        const SolContractCondition *without_error =
            &tree.contract_conditions[tree.contract_clauses[plain].first_condition];
        CHECK(without_error->error == SOL_AST_NONE);
    }
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

/* @intrinsic applies to a function or to a `type`; on any other
   declaration it is a syntax error (whether the name is allowed at all is
   the resolver's business). */
static void test_intrinsic_annotation_placement(void) {
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") record R { a: Int64 }\n",
        "SOL-PARSE-028") == 1);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") enum E { a }\n",
        "SOL-PARSE-028") == 1);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\") type D = distinct Int64\n",
        "SOL-PARSE-028") == 0);
    CHECK(parse_diagnostic_count(
        "module m\n@intrinsic(\"text.length\")\n"
        "function length(text: Text) -> Int64 effects { pure }\n",
        "SOL-PARSE-028") == 0);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "invalid_types.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.item_count == 5);
    CHECK(tree.items[0].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[1].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[2].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[3].kind == SOL_ITEM_TYPE);
    CHECK(tree.items[4].kind == SOL_ITEM_FUNCTION);
    CHECK(span_text_equal(&source, tree.items[3].name, "Recovered"));
    CHECK(tree.type_parameter_count == 3);
    CHECK(tree.contract_clause_count == 1);
    CHECK(tree.contract_condition_count == 1);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_type_refinement_structure_rejections(void) {
    static const char text[] =
        "module type_structure\n"
        "type Checked = refined Int64 where true\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "type_structure.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    /* A refinement predicate is no `fails` line and has no error pattern. */
    tree.contract_conditions[0].pattern = 0;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.contract_conditions[0].pattern = SOL_AST_NONE;
    tree.contract_clauses[0].kind = SOL_CONTRACT_FAILS;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.contract_clauses[0].kind = SOL_CONTRACT_ENSURES;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.contract_clauses[0].kind = SOL_CONTRACT_REQUIRES;
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    tree.expressions[0].kind = SOL_EXPR_RESULT;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.expressions[0].kind = SOL_EXPR_OLD;
    tree.expressions[0].as.old_expression = 0;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_malformed_syntax_structure_rejections(void) {
    static const char text[] =
        "module malformed_structure\n"
        "enum Choice { yes(value: Int64), no }\n"
        "record Box<T> { value: T }\n"
        "function identity<T>(value: T) -> T { return value }\n"
        "function choose(choice: Choice, value: Int64) -> Int64 effects { panic } {\n"
        "    let boxed = Box<Int64> { value = identity<Int64>(value) }\n"
        "    let fallback = boxed.value + 1\n"
        "    return match choice { yes(item) => -item, no => fallback }\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "malformed_structure.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));

    SolExprId path = SOL_AST_NONE;
    SolExprId unary = SOL_AST_NONE;
    SolExprId binary = SOL_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        if (path == SOL_AST_NONE && tree.expressions[index].kind == SOL_EXPR_PATH) path = index;
        if (tree.expressions[index].kind == SOL_EXPR_UNARY) unary = index;
        if (tree.expressions[index].kind == SOL_EXPR_BINARY) binary = index;
    }
    CHECK(path != SOL_AST_NONE);
    CHECK(unary != SOL_AST_NONE);
    CHECK(binary != SOL_AST_NONE);
    CHECK(tree.statement_count != 0);
    CHECK(tree.pattern_count != 0);
    CHECK(tree.match_arm_count != 0);
    CHECK(tree.item_count != 0);
    CHECK(tree.type_argument_count != 0);
    CHECK(tree.effect_count != 0);

    SolSpan module_name = tree.module_name;
    tree.module_name.end = source.length + 1;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.module_name = module_name;

    if (tree.item_count != 0) {
        SolItemKind kind = tree.items[0].kind;
        tree.items[0].kind = (SolItemKind)-1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.items[0].kind = (SolItemKind)(SOL_ITEM_TEST + 1);
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.items[0].kind = kind;
    }
    for (size_t index = 0; index < tree.item_count; ++index) {
        if (tree.items[index].return_type_id == SOL_AST_NONE) continue;
        SolSpan return_type = tree.items[index].return_type;
        tree.items[index].return_type.end = source.length + 1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.items[index].return_type = return_type;
        break;
    }
    if (tree.type_argument_count != 0) {
        SolTypeArgumentId next = tree.type_arguments[0].next;
        tree.type_arguments[0].next = 0;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.type_arguments[0].next = next;
    }
    if (tree.effect_count != 0) {
        SolEffect *effects = tree.effects;
        tree.effects = NULL;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.effects = effects;
    }

    if (path != SOL_AST_NONE) {
        SolExprKind kind = tree.expressions[path].kind;
        tree.expressions[path].kind = (SolExprKind)-1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[path].kind = (SolExprKind)(SOL_EXPR_ITERATION + 1);
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[path].kind = kind;

        SolSpan name = tree.expressions[path].as.name;
        tree.expressions[path].as.name.end = source.length + 1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[path].as.name = name;
    }
    if (unary != SOL_AST_NONE) {
        SolTokenKind operator_kind = tree.expressions[unary].as.unary.operator_kind;
        tree.expressions[unary].as.unary.operator_kind = SOL_TOKEN_PLUS;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[unary].as.unary.operator_kind = operator_kind;
    }
    if (binary != SOL_AST_NONE) {
        SolTokenKind operator_kind = tree.expressions[binary].as.binary.operator_kind;
        tree.expressions[binary].as.binary.operator_kind = SOL_TOKEN_ARROW;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[binary].as.binary.operator_kind = operator_kind;
    }
    if (tree.statement_count != 0) {
        SolStatementKind kind = tree.statements[0].kind;
        tree.statements[0].kind = (SolStatementKind)-1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.statements[0].kind = (SolStatementKind)(SOL_STATEMENT_FOR + 1);
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.statements[0].kind = kind;
    }
    if (tree.pattern_count != 0) {
        SolPatternKind kind = tree.patterns[0].kind;
        tree.patterns[0].kind = (SolPatternKind)-1;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.patterns[0].kind = (SolPatternKind)(SOL_PATTERN_TUPLE + 1);
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.patterns[0].kind = kind;
    }
    if (tree.match_arm_count != 0) {
        SolPatternId pattern = tree.match_arms[0].pattern;
        tree.match_arms[0].pattern = tree.pattern_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.match_arms[0].pattern = pattern;
    }
    CHECK(sol_syntax_contracts_validate(&source, &tree));

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_recursive_pattern_syntax(void) {
    static const char valid[] =
        "module patterns\n"
        "function select(value: Int64, ready: Bool) -> Int64 { return match value { "
        "some((left, Pair { first, second = some(inner) }, _)) "
        "if ready && left == inner => left, "
        "Pair { first = _, second } => second, true => 1, bare => bare } }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "patterns.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    CHECK(tree.match_arm_count == 4);
    CHECK(tree.pattern_count > tree.match_arm_count);
    CHECK(tree.pattern_binding_count != 0);
    bool tuple = false;
    bool record = false;
    bool binding = false;
    for (size_t index = 0; index < tree.pattern_count; ++index) {
        tuple = tuple || tree.patterns[index].kind == SOL_PATTERN_TUPLE;
        record = record || tree.patterns[index].kind == SOL_PATTERN_RECORD;
        binding = binding || tree.patterns[index].kind == SOL_PATTERN_BINDING;
    }
    CHECK(tuple && record && binding);
    bool nested_bare_binding = false;
    for (size_t index = 0; index < tree.pattern_count; ++index) {
        nested_bare_binding = nested_bare_binding
            || (tree.patterns[index].kind == SOL_PATTERN_BINDING
                && span_text_equal(&source, tree.patterns[index].name, "inner"));
    }
    CHECK(nested_bare_binding);
    CHECK(tree.match_arms[0].guard < tree.expression_count);
    check_ast_links(&tree);

    SolPatternBindingId child = tree.patterns[tree.match_arms[0].pattern].first_binding;
    CHECK(child < tree.pattern_binding_count);
    if (child < tree.pattern_binding_count) {
        SolPatternId owned = tree.pattern_bindings[child].pattern;
        tree.pattern_bindings[child].pattern = tree.match_arms[0].pattern;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.pattern_bindings[child].pattern = owned;
    }
    SolExprId guard = tree.match_arms[0].guard;
    tree.match_arms[1].guard = guard;
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    tree.match_arms[1].guard = SOL_AST_NONE;
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char malformed[] =
        "module bad_patterns\n"
        "test \"unit\" match true { () => 0, true => 1 }\n"
        "test \"singleton\" match true { (item,) => 0, false => 1 }\n"
        "test \"large\" match true { "
        "(a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q) => 0, true => 1 }\n"
        "test \"separator\" match true { (left right) => 0, false => 1 }\n"
        "function recovered() -> Int64 { return 1 }\n";
    CHECK(sol_source_from_text(&source, "bad_patterns.sol", malformed));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    bool recovered = false;
    for (size_t index = 0; index < tree.item_count; ++index) {
        recovered = recovered || span_text_equal(&source, tree.items[index].name, "recovered");
    }
    CHECK(recovered);
    CHECK(diagnostics.count == 4);
    CHECK(tree.item_count == 5);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_callable_access_syntax(void) {
    static const char valid[] =
        "module access\n"
        "function access_values(left: borrow Text, right: inout Text, "
        "callback: function(borrow Text, inout Text) -> () effects { pure }) "
        "-> () effects { pure } { () }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "access.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(tree.parameter_count == 3);
    CHECK(tree.parameters[0].access == SOL_ACCESS_SHARED);
    CHECK(tree.parameters[1].access == SOL_ACCESS_EXCLUSIVE);
    SolTypeId callback = tree.parameters[2].type_id;
    CHECK(tree.types[callback].kind == SOL_SYNTAX_TYPE_FUNCTION);
    SolTypeArgumentId argument = tree.types[callback].first_argument;
    CHECK(tree.type_arguments[argument].access == SOL_ACCESS_SHARED);
    argument = tree.type_arguments[argument].next;
    CHECK(tree.type_arguments[argument].access == SOL_ACCESS_EXCLUSIVE);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char invalid[] =
        "module invalid_access\n"
        "record Bad { field: borrow Text }\n"
        "enum BadEnum { item(value: inout Text) }\n"
        "type BadAlias = distinct borrow Text\n"
        "record BadGeneric { field: Option<borrow Text> }\n"
        "capability Parent { function read() -> Int64 effects { pure } }\n"
        "capability Child derives_from source: borrow capability Parent "
        "{ function read() -> Int64 effects { pure } { return source.read() } }\n"
        "function bad(value: Text, callback: function() -> borrow Text "
        "effects { pure }) -> inout Text effects { pure } { value }\n";
    CHECK(sol_source_from_text(&source, "invalid_access.sol", invalid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    size_t invalid_access = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        invalid_access += strcmp(diagnostics.items[index].code, "SOL-PARSE-021") == 0;
    }
    CHECK(invalid_access == 7);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static bool parse_has_code(const char *text, const char *code) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "parsed.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    sol_parse(&source, &tokens, &tree, &diagnostics);
    bool found = code == NULL ? !sol_diagnostics_has_errors(&diagnostics) : false;
    for (size_t index = 0; code != NULL && index < diagnostics.count; ++index) {
        found = found || strcmp(diagnostics.items[index].code, code) == 0;
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
    return found;
}

/* `region` and `modify` are not keywords: the old block forms no longer parse
   as statements, and both words are ordinary names. */
static void test_region_and_modify_are_names(void) {
    CHECK(parse_has_code("module bad\nfunction f() -> () { region outer { let value = 1 } }\n",
        "SOL-PARSE-001"));
    CHECK(parse_has_code("module bad\nfunction f(value: Int64) -> Int64 "
        "{ modify value { value += 1 } return value }\n", "SOL-PARSE-001"));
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
        "{ var value: Int64\nvalue = 1\nreturn value }\n", "SOL-PARSE-001"));
    CHECK(parse_has_code("module bad\nfunction f() -> () { var value: Int64 }\n",
        "SOL-PARSE-001"));
}

static void test_mutable_statement_syntax(void) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "mutable.sol",
        "module mutable\nrecord Pair { left: Int64, right: Int64 }\n"
        "function named(value: Int64) -> Int64 { return value }\n"
        "function f() -> Int64 { var value = Pair { left = 1, right = 2 }\n"
        "let observed = named(value = value.left)\nvalue = Pair { left = observed, "
        "right = 3 }\nreturn value.right }\n"));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    size_t variables = 0;
    size_t assignments = 0;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        variables += tree.statements[index].kind == SOL_STATEMENT_VAR;
        assignments += tree.statements[index].kind == SOL_STATEMENT_ASSIGNMENT;
    }
    CHECK(variables == 1);
    CHECK(assignments == 1);
    CHECK(tree.argument_count == 5);
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_projected_mutation_frontend(void) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    static const char valid[] =
        "module mutation\nfunction f() -> Int64 { "
        "var pending: Int64 = 0\nvar value = 1\nvalue += 2\nvalue -= 3\nvalue *= 4\n"
        "value /= 5\nvalue %= 6\nvalue = 7\nreturn value }\n";
    CHECK(sol_source_from_text(&source, "mutation.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    size_t compound_tokens = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        SolTokenKind kind = tokens.items[index].kind;
        compound_tokens += kind == SOL_TOKEN_PLUS_EQUAL || kind == SOL_TOKEN_MINUS_EQUAL
            || kind == SOL_TOKEN_STAR_EQUAL || kind == SOL_TOKEN_SLASH_EQUAL
            || kind == SOL_TOKEN_PERCENT_EQUAL;
    }
    CHECK(compound_tokens == 5);
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    size_t typed_vars = 0;
    size_t initialized_vars = 0;
    size_t assignments = 0;
    bool saw_compounds[5] = {false};
    for (size_t index = 0; index < tree.statement_count; ++index) {
        const SolStatement *statement = &tree.statements[index];
        if (statement->kind == SOL_STATEMENT_VAR) {
            CHECK(statement->as.let_statement.value != SOL_AST_NONE);
            if (statement->as.let_statement.type_id != SOL_AST_NONE) ++typed_vars;
            else ++initialized_vars;
        } else if (statement->kind == SOL_STATEMENT_ASSIGNMENT) {
            ++assignments;
            if (statement->as.assignment.operator_kind >= SOL_TOKEN_PLUS_EQUAL
                && statement->as.assignment.operator_kind <= SOL_TOKEN_PERCENT_EQUAL) {
                saw_compounds[statement->as.assignment.operator_kind
                    - SOL_TOKEN_PLUS_EQUAL] = true;
            }
        }
    }
    CHECK(typed_vars == 1);
    CHECK(initialized_vars == 1);
    CHECK(assignments == 6);
    for (size_t index = 0; index < 5; ++index) CHECK(saw_compounds[index]);
    check_ast_links(&tree);

    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind != SOL_STATEMENT_ASSIGNMENT) continue;
        SolTokenKind operator_kind = tree.statements[index].as.assignment.operator_kind;
        tree.statements[index].as.assignment.operator_kind = SOL_TOKEN_PLUS;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.statements[index].as.assignment.operator_kind = operator_kind;
        break;
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char malformed[] =
        "module bad\n"
        "function annotated() -> () { let value: Int64 = 1 }\n"
        "function missing() -> () { var value }\n";
    CHECK(sol_source_from_text(&source, "bad_mutation.sol", malformed));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_loop_statement_syntax(void) {
    static const char valid[] =
        "module loops\n"
        "function run(ready: Bool) -> () { "
        "while ready invariant { ready\nready == true } decreases { 1 } "
        "{ if ready { continue } else { break } }\n"
        "loop invariant { ready } { while ready { break }\nbreak } }\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "loops.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    size_t loop_keywords = 0;
    size_t clause_keywords = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        SolTokenKind kind = tokens.items[index].kind;
        loop_keywords += kind == SOL_TOKEN_LOOP || kind == SOL_TOKEN_WHILE
            || kind == SOL_TOKEN_BREAK || kind == SOL_TOKEN_CONTINUE;
        clause_keywords += kind == SOL_TOKEN_INVARIANT || kind == SOL_TOKEN_DECREASES;
    }
    CHECK(loop_keywords == 7);
    CHECK(clause_keywords == 3);
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    size_t loops = 0;
    size_t whiles = 0;
    size_t breaks = 0;
    size_t continues = 0;
    size_t invariants = 0;
    bool checked_decreases = false;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        const SolStatement *statement = &tree.statements[index];
        loops += statement->kind == SOL_STATEMENT_LOOP;
        whiles += statement->kind == SOL_STATEMENT_WHILE;
        breaks += statement->kind == SOL_STATEMENT_BREAK;
        continues += statement->kind == SOL_STATEMENT_CONTINUE;
        if (statement->kind == SOL_STATEMENT_LOOP) {
            CHECK(statement->as.loop_statement.condition == SOL_AST_NONE);
        } else if (statement->kind == SOL_STATEMENT_WHILE) {
            CHECK(statement->as.loop_statement.condition < tree.expression_count);
            CHECK(tree.expressions[statement->as.loop_statement.condition].kind
                == SOL_EXPR_PATH);
        } else if (statement->kind == SOL_STATEMENT_BREAK
            || statement->kind == SOL_STATEMENT_CONTINUE) {
            CHECK(statement->next == SOL_AST_NONE);
            CHECK(statement->as.expression == SOL_AST_NONE);
        }
        if (statement->kind == SOL_STATEMENT_LOOP
            || statement->kind == SOL_STATEMENT_WHILE) {
            SolLoopInvariantId invariant
                = statement->as.loop_statement.first_invariant;
            while (invariant != SOL_AST_NONE) {
                CHECK(invariant < tree.loop_invariant_count);
                if (invariant >= tree.loop_invariant_count) break;
                const SolLoopInvariant *entry = &tree.loop_invariants[invariant];
                CHECK(entry->expression < tree.expression_count);
                CHECK(entry->span.start >= statement->as.loop_statement.invariant_span.start);
                CHECK(entry->span.end <= statement->as.loop_statement.invariant_span.end);
                ++invariants;
                invariant = entry->next;
            }
            if (statement->as.loop_statement.decreases != SOL_AST_NONE) {
                CHECK(statement->kind == SOL_STATEMENT_WHILE);
                CHECK(span_text_equal(&source,
                    statement->as.loop_statement.decreases_span,
                    "decreases { 1 }"));
                CHECK(tree.expressions[statement->as.loop_statement.decreases].kind
                    == SOL_EXPR_INTEGER);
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
    for (size_t index = 0; index < tree.statement_count; ++index) {
        SolStatement *statement = &tree.statements[index];
        if ((statement->kind != SOL_STATEMENT_LOOP
                && statement->kind != SOL_STATEMENT_WHILE)
            || statement->as.loop_statement.first_invariant == SOL_AST_NONE) continue;
        SolLoopInvariantId first = statement->as.loop_statement.first_invariant;
        SolLoopInvariantId next = tree.loop_invariants[first].next;
        tree.loop_invariants[first].next = first;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.loop_invariants[first].next = next;
        SolSpan span = statement->as.loop_statement.invariant_span;
        statement->as.loop_statement.invariant_span = (SolSpan){0};
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        statement->as.loop_statement.invariant_span = span;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
        break;
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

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
    CHECK(sol_source_from_text(&source, "bad_loops.sol", malformed));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    CHECK(diagnostics.count >= 12);
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

static void test_failure_statement_syntax(void) {
    static const char valid[] =
        "module failures\n"
        "function guard(ready: Bool, message: Text) -> () {\n"
        "panic message\n"
        "unreachable\n"
        "require ready else { panic \"required\" }\n"
        "}\n";
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "failures.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    size_t keywords[3] = {0};
    for (size_t index = 0; index < tokens.count; ++index) {
        SolTokenKind kind = tokens.items[index].kind;
        keywords[0] += kind == SOL_TOKEN_REQUIRE;
        keywords[1] += kind == SOL_TOKEN_PANIC;
        keywords[2] += kind == SOL_TOKEN_UNREACHABLE;
    }
    CHECK(keywords[0] == 1);
    CHECK(keywords[1] == 2);
    CHECK(keywords[2] == 1);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_REQUIRE), "require") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_PANIC), "panic") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_UNREACHABLE), "unreachable") == 0);
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));

    SolStatementId panic_id = SOL_AST_NONE;
    SolStatementId unreachable_id = SOL_AST_NONE;
    SolStatementId require_id = SOL_AST_NONE;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind == SOL_STATEMENT_PANIC
            && panic_id == SOL_AST_NONE) panic_id = index;
        if (tree.statements[index].kind == SOL_STATEMENT_UNREACHABLE) {
            unreachable_id = index;
        }
        if (tree.statements[index].kind == SOL_STATEMENT_REQUIRE) require_id = index;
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
        SolStatement *statement = &tree.statements[require_id];
        CHECK(statement->as.require_statement.condition < tree.expression_count);
        CHECK(statement->as.require_statement.fallback_block < tree.expression_count);
        CHECK(tree.expressions[statement->as.require_statement.fallback_block].kind
            == SOL_EXPR_BLOCK);
    }

    if (panic_id < tree.statement_count) {
        SolExprId message = tree.statements[panic_id].as.panic_statement.message;
        tree.statements[panic_id].as.panic_statement.message = tree.expression_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.statements[panic_id].as.panic_statement.message = message;
    }
    if (require_id < tree.statement_count) {
        SolStatement *statement = &tree.statements[require_id];
        SolExprId fallback = statement->as.require_statement.fallback_block;
        statement->as.require_statement.fallback_block
            = statement->as.require_statement.condition;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        statement->as.require_statement.fallback_block = fallback;
    }
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    static const char malformed[] =
        "module bad_failures\n"
        "function missing_panic() -> () { panic }\n"
        "function missing_else() -> () { require true {} }\n"
        "function nonblock_fallback() -> () { require true else panic \"bad\" }\n"
        "function expression_position() -> () { return panic \"bad\" }\n";
    CHECK(sol_source_from_text(&source, "bad_failures.sol", malformed));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

/* Lexes and parses `text`; returns how many diagnostics carry `code`. */
static size_t parse_diagnostic_count(const char *text, const char *code) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "probe.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    size_t count = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        count += strcmp(diagnostics.items[index].code, code) == 0 ? 1 : 0;
        /* Every diagnostic names a place inside the source. */
        CHECK(diagnostics.items[index].span.start <= diagnostics.items[index].span.end);
        CHECK(diagnostics.items[index].span.end <= source.length);
    }
    check_ast_links(&tree);
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
    return count;
}

/* Parses `text` and checks that its only diagnostic is a missing separator,
   reported at the first occurrence of `at` with a message containing
   `message`; with `at` NULL, that it has no diagnostic at all. */
static void check_separator(const char *text, const char *at, const char *message) {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "separators.sol", text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (at == NULL) {
        if (diagnostics.count != 0) sol_diagnostics_render_human(stderr, &source, &diagnostics);
        CHECK(diagnostics.count == 0);
    } else {
        CHECK(diagnostics.count == 1);
        if (diagnostics.count == 1) {
            CHECK(strcmp(diagnostics.items[0].code, "SOL-PARSE-001") == 0);
            CHECK(strstr(diagnostics.items[0].message, message) != NULL);
            CHECK(diagnostics.items[0].span.start == (size_t)(strstr(text, at) - text));
        }
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
        "module s\nfunction f() -> Int64 { let x = 1, return x }\n", "SOL-PARSE-011") == 1);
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
        "module s\nfunction f() -> () { let r = 0 .. 3 }\n", "SOL-PARSE-001") == 0);
    CHECK(parse_diagnostic_count(
        "module s\nfunction f() -> () { let r = 0 .. 3 }\n", "SOL-PARSE-011") == 1);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "failing.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    size_t keywords[5] = {0};
    for (size_t index = 0; index < tokens.count; ++index) {
        SolTokenKind kind = tokens.items[index].kind;
        keywords[0] += kind == SOL_TOKEN_FAIL;
        keywords[1] += kind == SOL_TOKEN_TRY;
        keywords[2] += kind == SOL_TOKEN_RECOVER;
        keywords[3] += kind == SOL_TOKEN_FAILS;
        keywords[4] += kind == SOL_TOKEN_WHEN;
    }
    CHECK(keywords[0] == 2);
    CHECK(keywords[1] == 3);
    CHECK(keywords[2] == 2);
    CHECK(keywords[3] == 4);
    CHECK(keywords[4] == 2);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_FAIL), "fail") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_TRY), "try") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_RECOVER), "recover") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_FAILS), "fails") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_WHEN), "when") == 0);
    /* The names of the tokens after the removed `?` did not move. */
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_AT), "@") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_ARROW), "->") == 0);
    CHECK(strcmp(sol_token_kind_name(SOL_TOKEN_FAT_ARROW), "=>") == 0);
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    check_ast_links(&tree);
    CHECK(tree.item_count == 2);

    /* `fails<E>` atoms: one in the callback's function type, two in f's row. */
    size_t error_atoms = 0;
    size_t function_type_atoms = 0;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind != SOL_SYNTAX_TYPE_FUNCTION) continue;
        SolEffectId effect = tree.types[index].first_effect;
        CHECK(effect < tree.effect_count);
        if (effect < tree.effect_count) {
            CHECK(tree.effects[effect].is_fails);
            CHECK(span_text_equal(&source, tree.effects[effect].argument, "E"));
            ++function_type_atoms;
        }
    }
    CHECK(function_type_atoms == 1);
    for (size_t index = 0; index < tree.effect_count; ++index) {
        const SolEffect *effect = &tree.effects[index];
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
        const SolEffect *first = &tree.effects[tree.items[1].first_effect];
        CHECK(first->is_fails && span_text_equal(&source, first->span, "fails<E>"));
        const SolEffect *second = first->next < tree.effect_count
            ? &tree.effects[first->next] : first;
        CHECK(second->is_fails && span_text_equal(&source, second->span, "fails<Int64>"));
        const SolEffect *third = second->next < tree.effect_count
            ? &tree.effects[second->next] : second;
        CHECK(!third->is_fails && span_text_equal(&source, third->name, "panic"));
        CHECK(third->next == SOL_AST_NONE);
    }

    /* requires, ensures, then the `fails` clause with its four lines. */
    CHECK(tree.contract_clause_count == 3);
    CHECK(tree.contract_condition_count == 6);
    if (tree.contract_clause_count == 3 && tree.contract_condition_count == 6) {
        CHECK(tree.contract_clauses[0].kind == SOL_CONTRACT_REQUIRES);
        CHECK(tree.contract_clauses[1].kind == SOL_CONTRACT_ENSURES);
        CHECK(tree.contract_clauses[2].kind == SOL_CONTRACT_FAILS);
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
            const SolContractCondition *condition = &tree.contract_conditions[2 + line];
            CHECK(condition->owner_clause == 2);
            CHECK(condition->next == (line == 3 ? SOL_AST_NONE : 3 + line));
            CHECK(span_text_equal(&source, condition->span, lines[line]));
            if (errors[line] != NULL) {
                CHECK(condition->pattern == SOL_AST_NONE);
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
                CHECK(condition->error == SOL_AST_NONE);
                CHECK(condition->expression == SOL_AST_NONE);
                CHECK(condition->pattern < tree.pattern_count);
                if (condition->pattern < tree.pattern_count) {
                    CHECK(span_text_equal(&source,
                        tree.patterns[condition->pattern].span, patterns[line]));
                }
            }
        }
        if (tree.contract_conditions[2].error < tree.expression_count) {
            CHECK(tree.expressions[tree.contract_conditions[2].error].kind
                == SOL_EXPR_CALL);
        }
        if (tree.contract_conditions[3].pattern < tree.pattern_count) {
            const SolPattern *payload
                = &tree.patterns[tree.contract_conditions[3].pattern];
            CHECK(payload->kind == SOL_PATTERN_VARIANT);
            CHECK(payload->first_binding != SOL_AST_NONE);
            CHECK(!payload->has_type);
        }
        if (tree.contract_conditions[5].pattern < tree.pattern_count) {
            CHECK(tree.patterns[tree.contract_conditions[5].pattern].kind
                == SOL_PATTERN_WILDCARD);
        }
    }

    size_t fail_statements = 0;
    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind != SOL_STATEMENT_FAIL) continue;
        ++fail_statements;
        SolExprId error = tree.statements[index].as.fail_statement.error;
        CHECK(error < tree.expression_count);
        CHECK(tree.statements[index].span.start < tree.expressions[error].span.start);
        CHECK(tree.statements[index].span.end == tree.expressions[error].span.end);
    }
    CHECK(fail_statements == 2);

    size_t plain = 0;
    size_t recovered = 0;
    size_t arms = 0;
    size_t guards = 0;
    SolExprId plain_try = SOL_AST_NONE;
    SolExprId recovered_try = SOL_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const SolExpr *expression = &tree.expressions[index];
        if (expression->kind != SOL_EXPR_TRY) continue;
        CHECK(tree.expressions[expression->as.try_expr.call].kind == SOL_EXPR_CALL);
        CHECK(expression->span.start
            < tree.expressions[expression->as.try_expr.call].span.start);
        if (!expression->as.try_expr.has_recover) {
            ++plain;
            plain_try = index;
            CHECK(expression->as.try_expr.first_arm == SOL_AST_NONE);
            CHECK(expression->span.end
                == tree.expressions[expression->as.try_expr.call].span.end);
            continue;
        }
        ++recovered;
        recovered_try = index;
        size_t steps = 0;
        for (SolMatchArmId arm = expression->as.try_expr.first_arm;
            arm != SOL_AST_NONE && arm < tree.match_arm_count
                && steps++ < tree.match_arm_count;
            arm = tree.match_arms[arm].next) {
            ++arms;
            guards += tree.match_arms[arm].guard != SOL_AST_NONE ? 1 : 0;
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

    /* Structure the later passes rely on. */
    if (plain_try != SOL_AST_NONE && recovered_try != SOL_AST_NONE) {
        SolExpr *plain_expression = &tree.expressions[plain_try];
        SolExpr *recovered_expression = &tree.expressions[recovered_try];
        SolExprId call = plain_expression->as.try_expr.call;
        plain_expression->as.try_expr.call = tree.expression_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        /* What `try` covers must be a call. */
        plain_expression->as.try_expr.call
            = tree.expressions[call].as.call.callee;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        plain_expression->as.try_expr.call = call;
        plain_expression->as.try_expr.has_recover = true;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        plain_expression->as.try_expr.has_recover = false;

        SolMatchArmId first_arm = recovered_expression->as.try_expr.first_arm;
        recovered_expression->as.try_expr.first_arm = SOL_AST_NONE;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        recovered_expression->as.try_expr.first_arm = tree.match_arm_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        recovered_expression->as.try_expr.first_arm = first_arm;
        recovered_expression->as.try_expr.has_recover = false;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        recovered_expression->as.try_expr.has_recover = true;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
    }
    for (size_t index = 0; index < tree.statement_count; ++index) {
        if (tree.statements[index].kind != SOL_STATEMENT_FAIL) continue;
        SolExprId error = tree.statements[index].as.fail_statement.error;
        tree.statements[index].as.fail_statement.error = tree.expression_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.statements[index].as.fail_statement.error = error;
        break;
    }
    for (size_t index = 0; index < tree.effect_count; ++index) {
        if (!tree.effects[index].is_fails) continue;
        SolTypeId error_type = tree.effects[index].error_type;
        tree.effects[index].error_type = tree.type_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.effects[index].error_type = error_type;
        tree.effects[index].is_pure = true;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.effects[index].is_pure = false;
        break;
    }
    if (tree.contract_condition_count == 6) {
        SolContractCondition *guard = &tree.contract_conditions[2];
        SolContractCondition *line = &tree.contract_conditions[3];
        SolContractCondition *ensures = &tree.contract_conditions[1];
        SolExprId error = guard->error;
        SolExprId condition = guard->expression;
        SolPatternId pattern = line->pattern;
        /* A guard with a pattern, without its condition, with an error out
           of range, and with its error after its condition. */
        guard->pattern = tree.contract_conditions[5].pattern;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        guard->pattern = SOL_AST_NONE;
        guard->expression = SOL_AST_NONE;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        guard->expression = condition;
        guard->error = tree.expression_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        guard->error = condition;
        guard->expression = error;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        guard->error = error;
        guard->expression = condition;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
        /* A pattern line without its pattern, with a pattern out of range or
           one that starts elsewhere than its line, with a condition, and
           with an error. */
        line->pattern = SOL_AST_NONE;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        line->pattern = tree.pattern_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        line->pattern = tree.contract_conditions[5].pattern;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        line->pattern = pattern;
        line->expression = condition;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        line->expression = SOL_AST_NONE;
        line->error = error;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        line->error = SOL_AST_NONE;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
        /* An ensures condition with a pattern or an error. */
        ensures->pattern = pattern;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        ensures->pattern = SOL_AST_NONE;
        ensures->error = error;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        ensures->error = SOL_AST_NONE;
        /* Only a `fails` pattern line goes without a condition. */
        SolExprId predicate = ensures->expression;
        ensures->expression = SOL_AST_NONE;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        ensures->expression = predicate;
        tree.contract_clauses[2].kind = (SolContractClauseKind)(SOL_CONTRACT_FAILS + 1);
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.contract_clauses[2].kind = SOL_CONTRACT_FAILS;
    }
    CHECK(sol_syntax_contracts_validate(&source, &tree));

    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

/* Finds the `fails` clause of the only function that has one. */
static SolContractClauseId find_fails_clause(const SolSyntaxTree *tree) {
    for (size_t index = 0; index < tree->contract_clause_count; ++index) {
        if (tree->contract_clauses[index].kind == SOL_CONTRACT_FAILS) return index;
    }
    return SOL_AST_NONE;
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "guards.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    SolContractClauseId clause = find_fails_clause(&tree);
    CHECK(clause != SOL_AST_NONE);
    size_t line = 0;
    SolContractConditionId first_guard = SOL_AST_NONE;
    SolContractConditionId first_pattern = SOL_AST_NONE;
    for (SolContractConditionId condition_id = clause == SOL_AST_NONE
            ? SOL_AST_NONE : tree.contract_clauses[clause].first_condition;
        condition_id != SOL_AST_NONE && condition_id < tree.contract_condition_count
            && line < expected_count;
        condition_id = tree.contract_conditions[condition_id].next, ++line) {
        const SolContractCondition *condition = &tree.contract_conditions[condition_id];
        CHECK(span_text_equal(&source, condition->span, expected[line].line));
        if (expected[line].error != NULL) {
            if (first_guard == SOL_AST_NONE) first_guard = condition_id;
            CHECK(condition->pattern == SOL_AST_NONE);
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
            if (first_pattern == SOL_AST_NONE) first_pattern = condition_id;
            CHECK(condition->error == SOL_AST_NONE);
            CHECK(condition->expression == SOL_AST_NONE);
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
    for (SolContractConditionId condition_id = first_guard;
        condition_id != SOL_AST_NONE && condition_id < tree.contract_condition_count;
        condition_id = tree.contract_conditions[condition_id].next) {
        SolExprId error = tree.contract_conditions[condition_id].error;
        if (error >= tree.expression_count) continue;
        if (span_text_equal(&source, tree.expressions[error].span, "(x, y)")) {
            CHECK(tree.expressions[error].kind == SOL_EXPR_TUPLE);
        } else if (span_text_equal(&source, tree.expressions[error].span, "R { code = x }")) {
            CHECK(tree.expressions[error].kind == SOL_EXPR_RECORD);
        } else if (span_text_equal(&source, tree.expressions[error].span, "E.a(x)")) {
            CHECK(tree.expressions[error].kind == SOL_EXPR_CALL);
        }
    }
    /* A typed pattern belongs to recover arms only, never to a fails line. */
    if (first_pattern != SOL_AST_NONE && first_guard != SOL_AST_NONE) {
        SolPattern *pattern = &tree.patterns[tree.contract_conditions[first_pattern].pattern];
        CHECK(tree.parameter_count >= 1);
        pattern->has_type = true;
        pattern->type_id = tree.parameters[0].type_id;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        pattern->has_type = false;
        pattern->type_id = 0;
        /* A guard without its error is a pattern line without a pattern. */
        SolContractCondition *guard = &tree.contract_conditions[first_guard];
        SolExprId error = guard->error;
        guard->error = SOL_AST_NONE;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        guard->error = error;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

/* The arm of the only `try … recover` whose pattern starts with `text`. */
static const SolMatchArm *find_recover_arm(
    const SolSource *source,
    const SolSyntaxTree *tree,
    const char *text
) {
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const SolExpr *expression = &tree->expressions[index];
        if (expression->kind != SOL_EXPR_TRY) continue;
        for (SolMatchArmId arm = expression->as.try_expr.first_arm;
            arm != SOL_AST_NONE && arm < tree->match_arm_count;
            arm = tree->match_arms[arm].next) {
            const SolPattern *pattern = &tree->patterns[tree->match_arms[arm].pattern];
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
        SolPatternKind kind;
        const char *name;
        const char *type;
    } expected[] = {
        {"whole: E", SOL_PATTERN_BINDING, "whole", "E"},
        {"_: Text", SOL_PATTERN_BINDING, "_", "Text"},
        {"()", SOL_PATTERN_WILDCARD, NULL, "()"},
        {"pair: (Int64, Text)", SOL_PATTERN_BINDING, "pair", "(Int64, Text)"},
        {"missing: Option<Int64>", SOL_PATTERN_BINDING, "missing", "Option<Int64>"},
    };
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "typed.sol", source_text));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    if (sol_diagnostics_has_errors(&diagnostics)) {
        sol_diagnostics_render_human(stderr, &source, &diagnostics);
    }
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    check_ast_links(&tree);
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    for (size_t index = 0; index < sizeof expected / sizeof expected[0]; ++index) {
        const SolMatchArm *arm = find_recover_arm(&source, &tree, expected[index].pattern);
        CHECK(arm != NULL);
        if (arm == NULL) continue;
        const SolPattern *pattern = &tree.patterns[arm->pattern];
        CHECK(pattern->kind == expected[index].kind);
        CHECK(pattern->has_type);
        CHECK(pattern->first_binding == SOL_AST_NONE);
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
    const SolMatchArm *variant = find_recover_arm(&source, &tree, "a(n)");
    const SolMatchArm *bare = find_recover_arm(&source, &tree, "b");
    CHECK(variant != NULL && bare != NULL);
    if (bare != NULL) CHECK(!tree.patterns[bare->pattern].has_type);

    /* The validator rejects a typed pattern below the top level, in a
       match arm, of a kind other than a binding or wildcard, with its type
       out of range, or with a type written outside the pattern. */
    const SolMatchArm *whole = find_recover_arm(&source, &tree, "whole: E");
    SolMatchArmId match_arm = SOL_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        if (tree.expressions[index].kind == SOL_EXPR_MATCH) {
            match_arm = tree.expressions[index].as.match_expr.first_arm;
        }
    }
    CHECK(match_arm < tree.match_arm_count);
    if (variant != NULL && whole != NULL && match_arm < tree.match_arm_count) {
        SolPattern *outer = &tree.patterns[variant->pattern];
        SolTypeId whole_type = tree.patterns[whole->pattern].type_id;
        CHECK(outer->first_binding < tree.pattern_binding_count);
        if (outer->first_binding < tree.pattern_binding_count) {
            SolPattern *inner
                = &tree.patterns[tree.pattern_bindings[outer->first_binding].pattern];
            inner->has_type = true;
            inner->type_id = whole_type;
            CHECK(!sol_syntax_contracts_validate(&source, &tree));
            inner->has_type = false;
        }
        outer->has_type = true;
        outer->type_id = whole_type;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        outer->has_type = false;
        SolPattern *matched = &tree.patterns[tree.match_arms[match_arm].pattern];
        matched->has_type = true;
        matched->type_id = whole_type;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        matched->has_type = false;
        SolPattern *typed = &tree.patterns[whole->pattern];
        typed->type_id = tree.type_count;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        /* The type of g's first parameter is written before the arm. */
        typed->type_id = tree.parameters[0].type_id;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        typed->type_id = whole_type;
        CHECK(sol_syntax_contracts_validate(&source, &tree));
    }
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

    /* `name: Type` is not a pattern of a match arm. */
    CHECK(parse_diagnostic_count(
        "module typed_match\n"
        "function f(x: Int64) -> Int64 { return match x { value: Int64 => value } }\n",
        "SOL-PARSE-001") == 1);
}

static void test_failure_effect_diagnostics(void) {
    /* Clauses come as effects, requires, ensures, fails, each at most once. */
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function ordered(value: Int64) -> Bool effects { fails<Int64> }\n"
        "requires { true } ensures { true } fails { Int64 } { return true }\n",
        "SOL-PARSE-009") == 0);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 } ensures { true }\n"
        "{ return true }\n",
        "SOL-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 } requires { true }\n"
        "{ return true }\n",
        "SOL-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function early(value: Int64) -> Bool fails { Int64 }\n"
        "effects { fails<Int64> } { return true }\n",
        "SOL-PARSE-009") == 1);
    CHECK(parse_diagnostic_count(
        "module order\n"
        "function twice(value: Int64) -> Bool effects { fails<Int64> }\n"
        "fails { Int64 } fails { Int64 } { return true }\n",
        "SOL-PARSE-008") == 1);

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
    CHECK(parse_diagnostic_count(misplaced_try, "SOL-PARSE-027") == 3);
    CHECK(parse_diagnostic_count(misplaced_try, "SOL-PARSE-011") == 0);
    CHECK(parse_diagnostic_count(
        "module tries\n"
        "function f(x: Int64) -> Int64 { return try f(x) recover { Int64 => } }\n",
        "SOL-PARSE-011") == 1);

    /* The condition and the error of a guard see the entry state only. */
    CHECK(parse_diagnostic_count(
        "module entry_state\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when result == 1, 2 when old(value) == 1 } { return 1 }\n",
        "SOL-PARSE-017") == 2);
    CHECK(parse_diagnostic_count(
        "module entry_state\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { result when value > 1, old(value) when value > 2 } { return 1 }\n",
        "SOL-PARSE-017") == 2);
    CHECK(parse_diagnostic_count(
        "module separators\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when value > 0 Int64 } { return 1 }\n",
        "SOL-PARSE-017") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_condition\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { 1 when } { return 1 }\n",
        "SOL-PARSE-011") == 1);
    /* A line that is not exactly a pattern is a guard and needs `when`. */
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { value + 1 } { return 1 }\n",
        "SOL-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "enum E { a }\n"
        "function f(value: Int64) -> Int64 effects { fails<E> }\n"
        "fails { E.a } { return 1 }\n",
        "SOL-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module missing_when\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "fails { Int64 Int64 } { return 1 }\n",
        "SOL-PARSE-001") == 1);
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
        "SOL-PARSE-001") == 0);
    CHECK(parse_diagnostic_count(
        "module pattern_lines\n"
        "enum E { a(n: Int64), b }\n"
        "function f(value: Int64) -> Int64 effects { fails<E> }\n"
        "fails { a(_), b } { return 1 }\n",
        "SOL-PARSE-001") == 0);
    /* `when` belongs to `fails` lines; the removed outcome qualifiers are
       no longer contract syntax. */
    CHECK(parse_diagnostic_count(
        "module foreign_when\n"
        "function f(value: Int64) -> Int64 requires { value > 0 when true } { return 1 }\n",
        "SOL-PARSE-017") >= 1);
    CHECK(parse_diagnostic_count(
        "module qualifiers\n"
        "function f(value: Int64) -> Int64 ensures { success => true } { return 1 }\n",
        "SOL-PARSE-017") >= 1);
    /* A refinement's `fails` takes the error a failed construction fails
       with; it cannot be left empty or run into the next declaration. */
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n",
        "SOL-PARSE-011") == 1);
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n"
        "function f() -> Int64 { return 1 }\n",
        "SOL-PARSE-011") == 1);
    CHECK(parse_diagnostic_count(
        "module refinement\n"
        "type P = refined Int64 where true fails\n"
        "type Q = distinct Int64\n",
        "SOL-PARSE-011") == 1);
    CHECK(parse_has_code(
        "module refinement\n"
        "enum E { negative }\n"
        "type P = refined Int64 where self >= 0 fails E.negative\n",
        NULL));

    /* `fails` needs its error type, and `fail` its error. */
    CHECK(parse_diagnostic_count(
        "module atom\nfunction f() -> Int64 effects { fails } { return 1 }\n",
        "SOL-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module atom\nfunction f() -> Int64 effects { fails<> } { return 1 }\n",
        "SOL-PARSE-001") == 1);
    CHECK(parse_diagnostic_count(
        "module statement\nfunction f() -> Int64 { fail }\n",
        "SOL-PARSE-011") == 1);
    /* A predicate has no statements that leave the function. */
    CHECK(parse_diagnostic_count(
        "module predicate\n"
        "function f(value: Int64) -> Int64 effects { fails<Int64> }\n"
        "requires { if value > 0 { true } else { fail 1 } } { return 1 }\n",
        "SOL-PARSE-022") == 1);

    /* The five new words are reserved everywhere a name is expected. */
    static const char *const words[5] = {"fail", "try", "recover", "fails", "when"};
    for (size_t word = 0; word < 5; ++word) {
        char text[256];
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction %s() -> Int64 { return 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "SOL-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f(%s: Int64) -> Int64 { return 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "SOL-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nrecord R { %s: Int64 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "SOL-PARSE-001") == 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f() -> Int64 { let %s = 1\nreturn 1 }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "SOL-PARSE-001") >= 1);
        (void)snprintf(text, sizeof(text),
            "module reserved\nfunction f(x: Int64) -> Int64 { return x.%s }\n", words[word]);
        CHECK(parse_diagnostic_count(text, "SOL-PARSE-001") == 1);
    }

    /* `?` is no token any more. */
    static const char question[] =
        "module question\nfunction f(x: Int64) -> Int64 { return x? }\n";
    CHECK(parse_diagnostic_count(question, "SOL-LEX-001") == 1);
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    CHECK(sol_source_from_text(&source, "question.sol", question));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    size_t invalid = 0;
    for (size_t index = 0; index < tokens.count; ++index) {
        if (tokens.items[index].kind != SOL_TOKEN_INVALID) continue;
        ++invalid;
        CHECK(span_text_equal(&source, tokens.items[index].span, "?"));
    }
    CHECK(invalid == 1);
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(span_text_equal(&source, diagnostics.items[0].span, "?"));
    }
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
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
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    CHECK(sol_source_from_text(&source, "tuples.sol", valid));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    check_ast_links(&tree);

    size_t tuples = 0;
    size_t numeric_fields = 0;
    SolExprId first_tuple = SOL_AST_NONE;
    SolExprId second_tuple = SOL_AST_NONE;
    for (size_t index = 0; index < tree.expression_count; ++index) {
        const SolExpr *expression = &tree.expressions[index];
        if (expression->kind == SOL_EXPR_TUPLE) {
            if (first_tuple == SOL_AST_NONE) first_tuple = index;
            else if (second_tuple == SOL_AST_NONE) second_tuple = index;
            ++tuples;
        } else if (expression->kind == SOL_EXPR_FIELD
            && (span_text_equal(&source, expression->as.field.name, "0")
                || span_text_equal(&source, expression->as.field.name, "1")
                || span_text_equal(&source, expression->as.field.name, "15"))) {
            ++numeric_fields;
        }
    }
    CHECK(tuples == 5);
    CHECK(numeric_fields == 3);
    size_t tuple_types = 0;
    SolTypeId first_tuple_type = SOL_AST_NONE;
    for (size_t index = 0; index < tree.type_count; ++index) {
        if (tree.types[index].kind == SOL_SYNTAX_TYPE_TUPLE) {
            if (first_tuple_type == SOL_AST_NONE) first_tuple_type = index;
            ++tuple_types;
        }
    }
    CHECK(tuple_types == 2);

    if (first_tuple < tree.expression_count) {
        SolArgumentId first = tree.expressions[first_tuple].as.tuple.first_element;
        CHECK(first < tree.argument_count);
        if (first < tree.argument_count) {
            SolArgumentId second = tree.arguments[first].next;
            SolArgument saved = tree.arguments[first];
            tree.arguments[first].next = first;
            CHECK(!sol_syntax_contracts_validate(&source, &tree));
            tree.arguments[first] = saved;
            tree.arguments[first].is_named = true;
            tree.arguments[first].name = tree.expressions[tree.arguments[first].value].span;
            CHECK(!sol_syntax_contracts_validate(&source, &tree));
            tree.arguments[first] = saved;
            if (second < tree.argument_count) {
                tree.expressions[first_tuple].as.tuple.first_element = second;
                CHECK(!sol_syntax_contracts_validate(&source, &tree));
                tree.expressions[first_tuple].as.tuple.first_element = first;
            }
        }
    }
    if (first_tuple < tree.expression_count && second_tuple < tree.expression_count) {
        SolArgumentId saved = tree.expressions[second_tuple].as.tuple.first_element;
        tree.expressions[second_tuple].as.tuple.first_element
            = tree.expressions[first_tuple].as.tuple.first_element;
        CHECK(!sol_syntax_contracts_validate(&source, &tree));
        tree.expressions[second_tuple].as.tuple.first_element = saved;
    }
    if (first_tuple_type < tree.type_count) {
        SolTypeArgumentId first = tree.types[first_tuple_type].first_argument;
        CHECK(first < tree.type_argument_count);
        if (first < tree.type_argument_count) {
            SolTypeArgumentId next = tree.type_arguments[first].next;
            tree.type_arguments[first].next = first;
            CHECK(!sol_syntax_contracts_validate(&source, &tree));
            tree.type_arguments[first].next = next;
        }
    }
    CHECK(sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);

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
    CHECK(sol_source_from_text(&source, "bad_tuples.sol", malformed));
    sol_tokens_init(&tokens);
    sol_diagnostics_init(&diagnostics);
    sol_syntax_tree_init(&tree);
    CHECK(sol_lex(&source, &tokens, &diagnostics));
    CHECK(sol_parse(&source, &tokens, &tree, &diagnostics));
    CHECK(sol_diagnostics_has_errors(&diagnostics));
    size_t tuple_errors = 0;
    for (size_t index = 0; index < diagnostics.count; ++index) {
        tuple_errors += strcmp(diagnostics.items[index].code, "SOL-PARSE-024") == 0;
    }
    CHECK(tuple_errors >= 7);
    bool recovered = false;
    for (size_t index = 0; index < tree.item_count; ++index) {
        recovered = recovered || span_text_equal(&source, tree.items[index].name, "recovered");
    }
    CHECK(recovered);
    CHECK(!sol_syntax_contracts_validate(&source, &tree));
    sol_syntax_tree_free(&tree);
    sol_diagnostics_free(&diagnostics);
    sol_tokens_free(&tokens);
    sol_source_free(&source);
}

/* A parsed source whose first item is a function: the data layer tests look
   at the statements of its body in order. */
typedef struct {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree tree;
    bool clean;
} DataParse;

static void data_parse_open(DataParse *parse, const char *text) {
    CHECK(sol_source_from_text(&parse->source, "data.sol", text));
    sol_tokens_init(&parse->tokens);
    sol_diagnostics_init(&parse->diagnostics);
    sol_syntax_tree_init(&parse->tree);
    CHECK(sol_lex(&parse->source, &parse->tokens, &parse->diagnostics));
    sol_parse(&parse->source, &parse->tokens, &parse->tree, &parse->diagnostics);
    parse->clean = !sol_diagnostics_has_errors(&parse->diagnostics);
    if (parse->clean) {
        check_ast_links(&parse->tree);
        CHECK(sol_syntax_contracts_validate(&parse->source, &parse->tree));
    }
}

static void data_parse_close(DataParse *parse) {
    sol_syntax_tree_free(&parse->tree);
    sol_diagnostics_free(&parse->diagnostics);
    sol_tokens_free(&parse->tokens);
    sol_source_free(&parse->source);
}

/* The statement at a position in the body of the first item, or NULL. */
static const SolStatement *data_statement(const DataParse *parse, size_t position) {
    if (parse->tree.item_count == 0) return NULL;
    SolExprId body = parse->tree.items[0].body;
    if (body >= parse->tree.expression_count
        || parse->tree.expressions[body].kind != SOL_EXPR_BLOCK) return NULL;
    SolStatementId id = parse->tree.expressions[body].as.block.first_statement;
    for (size_t index = 0; index < position && id != SOL_AST_NONE; ++index) {
        id = parse->tree.statements[id].next;
    }
    return id < parse->tree.statement_count ? &parse->tree.statements[id] : NULL;
}

/* The value of the `let` at a position in the body of the first item. */
static const SolExpr *data_let_value(const DataParse *parse, size_t position) {
    const SolStatement *statement = data_statement(parse, position);
    if (statement == NULL || (statement->kind != SOL_STATEMENT_LET
            && statement->kind != SOL_STATEMENT_VAR)) return NULL;
    SolExprId value = statement->as.let_statement.value;
    return value < parse->tree.expression_count ? &parse->tree.expressions[value] : NULL;
}

static size_t data_argument_count(const SolSyntaxTree *tree, SolArgumentId first) {
    size_t count = 0;
    for (SolArgumentId id = first; id != SOL_AST_NONE && count <= tree->argument_count;
        id = tree->arguments[id].next) ++count;
    return count;
}

static bool data_is_path(const DataParse *parse, SolExprId id, const char *name) {
    return id < parse->tree.expression_count
        && parse->tree.expressions[id].kind == SOL_EXPR_PATH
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
    const SolExpr *pair = data_let_value(&parse, 0);
    CHECK(pair != NULL && pair->kind == SOL_EXPR_COLLECTION);
    if (pair != NULL && pair->kind == SOL_EXPR_COLLECTION) {
        CHECK(!pair->as.collection.is_map);
        CHECK(data_argument_count(&parse.tree, pair->as.collection.first_element) == 2);
        SolArgumentId first = pair->as.collection.first_element;
        CHECK(data_is_path(&parse, parse.tree.arguments[first].value, "a"));
        CHECK(data_is_path(&parse,
            parse.tree.arguments[parse.tree.arguments[first].next].value, "b"));
        CHECK(span_text_equal(&parse.source, pair->span, "[a, b]"));
    }
    const SolExpr *empty = data_let_value(&parse, 1);
    CHECK(empty != NULL && empty->kind == SOL_EXPR_COLLECTION);
    if (empty != NULL && empty->kind == SOL_EXPR_COLLECTION) {
        CHECK(!empty->as.collection.is_map);
        CHECK(empty->as.collection.first_element == SOL_AST_NONE);
    }
    /* A map's arguments alternate key and value. */
    const SolExpr *stock = data_let_value(&parse, 2);
    CHECK(stock != NULL && stock->kind == SOL_EXPR_COLLECTION);
    if (stock != NULL && stock->kind == SOL_EXPR_COLLECTION) {
        CHECK(stock->as.collection.is_map);
        CHECK(data_argument_count(&parse.tree, stock->as.collection.first_element) == 4);
        SolArgumentId key = stock->as.collection.first_element;
        SolArgumentId value = parse.tree.arguments[key].next;
        CHECK(parse.tree.expressions[parse.tree.arguments[key].value].kind
            == SOL_EXPR_STRING);
        CHECK(data_is_path(&parse, parse.tree.arguments[value].value, "a"));
    }
    const SolExpr *none = data_let_value(&parse, 3);
    CHECK(none != NULL && none->kind == SOL_EXPR_COLLECTION);
    if (none != NULL && none->kind == SOL_EXPR_COLLECTION) {
        CHECK(none->as.collection.is_map);
        CHECK(none->as.collection.first_element == SOL_AST_NONE);
    }
    const SolExpr *trailing = data_let_value(&parse, 4);
    CHECK(trailing != NULL && trailing->kind == SOL_EXPR_COLLECTION);
    if (trailing != NULL && trailing->kind == SOL_EXPR_COLLECTION) {
        CHECK(data_argument_count(&parse.tree, trailing->as.collection.first_element) == 2);
    }
    data_parse_close(&parse);

    /* One literal cannot mix list elements and map entries. */
    CHECK(parse_has_code("module mixed\nfunction f() -> () { let bad = [1, 2: 3] }\n",
        "SOL-PARSE-029"));
    CHECK(parse_has_code("module mixed\nfunction f() -> () { let bad = [1: 2, 3] }\n",
        "SOL-PARSE-029"));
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
    const SolExpr *one = data_let_value(&parse, 0);
    CHECK(one != NULL && one->kind == SOL_EXPR_BINARY
        && one->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET);
    if (one != NULL && one->kind == SOL_EXPR_BINARY) {
        CHECK(data_is_path(&parse, one->as.binary.left, "xs"));
        CHECK(data_is_path(&parse, one->as.binary.right, "i"));
        CHECK(span_text_equal(&parse.source, one->span, "xs[i]"));
    }
    /* `grid[r][c]` indexes the result of `grid[r]`. */
    const SolExpr *cell = data_let_value(&parse, 1);
    CHECK(cell != NULL && cell->kind == SOL_EXPR_BINARY
        && cell->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET);
    if (cell != NULL && cell->kind == SOL_EXPR_BINARY) {
        CHECK(data_is_path(&parse, cell->as.binary.right, "c"));
        const SolExpr *row = &parse.tree.expressions[cell->as.binary.left];
        CHECK(row->kind == SOL_EXPR_BINARY
            && row->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET);
        if (row->kind == SOL_EXPR_BINARY) {
            CHECK(data_is_path(&parse, row->as.binary.left, "grid"));
            CHECK(data_is_path(&parse, row->as.binary.right, "r"));
        }
    }
    const SolExpr *shifted = data_let_value(&parse, 2);
    CHECK(shifted != NULL && shifted->kind == SOL_EXPR_BINARY
        && shifted->as.binary.operator_kind == SOL_TOKEN_LEFT_BRACKET);
    if (shifted != NULL && shifted->kind == SOL_EXPR_BINARY) {
        const SolExpr *index = &parse.tree.expressions[shifted->as.binary.right];
        CHECK(index->kind == SOL_EXPR_BINARY && index->as.binary.operator_kind == SOL_TOKEN_PLUS);
    }
    data_parse_close(&parse);

    /* A `[` on a new line starts a list literal, not an index. */
    data_parse_open(&parse,
        "module lines\n"
        "function f(xs: List<Int64>) -> () {\n"
        "    xs\n"
        "    [1, 2]\n"
        "}\n");
    const SolStatement *first = data_statement(&parse, 0);
    const SolStatement *second = data_statement(&parse, 1);
    CHECK(first != NULL && first->kind == SOL_STATEMENT_EXPRESSION
        && data_is_path(&parse, first->as.expression, "xs"));
    CHECK(second != NULL && second->kind == SOL_STATEMENT_EXPRESSION
        && second->as.expression < parse.tree.expression_count
        && parse.tree.expressions[second->as.expression].kind == SOL_EXPR_COLLECTION);
    data_parse_close(&parse);
}

/* The iteration of a `for` statement at a position in the first item's body. */
static const SolExpr *data_for_iteration(const DataParse *parse, size_t position) {
    const SolStatement *statement = data_statement(parse, position);
    if (statement == NULL || statement->kind != SOL_STATEMENT_FOR
        || statement->as.expression >= parse->tree.expression_count) return NULL;
    const SolExpr *iteration = &parse->tree.expressions[statement->as.expression];
    return iteration->kind == SOL_EXPR_ITERATION ? iteration : NULL;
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
    const SolExpr *list = data_for_iteration(&parse, 0);
    CHECK(list != NULL);
    if (list != NULL) {
        CHECK(list->as.iteration.kind == SOL_ITERATION_FOR);
        CHECK(data_is_path(&parse, list->as.iteration.source, "xs"));
        CHECK(list->as.iteration.range_end == SOL_AST_NONE);
        const SolPattern *pattern = &parse.tree.patterns[list->as.iteration.pattern];
        CHECK(pattern->kind == SOL_PATTERN_BINDING);
        CHECK(span_text_equal(&parse.source, pattern->name, "x"));
        CHECK(parse.tree.expressions[list->as.iteration.body].kind == SOL_EXPR_BLOCK);
    }
    const SolExpr *map = data_for_iteration(&parse, 1);
    CHECK(map != NULL);
    if (map != NULL) {
        CHECK(data_is_path(&parse, map->as.iteration.source, "m"));
        const SolPattern *pattern = &parse.tree.patterns[map->as.iteration.pattern];
        CHECK(pattern->kind == SOL_PATTERN_TUPLE);
        CHECK(span_text_equal(&parse.source, pattern->span, "(k, v)"));
    }
    const SolExpr *range = data_for_iteration(&parse, 2);
    CHECK(range != NULL);
    if (range != NULL) {
        CHECK(data_is_path(&parse, range->as.iteration.source, "a"));
        CHECK(data_is_path(&parse, range->as.iteration.range_end, "b"));
    }
    /* `..` binds loosest: the end bound is the whole `length(xs) - 1`. */
    const SolExpr *wildcard = data_for_iteration(&parse, 3);
    CHECK(wildcard != NULL);
    if (wildcard != NULL) {
        CHECK(parse.tree.patterns[wildcard->as.iteration.pattern].kind
            == SOL_PATTERN_WILDCARD);
        CHECK(wildcard->as.iteration.range_end < parse.tree.expression_count);
        if (wildcard->as.iteration.range_end < parse.tree.expression_count) {
            const SolExpr *end = &parse.tree.expressions[wildcard->as.iteration.range_end];
            CHECK(end->kind == SOL_EXPR_BINARY && end->as.binary.operator_kind == SOL_TOKEN_MINUS);
        }
    }
    data_parse_close(&parse);

    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for x xs { } }\n",
        "SOL-PARSE-030"));
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for in xs { } }\n",
        "SOL-PARSE-030"));
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () { for 1 in xs { } }\n",
        "SOL-PARSE-030"));
}

static void test_quantifier_syntax(void) {
    static const SolIterationKind kinds[] = {
        SOL_ITERATION_ALL, SOL_ITERATION_ANY, SOL_ITERATION_COUNT, SOL_ITERATION_SUM,
        SOL_ITERATION_ALL, SOL_ITERATION_SUM,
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
        const SolExpr *value = data_let_value(&parse, position);
        CHECK(value != NULL && value->kind == SOL_EXPR_ITERATION);
        if (value == NULL || value->kind != SOL_EXPR_ITERATION) continue;
        CHECK(value->as.iteration.kind == kinds[position]);
        CHECK(parse.tree.expressions[value->as.iteration.body].kind == SOL_EXPR_BLOCK);
        SolPatternKind pattern = parse.tree.patterns[value->as.iteration.pattern].kind;
        CHECK(pattern == (position == 4 ? SOL_PATTERN_TUPLE : SOL_PATTERN_BINDING));
        CHECK((value->as.iteration.range_end != SOL_AST_NONE) == (position == 5));
    }
    data_parse_close(&parse);

    /* A quantifier body is one pure expression: no loop or exit statements. */
    static const char *const statements[] = {
        "break", "continue", "while true { }", "loop { }", "for y in xs { }",
        "panic \"no\"", "fail E.bad",
    };
    for (size_t index = 0; index < sizeof(statements) / sizeof(statements[0]); ++index) {
        char text[256];
        snprintf(text, sizeof(text),
            "module bad\nfunction f(xs: List<Int64>) -> Bool "
            "{ return all x in xs { %s\nx > 0 } }\n", statements[index]);
        CHECK(parse_has_code(text, "SOL-PARSE-022"));
    }
    /* `break` inside a quantifier inside a `for` does not reach the loop. */
    CHECK(parse_has_code("module bad\nfunction f(xs: List<Int64>) -> () "
        "{ for y in xs { let b = any x in xs { break\nx > 0 } } }\n", "SOL-PARSE-022"));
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
    const SolExpr *call = data_let_value(&parse, 0);
    CHECK(call != NULL && call->kind == SOL_EXPR_CALL);
    const SolExpr *name = data_let_value(&parse, 1);
    CHECK(name != NULL && name->kind == SOL_EXPR_PATH);
    data_parse_close(&parse);
}

int main(void) {
    test_type_declaration_syntax();
    test_refined_fails_syntax();
    test_sequence_separators();
    test_intrinsic_annotation_placement();
    test_invalid_type_declarations_and_recovery();
    test_type_refinement_structure_rejections();
    test_malformed_syntax_structure_rejections();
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
    test_multiline_record_return_rejected();
    test_function_types();
    test_function_type_requires_effects();
    test_function_type_recovery_skips_nested_function();
    test_handle_expression_syntax();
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
    test_for_statement_syntax();
    test_quantifier_syntax();
    test_iteration_words_are_names();
    if (failures != 0) {
        fprintf(stderr, "%d frontend test failure(s)\n", failures);
        return 1;
    }
    puts("frontend tests passed");
    return 0;
}
