#include "sol/compilation.h"

#include "sol/contract.h"
#include "sol/contract_view.h"
#include "sol/declaration_index.h"
#include "sol/diagnostic.h"
#include "sol/effects.h"
#include "sol/hir.h"
#include "sol/inspection.h"
#include "sol/interpreter.h"
#include "sol/lexer.h"
#include "sol/package.h"
#include "sol/typecheck.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

#include "validated_ir_internal.h"
#include "host_internal.h"

typedef enum {
    SOL_SESSION_EMPTY,
    SOL_SESSION_COMPILED,
    SOL_SESSION_FAILED,
    SOL_SESSION_IR_TAKEN,
} SolSessionState;

struct SolCompilationSession {
    SolPackage package;
    SolDiagnostics diagnostics;
    SolHirModule hir;
    SolTypeTable types;
    SolEffectTable effects;
    SolContractTable contracts;
    SolValidatedIr *validated;
    SolResourceBudget resources;
    SolSessionState state;
    SolCompilationOutcome outcome;
    char error[512];
    bool frontend_live;
};

static char *sol_compilation_copy_string(const char *text) {
    size_t length = strlen(text);
    if (length == SIZE_MAX) return NULL;
    char *copy = malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

static void sol_compilation_frontend_free(SolCompilationSession *session) {
    if (!session->frontend_live) return;
    sol_contract_table_free(&session->contracts);
    sol_effect_table_free(&session->effects);
    sol_type_table_free(&session->types);
    sol_hir_module_free(&session->hir);
    sol_diagnostics_free(&session->diagnostics);
    sol_package_free(&session->package);
    session->frontend_live = false;
}

static SolCompilationOutcome sol_compilation_finish(
    SolCompilationSession *session,
    SolCompilationOutcome outcome
) {
    sol_resource_end(&session->resources);
    session->outcome = outcome;
    session->state = outcome == SOL_COMPILATION_SUCCEEDED
        ? SOL_SESSION_COMPILED : SOL_SESSION_FAILED;
    return outcome;
}

static void sol_compilation_set_resource_error(SolCompilationSession *session) {
    const char *failure = sol_resource_failure(&session->resources);
    if (failure != NULL) {
        snprintf(session->error, sizeof(session->error), "%s", failure);
        /* Internal diagnostics raised once a budget is exhausted are symptoms of
           that limit, which the session error reports; keep source diagnostics. */
        SolDiagnostics *diagnostics = &session->diagnostics;
        size_t kept = 0;
        for (size_t index = 0; index < diagnostics->count; ++index) {
            if (strncmp(diagnostics->items[index].code, "SOL-INTERNAL-", 13) == 0) continue;
            diagnostics->items[kept++] = diagnostics->items[index];
        }
        diagnostics->count = kept;
    } else if (session->error[0] == '\0') {
        snprintf(session->error, sizeof(session->error),
            "compilation stopped because the compiler ran out of memory");
    }
}

static bool sol_compilation_has_internal_diagnostic(
    const SolDiagnostics *diagnostics
) {
    static const char prefix[] = "SOL-INTERNAL-";
    for (size_t index = 0; index < diagnostics->count; ++index) {
        if (strncmp(diagnostics->items[index].code, prefix,
            sizeof(prefix) - 1) == 0) return true;
    }
    return false;
}

static SolCompilationOutcome sol_compilation_phase_outcome(
    SolCompilationSession *session,
    bool completed
) {
    if (sol_resource_failure(&session->resources) != NULL
        || session->diagnostics.allocation_failed
        || sol_compilation_has_internal_diagnostic(&session->diagnostics)) {
        return SOL_COMPILATION_RESOURCE_FAILED;
    }
    if (sol_diagnostics_has_errors(&session->diagnostics)) {
        return SOL_COMPILATION_REJECTED;
    }
    return completed ? SOL_COMPILATION_SUCCEEDED : SOL_COMPILATION_RESOURCE_FAILED;
}

static SolCompilationOutcome sol_compilation_run(SolCompilationSession *session) {
    SolPackage *package = &session->package;
    SolDiagnostics *diagnostics = &session->diagnostics;
    bool completed = !sol_diagnostics_has_errors(diagnostics);

    if (completed && !package->is_directory) {
        completed = sol_hir_lower(
            &package->source, &package->syntax, &session->hir, diagnostics);
    } else if (completed) {
        SolHirFileScope *scopes = NULL;
        if (package->file_count <= SIZE_MAX / sizeof(*scopes)) {
            scopes = malloc(package->file_count * sizeof(*scopes));
        }
        if (scopes == NULL && package->file_count != 0) {
            completed = false;
        } else {
            for (size_t index = 0; index < package->file_count; ++index) {
                scopes[index] = (SolHirFileScope){
                    package->files[index].module_name,
                    package->files[index].import_start,
                    package->files[index].import_count,
                    package->files[index].item_start,
                    package->files[index].item_count,
                };
            }
            completed = sol_hir_lower_scoped(
                &package->source, &package->syntax, scopes, package->file_count,
                &session->hir, diagnostics);
            free(scopes);
        }
    }
    SolCompilationOutcome outcome = sol_compilation_phase_outcome(session, completed);
    if (outcome != SOL_COMPILATION_SUCCEEDED) return outcome;
    completed = sol_type_check(
        &package->source, &package->syntax, &session->hir, &session->types,
        diagnostics);
    outcome = sol_compilation_phase_outcome(session, completed);
    if (outcome != SOL_COMPILATION_SUCCEEDED) return outcome;
    completed = sol_effect_check(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, diagnostics);
    outcome = sol_compilation_phase_outcome(session, completed);
    if (outcome != SOL_COMPILATION_SUCCEEDED) return outcome;
    completed = sol_contract_lower(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, &session->contracts, diagnostics);
    outcome = sol_compilation_phase_outcome(session, completed);
    if (outcome != SOL_COMPILATION_SUCCEEDED) return outcome;
    completed = sol_ir_lower_scoped(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, &session->contracts,
        package->is_directory ? package->files : NULL,
        package->is_directory ? package->file_count : 0,
        &session->validated->ir, diagnostics);
    return sol_compilation_phase_outcome(session, completed);
}

SolCompilationSession *sol_compilation_create(void) {
    SolCompilationLimits limits;
    sol_compilation_limits_default(&limits);
    return sol_compilation_create_with_limits(&limits);
}

SolCompilationSession *sol_compilation_create_with_limits(
    const SolCompilationLimits *limits
) {
    if (limits == NULL) return NULL;
    SolCompilationSession *session = calloc(1, sizeof(*session));
    if (session == NULL) return NULL;
    sol_package_init(&session->package);
    sol_diagnostics_init(&session->diagnostics);
    sol_hir_module_init(&session->hir);
    sol_type_table_init(&session->types);
    sol_effect_table_init(&session->effects);
    sol_contract_table_init(&session->contracts);
    session->frontend_live = true;
    session->state = SOL_SESSION_EMPTY;
    session->outcome = SOL_COMPILATION_INVALID_ARGUMENT;
    session->resources.limits = *limits;
    return session;
}

static bool sol_compilation_begin(SolCompilationSession *session) {
    if (session == NULL) return false;
    if (session->state != SOL_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return false;
    }
    sol_resource_begin(&session->resources);
    session->validated = malloc(sizeof(*session->validated));
    if (session->validated == NULL) {
        sol_compilation_finish(session, SOL_COMPILATION_RESOURCE_FAILED);
        sol_compilation_set_resource_error(session);
        return false;
    }
    sol_ir_init(&session->validated->ir);
    session->validated->declaration_items = NULL;
    session->validated->declaration_item_count = 0;
    session->error[0] = '\0';
    return true;
}

SolCompilationOutcome sol_compilation_compile_path(
    SolCompilationSession *session,
    const char *path
) {
    if (session == NULL || path == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path must not be null");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != SOL_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (!sol_compilation_begin(session)) {
        return session->outcome;
    }
    if (!sol_package_load(
        &session->package, path, &session->diagnostics, session->error,
        sizeof(session->error)
    )) {
        SolCompilationOutcome outcome = sol_resource_failure(&session->resources) != NULL
            || session->diagnostics.allocation_failed
            || sol_compilation_has_internal_diagnostic(&session->diagnostics)
            ? SOL_COMPILATION_RESOURCE_FAILED : SOL_COMPILATION_LOAD_FAILED;
        if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
            sol_compilation_set_resource_error(session);
        }
        return sol_compilation_finish(session, outcome);
    }
    SolCompilationOutcome outcome = sol_compilation_run(session);
    if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
        sol_compilation_set_resource_error(session);
    }
    return sol_compilation_finish(session, outcome);
}

