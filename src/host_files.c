#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "host_files.h"

#include "bone/interpreter.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Reading a longer file fails with FileError.too_large. */
#define FILE_SIZE_LIMIT ((off_t)64 * 1024 * 1024)

/* The variants of the prelude's FileError and EntryKind, in declaration order. */
enum {
    NOT_FOUND, ALREADY_EXISTS, NOT_A_FILE, NOT_A_DIRECTORY, SYMBOLIC_LINK, DENIED,
    TOO_LARGE, OTHER,
};
enum { KIND_FILE, KIND_DIRECTORY, KIND_LINK, KIND_OTHER };

/* Minted handles start here, above every entry parameter's handle. */
#define FIRST_MINTED_HANDLE ((uint64_t)1 << 32)

/* A file or directory of an in-memory root, by its path below the root. */
typedef struct {
    char *path;
    /* The given bytes, or owned ones the program wrote. */
    const uint8_t *bytes;
    uint8_t *owned;
    size_t length;
    bool directory;
} MemoryEntry;

/* An in-memory root, shared by the capabilities minted from it. */
typedef struct {
    MemoryEntry *entries;
    size_t count;
    size_t capacity;
} Memory;

typedef struct {
    uint64_t handle;
    /* "ReadDirectory" or "Directory": what the handle was given as. */
    const char *capability;
    /* The root's descriptor, shared by the capabilities minted from it; -1
       for an in-memory root. */
    int fd;
    bool owns_fd;
    /* Whether the directories on the way to a path may be symbolic links. */
    bool follow;
    /* An in-memory root's files, owned by the root itself. */
    Memory *memory;
    bool owns_memory;
    /* The directory's path below the root's, "" for the root itself. */
    char *prefix;
} Directory;

struct BoneHostFiles {
    Directory *directories;
    size_t count;
    size_t capacity;
    uint64_t next_handle;
    /* What the last operation's result refers to, released by the next one. */
    void **scratch;
    size_t scratch_count;
    size_t scratch_capacity;
};

BoneHostFiles *bone_host_files_create(void) {
    BoneHostFiles *files = calloc(1, sizeof(BoneHostFiles));
    if (files != NULL) files->next_handle = FIRST_MINTED_HANDLE;
    return files;
}

static void scratch_release(BoneHostFiles *files) {
    for (size_t index = 0; index < files->scratch_count; ++index) free(files->scratch[index]);
    files->scratch_count = 0;
}

static void memory_free(Memory *memory) {
    if (memory == NULL) return;
    for (size_t index = 0; index < memory->count; ++index) {
        free(memory->entries[index].path);
        free(memory->entries[index].owned);
    }
    free(memory->entries);
    free(memory);
}

void bone_host_files_free(BoneHostFiles *files) {
    if (files == NULL) return;
    for (size_t index = 0; index < files->count; ++index) {
        if (files->directories[index].owns_fd) (void)close(files->directories[index].fd);
        if (files->directories[index].owns_memory) memory_free(files->directories[index].memory);
        free(files->directories[index].prefix);
    }
    scratch_release(files);
    free(files->scratch);
    free(files->directories);
    free(files);
}

/* Storage for the current result; NULL when memory runs out. */
static void *scratch(BoneHostFiles *files, size_t size) {
    if (files->scratch_count == files->scratch_capacity) {
        size_t capacity = files->scratch_capacity == 0 ? 16 : files->scratch_capacity * 2;
        void **grown = realloc(files->scratch, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        files->scratch = grown;
        files->scratch_capacity = capacity;
    }
    void *block = calloc(1, size == 0 ? 1 : size);
    if (block != NULL) files->scratch[files->scratch_count++] = block;
    return block;
}

static bool add_directory(BoneHostFiles *files, Directory directory) {
    if (files->count == files->capacity) {
        size_t capacity = files->capacity == 0 ? 4 : files->capacity * 2;
        Directory *grown = realloc(files->directories, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        files->directories = grown;
        files->capacity = capacity;
    }
    files->directories[files->count++] = directory;
    return true;
}

static bool open_root(BoneHostFiles *files, uint64_t handle, const char *capability,
    const char *path, bool follow, const char **reason) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        *reason = errno == ENOENT ? "no such directory"
            : errno == ENOTDIR ? "not a directory" : "cannot open the directory";
        return false;
    }
    char *prefix = calloc(1, 1);
    if (prefix == NULL || !add_directory(files, (Directory){
            .handle = handle, .capability = capability, .fd = fd, .owns_fd = true,
            .follow = follow, .prefix = prefix})) {
        free(prefix);
        (void)close(fd);
        *reason = "out of memory";
        return false;
    }
    return true;
}

