#include "sol/compilation.h"
#include "sol/interpreter.h"

#include <stdint.h>
#include <stdio.h>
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

static bool has_code(const SolCompilationSession *session, const char *code) {
    size_t count = sol_compilation_diagnostic_count(session);
    for (size_t index = 0; index < count; ++index) {
        SolCompilationDiagnosticView diagnostic;
        if (sol_compilation_diagnostic_at(session, index, &diagnostic)
            && strcmp(diagnostic.code, code) == 0) return true;
    }
    return false;
}

typedef struct {
    bool invoked;
    const SolIr *escaped;
} HostProbe;

typedef struct {
    size_t calls;
    char output[128];
    size_t output_length;
    SolHostValue configuration_value;
    bool fail_console;
} SafeHost;

static bool probe_host(void *context, const SolIr *ir,
    SolIrCallableId operation, void *root,
    const SolInterpreterValue *private_source,
    const SolInterpreterValue *arguments, size_t argument_count,
    SolInterpreterValue *result, SolInterpreterHostFailure *failure) {
    HostProbe *probe = context;
    probe->invoked = true;
    probe->escaped = ir;
    (void)operation;
    (void)root;
    (void)private_source;
    (void)arguments;
    (void)argument_count;
    (void)result;
    (void)failure;
    return false;
}

static bool safe_console(void *context, const SolHostValue *arguments,
    size_t argument_count, SolHostValue *result,
    SolInterpreterHostFailure *failure) {
    SafeHost *host = context;
    ++host->calls;
    if (host->fail_console) {
        static const char message[] = "console unavailable";
        failure->bytes = message;
        failure->length = sizeof(message) - 1;
        return false;
    }
    if (argument_count != 1 || arguments[0].kind != SOL_HOST_VALUE_TEXT
        || arguments[0].as.text.length > sizeof(host->output) - host->output_length) {
        return false;
    }
    memcpy(host->output + host->output_length,
        arguments[0].as.text.bytes, arguments[0].as.text.length);
    host->output_length += arguments[0].as.text.length;
    result->kind = SOL_HOST_VALUE_UNIT;
    return true;
}

static bool safe_configuration(void *context,
    const SolHostValue *arguments, size_t argument_count,
    SolHostValue *result, SolInterpreterHostFailure *failure) {
    SafeHost *host = context;
    (void)failure;
    ++host->calls;
    if (argument_count != 1 || arguments[0].kind != SOL_HOST_VALUE_TEXT) {
        return false;
    }
    result->kind = SOL_HOST_VALUE_OPTION;
    result->as.option.value = &host->configuration_value;
    return true;
}

static bool safe_wrong_result(void *context, const SolHostValue *arguments,
    size_t argument_count, SolHostValue *result,
    SolInterpreterHostFailure *failure) {
    SafeHost *host = context;
    (void)arguments;
    (void)failure;
    ++host->calls;
    if (argument_count != 0) return false;
    result->kind = SOL_HOST_VALUE_BOOL;
    result->as.boolean = true;
    return true;
}

static bool safe_alias_result(void *context, const SolHostValue *arguments,
    size_t argument_count, SolHostValue *result,
    SolInterpreterHostFailure *failure) {
    SafeHost *host = context;
    (void)failure;
    ++host->calls;
    if (argument_count != 1) return false;
    *result = arguments[0];
    return true;
}

static SolIrCallableId callable(const SolValidatedIr *validated, const char *name) {
    size_t count = sol_validated_ir_definition_count(validated);
    for (size_t index = 0; index < count; ++index) {
        SolValidatedDefinitionView definition;
        if (sol_validated_ir_definition_at(validated, index, &definition)
            && strcmp(definition.name, name) == 0) return definition.callable;
    }
    return SOL_IR_NONE;
}

/* The summary of a package that declares no contracts of its own, so that
   counts that include the prelude can be compared without pinning them. */
static SolCompilationSummary baseline_summary(void) {
    SolCompilationSummary summary = {0};
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "baseline.sol",
        "module baseline\n"
        "function zero() -> Int64 effects { pure } { return 0 }\n")
        == SOL_COMPILATION_SUCCEEDED);
    CHECK(sol_compilation_summary(session, &summary));
    sol_compilation_free(session);
    return summary;
}

