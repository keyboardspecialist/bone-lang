#define _POSIX_C_SOURCE 200809L

#include "sol/compilation.h"
#include "sol/contract_diff.h"
#include "sol/contract_view.h"
#include "sol/diagnostic.h"
#include "sol/formatter.h"
#include "sol/interpreter.h"
#include "sol/merge.h"
#include "sol/package.h"
#include "sol/patch.h"
#include "sol/source.h"
#include "validated_ir_internal.h"
#include "wasm_cli.h"

#ifdef SOL_CLI_HAS_WASM
#include "emit_wasm_cli.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void sol_print_usage(FILE *stream) {
    fputs(
        "usage: sol check [--diagnostic-format=human|json] <file.sol|package-directory>\n"
        "       sol inspect <file.sol|package-directory>\n"
        "       sol effects [--diagnostic-format=human|json] <file.sol|package-directory>\n"
        "       sol contracts [--all] [--stats] [--targets] [--diagnostic-format=human|json] <file.sol|package-directory>\n"
        "       sol diff <old-file.sol|old-package> <new-file.sol|new-package>\n"
        "       sol show <file.sol|package-directory> <target>\n"
        "       sol patch [--dry-run] <file.sol|package-directory> <patch-file|->\n"
        "       sol merge [--dry-run] <base> <ours> <theirs> -o <output-directory>\n"
        "       sol merge-file <base.sol> <ours.sol> <theirs.sol> [<path-label>]\n"
        "       sol test [--wasm] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N] <file.sol|package-directory>\n"
        "       sol run [--wasm] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N] [--config=KEY=VALUE | --i64=VALUE ...] <file.sol|package-directory> [-- arguments...]\n"
        "       sol build <file.sol|package-directory> -o <out.wasm>\n"
        "       sol emit-wasm [--represented] <package-directory> -o <file>\n"
        "       sol emit-wasm --max-steps=N <package-directory> -o <file>\n"
        "       sol fmt [--check|--stdout] <file.sol|package-directory>\n"
        "       sol --version\n",
        stream
    );
}

static bool sol_write_all(int descriptor, const char *text, size_t length) {
    size_t written = 0;
    while (written < length) {
        ssize_t result = write(descriptor, text + written, length - written);
        if (result < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (result == 0) {
            errno = EIO;
            return false;
        }
        written += (size_t)result;
    }
    return true;
}

typedef struct {
    const char *path;
    const SolSource *source;
    struct stat loaded_status;
    char *temporary;
    char *backup;
    bool original_in_backup;
} SolFormatWrite;

static bool sol_same_file_status(const struct stat *left, const struct stat *right) {
    return left->st_dev == right->st_dev
        && left->st_ino == right->st_ino
        && left->st_mode == right->st_mode
        && left->st_nlink == right->st_nlink
        && left->st_uid == right->st_uid
        && left->st_gid == right->st_gid
        && left->st_rdev == right->st_rdev
        && left->st_size == right->st_size
        && left->st_mtime == right->st_mtime
        && left->st_ctime == right->st_ctime;
}

static bool sol_format_write_unchanged(const SolFormatWrite *write, bool *changed) {
    *changed = false;
    struct stat path_status;
    if (lstat(write->path, &path_status) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) *changed = true;
        return false;
    }
    if (!S_ISREG(path_status.st_mode)
        || !sol_same_file_status(&write->loaded_status, &path_status)) {
        *changed = true;
        return false;
    }

    int descriptor = open(write->path, O_RDONLY);
    if (descriptor < 0) {
        if (errno == ENOENT || errno == ENOTDIR || errno == ELOOP) *changed = true;
        return false;
    }
    struct stat before;
    struct stat after;
    bool complete = fstat(descriptor, &before) == 0;
    if (complete && (!S_ISREG(before.st_mode)
        || !sol_same_file_status(&write->loaded_status, &before))) {
        *changed = true;
        complete = false;
    }
    size_t offset = 0;
    char buffer[16384];
    while (complete && offset < write->source->length) {
        size_t remaining = write->source->length - offset;
        size_t requested = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        ssize_t received = read(descriptor, buffer, requested);
        if (received < 0) {
            if (errno == EINTR) continue;
            complete = false;
        } else if (received == 0) {
            *changed = true;
            complete = false;
        } else if (memcmp(buffer, write->source->text + offset, (size_t)received) != 0) {
            *changed = true;
            complete = false;
        } else {
            offset += (size_t)received;
        }
    }
    if (complete) {
        char extra;
        ssize_t received;
        do {
            received = read(descriptor, &extra, 1);
        } while (received < 0 && errno == EINTR);
        if (received > 0) {
            *changed = true;
            complete = false;
        } else if (received < 0) {
            complete = false;
        }
    }
    if (complete && fstat(descriptor, &after) != 0) complete = false;
    if (complete && (!sol_same_file_status(&before, &after)
        || !sol_same_file_status(&write->loaded_status, &after))) {
        *changed = true;
        complete = false;
    }
    int error = errno;
    if (close(descriptor) != 0 && complete) {
        complete = false;
        error = errno;
    }
    errno = error;
    return complete;
}

static bool sol_create_sibling(
    const char *path, const char *suffix, char **temporary, int *descriptor
) {
    size_t path_length = strlen(path);
    size_t suffix_length = strlen(suffix);
    if (path_length > SIZE_MAX - suffix_length - 1) {
        errno = ENAMETOOLONG;
        return false;
    }
    *temporary = malloc(path_length + suffix_length + 1);
    if (*temporary == NULL) {
        errno = ENOMEM;
        return false;
    }
    memcpy(*temporary, path, path_length);
    memcpy(*temporary + path_length, suffix, suffix_length + 1);
    *descriptor = mkstemp(*temporary);
    if (*descriptor >= 0) return true;
    free(*temporary);
    *temporary = NULL;
    return false;
}

static void sol_format_writes_cleanup(SolFormatWrite *writes, size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (writes[index].temporary != NULL && unlink(writes[index].temporary) != 0) {
            fprintf(
                stderr,
                "sol: warning: cannot remove formatter staging file '%s': %s\n",
                writes[index].temporary,
                strerror(errno)
            );
        }
        if (writes[index].backup != NULL && !writes[index].original_in_backup) {
            if (unlink(writes[index].backup) != 0) {
                fprintf(
                    stderr,
                    "sol: warning: cannot remove formatter backup reservation '%s': %s\n",
                    writes[index].backup,
                    strerror(errno)
                );
            }
        }
        free(writes[index].temporary);
        free(writes[index].backup);
    }
    free(writes);
}

static bool sol_fsync_parent(const char *path) {
    const char *slash = strrchr(path, '/');
    size_t length = slash == NULL ? 1 : (size_t)(slash - path);
    if (slash == path) length = 1;
    char *directory = malloc(length + 1);
    if (directory == NULL) {
        errno = ENOMEM;
        return false;
    }
    if (slash == NULL) {
        directory[0] = '.';
    } else {
        memcpy(directory, path, length);
    }
    directory[length] = '\0';
    int descriptor = open(directory, O_RDONLY);
    free(directory);
    if (descriptor < 0) return false;
    bool complete = fsync(descriptor) == 0;
    int error = errno;
    if (close(descriptor) != 0 && complete) {
        complete = false;
        error = errno;
    }
    errno = error;
    return complete;
}

static bool sol_rollback_format_writes(SolFormatWrite *writes, size_t count) {
    bool complete = true;
    while (count > 0) {
        SolFormatWrite *write = &writes[--count];
        if (!write->original_in_backup) continue;
        if (rename(write->backup, write->path) != 0) {
            fprintf(
                stderr,
                "sol: cannot restore '%s' after formatter write failure: %s\n",
                write->path,
                strerror(errno)
            );
            complete = false;
        } else {
            write->original_in_backup = false;
            free(write->backup);
            write->backup = NULL;
            if (!sol_fsync_parent(write->path)) {
                fprintf(
                    stderr,
                    "sol: cannot sync restored '%s' after formatter write failure: %s\n",
                    write->path,
                    strerror(errno)
                );
                complete = false;
            }
        }
    }
    return complete;
}