bool bone_host_files_open_root(BoneHostFiles *files, uint64_t handle, const char *capability,
    const char *path, const char **reason) {
    return open_root(files, handle, capability, path, false, reason);
}

bool bone_host_files_open_followed_root(BoneHostFiles *files, uint64_t handle,
    const char *capability, const char *path, const char **reason) {
    return open_root(files, handle, capability, path, true, reason);
}

static MemoryEntry *memory_add(Memory *memory, const char *path, size_t length) {
    if (memory->count == memory->capacity) {
        size_t capacity = memory->capacity == 0 ? 8 : memory->capacity * 2;
        MemoryEntry *grown = realloc(memory->entries, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        memory->entries = grown;
        memory->capacity = capacity;
    }
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, path, length);
    copy[length] = '\0';
    MemoryEntry *entry = &memory->entries[memory->count++];
    *entry = (MemoryEntry){.path = copy};
    return entry;
}

bool bone_host_files_memory_root(BoneHostFiles *files, uint64_t handle, const char *capability,
    const char *const *paths, const uint8_t *const *contents, const size_t *lengths,
    size_t count, const char **reason) {
    Memory *memory = calloc(1, sizeof(*memory));
    char *prefix = calloc(1, 1);
    bool built = memory != NULL && prefix != NULL;
    for (size_t index = 0; built && index < count; ++index) {
        MemoryEntry *entry = memory_add(memory, paths[index], strlen(paths[index]));
        built = entry != NULL;
        if (built) {
            entry->bytes = contents[index];
            entry->length = lengths[index];
        }
    }
    if (!built || !add_directory(files, (Directory){
            .handle = handle, .capability = capability, .fd = -1, .memory = memory,
            .owns_memory = true, .prefix = prefix})) {
        memory_free(memory);
        free(prefix);
        *reason = "out of memory";
        return false;
    }
    return true;
}

static const Directory *find_directory(const BoneHostFiles *files, uint64_t handle) {
    for (size_t index = 0; index < files->count; ++index) {
        if (files->directories[index].handle == handle) return &files->directories[index];
    }
    return NULL;
}

const char *bone_host_files_capability(const BoneHostFiles *files, uint64_t handle) {
    const Directory *directory = find_directory(files, handle);
    return directory == NULL ? NULL : directory->capability;
}

bool bone_host_files_memory_file(const BoneHostFiles *files, uint64_t handle, const char *path,
    const uint8_t **bytes, size_t *length) {
    const Directory *directory = find_directory(files, handle);
    const Memory *memory = directory == NULL ? NULL : directory->memory;
    for (size_t index = 0; memory != NULL && index < memory->count; ++index) {
        const MemoryEntry *entry = &memory->entries[index];
        if (!entry->directory && strcmp(entry->path, path) == 0) {
            *bytes = entry->bytes;
            *length = entry->length;
            return true;
        }
    }
    return false;
}

/* Results */

static bool fail_host(BoneInterpreterHostFailure *failure, const char *message) {
    failure->bytes = message;
    failure->length = strlen(message);
    return false;
}

static bool out_of_memory(BoneInterpreterHostFailure *failure) {
    return fail_host(failure, "the host ran out of memory");
}

/* A copy of length bytes as a host text in the current scratch. */
static bool scratch_text(BoneHostFiles *files, const char *bytes, size_t length,
    BoneHostValue *value) {
    char *copy = scratch(files, length);
    if (copy == NULL) return false;
    if (length != 0) memcpy(copy, bytes, length);
    *value = (BoneHostValue){.kind = BONE_HOST_VALUE_TEXT, .as.text = {copy, length}};
    return true;
}

/* The operation fails with FileError.<variant>(path) or other(path, reason). */
static bool raise(BoneHostFiles *files, int variant, const BoneHostValue *path, int error,
    BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostValue *values = scratch(files, 3 * sizeof(*values));
    if (values == NULL || !scratch_text(files, path->as.text.bytes, path->as.text.length,
            &values[1])) return out_of_memory(failure);
    size_t count = 1;
    if (variant == OTHER) {
        const char *reason = strerror(error);
        if (!scratch_text(files, reason, strlen(reason), &values[2])) {
            return out_of_memory(failure);
        }
        count = 2;
    }
    values[0] = (BoneHostValue){.kind = BONE_HOST_VALUE_ENUM,
        .as.aggregate = {(size_t)variant, &values[1], count}};
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_FAILED, .as.failed = {1, &values[0]}};
    return true;
}