static void test_text_success_and_transfer(void) {
    static const char source[] =
        "module compilation_api\n"
        "@entry public function answer() -> Int64 effects { pure } { return 42 }\n"
        "test \"answer works\" { answer() == 42 }\n";
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    SolCompilationSummary summary;
    CHECK(!sol_compilation_summary(session, &summary));
    CHECK(sol_compilation_error(session) == NULL);
    CHECK(sol_compilation_compile_text(session, "memory.sol", source)
        == SOL_COMPILATION_SUCCEEDED);

    CHECK(sol_compilation_summary(session, &summary));
    CHECK(summary.file_count == 1);
    CHECK(!summary.is_directory);
    CHECK(strcmp(summary.path, "memory.sol") == 0);
    CHECK(summary.declaration_count == 2);
    CHECK(summary.prelude_declaration_count != 0);
    size_t compiled_declarations = 2 + summary.prelude_declaration_count;
    CHECK(summary.hir_definition_count == compiled_declarations);
    CHECK(summary.type_definition_count == compiled_declarations);
    CHECK(summary.effect_function_count == compiled_declarations);
    /* The package itself adds no contract obligations; the prelude's own
       contract clauses are counted in both summaries. */
    CHECK(summary.contract_obligation_count
        == baseline_summary().contract_obligation_count);
    CHECK(summary.diagnostic_count == 0);
    CHECK(sol_compilation_diagnostic_count(session) == 0);
    SolCompilationDiagnosticView diagnostic;
    CHECK(!sol_compilation_diagnostic_at(session, 0, &diagnostic));
    FILE *inspection = tmpfile();
    CHECK(inspection != NULL);
    if (inspection != NULL) {
        CHECK(sol_compilation_inspection_render(inspection, session));
        CHECK(fclose(inspection) == 0);
    }

    CHECK(sol_compilation_compile_text(session, "other.sol", source)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    CHECK(validated != NULL);
    CHECK(!sol_compilation_summary(session, &summary));
    SolValidatedIr *second = validated;
    CHECK(sol_compilation_take_ir(session, &second) == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(second == validated);
    CHECK(sol_compilation_error(session) != NULL);
    sol_compilation_free(session);

    /* The package's two definitions come first, the prelude's after them. */
    CHECK(sol_validated_ir_definition_count(validated) == compiled_declarations);
    SolValidatedDefinitionView definition;
    CHECK(sol_validated_ir_definition_at(validated, 0, &definition));
    CHECK(definition.kind == SOL_VALIDATED_DEFINITION_FUNCTION);
    CHECK(strcmp(definition.name, "answer") == 0);
    CHECK(definition.is_entrypoint);
    CHECK(sol_validated_ir_path_at(validated, definition.span) != NULL);
    CHECK(sol_validated_ir_file_count(validated) == 1);
    SolInterpreterRequest request = {
        .ir = NULL,
        .callable = callable(validated, "answer"),
        .definition = SOL_IR_NONE,
    };
    SolInterpreterResult result;
    CHECK(sol_validated_ir_interpret(validated, &request, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64);
    CHECK(result.value.as.integer == 42);
    SolEntrypointView entrypoint;
    CHECK(sol_validated_ir_entrypoint(validated, &entrypoint));
    CHECK(entrypoint.definition == 0);
    CHECK(entrypoint.callable == request.callable);
    CHECK(entrypoint.parameter_count == 0);
    CHECK(entrypoint.result == SOL_ENTRYPOINT_RESULT_INT64);
    CHECK(strcmp(entrypoint.name, "answer") == 0);
    int status = -1;
    CHECK(sol_validated_ir_entrypoint_exit_status(validated, &result, &status));
    CHECK(status == 42);
    result.value.as.integer = 256;
    CHECK(!sol_validated_ir_entrypoint_exit_status(validated, &result, &status));
    result.value.as.integer = 42;
    result.diagnostic.code = SOL_INTERPRETER_PANIC;
    CHECK(!sol_validated_ir_entrypoint_exit_status(validated, &result, &status));
    result.diagnostic.code = SOL_INTERPRETER_OK;
    sol_interpreter_result_free(&result);

    HostProbe probe = {0};
    request.host_operation = probe_host;
    request.host_context = &probe;
    CHECK(!sol_validated_ir_interpret(validated, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(strstr(result.diagnostic.message,
        "do not expose raw IR host callbacks") != NULL);
    CHECK(!probe.invoked);
    CHECK(probe.escaped == NULL);
    sol_interpreter_result_free(&result);
    request.host_operation = NULL;
    request.host_context = NULL;

    request.callable = callable(validated, "answer works");
    request.test_entry = true;
    CHECK(sol_validated_ir_interpret(validated, &request, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_BOOL);
    CHECK(result.value.as.boolean);
    sol_interpreter_result_free(&result);
    sol_validated_ir_free(validated);
    CHECK(sol_validated_ir_definition_count(NULL) == 0);
    CHECK(sol_validated_ir_file_count(NULL) == 0);
    CHECK(!sol_validated_ir_definition_at(NULL, 0, &definition));
    CHECK(!sol_validated_ir_entrypoint(NULL, &entrypoint));
    SolEntrypointParameterView parameter;
    CHECK(!sol_validated_ir_entrypoint_parameter_at(NULL, 0, &parameter));
    CHECK(!sol_validated_ir_entrypoint_exit_status(NULL, &result, &status));
    CHECK(sol_validated_ir_path_at(NULL, (SolCompilationSpan){0}) == NULL);
    CHECK(!sol_validated_ir_interpret(NULL, &request, &result));
    sol_interpreter_result_free(&result);
    sol_validated_ir_free(NULL);
}

static void check_rejected(const char *source, const char *code) {
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "rejected.sol", source)
        == SOL_COMPILATION_REJECTED);
    SolCompilationSummary summary;
    CHECK(sol_compilation_summary(session, &summary));
    CHECK(summary.file_count == 1);
    CHECK(summary.diagnostic_count != 0);
    CHECK(has_code(session, code));
    SolCompilationDiagnosticView diagnostic;
    CHECK(sol_compilation_diagnostic_at(session, 0, &diagnostic));
    CHECK(diagnostic.code != NULL);
    CHECK(diagnostic.message != NULL);
    FILE *rendered = tmpfile();
    CHECK(rendered != NULL);
    if (rendered != NULL) {
        CHECK(sol_compilation_diagnostics_render_human(rendered, session));
        CHECK(sol_compilation_diagnostics_render_json(rendered, session));
        CHECK(!sol_compilation_inspection_render(rendered, session));
        CHECK(fclose(rendered) == 0);
    }
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(validated == NULL);
    SolValidatedIr *unchanged = (SolValidatedIr *)(uintptr_t)1;
    CHECK(sol_compilation_take_ir(session, &unchanged)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(unchanged == (SolValidatedIr *)(uintptr_t)1);
    sol_compilation_free(session);
}

static size_t code_count(const SolCompilationSession *session, const char *code) {
    size_t count = sol_compilation_diagnostic_count(session);
    size_t found = 0;
    for (size_t index = 0; index < count; ++index) {
        SolCompilationDiagnosticView diagnostic;
        if (sol_compilation_diagnostic_at(session, index, &diagnostic)
            && strcmp(diagnostic.code, code) == 0) ++found;
    }
    return found;
}

/* Compiles main beside a library module; returns the session for inspection. */
static SolCompilationSession *compile_with_library(const char *main, SolCompilationOutcome expected) {
    static const char library[] =
        "module bank.account\n"
        "public record Account { balance: Int64 }\n"
        "public function opened() -> Account effects { pure } { return Account { balance = 1 } }\n"
        "function audit() -> Int64 effects { pure } { return 0 }\n";
    const char *paths[] = {"pkg/account.sol", "pkg/main.sol"};
    const char *texts[] = {library, main};
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_files(session, "pkg", true, 2, paths, texts) == expected);
    return session;
}

/* A grouped import means one `use` per name, with the same diagnostics. */
static void test_grouped_imports(void) {
    SolCompilationSession *session = compile_with_library(
        "module bank.main\n"
        "use bank.account.{\n    Account,\n    opened,\n}\n"
        "function balance() -> Int64 effects { pure } { return opened().balance }\n",
        SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);

    session = compile_with_library("module bank.main\nuse bank.account.{}\n",
        SOL_COMPILATION_REJECTED);
    CHECK(has_code(session, "SOL-PARSE-001"));
    sol_compilation_free(session);

    session = compile_with_library("module bank.main\nuse bank.account.{opened, opened}\n",
        SOL_COMPILATION_REJECTED);
    CHECK(code_count(session, "SOL-RESOLVE-011") == 1);
    sol_compilation_free(session);

    session = compile_with_library("module bank.main\nuse bank.account.{Account, missing}\n",
        SOL_COMPILATION_REJECTED);
    CHECK(code_count(session, "SOL-RESOLVE-009") == 1);
    CHECK(sol_compilation_diagnostic_count(session) == 1);
    sol_compilation_free(session);

    session = compile_with_library("module bank.main\nuse bank.account.{audit, opened}\n",
        SOL_COMPILATION_REJECTED);
    CHECK(code_count(session, "SOL-RESOLVE-010") == 1);
    CHECK(sol_compilation_diagnostic_count(session) == 1);
    sol_compilation_free(session);

    /* An unknown module is reported once for the group. */
    session = compile_with_library("module bank.main\nuse bank.ledger.{Entry, post}\n",
        SOL_COMPILATION_REJECTED);
    CHECK(code_count(session, "SOL-RESOLVE-008") == 1);
    sol_compilation_free(session);
}

static void test_rejections_and_failure_teardown(void) {
    check_rejected(
        "record MissingModule { value: Int64 }\n",
        "SOL-PARSE-004");
    check_rejected(
        "module type_error\n"
        "function bad() -> Int64 { return true + 1 }\n",
        "SOL-TYPE-002");
    check_rejected(
        "module effect_error\n"
        "function impure() -> Int64 effects { panic } { return 1 }\n"
        "function bad() -> Int64 effects { pure } { return impure() }\n",
        "SOL-EFFECT-002");
    check_rejected(
        "module ownership_error\n"
        "capability Clock { function read() -> Int64 effects { pure } }\n"
        "function bad(clock: capability Clock) -> Int64 effects { pure } {\n"
        "  let alias = clock\n"
        "  return clock.read()\n"
        "}\n",
        "SOL-OWNERSHIP-001");
    check_rejected(
        "module duplicate_entry\n"
        "@entry public function first() -> () effects { pure } { () }\n"
        "@entry public function second() -> Int64 effects { pure } { return 0 }\n",
        "SOL-ENTRY-002");
    check_rejected(
        "module private_entry\n"
        "@entry function run() -> () effects { pure } { () }\n",
        "SOL-ENTRY-001");
    check_rejected(
        "module generic_entry\n"
        "@entry public function run<T>() -> () effects { pure } { () }\n",
        "SOL-ENTRY-001");
    check_rejected(
        "module function_parameter\n"
        "@entry public function run(value: function(Int64) -> Int64 effects { pure }) "
        "-> () effects { pure } { () }\n",
        "SOL-ENTRY-003");
    check_rejected(
        "module bad_result\n"
        "@entry public function run() -> Bool effects { pure } { true }\n",
        "SOL-ENTRY-003");
    check_rejected(
        "module borrowed_parameter\n"
        "capability Console {}\n"
        "@entry public function run(console: borrow capability Console) -> () "
        "effects { pure } { () }\n",
        "SOL-ENTRY-003");
    check_rejected(
        "module entry_arguments\n"
        "@entry(\"run\") public function run() -> () effects { pure } { () }\n",
        "SOL-PARSE-025");
    check_rejected(
        "module duplicate_annotation\n"
        "@entry @entry public function run() -> () effects { pure } { () }\n",
        "SOL-PARSE-026");
    check_rejected(
        "module derived_entry\n"
        "capability Root {}\n"
        "capability Derived from source: capability Root {}\n"
        "@entry public function run(value: capability Derived) -> () "
        "effects { pure } { () }\n",
        "SOL-ENTRY-003");

    for (size_t index = 0; index < 8; ++index) {
        SolCompilationSession *session = sol_compilation_create();
        CHECK(session != NULL);
        CHECK(sol_compilation_compile_text(session, "bad.sol", "module bad\nfunction")
            == SOL_COMPILATION_REJECTED);
        sol_compilation_free(session);
    }
}

static void test_entrypoint_abi(void) {
    static const char source[] =
        "module entrypoint_abi\n"
        "capability Console {}\n"
        "@entry public function launch(console: capability Console) -> () "
        "effects { pure } { () }\n";
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "entry.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    SolEntrypointView entrypoint;
    CHECK(sol_validated_ir_entrypoint(validated, &entrypoint));
    CHECK(entrypoint.result == SOL_ENTRYPOINT_RESULT_UNIT);
    CHECK(entrypoint.parameter_count == 1);
    SolEntrypointParameterView parameter;
    CHECK(sol_validated_ir_entrypoint_parameter_at(validated, 0, &parameter));
    CHECK(strcmp(parameter.name, "console") == 0);
    CHECK(strcmp(parameter.capability, "Console") == 0);
    CHECK(!sol_validated_ir_entrypoint_parameter_at(validated, 1, &parameter));
    SolInterpreterResult result = {0};
    result.value.kind = SOL_INTERPRETER_VALUE_UNIT;
    int status = -1;
    CHECK(sol_validated_ir_entrypoint_exit_status(validated, &result, &status));
    CHECK(status == 0);
    sol_validated_ir_free(validated);

    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "library.sol",
        "module library\nfunction value() -> Int64 { return 1 }\n")
        == SOL_COMPILATION_SUCCEEDED);
    validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    CHECK(!sol_validated_ir_entrypoint(validated, &entrypoint));
    sol_validated_ir_free(validated);
}

static void test_safe_host_registry(void) {
    static const char source[] =
        "module safe_host\n"
        "@entry public function launch(console: capability Console, count: Int64, "
        "configuration: capability Configuration, names: List<Text>) "
        "-> Int64 effects { console.write<console>, "
        "configuration.read<configuration> } {\n"
        " let configured = configuration.read(\"mode\")\n"
        " console.write(\"ready\")\n"
        " return count + length(names)\n"
        "}\n";
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "host.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);

    SolHostRegistry *registry = sol_host_registry_create(validated);
    CHECK(registry != NULL);
    SafeHost host = {
        .configuration_value = {
            .kind = SOL_HOST_VALUE_TEXT,
            .as.text = {.bytes = NULL, .length = 0},
        },
    };
    CHECK(sol_host_registry_bind_root(registry, 0));
    /* A data parameter is bound to an argument, not to a root. */
    CHECK(!sol_host_registry_bind_root(registry, 1));
    CHECK(sol_host_registry_bind_root(registry, 2));
    CHECK(!sol_host_registry_bind_root(registry, 2));
    CHECK(sol_host_registry_error(registry) != NULL);
    CHECK(sol_host_registry_allow(registry, 0, "write", safe_console, &host));
    CHECK(sol_host_registry_allow(registry, 2, "read", safe_configuration, &host));
    CHECK(!sol_host_registry_allow(registry, 2, "read", safe_configuration, &host));
    CHECK(sol_host_registry_error(registry) != NULL);
    SolInterpreterRequest request = {0};
    SolInterpreterResult result;
    /* Without its arguments the entry point is not admitted. */
    CHECK(!sol_validated_ir_entrypoint_admit(validated, registry, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);
    static const char *const arguments[] = {"1", "first", "second"};
    CHECK(sol_host_registry_bind_arguments(registry, arguments, 3) == SOL_ARGUMENTS_BOUND);
    /* Admission alone executes nothing. */
    CHECK(sol_validated_ir_entrypoint_admit(validated, registry, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_OK);
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INVALID);
    CHECK(host.calls == 0 && host.output_length == 0);
    CHECK(sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_INT64);
    CHECK(result.value.as.integer == 3);
    CHECK(result.used.host_calls == 2);
    CHECK(host.calls == 2);
    CHECK(host.output_length == 5);
    CHECK(memcmp(host.output, "ready", 5) == 0);
    int status = -1;
    CHECK(sol_validated_ir_entrypoint_exit_status(validated, &result, &status));
    CHECK(status == 3);
    sol_interpreter_result_free(&result);

    request.limits.host_calls = 0;
    request.limits.steps = 100000;
    request.limits.call_depth = 128;
    request.limits.value_nodes = 100000;
    request.limits.text_bytes = 1048576;
    size_t calls = host.calls;
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_CALL_LIMIT);
    CHECK(host.calls == calls);
    sol_interpreter_result_free(&result);
    request.limits = (SolInterpreterLimits){0};

    host.fail_console = true;
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR);
    CHECK(strstr(result.diagnostic.message, "console unavailable") != NULL);
    host.fail_console = false;
    sol_interpreter_result_free(&result);

    SolHostRegistry *missing = sol_host_registry_create(validated);
    CHECK(missing != NULL);
    CHECK(sol_host_registry_bind_root(missing, 0));
    calls = host.calls;
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, missing, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(host.calls == calls);
    SolInterpreterResult admission;
    CHECK(!sol_validated_ir_entrypoint_admit(validated, missing, &admission));
    CHECK(admission.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(strcmp(admission.diagnostic.message, result.diagnostic.message) == 0);
    sol_interpreter_result_free(&admission);
    sol_interpreter_result_free(&result);
    CHECK(sol_host_registry_bind_root(missing, 2));
    CHECK(sol_host_registry_bind_arguments(missing, arguments, 3) == SOL_ARGUMENTS_BOUND);
    CHECK(sol_host_registry_allow(missing, 0, "write", safe_console, &host));
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, missing, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(host.calls == calls);
    sol_interpreter_result_free(&result);

    SolCompilationSession *other_session = sol_compilation_create();
    CHECK(other_session != NULL);
    CHECK(sol_compilation_compile_text(other_session, "other.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *other = NULL;
    CHECK(sol_compilation_take_ir(other_session, &other) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(other_session);
    CHECK(!sol_validated_ir_interpret_entrypoint(other, registry, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    sol_interpreter_result_free(&result);

    sol_validated_ir_free(other);
    sol_host_registry_free(missing);
    sol_host_registry_free(registry);
    sol_validated_ir_free(validated);
    sol_host_registry_free(NULL);
    CHECK(sol_host_registry_error(NULL) == NULL);
}

static void test_root_specific_allowlist(void) {
    static const char source[] =
        "module root_specific\n"
        "capability Console { function write(value: Text) -> () "
        "effects { console.write<Self> } }\n"
        "@entry public function launch(left: capability Console, "
        "right: capability Console) -> () "
        "effects { console.write<left>, console.write<right> } { "
        "left.write(\"left\")\nright.write(\"right\") }\n";
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "roots.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    SolHostRegistry *registry = sol_host_registry_create(validated);
    SafeHost left = {0};
    SafeHost right = {0};
    CHECK(registry != NULL);
    CHECK(sol_host_registry_bind_root(registry, 0));
    CHECK(sol_host_registry_bind_root(registry, 1));
    CHECK(sol_host_registry_allow(registry, 0, "write", safe_console, &left));
    CHECK(sol_host_registry_allow(registry, 1, "write", safe_console, &right));
    SolInterpreterRequest request = {0};
    SolInterpreterResult result;
    CHECK(sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_UNIT);
    CHECK(left.calls == 1 && right.calls == 1);
    CHECK(left.output_length == 4 && memcmp(left.output, "left", 4) == 0);
    CHECK(right.output_length == 5 && memcmp(right.output, "right", 5) == 0);
    sol_interpreter_result_free(&result);
    sol_host_registry_free(registry);
    sol_validated_ir_free(validated);

    static const char alias_source[] =
        "module host_alias\n"
        "capability Echo { function echo(value: Option<Text>) -> Option<Text> "
        "effects { host.echo<Self> } }\n"
        "@entry public function launch(echo: capability Echo) -> () "
        "effects { host.echo<echo> } { let value = echo.echo(Option.some(\"value\")) }\n";
    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "alias.sol", alias_source)
        == SOL_COMPILATION_SUCCEEDED);
    validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    registry = sol_host_registry_create(validated);
    CHECK(registry != NULL);
    CHECK(sol_host_registry_bind_root(registry, 0));
    CHECK(sol_host_registry_allow(registry, 0, "echo", safe_alias_result, &left));
    CHECK(sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.value.kind == SOL_INTERPRETER_VALUE_UNIT);
    sol_interpreter_result_free(&result);
    sol_host_registry_free(registry);
    sol_validated_ir_free(validated);
}

static void test_host_preflight_and_results(void) {
    static const char unsupported_source[] =
        "module unsupported_host\n"
        "capability Console { function write(value: Text) -> () "
        "effects { console.write<Self> } }\n"
        "capability Unsupported { function pair() -> (Int64, Int64) "
        "effects { unsupported.pair<Self> } }\n"
        "@entry public function launch(console: capability Console, "
        "unsupported: capability Unsupported) -> () "
        "effects { console.write<console>, unsupported.pair<unsupported> } { "
        "console.write(\"must not run\")\nlet pair = unsupported.pair() }\n";
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "unsupported.sol", unsupported_source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    SolHostRegistry *registry = sol_host_registry_create(validated);
    SafeHost host = {0};
    CHECK(registry != NULL);
    CHECK(sol_host_registry_bind_root(registry, 0));
    CHECK(sol_host_registry_bind_root(registry, 1));
    CHECK(sol_host_registry_allow(registry, 0, "write", safe_console, &host));
    CHECK(!sol_host_registry_allow(registry, 1, "pair", safe_console, &host));
    SolInterpreterRequest request = {0};
    SolInterpreterResult result;
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(host.calls == 0 && host.output_length == 0);
    SolInterpreterResult admission;
    CHECK(!sol_validated_ir_entrypoint_admit(validated, registry, &admission));
    CHECK(admission.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST);
    CHECK(strcmp(admission.diagnostic.message, result.diagnostic.message) == 0);
    sol_interpreter_result_free(&admission);
    sol_interpreter_result_free(&result);
    sol_host_registry_free(registry);
    sol_validated_ir_free(validated);

    /* The wording for a failed host operation, shared by both back ends. */
    SolInterpreterHostFailure failure = {.length = 0};
    size_t length = 0;
    const char *message = sol_interpreter_host_failure_message(&failure, &length);
    CHECK(length == strlen("host operation failed")
        && memcmp(message, "host operation failed", length) == 0);
    failure.bytes = "a\0b";
    failure.length = 3;
    message = sol_interpreter_host_failure_message(&failure, &length);
    CHECK(strcmp(message, "host operation returned invalid failure text") == 0
        && length == strlen(message));
    failure.bytes = "offline";
    failure.length = 7;
    message = sol_interpreter_host_failure_message(&failure, &length);
    CHECK(message == failure.bytes && length == 7);

    static const char wrong_source[] =
        "module wrong_host_result\n"
        "capability Counter { function count() -> Int64 "
        "effects { counter.read<Self> } }\n"
        "@entry public function launch(counter: capability Counter) -> Int64 "
        "effects { counter.read<counter> } { return counter.count() }\n";
    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "wrong.sol", wrong_source)
        == SOL_COMPILATION_SUCCEEDED);
    validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    registry = sol_host_registry_create(validated);
    CHECK(registry != NULL);
    CHECK(sol_host_registry_bind_root(registry, 0));
    CHECK(sol_host_registry_allow(registry, 0, "count", safe_wrong_result, &host));
    CHECK(!sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result));
    CHECK(result.diagnostic.code == SOL_INTERPRETER_HOST_ERROR);
    sol_interpreter_result_free(&result);
    sol_host_registry_free(registry);
    sol_validated_ir_free(validated);
}

static void test_invalid_arguments_and_state(void) {
    static const char source[] = "module valid\nfunction value() -> Int64 { return 1 }\n";
    CHECK(sol_compilation_compile_path(NULL, "x.sol")
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_text(NULL, "x.sol", source)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_source(NULL, "x.sol", source, sizeof(source) - 1)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    SolCompilationSummary summary;
    CHECK(!sol_compilation_summary(NULL, &summary));
    CHECK(sol_compilation_diagnostic_count(NULL) == 0);
    SolCompilationDiagnosticView diagnostic;
    CHECK(!sol_compilation_diagnostic_at(NULL, 0, &diagnostic));
    CHECK(!sol_compilation_diagnostics_render_human(NULL, NULL));
    CHECK(!sol_compilation_diagnostics_render_json(NULL, NULL));
    CHECK(!sol_compilation_inspection_render(NULL, NULL));
    CHECK(sol_compilation_error(NULL) == NULL);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(NULL, &validated)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_take_ir(NULL, NULL)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    sol_compilation_free(NULL);

    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_take_ir(session, NULL)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_text(session, NULL, source)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_text(session, "valid.sol", NULL)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_source(session, "valid.sol", NULL, 0)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_text(session, "valid.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    CHECK(sol_compilation_compile_path(session, SOL_TEST_SOURCE_DIR "/tests/valid.sol")
        == SOL_COMPILATION_INVALID_ARGUMENT);
    sol_compilation_free(session);
}

static void test_source_bytes_validation_and_retry(void) {
    static const char valid[] =
        "module bytes\nfunction value() -> Int64 { return 1 }\n";
    static const char embedded[] = "module bytes\0ignored";
    SolCompilationSession *session = sol_compilation_create();
    SolCompilationSummary summary;
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_source(
        session, "bytes.sol", embedded, sizeof(embedded) - 1)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(!sol_compilation_summary(session, &summary));
    CHECK(sol_compilation_compile_source(
        session, "bytes.sol", valid, sizeof(valid) - 1)
        == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);

    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_source(session, "bytes.sol", valid, SIZE_MAX)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(sol_compilation_compile_text(session, "bytes.sol", valid)
        == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
}

static void test_paths_and_scopes(void) {
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/valid.sol")
        == SOL_COMPILATION_SUCCEEDED);
    SolCompilationSummary summary;
    CHECK(sol_compilation_summary(session, &summary));
    CHECK(!summary.is_directory);
    CHECK(summary.file_count == 1);
    CHECK(summary.hir_file_scope_count == 0);
    sol_compilation_free(session);

    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/packages/valid")
        == SOL_COMPILATION_SUCCEEDED);
    CHECK(sol_compilation_summary(session, &summary));
    CHECK(summary.is_directory);
    CHECK(summary.file_count == 7);
    CHECK(summary.hir_file_scope_count == summary.file_count);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    CHECK(sol_validated_ir_definition_count(validated) != 0);
    CHECK(sol_validated_ir_file_count(validated) == 7);
    SolValidatedDefinitionView definition;
    CHECK(sol_validated_ir_definition_at(validated, 0, &definition));
    CHECK(sol_validated_ir_path_at(validated, definition.span) != NULL);
    sol_validated_ir_free(validated);

    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/does-not-exist.sol")
        == SOL_COMPILATION_LOAD_FAILED);
    CHECK(sol_compilation_error(session) != NULL);
    CHECK(strstr(sol_compilation_error(session), "cannot inspect") != NULL);
    CHECK(sol_compilation_summary(session, &summary));
    sol_compilation_free(session);

    session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/out of memory.sol")
        == SOL_COMPILATION_LOAD_FAILED);
    sol_compilation_free(session);
}

