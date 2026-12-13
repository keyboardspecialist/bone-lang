#include "support/test_progress.h"
#define main sol_test_body
#include "sol/mir.h"
#include "sol/effects.h"
#include "sol/lexer.h"
#include "sol/ownership.h"
#include "sol/package.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

typedef struct {
    SolSource source;
    SolTokens tokens;
    SolDiagnostics diagnostics;
    SolSyntaxTree syntax;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    SolIr ir;
} Compilation;

static bool compile(Compilation *compilation, const char *text) {
    memset(compilation, 0, sizeof(*compilation));
    sol_tokens_init(&compilation->tokens);
    sol_diagnostics_init(&compilation->diagnostics);
    sol_syntax_tree_init(&compilation->syntax);
    sol_hir_module_init(&compilation->hir);
    sol_type_table_init(&compilation->types);
    sol_effect_table_init(&compilation->effects);
    sol_contract_table_init(&compilation->contracts);
    sol_ir_init(&compilation->ir);
    return sol_source_from_text(&compilation->source, "mir.sol", text)
        && sol_lex(&compilation->source, &compilation->tokens,
            &compilation->diagnostics)
        && sol_parse(&compilation->source, &compilation->tokens,
            &compilation->syntax, &compilation->diagnostics)
        && sol_hir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->diagnostics)
        && sol_type_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->diagnostics)
        && sol_effect_check(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->diagnostics)
        && sol_contract_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->diagnostics)
        && sol_ir_lower(&compilation->source, &compilation->syntax,
            &compilation->hir, &compilation->types, &compilation->effects,
            &compilation->contracts, &compilation->ir,
            &compilation->diagnostics);
}

static void free_compilation(Compilation *compilation) {
    sol_ir_free(&compilation->ir);
    sol_contract_table_free(&compilation->contracts);
    sol_effect_table_free(&compilation->effects);
    sol_type_table_free(&compilation->types);
    sol_hir_module_free(&compilation->hir);
    sol_syntax_tree_free(&compilation->syntax);
    sol_tokens_free(&compilation->tokens);
    sol_source_free(&compilation->source);
    sol_diagnostics_free(&compilation->diagnostics);
}

static SolIrCallableId callable(const SolIr *ir, const char *name) {
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (strcmp(ir->callables[index].name, name) == 0) return index;
    }
    return SOL_IR_NONE;
}

static SolIrCallableId callable_kind(const SolIr *ir, const char *name,
    SolIrCallableKind kind) {
    for (size_t index = 0; index < ir->callable_count; ++index) {
        if (ir->callables[index].kind == kind
            && strcmp(ir->callables[index].name, name) == 0) return index;
    }
    return SOL_IR_NONE;
}

static SolIrLocalId local(const SolIr *ir, SolIrDefinitionId owner,
    const char *name) {
    for (size_t index = 0; index < ir->local_count; ++index) {
        if (ir->locals[index].owner == owner
            && strcmp(ir->locals[index].name, name) == 0) return index;
    }
    return SOL_IR_NONE;
}

static bool bytes_equal(const void *left, const void *right,
    size_t count, size_t size) {
    return count == 0 || memcmp(left, right, count * size) == 0;
}

static bool mir_equal(const SolMir *left, const SolMir *right) {
    return left->callable == right->callable && left->entry == right->entry
        && left->generic_parameters.offset == right->generic_parameters.offset
        && left->generic_parameters.count == right->generic_parameters.count
        && left->effect_parameters.offset == right->effect_parameters.offset
        && left->effect_parameters.count == right->effect_parameters.count
        && left->contract_body == right->contract_body
        && left->contract_epilogue == right->contract_epilogue
        && left->block_count == right->block_count
        && left->instruction_count == right->instruction_count
        && left->value_count == right->value_count
        && left->parameter_value_count == right->parameter_value_count
        && left->edge_value_count == right->edge_value_count
        && left->call_argument_count == right->call_argument_count
        && left->loop_count == right->loop_count
        && left->construct_operand_count == right->construct_operand_count
        && left->temporary_count == right->temporary_count
        && bytes_equal(left->blocks, right->blocks,
            left->block_count, sizeof(*left->blocks))
        && bytes_equal(left->instructions, right->instructions,
            left->instruction_count, sizeof(*left->instructions))
        && bytes_equal(left->values, right->values,
            left->value_count, sizeof(*left->values))
        && bytes_equal(left->parameter_values, right->parameter_values,
            left->parameter_value_count, sizeof(*left->parameter_values))
        && bytes_equal(left->edge_values, right->edge_values,
            left->edge_value_count, sizeof(*left->edge_values))
        && bytes_equal(left->call_arguments, right->call_arguments,
            left->call_argument_count, sizeof(*left->call_arguments))
        && bytes_equal(left->loops, right->loops,
            left->loop_count, sizeof(*left->loops))
        && bytes_equal(left->construct_operands, right->construct_operands,
            left->construct_operand_count, sizeof(*left->construct_operands))
        && bytes_equal(left->temporaries, right->temporaries,
            left->temporary_count, sizeof(*left->temporaries));
}

static char *render_mir(const SolIr *ir, const SolMir *mir, size_t *length) {
    FILE *stream = tmpfile();
    if (stream == NULL) return NULL;
    if (!sol_mir_render(stream, ir, mir)) {
        fclose(stream);
        return NULL;
    }
    long end = ftell(stream);
    if (end < 0 || (uintmax_t)end > SIZE_MAX - 1 || fseek(stream, 0, SEEK_SET)) {
        fclose(stream);
        return NULL;
    }
    char *text = malloc((size_t)end + 1);
    if (text == NULL) {
        fclose(stream);
        return NULL;
    }
    size_t read = fread(text, 1, (size_t)end, stream);
    fclose(stream);
    if (read != (size_t)end) {
        free(text);
        return NULL;
    }
    text[read] = '\0';
    *length = read;
    return text;
}

static size_t rendered_instruction_kinds[SOL_MIR_INST_SCOPE_EXIT + 1];
static size_t rendered_terminator_kinds[SOL_MIR_TERM_CONTRACT_VIOLATION + 1];
static size_t rendered_value_kinds[SOL_MIR_VALUE_TERMINATOR + 1];
static size_t rendered_construct_kinds[SOL_MIR_CONSTRUCT_DISTINCT + 1];
static size_t rendered_access_modes[SOL_ACCESS_EXCLUSIVE + 1];

static SolMirLowerOutcome lower_and_render(const SolIr *ir,
    SolIrCallableId callable_id, SolMir *mir, SolDiagnostics *diagnostics) {
    SolMirLowerOutcome outcome
        = sol_mir_lower_callable(ir, callable_id, mir, diagnostics);
    if (outcome != SOL_MIR_LOWER_SUCCEEDED) return outcome;
    size_t length = 0;
    char *rendered = render_mir(ir, mir, &length);
    CHECK(rendered != NULL && length != 0);
    free(rendered);
    for (size_t id = 0; id < mir->instruction_count; ++id) {
        SolMirInstructionKind kind = mir->instructions[id].kind;
        if ((size_t)kind <= SOL_MIR_INST_SCOPE_EXIT) {
            ++rendered_instruction_kinds[kind];
        }
        if (kind == SOL_MIR_INST_CONSTRUCT
            && (size_t)mir->instructions[id].as.construct.kind
                <= SOL_MIR_CONSTRUCT_DISTINCT) {
            ++rendered_construct_kinds[mir->instructions[id].as.construct.kind];
        }
    }
    for (size_t id = 0; id < mir->block_count; ++id) {
        const SolMirTerminator *term = &mir->blocks[id].terminator;
        if ((size_t)term->kind <= SOL_MIR_TERM_CONTRACT_VIOLATION) {
            ++rendered_terminator_kinds[term->kind];
        }
        if (term->kind == SOL_MIR_TERM_INVOKE
            && (term->as.invoke.kind == SOL_IR_CALL_METHOD
                || term->as.invoke.kind == SOL_IR_CALL_CAPABILITY)
            && (size_t)term->as.invoke.receiver.access
                <= SOL_ACCESS_EXCLUSIVE) {
            ++rendered_access_modes[term->as.invoke.receiver.access];
        }
    }
    for (size_t id = 0; id < mir->value_count; ++id) {
        if ((size_t)mir->values[id].kind <= SOL_MIR_VALUE_TERMINATOR) {
            ++rendered_value_kinds[mir->values[id].kind];
        }
    }
    for (size_t id = 0; id < mir->call_argument_count; ++id) {
        SolAccessMode access = mir->call_arguments[id].access;
        if ((size_t)access <= SOL_ACCESS_EXCLUSIVE) {
            ++rendered_access_modes[access];
        }
    }
    return outcome;
}

#define sol_mir_lower_callable(ir, callable_id, mir, diagnostics) \
    lower_and_render((ir), (callable_id), (mir), (diagnostics))

static void test_render_vocabulary_census(void) {
    for (size_t kind = 0; kind <= SOL_MIR_INST_SCOPE_EXIT; ++kind) {
        CHECK(rendered_instruction_kinds[kind] != 0);
    }
    for (size_t kind = SOL_MIR_TERM_GOTO;
        kind <= SOL_MIR_TERM_CONTRACT_VIOLATION; ++kind) {
        CHECK(rendered_terminator_kinds[kind] != 0);
    }
    for (size_t kind = 0; kind <= SOL_MIR_VALUE_TERMINATOR; ++kind) {
        CHECK(rendered_value_kinds[kind] != 0);
    }
    for (size_t kind = 0; kind <= SOL_MIR_CONSTRUCT_DISTINCT; ++kind) {
        CHECK(rendered_construct_kinds[kind] != 0);
    }
    for (size_t access = 0; access <= SOL_ACCESS_EXCLUSIVE; ++access) {
        CHECK(rendered_access_modes[access] != 0);
    }
}

static void test_canonical_rendering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_render\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "type Positive = refined Int64 where self > 0 && (1, true).0 == 1\n"
        "function target() -> Int64 { return 7 }\n"
        "function caller() -> Int64 { return target() }\n"
        "function make() -> Positive { return Positive(1) }\n"
        "function rendered(flag: Bool) -> Text { "
        "let pair = Pair { left = 1, right = 2 } "
        "let negative = -1 let inverse = !flag "
        "if flag { return \"escaped\" } else { () } "
        "return \"plain\" }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolMir mir;
    SolMir repeated;
    sol_mir_init(&mir);
    sol_mir_init(&repeated);
    SolIrCallableId id = callable(&compilation.ir, "rendered");
    SolMirLowerOutcome first_outcome = sol_mir_lower_callable(&compilation.ir,
        id, &mir, &compilation.diagnostics);
    SolMirLowerOutcome second_outcome = sol_mir_lower_callable(&compilation.ir,
        id, &repeated, &compilation.diagnostics);
    CHECK(first_outcome == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(second_outcome == SOL_MIR_LOWER_SUCCEEDED);
    char escaped[] = "quote: \" slash: \\ line:\n high:\200";
    char *saved_text = NULL;
    for (size_t expression = 0;
        expression < compilation.ir.expression_count; ++expression) {
        SolIrExpression *item = &compilation.ir.expressions[expression];
        if (item->kind == SOL_IR_EXPR_STRING
            && strcmp(item->as.string, "escaped") == 0) {
            saved_text = item->as.string;
            item->as.string = escaped;
            break;
        }
    }
    CHECK(saved_text != NULL);
    size_t first_length = 0;
    size_t second_length = 0;
    char *first = render_mir(&compilation.ir, &mir, &first_length);
    char *second = render_mir(&compilation.ir, &repeated, &second_length);
    CHECK(first != NULL && second != NULL);
    if (first != NULL && second != NULL) {
        CHECK(first_length == second_length);
        CHECK(memcmp(first, second, first_length) == 0);
        CHECK(first_length != 0 && first[first_length - 1] == '\n');
        CHECK(strstr(first, "mir callable=c") != NULL);
        CHECK(strstr(first, "contract_body=none") != NULL);
        CHECK(strstr(first, "block b") != NULL);
        CHECK(strstr(first, "value v") != NULL);
        CHECK(strstr(first, "temporary t") != NULL);
        CHECK(strstr(first, "kind=construct") != NULL);
        CHECK(strstr(first, "source_expression expr") != NULL);
        CHECK(strstr(first,
            "quote: \\\" slash: \\\\ line:\\n high:\\x80") != NULL);
    }
    free(first);
    free(second);

    SolMir refined;
    sol_mir_init(&refined);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "make"), &refined,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    size_t refined_length = 0;
    char *refined_text = render_mir(
        &compilation.ir, &refined, &refined_length);
    CHECK(refined_text != NULL && refined_length != 0);
    if (refined_text != NULL) {
        CHECK(strstr(refined_text, "root=temporary(expr") != NULL);
        CHECK(strstr(refined_text,
            "kind=refinement_self") != NULL);
        CHECK(strstr(refined_text, "kind=refinement_self local_use=none ty=")
            != NULL);
        CHECK(strstr(refined_text, " definition=d") != NULL);
    }
    free(refined_text);
    sol_mir_free(&refined);

    SolMir caller;
    sol_mir_init(&caller);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "caller"), &caller,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    size_t caller_length = 0;
    char *caller_text = render_mir(
        &compilation.ir, &caller, &caller_length);
    SolMirTerminator *invoke = NULL;
    for (size_t block = 0; block < caller.block_count; ++block) {
        if (caller.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE) {
            invoke = &caller.blocks[block].terminator;
            break;
        }
    }
    CHECK(caller_text != NULL && invoke != NULL);
    if (caller_text != NULL && invoke != NULL) {
        SolIrExpression *source
            = &compilation.ir.expressions[invoke->as.invoke.source_expression];
        SolIrExpressionId callee = source->as.call.callee;
        SolIrExpressionId receiver = source->as.call.receiver;
        SolIrVariantId variant = source->as.call.variant;
        SolIrDefinitionId definition = source->as.call.definition;
        size_t receiver_formal = invoke->as.invoke.receiver.formal;
        SolAccessMode receiver_access = invoke->as.invoke.receiver.access;
        source->as.call.callee = 0;
        source->as.call.receiver = 0;
        source->as.call.variant = 0;
        source->as.call.definition = 0;
        invoke->as.invoke.receiver.formal = 7;
        invoke->as.invoke.receiver.access = (SolAccessMode)99;
        CHECK(sol_mir_validate(&compilation.ir, &caller, NULL));
        size_t canonical_length = 0;
        char *canonical = render_mir(
            &compilation.ir, &caller, &canonical_length);
        CHECK(canonical != NULL && canonical_length == caller_length);
        if (canonical != NULL && canonical_length == caller_length) {
            CHECK(memcmp(caller_text, canonical, caller_length) == 0);
        }
        free(canonical);
        source->as.call.callee = callee;
        source->as.call.receiver = receiver;
        source->as.call.variant = variant;
        source->as.call.definition = definition;
        invoke->as.invoke.receiver.formal = receiver_formal;
        invoke->as.invoke.receiver.access = receiver_access;
    }
    free(caller_text);
    sol_mir_free(&caller);

    FILE *invalid = tmpfile();
    CHECK(invalid != NULL);
    if (invalid != NULL && first_outcome == SOL_MIR_LOWER_SUCCEEDED) {
        SolMirBlockId block_id = mir.blocks[mir.entry].id;
        mir.blocks[mir.entry].id = mir.block_count;
        CHECK(!sol_mir_render(invalid, &compilation.ir, &mir));
        CHECK(ftell(invalid) == 0);
        mir.blocks[mir.entry].id = block_id;
    }
    if (invalid != NULL) fclose(invalid);
    if (saved_text != NULL) {
        for (size_t expression = 0;
            expression < compilation.ir.expression_count; ++expression) {
            SolIrExpression *item = &compilation.ir.expressions[expression];
            if (item->kind == SOL_IR_EXPR_STRING
                && item->as.string == escaped) item->as.string = saved_text;
        }
    }
    sol_mir_free(&mir);
    sol_mir_free(&repeated);
    free_compilation(&compilation);
}

static void test_initial_lowering_and_determinism(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_initial\n"
        "function straight() -> Int64 { let first = 1 return first + 2 }\n"
        "function choose(flag: Bool) -> Int64 { if flag { 7 } else { 9 } }\n"
        "function assign() -> Int64 { var value = 1 value = 2 return value }\n"
        "function early(flag: Bool) -> Int64 { let first = \"first\" "
        "if flag { return 1 } else { () } let later = \"later\" return 2 }\n"
        "function both(flag: Bool) -> Int64 { "
        "if flag { return 1 } else { return 2 } }\n"
        "function ending() -> () { 1 let value = 2 }\n"
        "function fail() -> () effects { panic } "
        "{ let pending = \"pending\" panic \"boom\" }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolMir straight;
    SolMir repeated;
    sol_mir_init(&straight);
    sol_mir_init(&repeated);
    SolIrCallableId straight_id = callable(&compilation.ir, "straight");
    CHECK(sol_mir_lower_callable(&compilation.ir, straight_id, &straight,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_lower_callable(&compilation.ir, straight_id, &repeated,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &straight, NULL));
    CHECK(mir_equal(&straight, &repeated));
    CHECK(straight.block_count == 1);
    CHECK(straight.instructions[0].kind == SOL_MIR_INST_SCOPE_ENTER);
    CHECK(straight.instructions[1].kind == SOL_MIR_INST_SCOPE_ENTER);
    CHECK(straight.instructions[2].kind == SOL_MIR_INST_CONST_INT64);
    CHECK(straight.instructions[3].kind == SOL_MIR_INST_STORAGE_LIVE);
    CHECK(straight.instructions[4].kind == SOL_MIR_INST_STORE);
    CHECK(straight.instructions[5].kind == SOL_MIR_INST_LOAD_COPY);
    CHECK(straight.instructions[6].kind == SOL_MIR_INST_CONST_INT64);
    CHECK(straight.instructions[7].kind == SOL_MIR_INST_BINARY);
    CHECK(straight.blocks[0].terminator.kind == SOL_MIR_TERM_RETURN);
    sol_mir_free(&straight);
    sol_mir_free(&repeated);

    SolMir choose;
    sol_mir_init(&choose);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "choose"), &choose,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(choose.block_count == 4);
    CHECK(choose.blocks[0].terminator.kind == SOL_MIR_TERM_BRANCH);
    CHECK(choose.blocks[1].terminator.kind == SOL_MIR_TERM_GOTO);
    CHECK(choose.blocks[2].terminator.kind == SOL_MIR_TERM_GOTO);
    CHECK(choose.blocks[3].parameters.count == 1);
    CHECK(choose.blocks[3].terminator.kind == SOL_MIR_TERM_RETURN);
    CHECK(choose.blocks[1].terminator.as.go_to.block == 3);
    CHECK(choose.blocks[2].terminator.as.go_to.block == 3);
    CHECK(choose.edge_value_count == 2);
    CHECK(choose.instructions[choose.instruction_count - 1].kind
        == SOL_MIR_INST_SCOPE_EXIT);
    sol_mir_free(&choose);

    SolMir assign;
    sol_mir_init(&assign);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "assign"), &assign,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    size_t stores = 0;
    for (size_t index = 0; index < assign.instruction_count; ++index) {
        stores += assign.instructions[index].kind == SOL_MIR_INST_STORE;
    }
    CHECK(stores == 2);
    sol_mir_free(&assign);

    SolIrCallableId early_id = callable(&compilation.ir, "early");
    SolMir early;
    sol_mir_init(&early);
    CHECK(sol_mir_lower_callable(&compilation.ir, early_id, &early,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolIrDefinitionId early_owner = compilation.ir.callables[early_id].owner;
    SolIrLocalId first = local(&compilation.ir, early_owner, "first");
    SolIrLocalId later = local(&compilation.ir, early_owner, "later");
    size_t two_drops = 0;
    size_t three_drops = 0;
    for (size_t block = 0; block < early.block_count; ++block) {
        if (early.blocks[block].terminator.kind != SOL_MIR_TERM_RETURN) continue;
        SolMirSlice instructions = early.blocks[block].instructions;
        SolIrLocalId drops[3];
        size_t drop_count = 0;
        for (size_t index = 0; index < instructions.count; ++index) {
            const SolMirInstruction *instruction
                = &early.instructions[instructions.offset + index];
            if (instruction->kind == SOL_MIR_INST_DROP_IF_INITIALIZED
                && drop_count < 3) drops[drop_count++] = instruction->as.local;
        }
        if (drop_count == 2) {
            ++two_drops;
            CHECK(drops[0] == first);
        } else if (drop_count == 3) {
            ++three_drops;
            CHECK(drops[0] == later && drops[1] == first);
        }
    }
    CHECK(two_drops == 1 && three_drops == 1);
    sol_mir_free(&early);

    SolMir both;
    sol_mir_init(&both);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "both"), &both,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(both.block_count == 3);
    CHECK(both.blocks[0].terminator.kind == SOL_MIR_TERM_BRANCH);
    CHECK(both.blocks[1].terminator.kind == SOL_MIR_TERM_RETURN);
    CHECK(both.blocks[2].terminator.kind == SOL_MIR_TERM_RETURN);
    sol_mir_free(&both);

    SolMir ending;
    sol_mir_init(&ending);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "ending"), &ending,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirValueId ending_value = ending.blocks[0].terminator.as.value;
    CHECK(ending.values[ending_value].type
        == compilation.ir.callables[ending.callable].result);
    const SolMirInstruction *ending_result
        = &ending.instructions[ending.values[ending_value].definition];
    CHECK(ending_result->kind == SOL_MIR_INST_EXPRESSION_RESULT);
    CHECK(ending.instructions[ending.values[ending_result->as.operand].definition]
        .kind == SOL_MIR_INST_CONST_UNIT);
    sol_mir_free(&ending);

    SolMir panic;
    sol_mir_init(&panic);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "fail"), &panic,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(panic.blocks[0].terminator.kind == SOL_MIR_TERM_PANIC);
    CHECK(panic.instructions[panic.instruction_count - 1].kind
        == SOL_MIR_INST_SCOPE_EXIT);
    sol_mir_free(&panic);
    free_compilation(&compilation);
}