/* The FileError variant for an errno the operating system reported. */
static int variant_of(int error) {
    switch (error) {
        case ENOENT: return NOT_FOUND;
        case EEXIST: return ALREADY_EXISTS;
        case EISDIR: return NOT_A_FILE;
        case ENOTDIR: return NOT_A_DIRECTORY;
        /* O_NOFOLLOW on a symbolic link: ELOOP on Linux and macOS, EMLINK on
           FreeBSD, EFTYPE where it exists. */
        case ELOOP: case EMLINK:
#ifdef EFTYPE
        case EFTYPE:
#endif
            return SYMBOLIC_LINK;
        case EACCES: case EPERM: case EROFS: return DENIED;
        default: return OTHER;
    }
}

/* Why the name in the directory could not be opened as a directory. */
static int directory_variant(int directory, const char *name, int error) {
    struct stat status;
    if (error != ENOENT && error != EACCES && error != EPERM
        && fstatat(directory, name, &status, AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISLNK(status.st_mode)) return SYMBOLIC_LINK;
        if (!S_ISDIR(status.st_mode)) return NOT_A_DIRECTORY;
    }
    return variant_of(error);
}

static int kind_of(mode_t mode) {
    return S_ISREG(mode) ? KIND_FILE : S_ISDIR(mode) ? KIND_DIRECTORY
        : S_ISLNK(mode) ? KIND_LINK : KIND_OTHER;
}

/* Paths */

/*
 * A resolved path: the open directory that holds its last component, and that
 * component, "" when the path names the capability's directory itself.
 */
typedef struct {
    int parent;
    char *full;
    const char *last;
} Resolved;

/*
 * Opens every component of the capability's prefix and of path but the
 * last, each without following a symbolic link. -1 on success, else the
 * FileError variant, with *error the errno.
 */