static void check_resource_limit(
    SolCompilationLimits limits, const char *source, const char *message
) {
    SolCompilationSession *session = sol_compilation_create_with_limits(&limits);
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "limited.sol", source)
        == SOL_COMPILATION_RESOURCE_FAILED);
    CHECK(sol_compilation_error(session) != NULL);
    CHECK(strstr(sol_compilation_error(session), message) != NULL);
    /* The exhausted limit is named, and no internal-error symptom hides it. */
    CHECK(sol_compilation_resource_limit(session) != NULL
        && strcmp(sol_compilation_resource_limit(session), message) == 0);
    for (size_t index = 0; index < sol_compilation_diagnostic_count(session); ++index) {
        SolCompilationDiagnosticView diagnostic;
        CHECK(sol_compilation_diagnostic_at(session, index, &diagnostic)
            && strncmp(diagnostic.code, "SOL-INTERNAL-", 13) != 0);
    }
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated)
        == SOL_COMPILATION_INVALID_ARGUMENT);
    CHECK(validated == NULL);
    sol_compilation_free(session);
}

static void test_resource_limits(void) {
    static const char source[] =
        "module limited\nfunction value() -> Int64 { return 1 }\n";
    SolCompilationLimits defaults;
    sol_compilation_limits_default(&defaults);
    CHECK(defaults.source_bytes_per_file != 0);
    CHECK(defaults.package_source_bytes >= defaults.source_bytes_per_file);
    CHECK(defaults.source_files != 0);
    CHECK(defaults.tokens != 0);
    CHECK(defaults.arena_entries != 0);
    CHECK(defaults.diagnostics != 0);
    CHECK(defaults.allocation_bytes != 0);
    CHECK(defaults.allocation_count != 0);
    /* A file at the per-file byte limit must fit the cumulative budgets. */
    CHECK(defaults.tokens >= defaults.source_bytes_per_file);
    CHECK(defaults.arena_entries / 4 >= defaults.source_bytes_per_file);
    CHECK(defaults.allocation_bytes / 256 >= defaults.source_bytes_per_file);
    sol_compilation_limits_default(NULL);
    CHECK(sol_compilation_create_with_limits(NULL) == NULL);

    SolCompilationLimits limits = defaults;
    limits.source_bytes_per_file = sizeof(source) - 2;
    check_resource_limit(limits, source, "source file byte limit exceeded");
    limits = defaults;
    limits.package_source_bytes = sizeof(source) - 2;
    check_resource_limit(limits, source, "package source byte limit exceeded");
    limits = defaults;
    limits.source_files = 0;
    check_resource_limit(limits, source, "source file limit exceeded");
    limits = defaults;
    limits.tokens = 1;
    check_resource_limit(limits, source, "token limit exceeded");
    limits = defaults;
    limits.arena_entries = 1;
    check_resource_limit(limits, source, "compiler arena limit exceeded");
    limits = defaults;
    limits.diagnostics = 1;
    check_resource_limit(limits, "@ @ @", "diagnostic limit exceeded");
    limits = defaults;
    limits.allocation_bytes = 1;
    check_resource_limit(limits, source, "compiler allocation byte limit exceeded");
    limits = defaults;
    limits.allocation_count = 1;
    check_resource_limit(limits, source, "compiler allocation count limit exceeded");

    /* A budget that runs out mid-pipeline used to surface only as an internal
       lowering diagnostic at 1:1. */
    static const char larger[] =
        "module limited\n"
        "function first(value: Int64) -> Int64 { let next = value + 1\n return next * 2 }\n"
        "function second(value: Int64) -> Int64 { let next = value + 2\n return next * 3 }\n"
        "function third(value: Int64) -> Int64 { return first(value) + second(value) }\n";
    for (size_t entries = 8; entries <= 512; entries *= 2) {
        limits = defaults;
        limits.arena_entries = entries;
        SolCompilationSession *bounded = sol_compilation_create_with_limits(&limits);
        CHECK(bounded != NULL);
        SolCompilationOutcome outcome
            = sol_compilation_compile_text(bounded, "limited.sol", larger);
        CHECK(outcome == SOL_COMPILATION_RESOURCE_FAILED
            || outcome == SOL_COMPILATION_SUCCEEDED);
        if (outcome == SOL_COMPILATION_RESOURCE_FAILED) {
            CHECK(sol_compilation_resource_limit(bounded) != NULL
                && strcmp(sol_compilation_resource_limit(bounded),
                    "compiler arena limit exceeded") == 0);
            CHECK(sol_compilation_diagnostic_count(bounded) == 0);
        } else {
            CHECK(sol_compilation_resource_limit(bounded) == NULL);
        }
        sol_compilation_free(bounded);
    }
    SolCompilationSession *unlimited = sol_compilation_create();
    CHECK(unlimited != NULL);
    CHECK(sol_compilation_compile_text(unlimited, "limited.sol", larger)
        == SOL_COMPILATION_SUCCEEDED);
    CHECK(sol_compilation_resource_limit(unlimited) == NULL);
    CHECK(sol_compilation_resource_limit(NULL) == NULL);
    sol_compilation_free(unlimited);

    limits = defaults;
    limits.directory_depth = 0;
    SolCompilationSession *session = sol_compilation_create_with_limits(&limits);
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/packages/valid")
        == SOL_COMPILATION_RESOURCE_FAILED);
    CHECK(strstr(sol_compilation_error(session), "directory depth limit exceeded") != NULL);
    sol_compilation_free(session);
    limits = defaults;
    limits.directory_entries = 1;
    session = sol_compilation_create_with_limits(&limits);
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_path(
        session, SOL_TEST_SOURCE_DIR "/tests/packages/valid")
        == SOL_COMPILATION_RESOURCE_FAILED);
    CHECK(strstr(sol_compilation_error(session), "directory entry limit exceeded") != NULL);
    sol_compilation_free(session);
}