static void test_require_never_fallback_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_require_never\n"
        "function true_continue(flag: Bool) -> Int64 effects { panic } { "
        "require flag else { panic \"fallback\" } return 7 }\n"
        "function false_panic() -> Int64 effects { panic } { "
        "require false else { panic \"fallback\" } return 7 }\n"
        "function false_unreachable() -> Int64 { "
        "require false else { unreachable because { true } } return 7 }\n"
        "function final_unit(flag: Bool) -> () effects { panic } { "
        "require flag else { panic \"fallback\" } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    const struct {
        const char *name;
        SolMirTerminatorKind fallback_terminal;
        size_t unit_constants;
    } cases[] = {
        {"true_continue", SOL_MIR_TERM_PANIC, 0},
        {"false_panic", SOL_MIR_TERM_PANIC, 0},
        {"false_unreachable", SOL_MIR_TERM_UNREACHABLE, 0},
        {"final_unit", SOL_MIR_TERM_PANIC, 1},
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        SolMir mir;
        sol_mir_init(&mir);
        CHECK(sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, cases[index].name), &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        SolMirBlockId branch = SOL_MIR_NONE;
        for (size_t block = 0; block < mir.block_count; ++block) {
            if (mir.blocks[block].terminator.kind == SOL_MIR_TERM_BRANCH) {
                CHECK(branch == SOL_MIR_NONE);
                branch = block;
            }
        }
        CHECK(branch != SOL_MIR_NONE);
        if (branch != SOL_MIR_NONE) {
            const SolMirTerminator *term = &mir.blocks[branch].terminator;
            SolMirBlockId required = term->as.branch.true_edge.block;
            SolMirBlockId fallback = term->as.branch.false_edge.block;
            CHECK(required < mir.block_count && fallback < mir.block_count
                && required != fallback);
            if (required < mir.block_count && fallback < mir.block_count) {
                CHECK(mir.blocks[required].terminator.kind == SOL_MIR_TERM_RETURN);
                CHECK(mir.blocks[fallback].terminator.kind
                    == cases[index].fallback_terminal);
                SolMirSlice cleanup = mir.blocks[fallback].instructions;
                CHECK(cleanup.count != 0);
                size_t scope_exits = 0;
                for (size_t instruction = 0; instruction < cleanup.count;
                    ++instruction) {
                    scope_exits += mir.instructions[cleanup.offset + instruction].kind
                        == SOL_MIR_INST_SCOPE_EXIT;
                }
                CHECK(scope_exits >= 2 && mir.instructions[cleanup.offset
                    + cleanup.count - 1].kind == SOL_MIR_INST_SCOPE_EXIT);
                SolMirBlockId saved_destination = term->as.branch.true_edge.block;
                mir.blocks[branch].terminator.as.branch.true_edge.block
                    = mir.block_count;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                mir.blocks[branch].terminator.as.branch.true_edge.block
                    = saved_destination;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
                SolMirTerminatorKind saved_terminal
                    = mir.blocks[fallback].terminator.kind;
                mir.blocks[fallback].terminator.kind = SOL_MIR_TERM_RETURN;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                mir.blocks[fallback].terminator.kind = saved_terminal;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        size_t unit_constants = 0;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            unit_constants += mir.instructions[instruction].kind
                == SOL_MIR_INST_CONST_UNIT;
        }
        CHECK(unit_constants == cases[index].unit_constants);
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_transactional_unsupported(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_unsupported\n"
        "function classify(value: Bool) -> Int64 { "
        "return match value { true => 1 false => 0 } }\n"
        "function consume(value: Int64) -> Int64 { return value }\n"
        "function block_argument() -> Int64 { return consume({ 1 }) }\n"
        "function contracted(value: Int64) -> Int64 "
        "requires { value > 0 } { return value }\n"));
    SolMir mir;
    sol_mir_init(&mir);
    size_t before = compilation.diagnostics.count;
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "classify"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    CHECK(compilation.diagnostics.count == before);
    size_t pattern_tests = 0;
    for (size_t instruction = 0; instruction < mir.instruction_count;
        ++instruction) {
        pattern_tests += mir.instructions[instruction].kind
            == SOL_MIR_INST_PATTERN_TEST;
    }
    CHECK(pattern_tests == 2);
    sol_mir_free(&mir);

    sol_mir_init(&mir);
    before = compilation.diagnostics.count;
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "block_argument"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(mir.temporary_count == 1 && mir.call_argument_count == 1);
    CHECK(compilation.diagnostics.count == before);
    sol_mir_free(&mir);

    sol_mir_init(&mir);
    before = compilation.diagnostics.count;
    SolMirLowerOutcome contracted_outcome = sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "contracted"), &mir,
        &compilation.diagnostics);
    CHECK(contracted_outcome == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    CHECK(compilation.diagnostics.count == before);
    sol_mir_free(&mir);

    SolIrCallableId contracted_id = callable(&compilation.ir, "contracted");
    SolIrExpressionId body = compilation.ir.callables[contracted_id].body;
    compilation.ir.callables[contracted_id].body = compilation.ir.expression_count;
    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir, contracted_id, &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_FAILED);
    CHECK(mir.callable == SOL_IR_NONE && mir.blocks == NULL
        && mir.instructions == NULL);
    sol_mir_free(&mir);
    compilation.ir.callables[contracted_id].body = body;
    free_compilation(&compilation);
}

static void test_callable_contract_envelope(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_contracts\n"
        "enum Failure { invalid }\n"
        "function compute(value: Int64, fail: Bool) -> Result<Int64, Failure> "
        "effects { pure }\n"
        "requires { value > 0 }\n"
        "ensures { success => result >= old(value), failure => true } "
        "{ if fail { return err(Failure.invalid) } else { "
        "return ok(value + 1) } }\n"
        "function requires_only(value: Int64) -> Int64 "
        "requires { value > 0 } { return value }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolIrCallableId id = callable(&compilation.ir, "compute");
    SolMir mir;
    SolMir repeated;
    sol_mir_init(&mir);
    sol_mir_init(&repeated);
    SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir, id,
        &mir, &compilation.diagnostics);
    CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(mir_equal(&mir, &repeated));
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    CHECK(mir.contract_body < mir.block_count);
    CHECK(mir.contract_epilogue < mir.block_count);

    SolMirBlockId checks[3] = {SOL_MIR_NONE, SOL_MIR_NONE, SOL_MIR_NONE};
    SolMirBlockId body_return = SOL_MIR_NONE;
    SolMirBlockId final_return = SOL_MIR_NONE;
    SolMirInstructionId snapshot = SOL_MIR_NONE;
    size_t check_count = 0;
    size_t epilogue_entries = 0;
    for (size_t block = 0; block < mir.block_count; ++block) {
        SolMirTerminator *term = &mir.blocks[block].terminator;
        if (term->kind == SOL_MIR_TERM_CHECK_CONTRACT && check_count < 3) {
            checks[check_count++] = block;
        }
        if (term->kind == SOL_MIR_TERM_GOTO
            && term->as.go_to.block == mir.contract_epilogue) {
            ++epilogue_entries;
            body_return = block;
        }
        if (term->kind == SOL_MIR_TERM_RETURN) final_return = block;
    }
    for (size_t instruction = 0; instruction < mir.instruction_count;
        ++instruction) {
        if (mir.instructions[instruction].kind
            == SOL_MIR_INST_CAPTURE_SNAPSHOT) snapshot = instruction;
    }
    CHECK(check_count == 3);
    CHECK(epilogue_entries == 2);
    CHECK(snapshot != SOL_MIR_NONE);
    CHECK(mir.instructions[snapshot].block == mir.contract_body);
    CHECK(final_return != SOL_MIR_NONE);
    CHECK(mir.values[mir.blocks[final_return].terminator.as.value].type
        == compilation.ir.callables[id].result);
    CHECK(compilation.ir.obligations[
        mir.blocks[checks[1]].terminator.as.check_contract.obligation].outcome
            == SOL_CONTRACT_OUTCOME_SUCCESS);
    CHECK(compilation.ir.obligations[
        mir.blocks[checks[2]].terminator.as.check_contract.obligation].outcome
            == SOL_CONTRACT_OUTCOME_FAILURE);
    CHECK(mir.blocks[checks[1]].terminator.as.check_contract.outcome
        == SOL_CONTRACT_OUTCOME_SUCCESS);

    SolObligationId saved_obligation
        = mir.blocks[checks[0]].terminator.as.check_contract.obligation;
    mir.blocks[checks[0]].terminator.as.check_contract.obligation
        = mir.blocks[checks[1]].terminator.as.check_contract.obligation;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[checks[0]].terminator.as.check_contract.obligation
        = saved_obligation;

    SolIrSnapshotId saved_snapshot = mir.instructions[snapshot].as.snapshot;
    mir.instructions[snapshot].as.snapshot = compilation.ir.snapshot_count;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[snapshot].as.snapshot = saved_snapshot;
    SolSpan saved_span = mir.instructions[snapshot].span;
    mir.instructions[snapshot].span = compilation.ir.callables[id].span;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[snapshot].span = saved_span;

    SolMirInstructionId first_body = snapshot + 1;
    while (first_body < mir.instruction_count
        && mir.instructions[first_body].kind == SOL_MIR_INST_SCOPE_ENTER) {
        ++first_body;
    }
    CHECK(first_body < mir.instruction_count);
    CHECK(mir.instructions[first_body].block == mir.contract_body);
    SolMirInstruction moved_body = mir.instructions[first_body];
    mir.instructions[first_body] = mir.instructions[snapshot];
    mir.instructions[snapshot] = moved_body;
    if (mir.instructions[snapshot].result != SOL_MIR_NONE) {
        mir.values[mir.instructions[snapshot].result].definition = snapshot;
    }
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    moved_body = mir.instructions[snapshot];
    mir.instructions[snapshot] = mir.instructions[first_body];
    mir.instructions[first_body] = moved_body;
    if (mir.instructions[first_body].result != SOL_MIR_NONE) {
        mir.values[mir.instructions[first_body].result].definition = first_body;
    }

    SolObligationId first_ensure
        = mir.blocks[checks[1]].terminator.as.check_contract.obligation;
    SolObligationId second_ensure
        = mir.blocks[checks[2]].terminator.as.check_contract.obligation;
    mir.blocks[checks[1]].terminator.as.check_contract.obligation = second_ensure;
    mir.blocks[checks[2]].terminator.as.check_contract.obligation = first_ensure;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[checks[1]].terminator.as.check_contract.obligation = first_ensure;
    mir.blocks[checks[2]].terminator.as.check_contract.obligation = second_ensure;

    mir.blocks[checks[1]].terminator.as.check_contract.outcome
        = SOL_CONTRACT_OUTCOME_FAILURE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[checks[1]].terminator.as.check_contract.outcome
        = SOL_CONTRACT_OUTCOME_SUCCESS;

    SolMirBlockId violation = mir.blocks[checks[0]].terminator
        .as.check_contract.violation_edge.block;
    mir.blocks[checks[0]].terminator.as.check_contract.violation_edge.block
        = mir.blocks[checks[0]].terminator.as.check_contract.failure_edge.block;
    mir.blocks[checks[0]].terminator.as.check_contract.failure_edge.block
        = violation;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[checks[0]].terminator.as.check_contract.failure_edge.block
        = mir.blocks[checks[0]].terminator.as.check_contract
            .violation_edge.block;
    mir.blocks[checks[0]].terminator.as.check_contract.violation_edge.block
        = violation;

    SolMirValueId result
        = mir.blocks[checks[1]].terminator.as.check_contract.result;
    mir.blocks[checks[1]].terminator.as.check_contract.result = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[checks[1]].terminator.as.check_contract.result = result;

    SolMirBlockId saved_target = mir.blocks[body_return].terminator.as.go_to.block;
    mir.blocks[body_return].terminator.as.go_to.block = final_return;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[body_return].terminator.as.go_to.block = saved_target;
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    sol_mir_free(&mir);
    sol_mir_free(&repeated);

    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "requires_only"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    CHECK(mir.contract_epilogue < mir.block_count);
    sol_mir_free(&mir);
    free_compilation(&compilation);

    Compilation unsupported;
    CHECK(compile(&unsupported,
        "module mir_contract_unsupported\n"
        "function generic<T>(value: T) -> T requires { true } "
        "{ return value }\n"
        "function effectful<effects E>(callback: function() -> Int64 effects E) "
        "-> Int64 effects { E } requires { true } { return callback() }\n"
        "function exclusive(value: inout Int64) -> Int64 "
        "requires { value > 0 } { return value }\n"
        "function fallible_snapshot(value: Int64) -> Int64 "
        "ensures { result >= old(value / 0) } { return value }\n"
        "capability Service { function read(value: Int64) -> Int64 "
        "effects { pure } requires { value > 0 } }\n"));
    const char *names[] = {
        "generic", "effectful", "exclusive", "fallible_snapshot", "read",
    };
    for (size_t index = 0; index < 5; ++index) {
        sol_mir_init(&mir);
        CHECK(sol_mir_lower_callable(&unsupported.ir,
            callable(&unsupported.ir, names[index]), &mir,
            &unsupported.diagnostics) == SOL_MIR_LOWER_UNSUPPORTED);
        CHECK(mir.callable == SOL_IR_NONE && mir.blocks == NULL
            && mir.instructions == NULL);
        sol_mir_free(&mir);
    }
    free_compilation(&unsupported);
}

static void test_contracted_inout_admission(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module mir_inout_contract\n"
        "record Pair { left: Int64 }\n"
        "function bump(value: inout Int64) -> () requires { value > 0 } "
        "ensures { value >= 10 } { value = value + 1 }\n"
        "function caller(input: Int64) -> Int64 { var balance = input "
        "bump(balance) return balance }\n"
        "function projected() -> Int64 { var pair = Pair { left = 9 } "
        "bump(pair.left) return pair.left }\n"
        "function forwarded(value: inout Int64) -> () { bump(value) }\n"
        "function two(a: inout Int64, b: inout Int64) -> () "
        "requires { true } { a = b }\n"
        "function boolean(value: inout Bool) -> () "
        "requires { true } { value = false }\n"
        "function snapshot(value: inout Int64) -> () "
        "ensures { value >= old(value) } { value = value + 1 }\n");
    CHECK(compiled);
    if (!compiled) {
        sol_diagnostics_render_human(stderr, &compilation.source,
            &compilation.diagnostics);
        free_compilation(&compilation);
        return;
    }
    const char *names[] = {"bump", "caller", "projected", "forwarded",
        "two", "boolean", "snapshot"};
    for (size_t index = 0; index < sizeof(names) / sizeof(names[0]); ++index) {
        SolMir mir;
        SolDiagnostics diagnostics;
        sol_mir_init(&mir);
        sol_diagnostics_init(&diagnostics);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[index]), &mir, &diagnostics);
        CHECK(outcome == (index < 2 ? SOL_MIR_LOWER_SUCCEEDED
            : SOL_MIR_LOWER_UNSUPPORTED));
        if (outcome == SOL_MIR_LOWER_SUCCEEDED) {
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            if (index == 0) {
                CHECK(mir.contract_body != SOL_MIR_NONE);
                CHECK(mir.contract_epilogue != SOL_MIR_NONE);
            }
        } else {
            CHECK(mir.callable == SOL_IR_NONE && mir.blocks == NULL);
        }
        sol_mir_free(&mir);
        sol_diagnostics_free(&diagnostics);
    }
    free_compilation(&compilation);
}

