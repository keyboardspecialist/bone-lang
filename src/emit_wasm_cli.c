#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE

#include "emit_wasm_cli.h"
#include "validated_ir_internal.h"
#include "wasm_represented.h"
#include "wasm_scalar_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void io_error(const char *path, const char *operation, int error) {
    fprintf(stderr, "sol: emit-wasm: %s: %s: %s\n", path, operation, strerror(error));
}

static char *package_root(const char *path) {
    char *trimmed = strdup(path);
    if (!trimmed) {
        io_error(path, "strdup", errno);
        return NULL;
    }
    size_t n = strlen(trimmed);
    while (n > 1 && trimmed[n - 1] == '/') trimmed[--n] = '\0';
    struct stat st;
    if (lstat(trimmed, &st) != 0) {
        io_error(path, "lstat", errno);
        free(trimmed);
        return NULL;
    }
    if (!S_ISDIR(st.st_mode)) {
        fprintf(stderr, "sol: emit-wasm: %s: package must be a directory, not a final symlink\n", path);
        free(trimmed);
        return NULL;
    }
    char *root = realpath(trimmed, NULL);
    if (!root) io_error(path, "realpath", errno);
    free(trimmed);
    if (root && strcmp(root, "/") == 0) {
        fprintf(stderr, "sol: emit-wasm: %s: filesystem root is not a supported package directory\n", path);
        free(root);
        return NULL;
    }
    return root;
}

static void diagnostics(const char *path, const SolDiagnostics *d) {
    for (size_t i = 0; i < d->count; ++i)
        fprintf(stderr, "sol: emit-wasm: %s: %s: %s\n", path,
            d->items[i].code, d->items[i].message);
    if (d->allocation_failed)
        fprintf(stderr, "sol: emit-wasm: %s: diagnostic allocation failed\n", path);
}

