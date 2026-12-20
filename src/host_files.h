#ifndef BONE_HOST_FILES_H
#define BONE_HOST_FILES_H

#include "bone/compilation.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The directories `bone run` grants with --dir=NAME=PATH: the operations of
 * the prelude's ReadDirectory and Directory (specification, "Files and
 * directories"), served the same way to the interpreter and to a module.
 *
 * Every capability is a handle: a root's is the position of its entry
 * parameter plus 1, as for every host capability, and a capability an
 * operation mints gets the next free handle from 2^32 up, so the two never
 * meet. A path is resolved one component at a time from the root's
 * descriptor with openat and O_NOFOLLOW, so no symbolic link below a root is
 * ever followed.
 */
typedef struct BoneHostFiles BoneHostFiles;

BoneHostFiles *bone_host_files_create(void);
void bone_host_files_free(BoneHostFiles *files);

/*
 * Opens the directory at path, following symbolic links, as the root with
 * this handle, given as capability ("ReadDirectory" or "Directory"). False
 * when it is not a directory the host can open; *reason then says why.
 */
bool bone_host_files_open_root(BoneHostFiles *files, uint64_t handle, const char *capability,
    const char *path, const char **reason);

/*
 * As bone_host_files_open_root, but the directories on the way to a path,
 * and the directory entries lists, may be symbolic links, which are
 * followed: for a root the host grants itself, such as the sources `bone
 * build` reads, not for one a program is given.
 */
bool bone_host_files_open_followed_root(BoneHostFiles *files, uint64_t handle,
    const char *capability, const char *path, const char **reason);

/*
 * An in-memory directory as the root with this handle, as host/bone.mjs
 * grants a Map: count files, each a path (as valid_path requires, not "")
 * and its bytes, which must outlive files. The directories on the way to a
 * file are there too. What a program writes there stays in memory; read it
 * with bone_host_files_memory_file.
 */
bool bone_host_files_memory_root(BoneHostFiles *files, uint64_t handle, const char *capability,
    const char *const *paths, const uint8_t *const *contents, const size_t *lengths,
    size_t count, const char **reason);

/* The file at path in the in-memory root with this handle: false when there
   is none. The bytes last until the next operation writes it. */
bool bone_host_files_memory_file(const BoneHostFiles *files, uint64_t handle, const char *path,
    const uint8_t **bytes, size_t *length);

/* What the handle was given as, a root or a minted capability, or NULL when
   the host gave no such handle. */
const char *bone_host_files_capability(const BoneHostFiles *files, uint64_t handle);

/* One operation of ReadDirectory or Directory. */
typedef struct {
    /* "ReadDirectory" or "Directory". */
    const char *capability;
    const char *operation;
    /* Its parameters, each a Text or Bytes. */
    size_t parameter_count;
    /* Whether it fails with FileError, the one error type of its row. */
    bool fails;
    /* The capability it mints, or NULL when it returns data. */
    const char *mints;
    /* Called with the BoneHostFiles as context. */
    BoneHostOperation callback;
} BoneHostFileOperation;

const BoneHostFileOperation *bone_host_file_operations(size_t *count);

#endif