SolCompilationOutcome sol_compilation_compile_files(
    SolCompilationSession *session,
    const char *root,
    bool is_directory,
    size_t count,
    const char *const *paths,
    const char *const *texts
) {
    if (session == NULL || root == NULL || (count != 0 && (paths == NULL || texts == NULL))
        || (!is_directory && count != 1)) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation files are invalid");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    for (size_t index = 0; index < count; ++index) {
        if (paths[index] == NULL || texts[index] == NULL) {
            snprintf(session->error, sizeof(session->error),
                "compilation file paths and texts must not be null");
            return SOL_COMPILATION_INVALID_ARGUMENT;
        }
    }
    if (session->state != SOL_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (!sol_compilation_begin(session)) {
        return session->outcome;
    }
    if (!sol_package_load_texts(
        &session->package, root, is_directory, count, paths, texts,
        &session->diagnostics, session->error, sizeof(session->error)
    )) {
        SolCompilationOutcome outcome = sol_resource_failure(&session->resources) != NULL
            || session->diagnostics.allocation_failed
            || sol_compilation_has_internal_diagnostic(&session->diagnostics)
            ? SOL_COMPILATION_RESOURCE_FAILED : SOL_COMPILATION_LOAD_FAILED;
        if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
            sol_compilation_set_resource_error(session);
        }
        return sol_compilation_finish(session, outcome);
    }
    SolCompilationOutcome outcome = sol_compilation_run(session);
    if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
        sol_compilation_set_resource_error(session);
    }
    return sol_compilation_finish(session, outcome);
}