static void test_calls_and_remaining_local_control(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_control\n"
        "function positive(value: borrow Int64) -> Bool { return value > 0 }\n"
        "function sum(left: Int64, right: Int64) -> Int64 { return left + right }\n"
        "function replace(value: inout Int64) -> () { value = 9 }\n"
        "function foreign() -> () { region other { () } }\n"
        "function calls(flag: Bool) -> Int64 effects { panic } { "
        "var value = 1 region work { "
        "require flag || positive(value) else { panic \"required\" } "
        "value = sum(value, 2) replace(value) } "
        "region later { () } return value }\n"
        "function impossible(flag: Bool) -> Int64 { "
        "if flag && true { return 1 } else { "
        "unreachable because { flag == false } } }\n"
        "function proofs(flag: Bool) -> Int64 { if flag { "
        "unreachable because { flag } } else { "
        "unreachable because { flag == false } } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolMir calls;
    SolMir repeated;
    sol_mir_init(&calls);
    sol_mir_init(&repeated);
    SolIrCallableId calls_id = callable(&compilation.ir, "calls");
    CHECK(sol_mir_lower_callable(&compilation.ir, calls_id, &calls,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_lower_callable(&compilation.ir, calls_id, &repeated,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &calls, NULL));
    CHECK(mir_equal(&calls, &repeated));

    size_t invokes = 0;
    size_t enters = 0;
    size_t exits = 0;
    bool saw_shared = false;
    bool saw_exclusive = false;
    bool saw_owned = false;
    SolMirBlockId first_invoke = SOL_MIR_NONE;
    SolMirBlockId owned_invoke = SOL_MIR_NONE;
    SolMirInstructionId first_region_exit = SOL_MIR_NONE;
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        const SolMirInstruction *instruction = &calls.instructions[index];
        enters += instruction->kind == SOL_MIR_INST_REGION_ENTER;
        exits += instruction->kind == SOL_MIR_INST_REGION_EXIT;
        if (instruction->kind == SOL_MIR_INST_REGION_EXIT
            && first_region_exit == SOL_MIR_NONE) first_region_exit = index;
        if (instruction->kind == SOL_MIR_INST_BINARY) {
            CHECK(instruction->as.binary.operator_kind != SOL_TOKEN_AMP_AMP);
            CHECK(instruction->as.binary.operator_kind != SOL_TOKEN_PIPE_PIPE);
        }
    }
    for (size_t block = 0; block < calls.block_count; ++block) {
        const SolMirTerminator *term = &calls.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_INVOKE) continue;
        ++invokes;
        if (first_invoke == SOL_MIR_NONE) first_invoke = block;
        CHECK(term->as.invoke.normal_edge.arguments.count == 1);
        CHECK(term->as.invoke.failure_edge.arguments.count == 0);
        CHECK(calls.blocks[term->as.invoke.failure_edge.block].terminator.kind
            == SOL_MIR_TERM_RESUME_FAILURE);
        CHECK(calls.values[term->as.invoke.result].kind
            == SOL_MIR_VALUE_TERMINATOR);
        SolMirSlice arguments = term->as.invoke.arguments;
        for (size_t index = 0; index < arguments.count; ++index) {
            const SolMirCallArgument *argument
                = &calls.call_arguments[arguments.offset + index];
            saw_shared = saw_shared || argument->access == SOL_ACCESS_SHARED;
            saw_exclusive = saw_exclusive
                || argument->access == SOL_ACCESS_EXCLUSIVE;
            saw_owned = saw_owned || argument->access == SOL_ACCESS_OWNED;
            if (argument->access != SOL_ACCESS_OWNED) {
                CHECK(argument->temporary == SOL_MIR_NONE);
                CHECK(argument->place < compilation.ir.place_count);
            }
        }
        if (arguments.count == 2
            && calls.call_arguments[arguments.offset].access == SOL_ACCESS_OWNED
            && calls.call_arguments[arguments.offset + 1].access
                == SOL_ACCESS_OWNED) owned_invoke = block;
    }
    CHECK(invokes == 3);
    CHECK(enters == 2 && exits >= 4);
    CHECK(saw_shared && saw_exclusive && saw_owned);
    CHECK(first_invoke != SOL_MIR_NONE);
    CHECK(owned_invoke != SOL_MIR_NONE);
    CHECK(first_region_exit != SOL_MIR_NONE);

    SolMirTerminator *invoke = &calls.blocks[first_invoke].terminator;
    size_t argument_offset = invoke->as.invoke.arguments.offset;
    SolAccessMode access = calls.call_arguments[argument_offset].access;
    calls.call_arguments[argument_offset].access = SOL_ACCESS_OWNED;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.call_arguments[argument_offset].access = access;
    SolMirValueKind result_kind = calls.values[invoke->as.invoke.result].kind;
    calls.values[invoke->as.invoke.result].kind = SOL_MIR_VALUE_INSTRUCTION;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.values[invoke->as.invoke.result].kind = result_kind;

    SolMirSlice owned_arguments
        = calls.blocks[owned_invoke].terminator.as.invoke.arguments;
    SolMirTemporaryId first_owned
        = calls.call_arguments[owned_arguments.offset].temporary;
    SolMirTemporaryId second_owned
        = calls.call_arguments[owned_arguments.offset + 1].temporary;
    calls.call_arguments[owned_arguments.offset].temporary = second_owned;
    calls.call_arguments[owned_arguments.offset + 1].temporary = first_owned;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.call_arguments[owned_arguments.offset].temporary = first_owned;
    calls.call_arguments[owned_arguments.offset + 1].temporary = second_owned;
    SolMirInstructionId first_wrapper = SOL_MIR_NONE;
    SolMirInstructionId second_wrapper = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < calls.instruction_count;
        ++instruction) {
        if (calls.instructions[instruction].kind
            != SOL_MIR_INST_TEMPORARY_INIT) continue;
        if (calls.instructions[instruction].as.temporary_init.temporary
            == first_owned) first_wrapper = instruction;
        if (calls.instructions[instruction].as.temporary_init.temporary
            == second_owned) second_wrapper = instruction;
    }
    CHECK(first_wrapper != SOL_MIR_NONE && second_wrapper != SOL_MIR_NONE);
    SolMirValueId first_operand
        = calls.instructions[first_wrapper].as.temporary_init.value;
    SolMirValueId second_operand
        = calls.instructions[second_wrapper].as.temporary_init.value;
    calls.instructions[first_wrapper].as.temporary_init.value = second_operand;
    calls.instructions[second_wrapper].as.temporary_init.value = first_operand;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.instructions[first_wrapper].as.temporary_init.value = first_operand;
    calls.instructions[second_wrapper].as.temporary_init.value = second_operand;

    SolMirTerminator *owned_term = &calls.blocks[owned_invoke].terminator;
    SolMirBlockId normal_block = owned_term->as.invoke.normal_edge.block;
    size_t parameter_offset = calls.blocks[normal_block].parameters.offset;
    calls.blocks[normal_block].parameters.offset = SIZE_MAX;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.blocks[normal_block].parameters.offset = parameter_offset;

    SolMirValueId normal_result = owned_term->as.invoke.result;
    SolMirValueId transported = calls.edge_values[
        owned_term->as.invoke.normal_edge.arguments.offset];
    SolMirValueId substitute = first_operand;
    calls.edge_values[owned_term->as.invoke.normal_edge.arguments.offset]
        = substitute;
    CHECK(calls.values[substitute].type == calls.values[normal_result].type);
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.edge_values[owned_term->as.invoke.normal_edge.arguments.offset]
        = transported;

    SolMirBlockId cleanup_block = owned_term->as.invoke.failure_edge.block;
    SolMirSlice cleanup_instructions = calls.blocks[cleanup_block].instructions;
    SolMirInstructionId dead[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t dead_count = 0;
    for (size_t index = 0; index < cleanup_instructions.count
        && dead_count < 2; ++index) {
        SolMirInstructionId id = cleanup_instructions.offset + index;
        if (calls.instructions[id].kind == SOL_MIR_INST_STORAGE_DEAD) {
            dead[dead_count++] = id;
        }
    }
    CHECK(dead_count == 2);
    SolIrLocalId first_dead = calls.instructions[dead[0]].as.local;
    SolIrLocalId second_dead = calls.instructions[dead[1]].as.local;
    calls.instructions[dead[0] - 1].as.local = second_dead;
    calls.instructions[dead[0]].as.local = second_dead;
    calls.instructions[dead[1] - 1].as.local = first_dead;
    calls.instructions[dead[1]].as.local = first_dead;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.instructions[dead[0] - 1].as.local = first_dead;
    calls.instructions[dead[0]].as.local = first_dead;
    calls.instructions[dead[1] - 1].as.local = second_dead;
    calls.instructions[dead[1]].as.local = second_dead;

    bool moved_scope_before_final_drop = false;
    for (size_t index = 1; index < calls.instruction_count; ++index) {
        if (calls.instructions[index - 1].kind != SOL_MIR_INST_STORAGE_DEAD
            || calls.instructions[index].kind != SOL_MIR_INST_SCOPE_EXIT) continue;
        SolMirInstruction dead_instruction = calls.instructions[index - 1];
        SolMirInstruction scope_exit = calls.instructions[index];
        calls.instructions[index - 1] = scope_exit;
        calls.instructions[index] = dead_instruction;
        CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
        calls.instructions[index - 1] = dead_instruction;
        calls.instructions[index] = scope_exit;
        CHECK(sol_mir_validate(&compilation.ir, &calls, NULL));
        moved_scope_before_final_drop = true;
        break;
    }
    CHECK(moved_scope_before_final_drop);

    SolMirInstructionId region_enters[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t region_enter_count = 0;
    for (size_t index = 0; index < calls.instruction_count
        && region_enter_count < 2; ++index) {
        if (calls.instructions[index].kind == SOL_MIR_INST_REGION_ENTER) {
            region_enters[region_enter_count++] = index;
        }
    }
    CHECK(region_enter_count == 2);
    SolIrStatementId first_region
        = calls.instructions[region_enters[0]].as.region;
    SolIrStatementId second_region
        = calls.instructions[region_enters[1]].as.region;
    SolSpan first_region_span = calls.instructions[region_enters[0]].span;
    SolSpan second_region_span = calls.instructions[region_enters[1]].span;
    SolMirInstructionId first_scope_enter = region_enters[0] + 1;
    SolMirInstructionId first_scope_exit = SOL_MIR_NONE;
    CHECK(first_scope_enter < calls.instruction_count
        && calls.instructions[first_scope_enter].kind == SOL_MIR_INST_SCOPE_ENTER
        && calls.instructions[first_scope_enter].as.scope.kind == SOL_MIR_SCOPE_REGION
        && calls.instructions[first_scope_enter].as.scope.source == first_region);
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        if (calls.instructions[index].kind == SOL_MIR_INST_REGION_EXIT
            && calls.instructions[index].as.region == first_region) {
            CHECK(index != 0 && calls.instructions[index - 1].kind
                == SOL_MIR_INST_SCOPE_EXIT
                && calls.instructions[index - 1].as.scope.kind
                    == SOL_MIR_SCOPE_REGION
                && calls.instructions[index - 1].as.scope.source == first_region);
            first_scope_exit = index - 1;
        }
    }
    CHECK(first_scope_exit != SOL_MIR_NONE);
    if (first_scope_exit != SOL_MIR_NONE) {
        calls.instructions[first_scope_enter].as.scope.source = second_region;
        calls.instructions[first_scope_exit].as.scope.source = second_region;
        CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
        calls.instructions[first_scope_enter].as.scope.source = first_region;
        calls.instructions[first_scope_exit].as.scope.source = first_region;
        CHECK(sol_mir_validate(&compilation.ir, &calls, NULL));
        SolMirInstruction scope_exit = calls.instructions[first_scope_exit];
        SolMirInstruction region_exit = calls.instructions[first_scope_exit + 1];
        calls.instructions[first_scope_exit] = region_exit;
        calls.instructions[first_scope_exit + 1] = scope_exit;
        CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
        calls.instructions[first_scope_exit] = scope_exit;
        calls.instructions[first_scope_exit + 1] = region_exit;
        CHECK(sol_mir_validate(&compilation.ir, &calls, NULL));
    }
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        if (calls.instructions[index].kind != SOL_MIR_INST_REGION_ENTER
            && calls.instructions[index].kind != SOL_MIR_INST_REGION_EXIT) {
            continue;
        }
        if (calls.instructions[index].as.region == first_region) {
            calls.instructions[index].as.region = second_region;
        } else if (calls.instructions[index].as.region == second_region) {
            calls.instructions[index].as.region = first_region;
        }
    }
    calls.instructions[region_enters[0]].span = second_region_span;
    calls.instructions[region_enters[1]].span = first_region_span;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        if (calls.instructions[index].kind != SOL_MIR_INST_REGION_ENTER
            && calls.instructions[index].kind != SOL_MIR_INST_REGION_EXIT) {
            continue;
        }
        if (calls.instructions[index].as.region == first_region) {
            calls.instructions[index].as.region = second_region;
        } else if (calls.instructions[index].as.region == second_region) {
            calls.instructions[index].as.region = first_region;
        }
    }
    calls.instructions[region_enters[0]].span = first_region_span;
    calls.instructions[region_enters[1]].span = second_region_span;

    SolIrStatementId own_region
        = calls.instructions[first_region_exit].as.region;
    SolIrStatementId foreign_region = SOL_IR_NONE;
    for (size_t statement = 0; statement < compilation.ir.statement_count;
        ++statement) {
        if (compilation.ir.statements[statement].kind == SOL_IR_STATEMENT_REGION
            && statement != own_region) {
            foreign_region = statement;
            break;
        }
    }
    CHECK(foreign_region != SOL_IR_NONE);
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        if ((calls.instructions[index].kind == SOL_MIR_INST_REGION_ENTER
                || calls.instructions[index].kind == SOL_MIR_INST_REGION_EXIT)
            && calls.instructions[index].as.region == own_region) {
            calls.instructions[index].as.region = foreign_region;
        }
    }
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    for (size_t index = 0; index < calls.instruction_count; ++index) {
        if ((calls.instructions[index].kind == SOL_MIR_INST_REGION_ENTER
                || calls.instructions[index].kind == SOL_MIR_INST_REGION_EXIT)
            && calls.instructions[index].as.region == foreign_region) {
            calls.instructions[index].as.region = own_region;
        }
    }

    calls.instructions[first_region_exit].kind = SOL_MIR_INST_REGION_ENTER;
    CHECK(!sol_mir_validate(&compilation.ir, &calls, NULL));
    calls.instructions[first_region_exit].kind = SOL_MIR_INST_REGION_EXIT;
    CHECK(sol_mir_validate(&compilation.ir, &calls, NULL));
    sol_mir_free(&calls);
    sol_mir_free(&repeated);

    SolMir impossible;
    sol_mir_init(&impossible);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "impossible"), &impossible,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    size_t unreachable = 0;
    for (size_t block = 0; block < impossible.block_count; ++block) {
        if (impossible.blocks[block].terminator.kind
            == SOL_MIR_TERM_UNREACHABLE) {
            ++unreachable;
            CHECK(impossible.blocks[block].terminator.as.unreachable.obligation
                < compilation.ir.unreachable_obligation_count);
        }
    }
    CHECK(unreachable == 1);
    CHECK(sol_mir_validate(&compilation.ir, &impossible, NULL));
    sol_mir_free(&impossible);

    SolMir proofs;
    sol_mir_init(&proofs);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "proofs"), &proofs,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirBlockId proof_blocks[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t proof_count = 0;
    for (size_t block = 0; block < proofs.block_count && proof_count < 2;
        ++block) {
        if (proofs.blocks[block].terminator.kind
            == SOL_MIR_TERM_UNREACHABLE) proof_blocks[proof_count++] = block;
    }
    CHECK(proof_count == 2);
    SolIrStatementId first_statement = proofs.blocks[proof_blocks[0]]
        .terminator.as.unreachable.statement;
    size_t first_obligation = proofs.blocks[proof_blocks[0]]
        .terminator.as.unreachable.obligation;
    SolIrStatementId second_statement = proofs.blocks[proof_blocks[1]]
        .terminator.as.unreachable.statement;
    size_t second_obligation = proofs.blocks[proof_blocks[1]]
        .terminator.as.unreachable.obligation;
    SolSpan first_span = proofs.blocks[proof_blocks[0]].terminator.span;
    SolSpan second_span = proofs.blocks[proof_blocks[1]].terminator.span;
    size_t first_order = proofs.blocks[proof_blocks[0]].order;
    size_t second_order = proofs.blocks[proof_blocks[1]].order;
    proofs.blocks[proof_blocks[0]].terminator.as.unreachable.statement
        = second_statement;
    proofs.blocks[proof_blocks[0]].terminator.as.unreachable.obligation
        = second_obligation;
    proofs.blocks[proof_blocks[1]].terminator.as.unreachable.statement
        = first_statement;
    proofs.blocks[proof_blocks[1]].terminator.as.unreachable.obligation
        = first_obligation;
    proofs.blocks[proof_blocks[0]].terminator.span = second_span;
    proofs.blocks[proof_blocks[1]].terminator.span = first_span;
    proofs.blocks[proof_blocks[0]].order = second_order;
    proofs.blocks[proof_blocks[1]].order = first_order;
    CHECK(!sol_mir_validate(&compilation.ir, &proofs, NULL));
    proofs.blocks[proof_blocks[0]].terminator.as.unreachable.statement
        = first_statement;
    proofs.blocks[proof_blocks[0]].terminator.as.unreachable.obligation
        = first_obligation;
    proofs.blocks[proof_blocks[1]].terminator.as.unreachable.statement
        = second_statement;
    proofs.blocks[proof_blocks[1]].terminator.as.unreachable.obligation
        = second_obligation;
    proofs.blocks[proof_blocks[0]].terminator.span = first_span;
    proofs.blocks[proof_blocks[1]].terminator.span = second_span;
    proofs.blocks[proof_blocks[0]].order = first_order;
    proofs.blocks[proof_blocks[1]].order = second_order;
    CHECK(sol_mir_validate(&compilation.ir, &proofs, NULL));
    sol_mir_free(&proofs);

    free_compilation(&compilation);
}

static void test_validator_rejects_corruption(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_invalid\n"
        "function choose(flag: Bool) -> Int64 { if flag { 1 } else { 2 } }\n"));
    SolMir mir;
    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "choose"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));

    SolMirBlockId target = mir.blocks[0].terminator.as.branch.true_edge.block;
    mir.blocks[0].terminator.as.branch.true_edge.block = mir.block_count;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[0].terminator.as.branch.true_edge.block = target;

    SolMirValueId condition = mir.blocks[0].terminator.as.branch.condition;
    SolIrTypeId condition_type = mir.values[condition].type;
    mir.values[condition].type = compilation.ir.callables[mir.callable].result;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.values[condition].type = condition_type;

    size_t argument_count = mir.blocks[1].terminator.as.go_to.arguments.count;
    mir.blocks[1].terminator.as.go_to.arguments.count = 0;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[1].terminator.as.go_to.arguments.count = argument_count;

    SolMirBlockId false_target
        = mir.blocks[0].terminator.as.branch.false_edge.block;
    mir.blocks[0].terminator.as.branch.false_edge.block = target;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[0].terminator.as.branch.false_edge.block = false_target;

    size_t instruction_count = mir.blocks[0].instructions.count;
    mir.blocks[0].instructions.count = 0;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[0].instructions.count = instruction_count;

    size_t entry_parameters = mir.blocks[0].parameters.count;
    mir.blocks[0].parameters.count = 1;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.blocks[0].parameters.count = entry_parameters;

    SolMirInstructionKind parameter_kind = mir.instructions[0].kind;
    mir.instructions[0].kind = SOL_MIR_INST_STORAGE_LIVE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[0].kind = parameter_kind;

    SolMirInstructionKind final_kind
        = mir.instructions[mir.instruction_count - 1].kind;
    mir.instructions[mir.instruction_count - 1].kind
        = SOL_MIR_INST_DROP_IF_INITIALIZED;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[mir.instruction_count - 1].kind = final_kind;

    size_t condition_instruction = mir.values[condition].definition;
    SolMirValueId result = mir.instructions[condition_instruction].result;
    mir.instructions[condition_instruction].result = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[condition_instruction].result = result;

    SolMirInstructionKind load_kind = mir.instructions[condition_instruction].kind;
    mir.instructions[condition_instruction].kind = SOL_MIR_INST_LOAD_MOVE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[condition_instruction].kind = load_kind;

    SolMirValueKind value_kind = mir.values[condition].kind;
    mir.values[condition].kind = (SolMirValueKind)99;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.values[condition].kind = value_kind;

    SolIrTypeId literal_type = mir.instructions[2].type;
    mir.instructions[2].type = condition_type;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[2].type = literal_type;

    size_t block_count = mir.block_count;
    size_t block_capacity = mir.block_capacity;
    mir.block_count = SIZE_MAX / sizeof(SolMirBlockId) + 1;
    mir.block_capacity = mir.block_count;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.block_count = block_count;
    mir.block_capacity = block_capacity;
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    sol_mir_free(&mir);
    free_compilation(&compilation);
}

static void test_cfg_ssa_dominance(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_dominance\n"
        "function branch(flag: Bool) -> Int64 { let seed = 7 "
        "if flag { return 1 } else { return 2 } }\n"
        "function join(flag: Bool) -> Int64 { "
        "return if flag { 3 } else { 4 } }\n"
        "function ordered() -> Int64 { return 1 + 2 }\n"
        "function looping(flag: Bool) -> () { while flag { "
        "if flag { () } else { () } break } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolMir branch;
    sol_mir_init(&branch);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "branch"), &branch,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirValueId seed = SOL_MIR_NONE;
    SolMirBlockId returns[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t return_count = 0;
    for (size_t instruction = 0; instruction < branch.instruction_count;
        ++instruction) {
        const SolMirInstruction *item = &branch.instructions[instruction];
        if (item->kind == SOL_MIR_INST_CONST_INT64
            && item->as.integer == 7) seed = item->result;
    }
    for (SolMirBlockId block = 0; block < branch.block_count; ++block) {
        if (branch.blocks[block].terminator.kind == SOL_MIR_TERM_RETURN
            && return_count < 2) returns[return_count++] = block;
    }
    CHECK(seed != SOL_MIR_NONE && return_count == 2);
    if (seed != SOL_MIR_NONE && return_count == 2) {
        SolMirValueId first = branch.blocks[returns[0]].terminator.as.value;
        SolMirValueId second = branch.blocks[returns[1]].terminator.as.value;
        branch.blocks[returns[0]].terminator.as.value = seed;
        CHECK(sol_mir_validate(&compilation.ir, &branch, NULL));
        branch.blocks[returns[0]].terminator.as.value = first;
        branch.blocks[returns[1]].terminator.as.value = first;
        CHECK(!sol_mir_validate(&compilation.ir, &branch, NULL));
        branch.blocks[returns[1]].terminator.as.value = second;
        CHECK(sol_mir_validate(&compilation.ir, &branch, NULL));
    }
    sol_mir_free(&branch);

    SolMir join;
    sol_mir_init(&join);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "join"), &join,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirBlockId join_return = SOL_MIR_NONE;
    SolMirValueId branch_value = SOL_MIR_NONE;
    SolMirValueId sibling_value = SOL_MIR_NONE;
    for (SolMirBlockId block = 0; block < join.block_count; ++block) {
        if (join.blocks[block].terminator.kind == SOL_MIR_TERM_RETURN) {
            join_return = block;
        }
    }
    for (size_t instruction = 0; instruction < join.instruction_count;
        ++instruction) {
        if (join.instructions[instruction].kind == SOL_MIR_INST_CONST_INT64
            && join.instructions[instruction].as.integer == 3) {
            branch_value = join.instructions[instruction].result;
        } else if (join.instructions[instruction].kind
                == SOL_MIR_INST_CONST_INT64
            && join.instructions[instruction].as.integer == 4) {
            sibling_value = join.instructions[instruction].result;
        }
    }
    CHECK(join_return != SOL_MIR_NONE && branch_value != SOL_MIR_NONE
        && sibling_value != SOL_MIR_NONE);
    if (join_return != SOL_MIR_NONE && branch_value != SOL_MIR_NONE
        && sibling_value != SOL_MIR_NONE) {
        SolMirValueId result = join.blocks[join_return].terminator.as.value;
        join.blocks[join_return].terminator.as.value = branch_value;
        CHECK(!sol_mir_validate(&compilation.ir, &join, NULL));
        join.blocks[join_return].terminator.as.value = result;
        SolMirBlockId sibling_block = join.values[sibling_value].block;
        CHECK(join.blocks[sibling_block].terminator.kind == SOL_MIR_TERM_GOTO);
        SolMirSlice arguments
            = join.blocks[sibling_block].terminator.as.go_to.arguments;
        CHECK(arguments.count == 1);
        if (arguments.count == 1) {
            SolMirValueId argument = join.edge_values[arguments.offset];
            join.edge_values[arguments.offset] = branch_value;
            CHECK(!sol_mir_validate(&compilation.ir, &join, NULL));
            join.edge_values[arguments.offset] = argument;
        }
        CHECK(sol_mir_validate(&compilation.ir, &join, NULL));
    }
    sol_mir_free(&join);

    SolMir ordered;
    sol_mir_init(&ordered);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "ordered"), &ordered,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirInstructionId binary = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < ordered.instruction_count;
        ++instruction) {
        if (ordered.instructions[instruction].kind == SOL_MIR_INST_BINARY) {
            binary = instruction;
        }
    }
    CHECK(binary != SOL_MIR_NONE);
    if (binary != SOL_MIR_NONE) {
        SolMirValueId left = ordered.instructions[binary].as.binary.left;
        ordered.instructions[binary].as.binary.left
            = ordered.instructions[binary].result;
        CHECK(!sol_mir_validate(&compilation.ir, &ordered, NULL));
        ordered.instructions[binary].as.binary.left = left;
        CHECK(sol_mir_validate(&compilation.ir, &ordered, NULL));
    }
    sol_mir_free(&ordered);

    SolMir looping;
    sol_mir_init(&looping);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "looping"), &looping,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(looping.loop_count == 1);
    if (looping.loop_count == 1) {
        SolMirBlockId condition = looping.loops[0].condition;
        SolMirBlockId body_branch = SOL_MIR_NONE;
        for (SolMirBlockId block = 0; block < looping.block_count; ++block) {
            if (block != condition
                && looping.blocks[block].terminator.kind == SOL_MIR_TERM_BRANCH) {
                body_branch = block;
            }
        }
        CHECK(condition < looping.block_count && body_branch != SOL_MIR_NONE);
        if (condition < looping.block_count && body_branch != SOL_MIR_NONE) {
            SolMirValueId condition_value
                = looping.blocks[condition].terminator.as.branch.condition;
            SolMirValueId body_value
                = looping.blocks[body_branch].terminator.as.branch.condition;
            looping.blocks[body_branch].terminator.as.branch.condition
                = condition_value;
            CHECK(sol_mir_validate(&compilation.ir, &looping, NULL));
            looping.blocks[body_branch].terminator.as.branch.condition
                = body_value;
            looping.blocks[condition].terminator.as.branch.condition = body_value;
            CHECK(!sol_mir_validate(&compilation.ir, &looping, NULL));
            looping.blocks[condition].terminator.as.branch.condition
                = condition_value;
            CHECK(sol_mir_validate(&compilation.ir, &looping, NULL));
        }
    }
    sol_mir_free(&looping);
    free_compilation(&compilation);
}

static void test_cfg_ssa_ownership(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_ssa_ownership\n"
        "record Box<T> { value: T }\n"
        "function copy_value() -> Int64 { return 1 + 2 }\n"
        "function stale(value: Box<Int64>) -> Box<Int64> { return { value } }\n"
        "function equal(left: Box<Int64>, right: Box<Int64>) -> Bool { "
        "return left == right }\n"
        "function choose(flag: Bool, left: Box<Int64>, right: Box<Int64>) "
        "-> Box<Int64> { return if flag { left } else { right } }\n"
        "function consume(value: Box<Int64>) -> () {}\n"
        "function loop_fresh(flag: Bool) -> () effects { diverge } { "
        "while flag { consume(Box<Int64> { value = 1 }) } }\n"
        "function checked(value: Box<Int64>) -> Box<Int64> "
        "ensures { true } { return value }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    bool *copyable = compilation.ir.type_count == 0 ? NULL
        : malloc(compilation.ir.type_count * sizeof(*copyable));
    CHECK(sol_ir_compute_copyability(&compilation.ir, copyable,
        compilation.ir.type_count));
    bool saw_copy_int = false;
    bool saw_affine_box = false;
    for (SolIrTypeId type = 0; type < compilation.ir.type_count; ++type) {
        saw_copy_int = saw_copy_int
            || (compilation.ir.types[type].kind == SOL_IR_TYPE_INT64
                && copyable[type]);
        if (compilation.ir.types[type].kind == SOL_IR_TYPE_NOMINAL) {
            SolIrDefinitionId definition
                = compilation.ir.types[type].definition;
            saw_affine_box = saw_affine_box
                || (definition < compilation.ir.definition_count
                    && strcmp(compilation.ir.definitions[definition].name,
                        "Box") == 0
                    && !copyable[type]);
        }
    }
    CHECK(saw_copy_int && saw_affine_box);
    free(copyable);

    SolMir copy;
    sol_mir_init(&copy);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "copy_value"), &copy,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirInstructionId binary = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < copy.instruction_count;
        ++instruction) {
        if (copy.instructions[instruction].kind == SOL_MIR_INST_BINARY) {
            binary = instruction;
        }
    }
    CHECK(binary != SOL_MIR_NONE);
    if (binary != SOL_MIR_NONE) {
        SolMirValueId right = copy.instructions[binary].as.binary.right;
        copy.instructions[binary].as.binary.right
            = copy.instructions[binary].as.binary.left;
        CHECK(sol_mir_validate(&compilation.ir, &copy, NULL));
        copy.instructions[binary].as.binary.right = right;
    }
    sol_mir_free(&copy);

    SolMir stale;
    sol_mir_init(&stale);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "stale"), &stale,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirValueId moved = SOL_MIR_NONE;
    SolMirBlockId stale_return = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < stale.instruction_count;
        ++instruction) {
        if (stale.instructions[instruction].kind == SOL_MIR_INST_LOAD_MOVE) {
            moved = stale.instructions[instruction].result;
        }
    }
    for (SolMirBlockId block = 0; block < stale.block_count; ++block) {
        if (stale.blocks[block].terminator.kind == SOL_MIR_TERM_RETURN) {
            stale_return = block;
        }
    }
    CHECK(moved != SOL_MIR_NONE && stale_return != SOL_MIR_NONE);
    if (moved != SOL_MIR_NONE && stale_return != SOL_MIR_NONE) {
        SolMirValueId result = stale.blocks[stale_return].terminator.as.value;
        stale.blocks[stale_return].terminator.as.value = moved;
        CHECK(!sol_mir_validate(&compilation.ir, &stale, NULL));
        stale.blocks[stale_return].terminator.as.value = result;
        CHECK(sol_mir_validate(&compilation.ir, &stale, NULL));
    }
    sol_mir_free(&stale);

    SolMir equal;
    sol_mir_init(&equal);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "equal"), &equal,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirInstructionId equality = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < equal.instruction_count;
        ++instruction) {
        if (equal.instructions[instruction].kind == SOL_MIR_INST_BINARY) {
            equality = instruction;
        }
    }
    CHECK(equality != SOL_MIR_NONE);
    if (equality != SOL_MIR_NONE) {
        SolMirValueId right = equal.instructions[equality].as.binary.right;
        equal.instructions[equality].as.binary.right
            = equal.instructions[equality].as.binary.left;
        CHECK(!sol_mir_validate(&compilation.ir, &equal, NULL));
        equal.instructions[equality].as.binary.right = right;
        CHECK(sol_mir_validate(&compilation.ir, &equal, NULL));
    }
    sol_mir_free(&equal);

    SolMir choose;
    sol_mir_init(&choose);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "choose"), &choose,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &choose, NULL));
    sol_mir_free(&choose);

    SolMir loop_fresh;
    sol_mir_init(&loop_fresh);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "loop_fresh"), &loop_fresh,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(loop_fresh.loop_count == 1);
    CHECK(sol_mir_validate(&compilation.ir, &loop_fresh, NULL));
    sol_mir_free(&loop_fresh);

    SolMir checked;
    sol_mir_init(&checked);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "checked"), &checked,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(checked.contract_epilogue < checked.block_count);
    CHECK(sol_mir_validate(&compilation.ir, &checked, NULL));
    sol_mir_free(&checked);
    free_compilation(&compilation);
}