static bool sol_format_write_transaction(
    const SolPackage *package,
    const SolFormatted *formatted,
    const struct stat *loaded_statuses
) {
    static const char stage_suffix[] = ".solfmt-stage.XXXXXX";
    static const char backup_suffix[] = ".solfmt-backup.XXXXXX";
    size_t count = 0;
    for (size_t index = 0; index < package->file_count; ++index) {
        const SolSource *source = &package->files[index].source;
        if (source->length != formatted[index].length
            || memcmp(source->text, formatted[index].text, source->length) != 0) {
            ++count;
        }
    }
    if (count == 0) return true;

    SolFormatWrite *writes = calloc(count, sizeof(*writes));
    if (writes == NULL) {
        fprintf(stderr, "sol: out of memory while preparing formatter writes\n");
        return false;
    }

    size_t write_index = 0;
    bool complete = true;
    for (size_t index = 0; index < package->file_count && complete; ++index) {
        const SolSource *source = &package->files[index].source;
        if (source->length == formatted[index].length
            && memcmp(source->text, formatted[index].text, source->length) == 0) {
            continue;
        }
        SolFormatWrite *write = &writes[write_index++];
        write->path = package->files[index].path;
        write->source = source;
        write->loaded_status = loaded_statuses[index];

        int descriptor = -1;
        if (!sol_create_sibling(write->path, stage_suffix, &write->temporary, &descriptor)) {
            fprintf(stderr, "sol: cannot stage '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }
        bool staged = sol_write_all(descriptor, formatted[index].text, formatted[index].length);
        // Formatter rewrites preserve mode bits only, not ownership or extended attributes.
        if (staged && fchmod(descriptor, write->loaded_status.st_mode & 07777) != 0) staged = false;
        if (staged && fsync(descriptor) != 0) staged = false;
        int error = errno;
        if (close(descriptor) != 0 && staged) {
            staged = false;
            error = errno;
        }
        errno = error;
        if (!staged) {
            fprintf(stderr, "sol: cannot stage '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }

        int backup_descriptor = -1;
        if (!sol_create_sibling(
            write->path, backup_suffix, &write->backup, &backup_descriptor
        )) {
            fprintf(stderr, "sol: cannot reserve backup for '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }
        if (close(backup_descriptor) != 0) {
            fprintf(stderr, "sol: cannot reserve backup for '%s': %s\n", write->path, strerror(errno));
            complete = false;
        }
    }
    if (!complete) {
        sol_format_writes_cleanup(writes, count);
        return false;
    }

    for (size_t index = 0; index < count; ++index) {
        bool changed;
        if (sol_format_write_unchanged(&writes[index], &changed)) continue;
        if (changed) {
            fprintf(stderr, "sol: concurrent modification of '%s'; formatter write aborted\n", writes[index].path);
        } else {
            fprintf(stderr, "sol: cannot verify '%s' before formatter write: %s\n", writes[index].path, strerror(errno));
        }
        sol_format_writes_cleanup(writes, count);
        return false;
    }

    size_t committed = 0;
    for (; committed < count; ++committed) {
        SolFormatWrite *write = &writes[committed];
        if (rename(write->path, write->backup) != 0) break;
        write->original_in_backup = true;
        if (rename(write->temporary, write->path) != 0) break;
        free(write->temporary);
        write->temporary = NULL;
    }
    if (committed != count) {
        int error = errno;
        sol_rollback_format_writes(writes, committed + 1);
        fprintf(stderr, "sol: cannot commit formatter write for '%s': %s\n", writes[committed].path, strerror(error));
        sol_format_writes_cleanup(writes, count);
        return false;
    }

    for (size_t index = 0; index < count; ++index) {
        if (!sol_fsync_parent(writes[index].path)) {
            int error = errno;
            sol_rollback_format_writes(writes, count);
            fprintf(stderr, "sol: cannot sync formatter write for '%s': %s\n", writes[index].path, strerror(error));
            sol_format_writes_cleanup(writes, count);
            return false;
        }
    }
    for (size_t index = 0; index < count; ++index) {
        if (unlink(writes[index].backup) != 0) {
            fprintf(
                stderr,
                "sol: warning: cannot remove formatter backup '%s' for '%s': %s\n",
                writes[index].backup,
                writes[index].path,
                strerror(errno)
            );
        } else {
            writes[index].original_in_backup = false;
            free(writes[index].backup);
            writes[index].backup = NULL;
        }
    }
    for (size_t index = 0; index < count; ++index) {
        if (!sol_fsync_parent(writes[index].path)) {
            fprintf(
                stderr,
                "sol: warning: cannot sync formatter cleanup for '%s': %s\n",
                writes[index].path,
                strerror(errno)
            );
        }
    }
    sol_format_writes_cleanup(writes, count);
    return true;
}

static int sol_fmt_path(const char *path, bool check, bool to_stdout) {
    struct stat operand_status;
    if (lstat(path, &operand_status) == 0 && S_ISLNK(operand_status.st_mode)) {
        fprintf(stderr, "sol: refusing to format symbolic link '%s'\n", path);
        return 1;
    }
    SolPackage package;
    SolDiagnostics diagnostics;
    char load_error[512];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    if (!sol_package_load(&package, path, &diagnostics, load_error, sizeof(load_error))) {
        fprintf(stderr, "sol: %s\n", load_error);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&package);
        return 1;
    }
    if (to_stdout && package.is_directory) {
        fputs("sol: fmt --stdout accepts only a regular .sol file\n", stderr);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&package);
        return 2;
    }
    if (diagnostics.count != 0) {
        sol_package_diagnostics_render_human(stderr, &package, &diagnostics);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&package);
        return 1;
    }

    struct stat *loaded_statuses = NULL;
    if (!check && !to_stdout) {
        loaded_statuses = calloc(package.file_count, sizeof(*loaded_statuses));
        if (loaded_statuses == NULL && package.file_count != 0) {
            fprintf(stderr, "sol: out of memory while preparing formatter writes\n");
            sol_diagnostics_free(&diagnostics);
            sol_package_free(&package);
            return 1;
        }
        for (size_t index = 0; index < package.file_count; ++index) {
            const char *file_path = package.files[index].path;
            if (lstat(file_path, &loaded_statuses[index]) != 0) {
                fprintf(stderr, "sol: cannot inspect '%s': %s\n", file_path, strerror(errno));
                free(loaded_statuses);
                sol_diagnostics_free(&diagnostics);
                sol_package_free(&package);
                return 1;
            }
            if (!S_ISREG(loaded_statuses[index].st_mode)) {
                fprintf(stderr, "sol: refusing to rewrite non-regular file '%s'\n", file_path);
                free(loaded_statuses);
                sol_diagnostics_free(&diagnostics);
                sol_package_free(&package);
                return 1;
            }
        }
    }

    SolFormatted *formatted = calloc(package.file_count, sizeof(*formatted));
    if (formatted == NULL) {
        fprintf(stderr, "sol: out of memory while formatting '%s'\n", path);
        free(loaded_statuses);
        sol_diagnostics_free(&diagnostics);
        sol_package_free(&package);
        return 1;
    }

    bool complete = true;
    for (size_t index = 0; index < package.file_count; ++index) {
        SolDiagnostics file_diagnostics;
        sol_formatted_init(&formatted[index]);
        sol_diagnostics_init(&file_diagnostics);
        if (!sol_format_source(
            &package.files[index].source, &formatted[index], &file_diagnostics
        )) {
            if (file_diagnostics.count != 0) {
                sol_diagnostics_render_human(
                    stderr, &package.files[index].source, &file_diagnostics
                );
            } else {
                fprintf(
                    stderr,
                    "sol: out of memory while formatting '%s'\n",
                    package.files[index].path
                );
            }
            complete = false;
        }
        sol_diagnostics_free(&file_diagnostics);
        if (!complete) break;
    }

    int result = complete ? 0 : 1;
    if (complete && to_stdout) {
        if (!sol_write_all(STDOUT_FILENO, formatted[0].text, formatted[0].length)) {
            fprintf(stderr, "sol: cannot write formatted source: %s\n", strerror(errno));
            result = 1;
        }
    } else if (complete && check) {
        for (size_t index = 0; index < package.file_count; ++index) {
            const SolSource *source = &package.files[index].source;
            if (source->length != formatted[index].length
                || memcmp(source->text, formatted[index].text, source->length) != 0) {
                fprintf(stderr, "%s: not formatted\n", package.files[index].path);
                result = 1;
            }
        }
    } else if (complete) {
        if (!sol_format_write_transaction(&package, formatted, loaded_statuses)) result = 1;
    }

    for (size_t index = 0; index < package.file_count; ++index) {
        sol_formatted_free(&formatted[index]);
    }
    free(formatted);
    free(loaded_statuses);
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
    return result;
}

static void sol_print_json_string(FILE *stream, const char *text);

static void sol_render_cli_error(
    FILE *stream, const char *kind, const char *message, const char *path
) {
    fputs("{\"schema\":\"sol.cli-error/1\",\"kind\":", stream);
    sol_print_json_string(stream, kind);
    fputs(",\"message\":", stream);
    sol_print_json_string(stream, message);
    fputs(",\"path\":", stream);
    sol_print_json_string(stream, path);
    fputs("}\n", stream);
}

static int sol_cli_infrastructure_failure(
    const char *path, bool json, const char *message
) {
    if (json) sol_render_cli_error(stdout, "infrastructure", message, path);
    else fprintf(stderr, "sol: %s\n", message);
    return 1;
}

/* Explains a compilation that stopped without a source diagnostic to blame:
   the exhausted compiler resource limit when there is one, else memory. */
static void sol_render_resource_failure(
    const SolCompilationSession *session, const char *path, bool json
) {
    char message[160];
    const char *limit = sol_compilation_resource_limit(session);
    if (limit == NULL) {
        snprintf(message, sizeof(message),
            "compilation stopped because the compiler ran out of memory");
    } else {
        snprintf(message, sizeof(message),
            "compilation stopped at a compiler resource limit: %s", limit);
    }
    if (json) sol_render_cli_error(stdout, "infrastructure", message, path);
    else fprintf(stderr, "sol: %s\n", message);
}

static void sol_render_failure_diagnostics_human(
    const SolCompilationSession *session, const char *path
) {
    (void)sol_compilation_diagnostics_render_human(stderr, session);
    if (sol_compilation_resource_limit(session) != NULL) {
        sol_render_resource_failure(session, path, false);
    }
}

/* The JSON counterpart: the diagnostics array, then the exhausted limit as a
   CLI error object on its own line. */
static void sol_render_failure_diagnostics_json(
    const SolCompilationSession *session, const char *path
) {
    (void)sol_compilation_diagnostics_render_json(stdout, session);
    if (sol_compilation_resource_limit(session) != NULL) {
        sol_render_resource_failure(session, path, true);
    }
}

static int sol_check_path(const char *path, bool json) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        if (json) sol_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        else fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    const char *error = sol_compilation_error(session);
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, json,
            "compilation result is unavailable");
    }
    if (json && outcome == SOL_COMPILATION_LOAD_FAILED) {
        sol_render_cli_error(stdout, "load", error, path);
    } else if (json && outcome == SOL_COMPILATION_RESOURCE_FAILED
        && summary.diagnostic_count == 0) {
        sol_render_resource_failure(session, path, true);
    } else if (json) {
        sol_render_failure_diagnostics_json(session, path);
    } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "sol: %s\n", error);
    } else if (summary.diagnostic_count != 0) {
        sol_render_failure_diagnostics_human(session, path);
    } else if (outcome != SOL_COMPILATION_SUCCEEDED) {
        sol_render_resource_failure(session, path, false);
    } else if (summary.is_directory) {
        printf("checked %s: %zu file%s, %zu declaration%s\n", path,
            summary.file_count,
            summary.file_count == 1 ? "" : "s",
            summary.declaration_count,
            summary.declaration_count == 1 ? "" : "s");
    } else {
        printf("checked %s: %zu declaration%s\n", path,
            summary.declaration_count,
            summary.declaration_count == 1 ? "" : "s");
    }
    sol_compilation_free(session);
    return outcome == SOL_COMPILATION_SUCCEEDED ? 0 : 1;
}

