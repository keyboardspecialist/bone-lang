#define _POSIX_C_SOURCE 200809L

#include "bone/compilation.h"
#include "bone/contract_diff.h"
#include "bone/contract_evidence.h"
#include "bone/contract_view.h"
#include "bone/diagnostic.h"
#include "bone/formatter.h"
#include "bone/interpreter.h"
#include "bone/merge.h"
#include "bone/package.h"
#include "bone/patch.h"
#include "bone/source.h"
#include "host_files.h"
#include "validated_ir_internal.h"
#include "wasm_cli.h"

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

static void bone_print_usage(FILE *stream) {
    fputs(
        "usage: bone check [--diagnostic-format=human|json] <file.bone|package-directory>\n"
        "       bone inspect <file.bone|package-directory>\n"
        "       bone contracts [--all] [--stats] [--targets] [--evidence] [--seed N] [--diagnostic-format=human|json] <file.bone|package-directory>\n"
        "       bone contracts [--calls] [--stats] [--targets] [--evidence] [--seed N] [--diagnostic-format=human|json] <file.bone|package-directory> <target>...\n"
        "       bone diff [--source|--no-source] [--no-behavior] [--seed N] <old-file.bone|old-package> <new-file.bone|new-package>\n"
        "       bone show <file.bone|package-directory> <target>\n"
        "       bone patch [--dry-run] [--no-behavior] [--accept-broken] [--seed N] <file.bone|package-directory> <patch-file|->\n"
        "       bone merge [--dry-run] <base> <ours> <theirs> -o <output-directory>\n"
        "       bone merge-file <base.bone> <ours.bone> <theirs.bone> [<path-label>]\n"
        "       bone test [--wasm] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N] [--max-memory=N] <file.bone|package-directory>\n"
        "       bone run [--wasm] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N] [--max-memory=N] [--config=KEY=VALUE ...] [--dir=NAME=PATH ...] <file.bone|package-directory|module.wasm> [-- arguments...]\n"
        "       bone build <file.bone|package-directory> -o <out.wasm>\n"
        "       bone fmt [--check|--stdout] <file.bone|package-directory>\n"
        "       bone --version\n",
        stream
    );
}