/* A successful link is the commit point; cleanup never rolls it back. */
static bool publish(const char *path, const unsigned char *bytes, size_t count) {
    char *copy = strdup(path);
    if (!copy) { io_error(path, "strdup", errno); return false; }
    char *slash = strrchr(copy, '/');
    char *base = slash ? slash + 1 : copy;
    if (!*base || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
        fprintf(stderr, "sol: emit-wasm: %s: invalid output basename\n", path);
        free(copy);
        return false;
    }
    const char *parent = ".";
    if (slash) {
        *slash = '\0';
        parent = slash == copy ? "/" : copy;
    }
    int parent_fd = open(parent, O_RDONLY | O_DIRECTORY);
    if (parent_fd < 0) {
        io_error(path, "open output directory", errno);
        free(copy);
        return false;
    }
    int stage_fd = -1, payload_fd = -1;
    bool stage_owned = false, payload_owned = false, committed = false;
    char stage[96] = "";
    for (unsigned suffix = 0; suffix < 128; ++suffix) {
        (void)snprintf(stage, sizeof stage, ".sol-wasm-%ld-%u", (long)getpid(), suffix);
        if (strcmp(stage, base) == 0) continue;
        if (mkdirat(parent_fd, stage, 0700) == 0) { stage_owned = true; break; }
        if (errno != EEXIST) { io_error(path, "mkdirat staging directory", errno); goto done; }
    }
    if (!stage_owned) {
        fprintf(stderr, "sol: emit-wasm: %s: staging directory candidates exhausted\n", path);
        goto done;
    }
    stage_fd = openat(parent_fd, stage, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (stage_fd < 0) { io_error(path, "openat staging directory", errno); goto done; }
    payload_fd = openat(stage_fd, "payload", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (payload_fd < 0) { io_error(path, "openat staging payload", errno); goto done; }
    payload_owned = true;
    for (size_t offset = 0; offset < count;) {
        ssize_t n = write(payload_fd, bytes + offset, count - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            io_error(path, "write staging payload", n == 0 ? EIO : errno);
            goto done;
        }
        offset += (size_t)n;
    }
    if (fsync(payload_fd) != 0) { io_error(path, "fsync staging payload", errno); goto done; }
    if (close(payload_fd) != 0) {
        payload_fd = -1;
        io_error(path, "close staging payload", errno);
        goto done;
    }
    payload_fd = -1;
    if (linkat(stage_fd, "payload", parent_fd, base, 0) != 0) {
        int error = errno;
        if (error == EEXIST)
            fprintf(stderr, "sol: emit-wasm: %s: output already exists\n", path);
        else io_error(path, "linkat output", error);
        goto done;
    }
    committed = true;
done:
    if (payload_fd >= 0 && close(payload_fd) != 0)
        io_error(path, "close staging payload", errno);
    if (payload_owned && unlinkat(stage_fd, "payload", 0) != 0)
        fprintf(stderr, "sol: emit-wasm: %s/%s/payload: cleanup warning: %s\n",
            parent, stage, strerror(errno));
    if (stage_fd >= 0 && close(stage_fd) != 0)
        fprintf(stderr, "sol: emit-wasm: %s/%s: cleanup warning: close staging directory: %s\n",
            parent, stage, strerror(errno));
    if (stage_owned && unlinkat(parent_fd, stage, AT_REMOVEDIR) != 0)
        fprintf(stderr, "sol: emit-wasm: %s/%s: cleanup warning: %s\n",
            parent, stage, strerror(errno));
    if (close(parent_fd) != 0) io_error(path, "close output directory", errno);
    free(copy);
    return committed;
}

int sol_cli_emit_wasm(const char *package_path, const char *output_path, bool represented,
    int64_t max_steps) {
    char *root = package_root(package_path);
    if (!root) return 1;
    SolCompilationSession *session = sol_compilation_create();
    SolValidatedIr *validated = NULL;
    SolDiagnostics d;
    SolMirConcreteProgram concrete;
    SolMirRuntimeConventions conventions;
    SolMirRuntimeValues values;
    SolMirRuntimeCleanup cleanup;
    SolMirRuntimeHostAbi host;
    SolMirRuntimeHandlerAbi handler;
    SolMirRuntimeLoweredProgram lowered;
    SolWasmScalarOutput output;
    SolWasmRepresentedOutput represented_output;
    sol_diagnostics_init(&d);
    sol_mir_concrete_program_init(&concrete);
    sol_mir_runtime_conventions_init(&conventions);
    sol_mir_runtime_values_init(&values);
    sol_mir_runtime_cleanup_init(&cleanup);
    sol_mir_runtime_host_abi_init(&host);
    sol_mir_runtime_handler_abi_init(&handler);
    sol_mir_runtime_lowered_program_init(&lowered);
    sol_wasm_scalar_output_init(&output);
    sol_wasm_represented_output_init(&represented_output);
    bool ok = false;
    if (!session) {
        fprintf(stderr, "sol: emit-wasm: %s: compilation session allocation failed\n", package_path);
        goto done;
    }
    SolCompilationOutcome front = sol_compilation_compile_wasm_path(session, root);
    SolCompilationSummary summary;
    if (front != SOL_COMPILATION_SUCCEEDED || !sol_compilation_summary(session, &summary)
        || !summary.is_directory) {
        const char *error = sol_compilation_error(session);
        fprintf(stderr, "sol: emit-wasm: %s: frontend compilation failed (outcome %d)%s%s\n",
            package_path, (int)front, error && *error ? ": " : "", error && *error ? error : "");
        (void)sol_compilation_diagnostics_render_human(stderr, session);
        goto done;
    }
    (void)sol_compilation_diagnostics_render_human(stderr, session);
    front = !represented && !max_steps
        ? sol_compilation_take_ir_with_declarations(session, &validated)
        : sol_compilation_take_ir(session, &validated);
    if (front != SOL_COMPILATION_SUCCEEDED) {
        fprintf(stderr, "sol: emit-wasm: %s: take validated IR failed (outcome %d)\n",
            package_path, (int)front);
        goto done;
    }
    SolEntrypointView entry;
    if (represented && (!sol_validated_ir_entrypoint(validated, &entry)
        || entry.result != SOL_ENTRYPOINT_RESULT_INT64
        || (entry.parameter_count != 0
            && !sol_ir_entry_is_owned_i64_scalars(&validated->ir, entry.callable)))) {
        fprintf(stderr, "sol: emit-wasm: %s: --represented requires @entry returning Int64 with zero parameters or one or two owned Int64 parameters\n",
            package_path);
        goto done;
    }
    if (!represented && (!sol_validated_ir_entrypoint(validated, &entry)
        || entry.result != SOL_ENTRYPOINT_RESULT_INT64
        || (entry.parameter_count != 0
            && !sol_ir_entry_is_owned_i64_scalars(&validated->ir, entry.callable)))) {
        fprintf(stderr, "sol: emit-wasm: %s: requires @entry returning Int64 with zero parameters or one or two owned Int64 parameters\n",
            package_path);
        goto done;
    }
    SolMirProgramRoot program_root = {entry.callable, SOL_MIR_PROGRAM_ROOT_ENTRY};
    SolMirTargetDescriptor target = sol_mir_target_wasm32();
#define BUILD_STAGE(label, expression, success) do { \
        int outcome = (int)(expression); \
        if (outcome != (int)(success)) { \
            fprintf(stderr, "sol: emit-wasm: %s: " label " failed (outcome %d)\n", \
                package_path, outcome); \
            diagnostics(package_path, &d); \
            goto done; \
        } \
    } while (0)
    BUILD_STAGE("concrete program", sol_mir_concrete_program_build(
        &(SolMirConcreteBuildRequest){&validated->ir, &program_root, 1, NULL, 0, &target, NULL},
        &concrete, &d), SOL_MIR_CONCRETE_BUILD_SUCCEEDED);
    BUILD_STAGE("runtime conventions", sol_mir_runtime_conventions_build(
        &(SolMirRuntimeConventionsBuildRequest){&concrete, NULL}, &conventions, &d),
        SOL_MIR_RUNTIME_CONVENTIONS_BUILD_SUCCEEDED);
    if (conventions.entry_count != 1) {
        fprintf(stderr, "sol: emit-wasm: %s: runtime conventions require one entry\n", package_path);
        goto done;
    }
    BUILD_STAGE("runtime values", sol_mir_runtime_values_build(
        &(SolMirRuntimeValuesBuildRequest){&conventions, NULL}, &values, &d),
        SOL_MIR_RUNTIME_VALUES_BUILD_SUCCEEDED);
    BUILD_STAGE("runtime cleanup", sol_mir_runtime_cleanup_build(
        &(SolMirRuntimeCleanupBuildRequest){&conventions, &values, NULL}, &cleanup, &d),
        SOL_MIR_RUNTIME_CLEANUP_BUILD_SUCCEEDED);
    BUILD_STAGE("runtime host ABI", sol_mir_runtime_host_abi_build(
        &(SolMirRuntimeHostAbiBuildRequest){&conventions, &values, &cleanup, NULL}, &host, &d),
        SOL_MIR_RUNTIME_HOST_ABI_BUILD_SUCCEEDED);
    BUILD_STAGE("runtime handler ABI", sol_mir_runtime_handler_abi_build(
        &(SolMirRuntimeHandlerAbiBuildRequest){&conventions, &values, &cleanup, &host, NULL},
        &handler, &d), SOL_MIR_RUNTIME_HANDLER_ABI_BUILD_SUCCEEDED);
    BUILD_STAGE("runtime lowered program", sol_mir_runtime_lowered_program_build(
        &(SolMirRuntimeLoweredProgramBuildRequest){&conventions, &values, &cleanup, &host, &handler, NULL},
        &lowered, &d), SOL_MIR_RUNTIME_LOWERED_PROGRAM_BUILD_SUCCEEDED);
#undef BUILD_STAGE
    if (represented) {
        SolWasmRepresentedResult result = sol_wasm_represented_build(
            &(SolWasmRepresentedBuildRequest){&lowered, root, NULL}, &represented_output, &d);
        if (result != SOL_WASM_REPRESENTED_OK
            || !represented_output.bytes.bytes || !represented_output.bytes.count) {
            fprintf(stderr, "sol: emit-wasm: %s: %s (outcome %d)\n", package_path,
                result == SOL_WASM_REPRESENTED_UNSUPPORTED_CLOSURE
                    ? "unsupported represented Wasm closure" : "represented Wasm build failed",
                (int)result);
            diagnostics(package_path, &d);
            goto done;
        }
        ok = publish(output_path, represented_output.bytes.bytes, represented_output.bytes.count);
    } else {
        SolWasmScalarBuildRequest request = {&lowered, root, NULL};
        SolWasmScalarResult result = max_steps
            ? sol_wasm_scalar_build_metered(&request, max_steps, &output, &d)
            : sol_wasm_scalar_build_with_declarations(&request, validated, &output, &d);
        if (result != SOL_WASM_SCALAR_OK || !output.bytes.bytes || !output.bytes.count) {
            fprintf(stderr, "sol: emit-wasm: %s: %s (outcome %d)\n", package_path,
                result == SOL_WASM_SCALAR_UNSUPPORTED_CLOSURE ? "unsupported scalar Wasm closure"
                    : "scalar Wasm build failed", (int)result);
            diagnostics(package_path, &d);
            goto done;
        }
        ok = publish(output_path, output.bytes.bytes, output.bytes.count);
    }
done:
    sol_wasm_represented_output_free(&represented_output);
    sol_wasm_scalar_output_free(&output);
    sol_mir_runtime_lowered_program_free(&lowered);
    sol_mir_runtime_handler_abi_free(&handler);
    sol_mir_runtime_host_abi_free(&host);
    sol_mir_runtime_cleanup_free(&cleanup);
    sol_mir_runtime_values_free(&values);
    sol_mir_runtime_conventions_free(&conventions);
    sol_mir_concrete_program_free(&concrete);
    sol_diagnostics_free(&d);
    sol_validated_ir_free(validated);
    sol_compilation_free(session);
    free(root);
    return ok ? 0 : 1;
}