static bool sol_json_continuation(unsigned char byte) {
    return byte >= 0x80 && byte <= 0xbf;
}

static size_t sol_json_utf8_length(const unsigned char *text) {
    unsigned char first = text[0];
    if (first < 0x80) return 1;
    unsigned char second = text[1];
    if (second == 0) return 0;
    if (first >= 0xc2 && first <= 0xdf) {
        return sol_json_continuation(second) ? 2 : 0;
    }
    unsigned char third = text[2];
    if (third == 0 || !sol_json_continuation(third)) return 0;
    if ((first == 0xe0 && second >= 0xa0 && second <= 0xbf)
        || ((first >= 0xe1 && first <= 0xec) && sol_json_continuation(second))
        || (first == 0xed && second >= 0x80 && second <= 0x9f)
        || ((first == 0xee || first == 0xef) && sol_json_continuation(second))) {
        return 3;
    }
    if (first < 0xf0 || first > 0xf4) return 0;
    unsigned char fourth = text[3];
    if (fourth == 0 || !sol_json_continuation(fourth)) return 0;
    if ((first == 0xf0 && second >= 0x90 && second <= 0xbf)
        || ((first >= 0xf1 && first <= 0xf3) && sol_json_continuation(second))
        || (first == 0xf4 && second >= 0x80 && second <= 0x8f)) return 4;
    return 0;
}

static void sol_print_json_string(FILE *stream, const char *text) {
    fputc('"', stream);
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor != 0) {
        size_t utf8_length = sol_json_utf8_length(cursor);
        if (*cursor >= 0x80 && utf8_length != 0) {
            (void)fwrite(cursor, 1, utf8_length, stream);
            cursor += utf8_length;
            continue;
        }
        if (*cursor == '"') fputs("\\\"", stream);
        else if (*cursor == '\\') fputs("\\\\", stream);
        else if (*cursor == '\n') fputs("\\n", stream);
        else if (*cursor == '\r') fputs("\\r", stream);
        else if (*cursor == '\t') fputs("\\t", stream);
        else if (*cursor < 0x20 || *cursor >= 0x80) {
            fprintf(stream, "\\u%04x", (unsigned int)*cursor);
        }
        else fputc((int)*cursor, stream);
        ++cursor;
    }
    fputc('"', stream);
}

#define SOL_RUN_INPUT_LIMIT 256
#define SOL_RUN_INPUT_BYTE_LIMIT 1048576
#define SOL_RUN_CONSOLE_BYTE_LIMIT 1048576

/* Deterministic `sol run` / `sol test` execution budgets. The interpreter runs
   on a dedicated thread whose stack is sized from the call depth limit, so the
   limit is reached before the native stack can overflow. */
#define SOL_RUN_DEFAULT_MAX_STEPS UINT64_C(10000000000)
#define SOL_RUN_DEFAULT_MAX_DEPTH 10000u
#define SOL_RUN_MAX_DEPTH_LIMIT 1000000u
#define SOL_RUN_STACK_BYTES_PER_CALL ((size_t)64 * 1024)
#define SOL_RUN_STACK_RESERVE_BYTES ((size_t)16 * 1024 * 1024)

typedef struct {
    size_t max_steps;
    size_t max_depth;
} SolRunLimits;

static SolRunLimits sol_run_default_limits(void) {
    return (SolRunLimits){
        .max_steps = SOL_RUN_DEFAULT_MAX_STEPS > SIZE_MAX
            ? SIZE_MAX : (size_t)SOL_RUN_DEFAULT_MAX_STEPS,
        .max_depth = SOL_RUN_DEFAULT_MAX_DEPTH,
    };
}

static size_t sol_run_scaled_limit(size_t steps, size_t factor, size_t minimum) {
    size_t scaled = steps > SIZE_MAX / factor ? SIZE_MAX : steps * factor;
    return scaled < minimum ? minimum : scaled;
}

/* Value-node, text-byte, and host-call budgets are cumulative work meters like
   the step count, so they scale with it instead of bounding a long run first. */
static void sol_run_apply_limits(SolInterpreterRequest *request, const SolRunLimits *limits) {
    request->limits = (SolInterpreterLimits){
        .steps = limits->max_steps,
        .call_depth = limits->max_depth,
        .value_nodes = sol_run_scaled_limit(limits->max_steps, 16, 100000),
        .text_bytes = sol_run_scaled_limit(limits->max_steps, 128, 1024 * 1024),
        .host_calls = sol_run_scaled_limit(limits->max_steps, 1, 10000),
    };
    request->stack_bytes = limits->max_depth * SOL_RUN_STACK_BYTES_PER_CALL
        + SOL_RUN_STACK_RESERVE_BYTES / 2;
}

static bool sol_run_parse_limit(const char *text, size_t maximum, size_t *value) {
    size_t parsed = 0;
    if (*text == '\0') return false;
    for (; *text != '\0'; ++text) {
        if (*text < '0' || *text > '9') return false;
        size_t digit = (size_t)(*text - '0');
        if (parsed > (maximum - digit) / 10) return false;
        parsed = parsed * 10 + digit;
    }
    if (parsed == 0) return false;
    *value = parsed;
    return true;
}

/* Returns 0 when current is not a limit option, 1 when parsed, -1 when invalid. */
static int sol_run_parse_limit_option(const char *current, SolRunLimits *limits) {
    if (strncmp(current, "--max-steps=", 12) == 0) {
        if (sol_run_parse_limit(current + 12, SIZE_MAX, &limits->max_steps)) return 1;
        fputs("sol: --max-steps requires a positive decimal step count\n", stderr);
        return -1;
    }
    if (strncmp(current, "--max-depth=", 12) == 0) {
        if (sol_run_parse_limit(current + 12, SOL_RUN_MAX_DEPTH_LIMIT, &limits->max_depth)
            && limits->max_depth <= (SIZE_MAX - SOL_RUN_STACK_RESERVE_BYTES)
                / SOL_RUN_STACK_BYTES_PER_CALL) return 1;
        fprintf(stderr, "sol: --max-depth requires a decimal call depth from 1 through %u\n",
            SOL_RUN_MAX_DEPTH_LIMIT);
        return -1;
    }
    return 0;
}

typedef struct {
    const char *key;
    size_t key_length;
    const char *value;
    size_t value_length;
} SolRunConfiguration;

typedef struct {
    bool json;
    /* Execute through the Wasm backend instead of the interpreter. */
    bool wasm;
    const char **arguments;
    size_t argument_count;
    SolHostValue *argument_values;
    SolRunConfiguration *configuration;
    SolHostValue *configuration_values;
    size_t configuration_count;
    char *console;
    size_t console_length;
    size_t console_capacity;
    /* True when '--' was given, even with no arguments after it. */
    bool arguments_supplied;
} SolRunHost;

static void sol_run_host_failure(
    SolInterpreterHostFailure *failure,
    const char *message
) {
    size_t length = strlen(message);
    if (length > sizeof(failure->bytes)) length = sizeof(failure->bytes);
    memcpy(failure->bytes, message, length);
    failure->length = length;
}