/* Entry typing no longer depends on the consumer; kept for the Wasm callers. */
SolCompilationOutcome sol_compilation_compile_wasm_path(SolCompilationSession *session,
    const char *path) {
    return sol_compilation_compile_path(session, path);
}

static bool sol_compilation_make_text_package(
    SolCompilationSession *session,
    const char *path,
    const char *text
) {
    SolPackage *package = &session->package;
    package->path = sol_compilation_copy_string(path);
    package->files = calloc(1, sizeof(*package->files));
    if (package->path == NULL || package->files == NULL) return false;
    package->file_capacity = 1;
    package->file_count = 1;
    package->files[0].path = sol_compilation_copy_string(path);
    if (package->files[0].path == NULL) return false;
    if (!sol_source_from_text(
        &package->files[0].source, package->files[0].path, text
    )) return false;
    if (!sol_source_from_text(&package->source, package->path, text)) return false;
    package->files[0].aggregate_end = package->source.length;

    SolTokens tokens;
    sol_tokens_init(&tokens);
    bool completed = sol_lex(&package->source, &tokens, &session->diagnostics);
    if (completed) completed = sol_parse(
        &package->source, &tokens, &package->syntax, &session->diagnostics);
    sol_tokens_free(&tokens);
    package->files[0].module_name = package->syntax.module_name;
    package->files[0].import_count = package->syntax.import_count;
    package->files[0].item_count = package->syntax.item_count;
    return completed;
}