static int resolve(const Directory *directory, const BoneHostValue *path,
    Resolved *resolved, int *error) {
    size_t prefix = strlen(directory->prefix);
    size_t length = path->as.text.length;
    *error = ENOMEM;
    resolved->parent = -1;
    resolved->full = malloc(prefix + 1 + length + 1);
    if (resolved->full == NULL) return OTHER;
    memcpy(resolved->full, directory->prefix, prefix);
    size_t used = prefix;
    if (prefix != 0 && length != 0) resolved->full[used++] = '/';
    if (length != 0) memcpy(resolved->full + used, path->as.text.bytes, length);
    resolved->full[used + length] = '\0';
    resolved->parent = openat(directory->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (resolved->parent < 0) {
        *error = errno;
        return variant_of(*error);
    }
    char *component = resolved->full;
    char *slash;
    while ((slash = strchr(component, '/')) != NULL) {
        *slash = '\0';
        int next = openat(resolved->parent, component,
            O_RDONLY | O_DIRECTORY | (directory->follow ? 0 : O_NOFOLLOW) | O_CLOEXEC);
        if (next < 0) {
            *error = errno;
            return directory_variant(resolved->parent, component, *error);
        }
        (void)close(resolved->parent);
        resolved->parent = next;
        component = slash + 1;
    }
    resolved->last = component;
    return -1;
}

static void resolved_free(Resolved *resolved) {
    if (resolved->parent >= 0) (void)close(resolved->parent);
    free(resolved->full);
}

/* The receiver and the path argument of an operation. */
static const Directory *receiver_of(BoneHostFiles *files, uint64_t receiver,
    const BoneHostValue *arguments, size_t argument_count, size_t parameter_count,
    BoneInterpreterHostFailure *failure) {
    scratch_release(files);
    const Directory *directory = find_directory(files, receiver);
    bool valid = argument_count == parameter_count;
    for (size_t index = 0; valid && index < argument_count; ++index) {
        valid = arguments[index].kind == BONE_HOST_VALUE_TEXT
            || arguments[index].kind == BONE_HOST_VALUE_BYTES;
    }
    if (directory == NULL || !valid) {
        (void)fail_host(failure, "a directory operation received an invalid argument");
        return NULL;
    }
    return directory;
}


/* In-memory roots */

/* The path below an in-memory root that path names from the directory, ""
   for the root itself; NULL when memory runs out. */
static char *memory_path(const Directory *directory, const BoneHostValue *path) {
    size_t prefix = strlen(directory->prefix);
    size_t length = path->as.text.length;
    char *full = malloc(prefix + 1 + length + 1);
    if (full == NULL) return NULL;
    memcpy(full, directory->prefix, prefix);
    size_t used = prefix;
    if (prefix != 0 && length != 0) full[used++] = '/';
    if (length != 0) memcpy(full + used, path->as.text.bytes, length);
    full[used + length] = '\0';
    return full;
}

/* What the first length bytes of full name: a kind, or -1 for nothing; an
   entry's file when it is one. A directory is one created, the root, or one
   on the way to an entry. */
static int memory_kind(const Memory *memory, const char *full, size_t length,
    MemoryEntry **file) {
    if (file != NULL) *file = NULL;
    if (length == 0) return KIND_DIRECTORY;
    int found = -1;
    for (size_t index = 0; index < memory->count; ++index) {
        MemoryEntry *entry = &memory->entries[index];
        if (strncmp(entry->path, full, length) != 0) continue;
        if (entry->path[length] == '\0') {
            if (!entry->directory && file != NULL) *file = entry;
            return entry->directory ? KIND_DIRECTORY : KIND_FILE;
        }
        if (entry->path[length] == '/') found = KIND_DIRECTORY;
    }
    return found;
}

/* -1 when every directory on the way to full is one, else the FileError
   variant. */
static int memory_parents(const Memory *memory, const char *full) {
    for (const char *slash = strchr(full, '/'); slash != NULL; slash = strchr(slash + 1, '/')) {
        int kind = memory_kind(memory, full, (size_t)(slash - full), NULL);
        if (kind < 0) return NOT_FOUND;
        if (kind != KIND_DIRECTORY) return NOT_A_DIRECTORY;
    }
    return -1;
}

static bool memory_read(BoneHostFiles *files, const Directory *directory,
    const BoneHostValue *arguments, BoneHostValue *result, BoneInterpreterHostFailure *failure,
    BoneHostValueKind kind) {
    char *full = memory_path(directory, &arguments[0]);
    if (full == NULL) return out_of_memory(failure);
    MemoryEntry *file = NULL;
    int variant = memory_parents(directory->memory, full);
    int found = variant < 0 ? memory_kind(directory->memory, full, strlen(full), &file) : -1;
    free(full);
    if (variant < 0 && found < 0) variant = NOT_FOUND;
    else if (variant < 0 && file == NULL) variant = NOT_A_FILE;
    else if (variant < 0 && file->length > (size_t)FILE_SIZE_LIMIT) variant = TOO_LARGE;
    if (variant >= 0) return raise(files, variant, &arguments[0], 0, result, failure);
    if (!scratch_text(files, (const char *)file->bytes, file->length, result)) {
        return out_of_memory(failure);
    }
    result->kind = kind;
    return true;
}

static bool memory_entries(BoneHostFiles *files, const Directory *directory,
    const BoneHostValue *arguments, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    const Memory *memory = directory->memory;
    char *full = memory_path(directory, &arguments[0]);
    if (full == NULL) return out_of_memory(failure);
    size_t length = strlen(full);
    int variant = memory_parents(memory, full);
    int found = variant < 0 ? memory_kind(memory, full, length, NULL) : -1;
    if (variant < 0 && found < 0) variant = NOT_FOUND;
    else if (variant < 0 && found != KIND_DIRECTORY) variant = NOT_A_DIRECTORY;
    /* At most one child per entry: its name, and its kind. */
    char **names = variant < 0 ? scratch(files, (memory->count + 1) * sizeof(*names)) : NULL;
    int *kinds = variant < 0 ? scratch(files, (memory->count + 1) * sizeof(*kinds)) : NULL;
    if (variant < 0 && (names == NULL || kinds == NULL)) {
        free(full);
        return out_of_memory(failure);
    }
    size_t count = 0;
    for (size_t index = 0; variant < 0 && index < memory->count; ++index) {
        const char *path = memory->entries[index].path;
        if (length != 0 && (strncmp(path, full, length) != 0 || path[length] != '/')) continue;
        const char *name = length == 0 ? path : path + length + 1;
        const char *end = strchr(name, '/');
        size_t size = end == NULL ? strlen(name) : (size_t)(end - name);
        int kind = end != NULL || memory->entries[index].directory ? KIND_DIRECTORY : KIND_FILE;
        size_t at = 0;
        while (at < count && (strlen(names[at]) != size || strncmp(names[at], name, size) != 0)) {
            ++at;
        }
        if (at < count) {
            if (kind == KIND_DIRECTORY) kinds[at] = kind;
            continue;
        }
        names[count] = scratch(files, size + 1);
        if (names[count] == NULL) {
            free(full);
            return out_of_memory(failure);
        }
        memcpy(names[count], name, size);
        kinds[count++] = kind;
    }
    free(full);
    if (variant >= 0) return raise(files, variant, &arguments[0], 0, result, failure);
    /* Sorted by name, as a directory's entries are. */
    for (size_t index = 1; index < count; ++index) {
        for (size_t at = index; at > 0 && strcmp(names[at - 1], names[at]) > 0; --at) {
            char *name = names[at];
            names[at] = names[at - 1];
            names[at - 1] = name;
            int kind = kinds[at];
            kinds[at] = kinds[at - 1];
            kinds[at - 1] = kind;
        }
    }
    BoneHostValue *items = scratch(files, (3 * count + 1) * sizeof(*items));
    if (items == NULL) return out_of_memory(failure);
    BoneHostValue *fields = items + count;
    for (size_t index = 0; index < count; ++index) {
        fields[2 * index] = (BoneHostValue){.kind = BONE_HOST_VALUE_TEXT,
            .as.text = {names[index], strlen(names[index])}};
        fields[2 * index + 1] = (BoneHostValue){.kind = BONE_HOST_VALUE_ENUM,
            .as.aggregate = {(size_t)kinds[index], NULL, 0}};
        items[index] = (BoneHostValue){.kind = BONE_HOST_VALUE_RECORD,
            .as.aggregate = {0, &fields[2 * index], 2}};
    }
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_LIST, .as.aggregate = {0, items, count}};
    return true;
}