/* Compiles source with no diagnostics and runs its test declarations. */
static void check_tests_pass(const char *source, size_t expected) {
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    SolCompilationOutcome outcome
        = sol_compilation_compile_text(session, "accepted.sol", source);
    CHECK(outcome == SOL_COMPILATION_SUCCEEDED);
    CHECK(sol_compilation_diagnostic_count(session) == 0);
    SolValidatedIr *validated = NULL;
    if (outcome == SOL_COMPILATION_SUCCEEDED) {
        CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    }
    sol_compilation_free(session);
    size_t passed = 0;
    for (size_t id = 0; id < sol_validated_ir_definition_count(validated); ++id) {
        SolValidatedDefinitionView test;
        if (!sol_validated_ir_definition_at(validated, id, &test)
            || test.kind != SOL_VALIDATED_DEFINITION_TEST) continue;
        SolInterpreterRequest request = {
            .callable = test.callable, .definition = SOL_IR_NONE,
            .test_entry = true,
        };
        SolInterpreterResult result;
        if (sol_validated_ir_interpret(validated, &request, &result)
            && result.value.kind == SOL_INTERPRETER_VALUE_BOOL
            && result.value.as.boolean) ++passed;
        sol_interpreter_result_free(&result);
    }
    CHECK(passed == expected);
    sol_validated_ir_free(validated);
}