SolCompilationOutcome sol_compilation_compile_text(
    SolCompilationSession *session,
    const char *path,
    const char *text
) {
    if (session == NULL || path == NULL || text == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path and text must not be null");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    return sol_compilation_compile_source(session, path, text, strlen(text));
}

SolCompilationOutcome sol_compilation_compile_source(
    SolCompilationSession *session,
    const char *path,
    const void *bytes,
    size_t length
) {
    if (session == NULL || path == NULL || bytes == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path and source bytes must not be null");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (length == SIZE_MAX || memchr(bytes, '\0', length) != NULL) {
        snprintf(session->error, sizeof(session->error),
            length == SIZE_MAX ? "compilation source is too large"
                               : "compilation source contains an embedded NUL byte");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != SOL_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (!sol_compilation_begin(session)) {
        return session->outcome;
    }
    if (!sol_resource_charge_file() || !sol_resource_charge_source(length)) {
        sol_compilation_set_resource_error(session);
        return sol_compilation_finish(session, SOL_COMPILATION_RESOURCE_FAILED);
    }
    char *text = malloc(length + 1);
    if (text != NULL) {
        memcpy(text, bytes, length);
        text[length] = '\0';
    }
    bool completed = text != NULL
        && sol_compilation_make_text_package(session, path, text);
    free(text);
    SolCompilationOutcome outcome = sol_compilation_phase_outcome(session, completed);
    if (outcome == SOL_COMPILATION_SUCCEEDED) outcome = sol_compilation_run(session);
    if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
        sol_compilation_set_resource_error(session);
    }
    return sol_compilation_finish(session, outcome);
}

static bool sol_compilation_frontend_available(const SolCompilationSession *session) {
    return session != NULL && session->state != SOL_SESSION_EMPTY
        && session->state != SOL_SESSION_IR_TAKEN && session->frontend_live;
}

bool sol_compilation_summary(
    const SolCompilationSession *session,
    SolCompilationSummary *summary
) {
    if (!sol_compilation_frontend_available(session) || summary == NULL) return false;
    *summary = (SolCompilationSummary){
        .path = session->package.path,
        .is_directory = session->package.is_directory,
        .file_count = session->package.file_count,
        .declaration_count = session->package.syntax.item_count,
        .diagnostic_count = session->diagnostics.count,
        .hir_definition_count = session->hir.definition_count,
        .hir_file_scope_count = session->hir.file_scope_count,
        .type_definition_count = session->types.definition_count,
        .effect_function_count = session->effects.function_count,
        .contract_obligation_count = session->contracts.obligation_count,
    };
    return true;
}

size_t sol_compilation_diagnostic_count(const SolCompilationSession *session) {
    return sol_compilation_frontend_available(session)
        ? session->diagnostics.count : 0;
}

bool sol_compilation_diagnostic_at(
    const SolCompilationSession *session,
    size_t index,
    SolCompilationDiagnosticView *diagnostic
) {
    if (!sol_compilation_frontend_available(session) || diagnostic == NULL
        || index >= session->diagnostics.count) return false;
    const SolDiagnostic *entry = &session->diagnostics.items[index];
    *diagnostic = (SolCompilationDiagnosticView){
        .severity = entry->severity == SOL_SEVERITY_WARNING
            ? SOL_COMPILATION_DIAGNOSTIC_WARNING
            : SOL_COMPILATION_DIAGNOSTIC_ERROR,
        .span = {entry->span.start, entry->span.end},
        .code = entry->code,
        .message = entry->message,
    };
    return true;
}

bool sol_compilation_diagnostics_render_human(
    FILE *stream,
    const SolCompilationSession *session
) {
    if (stream == NULL || !sol_compilation_frontend_available(session)) return false;
    sol_package_diagnostics_render_human(
        stream, &session->package, &session->diagnostics);
    return ferror(stream) == 0;
}

bool sol_compilation_diagnostics_render_json(
    FILE *stream,
    const SolCompilationSession *session
) {
    if (stream == NULL || !sol_compilation_frontend_available(session)) return false;
    sol_package_diagnostics_render_json(
        stream, &session->package, &session->diagnostics);
    return ferror(stream) == 0;
}

bool sol_compilation_inspection_render(
    FILE *stream,
    const SolCompilationSession *session
) {
    return stream != NULL && session != NULL
        && session->state == SOL_SESSION_COMPILED && session->frontend_live
        && sol_inspection_render(stream, &session->package, &session->hir,
            &session->types, &session->effects, &session->contracts,
            &session->diagnostics);
}

bool sol_compilation_contract_view_render(
    const SolCompilationSession *session,
    bool all,
    SolContractView *view
) {
    return view != NULL && session != NULL
        && session->state == SOL_SESSION_COMPILED && session->frontend_live
        && sol_contract_view_render(&session->package, all, view);
}

bool sol_compilation_contract_view_render_targets(
    const SolCompilationSession *session,
    bool all,
    bool targets,
    SolContractView *view
) {
    if (view == NULL || session == NULL || session->state != SOL_SESSION_COMPILED
        || !session->frontend_live) return false;
    SolDeclarationIndex index;
    sol_declaration_index_init(&index);
    bool complete = sol_declaration_index_build(&index, &session->package, &session->hir)
        && sol_contract_view_render_index(&index, &session->package, all, targets, view);
    sol_declaration_index_free(&index);
    return complete;
}

bool sol_compilation_declaration_index(
    const SolCompilationSession *session,
    SolDeclarationIndex *index
) {
    return index != NULL && session != NULL
        && session->state == SOL_SESSION_COMPILED && session->frontend_live
        && sol_declaration_index_build(index, &session->package, &session->hir);
}

const char *sol_compilation_error(const SolCompilationSession *session) {
    return session == NULL || session->error[0] == '\0' ? NULL : session->error;
}

const char *sol_compilation_resource_limit(const SolCompilationSession *session) {
    return session == NULL ? NULL : sol_resource_failure(&session->resources);
}

static SolCompilationOutcome sol_compilation_take_ir_internal(
    SolCompilationSession *session,
    SolValidatedIr **validated,
    bool retain_declarations
) {
    if (session == NULL || validated == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "validated IR output must not be null");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (*validated != NULL) {
        snprintf(session->error, sizeof(session->error),
            "validated IR output must be null");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != SOL_SESSION_COMPILED || session->validated == NULL) {
        snprintf(session->error, sizeof(session->error),
            "validated IR is available exactly once after successful compilation");
        return SOL_COMPILATION_INVALID_ARGUMENT;
    }
    if (retain_declarations) {
        session->validated->declaration_items = session->package.syntax.items;
        session->validated->declaration_item_count = session->package.syntax.item_count;
        session->package.syntax.items = NULL;
        session->package.syntax.item_count = 0;
        session->package.syntax.item_capacity = 0;
    }
    *validated = session->validated;
    session->validated = NULL;
    sol_compilation_frontend_free(session);
    session->state = SOL_SESSION_IR_TAKEN;
    session->outcome = SOL_COMPILATION_SUCCEEDED;
    return SOL_COMPILATION_SUCCEEDED;
}

SolCompilationOutcome sol_compilation_take_ir(
    SolCompilationSession *session, SolValidatedIr **validated
) {
    return sol_compilation_take_ir_internal(session, validated, false);
}

SolCompilationOutcome sol_compilation_take_ir_with_declarations(
    SolCompilationSession *session, SolValidatedIr **validated
) {
    return sol_compilation_take_ir_internal(session, validated, true);
}

void sol_compilation_free(SolCompilationSession *session) {
    if (session == NULL) return;
    sol_compilation_frontend_free(session);
    sol_validated_ir_free(session->validated);
    free(session);
}

size_t sol_validated_ir_definition_count(const SolValidatedIr *validated) {
    return validated == NULL ? 0 : validated->ir.definition_count;
}

size_t sol_validated_ir_file_count(const SolValidatedIr *validated) {
    return validated == NULL ? 0 : validated->ir.file_count;
}

bool sol_validated_ir_definition_at(
    const SolValidatedIr *validated,
    size_t index,
    SolValidatedDefinitionView *definition
) {
    if (validated == NULL || definition == NULL
        || index >= validated->ir.definition_count) return false;
    const SolIrDefinition *entry = &validated->ir.definitions[index];
    *definition = (SolValidatedDefinitionView){
        .kind = (SolValidatedDefinitionKind)entry->kind,
        .callable = entry->callable,
        .span = {entry->span.start, entry->span.end},
        .name = entry->name,
        .is_entrypoint = entry->is_entrypoint,
    };
    return true;
}

bool sol_validated_ir_entrypoint(
    const SolValidatedIr *validated,
    SolEntrypointView *entrypoint
) {
    if (validated == NULL || entrypoint == NULL) return false;
    const SolIr *ir = &validated->ir;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        const SolIrDefinition *definition = &ir->definitions[index];
        if (!definition->is_entrypoint) continue;
        const SolIrCallable *callable = &ir->callables[definition->callable];
        *entrypoint = (SolEntrypointView){
            .definition = index,
            .callable = definition->callable,
            .parameter_count = callable->parameters.count,
            .result = ir->types[callable->result].kind == SOL_IR_TYPE_UNIT
                ? SOL_ENTRYPOINT_RESULT_UNIT : SOL_ENTRYPOINT_RESULT_INT64,
            .span = {definition->span.start, definition->span.end},
            .name = definition->name,
        };
        return true;
    }
    return false;
}

