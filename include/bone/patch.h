#ifndef BONE_PATCH_H
#define BONE_PATCH_H

#include "bone/package.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Semantic patches: declaration-level edits addressed by identity.
 *
 *   bone-patch 1
 *
 *   replace <target>
 *   base fp:<16 hex digits>
 *   <<<
 *   <new declaration source, literal>
 *   >>>
 *
 *   add <module.path>
 *   [in <relative/path.bone>]
 *   [after <target>]
 *   <<<
 *   <one or more declarations>
 *   >>>
 *
 *   remove <target>
 *   base fp:<16 hex digits>
 *
 * Targets are those of `bone show`. The fingerprint is the one `bone show` and
 * `bone contracts --targets` print.
 */

typedef enum {
    BONE_PATCH_APPLIED,
    /* The patch text is malformed; nothing was examined further. */
    BONE_PATCH_SYNTAX_ERROR,
    /* The package does not check, a target is stale or missing, an operation
       is invalid, or the patched package does not check. */
    BONE_PATCH_REJECTED,
    BONE_PATCH_NO_MEMORY,
} BonePatchStatus;

typedef struct {
    /* Per package file: the new owned text, or NULL when unchanged. */
    char **texts;
    size_t file_count;
    /* Owned report: one line per operation and per written file, then the
       contract delta between the old and new package as `bone diff
       --no-source` prints it, or `bone diff --no-source --no-behavior`. */
    char *output;
    size_t output_length;
    /* Owned: the functions, separated by ", ", that broke a contract on an
       input the old version did not break it on in the same way; NULL when
       there are none or the behavior was not checked. */
    char *broken;
} BonePatchResult;

void bone_patch_result_init(BonePatchResult *result);
void bone_patch_result_free(BonePatchResult *result);

/*
 * Applies a patch to a loaded package entirely in memory: checks the package,
 * resolves every target and verifies every base fingerprint, splices the
 * operations into the files by declaration span, formats the changed files
 * and checks the patched package. Nothing is written; on success result holds
 * the new file texts for the caller to write. Problems are reported on
 * errors, naming patch_name and line numbers. dry_run only changes the
 * wording of the file lines in the report. check_behavior runs the functions
 * the patch changes, adds or affects, as `bone diff` does: whether each one
 * honors its contract and behaves as before is reported, and the functions
 * that newly break a contract are named in result->broken for the caller to
 * decide on. seed chooses the generated inputs, as for bone_behavior_open.
 */
BonePatchStatus bone_patch_apply(
    const BonePackage *package,
    const char *patch,
    size_t patch_length,
    const char *patch_name,
    bool dry_run,
    bool check_behavior,
    uint64_t seed,
    BonePatchResult *result,
    FILE *errors
);

/* Reads a whole stream into an owned NUL-terminated buffer. */
bool bone_patch_read_stream(FILE *stream, char **text, size_t *length);

#endif