/* As path_kind, in memory. */
static int memory_path_kind(BoneHostFiles *files, const Directory *directory,
    const BoneHostValue *arguments, BoneHostValue *result, BoneInterpreterHostFailure *failure,
    bool *failed) {
    char *full = memory_path(directory, &arguments[0]);
    if (full == NULL) {
        *failed = !out_of_memory(failure);
        return -2;
    }
    int variant = memory_parents(directory->memory, full);
    int found = variant < 0 ? memory_kind(directory->memory, full, strlen(full), NULL) : -1;
    free(full);
    if (variant < 0 || variant == NOT_FOUND) return found;
    *failed = !raise(files, variant, &arguments[0], 0, result, failure);
    return -2;
}

/* write_text, write_bytes and create_directory, in memory. */
static bool memory_write(BoneHostFiles *files, const Directory *directory,
    const BoneHostValue *arguments, bool create, BoneHostValue *result,
    BoneInterpreterHostFailure *failure) {
    Memory *memory = directory->memory;
    char *full = memory_path(directory, &arguments[0]);
    if (full == NULL) return out_of_memory(failure);
    MemoryEntry *file = NULL;
    int variant = memory_parents(memory, full);
    int found = variant < 0 ? memory_kind(memory, full, strlen(full), &file) : -1;
    if (variant < 0 && create && found >= 0) variant = ALREADY_EXISTS;
    else if (variant < 0 && !create && found >= 0 && file == NULL) variant = NOT_A_FILE;
    uint8_t *bytes = NULL;
    size_t length = create ? 0 : arguments[1].as.text.length;
    if (variant < 0 && !create) {
        bytes = malloc(length == 0 ? 1 : length);
        if (bytes == NULL) {
            free(full);
            return out_of_memory(failure);
        }
        if (length != 0) memcpy(bytes, arguments[1].as.text.bytes, length);
    }
    if (variant < 0 && file == NULL) {
        file = memory_add(memory, full, strlen(full));
        if (file == NULL) {
            free(bytes);
            free(full);
            return out_of_memory(failure);
        }
        file->directory = create;
    }
    free(full);
    if (variant >= 0) return raise(files, variant, &arguments[0], 0, result, failure);
    if (!create) {
        free(file->owned);
        file->owned = bytes;
        file->bytes = bytes;
        file->length = length;
    }
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_UNIT};
    return true;
}

/* Operations */