bool sol_validated_ir_entrypoint_parameter_at(
    const SolValidatedIr *validated,
    size_t index,
    SolEntrypointParameterView *parameter
) {
    SolEntrypointView entrypoint;
    if (parameter == NULL || !sol_validated_ir_entrypoint(validated, &entrypoint)
        || index >= entrypoint.parameter_count) return false;
    const SolIr *ir = &validated->ir;
    if (entrypoint.callable >= ir->callable_count) return false;
    const SolIrCallable *callable = &ir->callables[entrypoint.callable];
    if (callable->parameters.offset > ir->root_count
        || callable->parameters.count > ir->root_count - callable->parameters.offset)
        return false;
    SolIrLocalId local_id = ir->roots[callable->parameters.offset + index];
    if (local_id >= ir->local_count) return false;
    const SolIrLocal *local = &ir->locals[local_id];
    if (local->owner != callable->owner || local->kind != SOL_IR_LOCAL_PARAMETER
        || local->access != SOL_ACCESS_OWNED || local->type >= ir->type_count
        || ir->types[local->type].kind != SOL_IR_TYPE_NOMINAL) return false;
    SolIrDefinitionId capability = ir->types[local->type].definition;
    if (capability >= ir->definition_count
        || ir->definitions[capability].kind != SOL_IR_DEFINITION_CAPABILITY
        || ir->definitions[capability].capability_source != SOL_IR_NONE) return false;
    *parameter = (SolEntrypointParameterView){
        .capability_definition = capability,
        .name = local->name,
        .capability = ir->definitions[capability].name,
    };
    return true;
}