static bool sol_run_console_write(
    void *context,
    const SolHostValue *arguments,
    size_t argument_count,
    SolHostValue *result,
    SolInterpreterHostFailure *failure
) {
    SolRunHost *host = context;
    if (argument_count != 1 || arguments[0].kind != SOL_HOST_VALUE_TEXT) {
        sol_run_host_failure(failure, "Console.write received an invalid argument");
        return false;
    }
    const char *bytes = arguments[0].as.text.bytes;
    size_t length = arguments[0].as.text.length;
    if (!host->json) {
        if (!sol_write_all(STDOUT_FILENO, bytes, length)) {
            sol_run_host_failure(failure, "cannot write application console output");
            return false;
        }
    } else {
        if (length > SOL_RUN_CONSOLE_BYTE_LIMIT - host->console_length) {
            sol_run_host_failure(failure, "application console output limit exceeded");
            return false;
        }
        size_t required = host->console_length + length;
        if (required > host->console_capacity) {
            size_t capacity = host->console_capacity == 0 ? 256 : host->console_capacity;
            while (capacity < required) {
                size_t next = capacity > SOL_RUN_CONSOLE_BYTE_LIMIT / 2
                    ? SOL_RUN_CONSOLE_BYTE_LIMIT : capacity * 2;
                if (next <= capacity) break;
                capacity = next;
            }
            char *console = realloc(host->console, capacity);
            if (console == NULL) {
                sol_run_host_failure(failure, "cannot buffer application console output");
                return false;
            }
            host->console = console;
            host->console_capacity = capacity;
        }
        if (length != 0) memcpy(host->console + host->console_length, bytes, length);
        host->console_length += length;
    }
    result->kind = SOL_HOST_VALUE_UNIT;
    return true;
}

static bool sol_run_arguments_count(
    void *context,
    const SolHostValue *arguments,
    size_t argument_count,
    SolHostValue *result,
    SolInterpreterHostFailure *failure
) {
    SolRunHost *host = context;
    (void)arguments;
    if (argument_count != 0) {
        sol_run_host_failure(failure, "Arguments.count received an invalid argument");
        return false;
    }
    result->kind = SOL_HOST_VALUE_INT64;
    result->as.integer = (int64_t)host->argument_count;
    return true;
}

static bool sol_run_arguments_get(
    void *context,
    const SolHostValue *arguments,
    size_t argument_count,
    SolHostValue *result,
    SolInterpreterHostFailure *failure
) {
    SolRunHost *host = context;
    if (argument_count != 1 || arguments[0].kind != SOL_HOST_VALUE_INT64) {
        sol_run_host_failure(failure, "Arguments.get received an invalid argument");
        return false;
    }
    result->kind = SOL_HOST_VALUE_OPTION;
    result->as.sum.is_error = false;
    int64_t index = arguments[0].as.integer;
    result->as.sum.value = index < 0 || (uint64_t)index >= host->argument_count
        ? NULL : &host->argument_values[(size_t)index];
    return true;
}

static bool sol_run_configuration_read(
    void *context,
    const SolHostValue *arguments,
    size_t argument_count,
    SolHostValue *result,
    SolInterpreterHostFailure *failure
) {
    SolRunHost *host = context;
    if (argument_count != 1 || arguments[0].kind != SOL_HOST_VALUE_TEXT) {
        sol_run_host_failure(failure, "Configuration.read received an invalid argument");
        return false;
    }
    result->kind = SOL_HOST_VALUE_OPTION;
    result->as.sum.is_error = false;
    result->as.sum.value = NULL;
    for (size_t index = 0; index < host->configuration_count; ++index) {
        const SolRunConfiguration *entry = &host->configuration[index];
        if (entry->key_length == arguments[0].as.text.length
            && memcmp(entry->key, arguments[0].as.text.bytes, entry->key_length) == 0) {
            result->as.sum.value = &host->configuration_values[index];
            break;
        }
    }
    return true;
}

static const char *sol_run_runtime_code(SolInterpreterCode code) {
    switch (code) {
        case SOL_INTERPRETER_INVALID_REQUEST: return "SOL-RUNTIME-INVALID-REQUEST";
        case SOL_INTERPRETER_INVALID_IR: return "SOL-RUNTIME-INVALID-IR";
        case SOL_INTERPRETER_UNSUPPORTED_CONTRACT_POLICY:
            return "SOL-RUNTIME-UNSUPPORTED-CONTRACT-POLICY";
        case SOL_INTERPRETER_TYPE_INVARIANT: return "SOL-RUNTIME-TYPE-INVARIANT";
        case SOL_INTERPRETER_UNBOUND_OPERATION: return "SOL-RUNTIME-UNBOUND-OPERATION";
        case SOL_INTERPRETER_HOST_ERROR: return "SOL-RUNTIME-HOST-ERROR";
        case SOL_INTERPRETER_INTEGER_OVERFLOW: return "SOL-RUNTIME-INTEGER-OVERFLOW";
        case SOL_INTERPRETER_DIVISION_BY_ZERO: return "SOL-RUNTIME-DIVISION-BY-ZERO";
        case SOL_INTERPRETER_STEP_LIMIT: return "SOL-RUNTIME-STEP-LIMIT";
        case SOL_INTERPRETER_CALL_DEPTH_LIMIT: return "SOL-RUNTIME-CALL-DEPTH-LIMIT";
        case SOL_INTERPRETER_VALUE_LIMIT: return "SOL-RUNTIME-VALUE-LIMIT";
        case SOL_INTERPRETER_TEXT_LIMIT: return "SOL-RUNTIME-TEXT-LIMIT";
        case SOL_INTERPRETER_HOST_CALL_LIMIT: return "SOL-RUNTIME-HOST-CALL-LIMIT";
        case SOL_INTERPRETER_NO_MATCH: return "SOL-RUNTIME-NO-MATCH";
        case SOL_INTERPRETER_PANIC: return "SOL-RUNTIME-PANIC";
        case SOL_INTERPRETER_REACHED_UNREACHABLE:
            return "SOL-RUNTIME-REACHED-UNREACHABLE";
        case SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED:
            return "SOL-RUNTIME-REQUIRE-FALLBACK-RETURNED";
        case SOL_INTERPRETER_REQUIRE_VIOLATION:
            return "SOL-RUNTIME-REQUIRE-VIOLATION";
        case SOL_INTERPRETER_ENSURE_VIOLATION:
            return "SOL-RUNTIME-ENSURE-VIOLATION";
        case SOL_INTERPRETER_REFINEMENT_VIOLATION:
            return "SOL-RUNTIME-REFINEMENT-VIOLATION";
        case SOL_INTERPRETER_INTERNAL_INVARIANT: return "SOL-RUNTIME-INTERNAL";
        case SOL_INTERPRETER_OK: return "SOL-RUNTIME-OK";
    }
    return "SOL-RUNTIME-UNKNOWN";
}

static void sol_print_base64(FILE *stream, const char *bytes, size_t length) {
    static const char alphabet[]
        = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    fputc('"', stream);
    for (size_t index = 0; index < length; index += 3) {
        size_t remaining = length - index;
        unsigned int value = (unsigned int)(unsigned char)bytes[index] << 16;
        if (remaining > 1) value |= (unsigned int)(unsigned char)bytes[index + 1] << 8;
        if (remaining > 2) value |= (unsigned int)(unsigned char)bytes[index + 2];
        fputc(alphabet[(value >> 18) & 63], stream);
        fputc(alphabet[(value >> 12) & 63], stream);
        fputc(remaining > 1 ? alphabet[(value >> 6) & 63] : '=', stream);
        fputc(remaining > 2 ? alphabet[value & 63] : '=', stream);
    }
    fputc('"', stream);
}

static void sol_run_json_prefix(FILE *stream, const char *outcome, const SolRunHost *host) {
    fputs("{\"schema\":\"sol.run-result\",\"version\":1,\"outcome\":", stream);
    sol_print_json_string(stream, outcome);
    fputs(",\"console\":{\"encoding\":\"base64\",\"data\":", stream);
    sol_print_base64(stream, host->console, host->console_length);
    fputc('}', stream);
}

static void sol_run_render_application_error(
    bool json,
    const char *code,
    const char *message,
    const char *path,
    const SolRunHost *host
) {
    if (!json) {
        fprintf(stderr, "sol: application error [%s] %s: %s\n", code, path, message);
        return;
    }
    sol_run_json_prefix(stdout, "application_boundary_error", host);
    fputs(",\"exit_status\":null,\"diagnostic\":{\"code\":", stdout);
    sol_print_json_string(stdout, code);
    fputs(",\"message\":", stdout); sol_print_json_string(stdout, message);
    fputs(",\"path\":", stdout); sol_print_json_string(stdout, path);
    fputs(",\"offset\":0}}\n", stdout);
}

static void sol_run_render_runtime_error(
    bool json,
    const SolInterpreterResult *result,
    const SolRunHost *host
) {
    const char *code = sol_run_runtime_code(result->diagnostic.code);
    if (!json) {
        fprintf(stderr, "sol: runtime error [%s] %s:%zu:%zu: %s\n",
            code, result->diagnostic.file, result->diagnostic.line,
            result->diagnostic.column, result->diagnostic.message);
        return;
    }
    sol_run_json_prefix(stdout, "runtime_error", host);
    fputs(",\"exit_status\":null,\"diagnostic\":{\"code\":", stdout);
    sol_print_json_string(stdout, code);
    fputs(",\"message\":", stdout);
    sol_print_json_string(stdout, result->diagnostic.message);
    fputs(",\"path\":", stdout); sol_print_json_string(stdout, result->diagnostic.file);
    fprintf(stdout, ",\"offset\":%zu}}\n", result->diagnostic.file_offset);
}

