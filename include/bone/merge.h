#ifndef BONE_MERGE_H
#define BONE_MERGE_H

#include <stdbool.h>
#include <stdio.h>

/*
 * Declaration-level three-way merge (`bone merge`, `bone merge-file`).
 *
 * Top-level declarations of base, ours and theirs are matched by identity
 * (the @stable token when declared, else kind, module and name, as `bone diff`
 * matches them) and compared by their formatter-normalized text, including
 * attached `///` doc comments:
 *
 *   - changed on one side only: that side's text; changed identically on both
 *     sides: that text; added on one side: added; removed on one side and
 *     unchanged on the other: removed;
 *   - changed differently on both sides, removed on one side and changed on the
 *     other, or added on both sides with different text: a conflict.
 *
 * Placement follows ours' files and declaration order. A declaration supplied
 * only by theirs (added, or moved by theirs to another file) goes after the
 * nearest declaration that precedes it in theirs and is in the same file of
 * the result, else at the end of that file (created when ours lacks it). The
 * set of `use` lines of each file is merged three-way; module lines must agree.
 * Comments outside declarations are anchored to the declaration that follows
 * them (or to the file header or end) and come from ours unless only theirs
 * changed them.
 */

/* Exit statuses of both commands. */
enum {
    BONE_MERGE_EXIT_MERGED = 0,
    BONE_MERGE_EXIT_CONFLICT = 1,
    BONE_MERGE_EXIT_USAGE = 2,
};

/*
 * Package mode. Each input is a .bone file or a package directory (all three
 * of the same kind). Compiles all three; merges; compiles the merged package
 * from memory; when it checks, writes it to output (a directory that does not
 * exist yet, an empty directory, or ours' own package directory) unless
 * dry_run, and reports the merge and the contract delta base -> merged on out.
 * Conflicts are reported on out; check failures and other problems on errors.
 * output may be NULL only with dry_run. Returns an exit status: 0 merged,
 * 1 conflict, failed check or I/O failure, 2 invalid arguments.
 */
int bone_merge_packages(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *output,
    bool dry_run,
    FILE *out,
    FILE *errors
);

/*
 * Single-file mode for a git merge driver: parse-only, no package check.
 * Overwrites ours with the merged file (formatted when clean; with
 * declaration-granularity conflict markers otherwise). label names the file in
 * messages (git's %P) and may be NULL. Returns 0 clean, 1 conflicts (summary on
 * errors), 2 when an input does not parse or cannot be read or written.
 */
int bone_merge_file(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *label,
    FILE *errors
);

#endif