static void sol_host_registry_set_error(SolHostRegistry *registry, const char *message) {
    if (registry != NULL) {
        (void)snprintf(registry->error, sizeof(registry->error), "%s", message);
    }
}

static bool sol_host_type_supported(const SolIr *ir, SolIrTypeId id, size_t depth) {
    if (id >= ir->type_count || depth > ir->type_count) return false;
    const SolIrType *type = &ir->types[id];
    if (type->kind == SOL_IR_TYPE_INT64 || type->kind == SOL_IR_TYPE_BOOL
        || type->kind == SOL_IR_TYPE_TEXT || type->kind == SOL_IR_TYPE_UNIT) return true;
    if (type->kind != SOL_IR_TYPE_OPTION && type->kind != SOL_IR_TYPE_RESULT) return false;
    size_t expected = type->kind == SOL_IR_TYPE_OPTION ? 1 : 2;
    if (type->argument_count != expected
        || type->argument_offset > ir->type_id_count
        || expected > ir->type_id_count - type->argument_offset) return false;
    for (size_t index = 0; index < expected; ++index) {
        if (!sol_host_type_supported(
                ir, ir->type_ids[type->argument_offset + index], depth + 1
            )) return false;
    }
    return true;
}

bool sol_host_operation_supported_internal(
    const SolIr *ir,
    SolIrCallableId callable_id
) {
    if (callable_id >= ir->callable_count) return false;
    const SolIrCallable *callable = &ir->callables[callable_id];
    if (callable->kind != SOL_IR_CALLABLE_CAPABILITY || callable->body != SOL_IR_NONE
        || callable->generic_parameters.count != 0
        || callable->effect_parameters.count != 0
        || callable->effect_parameter != SOL_IR_NONE
        || callable->result_authority_kind != SOL_IR_AUTHORITY_NONE
        || callable->effects.count != 1
        || !sol_host_type_supported(ir, callable->result, 0)) return false;
    const SolIrEffect *effect = &ir->effects[callable->effects.offset];
    if (effect->authority_kind != SOL_IR_AUTHORITY_SELF) return false;
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        SolIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (local >= ir->local_count || ir->locals[local].access == SOL_ACCESS_EXCLUSIVE
            || !sol_host_type_supported(ir, ir->locals[local].type, 0)) return false;
    }
    return true;
}

static SolIrCallableId sol_host_find_operation(
    const SolIr *ir,
    SolIrDefinitionId capability,
    const char *name
) {
    if (capability >= ir->definition_count || name == NULL) return SOL_IR_NONE;
    const SolIrDefinition *definition = &ir->definitions[capability];
    SolIrCallableId found = SOL_IR_NONE;
    for (size_t index = 0; index < definition->members.count; ++index) {
        SolIrCallableId callable = ir->members[definition->members.offset + index].callable;
        if (callable < ir->callable_count
            && strcmp(ir->callables[callable].name, name) == 0) {
            if (found != SOL_IR_NONE) return SOL_IR_NONE;
            found = callable;
        }
    }
    return found;
}

SolHostRegistry *sol_host_registry_create(const SolValidatedIr *validated) {
    SolEntrypointView entrypoint;
    if (!sol_validated_ir_entrypoint(validated, &entrypoint)) return NULL;
    const SolIr *ir = &validated->ir;
    const SolIrCallable *callable = &ir->callables[entrypoint.callable];
    if (entrypoint.parameter_count > SOL_HOST_ROOT_LIMIT
        || callable->effects.count > SOL_HOST_OPERATION_LIMIT) return NULL;
    size_t member_count = 0;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        SolEntrypointParameterView parameter;
        if (!sol_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) return NULL;
        size_t count = ir->definitions[parameter.capability_definition].members.count;
        if (count > SOL_HOST_OPERATION_LIMIT - member_count) return NULL;
        member_count += count;
    }
    SolHostRegistry *registry = calloc(1, sizeof(*registry));
    if (registry == NULL) return NULL;
    registry->validated = validated;
    registry->root_count = entrypoint.parameter_count;
    if (registry->root_count != 0) {
        if (registry->root_count > SIZE_MAX / sizeof(*registry->roots)) {
            free(registry);
            return NULL;
        }
        registry->roots = calloc(registry->root_count, sizeof(*registry->roots));
        if (registry->roots == NULL) {
            free(registry);
            return NULL;
        }
    }
    for (size_t index = 0; index < registry->root_count; ++index) {
        SolEntrypointParameterView parameter;
        if (!sol_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) {
            sol_host_registry_free(registry);
            return NULL;
        }
        registry->roots[index].capability = parameter.capability_definition;
    }
    return registry;
}