static bool bone_write_all(int descriptor, const char *text, size_t length) {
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

/* A file a command rewrites: its path, the bytes it was read as and the
   status it had then, and its new bytes. */
typedef struct {
    const char *path;
    const char *original;
    size_t original_length;
    struct stat loaded_status;
    const char *rewritten;
    size_t rewritten_length;
} BoneRewrite;

typedef struct {
    const char *path;
    const char *original;
    size_t original_length;
    struct stat loaded_status;
    char *temporary;
    char *backup;
    bool original_in_backup;
} BoneFormatWrite;

static bool bone_same_file_status(const struct stat *left, const struct stat *right) {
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

static bool bone_format_write_unchanged(const BoneFormatWrite *write, bool *changed) {
    *changed = false;
    struct stat path_status;
    if (lstat(write->path, &path_status) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) *changed = true;
        return false;
    }
    if (!S_ISREG(path_status.st_mode)
        || !bone_same_file_status(&write->loaded_status, &path_status)) {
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
        || !bone_same_file_status(&write->loaded_status, &before))) {
        *changed = true;
        complete = false;
    }
    size_t offset = 0;
    char buffer[16384];
    while (complete && offset < write->original_length) {
        size_t remaining = write->original_length - offset;
        size_t requested = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        ssize_t received = read(descriptor, buffer, requested);
        if (received < 0) {
            if (errno == EINTR) continue;
            complete = false;
        } else if (received == 0) {
            *changed = true;
            complete = false;
        } else if (memcmp(buffer, write->original + offset, (size_t)received) != 0) {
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
    if (complete && (!bone_same_file_status(&before, &after)
        || !bone_same_file_status(&write->loaded_status, &after))) {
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

static bool bone_create_sibling(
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

static void bone_format_writes_cleanup(BoneFormatWrite *writes, size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (writes[index].temporary != NULL && unlink(writes[index].temporary) != 0) {
            fprintf(
                stderr,
                "bone: warning: cannot remove formatter staging file '%s': %s\n",
                writes[index].temporary,
                strerror(errno)
            );
        }
        if (writes[index].backup != NULL && !writes[index].original_in_backup) {
            if (unlink(writes[index].backup) != 0) {
                fprintf(
                    stderr,
                    "bone: warning: cannot remove formatter backup reservation '%s': %s\n",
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

static bool bone_fsync_parent(const char *path) {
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

static bool bone_rollback_format_writes(BoneFormatWrite *writes, size_t count) {
    bool complete = true;
    while (count > 0) {
        BoneFormatWrite *write = &writes[--count];
        if (!write->original_in_backup) continue;
        if (rename(write->backup, write->path) != 0) {
            fprintf(
                stderr,
                "bone: cannot restore '%s' after formatter write failure: %s\n",
                write->path,
                strerror(errno)
            );
            complete = false;
        } else {
            write->original_in_backup = false;
            free(write->backup);
            write->backup = NULL;
            if (!bone_fsync_parent(write->path)) {
                fprintf(
                    stderr,
                    "bone: cannot sync restored '%s' after formatter write failure: %s\n",
                    write->path,
                    strerror(errno)
                );
                complete = false;
            }
        }
    }
    return complete;
}

static bool bone_rewrite_changes(const BoneRewrite *rewrite) {
    return rewrite->original_length != rewrite->rewritten_length
        || memcmp(rewrite->original, rewrite->rewritten, rewrite->original_length) != 0;
}

/* Writes the files that change all or none: each is staged beside itself,
   checked to be as it was read, then renamed into place, and restored from
   a backup if a later one fails. */
static bool bone_format_write_transaction(const BoneRewrite *rewrites, size_t rewrite_count) {
    static const char stage_suffix[] = ".bonefmt-stage.XXXXXX";
    static const char backup_suffix[] = ".bonefmt-backup.XXXXXX";
    size_t count = 0;
    for (size_t index = 0; index < rewrite_count; ++index) {
        if (bone_rewrite_changes(&rewrites[index])) ++count;
    }
    if (count == 0) return true;

    BoneFormatWrite *writes = calloc(count, sizeof(*writes));
    if (writes == NULL) {
        fprintf(stderr, "bone: out of memory while preparing formatter writes\n");
        return false;
    }

    size_t write_index = 0;
    bool complete = true;
    for (size_t index = 0; index < rewrite_count && complete; ++index) {
        const BoneRewrite *rewrite = &rewrites[index];
        if (!bone_rewrite_changes(rewrite)) continue;
        BoneFormatWrite *write = &writes[write_index++];
        write->path = rewrite->path;
        write->original = rewrite->original;
        write->original_length = rewrite->original_length;
        write->loaded_status = rewrite->loaded_status;

        int descriptor = -1;
        if (!bone_create_sibling(write->path, stage_suffix, &write->temporary, &descriptor)) {
            fprintf(stderr, "bone: cannot stage '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }
        bool staged = bone_write_all(descriptor, rewrite->rewritten, rewrite->rewritten_length);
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
            fprintf(stderr, "bone: cannot stage '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }

        int backup_descriptor = -1;
        if (!bone_create_sibling(
            write->path, backup_suffix, &write->backup, &backup_descriptor
        )) {
            fprintf(stderr, "bone: cannot reserve backup for '%s': %s\n", write->path, strerror(errno));
            complete = false;
            break;
        }
        if (close(backup_descriptor) != 0) {
            fprintf(stderr, "bone: cannot reserve backup for '%s': %s\n", write->path, strerror(errno));
            complete = false;
        }
    }
    if (!complete) {
        bone_format_writes_cleanup(writes, count);
        return false;
    }

    for (size_t index = 0; index < count; ++index) {
        bool changed;
        if (bone_format_write_unchanged(&writes[index], &changed)) continue;
        if (changed) {
            fprintf(stderr, "bone: concurrent modification of '%s'; formatter write aborted\n", writes[index].path);
        } else {
            fprintf(stderr, "bone: cannot verify '%s' before formatter write: %s\n", writes[index].path, strerror(errno));
        }
        bone_format_writes_cleanup(writes, count);
        return false;
    }

    size_t committed = 0;
    for (; committed < count; ++committed) {
        BoneFormatWrite *write = &writes[committed];
        if (rename(write->path, write->backup) != 0) break;
        write->original_in_backup = true;
        if (rename(write->temporary, write->path) != 0) break;
        free(write->temporary);
        write->temporary = NULL;
    }
    if (committed != count) {
        int error = errno;
        bone_rollback_format_writes(writes, committed + 1);
        fprintf(stderr, "bone: cannot commit formatter write for '%s': %s\n", writes[committed].path, strerror(error));
        bone_format_writes_cleanup(writes, count);
        return false;
    }

    for (size_t index = 0; index < count; ++index) {
        if (!bone_fsync_parent(writes[index].path)) {
            int error = errno;
            bone_rollback_format_writes(writes, count);
            fprintf(stderr, "bone: cannot sync formatter write for '%s': %s\n", writes[index].path, strerror(error));
            bone_format_writes_cleanup(writes, count);
            return false;
        }
    }
    for (size_t index = 0; index < count; ++index) {
        if (unlink(writes[index].backup) != 0) {
            fprintf(
                stderr,
                "bone: warning: cannot remove formatter backup '%s' for '%s': %s\n",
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
        if (!bone_fsync_parent(writes[index].path)) {
            fprintf(
                stderr,
                "bone: warning: cannot sync formatter cleanup for '%s': %s\n",
                writes[index].path,
                strerror(errno)
            );
        }
    }
    bone_format_writes_cleanup(writes, count);
    return true;
}

/* What `bone fmt --stdout` printed while the C formatter formatted files:
   hidden `bone inspect --format`, for tests/record_verdicts.py, which
   records the C front end's verdicts while it exists. */
static int bone_format_path_in_c(const char *path) {
    BonePackage package;
    BoneDiagnostics diagnostics;
    char load_error[512];
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    int result = 1;
    if (!bone_package_load(&package, path, &diagnostics, load_error, sizeof(load_error))) {
        fprintf(stderr, "bone: %s\n", load_error);
    } else if (package.is_directory) {
        fputs("bone: inspect --format accepts only a regular .bone file\n", stderr);
        result = 2;
    } else if (diagnostics.count != 0) {
        bone_diagnostics_sort(&diagnostics);
        bone_package_diagnostics_render_human(stderr, &package, &diagnostics);
    } else {
        BoneFormatted formatted;
        BoneDiagnostics file_diagnostics;
        bone_formatted_init(&formatted);
        bone_diagnostics_init(&file_diagnostics);
        if (!bone_format_source(&package.files[0].source, &formatted, &file_diagnostics)) {
            if (file_diagnostics.count != 0) {
                bone_diagnostics_render_human(stderr, &package.files[0].source, &file_diagnostics);
            } else {
                fprintf(stderr, "bone: out of memory while formatting '%s'\n", path);
            }
        } else if (!bone_write_all(STDOUT_FILENO, formatted.text, formatted.length)) {
            fprintf(stderr, "bone: cannot write formatted source: %s\n", strerror(errno));
        } else {
            result = 0;
        }
        bone_diagnostics_free(&file_diagnostics);
        bone_formatted_free(&formatted);
    }
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
    return result;
}

/* `bone fmt`: the embedded compiler formats the files of the root package
   (format_main in compiler/report.bone), and this prints the one file
   asked for, names the files that are not formatted, or writes those that
   change all or none. */
static int bone_fmt_path(const char *path, bool check, bool to_stdout) {
    struct stat operand_status;
    if (lstat(path, &operand_status) == 0 && S_ISLNK(operand_status.st_mode)) {
        fprintf(stderr, "bone: refusing to format symbolic link '%s'\n", path);
        return 1;
    }
    BoneWasmCliCompiled compiled;
    bone_wasm_cli_compile_path(BONE_WASM_CLI_FORMAT, path, false, &compiled);
    int result = 1;
    BoneRewrite *rewrites = NULL;
    if (compiled.verdict == BONE_WASM_CLI_LOAD) {
        fprintf(stderr, "bone: %s\n", compiled.text);
        goto done;
    }
    if (to_stdout && (compiled.verdict == BONE_WASM_CLI_ERRORS
            || compiled.verdict == BONE_WASM_CLI_FORMATTED) && S_ISDIR(operand_status.st_mode)) {
        fputs("bone: fmt --stdout accepts only a regular .bone file\n", stderr);
        result = 2;
        goto done;
    }
    if (compiled.verdict == BONE_WASM_CLI_ERRORS) {
        fputs(compiled.text, stderr);
        goto done;
    }
    if (compiled.verdict != BONE_WASM_CLI_FORMATTED) {
        fprintf(stderr, "bone: %s\n", compiled.text == NULL ? "out of memory" : compiled.text);
        goto done;
    }
    if (compiled.text != NULL) {
        /* The formatter stopped at the last file: its errors. */
        fputs(compiled.text, stderr);
        goto done;
    }
    if (to_stdout) {
        const BoneWasmCliFormatted *file = &compiled.files[0];
        const char *text = file->formatted == NULL ? file->original : file->formatted;
        size_t length = file->formatted == NULL ? file->original_length : file->formatted_length;
        if (compiled.file_count != 1) {
            fputs("bone: fmt --stdout accepts only a regular .bone file\n", stderr);
            result = 2;
        } else if (!bone_write_all(STDOUT_FILENO, text, length)) {
            fprintf(stderr, "bone: cannot write formatted source: %s\n", strerror(errno));
        } else {
            result = 0;
        }
        goto done;
    }
    if (check) {
        result = 0;
        for (size_t index = 0; index < compiled.file_count; ++index) {
            if (compiled.files[index].formatted != NULL) {
                fprintf(stderr, "%s: not formatted\n", compiled.files[index].path);
                result = 1;
            }
        }
        goto done;
    }
    rewrites = calloc(compiled.file_count + 1, sizeof(*rewrites));
    if (rewrites == NULL) {
        fprintf(stderr, "bone: out of memory while preparing formatter writes\n");
        goto done;
    }
    for (size_t index = 0; index < compiled.file_count; ++index) {
        const BoneWasmCliFormatted *file = &compiled.files[index];
        BoneRewrite *rewrite = &rewrites[index];
        rewrite->path = file->path;
        rewrite->original = file->original;
        rewrite->original_length = file->original_length;
        rewrite->rewritten = file->formatted == NULL ? file->original : file->formatted;
        rewrite->rewritten_length = file->formatted == NULL
            ? file->original_length : file->formatted_length;
        if (lstat(file->path, &rewrite->loaded_status) != 0) {
            fprintf(stderr, "bone: cannot inspect '%s': %s\n", file->path, strerror(errno));
            goto done;
        }
        if (!S_ISREG(rewrite->loaded_status.st_mode)) {
            fprintf(stderr, "bone: refusing to rewrite non-regular file '%s'\n", file->path);
            goto done;
        }
    }
    if (bone_format_write_transaction(rewrites, compiled.file_count)) result = 0;
done:
    free(rewrites);
    bone_wasm_cli_compiled_free(&compiled);
    return result;
}

static void bone_print_json_string(FILE *stream, const char *text);

static void bone_render_cli_error(
    FILE *stream, const char *kind, const char *message, const char *path
) {
    fputs("{\"schema\":\"bone.cli-error/1\",\"kind\":", stream);
    bone_print_json_string(stream, kind);
    fputs(",\"message\":", stream);
    bone_print_json_string(stream, message);
    fputs(",\"path\":", stream);
    bone_print_json_string(stream, path);
    fputs("}\n", stream);
}

static int bone_cli_infrastructure_failure(
    const char *path, bool json, const char *message
) {
    if (json) bone_render_cli_error(stdout, "infrastructure", message, path);
    else fprintf(stderr, "bone: %s\n", message);
    return 1;
}

/* Explains a compilation that stopped without a source diagnostic to blame:
   the exhausted compiler resource limit when there is one, else memory. */
static void bone_render_resource_failure(
    const BoneCompilationSession *session, const char *path, bool json
) {
    char message[160];
    const char *limit = bone_compilation_resource_limit(session);
    if (limit == NULL) {
        snprintf(message, sizeof(message),
            "compilation stopped because the compiler ran out of memory");
    } else {
        snprintf(message, sizeof(message),
            "compilation stopped at a compiler resource limit: %s", limit);
    }
    if (json) bone_render_cli_error(stdout, "infrastructure", message, path);
    else fprintf(stderr, "bone: %s\n", message);
}

static void bone_render_failure_diagnostics_human(
    const BoneCompilationSession *session, const char *path
) {
    (void)bone_compilation_diagnostics_render_human(stderr, session);
    if (bone_compilation_resource_limit(session) != NULL) {
        bone_render_resource_failure(session, path, false);
    }
}

/* The JSON counterpart: the diagnostics array, then the exhausted limit as a
   CLI error object on its own line. */
static void bone_render_failure_diagnostics_json(
    const BoneCompilationSession *session, const char *path
) {
    (void)bone_compilation_diagnostics_render_json(stdout, session);
    if (bone_compilation_resource_limit(session) != NULL) {
        bone_render_resource_failure(session, path, true);
    }
}

/* What `bone check --diagnostic-format=json` printed while the C front end
   checked programs: hidden `bone inspect --diagnostics`, for
   tests/record_verdicts.py, which records C's verdicts while C exists. */
static int bone_check_path_in_c(const char *path, bool json) {
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        if (json) bone_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        else fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    const char *error = bone_compilation_error(session);
    if (!bone_compilation_summary(session, &summary)) {
        bone_compilation_free(session);
        return bone_cli_infrastructure_failure(path, json,
            "compilation result is unavailable");
    }
    if (json && outcome == BONE_COMPILATION_LOAD_FAILED) {
        bone_render_cli_error(stdout, "load", error, path);
    } else if (json && outcome == BONE_COMPILATION_RESOURCE_FAILED
        && summary.diagnostic_count == 0) {
        bone_render_resource_failure(session, path, true);
    } else if (json) {
        bone_render_failure_diagnostics_json(session, path);
    } else if (outcome == BONE_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "bone: %s\n", error);
    } else if (summary.diagnostic_count != 0) {
        bone_render_failure_diagnostics_human(session, path);
    } else if (outcome != BONE_COMPILATION_SUCCEEDED) {
        bone_render_resource_failure(session, path, false);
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
    bone_compilation_free(session);
    return outcome == BONE_COMPILATION_SUCCEEDED ? 0 : 1;
}

/* `bone check`: the embedded compiler checks the program and says what it
   found, as compiler/report.bone prints it. */
static int bone_check_path(const char *path, bool json) {
    BoneWasmCliCompiled compiled;
    bone_wasm_cli_compile_path(BONE_WASM_CLI_CHECK, path, json, &compiled);
    int status = 1;
    switch (compiled.verdict) {
        case BONE_WASM_CLI_LOAD:
            if (json) bone_render_cli_error(stdout, "load", compiled.text, path);
            else fprintf(stderr, "bone: %s\n", compiled.text);
            break;
        case BONE_WASM_CLI_ERRORS:
            fputs(compiled.text, json ? stdout : stderr);
            break;
        case BONE_WASM_CLI_CHECKED:
            fputs(compiled.text, stdout);
            status = 0;
            break;
        default:
            status = bone_cli_infrastructure_failure(path, json,
                compiled.text == NULL ? "out of memory" : compiled.text);
            break;
    }
    bone_wasm_cli_compiled_free(&compiled);
    return status;
}

static bool bone_json_continuation(unsigned char byte) {
    return byte >= 0x80 && byte <= 0xbf;
}

static size_t bone_json_utf8_length(const unsigned char *text) {
    unsigned char first = text[0];
    if (first < 0x80) return 1;
    unsigned char second = text[1];
    if (second == 0) return 0;
    if (first >= 0xc2 && first <= 0xdf) {
        return bone_json_continuation(second) ? 2 : 0;
    }
    unsigned char third = text[2];
    if (third == 0 || !bone_json_continuation(third)) return 0;
    if ((first == 0xe0 && second >= 0xa0 && second <= 0xbf)
        || ((first >= 0xe1 && first <= 0xec) && bone_json_continuation(second))
        || (first == 0xed && second >= 0x80 && second <= 0x9f)
        || ((first == 0xee || first == 0xef) && bone_json_continuation(second))) {
        return 3;
    }
    if (first < 0xf0 || first > 0xf4) return 0;
    unsigned char fourth = text[3];
    if (fourth == 0 || !bone_json_continuation(fourth)) return 0;
    if ((first == 0xf0 && second >= 0x90 && second <= 0xbf)
        || ((first >= 0xf1 && first <= 0xf3) && bone_json_continuation(second))
        || (first == 0xf4 && second >= 0x80 && second <= 0x8f)) return 4;
    return 0;
}

static void bone_print_json_string(FILE *stream, const char *text) {
    fputc('"', stream);
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor != 0) {
        size_t utf8_length = bone_json_utf8_length(cursor);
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

#define BONE_RUN_INPUT_LIMIT 256
#define BONE_RUN_INPUT_BYTE_LIMIT 1048576
#define BONE_RUN_CONSOLE_BYTE_LIMIT 1048576

/* Deterministic `bone run` / `bone test` execution budgets. The interpreter runs
   on a dedicated thread whose stack is sized from the call depth limit, so the
   limit is reached before the native stack can overflow. */
#define BONE_RUN_DEFAULT_MAX_STEPS UINT64_C(10000000000)
#define BONE_RUN_DEFAULT_MAX_DEPTH 10000u
#define BONE_RUN_MAX_DEPTH_LIMIT 1000000u
#define BONE_RUN_STACK_BYTES_PER_CALL ((size_t)64 * 1024)
#define BONE_RUN_STACK_RESERVE_BYTES ((size_t)16 * 1024 * 1024)
/* --max-memory is in MiB, a whole number of 64 KiB WebAssembly pages, up to
   the 4 GiB a 32-bit memory can address. */
#define BONE_RUN_MAX_MEMORY_LIMIT 4096u
#define BONE_RUN_MEMORY_UNIT ((size_t)1024 * 1024)

typedef struct {
    size_t max_steps;
    size_t max_depth;
    /* MiB; 0 when not given. */
    size_t max_memory;
} BoneRunLimits;

static BoneRunLimits bone_run_default_limits(void) {
    return (BoneRunLimits){
        .max_steps = BONE_RUN_DEFAULT_MAX_STEPS > SIZE_MAX
            ? SIZE_MAX : (size_t)BONE_RUN_DEFAULT_MAX_STEPS,
        .max_depth = BONE_RUN_DEFAULT_MAX_DEPTH,
    };
}

static size_t bone_run_scaled_limit(size_t steps, size_t factor, size_t minimum) {
    size_t scaled = steps > SIZE_MAX / factor ? SIZE_MAX : steps * factor;
    return scaled < minimum ? minimum : scaled;
}

/* Value-node, text-byte, and host-call budgets are cumulative work meters like
   the step count, so they scale with it instead of bounding a long run first. */
static void bone_run_apply_limits(BoneInterpreterRequest *request, const BoneRunLimits *limits) {
    request->limits = (BoneInterpreterLimits){
        .steps = limits->max_steps,
        .call_depth = limits->max_depth,
        .value_nodes = bone_run_scaled_limit(limits->max_steps, 16, 100000),
        .text_bytes = bone_run_scaled_limit(limits->max_steps, 128, 1024 * 1024),
        .host_calls = bone_run_scaled_limit(limits->max_steps, 1, 10000),
        .memory_bytes = limits->max_memory * BONE_RUN_MEMORY_UNIT,
    };
    request->stack_bytes = limits->max_depth * BONE_RUN_STACK_BYTES_PER_CALL
        + BONE_RUN_STACK_RESERVE_BYTES / 2;
}

static bool bone_run_parse_limit(const char *text, size_t maximum, size_t *value) {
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
static int bone_run_parse_limit_option(const char *current, BoneRunLimits *limits) {
    if (strncmp(current, "--max-steps=", 12) == 0) {
        if (bone_run_parse_limit(current + 12, SIZE_MAX, &limits->max_steps)) return 1;
        fputs("bone: --max-steps requires a positive decimal step count\n", stderr);
        return -1;
    }
    if (strncmp(current, "--max-depth=", 12) == 0) {
        if (bone_run_parse_limit(current + 12, BONE_RUN_MAX_DEPTH_LIMIT, &limits->max_depth)
            && limits->max_depth <= (SIZE_MAX - BONE_RUN_STACK_RESERVE_BYTES)
                / BONE_RUN_STACK_BYTES_PER_CALL) return 1;
        fprintf(stderr, "bone: --max-depth requires a decimal call depth from 1 through %u\n",
            BONE_RUN_MAX_DEPTH_LIMIT);
        return -1;
    }
    if (strncmp(current, "--max-memory=", 13) == 0) {
        if (bone_run_parse_limit(current + 13, BONE_RUN_MAX_MEMORY_LIMIT, &limits->max_memory)) {
            return 1;
        }
        fprintf(stderr, "bone: --max-memory requires a decimal number of MiB from 1 through %u\n",
            BONE_RUN_MAX_MEMORY_LIMIT);
        return -1;
    }
    return 0;
}

typedef struct {
    const char *key;
    size_t key_length;
    const char *value;
    size_t value_length;
} BoneRunConfiguration;

typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
} BoneRunOutput;

/* One --dir=NAME=PATH. */
typedef struct {
    const char *name;
    size_t name_length;
    const char *path;
} BoneRunDirectory;

typedef struct {
    bool json;
    /* Execute through the Wasm backend instead of the interpreter. */
    bool wasm;
    /* The program arguments, bound to the entry point's data parameters. */
    const char **arguments;
    size_t argument_count;
    BoneRunConfiguration *configuration;
    BoneHostValue *configuration_values;
    size_t configuration_count;
    /* What the program wrote to standard output and standard error; kept
       only for JSON output, which reports it in the run result. */
    BoneRunOutput console;
    BoneRunOutput error_console;
    /* The --dir options, and the directories bound to the entry's roots. */
    const BoneRunDirectory *directories;
    size_t directory_count;
    BoneHostFiles *files;
} BoneRunHost;

static void bone_run_host_failure(
    BoneInterpreterHostFailure *failure,
    const char *message
) {
    failure->bytes = message;
    failure->length = strlen(message);
}

/* Writes bytes the program wrote to fd or, for JSON output, keeps them for the
   run result; NULL, or why it could not. */
static const char *bone_run_output(bool json, int fd, BoneRunOutput *output,
    const char *bytes, size_t length) {
    if (!json) {
        return bone_write_all(fd, bytes, length) ? NULL : "cannot write application output";
    }
    if (length > BONE_RUN_CONSOLE_BYTE_LIMIT - output->length) {
        return "application output limit exceeded";
    }
    size_t required = output->length + length;
    if (required > output->capacity) {
        size_t capacity = output->capacity == 0 ? 256 : output->capacity;
        while (capacity < required) {
            size_t next = capacity > BONE_RUN_CONSOLE_BYTE_LIMIT / 2
                ? BONE_RUN_CONSOLE_BYTE_LIMIT : capacity * 2;
            if (next <= capacity) break;
            capacity = next;
        }
        char *grown = realloc(output->bytes, capacity);
        if (grown == NULL) return "cannot buffer application output";
        output->bytes = grown;
        output->capacity = capacity;
    }
    if (length != 0) memcpy(output->bytes + output->length, bytes, length);
    output->length += length;
    return NULL;
}

static bool bone_run_console_write(
    void *context,
    uint64_t receiver,
    const BoneHostValue *arguments,
    size_t argument_count,
    BoneHostValue *result,
    BoneInterpreterHostFailure *failure
) {
    BoneRunHost *host = context;
    (void)receiver;
    if (argument_count != 1 || arguments[0].kind != BONE_HOST_VALUE_TEXT) {
        bone_run_host_failure(failure, "Console.write received an invalid argument");
        return false;
    }
    const char *error = bone_run_output(host->json, STDOUT_FILENO, &host->console,
        arguments[0].as.text.bytes, arguments[0].as.text.length);
    if (error != NULL) {
        bone_run_host_failure(failure, error);
        return false;
    }
    result->kind = BONE_HOST_VALUE_UNIT;
    return true;
}

static bool bone_run_error_console_write(
    void *context,
    uint64_t receiver,
    const BoneHostValue *arguments,
    size_t argument_count,
    BoneHostValue *result,
    BoneInterpreterHostFailure *failure
) {
    BoneRunHost *host = context;
    (void)receiver;
    if (argument_count != 1 || arguments[0].kind != BONE_HOST_VALUE_TEXT) {
        bone_run_host_failure(failure, "ErrorConsole.write received an invalid argument");
        return false;
    }
    const char *error = bone_run_output(host->json, STDERR_FILENO, &host->error_console,
        arguments[0].as.text.bytes, arguments[0].as.text.length);
    if (error != NULL) {
        bone_run_host_failure(failure, error);
        return false;
    }
    result->kind = BONE_HOST_VALUE_UNIT;
    return true;
}

static bool bone_run_configuration_read(
    void *context,
    uint64_t receiver,
    const BoneHostValue *arguments,
    size_t argument_count,
    BoneHostValue *result,
    BoneInterpreterHostFailure *failure
) {
    BoneRunHost *host = context;
    (void)receiver;
    if (argument_count != 1 || arguments[0].kind != BONE_HOST_VALUE_TEXT) {
        bone_run_host_failure(failure, "Configuration.read received an invalid argument");
        return false;
    }
    result->kind = BONE_HOST_VALUE_OPTION;
    result->as.option.value = NULL;
    for (size_t index = 0; index < host->configuration_count; ++index) {
        const BoneRunConfiguration *entry = &host->configuration[index];
        if (entry->key_length == arguments[0].as.text.length
            && memcmp(entry->key, arguments[0].as.text.bytes, entry->key_length) == 0) {
            result->as.option.value = &host->configuration_values[index];
            break;
        }
    }
    return true;
}

static const char *bone_run_runtime_code(BoneInterpreterCode code) {
    switch (code) {
        case BONE_INTERPRETER_INVALID_REQUEST: return "BONE-RUNTIME-INVALID-REQUEST";
        case BONE_INTERPRETER_TYPE_INVARIANT: return "BONE-RUNTIME-TYPE-INVARIANT";
        case BONE_INTERPRETER_UNBOUND_OPERATION: return "BONE-RUNTIME-UNBOUND-OPERATION";
        case BONE_INTERPRETER_HOST_ERROR: return "BONE-RUNTIME-HOST-ERROR";
        case BONE_INTERPRETER_INTEGER_OVERFLOW: return "BONE-RUNTIME-INTEGER-OVERFLOW";
        case BONE_INTERPRETER_DIVISION_BY_ZERO: return "BONE-RUNTIME-DIVISION-BY-ZERO";
        case BONE_INTERPRETER_STEP_LIMIT: return "BONE-RUNTIME-STEP-LIMIT";
        case BONE_INTERPRETER_CALL_DEPTH_LIMIT: return "BONE-RUNTIME-CALL-DEPTH-LIMIT";
        case BONE_INTERPRETER_VALUE_LIMIT: return "BONE-RUNTIME-VALUE-LIMIT";
        case BONE_INTERPRETER_TEXT_LIMIT: return "BONE-RUNTIME-TEXT-LIMIT";
        case BONE_INTERPRETER_HOST_CALL_LIMIT: return "BONE-RUNTIME-HOST-CALL-LIMIT";
        case BONE_INTERPRETER_NO_MATCH: return "BONE-RUNTIME-NO-MATCH";
        case BONE_INTERPRETER_PANIC: return "BONE-RUNTIME-PANIC";
        case BONE_INTERPRETER_REACHED_UNREACHABLE:
            return "BONE-RUNTIME-REACHED-UNREACHABLE";
        case BONE_INTERPRETER_REQUIRE_FALLBACK_RETURNED:
            return "BONE-RUNTIME-REQUIRE-FALLBACK-RETURNED";
        case BONE_INTERPRETER_REQUIRE_VIOLATION:
            return "BONE-RUNTIME-REQUIRE-VIOLATION";
        case BONE_INTERPRETER_ENSURE_VIOLATION:
            return "BONE-RUNTIME-ENSURE-VIOLATION";
        case BONE_INTERPRETER_REFINEMENT_VIOLATION:
            return "BONE-RUNTIME-REFINEMENT-VIOLATION";
        case BONE_INTERPRETER_INTERNAL_INVARIANT: return "BONE-RUNTIME-INTERNAL";
        case BONE_INTERPRETER_FAILS_VIOLATION: return "BONE-RUNTIME-FAILS-VIOLATION";
        case BONE_INTERPRETER_UNHANDLED_FAILURE: return "BONE-RUNTIME-UNHANDLED-FAILURE";
        case BONE_INTERPRETER_INDEX_OUT_OF_RANGE: return "BONE-RUNTIME-INDEX-OUT-OF-RANGE";
        case BONE_INTERPRETER_KEY_NOT_FOUND: return "BONE-RUNTIME-KEY-NOT-FOUND";
        case BONE_INTERPRETER_LOOP_INVARIANT_VIOLATION:
            return "BONE-RUNTIME-INVARIANT-VIOLATION";
        case BONE_INTERPRETER_LOOP_MEASURE_VIOLATION:
            return "BONE-RUNTIME-DECREASES-VIOLATION";
        case BONE_INTERPRETER_BYTE_OUT_OF_RANGE: return "BONE-RUNTIME-BYTE-OUT-OF-RANGE";
        case BONE_INTERPRETER_OK: return "BONE-RUNTIME-OK";
    }
    return "BONE-RUNTIME-UNKNOWN";
}

static void bone_print_base64(FILE *stream, const char *bytes, size_t length) {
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

static void bone_run_json_prefix(FILE *stream, const char *outcome, const BoneRunHost *host) {
    fputs("{\"schema\":\"bone.run-result\",\"version\":2,\"outcome\":", stream);
    bone_print_json_string(stream, outcome);
    fputs(",\"console\":{\"encoding\":\"base64\",\"data\":", stream);
    bone_print_base64(stream, host->console.bytes, host->console.length);
    fputs("},\"error_console\":{\"encoding\":\"base64\",\"data\":", stream);
    bone_print_base64(stream, host->error_console.bytes, host->error_console.length);
    fputc('}', stream);
}

static void bone_run_render_application_error(
    bool json,
    const char *code,
    const char *message,
    const char *path,
    const BoneRunHost *host
) {
    if (!json) {
        fprintf(stderr, "bone: application error [%s] %s: %s\n", code, path, message);
        return;
    }
    bone_run_json_prefix(stdout, "application_boundary_error", host);
    fputs(",\"exit_status\":null,\"diagnostic\":{\"code\":", stdout);
    bone_print_json_string(stdout, code);
    fputs(",\"message\":", stdout); bone_print_json_string(stdout, message);
    fputs(",\"path\":", stdout); bone_print_json_string(stdout, path);
    fputs(",\"offset\":0}}\n", stdout);
}

static void bone_run_render_runtime_error(
    bool json,
    const BoneInterpreterResult *result,
    const BoneRunHost *host
) {
    const char *code = bone_run_runtime_code(result->diagnostic.code);
    if (!json) {
        fprintf(stderr, "bone: runtime error [%s] %s:%zu:%zu: %s\n",
            code, result->diagnostic.file, result->diagnostic.line,
            result->diagnostic.column, result->diagnostic.message);
        return;
    }
    bone_run_json_prefix(stdout, "runtime_error", host);
    fputs(",\"exit_status\":null,\"diagnostic\":{\"code\":", stdout);
    bone_print_json_string(stdout, code);
    fputs(",\"message\":", stdout);
    bone_print_json_string(stdout, result->diagnostic.message);
    fputs(",\"path\":", stdout); bone_print_json_string(stdout, result->diagnostic.file);
    fprintf(stdout, ",\"offset\":%zu}}\n", result->diagnostic.file_offset);
}

/* The host serves the prelude's Console, ErrorConsole, Configuration,
   ReadDirectory and Directory, and nothing else: any other capability is built
   by the program, from these or from nothing. */
static bool bone_run_wire_host(
    const BoneValidatedIr *validated,
    BoneHostRegistry *registry,
    BoneRunHost *host,
    const char **message
) {
    BoneEntrypointView entrypoint;
    if (!bone_validated_ir_entrypoint(validated, &entrypoint)) return false;
    BoneIrDefinitionId console = bone_ir_prelude_definition(&validated->ir, "Console");
    BoneIrDefinitionId error_console
        = bone_ir_prelude_definition(&validated->ir, "ErrorConsole");
    BoneIrDefinitionId configuration
        = bone_ir_prelude_definition(&validated->ir, "Configuration");
    BoneIrDefinitionId read_directory
        = bone_ir_prelude_definition(&validated->ir, "ReadDirectory");
    BoneIrDefinitionId directory = bone_ir_prelude_definition(&validated->ir, "Directory");
    size_t file_operation_count = 0;
    const BoneHostFileOperation *file_operations
        = bone_host_file_operations(&file_operation_count);
    bool served_files = false;
    for (size_t index = 0; index < entrypoint.parameter_count; ++index) {
        BoneEntrypointParameterView parameter;
        if (!bone_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) return false;
        if (parameter.capability == NULL) continue;
        bool files = parameter.capability_definition == read_directory
            || parameter.capability_definition == directory;
        if (parameter.capability_definition != console
            && parameter.capability_definition != error_console
            && parameter.capability_definition != configuration && !files) {
            *message = "the host supplies only the capabilities Console, ErrorConsole, "
                "Configuration, ReadDirectory and Directory";
            return false;
        }
        if (!bone_host_registry_bind_root(registry, index)) return false;
        for (size_t operation = 0; files && operation < file_operation_count; ++operation) {
            if (strcmp(file_operations[operation].capability, parameter.capability) == 0
                && !bone_host_registry_allow(registry, index,
                    file_operations[operation].operation, file_operations[operation].callback,
                    host->files)) return false;
        }
        if (parameter.capability_definition == console
            && !bone_host_registry_allow(
                registry, index, "write", bone_run_console_write, host)) return false;
        if (parameter.capability_definition == error_console
            && !bone_host_registry_allow(
                registry, index, "write", bone_run_error_console_write, host)) return false;
        if (parameter.capability_definition == configuration
            && !bone_host_registry_allow(
                registry, index, "read", bone_run_configuration_read, host)) return false;
        served_files = served_files || files;
    }
    /* The directories a root's operations mint (subdirectory, read_only). */
    for (size_t operation = 0; served_files && operation < file_operation_count; ++operation) {
        BoneIrDefinitionId minted = strcmp(file_operations[operation].capability,
            "Directory") == 0 ? directory : read_directory;
        if (!bone_host_registry_allow_minted(registry, minted,
                file_operations[operation].operation, file_operations[operation].callback,
                host->files)) return false;
    }
    return true;
}

/* Reports how an entry call ended and returns the exit status. */
static int bone_run_finish(bool json, const char *path, const BoneRunHost *host,
    bool executed, const BoneInterpreterResult *result, bool returns_status) {
    int status = 1;
    if (!executed && result->diagnostic.code == BONE_INTERPRETER_INVALID_REQUEST) {
        bone_run_render_application_error(json, "BONE-RUN-003",
            result->diagnostic.message, path, host);
        return 1;
    }
    if (!executed) {
        bone_run_render_runtime_error(json, result, host);
        return 1;
    }
    if (!returns_status && result->value.kind == BONE_INTERPRETER_VALUE_UNIT) {
        status = 0;
    } else if (returns_status && result->value.kind == BONE_INTERPRETER_VALUE_INT64
        && result->value.as.integer >= 0 && result->value.as.integer <= 255) {
        status = (int)result->value.as.integer;
    } else {
        bone_run_render_application_error(json, "BONE-RUN-002",
            "entrypoint Int64 result is outside 0 through 255", path, host);
        return 1;
    }
    if (json) {
        bone_run_json_prefix(stdout, "returned", host);
        fprintf(stdout, ",\"exit_status\":%d,\"diagnostic\":null}\n", status);
    }
    return status;
}

/* Says why the program arguments do not fit; the program does not start. */
static int bone_run_reject_arguments(BoneArgumentsOutcome bound, const char *message,
    const char *path, bool json) {
    if (bound == BONE_ARGUMENTS_EXHAUSTED) {
        return bone_cli_infrastructure_failure(path, json,
            "cannot read the program arguments: out of memory");
    }
    if (json) bone_render_cli_error(stdout, "usage", message, path);
    else fprintf(stderr, "bone: %s\n", message);
    return 2;
}

/*
 * Grants each root parameter, of type Directory or ReadDirectory, the
 * directory its --dir names, opened as the root whose handle is the
 * parameter's position plus 1. 0, or the usage status 2 once reported.
 */
static int bone_run_bind_directories(BoneRunHost *host, const char *entry, size_t count,
    const char *const *names, const char *const *capabilities, const char *path, bool json) {
    char message[512];
    message[0] = '\0';
    for (size_t option = 0; option < host->directory_count && message[0] == '\0';
        ++option) {
        const BoneRunDirectory *directory = &host->directories[option];
        bool root = false;
        for (size_t index = 0; index < count; ++index) {
            root = root || (capabilities[index] != NULL
                && (strcmp(capabilities[index], "Directory") == 0
                    || strcmp(capabilities[index], "ReadDirectory") == 0)
                && strlen(names[index]) == directory->name_length
                && memcmp(names[index], directory->name, directory->name_length) == 0);
        }
        for (size_t prior = 0; root && prior < option; ++prior) {
            if (host->directories[prior].name_length == directory->name_length
                && memcmp(host->directories[prior].name, directory->name,
                    directory->name_length) == 0) {
                (void)snprintf(message, sizeof(message), "--dir=%.*s is given more than once",
                    (int)directory->name_length, directory->name);
            }
        }
        if (!root) {
            (void)snprintf(message, sizeof(message),
                "--dir=%.*s names no Directory or ReadDirectory parameter of %s",
                (int)directory->name_length, directory->name, entry);
        }
    }
    for (size_t index = 0; index < count && message[0] == '\0'; ++index) {
        if (capabilities[index] == NULL || (strcmp(capabilities[index], "Directory") != 0
            && strcmp(capabilities[index], "ReadDirectory") != 0)) continue;
        const BoneRunDirectory *directory = NULL;
        for (size_t option = 0; option < host->directory_count; ++option) {
            if (strlen(names[index]) == host->directories[option].name_length
                && memcmp(names[index], host->directories[option].name,
                    host->directories[option].name_length) == 0) {
                directory = &host->directories[option];
            }
        }
        const char *reason = NULL;
        if (directory == NULL) {
            (void)snprintf(message, sizeof(message),
                "no --dir for the parameter '%s: capability %s'", names[index],
                capabilities[index]);
        } else if (!bone_host_files_open_root(host->files, (uint64_t)index + 1,
                strcmp(capabilities[index], "Directory") == 0 ? "Directory" : "ReadDirectory",
                directory->path, &reason)) {
            (void)snprintf(message, sizeof(message), "--dir=%s=%s: %s", names[index],
                directory->path, reason);
        }
    }
    if (message[0] == '\0') return 0;
    return bone_run_reject_arguments(BONE_ARGUMENTS_REJECTED, message, path, json);
}

/* Runs a module as built (and frees it): it reports as the program it was
   built from, as `bone run --wasm` on that program would. */
static int bone_run_module(BoneWasmCliProgram *program, bool json, BoneRunHost *host,
    const BoneRunLimits *limits) {
    const char *path = bone_wasm_cli_program_path(program);
    BoneInterpreterRequest request = {0};
    bone_run_apply_limits(&request, limits);
    BoneWasmCliHost wasm_host = {
        .console_write = bone_run_console_write,
        .error_console_write = bone_run_error_console_write,
        .configuration_read = bone_run_configuration_read,
        .context = host,
        .files = host->files,
    };
    size_t parameter_count = bone_wasm_cli_parameter_count(program);
    const char **names = calloc(parameter_count + 1, sizeof(*names));
    const char **capabilities = calloc(parameter_count + 1, sizeof(*capabilities));
    for (size_t index = 0; names != NULL && capabilities != NULL && index < parameter_count;
        ++index) {
        bone_wasm_cli_parameter(program, index, &names[index], &capabilities[index]);
    }
    int bound_status = names == NULL || capabilities == NULL
        ? bone_cli_infrastructure_failure(path, json, "out of memory")
        : bone_run_bind_directories(host, bone_wasm_cli_entry(program), parameter_count,
            names, capabilities, path, json);
    free(names);
    free(capabilities);
    if (bound_status != 0) {
        bone_wasm_cli_program_free(program);
        return bound_status;
    }
    BoneInterpreterResult result;
    bone_interpreter_result_init(&result);
    bool returned = false;
    char error[512] = "";
    BoneArgumentsOutcome bound = bone_wasm_cli_run_entrypoint(program, &wasm_host,
        host->arguments, host->argument_count, &request.limits, &result, &returned,
        error, sizeof(error));
    int status = bound != BONE_ARGUMENTS_BOUND
        ? bone_run_reject_arguments(bound, error, path, json)
        : bone_run_finish(json, path, host, returned, &result,
            bone_wasm_cli_returns_status(program));
    bone_interpreter_result_free(&result);
    bone_wasm_cli_program_free(program);
    return status;
}

/*
 * Says why the embedded compiler made no module of the program at path, as
 * `bone run --wasm` and `bone test --wasm` report it; the exit status. what
 * says what the module was for.
 */
static int bone_run_render_uncompiled(const BoneWasmCliCompiled *compiled, const char *path,
    bool json, BoneRunHost *host, const char *what) {
    switch (compiled->verdict) {
        case BONE_WASM_CLI_LOAD:
            if (json) bone_render_cli_error(stdout, "load", compiled->text, path);
            else fprintf(stderr, "bone: %s\n", compiled->text);
            return 1;
        case BONE_WASM_CLI_ERRORS:
            fputs(compiled->text, json ? stdout : stderr);
            return 1;
        case BONE_WASM_CLI_APPLICATION:
            if (host != NULL) {
                bone_run_render_application_error(json, compiled->code, compiled->text, path,
                    host);
                return 1;
            }
            fprintf(stderr, "bone: the Wasm backend cannot run %s: %s\n", what, compiled->text);
            return 1;
        case BONE_WASM_CLI_UNSUPPORTED:
            fprintf(stderr, "bone: the Wasm backend cannot run %s: the WebAssembly back end does "
                "not support this yet: %s", what, compiled->text);
            return 1;
        case BONE_WASM_CLI_REJECTED:
            fprintf(stderr, "bone: the Wasm backend cannot run %s: %s\n", what, compiled->text);
            return 1;
        default:
            return bone_cli_infrastructure_failure(path, json,
                compiled->text == NULL ? "out of memory" : compiled->text);
    }
}

/* `bone run --wasm`: the embedded compiler checks the program and builds the
   module `bone build` would write for it, which runs as a built one does. */
static int bone_run_wasm_program(const char *path, bool json, BoneRunHost *host,
    const BoneRunLimits *limits) {
    BoneWasmCliCompiled compiled;
    bone_wasm_cli_compile_path(BONE_WASM_CLI_RUN, path, json, &compiled);
    if (compiled.verdict == BONE_WASM_CLI_BUILT) {
        BoneWasmCliProgram *program = compiled.program;
        compiled.program = NULL;
        bone_wasm_cli_compiled_free(&compiled);
        return bone_run_module(program, json, host, limits);
    }
    int status = bone_run_render_uncompiled(&compiled, path, json, host, "the program");
    bone_wasm_cli_compiled_free(&compiled);
    return status;
}

/* Runs the program at path, in the interpreter or, with --wasm, as the module
   `bone build` would write for it. */
static int bone_run_program(const char *path, bool json, BoneRunHost *host,
    const BoneRunLimits *limits) {
    if (host->wasm) return bone_run_wasm_program(path, json, host, limits);
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        return bone_cli_infrastructure_failure(path, json,
            "compilation stopped because the compiler ran out of memory");
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    if (!bone_compilation_summary(session, &summary)) {
        bone_compilation_free(session);
        return bone_cli_infrastructure_failure(path, json, "compilation result is unavailable");
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        if (json && outcome == BONE_COMPILATION_LOAD_FAILED) {
            bone_render_cli_error(stdout, "load", bone_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            bone_render_resource_failure(session, path, true);
        } else if (json) {
            bone_render_failure_diagnostics_json(session, path);
        } else if (outcome == BONE_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "bone: %s\n", bone_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            bone_render_failure_diagnostics_human(session, path);
        } else {
            bone_render_resource_failure(session, path, false);
        }
        bone_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)bone_compilation_diagnostics_render_human(stderr, session);
    }
    BoneValidatedIr *validated = NULL;
    BoneCompilationOutcome transfer = bone_compilation_take_ir(session, &validated);
    bone_compilation_free(session);
    if (transfer != BONE_COMPILATION_SUCCEEDED || validated == NULL) {
        bone_validated_ir_free(validated);
        return bone_cli_infrastructure_failure(path, json,
            "validated compilation result is unavailable");
    }
    BoneEntrypointView entrypoint;
    if (!bone_validated_ir_entrypoint(validated, &entrypoint)) {
        bone_run_render_application_error(json, "BONE-RUN-001",
            "package declares no @entry function", path, host);
        bone_validated_ir_free(validated);
        return 1;
    }
    BoneHostRegistry *registry = bone_host_registry_create(validated);
    const char *message = NULL;
    if (registry == NULL || !bone_run_wire_host(validated, registry, host, &message)) {
        if (message == NULL) {
            message = registry == NULL ? "cannot create bounded host registry"
                : bone_host_registry_error(registry);
        }
        bone_run_render_application_error(json, "BONE-RUN-003",
            message == NULL ? "entrypoint requires an unsupported host operation" : message,
            path, host);
        bone_host_registry_free(registry);
        bone_validated_ir_free(validated);
        return 1;
    }
    size_t parameter_count = entrypoint.parameter_count;
    const char **names = calloc(parameter_count + 1, sizeof(*names));
    const char **capabilities = calloc(parameter_count + 1, sizeof(*capabilities));
    for (size_t index = 0; names != NULL && capabilities != NULL && index < parameter_count;
        ++index) {
        BoneEntrypointParameterView parameter;
        if (bone_validated_ir_entrypoint_parameter_at(validated, index, &parameter)) {
            names[index] = parameter.name;
            capabilities[index] = parameter.capability;
        }
    }
    int bound_status = names == NULL || capabilities == NULL
        ? bone_cli_infrastructure_failure(path, json, "out of memory")
        : bone_run_bind_directories(host, entrypoint.name, parameter_count, names,
            capabilities, path, json);
    free(names);
    free(capabilities);
    if (bound_status != 0) {
        bone_host_registry_free(registry);
        bone_validated_ir_free(validated);
        return bound_status;
    }
    BoneArgumentsOutcome bound = bone_host_registry_bind_arguments(registry,
        host->arguments, host->argument_count);
    if (bound != BONE_ARGUMENTS_BOUND) {
        int status = bone_run_reject_arguments(bound, bone_host_registry_error(registry),
            path, json);
        bone_host_registry_free(registry);
        bone_validated_ir_free(validated);
        return status;
    }
    BoneInterpreterRequest request = {0};
    bone_run_apply_limits(&request, limits);
    BoneInterpreterResult result;
    bool executed = bone_validated_ir_interpret_entrypoint(validated, registry, &request,
        &result);
    int status = bone_run_finish(json, path, host, executed, &result,
        entrypoint.result == BONE_ENTRYPOINT_RESULT_INT64);
    bone_interpreter_result_free(&result);
    bone_host_registry_free(registry);
    bone_validated_ir_free(validated);
    return status;
}

static int bone_run_path(const char *path, bool json, BoneRunHost *host,
    const BoneRunLimits *limits) {
    if (!bone_wasm_cli_is_module(path)) return bone_run_program(path, json, host, limits);
    BoneWasmCliProgram *program = NULL;
    const char *reason = NULL;
    if (!bone_wasm_cli_open_module(path, &program, &reason)) {
        if (json) bone_render_cli_error(stdout, "load", reason, path);
        else fprintf(stderr, "bone: %s: %s\n", path, reason);
        return 1;
    }
    return bone_run_module(program, json, host, limits);
}

/* Prints how one test of `bone test` ended: the test labeled label in the
   file source_path. index counts the tests before it. */
static void bone_test_print(bool json, size_t index, const char *label, const char *source_path,
    bool executed, bool truth, const BoneInterpreterResult *result,
    const BoneInterpreterExplanation *explanation) {
    bool explained = executed && !truth && explanation->conjunct != BONE_IR_NONE;
    const char *status = truth ? "passed" : executed ? "false" : "runtime_error";
    if (json) {
        if (index != 0) fputc(',', stdout);
        fputs("{\"path\":", stdout); bone_print_json_string(stdout, source_path);
        fputs(",\"label\":", stdout); bone_print_json_string(stdout, label);
        fputs(",\"status\":", stdout); bone_print_json_string(stdout, status);
        if (executed && !truth) {
            fputs(",\"conjunct\":", stdout);
            if (explained) {
                fprintf(stdout, "{\"offset\":%zu,\"line\":%zu,\"column\":%zu",
                    explanation->location.file_offset, explanation->location.line,
                    explanation->location.column);
                if (explanation->operator_text != NULL) {
                    fputs(",\"operator\":", stdout);
                    bone_print_json_string(stdout, explanation->operator_text);
                    fputs(",\"left\":", stdout);
                    bone_print_json_string(stdout, explanation->left == NULL
                        ? "" : explanation->left);
                    fputs(",\"right\":", stdout);
                    bone_print_json_string(stdout, explanation->right == NULL
                        ? "" : explanation->right);
                }
                fputc('}', stdout);
            } else fputs("null", stdout);
        }
        if (executed) fputs(",\"diagnostic\":null}", stdout);
        else {
            fprintf(stdout, ",\"diagnostic\":{\"code\":%d,\"message\":",
                (int)result->diagnostic.code);
            bone_print_json_string(stdout, result->diagnostic.message);
            fputs(",\"path\":", stdout);
            bone_print_json_string(stdout, result->diagnostic.file);
            fprintf(stdout, ",\"offset\":%zu}}", result->diagnostic.file_offset);
        }
        return;
    }
    fputs(truth ? "PASS " : "FAIL ", stdout);
    bone_print_json_string(stdout, label);
    printf(" (%s)", source_path);
    if (explained) {
        printf(": %zu:%zu is false: %s", explanation->location.line,
            explanation->location.column,
            explanation->source == NULL ? "" : explanation->source);
        if (explanation->operator_text != NULL) {
            printf("\n  left:  %s\n  right: %s",
                explanation->left == NULL ? "?" : explanation->left,
                explanation->right == NULL ? "?" : explanation->right);
        }
    } else if (executed && !truth) fputs(": evaluated to false", stdout);
    else if (!executed) printf(": runtime at %s:%zu:%zu: %s",
        result->diagnostic.file, result->diagnostic.line,
        result->diagnostic.column, result->diagnostic.message);
    fputc('\n', stdout);
}

static void bone_test_open(bool json) {
    if (json) fputs("{\"schema\":\"bone.test-results\",\"version\":1,\"tests\":[", stdout);
}

/* Prints the summary of `bone test`; the exit status. */
static int bone_test_close(bool json, size_t total, size_t passed) {
    size_t failed = total - passed;
    if (json) fprintf(stdout,
        "],\"summary\":{\"total\":%zu,\"passed\":%zu,\"failed\":%zu}}\n",
        total, passed, failed);
    else printf("%zu test%s, %zu passed, %zu failed\n",
        total, total == 1 ? "" : "s", passed, failed);
    return failed == 0 ? 0 : 1;
}

/* `bone test --wasm`: the embedded compiler checks the program and builds
   the module of its tests, which runs each test in their order. */
static int bone_test_wasm(const char *path, bool json, const BoneRunLimits *limits) {
    BoneWasmCliCompiled compiled;
    bone_wasm_cli_compile_path(BONE_WASM_CLI_TESTS, path, json, &compiled);
    if (compiled.verdict != BONE_WASM_CLI_BUILT) {
        int status = bone_run_render_uncompiled(&compiled, path, json, NULL, "the tests");
        bone_wasm_cli_compiled_free(&compiled);
        return status;
    }
    if (compiled.test_count != bone_wasm_cli_test_count(compiled.program)) {
        bone_wasm_cli_compiled_free(&compiled);
        return bone_cli_infrastructure_failure(path, json,
            "the module of tests does not hold the package's tests");
    }
    bone_wasm_cli_compiled_set_depth(&compiled, limits->max_depth);
    size_t passed = 0;
    bone_test_open(json);
    for (size_t index = 0; index < compiled.test_count; ++index) {
        const BoneWasmCliTest *test = &compiled.tests[index];
        BoneInterpreterRequest request = {
            .ir = NULL, .callable = BONE_IR_NONE, .definition = BONE_IR_NONE,
            .test_entry = true,
        };
        bone_run_apply_limits(&request, limits);
        /* Why a false test is false: the first conjunct that is, as the
           module of tests finds it. */
        BoneInterpreterExplanation explanation = {.conjunct = BONE_IR_NONE};
        request.explain = &explanation;
        BoneInterpreterResult result;
        bool executed = bone_wasm_cli_run_test(compiled.program, index, test->offset, &request,
            &result, &explanation);
        bool truth = executed && result.value.kind == BONE_INTERPRETER_VALUE_BOOL
            && result.value.as.boolean;
        bone_test_print(json, index, test->label, test->path, executed, truth, &result,
            &explanation);
        if (truth) ++passed;
        bone_interpreter_explanation_free(&explanation);
        bone_interpreter_result_free(&result);
    }
    int status = bone_test_close(json, compiled.test_count, passed);
    bone_wasm_cli_compiled_free(&compiled);
    return status;
}

static int bone_test_path(const char *path, bool json, const BoneRunLimits *limits,
    bool wasm) {
    if (wasm) return bone_test_wasm(path, json, limits);
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        if (json) bone_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        else fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return 1;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    if (!bone_compilation_summary(session, &summary)) {
        bone_compilation_free(session);
        return bone_cli_infrastructure_failure(path, json,
            "compilation result is unavailable");
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        if (json && outcome == BONE_COMPILATION_LOAD_FAILED) {
            bone_render_cli_error(stdout, "load", bone_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            bone_render_resource_failure(session, path, true);
        } else if (json) {
            bone_render_failure_diagnostics_json(session, path);
        } else if (outcome == BONE_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "bone: %s\n", bone_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            bone_render_failure_diagnostics_human(session, path);
        }
        else bone_render_resource_failure(session, path, false);
        bone_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)bone_compilation_diagnostics_render_human(stderr, session);
    }
    BoneValidatedIr *validated = NULL;
    BoneCompilationOutcome transfer = bone_compilation_take_ir(session, &validated);
    bone_compilation_free(session);
    if (transfer != BONE_COMPILATION_SUCCEEDED || validated == NULL) {
        bone_validated_ir_free(validated);
        return bone_cli_infrastructure_failure(path, json,
            "validated compilation result is unavailable");
    }

    size_t total = 0;
    size_t passed = 0;
    bone_test_open(json);
    size_t definition_count = bone_validated_ir_definition_count(validated);
    for (size_t id = 0; id < definition_count; ++id) {
        BoneValidatedDefinitionView test;
        if (!bone_validated_ir_definition_at(validated, id, &test)) {
            bone_validated_ir_free(validated);
            return bone_cli_infrastructure_failure(path, json,
                "validated definition is unavailable");
        }
        if (test.kind != BONE_VALIDATED_DEFINITION_TEST || test.in_dependency) continue;
        BoneInterpreterRequest request = {
            .ir = NULL, .callable = test.callable, .definition = BONE_IR_NONE,
            .test_entry = true,
        };
        bone_run_apply_limits(&request, limits);
        /* Why a false test is false: the first conjunct that is, as the
           interpreter finds it. */
        BoneInterpreterExplanation explanation = {.conjunct = BONE_IR_NONE};
        request.explain = &explanation;
        BoneInterpreterResult result;
        bool executed = bone_validated_ir_interpret(validated, &request, &result);
        bool truth = executed && result.value.kind == BONE_INTERPRETER_VALUE_BOOL
            && result.value.as.boolean;
        const char *source_path = bone_validated_ir_path_at(validated, test.span);
        if (source_path == NULL || test.name == NULL) {
            bone_interpreter_explanation_free(&explanation);
            bone_interpreter_result_free(&result);
            bone_validated_ir_free(validated);
            return bone_cli_infrastructure_failure(path, json,
                "validated definition metadata is unavailable");
        }
        bone_test_print(json, total, test.name, source_path, executed, truth, &result,
            &explanation);
        ++total;
        if (truth) ++passed;
        bone_interpreter_explanation_free(&explanation);
        bone_interpreter_result_free(&result);
    }
    bone_validated_ir_free(validated);
    return bone_test_close(json, total, passed);
}

typedef struct {
    bool testing;
    /* For `bone test`: execute through the Wasm backend. */
    bool wasm;
    const char *path;
    bool json;
    BoneRunHost *host;
    const BoneRunLimits *limits;
    int result;
} BoneRunTask;

static void *bone_run_task_main(void *opaque) {
    BoneRunTask *task = opaque;
    task->result = task->testing
        ? bone_test_path(task->path, task->json, task->limits, task->wasm)
        : bone_run_path(task->path, task->json, task->host, task->limits);
    return NULL;
}

/* Runs the task on a thread whose stack covers the configured call depth. */
static int bone_run_task_execute(BoneRunTask *task) {
    size_t stack_bytes = task->limits->max_depth * BONE_RUN_STACK_BYTES_PER_CALL
        + BONE_RUN_STACK_RESERVE_BYTES;
    pthread_attr_t attributes;
    pthread_t thread;
    bool started = false;
    if (pthread_attr_init(&attributes) == 0) {
        started = pthread_attr_setstacksize(&attributes, stack_bytes) == 0
            && pthread_create(&thread, &attributes, bone_run_task_main, task) == 0;
        (void)pthread_attr_destroy(&attributes);
    }
    if (!started || pthread_join(thread, NULL) != 0) {
        return bone_cli_infrastructure_failure(task->path, task->json,
            "cannot reserve the interpreter call stack; lower --max-depth");
    }
    return task->result;
}

/* `bone inspect` prints the inspection; with ir_text, the IR as text
   (hidden options --ir and --ir-all, for tests/compiler_ir.py). */
static int bone_inspect_path(const char *path, int ir_text) {
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        bone_render_cli_error(stdout, "infrastructure",
            "compilation stopped because the compiler ran out of memory", path);
        return 1;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    if (!bone_compilation_summary(session, &summary)) {
        bone_compilation_free(session);
        return bone_cli_infrastructure_failure(path, true,
            "compilation result is unavailable");
    }
    if (outcome == BONE_COMPILATION_LOAD_FAILED) {
        bone_render_cli_error(stdout, "load", bone_compilation_error(session), path);
    } else if (outcome == BONE_COMPILATION_RESOURCE_FAILED
        && summary.diagnostic_count == 0) {
        bone_render_resource_failure(session, path, true);
    } else if (outcome != BONE_COMPILATION_SUCCEEDED) {
        bone_render_failure_diagnostics_json(session, path);
    } else if (ir_text != 0) {
        if (!bone_compilation_ir_text_render(stdout, session, ir_text == 2)) {
            outcome = BONE_COMPILATION_RESOURCE_FAILED;
        }
    } else if (!bone_compilation_inspection_render(stdout, session)) {
        if (ferror(stdout) == 0) bone_render_cli_error(stdout, "infrastructure",
            "cannot construct inspection projection", path);
        outcome = BONE_COMPILATION_RESOURCE_FAILED;
    }
    bone_compilation_free(session);
    return outcome == BONE_COMPILATION_SUCCEEDED ? 0 : 1;
}

/* Reads `--seed N` at argv[*index]: 1 when it is there (and *index is moved
   to N), 0 when the argument is something else, 2 when N is not a whole
   number that fits in 64 bits. */
static int bone_seed_option(int argc, char **argv, int *index, uint64_t *seed) {
    if (strcmp(argv[*index], "--seed") != 0) return 0;
    const char *text = *index + 1 < argc ? argv[*index + 1] : "";
    char *end = NULL;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 10);
    if (text[0] < '0' || text[0] > '9' || *end != '\0' || errno == ERANGE) {
        fputs("bone: --seed takes a whole number from 0 to 18446744073709551615\n", stderr);
        return 2;
    }
    *seed = (uint64_t)value;
    ++*index;
    return 1;
}

static int bone_contracts_path(const char *path, bool json, BoneContractViewOptions options,
    bool stats, bool evidence, uint64_t seed) {
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) return bone_cli_infrastructure_failure(path, json,
        "compilation stopped because the compiler ran out of memory");
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    if (!bone_compilation_summary(session, &summary)) {
        bone_compilation_free(session);
        return bone_cli_infrastructure_failure(path, json, "compilation result is unavailable");
    }
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        if (json && outcome == BONE_COMPILATION_LOAD_FAILED) {
            bone_render_cli_error(stdout, "load", bone_compilation_error(session), path);
        } else if (json && summary.diagnostic_count == 0) {
            bone_render_resource_failure(session, path, true);
        } else if (json) {
            bone_render_failure_diagnostics_json(session, path);
        } else if (outcome == BONE_COMPILATION_LOAD_FAILED) {
            fprintf(stderr, "bone: %s\n", bone_compilation_error(session));
        } else if (summary.diagnostic_count != 0) {
            bone_render_failure_diagnostics_human(session, path);
        } else {
            bone_render_resource_failure(session, path, false);
        }
        bone_compilation_free(session);
        return 1;
    }
    if (!json && summary.diagnostic_count != 0) {
        (void)bone_compilation_diagnostics_render_human(stderr, session);
    }
    BoneContractView view;
    bone_contract_view_init(&view);
    BoneContractEvidence found = {0};
    bool rendered = evidence
        ? bone_contract_evidence_render(session, options, seed, &view, &found)
        : bone_compilation_contract_view_render(session, &options, &view);
    bone_compilation_free(session);
    if (!rendered) return bone_cli_infrastructure_failure(path, json,
        "cannot construct contract view");
    if (view.unresolved != NULL) {
        fputs(view.unresolved, stderr);
        bone_contract_view_free(&view);
        return 1;
    }
    if (evidence && seed != 0) {
        printf("// evidence: generated inputs from seed %" PRIu64 "\n\n", seed);
    }
    (void)fwrite(view.text, 1, view.length, stdout);
    if (stats) {
        double percent = view.source_bytes == 0 ? 0.0
            : 100.0 * (double)view.length / (double)view.source_bytes;
        fprintf(stderr,
            "contracts: source %zu bytes, view %zu bytes (%.1f%%)\n"
            "contracts: %zu public function%s, %zu with requires, %zu with ensures, "
            "%zu with fails\n",
            view.source_bytes, view.length, percent, view.public_functions,
            view.public_functions == 1 ? "" : "s",
            view.public_functions_with_requires, view.public_functions_with_ensures,
            view.public_functions_with_fails);
        fputs(view.findings, stderr);
        if (evidence) {
            fprintf(stderr,
                "contracts: %zu function%s with a contract: %zu held (%zu without ensures), "
                "%zu broken, %zu stopped on a defect, %zu not run; %zu not called by a test\n",
                found.functions, found.functions == 1 ? "" : "s", found.held,
                found.held_without_ensures, found.broken, found.stopped, found.not_run,
                found.untested);
        }
    }
    bone_contract_view_free(&view);
    return 0;
}

/* Compiles path like `bone check`; on failure renders why (naming side when
   given) and returns NULL. */
static BoneCompilationSession *bone_compile_checked(const char *path, const char *side) {
    BoneCompilationSession *session = bone_compilation_create();
    if (session == NULL) {
        fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return NULL;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_path(session, path);
    BoneCompilationSummary summary;
    bool summarized = bone_compilation_summary(session, &summary);
    if (outcome == BONE_COMPILATION_SUCCEEDED && summarized) {
        if (summary.diagnostic_count != 0) {
            (void)bone_compilation_diagnostics_render_human(stderr, session);
        }
        return session;
    }
    if (side != NULL) fprintf(stderr, "bone: the %s side '%s' does not check\n", side, path);
    if (!summarized) {
        fputs("bone: compilation result is unavailable\n", stderr);
    } else if (outcome == BONE_COMPILATION_LOAD_FAILED) {
        fprintf(stderr, "bone: %s\n", bone_compilation_error(session));
    } else if (summary.diagnostic_count != 0) {
        bone_render_failure_diagnostics_human(session, path);
    } else {
        bone_render_resource_failure(session, path, false);
    }
    bone_compilation_free(session);
    return NULL;
}

static int bone_diff_command(const char *old_path, const char *new_path,
    BoneContractDiffSource source, bool compare_behavior, uint64_t seed) {
    BoneCompilationSession *old_session = bone_compile_checked(old_path, "old");
    BoneCompilationSession *new_session = bone_compile_checked(new_path, "new");
    int result = 1;
    if (old_session != NULL && new_session != NULL) {
        if (bone_compilation_contract_diff_render(stdout, old_session, new_session, source,
            compare_behavior, seed)) result = 0;
        else fputs("bone: cannot construct contract delta\n", stderr);
    }
    bone_compilation_free(old_session);
    bone_compilation_free(new_session);
    return result;
}

static int bone_show_command(const char *path, const char *target) {
    BoneCompilationSession *session = bone_compile_checked(path, NULL);
    if (session == NULL) return 1;
    BoneShowOutcome outcome = bone_compilation_show_render(stdout, stderr, session, target);
    bone_compilation_free(session);
    if (outcome == BONE_SHOW_NO_MEMORY) fputs("bone: cannot construct declaration view\n", stderr);
    return outcome == BONE_SHOW_PRINTED ? 0 : 1;
}

static int bone_patch_command(const char *path, const char *patch_path, bool dry_run,
    bool check_behavior, bool accept_broken, uint64_t seed) {
    struct stat operand_status;
    if (lstat(path, &operand_status) == 0 && S_ISLNK(operand_status.st_mode)) {
        fprintf(stderr, "bone: refusing to patch symbolic link '%s'\n", path);
        return 1;
    }
    bool from_stdin = strcmp(patch_path, "-") == 0;
    FILE *stream = from_stdin ? stdin : fopen(patch_path, "rb");
    if (stream == NULL) {
        fprintf(stderr, "bone: cannot open patch '%s': %s\n", patch_path, strerror(errno));
        return 1;
    }
    char *patch = NULL;
    size_t patch_length = 0;
    bool read = bone_patch_read_stream(stream, &patch, &patch_length);
    if (!from_stdin) (void)fclose(stream);
    if (!read) {
        fprintf(stderr, "bone: cannot read patch '%s'\n", patch_path);
        return 1;
    }
    BonePackage package;
    BoneDiagnostics diagnostics;
    char load_error[512];
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    int result = 1;
    BonePatchResult patched;
    bone_patch_result_init(&patched);
    BoneRewrite *rewrites = NULL;
    if (!bone_package_load(&package, path, &diagnostics, load_error, sizeof(load_error))) {
        fprintf(stderr, "bone: %s\n", load_error);
        goto done;
    }
    BonePatchStatus status = bone_patch_apply(&package, patch, patch_length,
        from_stdin ? "<stdin>" : patch_path, dry_run, check_behavior, seed, &patched, stderr);
    if (status != BONE_PATCH_APPLIED) {
        result = status == BONE_PATCH_SYNTAX_ERROR ? 2 : 1;
        goto done;
    }
    if (patched.broken != NULL && !accept_broken) {
        (void)fwrite(patched.output, 1, patched.output_length, stdout);
        (void)fflush(stdout);
        fprintf(stderr, "bone: patch rejected: it breaks the contract of %s "
            "(--accept-broken writes it anyway); nothing was written\n", patched.broken);
        goto done;
    }
    if (!dry_run) {
        rewrites = calloc(package.file_count + 1, sizeof(*rewrites));
        if (rewrites == NULL) {
            fputs("bone: out of memory while preparing patch writes\n", stderr);
            goto done;
        }
        for (size_t index = 0; index < package.file_count; ++index) {
            const char *file_path = package.files[index].path;
            BoneRewrite *rewrite = &rewrites[index];
            if (lstat(file_path, &rewrite->loaded_status) != 0
                || !S_ISREG(rewrite->loaded_status.st_mode)) {
                fprintf(stderr, "bone: cannot rewrite '%s'; nothing was written\n", file_path);
                goto done;
            }
            const BoneSource *source = &package.files[index].source;
            const char *text = patched.texts[index] != NULL ? patched.texts[index] : source->text;
            rewrite->path = file_path;
            rewrite->original = source->text;
            rewrite->original_length = source->length;
            rewrite->rewritten = text;
            rewrite->rewritten_length = strlen(text);
        }
        if (!bone_format_write_transaction(rewrites, package.file_count)) goto done;
    }
    (void)fwrite(patched.output, 1, patched.output_length, stdout);
    result = 0;
done:
    free(rewrites);
    bone_patch_result_free(&patched);
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
    free(patch);
    return result;
}

/* bone merge [--dry-run] <base> <ours> <theirs> -o <output-directory> */
static int bone_merge_command(int argc, char **argv) {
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
        fputs("bone: merge accepts [--dry-run], a base, an ours and a theirs source file or "
            "package directory, and -o <output-directory>\n", stderr);
        return 2;
    }
    return bone_merge_packages(operands[0], operands[1], operands[2], output, dry_run,
        stdout, stderr);
}

static int bone_main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("bone 0.1.0-dev \xc2\xb7 bad to the bone");
        return 0;
    }
    if (argc < 3) {
        bone_print_usage(stderr);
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
                fprintf(stderr, "bone: unknown option '%s'\n", argv[index]);
                return 2;
            } else if (path != NULL) {
                fputs("bone: fmt accepts one source file or package directory\n", stderr);
                return 2;
            } else {
                path = argv[index];
            }
        }
        if (check && to_stdout) {
            fputs("bone: fmt --check and --stdout are mutually exclusive\n", stderr);
            return 2;
        }
        if (path == NULL) {
            bone_print_usage(stderr);
            return 2;
        }
        return bone_fmt_path(path, check, to_stdout);
    }

    if (strcmp(argv[1], "run") == 0) {
        bool json = false;
        bool wasm = false;
        bool arguments_started = false;
        const char *path = NULL;
        const char *arguments[BONE_RUN_INPUT_LIMIT];
        size_t argument_count = 0;
        size_t argument_bytes = 0;
        BoneRunConfiguration configuration[BONE_RUN_INPUT_LIMIT];
        size_t configuration_count = 0;
        size_t configuration_bytes = 0;
        BoneRunDirectory directories[BONE_RUN_INPUT_LIMIT];
        size_t directory_count = 0;
        BoneRunLimits limits = bone_run_default_limits();
        for (int index = 2; index < argc; ++index) {
            const char *current = argv[index];
            int limit_option = arguments_started
                ? 0 : bone_run_parse_limit_option(current, &limits);
            if (limit_option < 0) return 2;
            if (limit_option > 0) continue;
            if (arguments_started) {
                size_t length = strlen(current);
                if (argument_count == BONE_RUN_INPUT_LIMIT
                    || length > BONE_RUN_INPUT_BYTE_LIMIT - argument_bytes) {
                    fputs("bone: application argument limit exceeded\n", stderr);
                    return 2;
                }
                arguments[argument_count++] = current;
                argument_bytes += length;
            } else if (strcmp(current, "--") == 0) {
                if (path == NULL) {
                    fputs("bone: run requires a source path before '--'\n", stderr);
                    return 2;
                }
                arguments_started = true;
            } else if (strcmp(current, "--diagnostic-format=json") == 0) {
                json = true;
            } else if (strcmp(current, "--diagnostic-format=human") == 0) {
                json = false;
            } else if (strcmp(current, "--wasm") == 0) {
                wasm = true;
            } else if (strcmp(current, "-O") == 0) {
                /* It names an optimizer, and there is none yet. */
                fputs("bone: -O: there is no optimizer yet\n", stderr);
                return 2;
            } else if (strncmp(current, "--config=", 9) == 0) {
                const char *entry = current + 9;
                const char *equal = strchr(entry, '=');
                if (equal == NULL || equal == entry) {
                    fputs("bone: --config requires a non-empty KEY=VALUE\n", stderr);
                    return 2;
                }
                size_t key_length = (size_t)(equal - entry);
                size_t value_length = strlen(equal + 1);
                if (configuration_count == BONE_RUN_INPUT_LIMIT
                    || key_length > BONE_RUN_INPUT_BYTE_LIMIT - configuration_bytes
                    || value_length > BONE_RUN_INPUT_BYTE_LIMIT
                        - configuration_bytes - key_length) {
                    fputs("bone: application configuration limit exceeded\n", stderr);
                    return 2;
                }
                for (size_t prior = 0; prior < configuration_count; ++prior) {
                    if (configuration[prior].key_length == key_length
                        && memcmp(configuration[prior].key, entry, key_length) == 0) {
                        fputs("bone: duplicate application configuration key\n", stderr);
                        return 2;
                    }
                }
                configuration[configuration_count++] = (BoneRunConfiguration){
                    .key = entry,
                    .key_length = key_length,
                    .value = equal + 1,
                    .value_length = value_length,
                };
                configuration_bytes += key_length + value_length;
            } else if (strncmp(current, "--dir=", 6) == 0) {
                const char *entry = current + 6;
                const char *equal = strchr(entry, '=');
                if (equal == NULL || equal == entry || equal[1] == '\0') {
                    fputs("bone: --dir requires a non-empty NAME=PATH\n", stderr);
                    return 2;
                }
                if (directory_count == BONE_RUN_INPUT_LIMIT) {
                    fputs("bone: application directory limit exceeded\n", stderr);
                    return 2;
                }
                directories[directory_count++] = (BoneRunDirectory){
                    .name = entry,
                    .name_length = (size_t)(equal - entry),
                    .path = equal + 1,
                };
            } else if (current[0] == '-') {
                fprintf(stderr, "bone: unknown option '%s'\n", current);
                return 2;
            } else if (path != NULL) {
                fputs("bone: run accepts one source file or package directory before '--'\n",
                    stderr);
                return 2;
            } else {
                path = current;
            }
        }
        if (path == NULL) {
            bone_print_usage(stderr);
            return 2;
        }
        BoneRunHost host = {
            .json = json,
            .wasm = wasm,
            .arguments = arguments,
            .argument_count = argument_count,
            .configuration = configuration,
            .configuration_count = configuration_count,
            .directories = directories,
            .directory_count = directory_count,
            .files = bone_host_files_create(),
        };
        if (host.files == NULL) {
            return bone_cli_infrastructure_failure(path, json,
                "cannot construct application host inputs");
        }
        if (configuration_count != 0) {
            host.configuration_values = calloc(
                configuration_count, sizeof(*host.configuration_values));
        }
        if (configuration_count != 0 && host.configuration_values == NULL) {
            bone_host_files_free(host.files);
            return bone_cli_infrastructure_failure(path, json,
                "cannot construct application host inputs");
        }
        for (size_t index = 0; index < configuration_count; ++index) {
            host.configuration_values[index] = (BoneHostValue){
                .kind = BONE_HOST_VALUE_TEXT,
                .as.text = {
                    .bytes = configuration[index].value,
                    .length = configuration[index].value_length,
                },
            };
        }
        BoneRunTask task = {
            .path = path,
            .json = json,
            .host = &host,
            .limits = &limits,
        };
        int result = bone_run_task_execute(&task);
        free(host.console.bytes);
        free(host.error_console.bytes);
        free(host.configuration_values);
        bone_host_files_free(host.files);
        return result;
    }

    if (strcmp(argv[1], "contracts") == 0) {
        bool json = false;
        bool stats = false;
        bool evidence = false;
        uint64_t seed = 0;
        const char *path = NULL;
        /* Every operand after the package is a target; they are gathered in
           argv from argv[2], which parsing has passed by then. */
        BoneContractViewOptions options = {.targets = (const char *const *)argv + 2};
        for (int index = 2; index < argc; ++index) {
            int seed_status = bone_seed_option(argc, argv, &index, &seed);
            if (seed_status == 2) return 2;
            if (seed_status == 1) continue;
            if (strcmp(argv[index], "--all") == 0) options.all = true;
            else if (strcmp(argv[index], "--calls") == 0) options.calls = true;
            else if (strcmp(argv[index], "--stats") == 0) stats = true;
            else if (strcmp(argv[index], "--targets") == 0) options.headers = true;
            else if (strcmp(argv[index], "--evidence") == 0) evidence = true;
            else if (strcmp(argv[index], "--diagnostic-format=json") == 0) json = true;
            else if (strcmp(argv[index], "--diagnostic-format=human") == 0) json = false;
            else if (argv[index][0] == '-') {
                fprintf(stderr, "bone: unknown option '%s'\n", argv[index]);
                return 2;
            } else if (path == NULL) {
                path = argv[index];
            } else {
                argv[2 + options.target_count++] = argv[index];
            }
        }
        if (path == NULL) {
            bone_print_usage(stderr);
            return 2;
        }
        if (options.all && options.target_count != 0) {
            fputs("bone: contracts --all shows every declaration; it takes no targets\n", stderr);
            return 2;
        }
        if (options.calls && options.target_count == 0) {
            fputs("bone: contracts --calls needs a target\n", stderr);
            return 2;
        }
        return bone_contracts_path(path, json, options, stats, evidence, seed);
    }

    if (strcmp(argv[1], "patch") == 0) {
        bool dry_run = false;
        bool check_behavior = true;
        bool accept_broken = false;
        uint64_t seed = 0;
        int operand = 2;
        for (; operand < argc; ++operand) {
            int seed_status = bone_seed_option(argc, argv, &operand, &seed);
            if (seed_status == 2) return 2;
            if (seed_status == 1) continue;
            if (strcmp(argv[operand], "--dry-run") == 0) dry_run = true;
            else if (strcmp(argv[operand], "--no-behavior") == 0) check_behavior = false;
            else if (strcmp(argv[operand], "--accept-broken") == 0) accept_broken = true;
            else break;
        }
        if (argc != operand + 2 || argv[operand][0] == '-'
            || (argv[operand + 1][0] == '-' && argv[operand + 1][1] != '\0')) {
            fputs("bone: patch accepts [--dry-run], [--no-behavior], [--accept-broken], [--seed N], one "
                "source file or package directory, and one patch file or '-'\n", stderr);
            return 2;
        }
        return bone_patch_command(argv[operand], argv[operand + 1], dry_run, check_behavior,
            accept_broken, seed);
    }

    if (strcmp(argv[1], "merge") == 0) return bone_merge_command(argc, argv);
    if (strcmp(argv[1], "merge-file") == 0) {
        if ((argc != 5 && argc != 6) || argv[2][0] == '-' || argv[3][0] == '-'
            || argv[4][0] == '-') {
            fputs("bone: merge-file accepts a base, an ours and a theirs file and an optional "
                "path label\n", stderr);
            return 2;
        }
        return bone_merge_file(argv[2], argv[3], argv[4], argc == 6 ? argv[5] : NULL, stderr);
    }

    if (strcmp(argv[1], "diff") == 0) {
        BoneContractDiffSource source = BONE_DIFF_SOURCE_WHERE_NEEDED;
        bool compare_behavior = true;
        uint64_t seed = 0;
        int first = 2;
        for (; first < argc; ++first) {
            int seed_status = bone_seed_option(argc, argv, &first, &seed);
            if (seed_status == 2) return 2;
            if (seed_status == 1) continue;
            if (strcmp(argv[first], "--no-source") == 0) source = BONE_DIFF_SOURCE_NONE;
            else if (strcmp(argv[first], "--source") == 0) source = BONE_DIFF_SOURCE_ALL;
            else if (strcmp(argv[first], "--no-behavior") == 0) compare_behavior = false;
            else break;
        }
        if (argc != first + 2 || (argv[first][0] == '-' && argv[first][1] != '\0')
            || argv[first + 1][0] == '-') {
            fputs("bone: diff accepts --source, --no-source, --no-behavior, --seed N and exactly an old and a new "
                "source file or package directory\n", stderr);
            return 2;
        }
        return bone_diff_command(argv[first], argv[first + 1], source, compare_behavior, seed);
    }

    if (strcmp(argv[1], "show") == 0) {
        if (argc != 4 || (argv[2][0] == '-' && argv[2][1] != '\0')) {
            fputs("bone: show accepts exactly one source file or package directory and one "
                "target\n", stderr);
            return 2;
        }
        return bone_show_command(argv[2], argv[3]);
    }

    if (strcmp(argv[1], "inspect") == 0) {
        if (argc == 4 && strcmp(argv[2], "--diagnostics") == 0 && argv[3][0] != '-') {
            return bone_check_path_in_c(argv[3], true);
        }
        if (argc == 4 && strcmp(argv[2], "--format") == 0 && argv[3][0] != '-') {
            return bone_format_path_in_c(argv[3]);
        }
        int ir_text = argc == 4 && strcmp(argv[2], "--ir") == 0 ? 1
            : argc == 4 && strcmp(argv[2], "--ir-all") == 0 ? 2 : 0;
        if ((argc != 3 && ir_text == 0) || argv[argc - 1][0] == '-') {
            fputs("bone: inspect accepts exactly one source file or package directory\n", stderr);
            return 2;
        }
        return bone_inspect_path(argv[argc - 1], ir_text);
    }

    bool testing = strcmp(argv[1], "test") == 0;
    if (!testing && strcmp(argv[1], "check") != 0) {
        bone_print_usage(stderr);
        return 2;
    }

    bool json = false;
    bool wasm = false;
    const char *path = NULL;
    BoneRunLimits limits = bone_run_default_limits();
    for (int index = 2; index < argc; ++index) {
        int limit_option = testing ? bone_run_parse_limit_option(argv[index], &limits) : 0;
        if (limit_option < 0) return 2;
        if (limit_option > 0) continue;
        if (testing && strcmp(argv[index], "--wasm") == 0) {
            wasm = true;
        } else if (testing && strcmp(argv[index], "-O") == 0) {
            fputs("bone: -O: there is no optimizer yet\n", stderr);
            return 2;
        } else if (strcmp(argv[index], "--diagnostic-format=json") == 0) {
            json = true;
        } else if (strcmp(argv[index], "--diagnostic-format=human") == 0) {
            json = false;
        } else if (argv[index][0] == '-') {
            fprintf(stderr, "bone: unknown option '%s'\n", argv[index]);
            return 2;
        } else if (path != NULL) {
            fprintf(stderr, "bone: %s accepts one source file or package directory\n",
                testing ? "test" : "check");
            return 2;
        } else {
            path = argv[index];
        }
    }
    if (path == NULL) {
        bone_print_usage(stderr);
        return 2;
    }
    if (testing) {
        BoneRunTask task = {
            .testing = true, .wasm = wasm, .path = path, .json = json,
            .limits = &limits,
        };
        return bone_run_task_execute(&task);
    }
    return bone_check_path(path, json);
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "build") == 0) {
        return bone_wasm_cli_build(argc, argv);
    }
    int result = bone_main(argc, argv);
    bool output_failed = fflush(stdout) == EOF || ferror(stdout) != 0;
    return output_failed ? 1 : result;
}