static bool read_file(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure,
    BoneHostValueKind kind) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 1,
        failure);
    if (directory == NULL) return false;
    if (directory->memory != NULL) {
        return memory_read(files, directory, arguments, result, failure, kind);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    int fd = -1;
    struct stat status;
    if (variant < 0 && resolved.last[0] == '\0') variant = NOT_A_FILE;
    if (variant < 0 && fstatat(resolved.parent, resolved.last, &status,
            AT_SYMLINK_NOFOLLOW) != 0) {
        error = errno;
        variant = variant_of(error);
    }
    if (variant < 0 && S_ISLNK(status.st_mode)) variant = SYMBOLIC_LINK;
    else if (variant < 0 && !S_ISREG(status.st_mode)) variant = NOT_A_FILE;
    else if (variant < 0 && status.st_size > FILE_SIZE_LIMIT) variant = TOO_LARGE;
    if (variant < 0) {
        /* Non-blocking, so a name swapped for a FIFO since is not waited on. */
        fd = openat(resolved.parent, resolved.last,
            O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            error = errno;
            variant = variant_of(error);
        } else if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
            variant = NOT_A_FILE;
        } else if (status.st_size > FILE_SIZE_LIMIT) {
            variant = TOO_LARGE;
        }
    }
    char *bytes = NULL;
    size_t length = 0;
    if (variant < 0) {
        size_t capacity = (size_t)status.st_size + 1;
        bytes = scratch(files, capacity);
        if (bytes == NULL) {
            error = ENOMEM;
            variant = OTHER;
        }
        while (variant < 0) {
            if (length == capacity) {
                /* The file grew since it was measured. */
                variant = TOO_LARGE;
                break;
            }
            ssize_t got = read(fd, bytes + length, capacity - length);
            if (got < 0 && errno == EINTR) continue;
            if (got < 0) {
                error = errno;
                variant = variant_of(error);
            }
            if (got <= 0) break;
            length += (size_t)got;
            if (length > (size_t)FILE_SIZE_LIMIT) variant = TOO_LARGE;
        }
    }
    if (fd >= 0) (void)close(fd);
    resolved_free(&resolved);
    if (variant >= 0) return raise(files, variant, &arguments[0], error, result, failure);
    *result = (BoneHostValue){.kind = kind, .as.text = {bytes, length}};
    return true;
}

static bool read_text(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    return read_file(context, receiver, arguments, argument_count, result, failure,
        BONE_HOST_VALUE_TEXT);
}

static bool read_bytes(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    return read_file(context, receiver, arguments, argument_count, result, failure,
        BONE_HOST_VALUE_BYTES);
}

static int compare_names(const void *left, const void *right) {
    return strcmp(*(char *const *)left, *(char *const *)right);
}

static bool entries(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 1,
        failure);
    if (directory == NULL) return false;
    if (directory->memory != NULL) {
        return memory_entries(files, directory, arguments, result, failure);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    int fd = -1;
    if (variant < 0 && resolved.last[0] == '\0') {
        fd = resolved.parent;
        resolved.parent = -1;
    } else if (variant < 0) {
        fd = openat(resolved.parent, resolved.last,
            O_RDONLY | O_DIRECTORY | (directory->follow ? 0 : O_NOFOLLOW) | O_CLOEXEC);
        if (fd < 0) {
            error = errno;
            variant = directory_variant(resolved.parent, resolved.last, error);
        }
    }
    resolved_free(&resolved);
    DIR *listing = variant < 0 ? fdopendir(fd) : NULL;
    if (variant < 0 && listing == NULL) {
        error = errno;
        variant = variant_of(error);
        (void)close(fd);
    }
    char **names = NULL;
    size_t count = 0;
    size_t capacity = 0;
    bool complete = variant < 0;
    while (complete) {
        errno = 0;
        struct dirent *entry = readdir(listing);
        if (entry == NULL) {
            if (errno != 0) {
                error = errno;
                variant = variant_of(error);
            }
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (count == capacity) {
            capacity = capacity == 0 ? 16 : capacity * 2;
            char **grown = realloc(names, capacity * sizeof(*grown));
            complete = grown != NULL;
            if (grown != NULL) names = grown;
        }
        char *name = complete ? scratch(files, strlen(entry->d_name) + 1) : NULL;
        complete = name != NULL;
        if (complete) names[count++] = strcpy(name, entry->d_name);
    }
    if (variant < 0 && !complete) {
        free(names);
        (void)closedir(listing);
        return out_of_memory(failure);
    }
    BoneHostValue *items = variant < 0 ? scratch(files, (3 * count + 1) * sizeof(*items))
        : NULL;
    if (variant < 0 && items == NULL) {
        free(names);
        (void)closedir(listing);
        return out_of_memory(failure);
    }
    if (variant < 0) {
        qsort(names, count, sizeof(*names), compare_names);
        /* Each Entry is a record of its name and its kind: three values. */
        BoneHostValue *fields = items + count;
        for (size_t index = 0; index < count; ++index) {
            struct stat status;
            int kind = fstatat(dirfd(listing), names[index], &status,
                AT_SYMLINK_NOFOLLOW) == 0 ? kind_of(status.st_mode) : KIND_OTHER;
            fields[2 * index] = (BoneHostValue){.kind = BONE_HOST_VALUE_TEXT,
                .as.text = {names[index], strlen(names[index])}};
            fields[2 * index + 1] = (BoneHostValue){.kind = BONE_HOST_VALUE_ENUM,
                .as.aggregate = {(size_t)kind, NULL, 0}};
            items[index] = (BoneHostValue){.kind = BONE_HOST_VALUE_RECORD,
                .as.aggregate = {0, &fields[2 * index], 2}};
        }
        *result = (BoneHostValue){.kind = BONE_HOST_VALUE_LIST,
            .as.aggregate = {0, items, count}};
    }
    free(names);
    if (listing != NULL) (void)closedir(listing);
    if (variant >= 0) return raise(files, variant, &arguments[0], error, result, failure);
    return true;
}

/* What path names, without following a final symbolic link: a kind, or -1
   when it names nothing. -2 when the path cannot be followed. */
static int path_kind(BoneHostFiles *files, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure,
    bool *failed) {
    *failed = false;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 1,
        failure);
    if (directory == NULL) {
        *failed = true;
        return -2;
    }
    if (directory->memory != NULL) {
        return memory_path_kind(files, directory, arguments, result, failure, failed);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    int kind = -1;
    struct stat status;
    if (variant < 0 && resolved.last[0] == '\0') {
        kind = KIND_DIRECTORY;
    } else if (variant < 0 && fstatat(resolved.parent, resolved.last, &status,
            AT_SYMLINK_NOFOLLOW) == 0) {
        kind = kind_of(status.st_mode);
    } else if (variant < 0) {
        error = errno;
        variant = variant_of(error);
    }
    resolved_free(&resolved);
    /* A name that is not there, at any component, is no failure. */
    if (variant < 0 || variant == NOT_FOUND) return kind;
    *failed = !raise(files, variant, &arguments[0], error, result, failure);
    return -2;
}

static bool kind(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    bool failed = false;
    int found = path_kind(context, receiver, arguments, argument_count, result, failure,
        &failed);
    if (found == -2) return !failed;
    BoneHostValue *payload = found < 0 ? NULL : scratch(context, sizeof(*payload));
    if (found >= 0 && payload == NULL) return out_of_memory(failure);
    if (payload != NULL) {
        *payload = (BoneHostValue){.kind = BONE_HOST_VALUE_ENUM,
            .as.aggregate = {(size_t)found, NULL, 0}};
    }
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_OPTION, .as.option = {payload}};
    return true;
}