static bool sol_run_wire_host(
    const SolValidatedIr *validated,
    SolHostRegistry *registry,
    SolRunHost *host
) {
    SolEntrypointView entrypoint;
    if (!sol_validated_ir_entrypoint(validated, &entrypoint)) return false;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        SolEntrypointParameterView parameter;
        if (!sol_validated_ir_entrypoint_parameter_at(validated, index, &parameter)
            || !sol_host_registry_bind_root(registry, index)) return false;
        if (strcmp(parameter.capability, "Console") == 0
            && sol_host_registry_profile_required(
                registry, index, SOL_HOST_PROFILE_CONSOLE_WRITE)
            && !sol_host_registry_allow(
                registry, index, "write", sol_run_console_write, host)) return false;
        if (strcmp(parameter.capability, "Arguments") == 0) {
            if (sol_host_registry_profile_required(
                    registry, index, SOL_HOST_PROFILE_ARGUMENTS_COUNT)
                && !sol_host_registry_allow(
                    registry, index, "count", sol_run_arguments_count, host)) return false;
            if (sol_host_registry_profile_required(
                    registry, index, SOL_HOST_PROFILE_ARGUMENTS_GET)
                && !sol_host_registry_allow(
                    registry, index, "get", sol_run_arguments_get, host)) return false;
        }
        if (strcmp(parameter.capability, "Configuration") == 0
            && sol_host_registry_profile_required(
                registry, index, SOL_HOST_PROFILE_CONFIGURATION_READ)
            && !sol_host_registry_allow(
                registry, index, "read", sol_run_configuration_read, host)) return false;
    }
    return true;
}

static bool sol_run_parse_i64(const char *text, int64_t *value) {
    bool negative = *text == '-';
    if (negative) ++text;
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    uint64_t magnitude = 0;
    size_t digits = 0;
    for (; *text != '\0'; ++text) {
        if (*text < '0' || *text > '9' || ++digits > 19) return false;
        unsigned int digit = (unsigned int)(*text - '0');
        if (magnitude > (limit - digit) / 10) return false;
        magnitude = magnitude * 10 + digit;
    }
    if (digits == 0) return false;
    *value = negative ? (magnitude == (uint64_t)INT64_MAX + 1
        ? INT64_MIN : -(int64_t)magnitude) : (int64_t)magnitude;
    return true;
}

static int sol_run_path(const char *path, bool json, SolRunHost *host,
    const int64_t *scalars, size_t scalar_count, const SolRunLimits *limits) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) return sol_cli_infrastructure_failure(path, json,
        "compilation stopped because the compiler ran out of memory");
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, json, "compilation result is unavailable");
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        if (json && outcome == SOL_COMPILATION_LOAD_FAILED) {
            sol_render_cli_error(stdout, "load", sol_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            sol_render_resource_failure(session, path, true);
        } else if (json) {
            sol_render_failure_diagnostics_json(session, path);
        } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            sol_render_failure_diagnostics_human(session, path);
        } else {
            sol_render_resource_failure(session, path, false);
        }
        sol_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)sol_compilation_diagnostics_render_human(stderr, session);
    }
    SolValidatedIr *validated = NULL;
    SolCompilationOutcome transfer = sol_compilation_take_ir(session, &validated);
    sol_compilation_free(session);
    if (transfer != SOL_COMPILATION_SUCCEEDED || validated == NULL) {
        sol_validated_ir_free(validated);
        return sol_cli_infrastructure_failure(path, json,
            "validated compilation result is unavailable");
    }
    SolEntrypointView entrypoint;
    if (!sol_validated_ir_entrypoint(validated, &entrypoint)) {
        sol_run_render_application_error(json, "SOL-RUN-001",
            "package declares no @entry function", path, host);
        sol_validated_ir_free(validated);
        return 1;
    }
    if (scalar_count == 0
        && sol_ir_entry_is_owned_i64_scalars(&validated->ir, entrypoint.callable)) {
        /* A usage error: how the entry is launched does not affect its typing. */
        fprintf(stderr,
            "sol: entrypoint '%s' takes %zu Int64 argument%s; pass each as --i64=VALUE%s\n",
            entrypoint.name, entrypoint.parameter_count,
            entrypoint.parameter_count == 1 ? "" : "s",
            host->configuration_count != 0 || host->arguments_supplied
                ? " (--config and '--' arguments apply only to capability entrypoints)"
                : "");
        sol_validated_ir_free(validated);
        return 2;
    }
    SolWasmCliProgram *wasm_program = NULL;
    if (host->wasm && !sol_wasm_cli_compile(validated, json, limits->max_depth,
            &wasm_program)) {
        sol_validated_ir_free(validated);
        return 1;
    }
    if (scalar_count != 0) {
        SolInterpreterRequest budget = {0};
        sol_run_apply_limits(&budget, limits);
        SolInterpreterResult result;
        bool executed = host->wasm
            ? sol_wasm_cli_run_i64(wasm_program, validated, scalars, scalar_count,
                &budget, &result)
            : sol_validated_ir_interpret_run_i64_limited(
                validated, scalars, scalar_count, &budget, &result);
        int status = 1;
        if (!executed && result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST) {
            sol_run_render_application_error(json, "SOL-RUN-004",
                result.diagnostic.message, path, host);
        } else if (!executed) {
            sol_run_render_runtime_error(json, &result, host);
        } else if (result.value.kind != SOL_INTERPRETER_VALUE_INT64) {
            sol_run_render_application_error(json, "SOL-RUN-004",
                "entrypoint did not return Int64", path, host);
        } else {
            status = 0;
            if (json) {
                sol_run_json_prefix(stdout, "returned", host);
                fprintf(stdout, ",\"exit_status\":0,\"value\":\"%" PRId64
                    "\",\"diagnostic\":null}\n", result.value.as.integer);
            } else {
                fprintf(stdout, "%" PRId64 "\n", result.value.as.integer);
            }
        }
        sol_interpreter_result_free(&result);
        sol_wasm_cli_program_free(wasm_program);
        sol_validated_ir_free(validated);
        return status;
    }
    SolHostRegistry *registry = sol_host_registry_create(validated);
    if (registry == NULL || !sol_run_wire_host(validated, registry, host)) {
        const char *message = registry == NULL ? "cannot create bounded host registry"
            : sol_host_registry_error(registry);
        sol_run_render_application_error(json, "SOL-RUN-003",
            message == NULL ? "entrypoint requires an unsupported host operation" : message,
            path, host);
        sol_host_registry_free(registry);
        sol_wasm_cli_program_free(wasm_program);
        sol_validated_ir_free(validated);
        return 1;
    }
    SolInterpreterRequest request = {
        .contracts = SOL_INTERPRETER_CONTRACTS_CHECK,
    };
    sol_run_apply_limits(&request, limits);
    SolInterpreterResult result;
    bool executed = host->wasm
        ? sol_wasm_cli_run_entrypoint(wasm_program, validated, registry, &request, &result)
        : sol_validated_ir_interpret_entrypoint(validated, registry, &request, &result);
    int status = 1;
    if (!executed && result.diagnostic.code == SOL_INTERPRETER_INVALID_REQUEST) {
        sol_run_render_application_error(json, "SOL-RUN-003",
            result.diagnostic.message, path, host);
    } else if (!executed) {
        sol_run_render_runtime_error(json, &result, host);
    } else if (!sol_validated_ir_entrypoint_exit_status(validated, &result, &status)) {
        sol_run_render_application_error(json, "SOL-RUN-002",
            "entrypoint Int64 result is outside 0 through 255", path, host);
        status = 1;
    } else if (json) {
        sol_run_json_prefix(stdout, "returned", host);
        fprintf(stdout, ",\"exit_status\":%d,\"diagnostic\":null}\n", status);
    }
    sol_interpreter_result_free(&result);
    sol_host_registry_free(registry);
    sol_wasm_cli_program_free(wasm_program);
    sol_validated_ir_free(validated);
    return status;
}