void sol_host_registry_free(SolHostRegistry *registry) {
    if (registry == NULL) return;
    free(registry->grants);
    free(registry->roots);
    free(registry);
}

bool sol_host_registry_bind_root(SolHostRegistry *registry, size_t parameter) {
    if (registry == NULL || parameter >= registry->root_count) return false;
    if (registry->roots[parameter].bound) {
        sol_host_registry_set_error(registry, "entrypoint capability root is already bound");
        return false;
    }
    registry->roots[parameter].bound = true;
    registry->error[0] = '\0';
    return true;
}

bool sol_host_registry_operation_required(
    const SolHostRegistry *registry,
    size_t parameter,
    const char *operation,
    const char *effect_name
) {
    if (registry == NULL || operation == NULL || effect_name == NULL
        || parameter >= registry->root_count) {
        return false;
    }
    const SolIr *ir = &registry->validated->ir;
    SolIrCallableId member = sol_host_find_operation(
        ir, registry->roots[parameter].capability, operation);
    if (member == SOL_IR_NONE
        || !sol_host_operation_supported_internal(ir, member)) return false;
    SolEntrypointView entrypoint;
    if (!sol_validated_ir_entrypoint(registry->validated, &entrypoint)) return false;
    const SolIrCallable *entry = &ir->callables[entrypoint.callable];
    const SolIrEffect *required
        = &ir->effects[ir->callables[member].effects.offset];
    if (strcmp(required->name, effect_name) != 0) return false;
    SolIrLocalId root = ir->roots[entry->parameters.offset + parameter];
    for (size_t index = 0; index < entry->effects.count; ++index) {
        const SolIrEffect *effect = &ir->effects[entry->effects.offset + index];
        if (effect->authority_kind == SOL_IR_AUTHORITY_LOCAL
            && effect->authority == root
            && strcmp(effect->name, required->name) == 0) return true;
    }
    return false;
}

static bool sol_host_option_text(const SolIr *ir, SolIrTypeId type_id) {
    if (type_id >= ir->type_count) return false;
    const SolIrType *type = &ir->types[type_id];
    return type->kind == SOL_IR_TYPE_OPTION && type->argument_count == 1
        && type->argument_offset < ir->type_id_count
        && ir->type_ids[type->argument_offset] < ir->type_count
        && ir->types[ir->type_ids[type->argument_offset]].kind == SOL_IR_TYPE_TEXT;
}

bool sol_host_registry_profile_required(
    const SolHostRegistry *registry,
    size_t parameter,
    SolHostOperationProfile profile
) {
    if (registry == NULL || parameter >= registry->root_count
        || (int)profile < 0 || profile > SOL_HOST_PROFILE_CONFIGURATION_READ) return false;
    const char *capability = NULL;
    const char *operation = NULL;
    const char *effect = NULL;
    SolIrTypeKind parameter_type = SOL_IR_TYPE_UNIT;
    SolIrTypeKind result_type = SOL_IR_TYPE_UNIT;
    size_t parameter_count = 0;
    bool option_result = false;
    switch (profile) {
        case SOL_HOST_PROFILE_CONSOLE_WRITE:
            capability = "Console";
            operation = "write";
            effect = "console.write";
            parameter_type = SOL_IR_TYPE_TEXT;
            parameter_count = 1;
            break;
        case SOL_HOST_PROFILE_ARGUMENTS_COUNT:
            capability = "Arguments";
            operation = "count";
            effect = "process.arguments.count";
            result_type = SOL_IR_TYPE_INT64;
            break;
        case SOL_HOST_PROFILE_ARGUMENTS_GET:
            capability = "Arguments";
            operation = "get";
            effect = "process.arguments.get";
            parameter_type = SOL_IR_TYPE_INT64;
            parameter_count = 1;
            option_result = true;
            break;
        case SOL_HOST_PROFILE_CONFIGURATION_READ:
            capability = "Configuration";
            operation = "read";
            effect = "configuration.read";
            parameter_type = SOL_IR_TYPE_TEXT;
            parameter_count = 1;
            option_result = true;
            break;
    }
    const SolIr *ir = &registry->validated->ir;
    SolIrDefinitionId owner = registry->roots[parameter].capability;
    if (owner >= ir->definition_count
        || strcmp(ir->definitions[owner].name, capability) != 0) return false;
    SolIrCallableId callable = sol_host_find_operation(ir, owner, operation);
    if (callable == SOL_IR_NONE
        || !sol_host_registry_operation_required(
            registry, parameter, operation, effect)) return false;
    const SolIrCallable *member = &ir->callables[callable];
    if (member->parameters.count != parameter_count || member->result >= ir->type_count
        || (option_result ? !sol_host_option_text(ir, member->result)
            : ir->types[member->result].kind != result_type)) return false;
    if (parameter_count != 0) {
        SolIrLocalId local = ir->roots[member->parameters.offset];
        if (local >= ir->local_count || ir->locals[local].access != SOL_ACCESS_OWNED
            || ir->locals[local].type >= ir->type_count
            || ir->types[ir->locals[local].type].kind != parameter_type) return false;
    }
    return true;
}