static void test_loop_control_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_loops\n"
        "function counted(limit: Int64) -> Int64 { var n = 0 "
        "while n < limit decreases { limit - n } { let item = \"x\" "
        "n = n + 1 if n == 2 { continue } else { () } } return n }\n"
        "function transfers(flag: Bool) -> Int64 effects { diverge } { "
        "var n = 0 loop { region inner { if flag { break } else { "
        "n = n + 1 continue } } } return n }\n"
        "function nested() -> Int64 { loop { loop { break } break } return 1 }\n"
        "function condition_break() -> Int64 { while { break } {} return 6 }\n"
        "function condition_continue(flag: Bool) -> Int64 effects { diverge } { "
        "while if flag { region condition { continue } } else { false } {} "
        "return 7 }\n"
        "function trailing() -> Int64 { return 1 loop {} }\n"
        "function skipped_break() -> Int64 { loop { return 2 break } }\n"
        "function endless() -> () effects { diverge } { loop {} }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolMir counted;
    SolMir repeated;
    sol_mir_init(&counted);
    sol_mir_init(&repeated);
    SolIrCallableId counted_id = callable(&compilation.ir, "counted");
    CHECK(sol_mir_lower_callable(&compilation.ir, counted_id, &counted,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_lower_callable(&compilation.ir, counted_id, &repeated,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &counted, NULL));
    CHECK(mir_equal(&counted, &repeated));
    CHECK(counted.loop_count == 1);
    const SolMirLoop *while_loop = &counted.loops[0];
    CHECK(compilation.ir.statements[while_loop->statement].kind
        == SOL_IR_STATEMENT_WHILE);
    CHECK(while_loop->header < counted.block_count);
    CHECK(while_loop->body < counted.block_count);
    CHECK(while_loop->exit < counted.block_count);
    CHECK(while_loop->obligations.count == 2);
    bool saw_continue = false;
    bool saw_backedge = false;
    bool continue_cleaned_item = false;
    SolIrDefinitionId counted_owner = compilation.ir.callables[counted_id].owner;
    SolIrLocalId item = local(&compilation.ir, counted_owner, "item");
    for (size_t block = 0; block < counted.block_count; ++block) {
        const SolMirTerminator *term = &counted.blocks[block].terminator;
        if (term->kind == SOL_MIR_TERM_CONTINUE) {
            saw_continue = true;
            CHECK(term->as.transfer.loop == 0);
            CHECK(term->as.transfer.edge.block == while_loop->header);
            SolMirSlice instructions = counted.blocks[block].instructions;
            for (size_t index = 0; index < instructions.count; ++index) {
                const SolMirInstruction *instruction
                    = &counted.instructions[instructions.offset + index];
                continue_cleaned_item = continue_cleaned_item
                    || (instruction->kind == SOL_MIR_INST_STORAGE_DEAD
                        && instruction->as.local == item);
            }
        }
        saw_backedge = saw_backedge
            || (term->kind == SOL_MIR_TERM_GOTO
                && term->as.go_to.block == while_loop->header
                && block != counted.entry);
    }
    CHECK(saw_continue && saw_backedge && continue_cleaned_item);
    size_t obligation_count = counted.loops[0].obligations.count;
    counted.loops[0].obligations.count = 0;
    CHECK(!sol_mir_validate(&compilation.ir, &counted, NULL));
    counted.loops[0].obligations.count = obligation_count;
    SolMirBlockId backedge_target = counted.blocks[while_loop->backedge]
        .terminator.as.go_to.block;
    counted.blocks[while_loop->backedge].terminator.as.go_to.block
        = while_loop->exit;
    CHECK(!sol_mir_validate(&compilation.ir, &counted, NULL));
    counted.blocks[while_loop->backedge].terminator.as.go_to.block
        = backedge_target;
    CHECK(sol_mir_validate(&compilation.ir, &counted, NULL));
    sol_mir_free(&counted);
    sol_mir_free(&repeated);

    SolMir transfers;
    sol_mir_init(&transfers);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "transfers"), &transfers,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(transfers.loop_count == 1);
    size_t breaks = 0;
    size_t continues = 0;
    for (size_t block = 0; block < transfers.block_count; ++block) {
        const SolMirTerminator *term = &transfers.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_BREAK
            && term->kind != SOL_MIR_TERM_CONTINUE) continue;
        breaks += term->kind == SOL_MIR_TERM_BREAK;
        continues += term->kind == SOL_MIR_TERM_CONTINUE;
        bool exited_region = false;
        SolMirSlice instructions = transfers.blocks[block].instructions;
        for (size_t index = 0; index < instructions.count; ++index) {
            exited_region = exited_region
                || transfers.instructions[instructions.offset + index].kind
                    == SOL_MIR_INST_REGION_EXIT;
        }
        CHECK(exited_region);
        CHECK(term->as.transfer.edge.block == (term->kind == SOL_MIR_TERM_BREAK
            ? transfers.loops[0].exit : transfers.loops[0].header));
    }
    CHECK(breaks == 1 && continues == 1);
    CHECK(sol_mir_validate(&compilation.ir, &transfers, NULL));
    SolMirBlockId continue_block = SOL_MIR_NONE;
    for (size_t block = 0; block < transfers.block_count; ++block) {
        if (transfers.blocks[block].terminator.kind
            == SOL_MIR_TERM_CONTINUE) {
            continue_block = block;
            break;
        }
    }
    CHECK(continue_block != SOL_MIR_NONE);
    SolMirTerminator saved_continue
        = transfers.blocks[continue_block].terminator;
    transfers.blocks[continue_block].terminator = (SolMirTerminator){
        .kind = SOL_MIR_TERM_GOTO,
        .span = saved_continue.span,
        .as.go_to = saved_continue.as.transfer.edge,
    };
    CHECK(!sol_mir_validate(&compilation.ir, &transfers, NULL));
    transfers.blocks[continue_block].terminator = saved_continue;
    SolMirBlockId saved_header = transfers.loops[0].header;
    transfers.loops[0].header = transfers.loops[0].body;
    CHECK(!sol_mir_validate(&compilation.ir, &transfers, NULL));
    transfers.loops[0].header = saved_header;
    CHECK(sol_mir_validate(&compilation.ir, &transfers, NULL));
    sol_mir_free(&transfers);

    SolMir nested;
    sol_mir_init(&nested);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "nested"), &nested,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(nested.loop_count == 2);
    CHECK(nested.loops[0].parent == SOL_MIR_NONE);
    CHECK(nested.loops[1].parent == 0);
    size_t nested_breaks[2] = {0, 0};
    for (size_t block = 0; block < nested.block_count; ++block) {
        const SolMirTerminator *term = &nested.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_BREAK) continue;
        CHECK(term->as.transfer.loop < 2);
        ++nested_breaks[term->as.transfer.loop];
        CHECK(term->as.transfer.edge.block
            == nested.loops[term->as.transfer.loop].exit);
    }
    CHECK(nested_breaks[0] == 1 && nested_breaks[1] == 1);
    CHECK(sol_mir_validate(&compilation.ir, &nested, NULL));
    nested.loops[1].parent = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &nested, NULL));
    nested.loops[1].parent = 0;
    SolMirBlockId inner_break_block = SOL_MIR_NONE;
    for (size_t block = 0; block < nested.block_count; ++block) {
        if (nested.blocks[block].terminator.kind == SOL_MIR_TERM_BREAK
            && nested.blocks[block].terminator.as.transfer.loop == 1) {
            inner_break_block = block;
            break;
        }
    }
    CHECK(inner_break_block != SOL_MIR_NONE);
    SolMirTerminator *inner_break
        = &nested.blocks[inner_break_block].terminator;
    inner_break->as.transfer.loop = 0;
    inner_break->as.transfer.edge.block = nested.loops[0].exit;
    CHECK(!sol_mir_validate(&compilation.ir, &nested, NULL));
    inner_break->as.transfer.loop = 1;
    inner_break->as.transfer.edge.block = nested.loops[1].exit;
    CHECK(sol_mir_validate(&compilation.ir, &nested, NULL));
    sol_mir_free(&nested);

    SolMir condition;
    sol_mir_init(&condition);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "condition_break"), &condition,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(condition.loop_count == 1);
    CHECK(condition.loops[0].body == SOL_MIR_NONE);
    CHECK(condition.loops[0].exit < condition.block_count);
    CHECK(condition.blocks[condition.loops[0].header].terminator.kind
        == SOL_MIR_TERM_BREAK);
    sol_mir_free(&condition);

    SolMir condition_continue;
    sol_mir_init(&condition_continue);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "condition_continue"),
        &condition_continue,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(condition_continue.loop_count == 1);
    bool saw_condition_continue = false;
    for (size_t block = 0; block < condition_continue.block_count; ++block) {
        const SolMirTerminator *term
            = &condition_continue.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_CONTINUE) continue;
        saw_condition_continue = true;
        CHECK(term->as.transfer.edge.block
            == condition_continue.loops[0].header);
        bool exited_region = false;
        SolMirSlice instructions
            = condition_continue.blocks[block].instructions;
        for (size_t index = 0; index < instructions.count; ++index) {
            exited_region = exited_region
                || condition_continue.instructions[
                    instructions.offset + index].kind
                    == SOL_MIR_INST_REGION_EXIT;
        }
        CHECK(exited_region);
    }
    CHECK(saw_condition_continue);
    CHECK(sol_mir_validate(&compilation.ir, &condition_continue, NULL));
    sol_mir_free(&condition_continue);

    SolMir trailing;
    sol_mir_init(&trailing);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "trailing"), &trailing,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(trailing.loop_count == 0);
    CHECK(sol_mir_validate(&compilation.ir, &trailing, NULL));
    sol_mir_free(&trailing);

    SolMir skipped_break;
    sol_mir_init(&skipped_break);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "skipped_break"), &skipped_break,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(skipped_break.loop_count == 1);
    CHECK(skipped_break.loops[0].exit == SOL_MIR_NONE);
    for (size_t block = 0; block < skipped_break.block_count; ++block) {
        CHECK(skipped_break.blocks[block].terminator.kind != SOL_MIR_TERM_BREAK);
    }
    CHECK(sol_mir_validate(&compilation.ir, &skipped_break, NULL));
    sol_mir_free(&skipped_break);

    SolMir endless;
    sol_mir_init(&endless);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "endless"), &endless,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(endless.loop_count == 1);
    CHECK(endless.loops[0].exit == SOL_MIR_NONE);
    CHECK(endless.blocks[endless.loops[0].body].terminator.kind
        == SOL_MIR_TERM_GOTO);
    CHECK(endless.blocks[endless.loops[0].body].terminator.as.go_to.block
        == endless.loops[0].header);
    CHECK(sol_mir_validate(&compilation.ir, &endless, NULL));
    size_t loop_count = endless.loop_count;
    size_t loop_capacity = endless.loop_capacity;
    endless.loop_count = SIZE_MAX / sizeof(SolMirLoop) + 1;
    endless.loop_capacity = endless.loop_count;
    CHECK(!sol_mir_validate(&compilation.ir, &endless, NULL));
    endless.loop_count = 0;
    endless.loop_capacity = loop_capacity;
    CHECK(!sol_mir_validate(&compilation.ir, &endless, NULL));
    endless.loop_count = loop_count;
    CHECK(sol_mir_validate(&compilation.ir, &endless, NULL));
    sol_mir_free(&endless);
    free_compilation(&compilation);
}

static void test_bounded_value_construction(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_construct\n"
        "record Empty {}\n"
        "record Box { value: Int64 }\n"
        "enum Choice { yes(value: Int64), no }\n"
        "type Meter = distinct Int64\n"
        "function empty() -> Empty { Empty {} }\n"
        "function box() -> Box { Box { value = 3 } }\n"
        "function box_after() -> Box { 1 Box { value = 3 } }\n"
        "function no() -> Choice { Choice.no }\n"
        "function yes() -> Choice { Choice.yes(4) }\n"
        "function option(flag: Bool) -> Option<Int64> { "
        "if flag { some(1) } else { none() } }\n"
        "function result(flag: Bool) -> Result<Int64, Choice> { "
        "if flag { ok(1) } else { err(Choice.no) } }\n"
        "function meter() -> Meter { Meter(4) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    struct {
        const char *name;
        SolMirConstructKind kind;
        size_t operands;
    } cases[] = {
        {"empty", SOL_MIR_CONSTRUCT_RECORD, 0},
        {"box", SOL_MIR_CONSTRUCT_RECORD, 1},
        {"no", SOL_MIR_CONSTRUCT_ENUM, 0},
        {"yes", SOL_MIR_CONSTRUCT_ENUM, 1},
        {"meter", SOL_MIR_CONSTRUCT_DISTINCT, 1},
    };
    for (size_t case_index = 0;
        case_index < sizeof(cases) / sizeof(cases[0]); ++case_index) {
        SolMir mir;
        SolMir repeated;
        sol_mir_init(&mir);
        sol_mir_init(&repeated);
        SolIrCallableId id = callable(&compilation.ir, cases[case_index].name);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        CHECK(mir_equal(&mir, &repeated));
        size_t constructs = 0;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            if (mir.instructions[instruction].kind != SOL_MIR_INST_CONSTRUCT) {
                continue;
            }
            ++constructs;
            CHECK(mir.instructions[instruction].as.construct.kind
                == cases[case_index].kind);
            CHECK(mir.instructions[instruction].as.construct.operands.count
                == cases[case_index].operands);
        }
        CHECK(constructs == 1);
        CHECK(mir.construct_operand_count == cases[case_index].operands);
        sol_mir_free(&mir);
        sol_mir_free(&repeated);
    }

    SolMir box_after;
    sol_mir_init(&box_after);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "box_after"), &box_after,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirInstructionId wrapper = SOL_MIR_NONE;
    SolMirValueId earlier = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < box_after.instruction_count;
        ++instruction) {
        if (box_after.instructions[instruction].kind
            == SOL_MIR_INST_CONST_INT64 && earlier == SOL_MIR_NONE) {
            earlier = box_after.instructions[instruction].result;
        }
        if (box_after.instructions[instruction].kind
            == SOL_MIR_INST_TEMPORARY_INIT) wrapper = instruction;
    }
    CHECK(wrapper != SOL_MIR_NONE && earlier != SOL_MIR_NONE);
    SolMirTemporaryId wrapped
        = box_after.instructions[wrapper].as.temporary_init.temporary;
    SolMirValueId staged_value
        = box_after.instructions[wrapper].as.temporary_init.value;
    box_after.instructions[wrapper].as.temporary_init.value = earlier;
    CHECK(!sol_mir_validate(&compilation.ir, &box_after, NULL));
    box_after.instructions[wrapper].as.temporary_init.value = staged_value;
    box_after.instructions[wrapper].as.temporary_init.temporary = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &box_after, NULL));
    box_after.instructions[wrapper].as.temporary_init.temporary = wrapped;
    SolSpan wrapper_span = box_after.instructions[wrapper].span;
    ++box_after.instructions[wrapper].span.start;
    CHECK(!sol_mir_validate(&compilation.ir, &box_after, NULL));
    box_after.instructions[wrapper].span = wrapper_span;
    CHECK(sol_mir_validate(&compilation.ir, &box_after, NULL));
    sol_mir_free(&box_after);

    SolMir option;
    sol_mir_init(&option);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "option"), &option,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    bool saw_none = false;
    bool saw_some = false;
    for (size_t instruction = 0; instruction < option.instruction_count;
        ++instruction) {
        if (option.instructions[instruction].kind != SOL_MIR_INST_CONSTRUCT) {
            continue;
        }
        saw_none = saw_none || option.instructions[instruction].as.construct.kind
            == SOL_MIR_CONSTRUCT_OPTION_NONE;
        saw_some = saw_some || option.instructions[instruction].as.construct.kind
            == SOL_MIR_CONSTRUCT_OPTION_SOME;
    }
    CHECK(saw_none && saw_some);
    CHECK(sol_mir_validate(&compilation.ir, &option, NULL));
    sol_mir_free(&option);

    SolMir result;
    sol_mir_init(&result);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "result"), &result,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    bool saw_ok = false;
    bool saw_err = false;
    bool saw_nested_enum = false;
    SolMirInstructionId first_construct = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < result.instruction_count;
        ++instruction) {
        if (result.instructions[instruction].kind != SOL_MIR_INST_CONSTRUCT) {
            continue;
        }
        if (first_construct == SOL_MIR_NONE) first_construct = instruction;
        SolMirConstructKind kind
            = result.instructions[instruction].as.construct.kind;
        saw_ok = saw_ok || kind == SOL_MIR_CONSTRUCT_RESULT_OK;
        saw_err = saw_err || kind == SOL_MIR_CONSTRUCT_RESULT_ERR;
        saw_nested_enum = saw_nested_enum || kind == SOL_MIR_CONSTRUCT_ENUM;
    }
    CHECK(saw_ok && saw_err && saw_nested_enum);
    CHECK(first_construct != SOL_MIR_NONE);
    SolMirConstructKind construct_kind
        = result.instructions[first_construct].as.construct.kind;
    result.instructions[first_construct].as.construct.kind
        = SOL_MIR_CONSTRUCT_DISTINCT;
    CHECK(!sol_mir_validate(&compilation.ir, &result, NULL));
    result.instructions[first_construct].as.construct.kind = construct_kind;
    SolMirSlice operand_slice
        = result.instructions[first_construct].as.construct.operands;
    size_t operand_count = operand_slice.count;
    result.instructions[first_construct].as.construct.operands.count
        = operand_count == 0 ? 1 : 0;
    CHECK(!sol_mir_validate(&compilation.ir, &result, NULL));
    result.instructions[first_construct].as.construct.operands.count
        = operand_count;
    size_t construct_count = result.construct_operand_count;
    size_t construct_capacity = result.construct_operand_capacity;
    result.construct_operand_count
        = SIZE_MAX / sizeof(SolMirConstructOperand) + 1;
    result.construct_operand_capacity = result.construct_operand_count;
    CHECK(!sol_mir_validate(&compilation.ir, &result, NULL));
    result.construct_operand_count = construct_count;
    result.construct_operand_capacity = construct_capacity;
    CHECK(sol_mir_validate(&compilation.ir, &result, NULL));
    sol_mir_free(&result);
    free_compilation(&compilation);

    Compilation deferred;
    CHECK(compile(&deferred,
        "module mir_construct_deferred\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "record Box { value: Int64 }\n"
        "type Positive = refined Int64 where self > 0\n"
        "function pair() -> Pair { Pair { left = 1, right = 2 } }\n"
        "function tuple() -> (Int64, Bool) { (1, true) }\n"
        "function block_box() -> Box { Box { value = { 1 } } }\n"
        "function positive() -> Positive { Positive(1) }\n"));
    const char *aggregate_names[] = {
        "pair", "tuple", "block_box",
    };
    for (size_t index = 0;
        index < sizeof(aggregate_names) / sizeof(aggregate_names[0]); ++index) {
        SolMir mir;
        sol_mir_init(&mir);
        CHECK(sol_mir_lower_callable(&deferred.ir,
            callable(&deferred.ir, aggregate_names[index]), &mir,
            &deferred.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&deferred.ir, &mir, NULL));
        sol_mir_free(&mir);
    }
    SolMir refined;
    sol_mir_init(&refined);
    CHECK(sol_mir_lower_callable(&deferred.ir,
        callable(&deferred.ir, "positive"), &refined,
        &deferred.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&deferred.ir, &refined, NULL));
    SolMirBlockId check = SOL_MIR_NONE;
    for (size_t block = 0; block < refined.block_count; ++block) {
        if (refined.blocks[block].terminator.kind
            == SOL_MIR_TERM_CHECK_REFINED) check = block;
    }
    CHECK(check != SOL_MIR_NONE);
    SolMirTerminator *refinement = &refined.blocks[check].terminator;
    CHECK(refinement->as.check_refined.normal_edge.arguments.count == 1);
    CHECK(refinement->as.check_refined.failure_edge.arguments.count == 0);
    CHECK(refined.blocks[refinement->as.check_refined.failure_edge.block]
        .terminator.kind == SOL_MIR_TERM_RESUME_FAILURE);
    SolObligationId obligation = refinement->as.check_refined.obligation;
    refinement->as.check_refined.obligation = SOL_IR_NONE;
    CHECK(!sol_mir_validate(&deferred.ir, &refined, NULL));
    refinement->as.check_refined.obligation = obligation;
    SolMirTemporaryId representation
        = refinement->as.check_refined.representation;
    refinement->as.check_refined.representation = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&deferred.ir, &refined, NULL));
    refinement->as.check_refined.representation = representation;
    SolMirBlockId normal = refinement->as.check_refined.normal_edge.block;
    refinement->as.check_refined.normal_edge.block = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&deferred.ir, &refined, NULL));
    refinement->as.check_refined.normal_edge.block = normal;
    CHECK(sol_mir_validate(&deferred.ir, &refined, NULL));
    sol_mir_free(&refined);
    free_compilation(&deferred);
}