static void test_front_end_regressions(void) {
    /* A trait needs no implementation to be a valid program. */
    check_tests_pass(
        "module t\n\n"
        "trait Marker { function mark(self: Self) -> Bool effects { pure } }\n", 0);
    check_tests_pass(
        "module interfaces\n"
        "public trait Display {\n"
        "    function display(self: Self) -> Text effects { pure }\n"
        "    function pair(self: Self, other: Self) -> (Int64, Option<Text>) effects { pure }\n"
        "}\n", 0);
    check_rejected(
        "module t\n"
        "trait Marker { function mark(self: Self) -> Missing effects { pure } }\n",
        "SOL-TYPE-009");

    /* '_' separators are part of integer literals; range errors are diagnostics. */
    check_tests_pass(
        "module literals\n"
        "function thousand() -> Int64 { return 1_000 }\n"
        "test \"separator\" thousand() == 1000 && 1_0_0 == 100 && 0_ == 0\n"
        "test \"maximum\" 9_223_372_036_854_775_807 == 9223372036854775807\n"
        "test \"contract literal\" guarded(2_000) == 2000\n"
        "function guarded(value: Int64) -> Int64 requires { value >= 1_000 } { return value }\n",
        3);
    check_rejected(
        "module literals\n"
        "function big() -> Int64 { return 9223372036854775808 }\n",
        "SOL-TYPE-029");
    check_rejected(
        "module literals\n"
        "function big() -> Int64 { return 99_999_999_999_999_999_999_999 }\n",
        "SOL-TYPE-029");

    /* An entry point takes data parameters of any type, alongside capabilities;
       its typing does not depend on which command compiles the package. */
    check_tests_pass(
        "module entry_parameters\n"
        "@entry public function launch(price: Int64, quantity: Int64) -> Int64 "
        "effects { pure } { return price * quantity }\n"
        "test \"callable\" launch(6, 7) == 42\n", 1);
    check_tests_pass(
        "module entry_parameters\n"
        "record Point { x: Int64, y: Int64 }\n"
        "capability Console {}\n"
        "@entry public function launch(name: Text, console: capability Console, "
        "point: Point, rest: List<Bool>) -> () effects { pure } { () }\n",
        0);
    check_rejected(
        "module entry_parameters\n"
        "@entry public function launch(value: borrow Int64) -> Int64 "
        "effects { pure } { return 1 }\n",
        "SOL-ENTRY-003");

    /* A statement 'if' may omit 'else'; it then means 'else { () }'. */
    check_tests_pass(
        "module branches\n"
        "function classify(n: Int64) -> Int64 effects { pure } {\n"
        "    var result = 0\n"
        "    if n > 10 {\n"
        "        result = 2\n"
        "    } else if n > 5 {\n"
        "        result = 1\n"
        "    }\n"
        "    if n < 0 { return -1 }\n"
        "    if n == 7 { result += 100 }\n"
        "    return result\n"
        "}\n"
        "function tail(flag: Bool) -> () effects { pure } {\n"
        "    if flag { () }\n"
        "}\n"
        "function explicit(n: Int64) -> Int64 effects { pure } {\n"
        "    var result = 0\n"
        "    if n > 10 { result = 2 } else if n > 5 { result = 1 } else { () }\n"
        "    if n < 0 { return -1 } else { () }\n"
        "    if n == 7 { result += 100 } else { () }\n"
        "    return result\n"
        "}\n"
        "test \"plain\" classify(3) == 0 && explicit(3) == 0\n"
        "test \"else if\" classify(6) == 1 && explicit(6) == 1\n"
        "test \"then\" classify(11) == 2 && explicit(11) == 2\n"
        "test \"return\" classify(-4) == -1 && explicit(-4) == -1\n"
        "test \"compound\" classify(7) == 101 && explicit(7) == 101\n"
        "test \"tail\" tail(true) == () && tail(false) == ()\n", 6);
    check_rejected(
        "module branches\n"
        "function value(n: Int64) -> Int64 effects { pure } {\n"
        "    let chosen = if n > 0 { 1 }\n"
        "    return chosen\n"
        "}\n",
        "SOL-PARSE-012");
    check_rejected(
        "module branches\n"
        "function value(n: Int64) -> Int64 effects { pure } {\n"
        "    return if n > 0 { 1 }\n"
        "}\n",
        "SOL-PARSE-012");
    check_rejected(
        "module branches\n"
        "function value(n: Int64) -> Int64 effects { pure } {\n"
        "    if n > 0 { 1 }\n"
        "    return 0\n"
        "}\n",
        "SOL-TYPE-008");
    check_rejected(
        "module branches\n"
        "function value(n: Int64) -> Int64 effects { pure } {\n"
        "    if n > 0 { 1 }\n"
        "}\n",
        "SOL-TYPE-008");

    /* A loop that can repeat needs a termination measure unless its function
       declares the diverge effect. */
    check_rejected(
        "module loops\n"
        "function count(limit: Int64) -> Int64 effects { pure } {\n"
        "    var index = 0\n"
        "    while index < limit { index += 1 }\n"
        "    return index\n"
        "}\n",
        "SOL-CONTRACT-006");
    check_rejected(
        "module loops\n"
        "function spin() -> () effects { pure } { loop { () } }\n",
        "SOL-CONTRACT-006");
    check_tests_pass(
        "module loops\n"
        "function count(limit: Int64) -> Int64 effects { diverge } {\n"
        "    var index = 0\n"
        "    while index < limit { index += 1 }\n"
        "    loop {\n"
        "        if index >= limit * 2 { break }\n"
        "        index += 1\n"
        "    }\n"
        "    return index\n"
        "}\n"
        "function measured(limit: Int64) -> Int64 effects { pure } {\n"
        "    var index = 0\n"
        "    while index < limit invariant { index >= 0 } decreases { limit - index } "
        "{ index += 1 }\n"
        "    return index\n"
        "}\n"
        "test \"unmeasured\" count(50) == 100\n"
        "test \"measured\" measured(50) == 50\n", 2);
    check_rejected(
        "module loops\n"
        "function count(flag: Bool) -> () effects { pure } "
        "{ while flag decreases { flag } { continue } }\n",
        "SOL-CONTRACT-001");
}