static int sol_test_path(const char *path, bool json, const SolRunLimits *limits,
    bool wasm) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        if (json) sol_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        else fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, json,
            "compilation result is unavailable");
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        if (json && outcome == SOL_COMPILATION_LOAD_FAILED) {
            sol_render_cli_error(stdout, "load", sol_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            sol_render_resource_failure(session, path, true);
        } else if (json) {
            sol_render_failure_diagnostics_json(session, path);
        } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            sol_render_failure_diagnostics_human(session, path);
        }
        else sol_render_resource_failure(session, path, false);
        sol_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)sol_compilation_diagnostics_render_human(stderr, session);
    }
    SolValidatedIr *validated = NULL;
    SolCompilationOutcome transfer = sol_compilation_take_ir(session, &validated);
    sol_compilation_free(session);
    if (transfer != SOL_COMPILATION_SUCCEEDED || validated == NULL) {
        sol_validated_ir_free(validated);
        return sol_cli_infrastructure_failure(path, json,
            "validated compilation result is unavailable");
    }
    SolWasmCliProgram *wasm_program = NULL;
    if (wasm && !sol_wasm_cli_compile_tests(validated, json, limits->max_depth,
            &wasm_program)) {
        sol_validated_ir_free(validated);
        return 1;
    }

    size_t total = 0;
    size_t passed = 0;
    if (json) fputs("{\"schema\":\"sol.test-results\",\"version\":1,\"tests\":[", stdout);
    size_t definition_count = sol_validated_ir_definition_count(validated);
    for (size_t id = 0; id < definition_count; ++id) {
        SolValidatedDefinitionView test;
        if (!sol_validated_ir_definition_at(validated, id, &test)) {
            sol_wasm_cli_program_free(wasm_program);
            sol_validated_ir_free(validated);
            return sol_cli_infrastructure_failure(path, json,
                "validated definition is unavailable");
        }
        if (test.kind != SOL_VALIDATED_DEFINITION_TEST) continue;
        SolInterpreterRequest request = {
            .ir = NULL, .callable = test.callable, .definition = SOL_IR_NONE,
            .contracts = SOL_INTERPRETER_CONTRACTS_CHECK, .test_entry = true,
        };
        sol_run_apply_limits(&request, limits);
        SolInterpreterResult result;
        bool executed = wasm
            ? sol_wasm_cli_run_test(wasm_program, validated, test.callable, &request, &result)
            : sol_validated_ir_interpret(validated, &request, &result);
        bool truth = executed && result.value.kind == SOL_INTERPRETER_VALUE_BOOL
            && result.value.as.boolean;
        const char *status = truth ? "passed" : executed ? "false" : "runtime_error";
        const char *source_path = sol_validated_ir_path_at(validated, test.span);
        if (source_path == NULL || test.name == NULL) {
            sol_interpreter_result_free(&result);
            sol_wasm_cli_program_free(wasm_program);
            sol_validated_ir_free(validated);
            return sol_cli_infrastructure_failure(path, json,
                "validated definition metadata is unavailable");
        }
        if (json) {
            if (total != 0) fputc(',', stdout);
            fputs("{\"path\":", stdout); sol_print_json_string(stdout, source_path);
            fputs(",\"label\":", stdout); sol_print_json_string(stdout, test.name);
            fputs(",\"status\":", stdout); sol_print_json_string(stdout, status);
            if (executed) fputs(",\"diagnostic\":null}", stdout);
            else {
                fprintf(stdout, ",\"diagnostic\":{\"code\":%d,\"message\":",
                    (int)result.diagnostic.code);
                sol_print_json_string(stdout, result.diagnostic.message);
                fputs(",\"path\":", stdout);
                sol_print_json_string(stdout, result.diagnostic.file);
                fprintf(stdout, ",\"offset\":%zu}}", result.diagnostic.file_offset);
            }
        } else {
            fputs(truth ? "PASS " : "FAIL ", stdout);
            sol_print_json_string(stdout, test.name);
            printf(" (%s)", source_path);
            if (executed && !truth) fputs(": evaluated to false", stdout);
            else if (!executed) printf(": runtime at %s:%zu:%zu: %s",
                result.diagnostic.file, result.diagnostic.line,
                result.diagnostic.column, result.diagnostic.message);
            fputc('\n', stdout);
        }
        ++total;
        if (truth) ++passed;
        sol_interpreter_result_free(&result);
    }
    size_t failed = total - passed;
    if (json) fprintf(stdout,
        "],\"summary\":{\"total\":%zu,\"passed\":%zu,\"failed\":%zu}}\n",
        total, passed, failed);
    else printf("%zu test%s, %zu passed, %zu failed\n",
        total, total == 1 ? "" : "s", passed, failed);
    sol_wasm_cli_program_free(wasm_program);
    sol_validated_ir_free(validated);
    return failed == 0 ? 0 : 1;
}

typedef struct {
    bool testing;
    /* For `sol test`: execute through the Wasm backend. */
    bool wasm;
    const char *path;
    bool json;
    SolRunHost *host;
    const int64_t *scalars;
    size_t scalar_count;
    const SolRunLimits *limits;
    int result;
} SolRunTask;

static void *sol_run_task_main(void *opaque) {
    SolRunTask *task = opaque;
    task->result = task->testing
        ? sol_test_path(task->path, task->json, task->limits, task->wasm)
        : sol_run_path(task->path, task->json, task->host,
            task->scalars, task->scalar_count, task->limits);
    return NULL;
}

/* Runs the task on a thread whose stack covers the configured call depth. */
static int sol_run_task_execute(SolRunTask *task) {
    size_t stack_bytes = task->limits->max_depth * SOL_RUN_STACK_BYTES_PER_CALL
        + SOL_RUN_STACK_RESERVE_BYTES;
    pthread_attr_t attributes;
    pthread_t thread;
    bool started = false;
    if (pthread_attr_init(&attributes) == 0) {
        started = pthread_attr_setstacksize(&attributes, stack_bytes) == 0
            && pthread_create(&thread, &attributes, sol_run_task_main, task) == 0;
        (void)pthread_attr_destroy(&attributes);
    }
    if (!started || pthread_join(thread, NULL) != 0) {
        return sol_cli_infrastructure_failure(task->path, task->json,
            "cannot reserve the interpreter call stack; lower --max-depth");
    }
    return task->result;
}

static int sol_effects_path(const char *path, bool json) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        if (json) sol_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        else fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, json,
            "compilation result is unavailable");
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        if (json && outcome == SOL_COMPILATION_LOAD_FAILED) {
            sol_render_cli_error(stdout, "load", sol_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            sol_render_resource_failure(session, path, true);
        } else if (json) {
            sol_render_failure_diagnostics_json(session, path);
        } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            sol_render_failure_diagnostics_human(session, path);
        } else {
            sol_render_resource_failure(session, path, false);
        }
        sol_compilation_free(session);
        return 1;
    }
    SolValidatedIr *validated = NULL;
    SolCompilationOutcome transfer = sol_compilation_take_ir(session, &validated);
    sol_compilation_free(session);
    if (transfer != SOL_COMPILATION_SUCCEEDED || validated == NULL) {
        sol_validated_ir_free(validated);
        return sol_cli_infrastructure_failure(path, json,
            "validated compilation result is unavailable");
    }
    bool rendered = sol_validated_ir_effects_render(stdout, validated, json);
    sol_validated_ir_free(validated);
    if (!rendered && ferror(stdout) == 0) {
        if (json) sol_render_cli_error(stdout, "infrastructure",
            "cannot construct effects report", path);
        else fputs("sol: cannot construct effects report\n", stderr);
    }
    return rendered ? 0 : 1;
}

static int sol_inspect_path(const char *path) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        sol_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        return 1;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, true,
            "compilation result is unavailable");
    }
    if (outcome == SOL_COMPILATION_LOAD_FAILED) {
        sol_render_cli_error(stdout, "load", sol_compilation_error(session), path);
    } else if (outcome == SOL_COMPILATION_RESOURCE_FAILED
        && summary.diagnostic_count == 0) {
        sol_render_resource_failure(session, path, true);
    } else if (outcome != SOL_COMPILATION_SUCCEEDED) {
        sol_render_failure_diagnostics_json(session, path);
    } else if (!sol_compilation_inspection_render(stdout, session)) {
        if (ferror(stdout) == 0) sol_render_cli_error(stdout, "infrastructure",
            "cannot construct inspection projection", path);
        outcome = SOL_COMPILATION_RESOURCE_FAILED;
    }
    sol_compilation_free(session);
    return outcome == SOL_COMPILATION_SUCCEEDED ? 0 : 1;
}

static int sol_contracts_path(const char *path, bool json, bool all, bool stats,
    bool targets) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) return sol_cli_infrastructure_failure(path, json,
        "compilation stopped because the compiler ran out of memory");
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    if (!sol_compilation_summary(session, &summary)) {
        sol_compilation_free(session);
        return sol_cli_infrastructure_failure(path, json, "compilation result is unavailable");
    }
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        if (json && outcome == SOL_COMPILATION_LOAD_FAILED) {
            sol_render_cli_error(stdout, "load", sol_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            sol_render_resource_failure(session, path, true);
        } else if (json) {
            sol_render_failure_diagnostics_json(session, path);
        } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            sol_render_failure_diagnostics_human(session, path);
        } else {
            sol_render_resource_failure(session, path, false);
        }
        sol_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)sol_compilation_diagnostics_render_human(stderr, session);
    }
    SolContractView view;
    sol_contract_view_init(&view);
    bool rendered = sol_compilation_contract_view_render_targets(session, all, targets, &view);
    sol_compilation_free(session);
    if (!rendered) return sol_cli_infrastructure_failure(path, json,
        "cannot construct contract view");
    (void)fwrite(view.text, 1, view.length, stdout);
    if (stats) {
        double percent = view.source_bytes == 0 ? 0.0
            : 100.0 * (double)view.length / (double)view.source_bytes;
        fprintf(stderr,
            "contracts: source %zu bytes, view %zu bytes (%.1f%%)\n"
            "contracts: %zu public function%s, %zu with requires, %zu with ensures\n",
            view.source_bytes, view.length, percent, view.public_functions,
            view.public_functions == 1 ? "" : "s",
            view.public_functions_with_requires, view.public_functions_with_ensures);
    }
    sol_contract_view_free(&view);
    return 0;
}

/* Compiles path like `sol check`; on failure renders why (naming side when
   given) and returns NULL. */
static SolCompilationSession *sol_compile_checked(const char *path, const char *side) {
    SolCompilationSession *session = sol_compilation_create();
    if (session == NULL) {
        fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return NULL;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_path(session, path);
    SolCompilationSummary summary;
    bool summarized = sol_compilation_summary(session, &summary);
    if (outcome == SOL_COMPILATION_SUCCEEDED && summarized) {
        if (summary.diagnostic_count != 0) {
            (void)sol_compilation_diagnostics_render_human(stderr, session);
        }
        return session;
    }
    if (side != NULL) fprintf(stderr, "sol: the %s side '%s' does not check\n", side, path);
    if (!summarized) {
        fputs("sol: compilation result is unavailable\n", stderr);
    } else if (outcome == SOL_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "sol: %s\n", sol_compilation_error(session));
    } else if (summary.diagnostic_count != 0) {
        sol_render_failure_diagnostics_human(session, path);
    } else {
        sol_render_resource_failure(session, path, false);
    }
    sol_compilation_free(session);
    return NULL;
}

