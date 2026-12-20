#include "bone/compilation.h"

#include "bone/boundary.h"
#include "bone/contract.h"
#include "bone/contract_view.h"
#include "bone/declaration_index.h"
#include "bone/diagnostic.h"
#include "bone/hir.h"
#include "bone/inspection.h"
#include "bone/interpreter.h"
#include "bone/lexer.h"
#include "bone/package.h"
#include "bone/typecheck.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

#include "validated_ir_internal.h"
#include "ir_text.h"
#include "host_internal.h"

typedef enum {
    BONE_SESSION_EMPTY,
    BONE_SESSION_COMPILED,
    BONE_SESSION_FAILED,
    BONE_SESSION_IR_TAKEN,
} BoneSessionState;

struct BoneCompilationSession {
    BonePackage package;
    BoneDiagnostics diagnostics;
    BoneHirModule hir;
    BoneTypeTable types;
    BoneEffectTable effects;
    BoneContractTable contracts;
    BoneValidatedIr *validated;
    BoneResourceBudget resources;
    BoneSessionState state;
    BoneCompilationOutcome outcome;
    char error[512];
    bool frontend_live;
    /* The directory compile_files names the root's files under, when it is
       not the root: what their paths in boundaries are relative to. */
    char *files_directory;
};

static void bone_compilation_frontend_free(BoneCompilationSession *session) {
    if (!session->frontend_live) return;
    bone_contract_table_free(&session->contracts);
    bone_effect_table_free(&session->effects);
    bone_type_table_free(&session->types);
    bone_hir_module_free(&session->hir);
    bone_diagnostics_free(&session->diagnostics);
    bone_package_free(&session->package);
    session->frontend_live = false;
}

static BoneCompilationOutcome bone_compilation_finish(
    BoneCompilationSession *session,
    BoneCompilationOutcome outcome
) {
    bone_resource_end(&session->resources);
    bone_diagnostics_sort(&session->diagnostics);
    session->outcome = outcome;
    session->state = outcome == BONE_COMPILATION_SUCCEEDED
        ? BONE_SESSION_COMPILED : BONE_SESSION_FAILED;
    return outcome;
}

static void bone_compilation_set_resource_error(BoneCompilationSession *session) {
    const char *failure = bone_resource_failure(&session->resources);
    if (failure != NULL) {
        snprintf(session->error, sizeof(session->error), "%s", failure);
        /* Internal diagnostics raised once a budget is exhausted are symptoms of
           that limit, which the session error reports; keep source diagnostics. */
        BoneDiagnostics *diagnostics = &session->diagnostics;
        size_t kept = 0;
        for (size_t index = 0; index < diagnostics->count; ++index) {
            if (strncmp(diagnostics->items[index].code, "BONE-INTERNAL-", 14) == 0) continue;
            diagnostics->items[kept++] = diagnostics->items[index];
        }
        diagnostics->count = kept;
    } else if (session->error[0] == '\0') {
        snprintf(session->error, sizeof(session->error),
            "compilation stopped because the compiler ran out of memory");
    }
}

static bool bone_compilation_has_internal_diagnostic(
    const BoneDiagnostics *diagnostics
) {
    static const char prefix[] = "BONE-INTERNAL-";
    for (size_t index = 0; index < diagnostics->count; ++index) {
        if (strncmp(diagnostics->items[index].code, prefix,
            sizeof(prefix) - 1) == 0) return true;
    }
    return false;
}

static BoneCompilationOutcome bone_compilation_phase_outcome(
    BoneCompilationSession *session,
    bool completed
) {
    if (bone_resource_failure(&session->resources) != NULL
        || session->diagnostics.allocation_failed
        || bone_compilation_has_internal_diagnostic(&session->diagnostics)) {
        return BONE_COMPILATION_RESOURCE_FAILED;
    }
    if (bone_diagnostics_has_errors(&session->diagnostics)) {
        return BONE_COMPILATION_REJECTED;
    }
    return completed ? BONE_COMPILATION_SUCCEEDED : BONE_COMPILATION_RESOURCE_FAILED;
}