/* A recursive function needs a measure unless it declares diverge or recurses
   only on parts of a parameter (specification, Recursion). */
static void test_recursion_measures(void) {
    check_rejected(
        "module recursion\n"
        "function count(n: Int64) -> Int64 effects { pure } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return 1 + count(n - 1)\n"
        "}\n",
        "SOL-CONTRACT-006");
    /* Mutual recursion: every function on the cycle is reported. */
    check_rejected(
        "module recursion\n"
        "function ping(n: Int64) -> Int64 effects { pure } decreases { n } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return pong(n - 1)\n"
        "}\n"
        "function pong(n: Int64) -> Int64 effects { pure } { return ping(n) }\n",
        "SOL-CONTRACT-006");
    /* Through a function value: the cycle is not visible as a direct call. */
    check_rejected(
        "module recursion\n"
        "function apply(f: function(Int64) -> Int64 effects { pure }, n: Int64) -> Int64\n"
        "effects { pure } { return f(n) }\n"
        "function count(n: Int64) -> Int64 effects { pure } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return apply(count, n - 1)\n"
        "}\n",
        "SOL-CONTRACT-006");
    /* A call that passes something other than a part of the parameter. */
    check_rejected(
        "module recursion\n"
        "enum Chain { end, link(value: Int64, rest: Chain) }\n"
        "function sum(chain: Chain) -> Int64 effects { pure } {\n"
        "    return match chain {\n"
        "        end => 0\n"
        "        link(value, rest) => value + sum(rest) + sum(chain)\n"
        "    }\n"
        "}\n",
        "SOL-CONTRACT-006");
    /* A measure does not bound a call made by a contract. */
    check_rejected(
        "module recursion\n"
        "function outer(v: Int64) -> Bool effects { pure } decreases { v } {\n"
        "    if v == 9 { return inner(v - 1) }\n"
        "    return v > 0\n"
        "}\n"
        "function inner(v: Int64) -> Bool effects { pure } requires { outer(v) } "
        "decreases { v } { return true }\n",
        "SOL-CONTRACT-006");
    /* An operation the host provides has no body to measure. */
    check_rejected(
        "module recursion\n"
        "capability Counter {\n"
        "    function next(n: Int64) -> Int64 effects { pure } decreases { n }\n"
        "}\n",
        "SOL-PARSE-019");
    check_rejected(
        "module recursion\n"
        "function count(n: Int64) -> Int64 effects { pure } decreases { n > 0 } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return count(n - 1)\n"
        "}\n",
        "SOL-CONTRACT-001");
    check_tests_pass(
        "module recursion\n"
        "function count(n: Int64) -> Int64 effects { pure } decreases { n } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return 1 + count(n - 1)\n"
        "}\n"
        "function spin(n: Int64) -> Int64 effects { diverge } {\n"
        "    if n <= 0 { return 0 }\n"
        "    return spin(n - 1)\n"
        "}\n"
        "enum Chain { end, link(value: Int64, rest: Chain) }\n"
        "function sum(chain: Chain) -> Int64 effects { pure } {\n"
        "    return match chain {\n"
        "        end => 0\n"
        "        link(value, rest) => value + sum(rest)\n"
        "    }\n"
        "}\n"
        "test \"measured\" count(5) == 5\n"
        "test \"diverging\" spin(5) == 0\n"
        "test \"structural\" sum(Chain.link(2, Chain.link(3, Chain.end))) == 5\n", 3);
    /* A recursive implementation method needs a measure like a function. */
    check_rejected(
        "module recursion\n"
        "trait Counter { function count(self: Self) -> Int64 effects { pure } }\n"
        "implementation Counter for Int64 {\n"
        "    function count(self: Self) -> Int64 effects { pure } {\n"
        "        if self <= 0 { return 0 }\n"
        "        let next = self - 1\n"
        "        return 1 + next.count()\n"
        "    }\n"
        "}\n",
        "SOL-CONTRACT-006");
    check_tests_pass(
        "module recursion\n"
        "trait Counter { function count(self: Self) -> Int64 effects { pure } }\n"
        "implementation Counter for Int64 {\n"
        "    function count(self: Self) -> Int64 effects { pure } decreases { self } {\n"
        "        if self <= 0 { return 0 }\n"
        "        let next = self - 1\n"
        "        return 1 + next.count()\n"
        "    }\n"
        "}\n"
        "test \"method measure\" 5.count() == 5\n", 1);
    /* A call through an interface may run any capability's operation that
       implements it: here a cycle through Down.step and count. */
    check_rejected(
        "module recursion\n"
        "capability Step { function step(n: Int64) -> Int64 effects { pure } }\n"
        "capability Down: Step {\n"
        "    function step(n: Int64) -> Int64 effects { pure } {\n"
        "        if n <= 0 { return 0 }\n"
        "        let next = Down {}\n"
        "        return count(next, n - 1)\n"
        "    }\n"
        "}\n"
        "function count(stepper: borrow capability Step, n: Int64) -> Int64 effects { pure } {\n"
        "    return stepper.step(n) + 1\n"
        "}\n",
        "SOL-CONTRACT-006");
}

/* Whether the session reported a diagnostic with this code whose message
   contains the given text. */
static bool has_message(const SolCompilationSession *session, const char *code,
    const char *text) {
    size_t count = sol_compilation_diagnostic_count(session);
    for (size_t index = 0; index < count; ++index) {
        SolCompilationDiagnosticView diagnostic;
        if (sol_compilation_diagnostic_at(session, index, &diagnostic)
            && strcmp(diagnostic.code, code) == 0
            && strstr(diagnostic.message, text) != NULL) return true;
    }
    return false;
}

static void check_rejected_with(const char *source, const char *code, const char *text) {
    check_rejected(source, code);
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    (void)sol_compilation_compile_text(session, "rejected.sol", source);
    CHECK(has_message(session, code, text));
    sol_compilation_free(session);
}

#define CLOCK_INTERFACE \
    "module interfaces\n" \
    "capability Clock {\n" \
    "    function now(offset: Int64) -> Int64 effects { clock.now<Self> }\n" \
    "}\n"

/* A capability implements an interface by providing each of its operations
   with the same signature, no more effects and no extra `requires`. */
static void test_capability_interfaces(void) {
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function later(offset: Int64) -> Int64 effects { pure } { return offset }\n"
        "}\n",
        "SOL-TYPE-023", "missing an operation of the interface");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function now(offset: Bool) -> Int64 effects { pure } { return 1 }\n"
        "}\n",
        "SOL-TYPE-023", "does not match the interface's operation");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function now(offset: Int64) -> Int64 effects { panic } { return offset }\n"
        "}\n",
        "SOL-EFFECT-011", "the interface's operation does not declare");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Logged: Clock from sink: capability Console {\n"
        "    function now(offset: Int64) -> Int64 effects { console.write<Self> } {\n"
        "        sink.write(\"now\")\n"
        "        return offset\n"
        "    }\n"
        "}\n",
        "SOL-EFFECT-011", "the interface's operation does not declare");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function now(offset: Int64) -> Int64 effects { pure } requires { offset > 0 } {\n"
        "        return offset\n"
        "    }\n"
        "}\n",
        "SOL-PARSE-019", "cannot declare requires");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function now(offset: Int64) -> Int64 effects { pure }\n"
        "}\n",
        "SOL-PARSE-001", "must have a body");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Mixed {\n"
        "    function now(offset: Int64) -> Int64 effects { pure }\n"
        "    function later(offset: Int64) -> Int64 effects { pure } { return offset }\n"
        "}\n",
        "SOL-PARSE-019", "either all have bodies or none has one");
    check_rejected_with(
        CLOCK_INTERFACE
        "record Plain { value: Int64 }\n"
        "capability Fixed: Plain {\n"
        "    function now(offset: Int64) -> Int64 effects { pure } { return offset }\n"
        "}\n",
        "SOL-RESOLVE-007", "unresolved capability interface");
    check_rejected_with(
        CLOCK_INTERFACE
        "capability Fixed: Clock {\n"
        "    function now(offset: Int64) -> Int64 effects { pure } { return offset }\n"
        "}\n"
        "capability Other: Fixed {\n"
        "    function now(offset: Int64) -> Int64 effects { pure } { return offset }\n"
        "}\n",
        "SOL-TYPE-023", "a capability whose operations have no bodies");
    check_rejected_with(
        CLOCK_INTERFACE
        "function make() -> capability Clock effects { pure } { return Clock {} }\n",
        "SOL-TYPE-015", "an interface cannot be constructed");
    check_rejected_with(
        CLOCK_INTERFACE
        "function read(clock: borrow capability Clock) -> Int64 effects { clock.now<clock> } {\n"
        "    let value = handle clock.now<clock> with clock { clock.now(1) }\n"
        "    return value\n"
        "}\n",
        "SOL-PARSE-001", "");
}