static bool exists(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    bool failed = false;
    int found = path_kind(context, receiver, arguments, argument_count, result, failure,
        &failed);
    if (found == -2) return !failed;
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_BOOL, .as.boolean = found >= 0};
    return true;
}

static bool write_file(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 2,
        failure);
    if (directory == NULL) return false;
    if (directory->memory != NULL) {
        return memory_write(files, directory, arguments, false, result, failure);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    struct stat status;
    if (variant < 0 && resolved.last[0] == '\0') variant = NOT_A_FILE;
    if (variant < 0 && fstatat(resolved.parent, resolved.last, &status,
            AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISLNK(status.st_mode)) variant = SYMBOLIC_LINK;
        else if (!S_ISREG(status.st_mode)) variant = NOT_A_FILE;
    }
    int fd = -1;
    if (variant < 0) {
        fd = openat(resolved.parent, resolved.last,
            O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666);
        if (fd < 0) {
            error = errno;
            variant = variant_of(error);
        } else if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
            variant = NOT_A_FILE;
        }
    }
    const char *bytes = arguments[1].as.text.bytes;
    size_t length = arguments[1].as.text.length;
    size_t written = 0;
    while (variant < 0 && written < length) {
        ssize_t put = write(fd, bytes + written, length - written);
        if (put < 0 && errno == EINTR) continue;
        if (put < 0) {
            error = errno;
            variant = variant_of(error);
        } else {
            written += (size_t)put;
        }
    }
    if (fd >= 0 && close(fd) != 0 && variant < 0) {
        error = errno;
        variant = variant_of(error);
    }
    resolved_free(&resolved);
    if (variant >= 0) return raise(files, variant, &arguments[0], error, result, failure);
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_UNIT};
    return true;
}

static bool create_directory(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 1,
        failure);
    if (directory == NULL) return false;
    if (directory->memory != NULL) {
        return memory_write(files, directory, arguments, true, result, failure);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    if (variant < 0 && resolved.last[0] == '\0') variant = ALREADY_EXISTS;
    if (variant < 0 && mkdirat(resolved.parent, resolved.last, 0777) != 0) {
        error = errno;
        variant = variant_of(error);
    }
    resolved_free(&resolved);
    if (variant >= 0) return raise(files, variant, &arguments[0], error, result, failure);
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_UNIT};
    return true;
}