static BoneCompilationOutcome bone_compilation_run(BoneCompilationSession *session) {
    BonePackage *package = &session->package;
    BoneDiagnostics *diagnostics = &session->diagnostics;
    bool completed = !bone_diagnostics_has_errors(diagnostics);

    if (completed && !package->is_directory) {
        completed = bone_hir_lower(
            &package->source, &package->syntax, &session->hir, diagnostics);
    } else if (completed) {
        /* The root package's files, then its dependencies'. */
        size_t file_count = package->file_count + package->dependency_file_count;
        BoneHirFileScope *scopes = NULL;
        if (file_count <= SIZE_MAX / sizeof(*scopes)) {
            scopes = malloc(file_count * sizeof(*scopes));
        }
        if (scopes == NULL && file_count != 0) {
            completed = false;
        } else {
            for (size_t index = 0; index < file_count; ++index) {
                scopes[index] = (BoneHirFileScope){
                    .module_name = package->files[index].module_name,
                    .import_start = package->files[index].import_start,
                    .import_count = package->files[index].import_count,
                    .item_start = package->files[index].item_start,
                    .item_count = package->files[index].item_count,
                    .package = package->files[index].package,
                };
            }
            completed = bone_hir_lower_packages(
                &package->source, &package->syntax, scopes, file_count,
                package->packages, package->package_count, &session->hir, diagnostics);
            free(scopes);
        }
    }
    BoneCompilationOutcome outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome != BONE_COMPILATION_SUCCEEDED) return outcome;
    completed = bone_type_check(
        &package->source, &package->syntax, &session->hir, &session->types,
        diagnostics);
    outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome != BONE_COMPILATION_SUCCEEDED) return outcome;
    completed = bone_boundary_check(package, &session->hir, &session->types, diagnostics);
    outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome != BONE_COMPILATION_SUCCEEDED) return outcome;
    completed = bone_effect_check(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, diagnostics);
    outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome != BONE_COMPILATION_SUCCEEDED) return outcome;
    completed = bone_contract_lower(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, &session->contracts, diagnostics);
    outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome != BONE_COMPILATION_SUCCEEDED) return outcome;
    completed = bone_ir_lower_scoped(
        &package->source, &package->syntax, &session->hir, &session->types,
        &session->effects, &session->contracts,
        package->files, package->file_count + package->dependency_file_count,
        &session->validated->ir, diagnostics);
    return bone_compilation_phase_outcome(session, completed);
}

BoneCompilationSession *bone_compilation_create(void) {
    BoneCompilationLimits limits;
    bone_compilation_limits_default(&limits);
    return bone_compilation_create_with_limits(&limits);
}

BoneCompilationSession *bone_compilation_create_with_limits(
    const BoneCompilationLimits *limits
) {
    if (limits == NULL) return NULL;
    BoneCompilationSession *session = calloc(1, sizeof(*session));
    if (session == NULL) return NULL;
    bone_package_init(&session->package);
    bone_diagnostics_init(&session->diagnostics);
    bone_hir_module_init(&session->hir);
    bone_type_table_init(&session->types);
    bone_effect_table_init(&session->effects);
    bone_contract_table_init(&session->contracts);
    session->frontend_live = true;
    session->state = BONE_SESSION_EMPTY;
    session->outcome = BONE_COMPILATION_INVALID_ARGUMENT;
    session->resources.limits = *limits;
    return session;
}

static bool bone_compilation_begin(BoneCompilationSession *session) {
    if (session == NULL) return false;
    if (session->state != BONE_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return false;
    }
    bone_resource_begin(&session->resources);
    session->validated = malloc(sizeof(*session->validated));
    if (session->validated == NULL) {
        bone_compilation_finish(session, BONE_COMPILATION_RESOURCE_FAILED);
        bone_compilation_set_resource_error(session);
        return false;
    }
    bone_ir_init(&session->validated->ir);
    session->error[0] = '\0';
    return true;
}

BoneCompilationOutcome bone_compilation_compile_path(
    BoneCompilationSession *session,
    const char *path
) {
    if (session == NULL || path == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path must not be null");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != BONE_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (!bone_compilation_begin(session)) {
        return session->outcome;
    }
    if (!bone_package_load(
        &session->package, path, &session->diagnostics, session->error,
        sizeof(session->error)
    )) {
        BoneCompilationOutcome outcome = bone_resource_failure(&session->resources) != NULL
            || session->diagnostics.allocation_failed
            || bone_compilation_has_internal_diagnostic(&session->diagnostics)
            ? BONE_COMPILATION_RESOURCE_FAILED : BONE_COMPILATION_LOAD_FAILED;
        if (outcome == BONE_COMPILATION_RESOURCE_FAILED) {
            bone_compilation_set_resource_error(session);
        }
        return bone_compilation_finish(session, outcome);
    }
    BoneCompilationOutcome outcome = bone_compilation_run(session);
    if (outcome == BONE_COMPILATION_RESOURCE_FAILED) {
        bone_compilation_set_resource_error(session);
    }
    return bone_compilation_finish(session, outcome);
}