static int sol_diff_command(const char *old_path, const char *new_path) {
    SolCompilationSession *old_session = sol_compile_checked(old_path, "old");
    SolCompilationSession *new_session = sol_compile_checked(new_path, "new");
    int result = 1;
    if (old_session != NULL && new_session != NULL) {
        if (sol_compilation_contract_diff_render(stdout, old_session, new_session)) result = 0;
        else fputs("sol: cannot construct contract delta\n", stderr);
    }
    sol_compilation_free(old_session);
    sol_compilation_free(new_session);
    return result;
}

static int sol_show_command(const char *path, const char *target) {
    SolCompilationSession *session = sol_compile_checked(path, NULL);
    if (session == NULL) return 1;
    SolShowOutcome outcome = sol_compilation_show_render(stdout, stderr, session, target);
    sol_compilation_free(session);
    if (outcome == SOL_SHOW_NO_MEMORY) fputs("sol: cannot construct declaration view\n", stderr);
    return outcome == SOL_SHOW_PRINTED ? 0 : 1;
}

static int sol_patch_command(const char *path, const char *patch_path, bool dry_run) {
    struct stat operand_status;
    if (lstat(path, &operand_status) == 0 && S_ISLNK(operand_status.st_mode)) {
        fprintf(stderr, "sol: refusing to patch symbolic link '%s'\n", path);
        return 1;
    }
    bool from_stdin = strcmp(patch_path, "-") == 0;
    FILE *stream = from_stdin ? stdin : fopen(patch_path, "rb");
    if (stream == NULL) {
        fprintf(stderr, "sol: cannot open patch '%s': %s\n", patch_path, strerror(errno));
        return 1;
    }
    char *patch = NULL;
    size_t patch_length = 0;
    bool read = sol_patch_read_stream(stream, &patch, &patch_length);
    if (!from_stdin) (void)fclose(stream);
    if (!read) {
        fprintf(stderr, "sol: cannot read patch '%s'\n", patch_path);
        return 1;
    }
    SolPackage package;
    SolDiagnostics diagnostics;
    char load_error[512];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    int result = 1;
    struct stat *statuses = NULL;
    SolPatchResult patched;
    sol_patch_result_init(&patched);
    SolFormatted *outputs = NULL;
    if (!sol_package_load(&package, path, &diagnostics, load_error, sizeof(load_error))) {
        fprintf(stderr, "sol: %s\n", load_error);
        goto done;
    }
    SolPatchStatus status = sol_patch_apply(&package, patch, patch_length,
        from_stdin ? "<stdin>" : patch_path, dry_run, &patched, stderr);
    if (status != SOL_PATCH_APPLIED) {
        result = status == SOL_PATCH_SYNTAX_ERROR ? 2 : 1;
        goto done;
    }
    if (!dry_run) {
        statuses = calloc(package.file_count, sizeof(*statuses));
        outputs = calloc(package.file_count, sizeof(*outputs));
        if (statuses == NULL || outputs == NULL) {
            fputs("sol: out of memory while preparing patch writes\n", stderr);
            goto done;
        }
        for (size_t index = 0; index < package.file_count; ++index) {
            const char *file_path = package.files[index].path;
            if (lstat(file_path, &statuses[index]) != 0 || !S_ISREG(statuses[index].st_mode)) {
                fprintf(stderr, "sol: cannot rewrite '%s'; nothing was written\n", file_path);
                goto done;
            }
            const char *text = patched.texts[index] != NULL
                ? patched.texts[index] : package.files[index].source.text;
            outputs[index].text = (char *)text;
            outputs[index].length = strlen(text);
        }
        if (!sol_format_write_transaction(&package, outputs, statuses)) goto done;
    }
    (void)fwrite(patched.output, 1, patched.output_length, stdout);
    result = 0;
done:
    free(outputs);
    free(statuses);
    sol_patch_result_free(&patched);
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
    free(patch);
    return result;
}

/* sol merge [--dry-run] <base> <ours> <theirs> -o <output-directory> */
static int sol_merge_command(int argc, char **argv) {
    const char *operands[3];
    size_t operand_count = 0;
    const char *output = NULL;
    bool dry_run = false;
    for (int index = 2; index < argc; ++index) {
        if (strcmp(argv[index], "--dry-run") == 0) {
            dry_run = true;
        } else if (strcmp(argv[index], "-o") == 0 && index + 1 < argc && output == NULL
            && argv[index + 1][0] != '\0') {
            output = argv[++index];
        } else if (argv[index][0] == '-' || operand_count == 3) {
            operand_count = 4;
            break;
        } else {
            operands[operand_count++] = argv[index];
        }
    }
    if (operand_count != 3 || (output == NULL && !dry_run)) {
        fputs("sol: merge accepts [--dry-run], a base, an ours and a theirs source file or "
            "package directory, and -o <output-directory>\n", stderr);
        return 2;
    }
    return sol_merge_packages(operands[0], operands[1], operands[2], output, dry_run,
        stdout, stderr);
}