bool sol_host_registry_allow(
    SolHostRegistry *registry,
    size_t parameter,
    const char *operation,
    SolHostOperation callback,
    void *context
) {
    if (registry == NULL || operation == NULL || callback == NULL
        || parameter >= registry->root_count) return false;
    if (registry->grant_count >= SOL_HOST_OPERATION_LIMIT) {
        sol_host_registry_set_error(registry, "host operation limit exceeded");
        return false;
    }
    if (!registry->roots[parameter].bound) {
        sol_host_registry_set_error(registry,
            "entrypoint capability root must be bound before allowing operations");
        return false;
    }
    const SolIr *ir = &registry->validated->ir;
    SolIrCallableId callable = sol_host_find_operation(
        ir, registry->roots[parameter].capability, operation);
    if (callable == SOL_IR_NONE
        || !sol_host_operation_supported_internal(ir, callable)) {
        sol_host_registry_set_error(registry,
            "host operation must be a unique bodyless data-only capability member");
        return false;
    }
    for (size_t index = 0; index < registry->grant_count; ++index) {
        if (registry->grants[index].parameter == parameter
            && registry->grants[index].callable == callable) {
            sol_host_registry_set_error(registry, "host operation is already allowed");
            return false;
        }
    }
    if (registry->grant_count == registry->grant_capacity) {
        size_t capacity = registry->grant_capacity == 0 ? 4 : registry->grant_capacity * 2;
        if (capacity < registry->grant_capacity
            || capacity > SIZE_MAX / sizeof(*registry->grants)) {
            sol_host_registry_set_error(registry, "host registry is too large");
            return false;
        }
        SolHostGrant *grants = realloc(registry->grants, capacity * sizeof(*grants));
        if (grants == NULL) {
            sol_host_registry_set_error(registry, "host registry allocation failed");
            return false;
        }
        registry->grants = grants;
        registry->grant_capacity = capacity;
    }
    registry->grants[registry->grant_count++] = (SolHostGrant){
        .parameter = parameter,
        .callable = callable,
        .callback = callback,
        .context = context,
    };
    registry->error[0] = '\0';
    return true;
}

const char *sol_host_registry_error(const SolHostRegistry *registry) {
    return registry == NULL || registry->error[0] == '\0' ? NULL : registry->error;
}

bool sol_validated_ir_entrypoint_exit_status(
    const SolValidatedIr *validated,
    const SolInterpreterResult *result,
    int *status
) {
    SolEntrypointView entrypoint;
    if (result == NULL || status == NULL
        || result->diagnostic.code != SOL_INTERPRETER_OK
        || !sol_validated_ir_entrypoint(validated, &entrypoint)) return false;
    if (entrypoint.result == SOL_ENTRYPOINT_RESULT_UNIT) {
        if (result->value.kind != SOL_INTERPRETER_VALUE_UNIT) return false;
        *status = 0;
        return true;
    }
    if (result->value.kind != SOL_INTERPRETER_VALUE_INT64
        || result->value.as.integer < 0 || result->value.as.integer > 255) return false;
    *status = (int)result->value.as.integer;
    return true;
}

const char *sol_validated_ir_path_at(
    const SolValidatedIr *validated,
    SolCompilationSpan span
) {
    if (validated == NULL) return NULL;
    const SolIr *ir = &validated->ir;
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (span.start >= ir->files[index].aggregate_start
            && span.start < ir->files[index].aggregate_end) {
            return ir->files[index].path;
        }
    }
    return ir->source_path;
}

void sol_validated_ir_free(SolValidatedIr *validated) {
    if (validated == NULL) return;
    free(validated->declaration_items);
    sol_ir_free(&validated->ir);
    free(validated);
}