BoneCompilationOutcome bone_compilation_compile_files(
    BoneCompilationSession *session,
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
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    for (size_t index = 0; index < count; ++index) {
        if (paths[index] == NULL || texts[index] == NULL) {
            snprintf(session->error, sizeof(session->error),
                "compilation file paths and texts must not be null");
            return BONE_COMPILATION_INVALID_ARGUMENT;
        }
    }
    if (session->state != BONE_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (!bone_compilation_begin(session)) {
        return session->outcome;
    }
    if (!bone_package_load_texts(
        &session->package, root, is_directory, count, paths, texts,
        &session->diagnostics, session->error, sizeof(session->error)
    )) {
        BoneCompilationOutcome outcome = bone_resource_failure(&session->resources) != NULL
            || session->diagnostics.allocation_failed
            || bone_compilation_has_internal_diagnostic(&session->diagnostics)
            ? BONE_COMPILATION_RESOURCE_FAILED : BONE_COMPILATION_LOAD_FAILED;
        if (outcome == BONE_COMPILATION_RESOURCE_FAILED) {
            bone_compilation_set_resource_error(session);
        }
        return bone_compilation_finish(session, outcome);
    }
    if (session->files_directory != NULL && session->package.package_count != 0) {
        BonePackageUnit *root_unit = &session->package.packages[0];
        free(root_unit->load_directory);
        root_unit->load_directory = session->files_directory;
        session->files_directory = NULL;
    }
    BoneCompilationOutcome outcome = bone_compilation_run(session);
    if (outcome == BONE_COMPILATION_RESOURCE_FAILED) {
        bone_compilation_set_resource_error(session);
    }
    return bone_compilation_finish(session, outcome);
}

bool bone_compilation_set_files_directory(BoneCompilationSession *session, const char *directory) {
    if (session == NULL || directory == NULL) return false;
    size_t length = strlen(directory);
    char *copy = malloc(length + 1);
    if (copy == NULL) return false;
    memcpy(copy, directory, length + 1);
    free(session->files_directory);
    session->files_directory = copy;
    return true;
}

BoneCompilationOutcome bone_compilation_compile_text(
    BoneCompilationSession *session,
    const char *path,
    const char *text
) {
    if (session == NULL || path == NULL || text == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path and text must not be null");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    return bone_compilation_compile_source(session, path, text, strlen(text));
}

BoneCompilationOutcome bone_compilation_compile_source(
    BoneCompilationSession *session,
    const char *path,
    const void *bytes,
    size_t length
) {
    if (session == NULL || path == NULL || bytes == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "compilation path and source bytes must not be null");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (length == SIZE_MAX || memchr(bytes, '\0', length) != NULL) {
        snprintf(session->error, sizeof(session->error),
            length == SIZE_MAX ? "compilation source is too large"
                               : "compilation source contains an embedded NUL byte");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != BONE_SESSION_EMPTY) {
        snprintf(session->error, sizeof(session->error),
            "compilation session has already been used");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (!bone_compilation_begin(session)) {
        return session->outcome;
    }
    char *text = malloc(length + 1);
    if (text != NULL) {
        memcpy(text, bytes, length);
        text[length] = '\0';
    }
    const char *const paths[] = {path};
    const char *const texts[] = {text};
    bool completed = text != NULL && bone_package_load_texts(
        &session->package, path, false, 1, paths, texts,
        &session->diagnostics, session->error, sizeof(session->error));
    free(text);
    BoneCompilationOutcome outcome = bone_compilation_phase_outcome(session, completed);
    if (outcome == BONE_COMPILATION_SUCCEEDED) outcome = bone_compilation_run(session);
    if (outcome == BONE_COMPILATION_RESOURCE_FAILED) {
        bone_compilation_set_resource_error(session);
    }
    return bone_compilation_finish(session, outcome);
}

static bool bone_compilation_frontend_available(const BoneCompilationSession *session) {
    return session != NULL && session->state != BONE_SESSION_EMPTY
        && session->state != BONE_SESSION_IR_TAKEN && session->frontend_live;
}

bool bone_compilation_summary(
    const BoneCompilationSession *session,
    BoneCompilationSummary *summary
) {
    if (!bone_compilation_frontend_available(session) || summary == NULL) return false;
    size_t declaration_count = 0;
    for (size_t index = 0; index < session->package.file_count; ++index) {
        declaration_count += session->package.files[index].item_count;
    }
    *summary = (BoneCompilationSummary){
        .path = session->package.path,
        .is_directory = session->package.is_directory,
        .file_count = session->package.file_count,
        .declaration_count = declaration_count,
        .prelude_declaration_count = session->package.syntax.prelude_item_count,
        .diagnostic_count = session->diagnostics.count,
        .hir_definition_count = session->hir.definition_count,
        .hir_file_scope_count = session->hir.file_scope_count,
        .type_definition_count = session->types.definition_count,
        .effect_function_count = session->effects.function_count,
        .contract_obligation_count = session->contracts.obligation_count,
    };
    return true;
}

size_t bone_compilation_diagnostic_count(const BoneCompilationSession *session) {
    return bone_compilation_frontend_available(session)
        ? session->diagnostics.count : 0;
}

bool bone_compilation_diagnostic_at(
    const BoneCompilationSession *session,
    size_t index,
    BoneCompilationDiagnosticView *diagnostic
) {
    if (!bone_compilation_frontend_available(session) || diagnostic == NULL
        || index >= session->diagnostics.count) return false;
    const BoneDiagnostic *entry = &session->diagnostics.items[index];
    *diagnostic = (BoneCompilationDiagnosticView){
        .severity = entry->severity == BONE_SEVERITY_WARNING
            ? BONE_COMPILATION_DIAGNOSTIC_WARNING
            : BONE_COMPILATION_DIAGNOSTIC_ERROR,
        .span = {entry->span.start, entry->span.end},
        .code = entry->code,
        .message = entry->message,
    };
    return true;
}

bool bone_compilation_diagnostics_render_human(
    FILE *stream,
    const BoneCompilationSession *session
) {
    if (stream == NULL || !bone_compilation_frontend_available(session)) return false;
    bone_package_diagnostics_render_human(
        stream, &session->package, &session->diagnostics);
    return ferror(stream) == 0;
}

bool bone_compilation_diagnostics_render_json(
    FILE *stream,
    const BoneCompilationSession *session
) {
    if (stream == NULL || !bone_compilation_frontend_available(session)) return false;
    bone_package_diagnostics_render_json(
        stream, &session->package, &session->diagnostics);
    return ferror(stream) == 0;
}

bool bone_compilation_inspection_render(
    FILE *stream,
    const BoneCompilationSession *session
) {
    return stream != NULL && session != NULL
        && session->state == BONE_SESSION_COMPILED && session->frontend_live
        && bone_inspection_render(stream, &session->package, &session->hir,
            &session->types, &session->effects, &session->contracts,
            &session->diagnostics);
}

bool bone_compilation_ir_text_render(
    FILE *stream,
    const BoneCompilationSession *session,
    bool with_prelude
) {
    return stream != NULL && session != NULL
        && session->state == BONE_SESSION_COMPILED && session->frontend_live
        && bone_ir_text_render(stream, &session->validated->ir, &session->package.syntax,
            &session->hir, with_prelude);
}

bool bone_compilation_contract_view_render(
    const BoneCompilationSession *session,
    const BoneContractViewOptions *options,
    BoneContractView *view
) {
    if (view == NULL || session == NULL || session->state != BONE_SESSION_COMPILED
        || !session->frontend_live) return false;
    BoneDeclarationIndex index;
    bone_declaration_index_init(&index);
    bool complete = bone_declaration_index_build(&index, &session->package, &session->hir)
        && bone_contract_view_render(&index, &session->package, options, view);
    bone_declaration_index_free(&index);
    return complete;
}

BoneBoundaryMeaning *bone_compilation_boundary_meaning(const BoneCompilationSession *session) {
    if (session == NULL || session->state != BONE_SESSION_COMPILED || !session->frontend_live) {
        return NULL;
    }
    return bone_boundary_meaning(&session->package, &session->hir);
}

bool bone_compilation_boundary_held_names(
    const BoneCompilationSession *session,
    BoneHeldName **held,
    size_t *count
) {
    if (session == NULL || session->state != BONE_SESSION_COMPILED || !session->frontend_live) {
        return false;
    }
    return bone_boundary_held_names(&session->package, &session->hir, &session->types, held, count);
}

bool bone_compilation_declaration_index(
    const BoneCompilationSession *session,
    BoneDeclarationIndex *index
) {
    return index != NULL && session != NULL
        && session->state == BONE_SESSION_COMPILED && session->frontend_live
        && bone_declaration_index_build(index, &session->package, &session->hir);
}

const BoneValidatedIr *bone_compilation_program(const BoneCompilationSession *session) {
    return session == NULL || session->state != BONE_SESSION_COMPILED
        ? NULL : session->validated;
}

const char *bone_compilation_error(const BoneCompilationSession *session) {
    return session == NULL || session->error[0] == '\0' ? NULL : session->error;
}

const char *bone_compilation_resource_limit(const BoneCompilationSession *session) {
    return session == NULL ? NULL : bone_resource_failure(&session->resources);
}

BoneCompilationOutcome bone_compilation_take_ir(
    BoneCompilationSession *session, BoneValidatedIr **validated
) {
    if (session == NULL || validated == NULL) {
        if (session != NULL) snprintf(session->error, sizeof(session->error),
            "validated IR output must not be null");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (*validated != NULL) {
        snprintf(session->error, sizeof(session->error),
            "validated IR output must be null");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    if (session->state != BONE_SESSION_COMPILED || session->validated == NULL) {
        snprintf(session->error, sizeof(session->error),
            "validated IR is available exactly once after successful compilation");
        return BONE_COMPILATION_INVALID_ARGUMENT;
    }
    *validated = session->validated;
    session->validated = NULL;
    bone_compilation_frontend_free(session);
    session->state = BONE_SESSION_IR_TAKEN;
    session->outcome = BONE_COMPILATION_SUCCEEDED;
    return BONE_COMPILATION_SUCCEEDED;
}

bool bone_compilation_package(const BoneCompilationSession *session, const char **root,
    bool *is_directory, size_t *file_count) {
    if (session == NULL || !session->frontend_live || session->package.path == NULL) {
        return false;
    }
    *root = session->package.path;
    *is_directory = session->package.is_directory;
    *file_count = session->package.file_count;
    return true;
}

bool bone_compilation_package_file(const BoneCompilationSession *session, size_t index,
    const char **path, const char **text, size_t *length) {
    if (session == NULL || !session->frontend_live || index >= session->package.file_count) {
        return false;
    }
    const BonePackageFile *file = &session->package.files[index];
    *path = file->path;
    *text = file->source.text;
    *length = file->source.length;
    return true;
}

void bone_compilation_free(BoneCompilationSession *session) {
    if (session != NULL) free(session->files_directory);
    if (session == NULL) return;
    bone_compilation_frontend_free(session);
    bone_validated_ir_free(session->validated);
    free(session);
}

size_t bone_validated_ir_definition_count(const BoneValidatedIr *validated) {
    return validated == NULL ? 0 : validated->ir.definition_count;
}

size_t bone_validated_ir_file_count(const BoneValidatedIr *validated) {
    return validated == NULL ? 0 : validated->ir.file_count;
}

bool bone_validated_ir_definition_at(
    const BoneValidatedIr *validated,
    size_t index,
    BoneValidatedDefinitionView *definition
) {
    if (validated == NULL || definition == NULL
        || index >= validated->ir.definition_count) return false;
    const BoneIrDefinition *entry = &validated->ir.definitions[index];
    *definition = (BoneValidatedDefinitionView){
        .kind = (BoneValidatedDefinitionKind)entry->kind,
        .callable = entry->callable,
        .span = {entry->span.start, entry->span.end},
        .name = entry->name,
        .is_entrypoint = entry->is_entrypoint,
        .in_dependency = entry->in_dependency,
    };
    return true;
}

bool bone_validated_ir_entrypoint(
    const BoneValidatedIr *validated,
    BoneEntrypointView *entrypoint
) {
    if (validated == NULL || entrypoint == NULL) return false;
    const BoneIr *ir = &validated->ir;
    for (size_t index = 0; index < ir->definition_count; ++index) {
        const BoneIrDefinition *definition = &ir->definitions[index];
        if (!definition->is_entrypoint) continue;
        const BoneIrCallable *callable = &ir->callables[definition->callable];
        *entrypoint = (BoneEntrypointView){
            .definition = index,
            .callable = definition->callable,
            .parameter_count = callable->parameters.count,
            .result = ir->types[callable->result].kind == BONE_IR_TYPE_UNIT
                ? BONE_ENTRYPOINT_RESULT_UNIT : BONE_ENTRYPOINT_RESULT_INT64,
            .span = {definition->span.start, definition->span.end},
            .name = definition->name,
        };
        return true;
    }
    return false;
}

bool bone_validated_ir_entrypoint_parameter_at(
    const BoneValidatedIr *validated,
    size_t index,
    BoneEntrypointParameterView *parameter
) {
    BoneEntrypointView entrypoint;
    if (parameter == NULL || !bone_validated_ir_entrypoint(validated, &entrypoint)
        || index >= entrypoint.parameter_count) return false;
    const BoneIr *ir = &validated->ir;
    if (entrypoint.callable >= ir->callable_count) return false;
    const BoneIrCallable *callable = &ir->callables[entrypoint.callable];
    if (callable->parameters.offset > ir->root_count
        || callable->parameters.count > ir->root_count - callable->parameters.offset)
        return false;
    BoneIrLocalId local_id = ir->roots[callable->parameters.offset + index];
    if (local_id >= ir->local_count) return false;
    const BoneIrLocal *local = &ir->locals[local_id];
    if (local->owner != callable->owner || local->kind != BONE_IR_LOCAL_PARAMETER
        || local->access != BONE_ACCESS_OWNED || local->type >= ir->type_count) return false;
    *parameter = (BoneEntrypointParameterView){
        .capability_definition = SIZE_MAX,
        .name = local->name,
    };
    const BoneIrType *type = &ir->types[local->type];
    if (type->kind == BONE_IR_TYPE_NOMINAL && type->definition < ir->definition_count
        && ir->definitions[type->definition].kind == BONE_IR_DEFINITION_CAPABILITY) {
        parameter->capability_definition = type->definition;
        parameter->capability = ir->definitions[type->definition].name;
    }
    return true;
}

static void bone_host_registry_set_error(BoneHostRegistry *registry, const char *message) {
    if (registry != NULL) {
        (void)snprintf(registry->error, sizeof(registry->error), "%s", message);
    }
}

/* Data a host can build and read: Int64, Bool, Text, Bytes, (), and tuples,
   lists, Options, records and enums of those. */
static bool bone_host_type_supported(const BoneIr *ir, BoneIrTypeId id, size_t depth) {
    if (id >= ir->type_count || depth > ir->type_count) return false;
    const BoneIrType *type = &ir->types[id];
    if (type->kind == BONE_IR_TYPE_INT64 || type->kind == BONE_IR_TYPE_BOOL
        || type->kind == BONE_IR_TYPE_TEXT || type->kind == BONE_IR_TYPE_UNIT
        || bone_ir_type_is_bytes(ir, id)) return true;
    if (type->kind == BONE_IR_TYPE_TUPLE) {
        for (size_t index = 0; index < type->argument_count; ++index) {
            if (!bone_host_type_supported(ir, ir->type_ids[type->argument_offset + index],
                    depth + 1)) return false;
        }
        return true;
    }
    BoneIrTypeId element = BONE_IR_NONE;
    if (bone_ir_type_option_payload(ir, id, &element)
        || bone_ir_type_list_element(ir, id, &element)) {
        return bone_host_type_supported(ir, element, depth + 1);
    }
    if (type->kind != BONE_IR_TYPE_NOMINAL || type->argument_count != 0
        || type->definition >= ir->definition_count) return false;
    const BoneIrDefinition *definition = &ir->definitions[type->definition];
    if (definition->generic_parameters.count != 0) return false;
    if (definition->kind == BONE_IR_DEFINITION_RECORD
        && definition->intrinsic == BONE_INTRINSIC_NONE) {
        for (size_t index = 0; index < definition->fields.count; ++index) {
            if (!bone_host_type_supported(ir,
                    ir->fields[definition->fields.offset + index].type, depth + 1)) return false;
        }
        return true;
    }
    if (definition->kind == BONE_IR_DEFINITION_ENUM) {
        for (size_t variant = 0; variant < definition->variants.count; ++variant) {
            BoneIrSlice fields = ir->variants[definition->variants.offset + variant].fields;
            for (size_t index = 0; index < fields.count; ++index) {
                if (!bone_host_type_supported(ir, ir->fields[fields.offset + index].type,
                        depth + 1)) return false;
            }
        }
        return true;
    }
    return false;
}

/* The capability a host operation mints, or BONE_IR_NONE when it returns data. */
BoneIrDefinitionId bone_host_operation_mints(const BoneIr *ir, BoneIrCallableId callable_id) {
    const BoneIrCallable *callable = &ir->callables[callable_id];
    if (callable->result_authority_kind != BONE_IR_AUTHORITY_SELF
        || callable->result >= ir->type_count
        || ir->types[callable->result].kind != BONE_IR_TYPE_NOMINAL
        || ir->types[callable->result].definition >= ir->definition_count
        || ir->definitions[ir->types[callable->result].definition].kind
            != BONE_IR_DEFINITION_CAPABILITY) return BONE_IR_NONE;
    return ir->types[callable->result].definition;
}

bool bone_host_operation_supported_internal(
    const BoneIr *ir,
    BoneIrCallableId callable_id
) {
    if (callable_id >= ir->callable_count) return false;
    const BoneIrCallable *callable = &ir->callables[callable_id];
    if (callable->kind != BONE_IR_CALLABLE_CAPABILITY || callable->body != BONE_IR_NONE
        || callable->generic_parameters.count != 0
        || callable->effect_parameters.count != 0
        || callable->effect_parameter != BONE_IR_NONE) return false;
    if (bone_host_operation_mints(ir, callable_id) == BONE_IR_NONE
        && (callable->result_authority_kind != BONE_IR_AUTHORITY_NONE
            || !bone_host_type_supported(ir, callable->result, 0))) return false;
    for (size_t index = 0; index < callable->effects.count; ++index) {
        const BoneIrEffect *effect = &ir->effects[callable->effects.offset + index];
        if (effect->error_type != BONE_IR_NONE
            ? !bone_host_type_supported(ir, effect->error_type, 0)
            : effect->authority_kind != BONE_IR_AUTHORITY_SELF) return false;
    }
    for (size_t index = 0; index < callable->parameters.count; ++index) {
        BoneIrLocalId local = ir->roots[callable->parameters.offset + index];
        if (local >= ir->local_count || ir->locals[local].access == BONE_ACCESS_EXCLUSIVE
            || !bone_host_type_supported(ir, ir->locals[local].type, 0)) return false;
    }
    return true;
}

static BoneIrCallableId bone_host_find_operation(
    const BoneIr *ir,
    BoneIrDefinitionId capability,
    const char *name
) {
    if (capability >= ir->definition_count || name == NULL) return BONE_IR_NONE;
    const BoneIrDefinition *definition = &ir->definitions[capability];
    BoneIrCallableId found = BONE_IR_NONE;
    for (size_t index = 0; index < definition->members.count; ++index) {
        BoneIrCallableId callable = ir->members[definition->members.offset + index].callable;
        if (callable < ir->callable_count
            && strcmp(ir->callables[callable].name, name) == 0) {
            if (found != BONE_IR_NONE) return BONE_IR_NONE;
            found = callable;
        }
    }
    return found;
}

BoneHostRegistry *bone_host_registry_create(const BoneValidatedIr *validated) {
    BoneEntrypointView entrypoint;
    if (!bone_validated_ir_entrypoint(validated, &entrypoint)) return NULL;
    const BoneIr *ir = &validated->ir;
    const BoneIrCallable *callable = &ir->callables[entrypoint.callable];
    if (entrypoint.parameter_count > BONE_HOST_ROOT_LIMIT
        || callable->effects.count > BONE_HOST_OPERATION_LIMIT) return NULL;
    size_t member_count = 0;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        BoneEntrypointParameterView parameter;
        if (!bone_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) return NULL;
        if (parameter.capability == NULL) continue;
        size_t count = ir->definitions[parameter.capability_definition].members.count;
        if (count > BONE_HOST_OPERATION_LIMIT - member_count) return NULL;
        member_count += count;
    }
    BoneHostRegistry *registry = calloc(1, sizeof(*registry));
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
        BoneEntrypointParameterView parameter;
        if (!bone_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) {
            bone_host_registry_free(registry);
            return NULL;
        }
        registry->roots[index].capability = parameter.capability == NULL
            ? BONE_IR_NONE : parameter.capability_definition;
        bone_interpreter_value_init(&registry->roots[index].input);
    }
    return registry;
}

void bone_host_registry_free(BoneHostRegistry *registry) {
    if (registry == NULL) return;
    for (size_t index = 0; index < registry->root_count; ++index) {
        bone_interpreter_value_free(&registry->roots[index].input);
    }
    free(registry->grants);
    free(registry->roots);
    free(registry);
}

bool bone_host_registry_bind_root(BoneHostRegistry *registry, size_t parameter) {
    if (registry == NULL || parameter >= registry->root_count
        || registry->roots[parameter].capability == BONE_IR_NONE) return false;
    if (registry->roots[parameter].bound) {
        bone_host_registry_set_error(registry, "entrypoint capability root is already bound");
        return false;
    }
    registry->roots[parameter].bound = true;
    registry->error[0] = '\0';
    return true;
}

static bool bone_host_registry_add(
    BoneHostRegistry *registry,
    size_t parameter,
    BoneIrDefinitionId capability,
    const char *operation,
    BoneHostOperation callback,
    void *context
) {
    if (registry->grant_count >= BONE_HOST_OPERATION_LIMIT) {
        bone_host_registry_set_error(registry, "host operation limit exceeded");
        return false;
    }
    const BoneIr *ir = &registry->validated->ir;
    BoneIrCallableId callable = bone_host_find_operation(ir, capability, operation);
    if (callable == BONE_IR_NONE
        || !bone_host_operation_supported_internal(ir, callable)) {
        bone_host_registry_set_error(registry,
            "host operation must be a unique bodyless data-only capability member");
        return false;
    }
    for (size_t index = 0; index < registry->grant_count; ++index) {
        if (registry->grants[index].parameter == parameter
            && registry->grants[index].callable == callable) {
            bone_host_registry_set_error(registry, "host operation is already allowed");
            return false;
        }
    }
    if (registry->grant_count == registry->grant_capacity) {
        size_t capacity = registry->grant_capacity == 0 ? 4 : registry->grant_capacity * 2;
        if (capacity < registry->grant_capacity
            || capacity > SIZE_MAX / sizeof(*registry->grants)) {
            bone_host_registry_set_error(registry, "host registry is too large");
            return false;
        }
        BoneHostGrant *grants = realloc(registry->grants, capacity * sizeof(*grants));
        if (grants == NULL) {
            bone_host_registry_set_error(registry, "host registry allocation failed");
            return false;
        }
        registry->grants = grants;
        registry->grant_capacity = capacity;
    }
    registry->grants[registry->grant_count++] = (BoneHostGrant){
        .parameter = parameter,
        .callable = callable,
        .callback = callback,
        .context = context,
    };
    registry->error[0] = '\0';
    return true;
}

bool bone_host_registry_allow(
    BoneHostRegistry *registry,
    size_t parameter,
    const char *operation,
    BoneHostOperation callback,
    void *context
) {
    if (registry == NULL || operation == NULL || callback == NULL
        || parameter >= registry->root_count) return false;
    if (!registry->roots[parameter].bound) {
        bone_host_registry_set_error(registry,
            "entrypoint capability root must be bound before allowing operations");
        return false;
    }
    return bone_host_registry_add(registry, parameter, registry->roots[parameter].capability,
        operation, callback, context);
}

bool bone_host_registry_allow_minted(
    BoneHostRegistry *registry,
    size_t definition,
    const char *operation,
    BoneHostOperation callback,
    void *context
) {
    if (registry == NULL || operation == NULL || callback == NULL
        || definition >= registry->validated->ir.definition_count
        || registry->validated->ir.definitions[definition].kind
            != BONE_IR_DEFINITION_CAPABILITY) return false;
    return bone_host_registry_add(registry, BONE_HOST_MINTED, definition, operation,
        callback, context);
}

const char *bone_host_registry_error(const BoneHostRegistry *registry) {
    return registry == NULL || registry->error[0] == '\0' ? NULL : registry->error;
}

bool bone_validated_ir_entrypoint_exit_status(
    const BoneValidatedIr *validated,
    const BoneInterpreterResult *result,
    int *status
) {
    BoneEntrypointView entrypoint;
    if (result == NULL || status == NULL
        || result->diagnostic.code != BONE_INTERPRETER_OK
        || !bone_validated_ir_entrypoint(validated, &entrypoint)) return false;
    if (entrypoint.result == BONE_ENTRYPOINT_RESULT_UNIT) {
        if (result->value.kind != BONE_INTERPRETER_VALUE_UNIT) return false;
        *status = 0;
        return true;
    }
    if (result->value.kind != BONE_INTERPRETER_VALUE_INT64
        || result->value.as.integer < 0 || result->value.as.integer > 255) return false;
    *status = (int)result->value.as.integer;
    return true;
}

const char *bone_validated_ir_path_at(
    const BoneValidatedIr *validated,
    BoneCompilationSpan span
) {
    if (validated == NULL) return NULL;
    const BoneIr *ir = &validated->ir;
    for (size_t index = 0; index < ir->file_count; ++index) {
        if (span.start >= ir->files[index].aggregate_start
            && span.start < ir->files[index].aggregate_end) {
            return ir->files[index].path;
        }
    }
    return ir->source_path;
}

void bone_validated_ir_free(BoneValidatedIr *validated) {
    if (validated == NULL) return;
    bone_ir_free(&validated->ir);
    free(validated);
}