/*
 * A new handle, given as capability, for the directory at path below the
 * receiver's. Its paths resolve from the root's descriptor through the
 * receiver's prefix and path, one component at a time like any other, so it
 * cannot reach above that directory.
 */
static bool mint(BoneHostFiles *files, const Directory *receiver, const char *capability,
    const char *path, size_t length, BoneHostValue *result,
    BoneInterpreterHostFailure *failure) {
    size_t prefix = strlen(receiver->prefix);
    char *copy = malloc(prefix + 1 + length + 1);
    if (copy == NULL) return out_of_memory(failure);
    memcpy(copy, receiver->prefix, prefix);
    size_t used = prefix;
    if (prefix != 0 && length != 0) copy[used++] = '/';
    if (length != 0) memcpy(copy + used, path, length);
    copy[used + length] = '\0';
    Directory minted = {.handle = files->next_handle, .capability = capability,
        .fd = receiver->fd, .follow = receiver->follow, .memory = receiver->memory,
        .prefix = copy};
    if (!add_directory(files, minted)) {
        free(copy);
        return out_of_memory(failure);
    }
    ++files->next_handle;
    *result = (BoneHostValue){.kind = BONE_HOST_VALUE_CAPABILITY,
        .as.capability = {minted.handle}};
    return true;
}

static bool subdirectory(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 1,
        failure);
    if (directory == NULL) return false;
    if (directory->memory != NULL) {
        bool failed = false;
        int found = memory_path_kind(files, directory, arguments, result, failure, &failed);
        if (found == -2) return !failed;
        if (found != KIND_DIRECTORY) {
            return raise(files, found < 0 ? NOT_FOUND : NOT_A_DIRECTORY, &arguments[0], 0,
                result, failure);
        }
        return mint(files, directory, directory->capability, arguments[0].as.text.bytes,
            arguments[0].as.text.length, result, failure);
    }
    Resolved resolved;
    int error = 0;
    int variant = resolve(directory, &arguments[0], &resolved, &error);
    struct stat status;
    if (variant < 0 && resolved.last[0] != '\0') {
        if (fstatat(resolved.parent, resolved.last, &status, AT_SYMLINK_NOFOLLOW) != 0) {
            error = errno;
            variant = variant_of(error);
        } else if (S_ISLNK(status.st_mode)) {
            variant = SYMBOLIC_LINK;
        } else if (!S_ISDIR(status.st_mode)) {
            variant = NOT_A_DIRECTORY;
        }
    }
    bool done = variant >= 0
        ? raise(files, variant, &arguments[0], error, result, failure)
        : mint(files, directory, directory->capability, arguments[0].as.text.bytes,
            arguments[0].as.text.length, result, failure);
    resolved_free(&resolved);
    return done;
}

static bool read_only(void *context, uint64_t receiver, const BoneHostValue *arguments,
    size_t argument_count, BoneHostValue *result, BoneInterpreterHostFailure *failure) {
    BoneHostFiles *files = context;
    const Directory *directory = receiver_of(files, receiver, arguments, argument_count, 0,
        failure);
    if (directory == NULL) return false;
    return mint(files, directory, "ReadDirectory", "", 0, result, failure);
}

static const BoneHostFileOperation operations[] = {
    {"ReadDirectory", "read_text", 1, true, NULL, read_text},
    {"ReadDirectory", "read_bytes", 1, true, NULL, read_bytes},
    {"ReadDirectory", "entries", 1, true, NULL, entries},
    {"ReadDirectory", "kind", 1, true, NULL, kind},
    {"ReadDirectory", "exists", 1, true, NULL, exists},
    {"ReadDirectory", "subdirectory", 1, true, "ReadDirectory", subdirectory},
    {"Directory", "read_text", 1, true, NULL, read_text},
    {"Directory", "read_bytes", 1, true, NULL, read_bytes},
    {"Directory", "entries", 1, true, NULL, entries},
    {"Directory", "kind", 1, true, NULL, kind},
    {"Directory", "exists", 1, true, NULL, exists},
    {"Directory", "subdirectory", 1, true, "Directory", subdirectory},
    {"Directory", "read_only", 0, false, "ReadDirectory", read_only},
    {"Directory", "write_text", 2, true, NULL, write_file},
    {"Directory", "write_bytes", 2, true, NULL, write_file},
    {"Directory", "create_directory", 1, true, NULL, create_directory},
};

const BoneHostFileOperation *bone_host_file_operations(size_t *count) {
    *count = sizeof(operations) / sizeof(operations[0]);
    return operations;
}