/* Implementation methods take the clauses a function takes, except
   `requires`; a trait method's declaration takes `requires`, `ensures` and
   `fails`, which bind every implementation. */
static void test_method_contracts(void) {
    check_rejected_with(
        "module methods\n"
        "trait Priced {\n"
        "    function price(self: Self) -> Int64 effects { pure } requires { self.ok() }\n"
        "    function ok(self: Self) -> Bool effects { pure }\n"
        "}\n"
        "implementation Priced for Int64 {\n"
        "    function price(self: Self) -> Int64 effects { pure } requires { self >= 0 } {\n"
        "        return self\n"
        "    }\n"
        "    function ok(self: Self) -> Bool effects { pure } { return true }\n"
        "}\n",
        "SOL-PARSE-019", "an implementation method cannot declare requires");
    /* A trait's clauses are typed against its own declaration. */
    check_rejected(
        "module methods\n"
        "trait Priced {\n"
        "    function price(self: Self) -> Int64 effects { pure } ensures { result }\n"
        "}\n",
        "SOL-CONTRACT-001");
    check_rejected_with(
        "module methods\n"
        "trait Priced {\n"
        "    function price(self: Self) -> Int64 effects { pure } ensures { self.cost() > 0 }\n"
        "}\n",
        "SOL-TYPE-021", "no trait method candidate");
    check_rejected_with(
        "module methods\n"
        "trait Counter {\n"
        "    function count(self: Self, n: Int64) -> Int64 effects { pure } decreases { n }\n"
        "}\n",
        "SOL-PARSE-019", "only a declaration with a body can declare decreases");
    check_rejected(
        "module methods\n"
        "trait Priced { function price(self: Self) -> Int64 effects { pure } }\n"
        "implementation Priced for Int64 {\n"
        "    function price(self: Self) -> Int64 effects { pure } ensures { result } {\n"
        "        return self\n"
        "    }\n"
        "}\n",
        "SOL-CONTRACT-001");
    check_tests_pass(
        "module methods\n"
        "trait Priced {\n"
        "    function price(self: Self, count: Int64) -> Int64 effects { pure }\n"
        "    requires { count >= 0 }\n"
        "    ensures { result >= count }\n"
        "}\n"
        "implementation Priced for Int64 {\n"
        "    function price(self: Self, n: Int64) -> Int64 effects { pure }\n"
        "    ensures { result == self * n }\n"
        "    { return self * n }\n"
        "}\n"
        "test \"priced\" 4.price(2) == 8\n", 1);
}

/* Text operators, the prelude's text functions, `.value`, and refined
   constructions that fail with their declared error, through the whole
   pipeline with the standard prelude. */
static void test_data_layer(void) {
    check_tests_pass(
        "module text\n"
        "function shout(text: Text) -> Text effects { pure } "
        "{ var result = text\nresult += \"!\"\nreturn result }\n"
        "function parsed(text: Text) -> Int64 effects { pure } "
        "{ return match to_int(text) { some(n) => n, none => -1 } }\n"
        "test \"join\" \"ab\" + \"c\" == \"abc\"\n"
        "test \"append\" shout(\"hey\") == \"hey!\"\n"
        "test \"order\" \"apple\" < \"banana\" && \"b\" > \"a\" && \"a\" <= \"a\" "
        "&& \"ab\" >= \"a\"\n"
        "test \"length\" length(\"hello\") == 5 && length(\"\") == 0\n"
        "test \"to_text\" to_text(-42) == \"-42\" && to_text(0) == \"0\"\n"
        "test \"to_int\" parsed(\"17\") == 17 && parsed(\"-3\") == -3 "
        "&& parsed(\"x1\") == -1 && parsed(\"\") == -1\n", 6);

    check_tests_pass(
        "module money\n"
        "enum MoneyError { negative(amount: Int64) }\n"
        "type Cents = refined Int64 where self >= 0 fails MoneyError.negative(self)\n"
        "type UserId = distinct Int64\n"
        "function cents(value: Int64) -> Int64 effects { pure } {\n"
        "    return try checked(value) recover { negative(amount) => amount * 10 }\n"
        "}\n"
        "function checked(value: Int64) -> Int64 effects { fails<MoneyError> } {\n"
        "    let amount = try Cents(value)\n"
        "    return amount.value\n"
        "}\n"
        "test \"accepted\" cents(5) == 5\n"
        "test \"failed\" cents(-2) == -20\n"
        "test \"distinct value\" UserId(7).value == 7\n", 3);

    /* A module's own declarations take precedence over the prelude's. */
    check_tests_pass(
        "module own\n"
        "function length(value: Int64) -> Int64 effects { pure } { return value * 2 }\n"
        "function to_text(value: Bool) -> Int64 effects { pure } "
        "{ return if value { 1 } else { 0 } }\n"
        "test \"own length\" length(21) == 42\n"
        "test \"own to_text\" to_text(true) == 1\n", 2);

    /* A prelude intrinsic is only called, never taken as a value. */
    check_rejected(
        "module values\n"
        "function f() -> Int64 effects { pure } { let f = length\nreturn 0 }\n",
        "SOL-TYPE-034");
    check_rejected(
        "module values\n"
        "function f() -> Int64 effects { pure } { let f = to_text\nreturn 0 }\n",
        "SOL-TYPE-034");
    /* @intrinsic is reserved for the standard prelude. */
    check_rejected(
        "module user\n"
        "@intrinsic(\"text.length\")\n"
        "function size(text: Text) -> Int64\n"
        "effects { pure }\n",
        "SOL-RESOLVE-014");
}

/* Compiles source and runs the Int64 function `name`, which must stop with a
   runtime defect: checks its code, its message and the line and column of
   the expression it is located at. */
static void check_runtime_defect(const char *source, const char *name,
    SolInterpreterCode code, const char *message, size_t line, size_t column) {
    SolCompilationSession *session = sol_compilation_create();
    CHECK(session != NULL);
    CHECK(sol_compilation_compile_text(session, "defect.sol", source)
        == SOL_COMPILATION_SUCCEEDED);
    SolValidatedIr *validated = NULL;
    CHECK(sol_compilation_take_ir(session, &validated) == SOL_COMPILATION_SUCCEEDED);
    sol_compilation_free(session);
    if (validated == NULL) return;
    SolInterpreterRequest request = {
        .callable = callable(validated, name), .definition = SOL_IR_NONE,
    };
    SolInterpreterResult result;
    CHECK(!sol_validated_ir_interpret(validated, &request, &result));
    CHECK(result.diagnostic.code == code);
    CHECK(strcmp(result.diagnostic.message, message) == 0);
    CHECK(result.diagnostic.line == line);
    CHECK(result.diagnostic.column == column);
    if (result.diagnostic.code != code || strcmp(result.diagnostic.message, message) != 0
        || result.diagnostic.line != line || result.diagnostic.column != column) {
        fprintf(stderr, "runtime defect %d: %s (%zu:%zu)\n", (int)result.diagnostic.code,
            result.diagnostic.message, result.diagnostic.line, result.diagnostic.column);
    }
    sol_interpreter_result_free(&result);
    sol_validated_ir_free(validated);
}

/* Lists, maps, `for` and the quantifiers, run through the whole pipeline
   with the standard prelude. */