static void test_compound_update_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_compound_update\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "function replace(value: inout Int64) -> Int64 { value = 9 return 2 }\n"
        "function increment(value: inout Int64) -> () { value += 1 }\n"
        "function all(value: inout Int64) -> () { value += 1 value -= 2 "
        "value *= 3 value /= 4 value %= 5 }\n"
        "function projected() -> Int64 { var pair = Pair { left = 8, right = 2 } "
        "pair.left += pair.right return pair.left }\n"
        "function ordered(value: inout Int64) -> Int64 { "
        "value += replace(value) return value }\n"
        "function nested(left: inout Int64, right: inout Int64) -> () { "
        "left += { right += 1 right } }\n"
        "function exits(value: inout Int64) -> Int64 { "
        "value += { return 7 } return 0 }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    const char *names[] = {
        "increment", "all", "projected", "ordered", "nested", "exits",
    };
    const size_t expected_reads[] = {1, 5, 1, 1, 2, 1};
    const size_t expected_updates[] = {1, 5, 1, 1, 2, 0};
    for (size_t name = 0; name < 6; ++name) {
        SolMir mir;
        SolMir repeated;
        sol_mir_init(&mir);
        sol_mir_init(&repeated);
        SolIrCallableId id = callable(&compilation.ir, names[name]);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        CHECK(mir_equal(&mir, &repeated));
        size_t reads = 0;
        size_t updates = 0;
        SolMirInstructionId update = SOL_MIR_NONE;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            reads += mir.instructions[instruction].kind
                == SOL_MIR_INST_LOAD_UPDATE;
            if (mir.instructions[instruction].kind
                == SOL_MIR_INST_COMPOUND_UPDATE) {
                update = instruction;
                ++updates;
            }
        }
        CHECK(reads == expected_reads[name]);
        CHECK(updates == expected_updates[name]);
        CHECK((update != SOL_MIR_NONE) == (expected_updates[name] != 0));
        if (name == 2 && update != SOL_MIR_NONE) {
            SolIrPlaceId place
                = mir.instructions[update].as.compound_update.place.source_place;
            CHECK(compilation.ir.places[place].projections.count == 1);
        }
        if (name == 3 && update != SOL_MIR_NONE) {
            SolMirInstructionId initializer = SOL_MIR_NONE;
            SolMirTemporaryId previous
                = mir.instructions[update].as.compound_update.previous;
            SolMirBlockId invoke = SOL_MIR_NONE;
            for (size_t instruction = 0; instruction < mir.instruction_count;
                ++instruction) {
                if (mir.instructions[instruction].kind
                        == SOL_MIR_INST_TEMPORARY_INIT
                    && mir.instructions[instruction].as.temporary_init.temporary
                        == previous) initializer = instruction;
            }
            for (size_t block = 0; block < mir.block_count; ++block) {
                if (mir.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE) {
                    invoke = block;
                }
            }
            CHECK(initializer != SOL_MIR_NONE && invoke != SOL_MIR_NONE);
            CHECK(mir.instructions[initializer].block == mir.entry);
            CHECK(mir.instructions[initializer].block == invoke);
            CHECK(mir.blocks[mir.instructions[update].block].order
                > mir.blocks[invoke].order);
            SolMirBlockId failure
                = mir.blocks[invoke].terminator.as.invoke.failure_edge.block;
            bool dropped_previous = false;
            bool replaced_target = false;
            SolMirSlice failure_instructions = mir.blocks[failure].instructions;
            for (size_t index = 0; index < failure_instructions.count; ++index) {
                const SolMirInstruction *item = &mir.instructions[
                    failure_instructions.offset + index];
                dropped_previous = dropped_previous
                    || (item->kind == SOL_MIR_INST_TEMPORARY_DROP
                        && item->as.temporary_drop.temporary == previous);
                replaced_target = replaced_target
                    || item->kind == SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED
                    || item->kind == SOL_MIR_INST_STORE;
            }
            CHECK(dropped_previous && !replaced_target);
        }
        if (name == 5) {
            SolMirInstructionId load = SOL_MIR_NONE;
            SolMirInstructionId initializer = SOL_MIR_NONE;
            SolMirInstructionId rhs = SOL_MIR_NONE;
            for (size_t instruction = 0; instruction < mir.instruction_count;
                ++instruction) {
                const SolMirInstruction *item = &mir.instructions[instruction];
                if (item->kind == SOL_MIR_INST_LOAD_UPDATE) load = instruction;
                if (item->kind == SOL_MIR_INST_TEMPORARY_INIT) {
                    initializer = instruction;
                }
                if (item->kind == SOL_MIR_INST_CONST_INT64
                    && item->source_expression != SOL_IR_NONE) rhs = instruction;
            }
            CHECK(load != SOL_MIR_NONE && initializer == load + 1
                && rhs > initializer);
            if (load != SOL_MIR_NONE && initializer == load + 1
                && rhs > initializer) {
                SolMirInstruction saved_load = mir.instructions[load];
                SolMirInstruction saved_initializer
                    = mir.instructions[initializer];
                SolMirInstruction saved_rhs = mir.instructions[rhs];
                mir.instructions[load] = saved_rhs;
                mir.instructions[initializer] = saved_load;
                mir.instructions[rhs] = saved_initializer;
                mir.values[saved_rhs.result].definition = load;
                mir.values[saved_load.result].definition = initializer;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                mir.instructions[load] = saved_load;
                mir.instructions[initializer] = saved_initializer;
                mir.instructions[rhs] = saved_rhs;
                mir.values[saved_load.result].definition = load;
                mir.values[saved_rhs.result].definition = rhs;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        if (name == 0 && update != SOL_MIR_NONE) {
            SolMirInstruction *item = &mir.instructions[update];
            SolTokenKind operator_kind = item->as.compound_update.operator_kind;
            item->as.compound_update.operator_kind = SOL_TOKEN_MINUS_EQUAL;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.compound_update.operator_kind = operator_kind;
            SolMirTemporaryId previous = item->as.compound_update.previous;
            item->as.compound_update.previous = SOL_MIR_NONE;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.compound_update.previous = previous;
            SolMirValueId right = item->as.compound_update.right;
            SolMirInstructionId initializer = SOL_MIR_NONE;
            for (size_t instruction = 0; instruction < mir.instruction_count;
                ++instruction) {
                if (mir.instructions[instruction].kind
                        == SOL_MIR_INST_TEMPORARY_INIT
                    && mir.instructions[instruction].as.temporary_init.temporary
                        == previous) initializer = instruction;
            }
            CHECK(initializer != SOL_MIR_NONE);
            item->as.compound_update.right
                = mir.instructions[initializer].as.temporary_init.value;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.compound_update.right = right;
            SolIrStatementId statement = item->as.compound_update.statement;
            item->as.compound_update.statement = SOL_IR_NONE;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.compound_update.statement = statement;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
        sol_mir_free(&repeated);
    }
    free_compilation(&compilation);
}

static void test_authority_bearing_construction(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_authority_construction\n"
        "capability Clock { function now() -> Int64 effects { clock.read<Self> } }\n"
        "capability Wrapped derives_from private_source: capability Clock { "
        "function now() -> Int64 effects { clock.read<Self> } "
        "{ return private_source.now() } }\n"
        "function pair(clock: capability Clock) -> (capability Clock, Bool) "
        "effects { pure } { return (clock, true) }\n"
        "function wrap(clock: capability Clock) -> capability Wrapped "
        "effects { pure } { return Wrapped { private_source = clock } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    const char *names[] = {"pair", "wrap"};
    const SolMirConstructKind kinds[] = {
        SOL_MIR_CONSTRUCT_TUPLE, SOL_MIR_CONSTRUCT_CAPABILITY,
    };
    for (size_t name = 0; name < 2; ++name) {
        SolMir mir;
        SolMir repeated;
        sol_mir_init(&mir);
        sol_mir_init(&repeated);
        SolIrCallableId id = callable(&compilation.ir, names[name]);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        CHECK(mir_equal(&mir, &repeated));
        SolMirInstructionId construct = SOL_MIR_NONE;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            if (mir.instructions[instruction].kind == SOL_MIR_INST_CONSTRUCT) {
                construct = instruction;
            }
        }
        CHECK(construct != SOL_MIR_NONE);
        if (construct != SOL_MIR_NONE) {
            SolMirInstruction *item = &mir.instructions[construct];
            const SolIrExpression *source
                = &compilation.ir.expressions[item->source_expression];
            CHECK(item->as.construct.kind == kinds[name]);
            CHECK(item->as.construct.capability_roots.offset
                == source->capability_roots.offset);
            CHECK(item->as.construct.capability_roots.count
                == source->capability_roots.count);
            CHECK(item->as.construct.capability_roots.count == 1);
            SolIrSlice roots = item->as.construct.capability_roots;
            item->as.construct.capability_roots.count = 0;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.construct.capability_roots = roots;
            item->as.construct.operation_roots.count = 1;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            item->as.construct.operation_roots = source->operation_roots;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
        sol_mir_free(&repeated);
    }
    free_compilation(&compilation);
}

static void test_e6_executable_callable_census(void) {
    SolPackage package;
    SolDiagnostics diagnostics;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    SolIr ir;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    sol_hir_module_init(&hir);
    sol_type_table_init(&types);
    sol_effect_table_init(&effects);
    sol_contract_table_init(&contracts);
    sol_ir_init(&ir);
    CHECK(sol_package_load_directory(&package,
        SOL_TEST_SOURCE_DIR "/tests/conformance/e6", &diagnostics,
        error, sizeof(error)));
    SolHirFileScope *scopes = package.file_count == 0 ? NULL
        : malloc(package.file_count * sizeof(*scopes));
    CHECK(package.file_count == 0 || scopes != NULL);
    for (size_t index = 0; index < package.file_count; ++index) {
        scopes[index] = (SolHirFileScope){
            .module_name = package.files[index].module_name,
            .import_start = package.files[index].import_start,
            .import_count = package.files[index].import_count,
            .item_start = package.files[index].item_start,
            .item_count = package.files[index].item_count,
        };
    }
    bool lowered = scopes != NULL
        && sol_hir_lower_scoped(&package.source, &package.syntax, scopes,
            package.file_count, &hir, &diagnostics)
        && sol_type_check(&package.source, &package.syntax, &hir, &types,
            &diagnostics)
        && sol_effect_check(&package.source, &package.syntax, &hir, &types,
            &effects, &diagnostics)
        && sol_contract_lower(&package.source, &package.syntax, &hir, &types,
            &effects, &contracts, &diagnostics)
        && sol_ir_lower_scoped(&package.source, &package.syntax, &hir, &types,
            &effects, &contracts, package.files, package.file_count, &ir,
            &diagnostics);
    CHECK(lowered);
    CHECK(!sol_diagnostics_has_errors(&diagnostics));
    size_t executable = 0;
    size_t non_runtime = 0;
    size_t requirements = 0;
    size_t hosted_members = 0;
    size_t hosted_write = 0;
    size_t hosted_count = 0;
    size_t hosted_get = 0;
    size_t hosted_read = 0;
    if (lowered) {
        for (SolIrCallableId id = 0; id < ir.callable_count; ++id) {
            SolMir mir;
            SolMir repeated;
            SolDiagnostics mir_diagnostics;
            sol_mir_init(&mir);
            sol_mir_init(&repeated);
            sol_diagnostics_init(&mir_diagnostics);
            SolMirLowerOutcome outcome = sol_mir_lower_callable(&ir, id, &mir,
                &mir_diagnostics);
            if (ir.callables[id].body == SOL_IR_NONE) {
                ++non_runtime;
                bool requirement = ir.callables[id].kind
                        == SOL_IR_CALLABLE_TRAIT_REQUIREMENT
                    && strcmp(ir.callables[id].name, "score") == 0;
                bool hosted = ir.callables[id].kind
                        == SOL_IR_CALLABLE_CAPABILITY
                    && (strcmp(ir.callables[id].name, "write") == 0
                        || strcmp(ir.callables[id].name, "count") == 0
                        || strcmp(ir.callables[id].name, "get") == 0
                        || strcmp(ir.callables[id].name, "read") == 0);
                requirements += requirement;
                hosted_members += hosted;
                hosted_write += hosted
                    && strcmp(ir.callables[id].name, "write") == 0;
                hosted_count += hosted
                    && strcmp(ir.callables[id].name, "count") == 0;
                hosted_get += hosted
                    && strcmp(ir.callables[id].name, "get") == 0;
                hosted_read += hosted
                    && strcmp(ir.callables[id].name, "read") == 0;
                CHECK(requirement || hosted);
                CHECK(outcome == SOL_MIR_LOWER_UNSUPPORTED);
                CHECK(mir.callable == SOL_IR_NONE && mir.blocks == NULL);
            } else {
                ++executable;
                CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
                CHECK(sol_mir_lower_callable(&ir, id, &repeated,
                    &mir_diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
                CHECK(sol_mir_validate(&ir, &mir, NULL));
                CHECK(mir_equal(&mir, &repeated));
            }
            sol_diagnostics_free(&mir_diagnostics);
            sol_mir_free(&mir);
            sol_mir_free(&repeated);
        }
    }
    CHECK(executable == 14);
    CHECK(non_runtime == 5);
    CHECK(requirements == 1);
    CHECK(hosted_members == 4);
    CHECK(hosted_write == 1 && hosted_count == 1);
    CHECK(hosted_get == 1 && hosted_read == 1);
    free(scopes);
    sol_ir_free(&ir);
    sol_contract_table_free(&contracts);
    sol_effect_table_free(&effects);
    sol_type_table_free(&types);
    sol_hir_module_free(&hir);
    sol_package_free(&package);
    sol_diagnostics_free(&diagnostics);
}

static void test_refined_failure_cleanup(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_refined_cleanup\n"
        "record Box<T> { value: T }\n"
        "type Positive = refined Int64 where self > 0\n"
        "function make(value: Int64) -> Box<Int64> "
        "{ Box<Int64> { value } }\n"
        "function consume(box: Box<Int64>, value: Positive) -> () {}\n"
        "function checked() -> () { consume(make(1), Positive(2)) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolMir mir;
    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "checked"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    SolMirBlockId check = SOL_MIR_NONE;
    for (size_t block = 0; block < mir.block_count; ++block) {
        if (mir.blocks[block].terminator.kind
            == SOL_MIR_TERM_CHECK_REFINED) check = block;
    }
    CHECK(check != SOL_MIR_NONE);
    SolMirBlockId failure
        = mir.blocks[check].terminator.as.check_refined.failure_edge.block;
    SolMirTemporaryId representation
        = mir.blocks[check].terminator.as.check_refined.representation;
    SolMirTemporaryId outer = SOL_MIR_NONE;
    for (size_t block = 0; block < mir.block_count; ++block) {
        const SolMirTerminator *term = &mir.blocks[block].terminator;
        if (term->kind == SOL_MIR_TERM_INVOKE
            && term->as.invoke.arguments.count == 2) {
            outer = mir.call_arguments[term->as.invoke.arguments.offset]
                .temporary;
        }
    }
    CHECK(outer != SOL_MIR_NONE);
    size_t drop_count = 0;
    SolMirTemporaryId dropped = SOL_MIR_NONE;
    SolMirSlice instructions = mir.blocks[failure].instructions;
    for (size_t index = 0; index < instructions.count; ++index) {
        const SolMirInstruction *instruction
            = &mir.instructions[instructions.offset + index];
        if (instruction->kind == SOL_MIR_INST_TEMPORARY_DROP) {
            ++drop_count;
            dropped = instruction->as.temporary_drop.temporary;
        }
    }
    CHECK(drop_count == 1 && dropped == outer && dropped != representation);
    CHECK(mir.blocks[failure].terminator.kind
        == SOL_MIR_TERM_RESUME_FAILURE);
    sol_mir_free(&mir);
    free_compilation(&compilation);
}

static size_t match_test_instruction(const SolMir *mir, SolMirBlockId block,
    SolMirInstructionKind kind, size_t identity) {
    SolMirSlice slice = mir->blocks[block].instructions;
    for (size_t index = 0; index < slice.count; ++index) {
        const SolMirInstruction *instruction = &mir->instructions[slice.offset + index];
        if (instruction->kind != kind) continue;
        if (kind == SOL_MIR_INST_TEMPORARY_DROP
            && instruction->as.temporary_drop.temporary != identity) continue;
        if ((kind == SOL_MIR_INST_DROP_IF_INITIALIZED
                || kind == SOL_MIR_INST_STORAGE_DEAD)
            && instruction->as.local != identity) continue;
        if (kind == SOL_MIR_INST_SCOPE_EXIT
            && (instruction->as.scope.kind != SOL_MIR_SCOPE_MATCH_ARM
                || instruction->as.scope.source != identity)) continue;
        return index;
    }
    return SIZE_MAX;
}

static size_t match_test_drops(const SolMir *mir, SolMirBlockId block) {
    size_t count = 0;
    SolMirSlice slice = mir->blocks[block].instructions;
    for (size_t index = 0; index < slice.count; ++index) {
        count += mir->instructions[slice.offset + index].kind
            == SOL_MIR_INST_TEMPORARY_DROP;
    }
    return count;
}

static void test_match_miss_temporary_identity(void) {
    Compilation compilation;
    bool compiled = compile(&compilation,
        "module mir_match_miss_temporary\n"
        "enum Choice { yes(value: Int64), no }\n"
        "function consume(text: Text) -> Int64 effects { panic } "
        "{ panic \"failure\" }\n"
        "function combine(text: Text, value: Int64) -> Int64 { value }\n"
        "function select(value: Choice, gate: Bool) -> Int64 effects { panic } { "
        "return combine(\"outer\", match value { "
        "yes(number) if gate => consume(\"arm\") + number "
        "_ => 0 }) }\n");
    if (!compiled) sol_diagnostics_render_human(stderr, &compilation.source,
        &compilation.diagnostics);
    CHECK(compiled);
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    if (compiled && !sol_diagnostics_has_errors(&compilation.diagnostics)) {
        SolMir callee;
        sol_mir_init(&callee);
        SolMirLowerOutcome callee_outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, "consume"), &callee,
            &compilation.diagnostics);
        CHECK(callee_outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (callee_outcome == SOL_MIR_LOWER_SUCCEEDED) {
            CHECK(sol_mir_validate(&compilation.ir, &callee, NULL));
            bool has_panic = false;
            for (size_t block = 0; block < callee.block_count; ++block) {
                has_panic = has_panic
                    || callee.blocks[block].terminator.kind == SOL_MIR_TERM_PANIC;
            }
            CHECK(has_panic);
        }
        sol_mir_free(&callee);
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, "select"), &mir,
            &compilation.diagnostics);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_diagnostics_render_human(stderr, &compilation.source,
                &compilation.diagnostics);
        }
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome == SOL_MIR_LOWER_SUCCEEDED) {
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            CHECK(sol_mir_render(stdout, &compilation.ir, &mir));
            /* IDs are the actual producer identities for this source: the
               surrounding call's prefix, scrutinee, arm argument and result. */
            CHECK(mir.temporary_count == 4 && mir.block_count == 12);
            if (mir.block_count == 12) {
                CHECK(mir.blocks[0].instructions.count >= 9
                    && mir.blocks[2].instructions.count >= 1);
            }
            if (mir.temporary_count == 4 && mir.block_count == 12
                && mir.blocks[0].instructions.count >= 9
                && mir.blocks[2].instructions.count >= 1) {
                CHECK(compilation.ir.types[mir.temporaries[0].type].kind
                        == SOL_IR_TYPE_TEXT
                    && compilation.ir.types[mir.temporaries[1].type].kind
                        == SOL_IR_TYPE_NOMINAL
                    && compilation.ir.types[mir.temporaries[2].type].kind
                        == SOL_IR_TYPE_TEXT
                    && compilation.ir.types[mir.temporaries[3].type].kind
                        == SOL_IR_TYPE_INT64);
                const SolMirInstruction *first
                    = &mir.instructions[mir.blocks[0].instructions.offset + 8];
                const SolMirInstruction *fallback
                    = &mir.instructions[mir.blocks[2].instructions.offset];
                const SolMirInstruction *prefix_init
                    = &mir.instructions[mir.blocks[0].instructions.offset + 5];
                const SolMirInstruction *scrutinee_init
                    = &mir.instructions[mir.blocks[0].instructions.offset + 7];
                CHECK(prefix_init->kind == SOL_MIR_INST_TEMPORARY_INIT
                    && prefix_init->as.temporary_init.temporary == 0
                    && scrutinee_init->kind == SOL_MIR_INST_TEMPORARY_INIT
                    && scrutinee_init->as.temporary_init.temporary == 1);
                CHECK(first->kind == SOL_MIR_INST_PATTERN_TEST
                    && first->as.pattern.scrutinee == 1
                    && first->as.pattern.arm_ordinal == 0);
                CHECK(fallback->kind == SOL_MIR_INST_PATTERN_TEST
                    && fallback->as.pattern.scrutinee == 1
                    && fallback->as.pattern.arm_ordinal == 1
                    && fallback->as.pattern.match_expression
                        == first->as.pattern.match_expression);
                CHECK(mir.blocks[0].terminator.kind == SOL_MIR_TERM_BRANCH
                    && mir.blocks[0].terminator.as.branch.true_edge.block == 1
                    && mir.blocks[0].terminator.as.branch.false_edge.block == 2);
                CHECK(mir.blocks[1].terminator.kind == SOL_MIR_TERM_BRANCH
                    && mir.blocks[1].terminator.as.branch.true_edge.block == 3
                    && mir.blocks[1].terminator.as.branch.false_edge.block == 4);
                SolMirValueId condition = mir.blocks[1].terminator.as.branch.condition;
                CHECK(condition < mir.value_count);
                if (condition < mir.value_count
                    && mir.values[condition].kind == SOL_MIR_VALUE_INSTRUCTION) {
                    const SolMirInstruction *guard
                        = &mir.instructions[mir.values[condition].definition];
                    CHECK(guard->kind == SOL_MIR_INST_LOAD_COPY
                        && guard->as.place.local == local(&compilation.ir,
                            compilation.ir.callables[mir.callable].owner, "gate")
                        && compilation.ir.types[guard->type].kind
                            == SOL_IR_TYPE_BOOL);
                } else {
                    CHECK(false);
                }
                CHECK(mir.blocks[4].terminator.kind == SOL_MIR_TERM_GOTO
                    && mir.blocks[4].terminator.as.go_to.block == 2
                    && match_test_drops(&mir, 4) == 0);
                SolIrLocalId binding = local(&compilation.ir,
                    compilation.ir.callables[mir.callable].owner, "number");
                size_t guard_drop = match_test_instruction(&mir, 4,
                    SOL_MIR_INST_DROP_IF_INITIALIZED, binding);
                size_t guard_dead = match_test_instruction(&mir, 4,
                    SOL_MIR_INST_STORAGE_DEAD, binding);
                size_t guard_exit = match_test_instruction(&mir, 4,
                    SOL_MIR_INST_SCOPE_EXIT, first->as.pattern.arm);
                CHECK(binding != SOL_IR_NONE && guard_drop < guard_dead
                    && guard_dead < guard_exit && guard_exit != SIZE_MAX);
                CHECK(match_test_drops(&mir, 3) == 1
                    && match_test_instruction(&mir, 3,
                        SOL_MIR_INST_TEMPORARY_DROP, 1) == 0);
                if (mir.blocks[3].instructions.count == 3) {
                    const SolMirInstruction *selected_drop
                        = &mir.instructions[mir.blocks[3].instructions.offset];
                    const SolMirInstruction *argument_init
                        = &mir.instructions[mir.blocks[3].instructions.offset + 2];
                    CHECK(selected_drop->kind == SOL_MIR_INST_TEMPORARY_DROP
                        && selected_drop->as.temporary_drop.preserve_depth == 1
                        && argument_init->kind == SOL_MIR_INST_TEMPORARY_INIT
                        && argument_init->as.temporary_init.temporary == 2);
                } else {
                    CHECK(false);
                }
                const SolMirTerminator *invoke = &mir.blocks[3].terminator;
                CHECK(invoke->kind == SOL_MIR_TERM_INVOKE);
                if (invoke->kind == SOL_MIR_TERM_INVOKE) {
                    CHECK(invoke->as.invoke.callable
                        == callable(&compilation.ir, "consume")
                        && invoke->as.invoke.effects.count != 0
                        && invoke->as.invoke.arguments.count == 1
                        && invoke->as.invoke.normal_edge.block == 6
                        && invoke->as.invoke.failure_edge.block == 5);
                    if (invoke->as.invoke.arguments.count == 1) {
                        const SolMirCallArgument *argument = &mir.call_arguments[
                            invoke->as.invoke.arguments.offset];
                        CHECK(argument->access == SOL_ACCESS_OWNED
                            && argument->temporary == 2
                            && argument->temporary != first->as.pattern.scrutinee);
                    }
                }
                size_t failure_prefix = match_test_instruction(&mir, 5,
                    SOL_MIR_INST_TEMPORARY_DROP, 0);
                size_t failure_binding = match_test_instruction(&mir, 5,
                    SOL_MIR_INST_DROP_IF_INITIALIZED, binding);
                size_t failure_exit = match_test_instruction(&mir, 5,
                    SOL_MIR_INST_SCOPE_EXIT, first->as.pattern.arm);
                CHECK(match_test_drops(&mir, 5) == 1
                    && failure_prefix < failure_binding
                    && failure_binding < failure_exit && failure_exit != SIZE_MAX
                    && mir.blocks[5].terminator.kind == SOL_MIR_TERM_RESUME_FAILURE);
                CHECK(match_test_drops(&mir, 6) == 0
                    && match_test_instruction(&mir, 6,
                        SOL_MIR_INST_SCOPE_EXIT, first->as.pattern.arm) != SIZE_MAX
                    && mir.blocks[6].terminator.kind == SOL_MIR_TERM_GOTO
                    && mir.blocks[6].terminator.as.go_to.block == 7);
                CHECK(mir.blocks[2].terminator.kind == SOL_MIR_TERM_BRANCH
                    && mir.blocks[2].terminator.as.branch.true_edge.block == 8
                    && mir.blocks[2].terminator.as.branch.false_edge.block == 9);
                CHECK(match_test_drops(&mir, 8) == 1
                    && match_test_instruction(&mir, 8,
                        SOL_MIR_INST_TEMPORARY_DROP, 1) != SIZE_MAX
                    && match_test_instruction(&mir, 8,
                        SOL_MIR_INST_SCOPE_EXIT, fallback->as.pattern.arm) != SIZE_MAX
                    && mir.blocks[8].terminator.kind == SOL_MIR_TERM_GOTO
                    && mir.blocks[8].terminator.as.go_to.block == 7);
                CHECK(match_test_drops(&mir, 9) == 2
                    && match_test_instruction(&mir, 9,
                        SOL_MIR_INST_TEMPORARY_DROP, 0) == 0
                    && match_test_instruction(&mir, 9,
                        SOL_MIR_INST_TEMPORARY_DROP, 1) == 1
                    && mir.blocks[9].terminator.kind == SOL_MIR_TERM_MATCH_FAILURE
                    && mir.blocks[9].terminator.as.match_failure
                        == first->as.pattern.match_expression);
                const SolMirTerminator *outer = &mir.blocks[7].terminator;
                CHECK(outer->kind == SOL_MIR_TERM_INVOKE);
                if (outer->kind == SOL_MIR_TERM_INVOKE
                    && outer->as.invoke.arguments.count == 2) {
                    CHECK(outer->as.invoke.callable
                            == callable(&compilation.ir, "combine")
                        && mir.call_arguments[outer->as.invoke.arguments.offset]
                            .temporary == 0
                        && mir.call_arguments[outer->as.invoke.arguments.offset + 1]
                            .temporary == 3);
                } else {
                    CHECK(false);
                }
            }
        }
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_recursive_match_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_recursive_match\n"
        "record Packet { data: (Int64, Bool) }\n"
        "function select(value: Packet, gate: Bool) -> Int64 { "
        "return match value { "
        "Packet { data = (number, true) } if gate => number "
        "_ => 0 } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolMir mir;
    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "select"), &mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    SolMirInstructionId pattern_value = SOL_MIR_NONE;
    bool saw_binding_drop = false;
    bool saw_match_failure = false;
    for (size_t instruction = 0; instruction < mir.instruction_count;
        ++instruction) {
        if (mir.instructions[instruction].kind == SOL_MIR_INST_PATTERN_VALUE) {
            pattern_value = instruction;
        }
        saw_binding_drop = saw_binding_drop
            || mir.instructions[instruction].kind
                == SOL_MIR_INST_DROP_IF_INITIALIZED;
    }
    for (size_t block = 0; block < mir.block_count; ++block) {
        saw_match_failure = saw_match_failure
            || mir.blocks[block].terminator.kind
                == SOL_MIR_TERM_MATCH_FAILURE;
    }
    CHECK(pattern_value != SOL_MIR_NONE);
    CHECK(saw_binding_drop && saw_match_failure);
    SolIrArmId arm = mir.instructions[pattern_value].as.pattern.arm;
    mir.instructions[pattern_value].as.pattern.arm = SOL_IR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
    mir.instructions[pattern_value].as.pattern.arm = arm;
    CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    sol_mir_free(&mir);
    free_compilation(&compilation);
}