static int sol_main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("sol 0.1.0-dev");
        return 0;
    }
    if (argc < 3) {
        sol_print_usage(stderr);
        return 2;
    }

    if (strcmp(argv[1], "fmt") == 0) {
        bool check = false;
        bool to_stdout = false;
        const char *path = NULL;
        for (int index = 2; index < argc; ++index) {
            if (strcmp(argv[index], "--check") == 0) {
                check = true;
            } else if (strcmp(argv[index], "--stdout") == 0) {
                to_stdout = true;
            } else if (argv[index][0] == '-') {
                fprintf(stderr, "sol: unknown option '%s'\n", argv[index]);
                return 2;
            } else if (path != NULL) {
                fputs("sol: fmt accepts one source file or package directory\n", stderr);
                return 2;
            } else {
                path = argv[index];
            }
        }
        if (check && to_stdout) {
            fputs("sol: fmt --check and --stdout are mutually exclusive\n", stderr);
            return 2;
        }
        if (path == NULL) {
            sol_print_usage(stderr);
            return 2;
        }
        return sol_fmt_path(path, check, to_stdout);
    }

    if (strcmp(argv[1], "run") == 0) {
        bool json = false;
        bool wasm = false;
        bool arguments_started = false;
        const char *path = NULL;
        const char *arguments[SOL_RUN_INPUT_LIMIT];
        size_t argument_count = 0;
        size_t argument_bytes = 0;
        SolRunConfiguration configuration[SOL_RUN_INPUT_LIMIT];
        size_t configuration_count = 0;
        size_t configuration_bytes = 0;
        int64_t scalars[2];
        size_t scalar_count = 0;
        SolRunLimits limits = sol_run_default_limits();
        for (int index = 2; index < argc; ++index) {
            const char *current = argv[index];
            int limit_option = arguments_started
                ? 0 : sol_run_parse_limit_option(current, &limits);
            if (limit_option < 0) return 2;
            if (limit_option > 0) continue;
            if (arguments_started) {
                size_t length = strlen(current);
                if (argument_count == SOL_RUN_INPUT_LIMIT
                    || length > SOL_RUN_INPUT_BYTE_LIMIT - argument_bytes) {
                    fputs("sol: application argument limit exceeded\n", stderr);
                    return 2;
                }
                arguments[argument_count++] = current;
                argument_bytes += length;
            } else if (strcmp(current, "--") == 0) {
                if (path == NULL) {
                    fputs("sol: run requires a source path before '--'\n", stderr);
                    return 2;
                }
                if (scalar_count != 0) {
                    fputs("sol: --i64 cannot be combined with '--'\n", stderr);
                    return 2;
                }
                arguments_started = true;
            } else if (strcmp(current, "--diagnostic-format=json") == 0) {
                json = true;
            } else if (strcmp(current, "--diagnostic-format=human") == 0) {
                json = false;
            } else if (strcmp(current, "--wasm") == 0) {
                wasm = true;
            } else if (strncmp(current, "--config=", 9) == 0) {
                if (scalar_count != 0) {
                    fputs("sol: --i64 cannot be combined with --config\n", stderr);
                    return 2;
                }
                const char *entry = current + 9;
                const char *equal = strchr(entry, '=');
                if (equal == NULL || equal == entry) {
                    fputs("sol: --config requires a non-empty KEY=VALUE\n", stderr);
                    return 2;
                }
                size_t key_length = (size_t)(equal - entry);
                size_t value_length = strlen(equal + 1);
                if (configuration_count == SOL_RUN_INPUT_LIMIT
                    || key_length > SOL_RUN_INPUT_BYTE_LIMIT - configuration_bytes
                    || value_length > SOL_RUN_INPUT_BYTE_LIMIT
                        - configuration_bytes - key_length) {
                    fputs("sol: application configuration limit exceeded\n", stderr);
                    return 2;
                }
                for (size_t prior = 0; prior < configuration_count; ++prior) {
                    if (configuration[prior].key_length == key_length
                        && memcmp(configuration[prior].key, entry, key_length) == 0) {
                        fputs("sol: duplicate application configuration key\n", stderr);
                        return 2;
                    }
                }
                configuration[configuration_count++] = (SolRunConfiguration){
                    .key = entry,
                    .key_length = key_length,
                    .value = equal + 1,
                    .value_length = value_length,
                };
                configuration_bytes += key_length + value_length;
            } else if (strncmp(current, "--i64=", 6) == 0) {
                if (configuration_count != 0) {
                    fputs("sol: --i64 cannot be combined with --config\n", stderr);
                    return 2;
                }
                if (scalar_count == 2
                    || !sol_run_parse_i64(current + 6, &scalars[scalar_count])) {
                    fputs("sol: --i64 requires one or two valid signed decimal Int64 values\n", stderr);
                    return 2;
                }
                ++scalar_count;
            } else if (current[0] == '-') {
                fprintf(stderr, "sol: unknown option '%s'\n", current);
                return 2;
            } else if (path != NULL) {
                fputs("sol: run accepts one source file or package directory before '--'\n",
                    stderr);
                return 2;
            } else {
                path = current;
            }
        }
        if (path == NULL) {
            sol_print_usage(stderr);
            return 2;
        }
        if (wasm && !sol_wasm_cli_enabled("run --wasm")) return 1;
        SolRunHost host = {
            .json = json,
            .wasm = wasm,
            .arguments = arguments,
            .argument_count = argument_count,
            .configuration = configuration,
            .configuration_count = configuration_count,
            .arguments_supplied = arguments_started,
        };
        if (argument_count != 0) {
            host.argument_values = calloc(argument_count, sizeof(*host.argument_values));
        }
        if (configuration_count != 0) {
            host.configuration_values = calloc(
                configuration_count, sizeof(*host.configuration_values));
        }
        if ((argument_count != 0 && host.argument_values == NULL)
            || (configuration_count != 0 && host.configuration_values == NULL)) {
            free(host.argument_values);
            free(host.configuration_values);
            return sol_cli_infrastructure_failure(path, json,
                "cannot construct application host inputs");
        }
        for (size_t index = 0; index < argument_count; ++index) {
            host.argument_values[index] = (SolHostValue){
                .kind = SOL_HOST_VALUE_TEXT,
                .as.text = {.bytes = arguments[index], .length = strlen(arguments[index])},
            };
        }
        for (size_t index = 0; index < configuration_count; ++index) {
            host.configuration_values[index] = (SolHostValue){
                .kind = SOL_HOST_VALUE_TEXT,
                .as.text = {
                    .bytes = configuration[index].value,
                    .length = configuration[index].value_length,
                },
            };
        }
        SolRunTask task = {
            .path = path,
            .json = json,
            .host = &host,
            .scalars = scalars,
            .scalar_count = scalar_count,
            .limits = &limits,
        };
        int result = sol_run_task_execute(&task);
        free(host.console);
        free(host.configuration_values);
        free(host.argument_values);
        return result;
    }

    if (strcmp(argv[1], "contracts") == 0) {
        bool json = false;
        bool all = false;
        bool stats = false;
        bool targets = false;
        const char *path = NULL;
        for (int index = 2; index < argc; ++index) {
            if (strcmp(argv[index], "--all") == 0) all = true;
            else if (strcmp(argv[index], "--stats") == 0) stats = true;
            else if (strcmp(argv[index], "--targets") == 0) targets = true;
            else if (strcmp(argv[index], "--diagnostic-format=json") == 0) json = true;
            else if (strcmp(argv[index], "--diagnostic-format=human") == 0) json = false;
            else if (argv[index][0] == '-') {
                fprintf(stderr, "sol: unknown option '%s'\n", argv[index]);
                return 2;
            } else if (path != NULL) {
                fputs("sol: contracts accepts one source file or package directory\n", stderr);
                return 2;
            } else {
                path = argv[index];
            }
        }
        if (path == NULL) {
            sol_print_usage(stderr);
            return 2;
        }
        return sol_contracts_path(path, json, all, stats, targets);
    }

    if (strcmp(argv[1], "patch") == 0) {
        bool dry_run = argc > 2 && strcmp(argv[2], "--dry-run") == 0;
        int operand = dry_run ? 3 : 2;
        if (argc != operand + 2 || argv[operand][0] == '-'
            || (argv[operand + 1][0] == '-' && argv[operand + 1][1] != '\0')) {
            fputs("sol: patch accepts [--dry-run], one source file or package directory, "
                "and one patch file or '-'\n", stderr);
            return 2;
        }
        return sol_patch_command(argv[operand], argv[operand + 1], dry_run);
    }

    if (strcmp(argv[1], "merge") == 0) return sol_merge_command(argc, argv);
    if (strcmp(argv[1], "merge-file") == 0) {
        if ((argc != 5 && argc != 6) || argv[2][0] == '-' || argv[3][0] == '-'
            || argv[4][0] == '-') {
            fputs("sol: merge-file accepts a base, an ours and a theirs file and an optional "
                "path label\n", stderr);
            return 2;
        }
        return sol_merge_file(argv[2], argv[3], argv[4], argc == 6 ? argv[5] : NULL, stderr);
    }

    if (strcmp(argv[1], "diff") == 0 || strcmp(argv[1], "show") == 0) {
        bool diff = strcmp(argv[1], "diff") == 0;
        if (argc != 4 || (argv[2][0] == '-' && argv[2][1] != '\0')
            || (diff && argv[3][0] == '-')) {
            fprintf(stderr, diff ? "sol: diff accepts exactly an old and a new source file or package directory\n"
                : "sol: show accepts exactly one source file or package directory and one target\n");
            return 2;
        }
        return diff ? sol_diff_command(argv[2], argv[3]) : sol_show_command(argv[2], argv[3]);
    }

    if (strcmp(argv[1], "inspect") == 0) {
        if (argc != 3 || argv[2][0] == '-') {
            fputs("sol: inspect accepts exactly one source file or package directory\n", stderr);
            return 2;
        }
        return sol_inspect_path(argv[2]);
    }

    bool testing = strcmp(argv[1], "test") == 0;
    bool inspecting_effects = strcmp(argv[1], "effects") == 0;
    if (!testing && !inspecting_effects && strcmp(argv[1], "check") != 0) {
        sol_print_usage(stderr);
        return 2;
    }

    bool json = false;
    bool wasm = false;
    const char *path = NULL;
    SolRunLimits limits = sol_run_default_limits();
    for (int index = 2; index < argc; ++index) {
        int limit_option = testing ? sol_run_parse_limit_option(argv[index], &limits) : 0;
        if (limit_option < 0) return 2;
        if (limit_option > 0) continue;
        if (testing && strcmp(argv[index], "--wasm") == 0) {
            wasm = true;
        } else if (strcmp(argv[index], "--diagnostic-format=json") == 0) {
            json = true;
        } else if (strcmp(argv[index], "--diagnostic-format=human") == 0) {
            json = false;
        } else if (argv[index][0] == '-') {
            fprintf(stderr, "sol: unknown option '%s'\n", argv[index]);
            return 2;
        } else if (path != NULL) {
            fprintf(stderr, "sol: %s accepts one source file or package directory\n",
                testing ? "test" : inspecting_effects ? "effects" : "check");
            return 2;
        } else {
            path = argv[index];
        }
    }
    if (path == NULL) {
        sol_print_usage(stderr);
        return 2;
    }
    if (testing) {
        if (wasm && !sol_wasm_cli_enabled("test --wasm")) return 1;
        SolRunTask task = {
            .testing = true, .wasm = wasm, .path = path, .json = json, .limits = &limits,
        };
        return sol_run_task_execute(&task);
    }
    if (inspecting_effects) return sol_effects_path(path, json);
    return sol_check_path(path, json);
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "emit-wasm") == 0) {
        bool represented = argc > 2 && strcmp(argv[2], "--represented") == 0;
        int64_t max_steps = 0;
        bool metered = argc > 2 && strncmp(argv[2], "--max-steps=", 12) == 0;
        if (metered) {
            const char *p = argv[2] + 12;
            if (!*p) { sol_print_usage(stderr); return 2; }
            for (; *p; ++p) {
                if (*p < '0' || *p > '9' || max_steps > (INT64_MAX - (*p - '0')) / 10) {
                    sol_print_usage(stderr);
                    return 2;
                }
                max_steps = max_steps * 10 + (*p - '0');
            }
            if (!max_steps) { sol_print_usage(stderr); return 2; }
        }
        int operand = represented || metered ? 3 : 2;
        if (argc != operand + 3 || argv[operand][0] == '\0' || argv[operand][0] == '-'
            || strcmp(argv[operand + 1], "-o") != 0 || argv[operand + 2][0] == '\0'
            || argv[operand + 2][0] == '-') {
            sol_print_usage(stderr);
            return 2;
        }
#ifdef SOL_CLI_HAS_WASM
        return sol_cli_emit_wasm(argv[operand], argv[operand + 2], represented, max_steps);
#else
        fputs("sol: emit-wasm: Wasm backend is disabled (SOL_ENABLE_WASM_BACKEND=OFF)\n",
            stderr);
        return 1;
#endif
    }
    if (argc >= 2 && strcmp(argv[1], "build") == 0) {
        return sol_wasm_cli_build(argc, argv, SOL_RUN_DEFAULT_MAX_DEPTH);
    }
    int result = sol_main(argc, argv);
    bool output_failed = fflush(stdout) == EOF || ferror(stdout) != 0;
    return output_failed ? 1 : result;
}