static void test_collections_and_iteration(void) {
    check_tests_pass(
        "module lists\n"
        "record Box { items: List<Int64> }\n"
        "function built() -> List<Int64> effects { pure } {\n"
        "    var xs: List<Int64> = []\n"
        "    for i in 0 .. 4 { xs += [i * 10] }\n"
        "    xs[1] = 11\n"
        "    xs[2] += 2\n"
        "    return xs\n"
        "}\n"
        "function copied() -> Bool effects { pure } {\n"
        "    var a = [1, 2, 3]\n"
        "    let b = a\n"
        "    a[0] = 10\n"
        "    var grid = [[1, 2], [3, 4]]\n"
        "    let row = grid[0]\n"
        "    grid[0][0] = 100\n"
        "    var box = Box { items = [1] }\n"
        "    let saved = box\n"
        "    box.items += [2]\n"
        "    return b == [1, 2, 3] && a == [10, 2, 3] && row == [1, 2] && grid[0] == [100, 2]\n"
        "        && saved.items == [1] && box.items == [1, 2]\n"
        "}\n"
        "function changed(xs: List<Int64>) -> List<Int64> effects { pure } {\n"
        "    var mine = xs\n"
        "    mine[0] = 999\n"
        "    return mine\n"
        "}\n"
        "function appended(xs: inout List<Int64>) -> () effects { pure } { xs += [7] }\n"
        "function through_inout() -> List<Int64> effects { pure } {\n"
        "    var xs = [1]\n"
        "    appended(inout xs)\n"
        "    appended(inout xs)\n"
        "    return xs\n"
        "}\n"
        "function loops() -> Int64 effects { pure } {\n"
        "    var n = 0\n"
        "    for i in 0 .. 10 {\n"
        "        if i == 7 { break }\n"
        "        if i % 2 == 0 { continue }\n"
        "        n += i\n"
        "    }\n"
        "    for _ in 0 .. 3 { n += 100 }\n"
        "    for i in 5 .. 2 { n += 1000 }\n"
        "    return n\n"
        "}\n"
        "function source_once() -> Int64 effects { pure } {\n"
        "    var xs = [1, 2, 3]\n"
        "    var seen = 0\n"
        "    for x in xs {\n"
        "        xs += [x]\n"
        "        seen += 1\n"
        "    }\n"
        "    return seen * 100 + length(xs)\n"
        "}\n"
        "function early(xs: List<Int64>) -> Int64 effects { pure } {\n"
        "    for x in xs { if x > 2 { return x } }\n"
        "    return -1\n"
        "}\n"
        "test \"build\" built() == [0, 11, 22, 30] && length(built()) == 4\n"
        "test \"index\" built()[3] == 30 && [5, 6, 7][1] == 6\n"
        "test \"join\" [1] + [2, 3] == [1, 2, 3] && [1, 2] != [2, 1] && [1] != [1, 1]\n"
        "test \"value semantics\" copied()\n"
        "test \"copies across calls\" changed([1, 2]) == [999, 2]\n"
        "test \"inout\" through_inout() == [1, 7, 7]\n"
        "test \"get\" match get([1, 2], 1) { some(v) => v == 2, none => false }\n"
        "test \"get out of range\" match get([1, 2], 2) { some(v) => false, none => true }\n"
        "test \"nested\" [[1], [2, 3]][1][0] == 2\n"
        "test \"for break continue\" loops() == 1 + 3 + 5 + 300\n"
        "test \"source evaluated once\" source_once() == 306\n"
        "test \"return from for\" early([1, 2, 3, 4]) == 3 && early([]) == -1\n", 12);

    check_tests_pass(
        "module maps\n"
        "function order(m: Map<Text, Int64>) -> Text effects { pure } {\n"
        "    var out = \"\"\n"
        "    for (k, v) in m { out += k + \"=\" + to_text(v) + \" \" }\n"
        "    return out\n"
        "}\n"
        "function stocked() -> Map<Text, Int64> effects { pure } {\n"
        "    var stock = [\"apple\": 3, \"pear\": 0]\n"
        "    stock[\"plum\"] = 7\n"
        "    stock[\"apple\"] += 10\n"
        "    return stock\n"
        "}\n"
        "function reinserted() -> Map<Text, Int64> effects { pure } {\n"
        "    var m = remove(stocked(), \"apple\")\n"
        "    m[\"apple\"] = 1\n"
        "    return m\n"
        "}\n"
        "function joined(xs: List<Text>) -> Text effects { pure } {\n"
        "    var out = \"\"\n"
        "    for x in xs { out += x }\n"
        "    return out\n"
        "}\n"
        "function divides(xs: List<Int64>) -> Bool effects { pure } {\n"
        "    return any x in xs { 10 / x == 5 }\n"
        "}\n"
        "function guarded(xs: List<Int64>) -> Bool effects { pure } {\n"
        "    return all x in xs { 10 / x > 1 }\n"
        "}\n"
        "test \"insertion order\" order(stocked()) == \"apple=13 pear=0 plum=7 \"\n"
        "test \"read\" stocked()[\"plum\"] == 7 && length(stocked()) == 3\n"
        "test \"get\" match get(stocked(), \"pear\") { some(v) => v == 0, none => false }\n"
        "    && match get(stocked(), \"fig\") { some(v) => false, none => true }\n"
        "test \"remove keeps order\" order(remove(stocked(), \"pear\")) == \"apple=13 plum=7 \"\n"
        "test \"remove absent\" remove(stocked(), \"fig\") == stocked()\n"
        "test \"reinsert goes last\" order(reinserted()) == \"pear=0 plum=7 apple=1 \"\n"
        "test \"keys\" joined(keys(stocked())) == \"applepearplum\"\n"
        "test \"duplicate literal key\" order([\"a\": 1, \"b\": 2, \"a\": 3]) == \"a=3 b=2 \"\n"
        "test \"equality ignores order\" [\"x\": 1, \"y\": 2] == [\"y\": 2, \"x\": 1]\n"
        "    && [\"x\": 1, \"y\": 2] != [\"y\": 2, \"x\": 3]"
        " && [\"x\": 1] != [\"x\": 1, \"y\": 2]\n"
        "function none() -> Map<Text, Int64> effects { pure } { return [:] }\n"
        "function nothing() -> List<Int64> effects { pure } { return [] }\n"
        "test \"empty map\" length(none()) == 0 && length(keys(none())) == 0"
        " && order(none()) == \"\"\n"
        "test \"all\" all x in [1, 2, 3] { x > 0 } && !all x in [1, -2, 3] { x > 0 }\n"
        "test \"any\" any x in [1, 2, 3] { x == 2 } && !any x in [1, 2, 3] { x == 4 }\n"
        "test \"count\" count x in [1, 5, 9, 12] { x > 4 } == 3\n"
        "test \"sum\" sum x in [1, 2, 3] { x * 10 } == 60\n"
        "test \"range\" sum i in 0 .. 5 { i } == 10 && count i in 3 .. 1 { true } == 0\n"
        "test \"map quantifiers\" all (k, v) in stocked() { v >= 0 }"
        " && any (k, _) in stocked() { k == \"plum\" }\n"
        "    && count (k, v) in stocked() { v > 2 } == 2 && sum (_, v) in stocked() { v } == 20\n"
        "test \"empty sources\" all x in nothing() { false } && !any x in nothing() { true }\n"
        "    && count x in nothing() { true } == 0 && sum x in nothing() { 1 } == 0\n"
        "    && all (k, v) in none() { false } && sum i in 4 .. 4 { i } == 0\n"
        "test \"short circuit\" divides([2, 0]) && !guarded([20, 0])\n", 18);

    check_runtime_defect(
        "module defects\n"
        "function f() -> Int64 effects { pure } {\n"
        "    let xs = [1, 2, 3, 4]\n"
        "    let i = 7\n"
        "    return xs[i]\n"
        "}\n",
        "f", SOL_INTERPRETER_INDEX_OUT_OF_RANGE,
        "index 7 is out of range for a list of length 4", 5, 12);
    check_runtime_defect(
        "module defects\n"
        "function f() -> Int64 effects { pure } {\n"
        "    var xs = [1, 2]\n"
        "    xs[-1] = 3\n"
        "    return 0\n"
        "}\n",
        "f", SOL_INTERPRETER_INDEX_OUT_OF_RANGE,
        "index -1 is out of range for a list of length 2", 4, 5);
    check_runtime_defect(
        "module defects\n"
        "function f() -> Int64 effects { pure } {\n"
        "    let stock = [\"apple\": 3]\n"
        "    return stock[\"missing\"]\n"
        "}\n",
        "f", SOL_INTERPRETER_KEY_NOT_FOUND, "the map has no entry for this key", 4, 12);
    check_runtime_defect(
        "module defects\n"
        "function f() -> Int64 effects { pure } {\n"
        "    var stock = [\"apple\": 3]\n"
        "    stock[\"pear\"] += 1\n"
        "    return 0\n"
        "}\n",
        "f", SOL_INTERPRETER_KEY_NOT_FOUND, "the map has no entry for this key", 4, 5);
}

int main(void) {
    test_text_success_and_transfer();
    test_rejections_and_failure_teardown();
    test_grouped_imports();
    test_entrypoint_abi();
    test_safe_host_registry();
    test_root_specific_allowlist();
    test_host_preflight_and_results();
    test_invalid_arguments_and_state();
    test_source_bytes_validation_and_retry();
    test_paths_and_scopes();
    test_resource_limits();
    test_front_end_regressions();
    test_data_layer();
    test_collections_and_iteration();
    test_recursion_measures();
    test_method_contracts();
    test_capability_interfaces();
    if (failures != 0) {
        fprintf(stderr, "%d compilation test%s failed\n",
            failures, failures == 1 ? "" : "s");
        return 1;
    }
    puts("compilation tests passed");
    return 0;
}