static void test_propagation_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_propagation\n"
        "record Box<T> { value: T }\n"
        "function make(value: Int64) -> Box<Int64> "
        "{ Box<Int64> { value } }\n"
        "function consume(box: Box<Int64>, value: Int64) -> () {}\n"
        "function staged(value: Option<Int64>) -> Option<()> { "
        "consume(make(1), value?) return some(()) }\n"
        "function result(value: Result<Int64, Text>) -> Result<Bool, Text> { "
        "return ok(value? > 0) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"staged", "result"};
    for (size_t name = 0; name < 2; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        SolMirBlockId propagation = SOL_MIR_NONE;
        for (size_t block = 0; block < mir.block_count; ++block) {
            if (mir.blocks[block].terminator.kind
                == SOL_MIR_TERM_PROPAGATE) propagation = block;
        }
        CHECK(propagation != SOL_MIR_NONE);
        SolMirTerminator *term = &mir.blocks[propagation].terminator;
        CHECK(term->as.propagate.value_edge.arguments.count == 1);
        CHECK(term->as.propagate.residual_edge.arguments.count == 1);
        CHECK(mir.values[term->as.propagate.residual_result].type
            == compilation.ir.callables[mir.callable].result);
        CHECK(mir.blocks[term->as.propagate.residual_edge.block]
            .terminator.kind == SOL_MIR_TERM_RETURN);
        if (name == 0) {
            bool saw_outer_drop = false;
            SolMirSlice instructions
                = mir.blocks[term->as.propagate.residual_edge.block].instructions;
            for (size_t index = 0; index < instructions.count; ++index) {
                saw_outer_drop = saw_outer_drop
                    || mir.instructions[instructions.offset + index].kind
                        == SOL_MIR_INST_TEMPORARY_DROP;
            }
            CHECK(saw_outer_drop);
        }
        SolMirTemporaryId operand = term->as.propagate.operand;
        term->as.propagate.operand = SOL_MIR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        term->as.propagate.operand = operand;
        SolMirValueId residual_argument = mir.edge_values[
            term->as.propagate.residual_edge.arguments.offset];
        mir.edge_values[term->as.propagate.residual_edge.arguments.offset]
            = term->as.propagate.value_result;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        mir.edge_values[term->as.propagate.residual_edge.arguments.offset]
            = residual_argument;
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_projected_place_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_projected_places\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "record Nested { pair: (Pair, Int64) }\n"
        "record Box<T> { value: T }\n"
        "record Holder { left: Box<Int64>, right: Box<Int64> }\n"
        "function set(value: inout Int64) -> () { value = 7 }\n"
        "function inspect(value: borrow Int64) -> Int64 { return value }\n"
        "function set_both(left: inout Int64, right: inout Int64) -> () { "
        "left = 8 right = 9 }\n"
        "function read(value: Nested) -> Int64 { "
        "return value.pair.0.left + value.pair.1 }\n"
        "function replace() -> Int64 { var pair = Pair { left = 1, right = 2 } "
        "pair.left = 3 return pair.left }\n"
        "function shared() -> Int64 { let pair = Pair { left = 1, right = 2 } "
        "return inspect(pair.left) }\n"
        "function writeback() -> Int64 { "
        "var pair = Pair { left = 1, right = 2 } "
        "set_both(pair.left, pair.right) return pair.left + pair.right }\n"
        "function moved(value: Holder) -> Box<Int64> { return value.left }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"read", "replace", "shared", "writeback"};
    for (size_t name = 0; name < 4; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        bool projected_load = false;
        bool projected_drop = false;
        SolMirInstructionId load = SOL_MIR_NONE;
        SolMirInstructionId projected_store = SOL_MIR_NONE;
        SolMirValueId alternate = SOL_MIR_NONE;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            const SolMirInstruction *item = &mir.instructions[instruction];
            if (item->kind == SOL_MIR_INST_LOAD_COPY
                && item->as.place.source_place < compilation.ir.place_count
                && compilation.ir.places[item->as.place.source_place]
                    .projections.count != 0) {
                projected_load = true;
                load = instruction;
            }
            projected_drop = projected_drop
                || item->kind == SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED;
            if (item->kind == SOL_MIR_INST_STORE
                && item->as.store.place.source_place != SOL_IR_NONE) {
                projected_store = instruction;
            }
            if (item->kind == SOL_MIR_INST_CONST_INT64
                && alternate == SOL_MIR_NONE) alternate = item->result;
        }
        if (name != 2) CHECK(projected_load);
        if (name == 1) CHECK(projected_drop);
        if (name == 1 && projected_store != SOL_MIR_NONE
            && alternate != SOL_MIR_NONE) {
            SolMirValueId stored
                = mir.instructions[projected_store].as.store.value;
            CHECK(alternate != stored);
            mir.instructions[projected_store].as.store.value = alternate;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[projected_store].as.store.value = stored;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        bool saw_projected_shared = false;
        SolMirTerminator *exclusive = NULL;
        for (size_t block = 0; block < mir.block_count; ++block) {
            SolMirTerminator *term = &mir.blocks[block].terminator;
            if (term->kind != SOL_MIR_TERM_INVOKE) continue;
            SolMirSlice arguments = term->as.invoke.arguments;
            if (arguments.count == 2) exclusive = term;
            for (size_t index = 0; index < arguments.count; ++index) {
                const SolMirCallArgument *argument
                    = &mir.call_arguments[arguments.offset + index];
                saw_projected_shared = saw_projected_shared
                    || (argument->access == SOL_ACCESS_SHARED
                        && compilation.ir.places[argument->place]
                            .projections.count != 0);
            }
        }
        if (name == 2) CHECK(saw_projected_shared);
        if (name == 3) {
            CHECK(exclusive != NULL);
            SolMirSlice arguments = exclusive->as.invoke.arguments;
            SolIrPlaceId second = mir.call_arguments[arguments.offset + 1].place;
            CHECK(mir.call_arguments[arguments.offset].place != second);
            mir.call_arguments[arguments.offset + 1].place
                = mir.call_arguments[arguments.offset].place;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.call_arguments[arguments.offset + 1].place = second;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        if (load != SOL_MIR_NONE) {
            SolIrPlaceId place = mir.instructions[load].as.place.source_place;
            mir.instructions[load].as.place.source_place = SOL_IR_NONE;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[load].as.place.source_place = place;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
    }
    SolMir moved;
    sol_mir_init(&moved);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "moved"), &moved,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_validate(&compilation.ir, &moved, NULL));
    sol_mir_free(&moved);
    free_compilation(&compilation);
}

static void test_partial_move_path_state(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_partial_moves\n"
        "record Box<T> { value: T }\n"
        "record Pair { left: Box<Int64>, right: Box<Int64> }\n"
        "function inspect(value: borrow Box<Int64>) -> Int64 { "
        "return value.value }\n"
        "function sibling(value: Pair) -> Box<Int64> { "
        "let moved = value.left return value.right }\n"
        "function reinitialize(value: Pair) -> Pair { var work = value "
        "let moved = work.left work.left = moved return work }\n"
        "function branch(flag: Bool, value: Pair) -> Box<Int64> { "
        "if flag { let moved = value.left } else { () } return value.right }\n"
        "function borrow_sibling(value: Pair) -> Int64 { "
        "let moved = value.left return inspect(value.right) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {
        "sibling", "reinitialize", "branch", "borrow_sibling",
    };
    for (size_t name = 0; name < 4; ++name) {
        SolMir mir;
        SolMir repeated;
        sol_mir_init(&mir);
        sol_mir_init(&repeated);
        SolIrCallableId id = callable(&compilation.ir, names[name]);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        CHECK(mir_equal(&mir, &repeated));
        bool projected_move = false;
        bool whole_cleanup = false;
        bool projected_restore = false;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            const SolMirInstruction *item = &mir.instructions[instruction];
            projected_move = projected_move
                || (item->kind == SOL_MIR_INST_LOAD_MOVE
                    && compilation.ir.places[item->as.place.source_place]
                        .projections.count != 0);
            whole_cleanup = whole_cleanup
                || item->kind == SOL_MIR_INST_DROP_IF_INITIALIZED;
            projected_restore = projected_restore
                || item->kind == SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED;
        }
        CHECK(projected_move && whole_cleanup);
        if (name == 1) CHECK(projected_restore);
        if (name == 2) {
            SolMirBlockId move_block = SOL_MIR_NONE;
            for (size_t block = 0; block < mir.block_count; ++block) {
                SolMirSlice instructions = mir.blocks[block].instructions;
                for (size_t index = 0; index < instructions.count; ++index) {
                    const SolMirInstruction *item
                        = &mir.instructions[instructions.offset + index];
                    if (item->kind == SOL_MIR_INST_LOAD_MOVE
                        && compilation.ir.places[item->as.place.source_place]
                            .projections.count != 0
                        && mir.blocks[block].terminator.kind
                            == SOL_MIR_TERM_GOTO) move_block = block;
                }
            }
            CHECK(move_block != SOL_MIR_NONE);
            SolMirBlockId target
                = mir.blocks[move_block].terminator.as.go_to.block;
            mir.blocks[move_block].terminator.as.go_to.block = move_block;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.blocks[move_block].terminator.as.go_to.block = target;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
        sol_mir_free(&repeated);
    }
    free_compilation(&compilation);
}

