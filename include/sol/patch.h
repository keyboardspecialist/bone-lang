#ifndef SOL_PATCH_H
#define SOL_PATCH_H

#include "sol/package.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Semantic patches: declaration-level edits addressed by identity.
 *
 *   sol-patch 1
 *
 *   replace <target>
 *   base fp:<16 hex digits>
 *   <<<
 *   <new declaration source, literal>
 *   >>>
 *
 *   add <module.path>
 *   [in <relative/path.sol>]
 *   [after <target>]
 *   <<<
 *   <one or more declarations>
 *   >>>
 *
 *   remove <target>
 *   base fp:<16 hex digits>
 *
 * Targets are those of `sol show`. The fingerprint is the one `sol show` and
 * `sol contracts --targets` print.
 */

typedef enum {
    SOL_PATCH_APPLIED,
    /* The patch text is malformed; nothing was examined further. */
    SOL_PATCH_SYNTAX_ERROR,
    /* The package does not check, a target is stale or missing, an operation
       is invalid, or the patched package does not check. */
    SOL_PATCH_REJECTED,
    SOL_PATCH_NO_MEMORY,
} SolPatchStatus;

typedef struct {
    /* Per package file: the new owned text, or NULL when unchanged. */
    char **texts;
    size_t file_count;
    /* Owned report: one line per operation and per written file, then the
       contract delta between the old and new package as `sol diff
       --no-source` prints it, or `sol diff --no-source --no-behavior`. */
    char *output;
    size_t output_length;
    /* Owned: the functions, separated by ", ", that broke a contract on an
       input the old version did not break it on in the same way; NULL when
       there are none or the behavior was not checked. */
    char *broken;
} SolPatchResult;

void sol_patch_result_init(SolPatchResult *result);
void sol_patch_result_free(SolPatchResult *result);

/*
 * Applies a patch to a loaded package entirely in memory: checks the package,
 * resolves every target and verifies every base fingerprint, splices the
 * operations into the files by declaration span, formats the changed files
 * and checks the patched package. Nothing is written; on success result holds
 * the new file texts for the caller to write. Problems are reported on
 * errors, naming patch_name and line numbers. dry_run only changes the
 * wording of the file lines in the report. check_behavior runs the functions
 * the patch changes, adds or affects, as `sol diff` does: whether each one
 * honors its contract and behaves as before is reported, and the functions
 * that newly break a contract are named in result->broken for the caller to
 * decide on. seed chooses the generated inputs, as for sol_behavior_open.
 */
SolPatchStatus sol_patch_apply(
    const SolPackage *package,
    const char *patch,
    size_t patch_length,
    const char *patch_name,
    bool dry_run,
    bool check_behavior,
    uint64_t seed,
    SolPatchResult *result,
    FILE *errors
);

/* Reads a whole stream into an owned NUL-terminated buffer. */
bool sol_patch_read_stream(FILE *stream, char **text, size_t *length);

#endif