static void test_callback_invoke_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_callbacks\n"
        "function apply(callback: function(Int64) -> Int64 effects { pure }, "
        "value: Int64) -> Int64 effects { pure } { return callback(value) }\n"
        "function borrow_apply(callback: function(borrow Int64) -> Int64 "
        "effects { pure }, value: Int64) -> Int64 effects { pure } { "
        "return callback(value) }\n"
        "function crash() -> Int64 effects { panic } { panic \"boom\" }\n"
        "function apply_failure(callback: function(Int64) -> Int64 "
        "effects { pure }) -> Int64 effects { panic } { "
        "return callback(crash()) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"apply", "borrow_apply", "apply_failure"};
    for (size_t name = 0; name < 3; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        SolMirBlockId invoke = SOL_MIR_NONE;
        for (size_t block = 0; block < mir.block_count; ++block) {
            if (mir.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE
                && mir.blocks[block].terminator.as.invoke.kind
                    == SOL_IR_CALL_CALLBACK) invoke = block;
        }
        CHECK(invoke != SOL_MIR_NONE);
        SolMirTerminator *term = &mir.blocks[invoke].terminator;
        CHECK(term->as.invoke.callable == SOL_IR_NONE);
        CHECK(term->as.invoke.callee < mir.temporary_count);
        if (name == 1) {
            CHECK(mir.call_arguments[term->as.invoke.arguments.offset].access
                == SOL_ACCESS_SHARED);
        }
        if (name == 2) {
            bool dropped_callee = false;
            for (size_t instruction = 0; instruction < mir.instruction_count;
                ++instruction) {
                dropped_callee = dropped_callee
                    || (mir.instructions[instruction].kind
                            == SOL_MIR_INST_TEMPORARY_DROP
                        && mir.instructions[instruction].as.temporary_drop
                            .temporary == term->as.invoke.callee);
            }
            CHECK(dropped_callee);
        }
        SolMirTemporaryId callee = term->as.invoke.callee;
        SolMirValueId parameter = mir.parameter_values[
            mir.blocks[term->as.invoke.normal_edge.block].parameters.offset];
        SolIrExpressionId parameter_source
            = mir.values[parameter].source_expression;
        mir.values[parameter].source_expression = SOL_IR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        mir.values[parameter].source_expression = parameter_source;
        term->as.invoke.callee = SOL_MIR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        term->as.invoke.callee = callee;
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        if (name == 2) {
            for (size_t block = 0; block < mir.block_count; ++block) {
                SolMirTerminator *direct = &mir.blocks[block].terminator;
                if (direct->kind != SOL_MIR_TERM_INVOKE
                    || direct->as.invoke.kind != SOL_IR_CALL_FUNCTION) {
                    continue;
                }
                direct->as.invoke.callee = 0;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                direct->as.invoke.callee = SOL_MIR_NONE;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_concrete_method_invoke_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_methods\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "trait Sum { function sum(self: Self, extra: Int64) -> Int64 "
        "effects { pure } }\n"
        "implementation Sum for Pair { function sum(self: Self, extra: Int64) "
        "-> Int64 effects { pure } { return self.left + self.right + extra } }\n"
        "trait Read { function read(self: borrow Self) -> Int64 "
        "effects { pure } }\n"
        "implementation Read for Int64 { function read(self: borrow Self) "
        "-> Int64 effects { pure } { return self } }\n"
        "trait Set { function set(self: inout Self) -> () effects { pure } }\n"
        "implementation Set for Int64 { function set(self: inout Self) -> () "
        "effects { pure } { self = 7 } }\n"
        "trait Update { function update(self: inout Self, other: borrow Int64) "
        "-> () effects { pure } }\n"
        "implementation Update for Int64 { function update(self: inout Self, "
        "other: borrow Int64) -> () effects { pure } { self = other } }\n"
        "trait Fail { function fail(self: inout Self) -> () "
        "effects { panic } }\n"
        "implementation Fail for Int64 { function fail(self: inout Self) -> () "
        "effects { panic } { panic \"fail\" } }\n"
        "function owned(value: Pair) -> Int64 effects { pure } { "
        "return value.sum(3) }\n"
        "function shared(value: Pair) -> Int64 effects { pure } { "
        "return value.left.read() }\n"
        "function exclusive() -> Int64 effects { pure } { "
        "var value = Pair { left = 1, right = 2 } value.left.set() "
        "return value.left }\n"
        "function disjoint() -> Int64 effects { pure } { "
        "var value = Pair { left = 1, right = 2 } "
        "value.left.update(value.right) return value.left }\n"
        "function failure() -> () effects { panic } { "
        "var value = Pair { left = 1, right = 2 } value.left.fail() }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {
        "owned", "shared", "exclusive", "disjoint", "failure",
    };
    for (size_t name = 0; name < 5; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        SolMirTerminator *invoke = NULL;
        for (size_t block = 0; block < mir.block_count; ++block) {
            if (mir.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE
                && mir.blocks[block].terminator.as.invoke.kind
                    == SOL_IR_CALL_METHOD) {
                invoke = &mir.blocks[block].terminator;
            }
        }
        CHECK(invoke != NULL);
        CHECK(invoke->as.invoke.callable < compilation.ir.callable_count);
        CHECK(compilation.ir.callables[invoke->as.invoke.callable].kind
            == SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION);
        CHECK(invoke->as.invoke.receiver.access == (name == 0
            ? SOL_ACCESS_OWNED : name == 1
            ? SOL_ACCESS_SHARED : SOL_ACCESS_EXCLUSIVE));
        if (name == 0) {
            CHECK(invoke->as.invoke.receiver.temporary < mir.temporary_count);
            SolMirInstructionId receiver_init = SOL_MIR_NONE;
            SolMirInstructionId argument_init = SOL_MIR_NONE;
            for (size_t instruction = 0; instruction < mir.instruction_count;
                ++instruction) {
                if (mir.instructions[instruction].kind
                    != SOL_MIR_INST_TEMPORARY_INIT) continue;
                if (mir.instructions[instruction].as.temporary_init.temporary
                    == invoke->as.invoke.receiver.temporary) {
                    receiver_init = instruction;
                } else {
                    argument_init = instruction;
                }
            }
            CHECK(receiver_init < argument_init);
        } else {
            CHECK(invoke->as.invoke.receiver.place < compilation.ir.place_count);
        }
        SolIrCallableId implementation = invoke->as.invoke.callable;
        SolIrExpressionId call_source = invoke->as.invoke.source_expression;
        invoke->as.invoke.callable
            = compilation.ir.expressions[call_source].as.call.callable;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        invoke->as.invoke.callable = implementation;
        SolIrExpressionId receiver
            = invoke->as.invoke.receiver.source_expression;
        invoke->as.invoke.receiver.source_expression = SOL_IR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        invoke->as.invoke.receiver.source_expression = receiver;
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        if (name == 3) {
            SolMirCallArgument *argument = &mir.call_arguments[
                invoke->as.invoke.arguments.offset];
            SolIrPlaceId place = argument->place;
            argument->place = invoke->as.invoke.receiver.place;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            argument->place = place;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        if (name == 4) {
            SolMirBlockId failure = invoke->as.invoke.failure_edge.block;
            bool wrote_back = false;
            SolMirSlice instructions = mir.blocks[failure].instructions;
            for (size_t index = 0; index < instructions.count; ++index) {
                SolMirInstructionKind kind
                    = mir.instructions[instructions.offset + index].kind;
                wrote_back = wrote_back || kind == SOL_MIR_INST_STORE
                    || kind == SOL_MIR_INST_DROP_PLACE_IF_INITIALIZED;
            }
            CHECK(!wrote_back);
            CHECK(mir.blocks[failure].terminator.kind
                == SOL_MIR_TERM_RESUME_FAILURE);
        }
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_capability_invoke_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_capability_calls\n"
        "capability Clock { function read(value: Int64) -> Int64 "
        "effects { clock.read<Self> } }\n"
        "capability Derived derives_from source: capability Clock { "
        "function read(value: Int64) -> Int64 effects { clock.read<Self> } { "
        "return source.read(value) } }\n"
        "capability Reader { function copy(other: capability Reader) -> Int64 "
        "effects { reader.read<other> } }\n"
        "function call(clock: capability Clock) -> Int64 { "
        "return clock.read(3) }\n"
        "function derived(clock: capability Derived) -> Int64 { "
        "return clock.read(4) }\n"
        "function call_two(first: capability Clock, second: capability Clock) "
        "-> Int64 { return first.read(5) }\n"
        "function dependent(first: capability Reader, second: capability Reader) "
        "-> Int64 { return first.copy(second) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"call", "derived", "call_two"};
    for (size_t name = 0; name < 3; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        SolMirTerminator *invoke = NULL;
        for (size_t block = 0; block < mir.block_count; ++block) {
            if (mir.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE
                && mir.blocks[block].terminator.as.invoke.kind
                    == SOL_IR_CALL_CAPABILITY) {
                invoke = &mir.blocks[block].terminator;
            }
        }
        CHECK(invoke != NULL);
        CHECK(invoke->as.invoke.callable < compilation.ir.callable_count);
        CHECK(compilation.ir.callables[invoke->as.invoke.callable].kind
            == SOL_IR_CALLABLE_CAPABILITY);
        CHECK(invoke->as.invoke.callee == SOL_MIR_NONE);
        CHECK(invoke->as.invoke.receiver.access == SOL_ACCESS_SHARED);
        CHECK(invoke->as.invoke.receiver.place < compilation.ir.place_count);
        SolIrCallableId operation = invoke->as.invoke.callable;
        invoke->as.invoke.callable = SOL_IR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        invoke->as.invoke.callable = operation;
        SolIrPlaceId receiver = invoke->as.invoke.receiver.place;
        invoke->as.invoke.receiver.place = SOL_IR_NONE;
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        invoke->as.invoke.receiver.place = receiver;
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        if (name == 2) {
            SolIrExpression *source = &compilation.ir.expressions[
                invoke->as.invoke.source_expression];
            CHECK(source->as.call.effects.count == 1);
            SolIrEffect *effect
                = &compilation.ir.effects[source->as.call.effects.offset];
            SolIrLocalId authority = effect->authority;
            SolIrDefinitionId owner
                = compilation.ir.callables[mir.callable].owner;
            effect->authority = local(&compilation.ir, owner, "second");
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            effect->authority = authority;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
    }
    SolMir dependent;
    sol_mir_init(&dependent);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "dependent"), &dependent,
        &compilation.diagnostics) == SOL_MIR_LOWER_UNSUPPORTED);
    CHECK(dependent.callable == SOL_IR_NONE && dependent.blocks == NULL);
    sol_mir_free(&dependent);
    free_compilation(&compilation);
}

static void test_handler_lowering(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_handlers\n"
        "capability Source { function read() -> Int64 "
        "effects { service.read<Self> } }\n"
        "capability Provider { function read() -> Int64 effects { pure } }\n"
        "function normal(source: capability Source, provider: capability Provider) "
        "-> Int64 { handle service.read<source> with provider { source.read() } }\n"
        "function nested(source: capability Source, provider: capability Provider) "
        "-> Int64 { handle service.read<source> with provider { "
        "handle service.read<source> with provider { source.read() } } }\n"
        "function early(source: capability Source, provider: capability Provider) "
        "-> Int64 { handle service.read<source> with provider { return 3 } }\n"
        "function failing(source: capability Source, provider: capability Provider) "
        "-> Int64 effects { panic } { handle service.read<source> with provider { "
        "panic \"failure\" } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"normal", "nested", "early", "failing"};
    for (size_t name = 0; name < 4; ++name) {
        SolMir mir;
        sol_mir_init(&mir);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            callable(&compilation.ir, names[name]), &mir,
            &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        if (outcome != SOL_MIR_LOWER_SUCCEEDED) {
            fprintf(stderr, "handler lowering failed for %s: %s\n", names[name],
                compilation.diagnostics.count == 0 ? "no diagnostic"
                : compilation.diagnostics.items[
                    compilation.diagnostics.count - 1].message);
            sol_mir_free(&mir);
            continue;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        size_t enters = 0;
        size_t exits = 0;
        size_t scope_enters = 0;
        SolMirInstructionId first_enter = SOL_MIR_NONE;
        SolMirInstructionId second_enter = SOL_MIR_NONE;
        SolMirInstructionId first_exit = SOL_MIR_NONE;
        for (size_t id = 0; id < mir.instruction_count; ++id) {
            const SolMirInstruction *instruction = &mir.instructions[id];
            if (instruction->kind == SOL_MIR_INST_HANDLER_ENTER) {
                if (first_enter == SOL_MIR_NONE) first_enter = id;
                else if (second_enter == SOL_MIR_NONE) second_enter = id;
                ++enters;
                CHECK(instruction->source_expression
                    < compilation.ir.expression_count);
                CHECK(compilation.ir.expressions[
                    instruction->source_expression].kind == SOL_IR_EXPR_HANDLE);
            } else if (instruction->kind == SOL_MIR_INST_HANDLER_EXIT) {
                if (first_exit == SOL_MIR_NONE) first_exit = id;
                ++exits;
                CHECK(id != 0 && mir.instructions[id - 1].kind
                    == SOL_MIR_INST_SCOPE_EXIT
                    && mir.instructions[id - 1].as.scope.kind
                        == SOL_MIR_SCOPE_HANDLER
                    && mir.instructions[id - 1].as.scope.source
                        == instruction->source_expression);
            } else if (instruction->kind == SOL_MIR_INST_SCOPE_ENTER
                && instruction->as.scope.kind == SOL_MIR_SCOPE_HANDLER) {
                ++scope_enters;
            }
        }
        CHECK(enters == (name == 1 ? 2u : 1u));
        CHECK(scope_enters == enters);
        CHECK(exits >= enters);
        CHECK(first_enter != SOL_MIR_NONE && first_exit != SOL_MIR_NONE);
        if (name == 0) {
            bool intercepted = false;
            SolIrExpressionId handler_id
                = mir.instructions[first_enter].source_expression;
            const SolIrExpression *handler
                = &compilation.ir.expressions[handler_id];
            for (size_t block = 0; block < mir.block_count; ++block) {
                const SolMirTerminator *term = &mir.blocks[block].terminator;
                if (term->kind != SOL_MIR_TERM_INVOKE) continue;
                intercepted = term->as.invoke.callable
                        == handler->as.handler.source
                    && compilation.ir.places[term->as.invoke.receiver.place]
                        .local == handler->as.handler.root;
            }
            CHECK(intercepted);
            SolIrExpressionId source
                = mir.instructions[first_enter].source_expression;
            mir.instructions[first_enter].source_expression
                = handler->as.handler.body;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[first_enter].source_expression = source;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            SolSpan span = mir.instructions[first_enter].span;
            mir.instructions[first_enter].span
                = compilation.ir.callables[mir.callable].span;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[first_enter].span = span;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[first_exit].kind = SOL_MIR_INST_HANDLER_ENTER;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[first_exit].kind = SOL_MIR_INST_HANDLER_EXIT;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        } else if (name == 1) {
            CHECK(second_enter != SOL_MIR_NONE);
            SolIrExpressionId outer
                = mir.instructions[first_enter].source_expression;
            SolIrExpressionId inner
                = mir.instructions[second_enter].source_expression;
            SolSpan outer_span = mir.instructions[first_enter].span;
            mir.instructions[first_enter].source_expression
                = mir.instructions[second_enter].source_expression;
            mir.instructions[first_enter].span
                = mir.instructions[second_enter].span;
            mir.instructions[second_enter].source_expression = outer;
            mir.instructions[second_enter].span = outer_span;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[first_enter].source_expression = outer;
            mir.instructions[first_enter].span = outer_span;
            mir.instructions[second_enter].source_expression = inner;
            mir.instructions[second_enter].span
                = compilation.ir.expressions[inner].span;
            SolMirInstructionId outer_scope_enter = SOL_MIR_NONE;
            SolMirInstructionId outer_scope_exit = SOL_MIR_NONE;
            for (size_t id = 0; id < mir.instruction_count; ++id) {
                const SolMirInstruction *instruction = &mir.instructions[id];
                if ((instruction->kind != SOL_MIR_INST_SCOPE_ENTER
                        && instruction->kind != SOL_MIR_INST_SCOPE_EXIT)
                    || instruction->as.scope.kind != SOL_MIR_SCOPE_HANDLER
                    || instruction->as.scope.source != outer) continue;
                if (instruction->kind == SOL_MIR_INST_SCOPE_ENTER)
                    outer_scope_enter = id;
                if (instruction->kind == SOL_MIR_INST_SCOPE_EXIT)
                    outer_scope_exit = id;
            }
            CHECK(outer_scope_enter != SOL_MIR_NONE
                && outer_scope_exit != SOL_MIR_NONE);
            if (outer_scope_enter != SOL_MIR_NONE
                && outer_scope_exit != SOL_MIR_NONE) {
                mir.instructions[outer_scope_enter].as.scope.source = inner;
                mir.instructions[outer_scope_exit].as.scope.source = inner;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_owned_temporary_cleanup(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_temporaries\n"
        "record Box<T> { value: T }\n"
        "record Pair { left: Box<Int64>, right: Box<Int64> }\n"
        "function make(value: Int64) -> Box<Int64> { Box<Int64> { value } }\n"
        "function consume(first: Box<Int64>, second: Int64) -> () {}\n"
        "function consume_three(first: Box<Int64>, second: Box<Int64>, "
        "third: Int64) -> () {}\n"
        "function crash() -> Int64 effects { panic } { panic \"crash\" }\n"
        "function staged_failure() -> () effects { panic } { "
        "consume(make(1), crash()) }\n"
        "function staged_panic() -> () effects { panic } { "
        "consume(make(1), { panic \"later\" }) }\n"
        "function staged_order() -> () effects { panic } { "
        "consume_three(make(1), make(2), crash()) }\n"
        "function alias_source() -> Int64 { 1 { 2 } }\n"
        "function preserve_loop() -> () { "
        "consume(make(1), { loop { break } 2 }) }\n"
        "function pair() -> Pair { Pair { left = make(1), right = make(2) } }\n"
        "function inline_pair() -> Pair { Pair { "
        "left = Box<Int64> { value = 1 }, "
        "right = Box<Int64> { value = 2 } } }\n"
        "function tuple() -> (Box<Int64>, Box<Int64>) { "
        "(make(1), make(2)) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolMir alias;
    sol_mir_init(&alias);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "alias_source"), &alias,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirValueId first_integer = SOL_MIR_NONE;
    SolMirInstructionId inner_alias = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < alias.instruction_count;
        ++instruction) {
        if (alias.instructions[instruction].kind == SOL_MIR_INST_CONST_INT64
            && first_integer == SOL_MIR_NONE) {
            first_integer = alias.instructions[instruction].result;
        }
        if (alias.instructions[instruction].kind
                == SOL_MIR_INST_EXPRESSION_RESULT
            && inner_alias == SOL_MIR_NONE) inner_alias = instruction;
    }
    CHECK(first_integer != SOL_MIR_NONE && inner_alias != SOL_MIR_NONE);
    SolMirValueId alias_operand = alias.instructions[inner_alias].as.operand;
    alias.instructions[inner_alias].as.operand = first_integer;
    CHECK(!sol_mir_validate(&compilation.ir, &alias, NULL));
    alias.instructions[inner_alias].as.operand = alias_operand;
    CHECK(sol_mir_validate(&compilation.ir, &alias, NULL));
    sol_mir_free(&alias);

    SolMir failure;
    sol_mir_init(&failure);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "staged_failure"), &failure,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(failure.temporary_count >= 2);
    bool saw_outer_drop = false;
    for (size_t block = 0; block < failure.block_count; ++block) {
        const SolMirTerminator *term = &failure.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_INVOKE
            || strcmp(compilation.ir.callables[term->as.invoke.callable].name,
                "crash") != 0) continue;
        SolMirBlockId cleanup = term->as.invoke.failure_edge.block;
        SolMirSlice instructions = failure.blocks[cleanup].instructions;
        CHECK(instructions.count != 0);
        saw_outer_drop = failure.instructions[instructions.offset].kind
            == SOL_MIR_INST_TEMPORARY_DROP;
    }
    CHECK(saw_outer_drop);
    CHECK(sol_mir_validate(&compilation.ir, &failure, NULL));
    SolMirInstructionId drop = SOL_MIR_NONE;
    for (size_t instruction = 0; instruction < failure.instruction_count;
        ++instruction) {
        if (failure.instructions[instruction].kind
            == SOL_MIR_INST_TEMPORARY_DROP) {
            drop = instruction;
            break;
        }
    }
    CHECK(drop != SOL_MIR_NONE);
    SolMirTemporaryId dropped
        = failure.instructions[drop].as.temporary_drop.temporary;
    failure.instructions[drop].as.temporary_drop.temporary = SOL_MIR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &failure, NULL));
    failure.instructions[drop].as.temporary_drop.temporary = dropped;
    CHECK(sol_mir_validate(&compilation.ir, &failure, NULL));
    size_t temporary_count = failure.temporary_count;
    size_t temporary_capacity = failure.temporary_capacity;
    failure.temporary_count = SIZE_MAX / sizeof(SolMirTemporary) + 1;
    failure.temporary_capacity = failure.temporary_count;
    CHECK(!sol_mir_validate(&compilation.ir, &failure, NULL));
    failure.temporary_count = temporary_count;
    failure.temporary_capacity = temporary_capacity;
    SolMirTemporary *temporaries = failure.temporaries;
    failure.temporaries = NULL;
    CHECK(!sol_mir_validate(&compilation.ir, &failure, NULL));
    failure.temporaries = temporaries;
    CHECK(sol_mir_validate(&compilation.ir, &failure, NULL));
    sol_mir_free(&failure);

    SolMir order;
    sol_mir_init(&order);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "staged_order"), &order,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirTemporaryId ordered_drops[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    SolMirInstructionId ordered_drop_instructions[2]
        = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t ordered_drop_count = 0;
    for (size_t block = 0; block < order.block_count; ++block) {
        const SolMirTerminator *term = &order.blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_INVOKE
            || strcmp(compilation.ir.callables[term->as.invoke.callable].name,
                "crash") != 0) continue;
        SolMirSlice instructions
            = order.blocks[term->as.invoke.failure_edge.block].instructions;
        for (size_t index = 0; index < instructions.count
            && ordered_drop_count < 2; ++index) {
            const SolMirInstruction *instruction
                = &order.instructions[instructions.offset + index];
            if (instruction->kind == SOL_MIR_INST_TEMPORARY_DROP) {
                CHECK(instruction->as.temporary_drop.preserve_depth == 0);
                ordered_drop_instructions[ordered_drop_count]
                    = instructions.offset + index;
                ordered_drops[ordered_drop_count++]
                    = instruction->as.temporary_drop.temporary;
            }
        }
    }
    CHECK(ordered_drop_count == 2);
    CHECK(ordered_drops[0] < ordered_drops[1]);
    CHECK(sol_mir_validate(&compilation.ir, &order, NULL));
    order.instructions[ordered_drop_instructions[0]]
        .as.temporary_drop.temporary = ordered_drops[1];
    order.instructions[ordered_drop_instructions[0]]
        .as.temporary_drop.preserve_depth = 1;
    order.instructions[ordered_drop_instructions[1]]
        .as.temporary_drop.temporary = ordered_drops[0];
    CHECK(!sol_mir_validate(&compilation.ir, &order, NULL));
    order.instructions[ordered_drop_instructions[0]]
        .as.temporary_drop.temporary = ordered_drops[0];
    order.instructions[ordered_drop_instructions[0]]
        .as.temporary_drop.preserve_depth = 0;
    order.instructions[ordered_drop_instructions[1]]
        .as.temporary_drop.temporary = ordered_drops[1];
    CHECK(sol_mir_validate(&compilation.ir, &order, NULL));
    sol_mir_free(&order);

    SolMir panic;
    sol_mir_init(&panic);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "staged_panic"), &panic,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    bool dropped_before_panic = false;
    for (size_t block = 0; block < panic.block_count; ++block) {
        if (panic.blocks[block].terminator.kind != SOL_MIR_TERM_PANIC) continue;
        SolMirSlice instructions = panic.blocks[block].instructions;
        for (size_t index = 0; index < instructions.count; ++index) {
            dropped_before_panic = dropped_before_panic
                || panic.instructions[instructions.offset + index].kind
                    == SOL_MIR_INST_TEMPORARY_DROP;
        }
    }
    CHECK(dropped_before_panic);
    CHECK(sol_mir_validate(&compilation.ir, &panic, NULL));
    sol_mir_free(&panic);

    SolMir loop;
    sol_mir_init(&loop);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "preserve_loop"), &loop,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(loop.loop_count == 1);
    for (size_t block = 0; block < loop.block_count; ++block) {
        if (loop.blocks[block].terminator.kind != SOL_MIR_TERM_BREAK) continue;
        SolMirSlice instructions = loop.blocks[block].instructions;
        for (size_t index = 0; index < instructions.count; ++index) {
            CHECK(loop.instructions[instructions.offset + index].kind
                != SOL_MIR_INST_TEMPORARY_DROP);
        }
    }
    CHECK(sol_mir_validate(&compilation.ir, &loop, NULL));
    sol_mir_free(&loop);

    const char *aggregates[] = {"pair", "inline_pair", "tuple"};
    for (size_t index = 0;
        index < sizeof(aggregates) / sizeof(aggregates[0]); ++index) {
        SolMir mir;
        SolMir repeated;
        sol_mir_init(&mir);
        sol_mir_init(&repeated);
        SolIrCallableId id = callable(&compilation.ir, aggregates[index]);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &repeated,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(mir_equal(&mir, &repeated));
        bool consumed_two = false;
        for (size_t instruction = 0; instruction < mir.instruction_count;
            ++instruction) {
            consumed_two = consumed_two
                || (mir.instructions[instruction].kind == SOL_MIR_INST_CONSTRUCT
                    && mir.instructions[instruction].as.construct.operands.count
                        == 2);
        }
        CHECK(consumed_two);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        if (strcmp(aggregates[index], "inline_pair") == 0) {
            SolMirInstructionId initializers[4]
                = {SOL_MIR_NONE, SOL_MIR_NONE, SOL_MIR_NONE, SOL_MIR_NONE};
            size_t initializer_count = 0;
            for (size_t instruction = 0; instruction < mir.instruction_count
                && initializer_count < 4; ++instruction) {
                if (mir.instructions[instruction].kind
                    == SOL_MIR_INST_TEMPORARY_INIT) {
                    initializers[initializer_count++] = instruction;
                }
            }
            CHECK(initializer_count == 4);
            size_t duplicate = 1;
            SolIrTypeId first_type = mir.temporaries[mir.instructions[
                initializers[0]].as.temporary_init.temporary].type;
            while (duplicate < initializer_count
                && mir.temporaries[mir.instructions[initializers[duplicate]]
                    .as.temporary_init.temporary].type != first_type) {
                ++duplicate;
            }
            CHECK(duplicate < initializer_count);
            SolMirValueId second_value = mir.instructions[initializers[duplicate]]
                .as.temporary_init.value;
            mir.instructions[initializers[duplicate]].as.temporary_init.value
                = mir.instructions[initializers[0]].as.temporary_init.value;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            mir.instructions[initializers[duplicate]].as.temporary_init.value
                = second_value;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        sol_mir_free(&mir);
        sol_mir_free(&repeated);
    }
    free_compilation(&compilation);
}

static void test_generic_evidence_and_implementation_checkpoint(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module mir_generic_evidence\n"
        "trait Score { function score(self: Self) -> Int64 effects { pure } }\n"
        "implementation Score for Int64 { function score(self: Self) -> Int64 "
        "effects { pure } { return self } }\n"
        "function score<T: Score>(value: T) -> Int64 effects { pure } { "
        "return value.score() }\n"
        "function identity<T>(value: T) -> T effects { pure } { return value }\n"
        "function noisy() -> Int64 effects { panic } { panic \"noise\" }\n"
        "function effectful<effects E>(callback: function() -> Int64 effects E) "
        "-> Int64 effects { E } { return callback() }\n"
        "function compute(value: Int64) -> Int64 effects { pure } { "
        "return identity<Int64>(score<Int64>(value)) }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));

    SolIrCallableId requirement = callable_kind(&compilation.ir, "score",
        SOL_IR_CALLABLE_TRAIT_REQUIREMENT);
    SolIrCallableId implementation = callable_kind(&compilation.ir, "score",
        SOL_IR_CALLABLE_TRAIT_IMPLEMENTATION);
    SolIrCallableId generic_score = callable_kind(&compilation.ir, "score",
        SOL_IR_CALLABLE_FUNCTION);
    SolIrCallableId identity = callable_kind(&compilation.ir, "identity",
        SOL_IR_CALLABLE_FUNCTION);
    SolIrCallableId compute = callable_kind(&compilation.ir, "compute",
        SOL_IR_CALLABLE_FUNCTION);
    SolIrCallableId effectful = callable_kind(&compilation.ir, "effectful",
        SOL_IR_CALLABLE_FUNCTION);
    SolIrCallableId executable[] = {
        implementation, generic_score, identity, compute,
    };
    SolMir lowered[4];
    for (size_t index = 0; index < 4; ++index) {
        SolMir repeated;
        sol_mir_init(&lowered[index]);
        sol_mir_init(&repeated);
        SolMirLowerOutcome outcome = sol_mir_lower_callable(&compilation.ir,
            executable[index], &lowered[index], &compilation.diagnostics);
        CHECK(outcome == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_lower_callable(&compilation.ir, executable[index],
            &repeated, &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        CHECK(sol_mir_validate(&compilation.ir, &lowered[index], NULL));
        CHECK(mir_equal(&lowered[index], &repeated));
        CHECK(lowered[index].generic_parameters.offset
            == compilation.ir.callables[executable[index]]
                .generic_parameters.offset);
        CHECK(lowered[index].generic_parameters.count
            == compilation.ir.callables[executable[index]]
                .generic_parameters.count);
        sol_mir_free(&repeated);
    }
    SolMir unsupported;
    sol_mir_init(&unsupported);
    CHECK(sol_mir_lower_callable(&compilation.ir, requirement, &unsupported,
        &compilation.diagnostics) == SOL_MIR_LOWER_UNSUPPORTED);
    CHECK(unsupported.callable == SOL_IR_NONE && unsupported.blocks == NULL);
    sol_mir_free(&unsupported);

    SolMir *implementation_mir = &lowered[0];
    SolMirSlice entry
        = implementation_mir->blocks[implementation_mir->entry].instructions;
    SolIrLocalId receiver = compilation.ir.callables[implementation].receiver;
    CHECK(entry.count != 0);
    CHECK(implementation_mir->instructions[entry.offset].kind
        == SOL_MIR_INST_PARAMETER_LIVE);
    CHECK(implementation_mir->instructions[entry.offset].as.local == receiver);
    bool receiver_cleaned = false;
    for (size_t instruction = 0;
        instruction < implementation_mir->instruction_count; ++instruction) {
        receiver_cleaned = receiver_cleaned
            || (implementation_mir->instructions[instruction].kind
                    == SOL_MIR_INST_STORAGE_DEAD
                && implementation_mir->instructions[instruction].as.local
                    == receiver);
    }
    CHECK(receiver_cleaned);
    SolIrLocalId saved_receiver
        = implementation_mir->instructions[entry.offset].as.local;
    implementation_mir->instructions[entry.offset].as.local
        = compilation.ir.callables[compute].parameters.count == 0
        ? SOL_IR_NONE : compilation.ir.roots[
            compilation.ir.callables[compute].parameters.offset];
    CHECK(!sol_mir_validate(&compilation.ir, implementation_mir, NULL));
    implementation_mir->instructions[entry.offset].as.local = saved_receiver;
    CHECK(sol_mir_validate(&compilation.ir, implementation_mir, NULL));

    SolMir effect_mir;
    SolMir effect_repeated;
    sol_mir_init(&effect_mir);
    sol_mir_init(&effect_repeated);
    CHECK(sol_mir_lower_callable(&compilation.ir, effectful, &effect_mir,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(sol_mir_lower_callable(&compilation.ir, effectful, &effect_repeated,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    CHECK(mir_equal(&effect_mir, &effect_repeated));
    SolMirTerminator *effect_invoke = NULL;
    for (size_t block = 0; block < effect_mir.block_count; ++block) {
        if (effect_mir.blocks[block].terminator.kind == SOL_MIR_TERM_INVOKE) {
            effect_invoke = &effect_mir.blocks[block].terminator;
        }
    }
    CHECK(effect_invoke != NULL);
    CHECK(effect_invoke->as.invoke.effect_parameter
        == compilation.ir.callables[effectful].effect_parameters.offset);
    SolIrEffectParameterId effect_tail
        = effect_invoke->as.invoke.effect_parameter;
    effect_invoke->as.invoke.effect_parameter = SOL_IR_NONE;
    CHECK(!sol_mir_validate(&compilation.ir, &effect_mir, NULL));
    effect_invoke->as.invoke.effect_parameter = effect_tail;
    CHECK(sol_mir_validate(&compilation.ir, &effect_mir, NULL));
    sol_mir_free(&effect_repeated);

    SolMirTerminator *forwarded = NULL;
    for (size_t block = 0; block < lowered[1].block_count; ++block) {
        SolMirTerminator *term = &lowered[1].blocks[block].terminator;
        if (term->kind == SOL_MIR_TERM_INVOKE) forwarded = term;
    }
    CHECK(forwarded != NULL);
    CHECK(forwarded->as.invoke.callable == requirement);
    CHECK(forwarded->as.invoke.evidence.count == 1);
    CHECK(compilation.ir.evidence[forwarded->as.invoke.evidence.offset].forwarded);

    SolMirTerminator *identity_call = NULL;
    SolMirTerminator *score_call = NULL;
    for (size_t block = 0; block < lowered[3].block_count; ++block) {
        SolMirTerminator *term = &lowered[3].blocks[block].terminator;
        if (term->kind != SOL_MIR_TERM_INVOKE) continue;
        if (term->as.invoke.callable == identity) identity_call = term;
        if (term->as.invoke.callable == generic_score) score_call = term;
    }
    CHECK(identity_call != NULL && score_call != NULL);
    CHECK(identity_call->as.invoke.type_arguments.count == 1);
    CHECK(score_call->as.invoke.type_arguments.count == 1);
    CHECK(score_call->as.invoke.evidence.count == 1);
    CHECK(!compilation.ir.evidence[score_call->as.invoke.evidence.offset].forwarded);

    size_t type_count = identity_call->as.invoke.type_arguments.count;
    identity_call->as.invoke.type_arguments.count = 0;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[3], NULL));
    identity_call->as.invoke.type_arguments.count = type_count;
    size_t type_offset = identity_call->as.invoke.type_arguments.offset;
    identity_call->as.invoke.type_arguments.offset
        = compilation.ir.type_id_count;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[3], NULL));
    identity_call->as.invoke.type_arguments.offset = type_offset;

    SolIrSlice effects = identity_call->as.invoke.effects;
    identity_call->as.invoke.effects
        = compilation.ir.callables[callable_kind(&compilation.ir, "noisy",
            SOL_IR_CALLABLE_FUNCTION)].effects;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[3], NULL));
    identity_call->as.invoke.effects = effects;

    SolIrEffectParameterId tail = identity_call->as.invoke.effect_parameter;
    identity_call->as.invoke.effect_parameter
        = compilation.ir.callables[effectful].effect_parameters.offset;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[3], NULL));
    identity_call->as.invoke.effect_parameter = tail;

    SolIrSlice concrete_evidence = score_call->as.invoke.evidence;
    SolIrSlice forwarded_evidence = forwarded->as.invoke.evidence;
    score_call->as.invoke.evidence = forwarded_evidence;
    forwarded->as.invoke.evidence = concrete_evidence;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[3], NULL));
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[1], NULL));
    score_call->as.invoke.evidence = concrete_evidence;
    forwarded->as.invoke.evidence = forwarded_evidence;
    SolIrCallableId forwarded_target = forwarded->as.invoke.callable;
    forwarded->as.invoke.callable = implementation;
    CHECK(!sol_mir_validate(&compilation.ir, &lowered[1], NULL));
    forwarded->as.invoke.callable = forwarded_target;
    CHECK(sol_mir_validate(&compilation.ir, &lowered[1], NULL));
    CHECK(sol_mir_validate(&compilation.ir, &lowered[3], NULL));

    sol_mir_free(&effect_mir);
    for (size_t index = 0; index < 4; ++index) sol_mir_free(&lowered[index]);
    free_compilation(&compilation);
}

static void test_lexical_scope_markers(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module scopes\n"
        "function empty() -> () { return {} }\n"
        "function nested(flag: Bool) -> Int64 { return { if flag { 1 } else { 2 } } }\n"
        "function arms(value: Bool) -> Int64 { return match value { true if value == true => 1 true => 0 false => 2 } }\n"
        "function siblings() -> Int64 { { 1 } { 2 } 3 }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    const char *names[] = {"empty", "nested", "arms", "siblings"};
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n) {
        SolMir mir;
        sol_mir_init(&mir);
        SolIrCallableId id = callable(&compilation.ir, names[n]);
        CHECK(sol_mir_lower_callable(&compilation.ir, id, &mir,
            &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
        size_t enters = 0, exits = 0, blocks = 0, arms = 0;
        size_t envelopes = 0;
        SolMirInstruction *first_exit = NULL;
        for (size_t i = 0; i < mir.instruction_count; ++i) {
            SolMirInstruction *ins = &mir.instructions[i];
            if (ins->kind == SOL_MIR_INST_SCOPE_ENTER) {
                ++enters;
                blocks += ins->as.scope.kind == SOL_MIR_SCOPE_BLOCK;
                arms += ins->as.scope.kind == SOL_MIR_SCOPE_MATCH_ARM;
                envelopes += ins->as.scope.kind == SOL_MIR_SCOPE_CALLABLE_ENVELOPE;
            } else if (ins->kind == SOL_MIR_INST_SCOPE_EXIT) {
                ++exits;
                if (first_exit == NULL) first_exit = ins;
            }
        }
        CHECK(enters != 0 && exits >= enters && blocks != 0 && envelopes == 1);
        if (strcmp(names[n], "arms") == 0) CHECK(arms == 3);
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        if (first_exit != NULL) {
            size_t source = first_exit->as.scope.source;
            first_exit->as.scope.source = SIZE_MAX;
            CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
            first_exit->as.scope.source = source;
            CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
        }
        if (strcmp(names[n], "siblings") == 0) {
            SolMirInstructionId enters[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
            SolMirInstructionId exits[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
            size_t count = 0, block_entry_count = 0;
            for (size_t i = 0; i < mir.instruction_count && count < 2; ++i) {
                if (mir.instructions[i].kind == SOL_MIR_INST_SCOPE_ENTER
                    && mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_BLOCK) {
                    if (block_entry_count++ != 0) enters[count++] = i;
                }
            }
            CHECK(enters[0] != SOL_MIR_NONE && enters[1] != SOL_MIR_NONE);
            for (size_t i = 0; i < mir.instruction_count; ++i) {
                if (mir.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT) continue;
                for (size_t j = 0; j < 2; ++j)
                    if (mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_BLOCK
                        && mir.instructions[i].as.scope.source
                            == mir.instructions[enters[j]].as.scope.source) exits[j] = i;
            }
            CHECK(exits[0] != SOL_MIR_NONE && exits[1] != SOL_MIR_NONE);
            if (exits[0] != SOL_MIR_NONE && exits[1] != SOL_MIR_NONE) {
                SolMirScope first = mir.instructions[enters[0]].as.scope;
                SolMirScope second = mir.instructions[enters[1]].as.scope;
                mir.instructions[enters[0]].as.scope = second;
                mir.instructions[exits[0]].as.scope = second;
                mir.instructions[enters[1]].as.scope = first;
                mir.instructions[exits[1]].as.scope = first;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                mir.instructions[enters[0]].as.scope = first;
                mir.instructions[exits[0]].as.scope = first;
                mir.instructions[enters[1]].as.scope = second;
                mir.instructions[exits[1]].as.scope = second;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        if (strcmp(names[n], "arms") == 0) {
            SolMirInstructionId enters[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
            SolMirInstructionId exits[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
            size_t count = 0;
            for (size_t i = 0; i < mir.instruction_count && count < 2; ++i)
                if (mir.instructions[i].kind == SOL_MIR_INST_SCOPE_ENTER
                    && mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_MATCH_ARM) {
                    enters[count++] = i;
                }
            for (size_t i = 0; i < mir.instruction_count; ++i) {
                if (mir.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT) continue;
                for (size_t j = 0; j < 2; ++j)
                    if (mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_MATCH_ARM
                        && mir.instructions[i].as.scope.source
                            == mir.instructions[enters[j]].as.scope.source) exits[j] = i;
            }
            CHECK(enters[0] != SOL_MIR_NONE && enters[1] != SOL_MIR_NONE
                && exits[0] != SOL_MIR_NONE && exits[1] != SOL_MIR_NONE);
            if (exits[0] != SOL_MIR_NONE && exits[1] != SOL_MIR_NONE) {
                SolMirScope first = mir.instructions[enters[0]].as.scope;
                SolMirScope second = mir.instructions[enters[1]].as.scope;
                mir.instructions[enters[0]].as.scope = second;
                mir.instructions[exits[0]].as.scope = second;
                mir.instructions[enters[1]].as.scope = first;
                mir.instructions[exits[1]].as.scope = first;
                CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
                mir.instructions[enters[0]].as.scope = first;
                mir.instructions[exits[0]].as.scope = first;
                mir.instructions[enters[1]].as.scope = second;
                mir.instructions[exits[1]].as.scope = second;
                CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
            }
        }
        sol_mir_free(&mir);
    }
    free_compilation(&compilation);
}

static void test_scope_terminator_provenance(void) {
    Compilation compilation;
    CHECK(compile(&compilation,
        "module scope_terminators\n"
        "function target() -> Int64 { 1 }\n"
        "function calls(flag: Bool) -> Int64 { "
        "if flag { return target() } else { return target() } }\n"
        "function breaks(flag: Bool) -> () { "
        "loop { if flag { break } else { break } } }\n"
        "function unreachable_blocks(flag: Bool) -> Int64 { "
        "if flag { unreachable because { flag } } else { "
        "unreachable because { flag == false } } }\n"));
    CHECK(!sol_diagnostics_has_errors(&compilation.diagnostics));
    SolMir mir;
    sol_mir_init(&mir);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "calls"), &mir, &compilation.diagnostics)
        == SOL_MIR_LOWER_SUCCEEDED);
    size_t invokes = 0, count = 0, block_entries = 0;
    SolMirInstructionId enters[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t scope_exits[2] = {0, 0};
    for (size_t i = 0; i < mir.block_count; ++i)
        invokes += mir.blocks[i].terminator.kind == SOL_MIR_TERM_INVOKE;
    for (size_t i = 0; i < mir.instruction_count && count < 2; ++i) {
        if (mir.instructions[i].kind == SOL_MIR_INST_SCOPE_ENTER
            && mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_BLOCK) {
            if (block_entries++ != 0) enters[count++] = i;
        }
    }
    for (size_t i = 0; i < mir.instruction_count; ++i) {
        if (mir.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT) continue;
        for (size_t j = 0; j < 2; ++j)
            if (mir.instructions[i].as.scope.kind == SOL_MIR_SCOPE_BLOCK
                && mir.instructions[i].as.scope.source
                    == mir.instructions[enters[j]].as.scope.source) ++scope_exits[j];
    }
    CHECK(invokes == 2 && enters[0] != SOL_MIR_NONE
        && enters[1] != SOL_MIR_NONE && scope_exits[0] >= 2
        && scope_exits[1] >= 2 && sol_mir_validate(&compilation.ir, &mir, NULL));
    if (scope_exits[0] != 0 && scope_exits[1] != 0) {
        SolMirScope first = mir.instructions[enters[0]].as.scope;
        SolMirScope second = mir.instructions[enters[1]].as.scope;
        mir.instructions[enters[0]].as.scope = second;
        mir.instructions[enters[1]].as.scope = first;
        for (size_t i = 0; i < mir.instruction_count; ++i) {
            if (mir.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT
                || mir.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (mir.instructions[i].as.scope.source == first.source)
                mir.instructions[i].as.scope = second;
            else if (mir.instructions[i].as.scope.source == second.source)
                mir.instructions[i].as.scope = first;
        }
        CHECK(!sol_mir_validate(&compilation.ir, &mir, NULL));
        mir.instructions[enters[0]].as.scope = first;
        mir.instructions[enters[1]].as.scope = second;
        for (size_t i = 0; i < mir.instruction_count; ++i) {
            if (mir.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT
                || mir.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (mir.instructions[i].as.scope.source == first.source)
                mir.instructions[i].as.scope = second;
            else if (mir.instructions[i].as.scope.source == second.source)
                mir.instructions[i].as.scope = first;
        }
        CHECK(sol_mir_validate(&compilation.ir, &mir, NULL));
    }
    sol_mir_free(&mir);
    SolMir breaks;
    sol_mir_init(&breaks);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "breaks"), &breaks, &compilation.diagnostics)
        == SOL_MIR_LOWER_SUCCEEDED);
    size_t transfers = 0, entries = 0, sibling_count = 0;
    SolMirInstructionId sibling_enters[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t sibling_exits[2] = {0, 0};
    for (size_t i = 0; i < breaks.block_count; ++i)
        transfers += breaks.blocks[i].terminator.kind == SOL_MIR_TERM_BREAK;
    for (size_t i = 0; i < breaks.instruction_count && sibling_count < 2; ++i) {
        if (breaks.instructions[i].kind == SOL_MIR_INST_SCOPE_ENTER
            && breaks.instructions[i].as.scope.kind == SOL_MIR_SCOPE_BLOCK
            && entries++ >= 2) sibling_enters[sibling_count++] = i;
    }
    for (size_t i = 0; i < breaks.instruction_count; ++i) {
        if (breaks.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT
            || breaks.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
        for (size_t j = 0; j < 2; ++j)
            if (breaks.instructions[i].as.scope.source
                == breaks.instructions[sibling_enters[j]].as.scope.source) {
                ++sibling_exits[j];
            }
    }
    CHECK(transfers == 2 && sibling_enters[0] != SOL_MIR_NONE
        && sibling_enters[1] != SOL_MIR_NONE && sibling_exits[0] != 0
        && sibling_exits[1] != 0 && sol_mir_validate(&compilation.ir, &breaks, NULL));
    if (sibling_exits[0] != 0 && sibling_exits[1] != 0) {
        SolMirScope first = breaks.instructions[sibling_enters[0]].as.scope;
        SolMirScope second = breaks.instructions[sibling_enters[1]].as.scope;
        breaks.instructions[sibling_enters[0]].as.scope = second;
        breaks.instructions[sibling_enters[1]].as.scope = first;
        for (size_t i = 0; i < breaks.instruction_count; ++i) {
            if (breaks.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT
                || breaks.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (breaks.instructions[i].as.scope.source == first.source)
                breaks.instructions[i].as.scope = second;
            else if (breaks.instructions[i].as.scope.source == second.source)
                breaks.instructions[i].as.scope = first;
        }
        CHECK(!sol_mir_validate(&compilation.ir, &breaks, NULL));
        breaks.instructions[sibling_enters[0]].as.scope = first;
        breaks.instructions[sibling_enters[1]].as.scope = second;
        for (size_t i = 0; i < breaks.instruction_count; ++i) {
            if (breaks.instructions[i].kind != SOL_MIR_INST_SCOPE_EXIT
                || breaks.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (breaks.instructions[i].as.scope.source == first.source)
                breaks.instructions[i].as.scope = second;
            else if (breaks.instructions[i].as.scope.source == second.source)
                breaks.instructions[i].as.scope = first;
        }
        CHECK(sol_mir_validate(&compilation.ir, &breaks, NULL));
    }
    sol_mir_free(&breaks);
    SolMir unreachable;
    sol_mir_init(&unreachable);
    CHECK(sol_mir_lower_callable(&compilation.ir,
        callable(&compilation.ir, "unreachable_blocks"), &unreachable,
        &compilation.diagnostics) == SOL_MIR_LOWER_SUCCEEDED);
    SolMirInstructionId sibling_enters_unreachable[2] = {SOL_MIR_NONE,
        SOL_MIR_NONE};
    size_t sibling_sources[2] = {SOL_MIR_NONE, SOL_MIR_NONE};
    size_t unreachable_count = 0;
    for (size_t block = 0; block < unreachable.block_count; ++block) {
        if (unreachable.blocks[block].terminator.kind != SOL_MIR_TERM_UNREACHABLE
            || unreachable_count == 2) {
            continue;
        }
        SolMirSlice slice = unreachable.blocks[block].instructions;
        for (size_t i = 0; i < slice.count; ++i) {
            const SolMirInstruction *instruction
                = &unreachable.instructions[slice.offset + i];
            if (instruction->kind == SOL_MIR_INST_SCOPE_EXIT
                && instruction->as.scope.kind == SOL_MIR_SCOPE_BLOCK) {
                sibling_sources[unreachable_count++] = instruction->as.scope.source;
                break;
            }
        }
    }
    for (size_t i = 0; i < unreachable.instruction_count; ++i) {
        if (unreachable.instructions[i].kind != SOL_MIR_INST_SCOPE_ENTER
            || unreachable.instructions[i].as.scope.kind != SOL_MIR_SCOPE_BLOCK) {
            continue;
        }
        for (size_t j = 0; j < 2; ++j)
            if (unreachable.instructions[i].as.scope.source == sibling_sources[j]) {
                sibling_enters_unreachable[j] = i;
            }
    }
    CHECK(unreachable_count == 2 && sibling_sources[0] != sibling_sources[1]
        && sibling_enters_unreachable[0] != SOL_MIR_NONE
        && sibling_enters_unreachable[1] != SOL_MIR_NONE
        && sol_mir_validate(&compilation.ir, &unreachable, NULL));
    if (unreachable_count == 2 && sibling_sources[0] != sibling_sources[1]) {
        for (size_t i = 0; i < unreachable.instruction_count; ++i) {
            SolMirInstruction *instruction = &unreachable.instructions[i];
            if ((instruction->kind != SOL_MIR_INST_SCOPE_ENTER
                    && instruction->kind != SOL_MIR_INST_SCOPE_EXIT)
                || instruction->as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (instruction->as.scope.source == sibling_sources[0])
                instruction->as.scope.source = sibling_sources[1];
            else if (instruction->as.scope.source == sibling_sources[1])
                instruction->as.scope.source = sibling_sources[0];
        }
        CHECK(!sol_mir_validate(&compilation.ir, &unreachable, NULL));
        for (size_t i = 0; i < unreachable.instruction_count; ++i) {
            SolMirInstruction *instruction = &unreachable.instructions[i];
            if ((instruction->kind != SOL_MIR_INST_SCOPE_ENTER
                    && instruction->kind != SOL_MIR_INST_SCOPE_EXIT)
                || instruction->as.scope.kind != SOL_MIR_SCOPE_BLOCK) continue;
            if (instruction->as.scope.source == sibling_sources[0])
                instruction->as.scope.source = sibling_sources[1];
            else if (instruction->as.scope.source == sibling_sources[1])
                instruction->as.scope.source = sibling_sources[0];
        }
        CHECK(sol_mir_validate(&compilation.ir, &unreachable, NULL));
    }
    sol_mir_free(&unreachable);
    free_compilation(&compilation);
}

int main(void) {
    SOL_TEST_RUN(test_canonical_rendering());
    SOL_TEST_RUN(test_initial_lowering_and_determinism());
    SOL_TEST_RUN(test_require_never_fallback_lowering());
    SOL_TEST_RUN(test_lexical_scope_markers());
    SOL_TEST_RUN(test_scope_terminator_provenance());
    SOL_TEST_RUN(test_transactional_unsupported());
    SOL_TEST_RUN(test_callable_contract_envelope());
    SOL_TEST_RUN(test_contracted_inout_admission());
    SOL_TEST_RUN(test_calls_and_remaining_local_control());
    SOL_TEST_RUN(test_validator_rejects_corruption());
    SOL_TEST_RUN(test_cfg_ssa_dominance());
    SOL_TEST_RUN(test_cfg_ssa_ownership());
    SOL_TEST_RUN(test_loop_control_lowering());
    SOL_TEST_RUN(test_bounded_value_construction());
    SOL_TEST_RUN(test_compound_update_lowering());
    SOL_TEST_RUN(test_authority_bearing_construction());
    SOL_TEST_RUN(test_e6_executable_callable_census());
    SOL_TEST_RUN(test_refined_failure_cleanup());
    SOL_TEST_RUN(test_match_miss_temporary_identity());
    SOL_TEST_RUN(test_recursive_match_lowering());
    SOL_TEST_RUN(test_propagation_lowering());
    SOL_TEST_RUN(test_projected_place_lowering());
    SOL_TEST_RUN(test_partial_move_path_state());
    SOL_TEST_RUN(test_callback_invoke_lowering());
    SOL_TEST_RUN(test_concrete_method_invoke_lowering());
    SOL_TEST_RUN(test_capability_invoke_lowering());
    SOL_TEST_RUN(test_handler_lowering());
    SOL_TEST_RUN(test_owned_temporary_cleanup());
    SOL_TEST_RUN(test_generic_evidence_and_implementation_checkpoint());
    SOL_TEST_RUN(test_render_vocabulary_census());
    if (failures != 0) fprintf(stderr, "%d MIR test failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
#undef main
SOL_TEST_ENTRY("mir")
