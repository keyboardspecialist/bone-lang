#define _POSIX_C_SOURCE 200809L

#include "bone/merge.h"

#include "bone/boundary.h"

#include "bone/compilation.h"
#include "bone/contract_diff.h"
#include "bone/declaration_index.h"
#include "bone/diagnostic.h"
#include "bone/formatter.h"
#include "bone/package.h"
#include "bone/patch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BONE_MERGE_NONE SIZE_MAX

enum { BONE_BASE, BONE_OURS, BONE_THEIRS, BONE_SIDES };

static const char *const bone_merge_side_name[BONE_SIDES] = {"base", "ours", "theirs"};

typedef enum {
    BONE_CHANGE_ABSENT,
    BONE_CHANGE_UNCHANGED,
    BONE_CHANGE_CHANGED,
    BONE_CHANGE_ADDED,
    BONE_CHANGE_REMOVED,
} BoneMergeChange;

typedef enum {
    BONE_MERGE_KEEP,
    BONE_MERGE_REMOVE,
    BONE_MERGE_CONFLICT,
} BoneMergeAction;

typedef enum {
    BONE_CONFLICT_NONE,
    BONE_CONFLICT_CHANGED_BOTH,
    BONE_CONFLICT_REMOVED_CHANGED,
    BONE_CONFLICT_ADDED_BOTH,
} BoneMergeConflict;

/* The layout of one file of one side, in the index's view text. */
typedef struct {
    char *relative;
    /* End of the module line and `use` lines; comments before it belong to the header. */
    size_t header_end;
    /* Start of the text after the last declaration. */
    size_t eof_start;
    char *header_comments;
    /* Each imported declaration as `module.name`, and the text of the `use`
       line that imports it: the whole group for a grouped import. */
    char **uses;
    BoneSpan *use_spans;
    bool *use_grouped;
    size_t use_count;
} BoneMergeFile;

typedef struct {
    const char *operand;
    bool is_directory;
    BoneCompilationSession *session;
    BonePackage package;
    bool package_live;
    BoneDeclarationIndex index;
    BoneMergeFile *files;
    size_t file_count;
    /* Per declaration: start of the text between it and what precedes it. */
    size_t *gap_start;
    /* Per declaration: its merge entry. */
    size_t *entry;
} BoneMergeSide;

typedef struct {
    size_t declaration[BONE_SIDES];
    BoneMergeChange change[BONE_SIDES];
    BoneMergeAction action;
    BoneMergeConflict conflict;
    /* The side whose text (KEEP) and whose file (KEEP, CONFLICT) the result uses. */
    int text_side;
    int file_side;
    /* The supplying side put the declaration in another file than base. */
    bool moved;
    size_t file;
    bool placed;
} BoneMergeEntry;

typedef struct {
    const char *relative;
    size_t side_file[BONE_SIDES];
    size_t *order;
    size_t order_count;
    bool keep;
    bool module_conflict;
    char *text;
} BoneMergeOutFile;

typedef struct {
    BoneMergeSide sides[BONE_SIDES];
    BoneMergeEntry *entries;
    size_t entry_count;
    size_t entry_capacity;
    BoneMergeOutFile *files;
    size_t file_count;
    size_t file_capacity;
    size_t conflicts[4];
    size_t module_conflicts;
    /* Boundaries (bone/boundary.h): how ours and theirs changed base's, one
       line each or empty, and whether theirs changed them where ours' do
       not mean the same: the manifest is not merged. */
    BoneText boundary_changes[BONE_SIDES];
    bool boundary_conflict;
    bool failed;
} BoneMerge;

/* ---- Small helpers --------------------------------------------------------- */

static char *bone_merge_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static char *bone_merge_copy_string(const char *string) {
    return bone_merge_copy(string, strlen(string));
}

static bool bone_merge_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

/* Copies bytes without any whitespace. */
static char *bone_merge_copy_compact(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    size_t used = 0;
    for (size_t index = 0; index < length; ++index) {
        if (!bone_merge_space(bytes[index])) copy[used++] = bytes[index];
    }
    copy[used] = '\0';
    return copy;
}

static bool bone_merge_trivia(BoneTokenKind kind) {
    return kind == BONE_TOKEN_WHITESPACE || kind == BONE_TOKEN_NEWLINE
        || kind == BONE_TOKEN_LINE_COMMENT || kind == BONE_TOKEN_BLOCK_COMMENT;
}

static char *bone_merge_join_path(const char *root, const char *relative) {
    BoneText path = {0};
    size_t length = strlen(root);
    while (length > 1 && root[length - 1] == '/') --length;
    bone_text_append(&path, root, length);
    if (relative[0] != '\0') {
        bone_text_append_string(&path, "/");
        bone_text_append_string(&path, relative);
    }
    if (!bone_text_finish(&path)) {
        bone_text_free(&path);
        return NULL;
    }
    return path.text;
}

static const char *bone_merge_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

/* A borrowed byte range of one side, or absent. */
typedef struct {
    const char *text;
    size_t length;
    bool present;
} BoneSlice;

static bool bone_slice_equal(BoneSlice left, BoneSlice right) {
    if (left.present != right.present) return false;
    return !left.present || (left.length == right.length
        && (left.length == 0 || memcmp(left.text, right.text, left.length) == 0));
}

/* Text outside declarations: ours unless only theirs changed it. */
static int bone_merge_pick_side(BoneSlice base, BoneSlice ours, BoneSlice theirs) {
    bool ours_changed = !bone_slice_equal(ours, base);
    bool theirs_changed = !bone_slice_equal(theirs, base);
    if (!ours.present || (!ours_changed && theirs_changed && theirs.present)) return BONE_THEIRS;
    return BONE_OURS;
}

/* ---- Sides ----------------------------------------------------------------- */

static void bone_merge_side_free(BoneMergeSide *side) {
    for (size_t index = 0; index < side->file_count; ++index) {
        BoneMergeFile *file = &side->files[index];
        free(file->relative);
        free(file->header_comments);
        for (size_t use = 0; use < file->use_count; ++use) free(file->uses[use]);
        free(file->uses);
        free(file->use_spans);
        free(file->use_grouped);
    }
    free(side->files);
    free(side->gap_start);
    free(side->entry);
    bone_declaration_index_free(&side->index);
    if (side->package_live) bone_package_free(&side->package);
    bone_compilation_free(side->session);
    side->files = NULL;
    side->file_count = 0;
    side->gap_start = NULL;
    side->entry = NULL;
    side->package_live = false;
    side->session = NULL;
}

static const BoneIndexDeclaration *bone_merge_declaration(
    const BoneMerge *merge,
    const BoneMergeEntry *entry,
    int side
) {
    size_t position = entry->declaration[side];
    if (position == BONE_MERGE_NONE) return NULL;
    return &merge->sides[side].index.declarations[position];
}

static const char *bone_merge_declaration_file(
    const BoneMerge *merge,
    const BoneMergeEntry *entry,
    int side
) {
    const BoneIndexDeclaration *declaration = bone_merge_declaration(merge, entry, side);
    if (declaration == NULL) return NULL;
    return merge->sides[side].files[declaration->file].relative;
}

static char *bone_merge_relative(const BoneMergeSide *side, const char *path) {
    if (!side->is_directory) return bone_merge_copy("", 0);
    size_t root = strlen(side->operand);
    while (root > 1 && side->operand[root - 1] == '/') --root;
    if (strncmp(path, side->operand, root) == 0 && (path[root] == '/' || path[root] == '\0')) {
        path += root;
        while (*path == '/') ++path;
    }
    return bone_merge_copy_string(path);
}

/* Finds the header, the `use` lines, the gaps and the trailing text of each file. */
static bool bone_merge_analyze(BoneMergeSide *side) {
    const BoneDeclarationIndex *index = &side->index;
    size_t file_count = index->file_count;
    side->files = calloc(file_count == 0 ? 1 : file_count, sizeof(*side->files));
    side->gap_start = calloc(index->declaration_count == 0 ? 1 : index->declaration_count,
        sizeof(*side->gap_start));
    side->entry = calloc(index->declaration_count == 0 ? 1 : index->declaration_count,
        sizeof(*side->entry));
    if (side->files == NULL || side->gap_start == NULL || side->entry == NULL) return false;
    size_t next_declaration = 0;
    for (size_t position = 0; position < file_count; ++position) {
        const BoneIndexFile *source_file = &index->files[position];
        BoneMergeFile *file = &side->files[position];
        side->file_count = position + 1;
        file->relative = bone_merge_relative(side, source_file->path);
        if (file->relative == NULL) return false;
        size_t first = next_declaration;
        size_t last = first;
        while (last < index->declaration_count && index->declarations[last].file == position) {
            ++last;
        }
        next_declaration = last;
        size_t limit = first < last ? index->declarations[first].start : source_file->source.length;
        const BoneTokens *tokens = &source_file->tokens;
        size_t header_end = 0;
        for (size_t token = 0; token < tokens->count; ++token) {
            BoneToken current = tokens->items[token];
            if (current.kind == BONE_TOKEN_EOF || current.span.start >= limit) break;
            if (!bone_merge_trivia(current.kind)) header_end = current.span.end;
        }
        file->header_end = header_end;
        BoneText comments = {0};
        for (size_t token = 0; token < tokens->count; ++token) {
            BoneToken current = tokens->items[token];
            if (current.kind == BONE_TOKEN_EOF || current.span.start >= header_end) break;
            if (current.kind != BONE_TOKEN_LINE_COMMENT && current.kind != BONE_TOKEN_BLOCK_COMMENT) {
                continue;
            }
            bone_text_append(&comments, source_file->source.text + current.span.start,
                current.span.end - current.span.start);
            bone_text_append(&comments, "\n", 1);
        }
        if (!bone_text_finish(&comments)) {
            bone_text_free(&comments);
            return false;
        }
        file->header_comments = comments.text;
        const BoneSyntaxTree *tree = &source_file->tree;
        if (tree->import_count != 0) {
            file->uses = calloc(tree->import_count, sizeof(*file->uses));
            file->use_spans = calloc(tree->import_count, sizeof(*file->use_spans));
            file->use_grouped = calloc(tree->import_count, sizeof(*file->use_grouped));
            if (file->uses == NULL || file->use_spans == NULL || file->use_grouped == NULL) {
                return false;
            }
            for (size_t use = 0; use < tree->import_count; ++use) {
                BoneImport import = tree->imports[use];
                bool grouped = import.group.end != import.group.start;
                BoneSpan span = {import.module.start, grouped ? import.group.end : import.name.end};
                file->use_count = use + 1;
                file->use_spans[use] = span;
                file->use_grouped[use] = grouped;
                const char *text = source_file->source.text;
                char *module = bone_merge_copy_compact(text + import.module.start,
                    import.module.end - import.module.start);
                BoneText path = {0};
                if (module != NULL) {
                    bone_text_appendf(&path, "%s.%.*s", module,
                        (int)(import.name.end - import.name.start), text + import.name.start);
                }
                free(module);
                if (module == NULL || !bone_text_finish(&path)) {
                    bone_text_free(&path);
                    return false;
                }
                file->uses[use] = path.text;
            }
        }
        size_t previous = header_end;
        for (size_t declaration = first; declaration < last; ++declaration) {
            side->gap_start[declaration] = previous;
            previous = index->declarations[declaration].end;
        }
        file->eof_start = previous;
    }
    return true;
}

static BoneSlice bone_merge_header_comments(const BoneMerge *merge, int side, size_t file) {
    if (file == BONE_MERGE_NONE) return (BoneSlice){0};
    const char *text = merge->sides[side].files[file].header_comments;
    return (BoneSlice){text, strlen(text), true};
}

/* ---- Matching and decisions ------------------------------------------------ */

static bool bone_merge_identity_matches(
    const BoneIndexDeclaration *declaration,
    BoneItemKind kind,
    const char *module,
    const char *name,
    const char *stable
) {
    if (declaration->stable != NULL || (stable != NULL && stable[0] != '\0')) {
        return declaration->stable != NULL && stable != NULL
            && strcmp(declaration->stable, stable) == 0;
    }
    return declaration->kind == kind && strcmp(declaration->module, module) == 0
        && strcmp(declaration->name, name) == 0;
}

static bool bone_merge_same_identity(
    const BoneIndexDeclaration *left,
    const BoneIndexDeclaration *right
) {
    return bone_merge_identity_matches(left, right->kind, right->module, right->name,
        right->stable);
}

static bool bone_merge_same_text(
    const BoneIndexDeclaration *left,
    const BoneIndexDeclaration *right
) {
    return left->text_length == right->text_length
        && memcmp(left->text, right->text, left->text_length) == 0;
}

/* Any declaration of the entry, preferring ours, then theirs, then base. */
static const BoneIndexDeclaration *bone_merge_any(const BoneMerge *merge, const BoneMergeEntry *entry) {
    static const int preference[] = {BONE_OURS, BONE_THEIRS, BONE_BASE};
    for (size_t index = 0; index < 3; ++index) {
        const BoneIndexDeclaration *declaration
            = bone_merge_declaration(merge, entry, preference[index]);
        if (declaration != NULL) return declaration;
    }
    return NULL;
}

static BoneMergeEntry *bone_merge_add_entry(BoneMerge *merge) {
    if (merge->entry_count == merge->entry_capacity) {
        size_t capacity = merge->entry_capacity == 0 ? 32 : merge->entry_capacity * 2;
        BoneMergeEntry *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(merge->entries, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        merge->entries = grown;
        merge->entry_capacity = capacity;
    }
    BoneMergeEntry *entry = &merge->entries[merge->entry_count++];
    memset(entry, 0, sizeof(*entry));
    for (int side = 0; side < BONE_SIDES; ++side) entry->declaration[side] = BONE_MERGE_NONE;
    entry->file = BONE_MERGE_NONE;
    return entry;
}

static bool bone_merge_match(BoneMerge *merge) {
    for (int side = 0; side < BONE_SIDES; ++side) {
        const BoneDeclarationIndex *index = &merge->sides[side].index;
        for (size_t position = 0; position < index->declaration_count; ++position) {
            const BoneIndexDeclaration *declaration = &index->declarations[position];
            size_t found = BONE_MERGE_NONE;
            for (size_t entry = 0; entry < merge->entry_count; ++entry) {
                if (merge->entries[entry].declaration[side] != BONE_MERGE_NONE) continue;
                if (bone_merge_same_identity(bone_merge_any(merge, &merge->entries[entry]),
                    declaration)) {
                    found = entry;
                    break;
                }
            }
            if (found == BONE_MERGE_NONE) {
                if (bone_merge_add_entry(merge) == NULL) return false;
                found = merge->entry_count - 1;
            }
            merge->entries[found].declaration[side] = position;
            merge->sides[side].entry[position] = found;
        }
    }
    return true;
}

static BoneMergeChange bone_merge_change(
    const BoneIndexDeclaration *base,
    const BoneIndexDeclaration *side
) {
    if (base == NULL) return side == NULL ? BONE_CHANGE_ABSENT : BONE_CHANGE_ADDED;
    if (side == NULL) return BONE_CHANGE_REMOVED;
    return bone_merge_same_text(base, side) ? BONE_CHANGE_UNCHANGED : BONE_CHANGE_CHANGED;
}

static void bone_merge_decide(BoneMerge *merge, BoneMergeEntry *entry) {
    const BoneIndexDeclaration *base = bone_merge_declaration(merge, entry, BONE_BASE);
    const BoneIndexDeclaration *ours = bone_merge_declaration(merge, entry, BONE_OURS);
    const BoneIndexDeclaration *theirs = bone_merge_declaration(merge, entry, BONE_THEIRS);
    BoneMergeChange in_ours = bone_merge_change(base, ours);
    BoneMergeChange in_theirs = bone_merge_change(base, theirs);
    entry->change[BONE_OURS] = in_ours;
    entry->change[BONE_THEIRS] = in_theirs;
    entry->action = BONE_MERGE_KEEP;
    entry->text_side = ours != NULL ? BONE_OURS : BONE_THEIRS;
    if (base != NULL) {
        if (in_ours == BONE_CHANGE_REMOVED || in_theirs == BONE_CHANGE_REMOVED) {
            BoneMergeChange other = in_ours == BONE_CHANGE_REMOVED ? in_theirs : in_ours;
            if (other == BONE_CHANGE_CHANGED) {
                entry->action = BONE_MERGE_CONFLICT;
                entry->conflict = BONE_CONFLICT_REMOVED_CHANGED;
            } else {
                entry->action = BONE_MERGE_REMOVE;
            }
        } else if (in_ours == BONE_CHANGE_CHANGED && in_theirs == BONE_CHANGE_CHANGED
            && !bone_merge_same_text(ours, theirs)) {
            entry->action = BONE_MERGE_CONFLICT;
            entry->conflict = BONE_CONFLICT_CHANGED_BOTH;
        } else if (in_ours == BONE_CHANGE_UNCHANGED && in_theirs == BONE_CHANGE_CHANGED) {
            entry->text_side = BONE_THEIRS;
        }
    } else if (ours != NULL && theirs != NULL && !bone_merge_same_text(ours, theirs)) {
        entry->action = BONE_MERGE_CONFLICT;
        entry->conflict = BONE_CONFLICT_ADDED_BOTH;
    }
    if (entry->action == BONE_MERGE_CONFLICT) ++merge->conflicts[entry->conflict];
    entry->file_side = ours != NULL ? BONE_OURS : BONE_THEIRS;
    if (entry->action == BONE_MERGE_KEEP && ours != NULL && theirs != NULL && base != NULL) {
        const char *base_file = bone_merge_declaration_file(merge, entry, BONE_BASE);
        bool moved_ours = strcmp(bone_merge_declaration_file(merge, entry, BONE_OURS),
            base_file) != 0;
        bool moved_theirs = strcmp(bone_merge_declaration_file(merge, entry, BONE_THEIRS),
            base_file) != 0;
        if (moved_theirs && !moved_ours) entry->file_side = BONE_THEIRS;
    }
    if (base != NULL && entry->action != BONE_MERGE_REMOVE) {
        const char *file = bone_merge_declaration_file(merge, entry, entry->file_side);
        entry->moved = strcmp(file, bone_merge_declaration_file(merge, entry, BONE_BASE)) != 0;
    }
}

/* ---- Result files and placement -------------------------------------------- */

static size_t bone_merge_side_file(const BoneMergeSide *side, const char *relative) {
    for (size_t index = 0; index < side->file_count; ++index) {
        if (strcmp(side->files[index].relative, relative) == 0) return index;
    }
    return BONE_MERGE_NONE;
}

static size_t bone_merge_out_file(BoneMerge *merge, const char *relative) {
    for (size_t index = 0; index < merge->file_count; ++index) {
        if (strcmp(merge->files[index].relative, relative) == 0) return index;
    }
    if (merge->file_count == merge->file_capacity) {
        size_t capacity = merge->file_capacity == 0 ? 8 : merge->file_capacity * 2;
        BoneMergeOutFile *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(merge->files, capacity * sizeof(*grown));
        if (grown == NULL) return BONE_MERGE_NONE;
        merge->files = grown;
        merge->file_capacity = capacity;
    }
    BoneMergeOutFile *file = &merge->files[merge->file_count];
    memset(file, 0, sizeof(*file));
    file->relative = relative;
    for (int side = 0; side < BONE_SIDES; ++side) {
        file->side_file[side] = bone_merge_side_file(&merge->sides[side], relative);
    }
    file->order = calloc(merge->entry_count == 0 ? 1 : merge->entry_count, sizeof(*file->order));
    if (file->order == NULL) return BONE_MERGE_NONE;
    return merge->file_count++;
}

static void bone_merge_insert(BoneMergeOutFile *file, size_t at, size_t entry) {
    memmove(file->order + at + 1, file->order + at, (file->order_count - at) * sizeof(size_t));
    file->order[at] = entry;
    ++file->order_count;
}

static bool bone_merge_place(BoneMerge *merge) {
    for (int side = BONE_OURS; side <= BONE_THEIRS; ++side) {
        for (size_t index = 0; index < merge->sides[side].file_count; ++index) {
            if (bone_merge_out_file(merge, merge->sides[side].files[index].relative)
                == BONE_MERGE_NONE) return false;
        }
    }
    for (size_t index = 0; index < merge->entry_count; ++index) {
        BoneMergeEntry *entry = &merge->entries[index];
        if (entry->action == BONE_MERGE_REMOVE) continue;
        entry->file = bone_merge_out_file(merge,
            bone_merge_declaration_file(merge, entry, entry->file_side));
        if (entry->file == BONE_MERGE_NONE) return false;
    }
    const BoneMergeSide *ours = &merge->sides[BONE_OURS];
    const BoneMergeSide *theirs = &merge->sides[BONE_THEIRS];
    for (size_t index = 0; index < merge->file_count; ++index) {
        BoneMergeOutFile *file = &merge->files[index];
        /* Ours' order first. */
        for (size_t position = 0; position < ours->index.declaration_count; ++position) {
            const BoneIndexDeclaration *declaration = &ours->index.declarations[position];
            if (strcmp(ours->files[declaration->file].relative, file->relative) != 0) continue;
            BoneMergeEntry *entry = &merge->entries[ours->entry[position]];
            if (entry->action == BONE_MERGE_REMOVE || entry->file != index || entry->placed) {
                continue;
            }
            file->order[file->order_count++] = ours->entry[position];
            entry->placed = true;
        }
        /* Then what only theirs supplies, after its nearest placed predecessor. */
        for (size_t position = 0; position < theirs->index.declaration_count; ++position) {
            const BoneIndexDeclaration *declaration = &theirs->index.declarations[position];
            if (strcmp(theirs->files[declaration->file].relative, file->relative) != 0) continue;
            size_t entry_index = theirs->entry[position];
            BoneMergeEntry *entry = &merge->entries[entry_index];
            if (entry->action == BONE_MERGE_REMOVE || entry->file != index || entry->placed) {
                continue;
            }
            size_t at = file->order_count;
            for (size_t previous = position; previous > 0; --previous) {
                const BoneIndexDeclaration *before = &theirs->index.declarations[previous - 1];
                if (before->file != declaration->file) break;
                size_t anchor = theirs->entry[previous - 1];
                size_t found = BONE_MERGE_NONE;
                for (size_t slot = 0; slot < file->order_count; ++slot) {
                    if (file->order[slot] == anchor) found = slot;
                }
                if (found != BONE_MERGE_NONE) {
                    at = found + 1;
                    break;
                }
            }
            bone_merge_insert(file, at, entry_index);
            entry->placed = true;
        }
        for (size_t entry = 0; entry < merge->entry_count; ++entry) {
            if (merge->entries[entry].file == index && !merge->entries[entry].placed
                && merge->entries[entry].action != BONE_MERGE_REMOVE) {
                file->order[file->order_count++] = entry;
                merge->entries[entry].placed = true;
            }
        }
        bool in_base = file->side_file[BONE_BASE] != BONE_MERGE_NONE;
        bool in_ours = file->side_file[BONE_OURS] != BONE_MERGE_NONE;
        bool in_theirs = file->side_file[BONE_THEIRS] != BONE_MERGE_NONE;
        file->keep = file->order_count != 0
            || (in_ours && (in_theirs || !in_base))
            || (in_theirs && !in_ours && !in_base);
        if (in_ours && in_theirs) {
            const char *ours_module
                = ours->index.files[file->side_file[BONE_OURS]].module;
            const char *theirs_module
                = theirs->index.files[file->side_file[BONE_THEIRS]].module;
            if (strcmp(ours_module, theirs_module) != 0) {
                file->module_conflict = true;
                ++merge->module_conflicts;
            }
        }
    }
    return true;
}

static size_t bone_merge_conflict_total(const BoneMerge *merge) {
    return merge->conflicts[BONE_CONFLICT_CHANGED_BOTH]
        + merge->conflicts[BONE_CONFLICT_REMOVED_CHANGED]
        + merge->conflicts[BONE_CONFLICT_ADDED_BOTH] + merge->module_conflicts
        + (merge->boundary_conflict ? 1 : 0);
}

/* ---- Rendering merged files ------------------------------------------------ */

static bool bone_merge_uses_contain(char **uses, size_t count, const char *use) {
    for (size_t index = 0; index < count; ++index) {
        if (strcmp(uses[index], use) == 0) return true;
    }
    return false;
}

static bool bone_merge_same_module(const char *left, const char *right) {
    size_t length = (size_t)(strrchr(left, '.') - left);
    return length == (size_t)(strrchr(right, '.') - right) && memcmp(left, right, length) == 0;
}

/* The first name of layout's first grouped `use` line for the module of use. */
static size_t bone_merge_group_of(const BoneMergeFile *layout, const char *use) {
    for (size_t index = 0; index < layout->use_count; ++index) {
        if (layout->use_grouped[index] && bone_merge_same_module(layout->uses[index], use)) {
            while (index != 0
                && layout->use_spans[index - 1].start == layout->use_spans[index].start) --index;
            return index;
        }
    }
    return BONE_MERGE_NONE;
}

/* Appends the declaration name of path to the names of a rewritten group. */
static void bone_merge_append_group_name(BoneText *names, const char *path,
    const char *separator, size_t position) {
    if (position != 0) bone_text_append_string(names, separator);
    bone_text_append_string(names, strrchr(path, '.') + 1);
}

static const BoneMergeFile *bone_merge_side_layout(
    const BoneMerge *merge,
    const BoneMergeOutFile *file,
    int side
) {
    size_t index = file->side_file[side];
    return index == BONE_MERGE_NONE ? NULL : &merge->sides[side].files[index];
}

/* Whether use belongs to the merged `use` set of file. */
static bool bone_merge_use_kept(const BoneMerge *merge, const BoneMergeOutFile *file,
    const char *use) {
    const BoneMergeFile *base = bone_merge_side_layout(merge, file, BONE_BASE);
    const BoneMergeFile *ours = bone_merge_side_layout(merge, file, BONE_OURS);
    const BoneMergeFile *theirs = bone_merge_side_layout(merge, file, BONE_THEIRS);
    bool in_ours = ours != NULL && bone_merge_uses_contain(ours->uses, ours->use_count, use);
    bool in_theirs = theirs != NULL
        && bone_merge_uses_contain(theirs->uses, theirs->use_count, use);
    if (ours == NULL) return in_theirs;
    if (theirs == NULL) return in_ours;
    bool in_base = base != NULL && bone_merge_uses_contain(base->uses, base->use_count, use);
    if (in_ours) return !(in_base && !in_theirs);
    return in_theirs && !in_base;
}

static void bone_merge_render_header(
    const BoneMerge *merge,
    const BoneMergeOutFile *file,
    bool markers,
    BoneText *text
) {
    const BoneMergeFile *ours = bone_merge_side_layout(merge, file, BONE_OURS);
    const BoneMergeFile *theirs = bone_merge_side_layout(merge, file, BONE_THEIRS);
    if (file->module_conflict && markers) {
        const BoneIndexFile *ours_file = &merge->sides[BONE_OURS].index.files[file->side_file[BONE_OURS]];
        const BoneIndexFile *theirs_file
            = &merge->sides[BONE_THEIRS].index.files[file->side_file[BONE_THEIRS]];
        bone_text_append_string(text, "<<<<<<< ours\n");
        bone_text_append(text, ours_file->source.text, ours->header_end);
        bone_text_append_string(text, "\n=======\n");
        bone_text_append(text, theirs_file->source.text, theirs->header_end);
        bone_text_append_string(text, "\n>>>>>>> theirs");
        return;
    }
    int chosen = bone_merge_pick_side(
        bone_merge_header_comments(merge, BONE_BASE, file->side_file[BONE_BASE]),
        bone_merge_header_comments(merge, BONE_OURS, file->side_file[BONE_OURS]),
        bone_merge_header_comments(merge, BONE_THEIRS, file->side_file[BONE_THEIRS]));
    const BoneMergeFile *layout = chosen == BONE_OURS ? ours : theirs;
    const char *source = merge->sides[chosen].index.files[file->side_file[chosen]].source.text;
    const BoneMergeFile *other = chosen == BONE_OURS ? theirs : ours;
    /* The chosen header with its `use` lines restricted to the merged set: a
       line that keeps none of its names is deleted, and a group that loses
       names, or gains the names the other side adds for its module, is
       rewritten. */
    size_t cursor = 0;
    size_t kept = 0;
    for (size_t use = 0; use < layout->use_count;) {
        BoneSpan span = layout->use_spans[use];
        size_t end = use + 1;
        while (end < layout->use_count && layout->use_spans[end].start == span.start) ++end;
        bool grouped = layout->use_grouped[use];
        bool lines = memchr(source + span.start, '\n', span.end - span.start) != NULL;
        const char *separator = lines ? ",\n" : ", ";
        bool unchanged = true;
        size_t remaining = 0;
        BoneText names = {0};
        for (size_t name = use; name < end; ++name) {
            if (!bone_merge_use_kept(merge, file, layout->uses[name])) {
                unchanged = false;
                continue;
            }
            bone_merge_append_group_name(&names, layout->uses[name], separator, remaining++);
        }
        if (grouped && bone_merge_group_of(layout, layout->uses[use]) == use && other != NULL) {
            for (size_t added = 0; added < other->use_count; ++added) {
                const char *path = other->uses[added];
                if (!bone_merge_same_module(path, layout->uses[use])
                    || bone_merge_uses_contain(layout->uses, layout->use_count, path)
                    || !bone_merge_use_kept(merge, file, path)) continue;
                bone_merge_append_group_name(&names, path, separator, remaining++);
                unchanged = false;
            }
        }
        kept += remaining;
        if (!unchanged) {
            size_t line = span.start;
            if (remaining == 0) {
                while (line > cursor && source[line - 1] != '\n') --line;
                if (line > cursor) --line;
            }
            bone_text_append(text, source + cursor, line - cursor);
            if (remaining != 0) {
                const char *path = layout->uses[use];
                bone_text_append(text, path, (size_t)(strrchr(path, '.') - path));
                bone_text_append_string(text, lines ? ".{\n" : ".{");
                bone_text_append(text, names.text, names.length);
                bone_text_append_string(text, lines ? ",\n}" : "}");
            }
            cursor = span.end;
        }
        bone_text_free(&names);
        use = end;
    }
    bone_text_append(text, source + cursor, layout->header_end - cursor);
    /* Then the other merged names the chosen header lacks, one `use` line each. */
    bool first_added = kept == 0;
    for (size_t use = 0; other != NULL && use < other->use_count; ++use) {
        const char *path = other->uses[use];
        if (bone_merge_uses_contain(layout->uses, layout->use_count, path)
            || !bone_merge_use_kept(merge, file, path)
            || bone_merge_group_of(layout, path) != BONE_MERGE_NONE) continue;
        bone_text_append_string(text, first_added ? "\n\nuse " : "\nuse ");
        bone_text_append_string(text, path);
        first_added = false;
    }
}

/* The text between a declaration and what precedes it in file, by the comment rule. */
static BoneSlice bone_merge_gap(const BoneMerge *merge, const BoneMergeOutFile *file,
    const BoneMergeEntry *entry, int side) {
    const BoneIndexDeclaration *declaration = bone_merge_declaration(merge, entry, side);
    if (declaration == NULL) return (BoneSlice){0};
    const BoneMergeSide *owner = &merge->sides[side];
    if (strcmp(owner->files[declaration->file].relative, file->relative) != 0) {
        return (BoneSlice){0};
    }
    size_t start = owner->gap_start[entry->declaration[side]];
    const char *source = owner->index.files[declaration->file].source.text;
    return (BoneSlice){source + start, declaration->start - start, true};
}

static BoneSlice bone_merge_trailer(const BoneMerge *merge, const BoneMergeOutFile *file, int side) {
    size_t index = file->side_file[side];
    if (index == BONE_MERGE_NONE) return (BoneSlice){0};
    const BoneMergeSide *owner = &merge->sides[side];
    const BoneSource *source = &owner->index.files[index].source;
    size_t start = owner->files[index].eof_start;
    return (BoneSlice){source->text + start, source->length - start, true};
}

static void bone_merge_append_between(BoneText *text, BoneSlice base, BoneSlice ours,
    BoneSlice theirs, const char *fallback) {
    BoneSlice chosen = bone_merge_pick_side(base, ours, theirs) == BONE_OURS ? ours : theirs;
    if (!chosen.present || memchr(chosen.text, '\n', chosen.length) == NULL) {
        bone_text_append_string(text, fallback);
        return;
    }
    bone_text_append(text, chosen.text, chosen.length);
}

static void bone_merge_append_declaration(BoneText *text, const BoneIndexDeclaration *declaration) {
    if (declaration != NULL) bone_text_append(text, declaration->text, declaration->text_length);
}

static bool bone_merge_render_file(BoneMerge *merge, BoneMergeOutFile *file, bool markers) {
    BoneText text = {0};
    bone_merge_render_header(merge, file, markers, &text);
    for (size_t position = 0; position < file->order_count; ++position) {
        const BoneMergeEntry *entry = &merge->entries[file->order[position]];
        bone_merge_append_between(&text, bone_merge_gap(merge, file, entry, BONE_BASE),
            bone_merge_gap(merge, file, entry, BONE_OURS),
            bone_merge_gap(merge, file, entry, BONE_THEIRS), "\n\n");
        if (entry->action == BONE_MERGE_CONFLICT) {
            bone_text_append_string(&text, "<<<<<<< ours\n");
            bone_merge_append_declaration(&text, bone_merge_declaration(merge, entry, BONE_OURS));
            bone_text_append_string(&text, "=======\n");
            bone_merge_append_declaration(&text,
                bone_merge_declaration(merge, entry, BONE_THEIRS));
            bone_text_append_string(&text, ">>>>>>> theirs");
            continue;
        }
        const BoneIndexDeclaration *declaration
            = bone_merge_declaration(merge, entry, entry->text_side);
        bone_text_append(&text, declaration->text, declaration->text_length - 1);
    }
    bone_merge_append_between(&text, bone_merge_trailer(merge, file, BONE_BASE),
        bone_merge_trailer(merge, file, BONE_OURS), bone_merge_trailer(merge, file, BONE_THEIRS),
        "\n");
    if (text.length == 0 || text.text[text.length - 1] != '\n') bone_text_append(&text, "\n", 1);
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        return false;
    }
    free(file->text);
    file->text = text.text;
    return true;
}

typedef enum {
    BONE_MERGE_FORMATTED,
    BONE_MERGE_FORMAT_REJECTED,
    BONE_MERGE_FORMAT_NO_MEMORY,
} BoneMergeFormat;

/* Formats text in place when the formatter accepts it. */
static BoneMergeFormat bone_merge_format(char **text, const char *path) {
    BoneSource source;
    if (!bone_source_from_text(&source, path, *text)) return BONE_MERGE_FORMAT_NO_MEMORY;
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    bool accepted = bone_format_source(&source, &formatted, &diagnostics);
    bool exhausted = diagnostics.allocation_failed || (!accepted && diagnostics.count == 0);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "BONE-INTERNAL-001") == 0) exhausted = true;
    }
    if (accepted && !exhausted) {
        free(*text);
        *text = formatted.text;
        bone_formatted_init(&formatted);
    }
    bone_formatted_free(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_source_free(&source);
    if (exhausted) return BONE_MERGE_FORMAT_NO_MEMORY;
    return accepted ? BONE_MERGE_FORMATTED : BONE_MERGE_FORMAT_REJECTED;
}

/* ---- Reports ----------------------------------------------------------------- */

static void bone_merge_append_name(BoneText *out, const BoneIndexDeclaration *declaration) {
    bone_text_appendf(out, "%s ", bone_declaration_kind_word(declaration->kind));
    bone_declaration_append_path(out, declaration);
}

typedef struct {
    size_t entry;
    const BoneIndexDeclaration *key;
} BoneMergeSorted;

static int bone_merge_compare_sorted(const void *left, const void *right) {
    const BoneIndexDeclaration *a = ((const BoneMergeSorted *)left)->key;
    const BoneIndexDeclaration *b = ((const BoneMergeSorted *)right)->key;
    int order = strcmp(a->module, b->module);
    if (order == 0) order = (a->kind == BONE_ITEM_TEST) - (b->kind == BONE_ITEM_TEST);
    if (order == 0) order = strcmp(a->name, b->name);
    if (order == 0) {
        order = strcmp(bone_declaration_kind_word(a->kind), bone_declaration_kind_word(b->kind));
    }
    if (order == 0) {
        size_t x = ((const BoneMergeSorted *)left)->entry;
        size_t y = ((const BoneMergeSorted *)right)->entry;
        order = x < y ? -1 : x > y ? 1 : 0;
    }
    return order;
}

/* Entries in `bone diff` order: module, declarations before tests, name, kind. */
static BoneMergeSorted *bone_merge_sorted(const BoneMerge *merge) {
    BoneMergeSorted *sorted = calloc(merge->entry_count == 0 ? 1 : merge->entry_count,
        sizeof(*sorted));
    if (sorted == NULL) return NULL;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        sorted[index].entry = index;
        sorted[index].key = bone_merge_any(merge, &merge->entries[index]);
    }
    if (merge->entry_count > 1) {
        qsort(sorted, merge->entry_count, sizeof(*sorted), bone_merge_compare_sorted);
    }
    return sorted;
}

/* Appends `bone diff` facet lines indented by extra spaces. */
static void bone_merge_append_delta(
    BoneText *out,
    const BoneMerge *merge,
    int old_side,
    const BoneIndexDeclaration *old_declaration,
    int new_side,
    const BoneIndexDeclaration *new_declaration
) {
    BoneText delta = {0};
    if (!bone_contract_diff_render_declaration(&delta, &merge->sides[old_side].index,
        old_declaration, &merge->sides[new_side].index, new_declaration)
        || !bone_text_finish(&delta)) {
        out->failed = true;
        bone_text_free(&delta);
        return;
    }
    const char *line = delta.text;
    while (*line != '\0') {
        const char *end = strchr(line, '\n');
        size_t length = end == NULL ? strlen(line) : (size_t)(end - line);
        bone_text_append_string(out, "    ");
        bone_text_append(out, line, length);
        bone_text_append_string(out, "\n");
        line += length + (end != NULL);
    }
    bone_text_free(&delta);
}

static const char *bone_merge_conflict_phrase(BoneMergeConflict conflict) {
    switch (conflict) {
        case BONE_CONFLICT_CHANGED_BOTH: return "changed differently on both sides";
        case BONE_CONFLICT_REMOVED_CHANGED: return "removed on one side and changed on the other";
        case BONE_CONFLICT_ADDED_BOTH: return "added on both sides with different text";
        case BONE_CONFLICT_NONE: break;
    }
    return "conflict";
}

static void bone_merge_describe_side(BoneText *out, const BoneMerge *merge,
    const BoneMergeEntry *entry, int side) {
    const BoneIndexDeclaration *base = bone_merge_declaration(merge, entry, BONE_BASE);
    const BoneIndexDeclaration *declaration = bone_merge_declaration(merge, entry, side);
    const char *name = bone_merge_side_name[side];
    switch (entry->change[side]) {
        case BONE_CHANGE_REMOVED:
            bone_text_appendf(out, "  %s removed it\n", name);
            break;
        case BONE_CHANGE_CHANGED:
            bone_text_appendf(out, "  %s changed it (in %s):\n", name,
                merge->sides[side].files[declaration->file].relative);
            bone_merge_append_delta(out, merge, BONE_BASE, base, side, declaration);
            break;
        case BONE_CHANGE_ADDED:
            if (side == BONE_THEIRS && entry->conflict == BONE_CONFLICT_ADDED_BOTH) {
                bone_text_appendf(out, "  theirs added it (in %s); compared with ours' version:\n",
                    merge->sides[side].files[declaration->file].relative);
                bone_merge_append_delta(out, merge, BONE_OURS,
                    bone_merge_declaration(merge, entry, BONE_OURS), side, declaration);
            } else {
                bone_text_appendf(out, "  %s added it (in %s)\n", name,
                    merge->sides[side].files[declaration->file].relative);
            }
            break;
        case BONE_CHANGE_UNCHANGED:
            bone_text_appendf(out, "  %s left it unchanged\n", name);
            break;
        case BONE_CHANGE_ABSENT:
            break;
    }
}

static void bone_merge_conflict_summary(BoneText *out, const BoneMerge *merge) {
    size_t total = bone_merge_conflict_total(merge);
    bone_text_appendf(out, "%zu conflict%s:", total, total == 1 ? "" : "s");
    const char *separator = " ";
    for (int kind = BONE_CONFLICT_CHANGED_BOTH; kind <= BONE_CONFLICT_ADDED_BOTH; ++kind) {
        if (merge->conflicts[kind] == 0) continue;
        bone_text_appendf(out, "%s%zu %s", separator, merge->conflicts[kind],
            bone_merge_conflict_phrase((BoneMergeConflict)kind));
        separator = ", ";
    }
    if (merge->module_conflicts != 0) {
        bone_text_appendf(out, "%s%zu module line%s", separator, merge->module_conflicts,
            merge->module_conflicts == 1 ? "" : "s");
        separator = ", ";
    }
    if (merge->boundary_conflict) bone_text_appendf(out, "%s1 boundary change", separator);
    bone_text_append_string(out, "\n");
}

/* The conflict report of package mode. */
static bool bone_merge_conflict_report(BoneText *out, const BoneMerge *merge) {
    BoneMergeSorted *sorted = bone_merge_sorted(merge);
    if (sorted == NULL) return false;
    for (size_t index = 0; index < merge->file_count; ++index) {
        const BoneMergeOutFile *file = &merge->files[index];
        if (!file->module_conflict) continue;
        bone_text_appendf(out, "conflict  module line of %s\n", file->relative[0] == '\0'
            ? "the file" : file->relative);
        bone_text_appendf(out, "  ours declares:   module %s\n",
            merge->sides[BONE_OURS].index.files[file->side_file[BONE_OURS]].module);
        bone_text_appendf(out, "  theirs declares: module %s\n\n",
            merge->sides[BONE_THEIRS].index.files[file->side_file[BONE_THEIRS]].module);
    }
    for (size_t index = 0; index < merge->entry_count; ++index) {
        const BoneMergeEntry *entry = &merge->entries[sorted[index].entry];
        if (entry->action != BONE_MERGE_CONFLICT) continue;
        bone_text_append_string(out, "conflict  ");
        bone_merge_append_name(out, sorted[index].key);
        bone_text_appendf(out, "  (%s)\n", bone_merge_conflict_phrase(entry->conflict));
        bone_merge_describe_side(out, merge, entry, BONE_OURS);
        bone_merge_describe_side(out, merge, entry, BONE_THEIRS);
        bone_text_append_string(out, "\n");
    }
    free(sorted);
    if (merge->boundary_conflict) {
        bone_text_append_string(out, "conflict  boundaries of " BONE_PACKAGE_MANIFEST
            "  (changed by theirs; the manifest is not merged)\n");
        for (int side = BONE_OURS; side <= BONE_THEIRS; ++side) {
            const BoneText *change = &merge->boundary_changes[side];
            bone_text_appendf(out, "  %s:%s %s\n", bone_merge_side_name[side],
                side == BONE_OURS ? "  " : "", change->length == 0 ? "unchanged" : change->text);
        }
        bone_text_append_string(out, "\n");
    }
    bone_merge_conflict_summary(out, merge);
    bone_text_append_string(out, "nothing was written\n");
    return !out->failed;
}

/* How ours and theirs changed base's boundaries, and whether that is a
   conflict; judged on the files of all three. False when out of memory. */
static bool bone_merge_boundaries(BoneMerge *merge) {
    BoneBoundaryMeaning *meanings[BONE_SIDES] = {NULL, NULL, NULL};
    bool complete = true;
    for (int side = 0; side < BONE_SIDES && complete; ++side) {
        meanings[side] = bone_compilation_boundary_meaning(merge->sides[side].session);
        complete = meanings[side] != NULL;
    }
    bool changed[BONE_SIDES] = {false, false, false};
    for (int side = BONE_OURS; complete && side <= BONE_THEIRS; ++side) {
        int other = side == BONE_OURS ? BONE_THEIRS : BONE_OURS;
        complete = bone_boundary_compare(meanings[BONE_BASE], meanings[side], meanings[other],
                NULL, &merge->boundary_changes[side], &changed[side])
            && bone_text_finish(&merge->boundary_changes[side]);
    }
    bool differ = false;
    if (complete && changed[BONE_THEIRS]) {
        complete = bone_boundary_compare(meanings[BONE_OURS], meanings[BONE_THEIRS],
            meanings[BONE_BASE], NULL, NULL, &differ);
    }
    merge->boundary_conflict = complete && changed[BONE_THEIRS] && differ;
    for (int side = 0; side < BONE_SIDES; ++side) bone_boundary_meaning_free(meanings[side]);
    return complete;
}

static const char *bone_merge_by(const BoneMergeEntry *entry, BoneMergeChange change) {
    bool ours = entry->change[BONE_OURS] == change;
    bool theirs = entry->change[BONE_THEIRS] == change;
    return ours && theirs ? "both sides" : ours ? "ours" : "theirs";
}

/* One line per declaration taken from theirs, added, removed or moved. */
static bool bone_merge_success_lines(BoneText *out, const BoneMerge *merge) {
    BoneMergeSorted *sorted = bone_merge_sorted(merge);
    if (sorted == NULL) return false;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        const BoneMergeEntry *entry = &merge->entries[sorted[index].entry];
        const BoneIndexDeclaration *key = sorted[index].key;
        const char *file = entry->file == BONE_MERGE_NONE ? "" : merge->files[entry->file].relative;
        bool has_base = entry->declaration[BONE_BASE] != BONE_MERGE_NONE;
        const char *status = NULL;
        BoneText detail = {0};
        if (entry->action == BONE_MERGE_REMOVE) {
            status = "removed";
            bone_text_appendf(&detail, "by %s", bone_merge_by(entry, BONE_CHANGE_REMOVED));
        } else if (!has_base) {
            status = "added";
            bone_text_appendf(&detail, "by %s", bone_merge_by(entry, BONE_CHANGE_ADDED));
            if (file[0] != '\0') bone_text_appendf(&detail, ", in %s", file);
        } else if (entry->change[BONE_OURS] == BONE_CHANGE_CHANGED
            && entry->change[BONE_THEIRS] == BONE_CHANGE_CHANGED) {
            status = "both";
            bone_text_append_string(&detail, "changed identically by both sides");
        } else if (entry->text_side == BONE_THEIRS) {
            status = "theirs";
            bone_text_append_string(&detail, "changed by theirs");
        }
        if (entry->moved && entry->file_side == BONE_THEIRS && entry->action == BONE_MERGE_KEEP) {
            if (status == NULL) status = "moved";
            else bone_text_append_string(&detail, ";");
            bone_text_appendf(&detail, "%smoved to %s by theirs",
                detail.length == 0 ? "" : " ", file);
        }
        if (status != NULL && bone_text_finish(&detail)) {
            bone_text_appendf(out, "%-8s %-14s ", status, bone_declaration_kind_word(key->kind));
            bone_declaration_append_path(out, key);
            bone_text_appendf(out, "  (%s)\n", detail.text);
        } else if (detail.failed) {
            out->failed = true;
        }
        bone_text_free(&detail);
    }
    free(sorted);
    for (size_t index = 0; index < merge->file_count; ++index) {
        const BoneMergeOutFile *file = &merge->files[index];
        if (file->keep || file->side_file[BONE_OURS] == BONE_MERGE_NONE) continue;
        bone_text_appendf(out, "%-8s %-14s %s  (deleted by theirs; no declarations left)\n",
            "removed", "file", file->relative);
    }
    return !out->failed;
}

/* What happened to an entry, for attributing a diagnostic. */
static void bone_merge_history(BoneText *out, const BoneMerge *merge, const BoneMergeEntry *entry) {
    if (entry->declaration[BONE_BASE] == BONE_MERGE_NONE) {
        bone_text_appendf(out, "added by %s", bone_merge_by(entry, BONE_CHANGE_ADDED));
    } else if (entry->change[BONE_OURS] == BONE_CHANGE_CHANGED
        && entry->change[BONE_THEIRS] == BONE_CHANGE_CHANGED) {
        bone_text_append_string(out, "changed identically by both sides");
    } else if (entry->change[BONE_OURS] == BONE_CHANGE_CHANGED) {
        bone_text_append_string(out, "last changed by ours");
    } else if (entry->change[BONE_THEIRS] == BONE_CHANGE_CHANGED) {
        bone_text_append_string(out, "last changed by theirs");
    } else {
        bone_text_append_string(out, "unchanged on both sides since base");
    }
    if (entry->moved) {
        bone_text_appendf(out, "; moved to %s by %s", merge->files[entry->file].relative,
            bone_merge_side_name[entry->file_side]);
    }
}

/* ---- Loading --------------------------------------------------------------- */

static void bone_merge_free(BoneMerge *merge) {
    for (int side = 0; side < BONE_SIDES; ++side) bone_text_free(&merge->boundary_changes[side]);
    for (int side = 0; side < BONE_SIDES; ++side) bone_merge_side_free(&merge->sides[side]);
    for (size_t index = 0; index < merge->file_count; ++index) {
        free(merge->files[index].order);
        free(merge->files[index].text);
    }
    free(merge->files);
    free(merge->entries);
    memset(merge, 0, sizeof(*merge));
}

static void bone_merge_init(BoneMerge *merge) {
    memset(merge, 0, sizeof(*merge));
    for (int side = 0; side < BONE_SIDES; ++side) {
        bone_package_init(&merge->sides[side].package);
        bone_declaration_index_init(&merge->sides[side].index);
    }
}

/* Matches, decides and places; false only when memory runs out. */
static bool bone_merge_run(BoneMerge *merge) {
    for (int side = 0; side < BONE_SIDES; ++side) {
        if (!bone_merge_analyze(&merge->sides[side])) return false;
    }
    if (!bone_merge_match(merge)) return false;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        bone_merge_decide(merge, &merge->entries[index]);
    }
    return bone_merge_place(merge);
}

static void bone_merge_render_compile_failure(FILE *errors, const BoneCompilationSession *session) {
    (void)bone_compilation_diagnostics_render_human(errors, session);
    const char *limit = bone_compilation_resource_limit(session);
    if (limit != NULL) {
        fprintf(errors, "bone: compilation stopped at a compiler resource limit: %s\n", limit);
    } else if (bone_compilation_diagnostic_count(session) == 0) {
        const char *error = bone_compilation_error(session);
        fprintf(errors, "bone: %s\n", error != NULL ? error
            : "compilation stopped because the compiler ran out of memory");
    }
}

/* ---- Writing ------------------------------------------------------------------ */

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} BoneMergePaths;

static bool bone_merge_paths_add(BoneMergePaths *paths, char *path) {
    if (path == NULL) return false;
    if (paths->count == paths->capacity) {
        size_t capacity = paths->capacity == 0 ? 8 : paths->capacity * 2;
        char **grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(paths->items, capacity * sizeof(*grown));
        if (grown == NULL) {
            free(path);
            return false;
        }
        paths->items = grown;
        paths->capacity = capacity;
    }
    paths->items[paths->count++] = path;
    return true;
}

static void bone_merge_paths_free(BoneMergePaths *paths) {
    for (size_t index = 0; index < paths->count; ++index) free(paths->items[index]);
    free(paths->items);
    memset(paths, 0, sizeof(*paths));
}

static bool bone_merge_write_all(int descriptor, const char *text, size_t length) {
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

/* Writes, syncs and closes descriptor; the mode is applied when not zero. */
static bool bone_merge_fill(int descriptor, const char *text, mode_t mode) {
    bool complete = bone_merge_write_all(descriptor, text, strlen(text));
    if (complete && mode != 0 && fchmod(descriptor, mode) != 0) complete = false;
    if (complete && fsync(descriptor) != 0) complete = false;
    int error = errno;
    if (close(descriptor) != 0 && complete) {
        complete = false;
        error = errno;
    }
    errno = error;
    return complete;
}

static bool bone_merge_sync_directory(const char *directory) {
    int descriptor = open(directory, O_RDONLY);
    if (descriptor < 0) return false;
    bool complete = fsync(descriptor) == 0;
    int error = errno;
    (void)close(descriptor);
    errno = error;
    return complete;
}

static char *bone_merge_parent(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) return bone_merge_copy(".", 1);
    if (slash == path) return bone_merge_copy("/", 1);
    return bone_merge_copy(path, (size_t)(slash - path));
}

static bool bone_merge_sync_parent(const char *path) {
    char *parent = bone_merge_parent(path);
    if (parent == NULL) {
        errno = ENOMEM;
        return false;
    }
    bool complete = bone_merge_sync_directory(parent);
    free(parent);
    return complete;
}

/* Creates the missing parent directories of root/relative, recording each. */
static bool bone_merge_make_parents(const char *root, const char *relative,
    BoneMergePaths *created) {
    for (const char *slash = strchr(relative, '/'); slash != NULL;
         slash = strchr(slash + 1, '/')) {
        char *part = bone_merge_copy(relative, (size_t)(slash - relative));
        char *directory = part == NULL ? NULL : bone_merge_join_path(root, part);
        free(part);
        if (directory == NULL) {
            errno = ENOMEM;
            return false;
        }
        if (mkdir(directory, 0777) == 0) {
            if (!bone_merge_paths_add(created, directory)) {
                errno = ENOMEM;
                return false;
            }
            continue;
        }
        int error = errno;
        struct stat status;
        bool exists = error == EEXIST && stat(directory, &status) == 0 && S_ISDIR(status.st_mode);
        free(directory);
        if (!exists) {
            errno = error;
            return false;
        }
    }
    return true;
}

typedef enum {
    BONE_MERGE_OUTPUT_NEW,
    BONE_MERGE_OUTPUT_EMPTY,
    BONE_MERGE_OUTPUT_IN_PLACE,
} BoneMergeOutputMode;

static bool bone_merge_directory_empty(const char *path, bool *empty) {
    DIR *directory = opendir(path);
    if (directory == NULL) return false;
    *empty = true;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
            *empty = false;
            break;
        }
    }
    (void)closedir(directory);
    return true;
}

/* Decides how output is written; false (after a message) when it cannot be. */
static bool bone_merge_output_mode(const char *output, const char *ours, bool directory,
    BoneMergeOutputMode *mode, FILE *errors) {
    struct stat status;
    if (lstat(output, &status) != 0) {
        if (errno == ENOENT) {
            *mode = BONE_MERGE_OUTPUT_NEW;
            return true;
        }
        fprintf(errors, "bone: cannot inspect output '%s': %s\n", output, strerror(errno));
        return false;
    }
    if (!S_ISDIR(status.st_mode)) {
        fprintf(errors, "bone: output '%s' exists and is not a directory\n", output);
        return false;
    }
    struct stat ours_status;
    if (directory && stat(ours, &ours_status) == 0 && ours_status.st_dev == status.st_dev
        && ours_status.st_ino == status.st_ino) {
        *mode = BONE_MERGE_OUTPUT_IN_PLACE;
        return true;
    }
    bool empty = false;
    if (!bone_merge_directory_empty(output, &empty)) {
        fprintf(errors, "bone: cannot read output directory '%s': %s\n", output, strerror(errno));
        return false;
    }
    if (!empty) {
        fprintf(errors, "bone: output directory '%s' is not empty; give a new or empty directory, "
            "or ours' own package directory\n", output);
        return false;
    }
    *mode = BONE_MERGE_OUTPUT_EMPTY;
    return true;
}

/* Writes a new package directory: staged in a sibling, then renamed into place. */
static bool bone_merge_write_new(const char *output, const BoneMerge *merge,
    const char *single_name, FILE *errors) {
    size_t length = strlen(output);
    while (length > 1 && output[length - 1] == '/') --length;
    BoneText staging = {0};
    bool made = false;
    for (unsigned attempt = 0; attempt < 100 && !made; ++attempt) {
        staging.length = 0;
        bone_text_append(&staging, output, length);
        bone_text_appendf(&staging, ".bone-merge.%ld.%u", (long)getpid(), attempt);
        if (!bone_text_finish(&staging)) {
            bone_text_free(&staging);
            fputs("bone: out of memory while writing the merge\n", errors);
            return false;
        }
        made = mkdir(staging.text, 0777) == 0;
        if (!made && errno != EEXIST) break;
    }
    if (!made) {
        fprintf(errors, "bone: cannot create staging directory for '%s': %s\n", output,
            strerror(errno));
        bone_text_free(&staging);
        return false;
    }
    BoneMergePaths created = {0};
    bool complete = true;
    for (size_t index = 0; index < merge->file_count && complete; ++index) {
        const BoneMergeOutFile *file = &merge->files[index];
        if (!file->keep) continue;
        const char *relative = file->relative[0] == '\0' ? single_name : file->relative;
        complete = bone_merge_make_parents(staging.text, relative, &created);
        char *path = complete ? bone_merge_join_path(staging.text, relative) : NULL;
        if (complete && path == NULL) {
            complete = false;
            errno = ENOMEM;
        }
        int descriptor = complete ? open(path, O_WRONLY | O_CREAT | O_EXCL, 0666) : -1;
        if (descriptor < 0) {
            complete = false;
            free(path);
        } else if (!bone_merge_paths_add(&created, path)) {
            /* path is freed; remove the new file before reporting. */
            char *again = bone_merge_join_path(staging.text, relative);
            if (again != NULL) (void)unlink(again);
            free(again);
            (void)close(descriptor);
            complete = false;
            errno = ENOMEM;
        } else {
            complete = bone_merge_fill(descriptor, file->text, 0);
        }
        if (!complete) {
            fprintf(errors, "bone: cannot write merged '%s': %s\n", relative, strerror(errno));
        }
    }
    if (complete) {
        for (size_t index = created.count; index > 0 && complete; --index) {
            struct stat status;
            if (stat(created.items[index - 1], &status) == 0 && S_ISDIR(status.st_mode)) {
                complete = bone_merge_sync_directory(created.items[index - 1]);
            }
        }
        complete = complete && bone_merge_sync_directory(staging.text);
        if (complete && rename(staging.text, output) != 0) complete = false;
        if (!complete) {
            fprintf(errors, "bone: cannot move the merged package into '%s': %s\n", output,
                strerror(errno));
        } else if (!bone_merge_sync_parent(output)) {
            fprintf(errors, "bone: warning: cannot sync the parent of '%s': %s\n", output,
                strerror(errno));
        }
    }
    if (!complete) {
        for (size_t index = created.count; index > 0; --index) {
            const char *path = created.items[index - 1];
            if (remove(path) != 0) {
                fprintf(errors, "bone: warning: cannot remove staged '%s': %s\n", path,
                    strerror(errno));
            }
        }
        if (rmdir(staging.text) != 0) {
            fprintf(errors, "bone: warning: cannot remove staging directory '%s': %s\n",
                staging.text, strerror(errno));
        }
    }
    bone_merge_paths_free(&created);
    bone_text_free(&staging);
    return complete;
}

typedef struct {
    char *path;
    char *temporary;
    char *backup;
    const char *text;
    bool remove;
    bool exists;
    bool original_in_backup;
    mode_t mode;
} BoneMergeWrite;

static bool bone_merge_reserve(const char *path, const char *suffix, char **reserved, int *fd) {
    BoneText name = {0};
    bone_text_append_string(&name, path);
    bone_text_append_string(&name, suffix);
    if (!bone_text_finish(&name)) {
        bone_text_free(&name);
        errno = ENOMEM;
        return false;
    }
    *fd = mkstemp(name.text);
    if (*fd < 0) {
        bone_text_free(&name);
        return false;
    }
    *reserved = name.text;
    return true;
}

static bool bone_merge_file_equals(const char *path, const char *text) {
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) return false;
    char *current = NULL;
    size_t length = 0;
    bool read = bone_patch_read_stream(stream, &current, &length);
    (void)fclose(stream);
    bool equal = read && length == strlen(text) && memcmp(current, text, length) == 0;
    free(current);
    return equal;
}

/* Rewrites ours' package directory in place, all files or none. */
static bool bone_merge_write_in_place(const char *root, const BoneMerge *merge, FILE *errors,
    BoneText *report, bool *wrote_any) {
    const BoneMergeSide *ours = &merge->sides[BONE_OURS];
    size_t capacity = merge->file_count + ours->file_count;
    BoneMergeWrite *writes = calloc(capacity == 0 ? 1 : capacity, sizeof(*writes));
    BoneMergePaths created = {0};
    if (writes == NULL) {
        fputs("bone: out of memory while writing the merge\n", errors);
        return false;
    }
    size_t count = 0;
    bool complete = true;
    for (size_t index = 0; index < merge->file_count && complete; ++index) {
        const BoneMergeOutFile *file = &merge->files[index];
        bool in_ours = file->side_file[BONE_OURS] != BONE_MERGE_NONE;
        if (!file->keep && !in_ours) continue;
        char *path = bone_merge_join_path(root, file->relative);
        if (path == NULL) {
            complete = false;
            errno = ENOMEM;
            break;
        }
        if (file->keep && bone_merge_file_equals(path, file->text)) {
            free(path);
            continue;
        }
        BoneMergeWrite *write = &writes[count++];
        write->path = path;
        write->text = file->text;
        write->remove = !file->keep;
        struct stat status;
        write->exists = lstat(path, &status) == 0;
        write->mode = write->exists ? (mode_t)(status.st_mode & 07777) : (mode_t)0644;
        if (write->exists && !S_ISREG(status.st_mode)) {
            fprintf(errors, "bone: refusing to replace non-regular file '%s'\n", path);
            complete = false;
            break;
        }
        int descriptor = -1;
        if (!write->remove) {
            complete = bone_merge_make_parents(root, file->relative, &created)
                && bone_merge_reserve(path, ".bone-merge-stage.XXXXXX", &write->temporary,
                    &descriptor)
                && bone_merge_fill(descriptor, file->text, write->mode);
        }
        if (complete && write->exists) {
            complete = bone_merge_reserve(path, ".bone-merge-backup.XXXXXX", &write->backup,
                &descriptor) && close(descriptor) == 0;
        }
        if (!complete) fprintf(errors, "bone: cannot stage '%s': %s\n", path, strerror(errno));
    }
    size_t committed = 0;
    if (complete) {
        for (; committed < count; ++committed) {
            BoneMergeWrite *write = &writes[committed];
            if (write->exists) {
                if (rename(write->path, write->backup) != 0) break;
                write->original_in_backup = true;
            }
            if (!write->remove) {
                if (rename(write->temporary, write->path) != 0) break;
                free(write->temporary);
                write->temporary = NULL;
            }
        }
        if (committed != count) {
            fprintf(errors, "bone: cannot commit '%s': %s\n", writes[committed].path,
                strerror(errno));
            complete = false;
        }
    }
    if (!complete) {
        for (size_t index = committed + 1; index > 0; --index) {
            if (index - 1 >= count) continue;
            BoneMergeWrite *write = &writes[index - 1];
            if (!write->original_in_backup) {
                if (!write->exists && write->temporary == NULL && !write->remove) {
                    (void)unlink(write->path);
                }
                continue;
            }
            if (rename(write->backup, write->path) != 0) {
                fprintf(errors, "bone: cannot restore '%s' from '%s': %s\n", write->path,
                    write->backup, strerror(errno));
            } else {
                write->original_in_backup = false;
            }
        }
        for (size_t index = created.count; index > 0; --index) {
            (void)rmdir(created.items[index - 1]);
        }
    }
    for (size_t index = 0; index < count; ++index) {
        BoneMergeWrite *write = &writes[index];
        if (complete) {
            (void)bone_merge_sync_parent(write->path);
            bone_text_appendf(report, "%s %s\n", write->remove ? "removed" : "wrote", write->path);
            *wrote_any = true;
        }
        if (write->temporary != NULL) (void)unlink(write->temporary);
        if (write->backup != NULL && !write->original_in_backup) (void)unlink(write->backup);
        else if (write->backup != NULL && complete) (void)unlink(write->backup);
        free(write->temporary);
        free(write->backup);
        free(write->path);
    }
    free(writes);
    bone_merge_paths_free(&created);
    return complete;
}

/* ---- Package mode -------------------------------------------------------------- */

/* Which merge entry an aggregate offset of the merged package falls in. */
static size_t bone_merge_locate(const BoneMerge *merge, const BonePackage *package, size_t offset) {
    for (size_t index = 0; index < package->file_count; ++index) {
        const BonePackageFile *file = &package->files[index];
        if (offset < file->aggregate_start || offset > file->aggregate_end) continue;
        char *module = bone_merge_copy_compact(package->source.text + file->module_name.start,
            file->module_name.end - file->module_name.start);
        if (module == NULL) return BONE_MERGE_NONE;
        size_t found = BONE_MERGE_NONE;
        for (size_t item = file->item_start; item < file->item_start + file->item_count
             && found == BONE_MERGE_NONE; ++item) {
            const BoneSyntaxItem *syntax = &package->syntax.items[item];
            if (offset < syntax->span.start || offset >= syntax->span.end) continue;
            char *name = bone_declaration_item_name(&package->source, syntax);
            char *stable = bone_declaration_item_stable(&package->source, syntax);
            for (size_t entry = 0; name != NULL && stable != NULL && entry < merge->entry_count;
                 ++entry) {
                const BoneMergeEntry *candidate = &merge->entries[entry];
                if (candidate->action == BONE_MERGE_REMOVE) continue;
                if (bone_merge_identity_matches(bone_merge_any(merge, candidate), syntax->kind,
                    module, name, stable)) {
                    found = entry;
                    break;
                }
            }
            free(name);
            free(stable);
        }
        free(module);
        return found;
    }
    return BONE_MERGE_NONE;
}

/* Explains a merged package that does not check: the semantic conflict. */
static void bone_merge_semantic_report(FILE *errors, const BoneMerge *merge,
    const BoneCompilationSession *session, size_t count, const char *root, bool is_directory,
    const char *const *paths, const char *const *texts) {
    fputs("bone: semantic conflict: the merged declarations do not check together; "
        "nothing was written\n"
        "bone: positions below refer to the merged text, which exists only in memory\n", errors);
    bone_merge_render_compile_failure(errors, session);
    BonePackage package;
    BoneDiagnostics diagnostics;
    char error[256];
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    bool loaded = bone_package_load_texts(&package, root, is_directory, count, paths, texts,
        &diagnostics, error, sizeof(error));
    BoneText out = {0};
    bone_text_append_string(&out, "\nwhere the errors are, and which side last changed each "
        "declaration:\n");
    size_t diagnostic_count = bone_compilation_diagnostic_count(session);
    for (size_t index = 0; index < diagnostic_count; ++index) {
        BoneCompilationDiagnosticView view;
        if (!bone_compilation_diagnostic_at(session, index, &view)
            || view.severity != BONE_COMPILATION_DIAGNOSTIC_ERROR) continue;
        size_t entry = loaded ? bone_merge_locate(merge, &package, view.span.start)
            : BONE_MERGE_NONE;
        bone_text_appendf(&out, "  %s ", view.code);
        if (entry == BONE_MERGE_NONE) {
            const BonePackageFile *file = loaded
                ? bone_package_file_at(&package, view.span.start) : NULL;
            if (file != NULL) {
                bone_text_appendf(&out, "outside any declaration of %s (module line or "
                    "`use` lines)\n", file->path);
            } else {
                bone_text_append_string(&out, "outside any declaration\n");
            }
            continue;
        }
        const BoneMergeEntry *located = &merge->entries[entry];
        bone_text_append_string(&out, "in ");
        bone_merge_append_name(&out, bone_merge_any(merge, located));
        bone_text_append_string(&out, ": ");
        bone_merge_history(&out, merge, located);
        bone_text_append_string(&out, "\n");
    }
    BoneMergeSorted *sorted = bone_merge_sorted(merge);
    if (sorted != NULL) {
        bone_text_append_string(&out, "\nwhat each side changed:\n");
        size_t listed = 0;
        for (int side = BONE_OURS; side <= BONE_THEIRS; ++side) {
            for (size_t index = 0; index < merge->entry_count; ++index) {
                const BoneMergeEntry *entry = &merge->entries[sorted[index].entry];
                const char *verb = entry->change[side] == BONE_CHANGE_CHANGED ? "changed"
                    : entry->change[side] == BONE_CHANGE_ADDED ? "added"
                    : entry->change[side] == BONE_CHANGE_REMOVED ? "removed" : NULL;
                if (verb == NULL) continue;
                bone_text_appendf(&out, "  %-7s %-8s ", bone_merge_side_name[side], verb);
                bone_merge_append_name(&out, sorted[index].key);
                bone_text_append_string(&out, "\n");
                if (entry->change[side] == BONE_CHANGE_CHANGED) {
                    bone_merge_append_delta(&out, merge, BONE_BASE,
                        bone_merge_declaration(merge, entry, BONE_BASE), side,
                        bone_merge_declaration(merge, entry, side));
                }
                ++listed;
            }
        }
        if (listed == 0) bone_text_append_string(&out, "  (no declaration changes)\n");
        free(sorted);
    } else {
        out.failed = true;
    }
    if (bone_text_finish(&out)) fputs(out.text, errors);
    else fputs("bone: out of memory while explaining the semantic conflict\n", errors);
    bone_text_free(&out);
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
}

static int bone_merge_compare_files(const void *left, const void *right) {
    const BoneMergeOutFile *a = *(const BoneMergeOutFile *const *)left;
    const BoneMergeOutFile *b = *(const BoneMergeOutFile *const *)right;
    return strcmp(a->relative, b->relative);
}

int bone_merge_packages(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *output,
    bool dry_run,
    FILE *out,
    FILE *errors
) {
    const char *operands[BONE_SIDES] = {base, ours, theirs};
    bool directories[BONE_SIDES];
    for (int side = 0; side < BONE_SIDES; ++side) {
        struct stat status;
        if (stat(operands[side], &status) != 0) {
            fprintf(errors, "bone: cannot read %s '%s': %s\n", bone_merge_side_name[side],
                operands[side], strerror(errno));
            return BONE_MERGE_EXIT_CONFLICT;
        }
        directories[side] = S_ISDIR(status.st_mode);
    }
    if (directories[BONE_BASE] != directories[BONE_OURS]
        || directories[BONE_BASE] != directories[BONE_THEIRS]) {
        fputs("bone: merge needs three package directories or three source files\n", errors);
        return BONE_MERGE_EXIT_USAGE;
    }
    bool is_directory = directories[BONE_OURS];
    BoneMergeOutputMode mode = BONE_MERGE_OUTPUT_NEW;
    if (output != NULL && !dry_run
        && !bone_merge_output_mode(output, ours, is_directory, &mode, errors)) {
        return BONE_MERGE_EXIT_USAGE;
    }

    BoneMerge merge;
    bone_merge_init(&merge);
    int result = BONE_MERGE_EXIT_CONFLICT;
    BoneCompilationSession *merged = NULL;
    BoneDeclarationIndex merged_index;
    bone_declaration_index_init(&merged_index);
    BoneMergeOutFile **kept = NULL;
    const char **paths = NULL;
    const char **texts = NULL;
    char **owned_paths = NULL;
    size_t kept_count = 0;
    BoneText report = {0};
    bool no_memory = false;

    bool checked = true;
    for (int side = 0; side < BONE_SIDES; ++side) {
        BoneMergeSide *current = &merge.sides[side];
        current->operand = operands[side];
        current->is_directory = is_directory;
        current->session = bone_compilation_create();
        if (current->session == NULL) {
            no_memory = true;
            goto finish;
        }
        BoneCompilationOutcome outcome
            = bone_compilation_compile_path(current->session, operands[side]);
        if (outcome != BONE_COMPILATION_SUCCEEDED) {
            fprintf(errors, "bone: %s '%s' does not check; nothing was merged\n",
                bone_merge_side_name[side], operands[side]);
            bone_merge_render_compile_failure(errors, current->session);
            checked = false;
        } else if (!bone_compilation_declaration_index(current->session, &current->index)) {
            no_memory = true;
            goto finish;
        }
    }
    if (!checked) goto finish;
    if (!bone_merge_run(&merge) || (is_directory && !bone_merge_boundaries(&merge))) {
        no_memory = true;
        goto finish;
    }
    if (bone_merge_conflict_total(&merge) != 0) {
        if (!bone_merge_conflict_report(&report, &merge) || !bone_text_finish(&report)) {
            no_memory = true;
            goto finish;
        }
        fputs(report.text, out);
        goto finish;
    }

    kept = calloc(merge.file_count == 0 ? 1 : merge.file_count, sizeof(*kept));
    if (kept == NULL) {
        no_memory = true;
        goto finish;
    }
    for (size_t index = 0; index < merge.file_count; ++index) {
        BoneMergeOutFile *file = &merge.files[index];
        if (!file->keep) continue;
        if (!bone_merge_render_file(&merge, file, false)) {
            no_memory = true;
            goto finish;
        }
        kept[kept_count++] = file;
    }
    if (kept_count > 1) qsort(kept, kept_count, sizeof(*kept), bone_merge_compare_files);
    const char *label_root = output != NULL ? output : ours;
    const char *single_name = bone_merge_basename(ours);
    paths = calloc(kept_count + 1, sizeof(*paths));
    texts = calloc(kept_count + 1, sizeof(*texts));
    owned_paths = calloc(kept_count + 1, sizeof(*owned_paths));
    if (paths == NULL || texts == NULL || owned_paths == NULL) {
        no_memory = true;
        goto finish;
    }
    for (size_t index = 0; index < kept_count; ++index) {
        const char *relative = kept[index]->relative;
        owned_paths[index] = is_directory ? bone_merge_join_path(label_root, relative)
            : output != NULL ? bone_merge_join_path(label_root, single_name)
            : bone_merge_copy_string(ours);
        if (owned_paths[index] == NULL) {
            no_memory = true;
            goto finish;
        }
        BoneMergeFormat formatted = bone_merge_format(&kept[index]->text, owned_paths[index]);
        if (formatted == BONE_MERGE_FORMAT_NO_MEMORY) {
            no_memory = true;
            goto finish;
        }
        paths[index] = owned_paths[index];
        texts[index] = kept[index]->text;
    }
    /* The manifest is not merged: a directory package is checked with the
       dependencies that ours's manifest names. */
    const char *compile_root = is_directory ? ours
        : kept_count != 0 ? paths[0] : label_root;
    merged = bone_compilation_create();
    if (merged == NULL) {
        no_memory = true;
        goto finish;
    }
    if (is_directory && !bone_compilation_set_files_directory(merged, label_root)) {
        no_memory = true;
        goto finish;
    }
    BoneCompilationOutcome outcome = bone_compilation_compile_files(merged, compile_root,
        is_directory, kept_count, paths, texts);
    if (outcome != BONE_COMPILATION_SUCCEEDED) {
        bone_merge_semantic_report(errors, &merge, merged, kept_count, compile_root,
            is_directory, paths, texts);
        goto finish;
    }
    if (!bone_compilation_declaration_index(merged, &merged_index)
        || !bone_merge_success_lines(&report, &merge)) {
        no_memory = true;
        goto finish;
    }
    for (int side = BONE_OURS; side <= BONE_THEIRS; ++side) {
        if (merge.boundary_changes[side].length == 0) continue;
        bone_text_appendf(&report, "%-8s %-14s %s  (by %s; ours' manifest is kept)\n",
            bone_merge_side_name[side], "boundaries", merge.boundary_changes[side].text,
            bone_merge_side_name[side]);
    }
    if (dry_run) {
        for (size_t index = 0; index < kept_count; ++index) {
            bone_text_appendf(&report, "dry run, would write %s\n", paths[index]);
        }
    } else if (mode == BONE_MERGE_OUTPUT_IN_PLACE) {
        bool wrote_any = false;
        if (!bone_merge_write_in_place(output, &merge, errors, &report, &wrote_any)) {
            goto finish;
        }
        if (!wrote_any) bone_text_appendf(&report, "%s already holds the merge\n", output);
    } else {
        if (!bone_merge_write_new(output, &merge, single_name, errors)) goto finish;
        for (size_t index = 0; index < kept_count; ++index) {
            bone_text_appendf(&report, "wrote %s\n", paths[index]);
        }
    }
    bone_text_append_string(&report, "\n");
    BoneContractDiffOptions held = {.source = BONE_DIFF_SOURCE_NONE};
    BoneHeldName *base_held = NULL;
    BoneHeldName *merged_held = NULL;
    bool rendered = bone_compilation_boundary_held_names(merge.sides[BONE_BASE].session,
            &base_held, &held.old_held_count)
        && bone_compilation_boundary_held_names(merged, &merged_held, &held.new_held_count);
    held.old_held = base_held;
    held.new_held = merged_held;
    rendered = rendered
        && bone_contract_diff_render(&report, &merge.sides[BONE_BASE].index, &merged_index, &held);
    for (size_t index = 0; index < held.old_held_count; ++index) free(base_held[index].name);
    for (size_t index = 0; index < held.new_held_count; ++index) free(merged_held[index].name);
    free(base_held);
    free(merged_held);
    if (!rendered || !bone_text_finish(&report)) {
        no_memory = true;
        if (!dry_run) fputs("bone: the merge was written, but its report is incomplete\n", errors);
        goto finish;
    }
    fputs(report.text, out);
    result = BONE_MERGE_EXIT_MERGED;

finish:
    if (no_memory) fputs("bone: out of memory while merging\n", errors);
    bone_text_free(&report);
    if (owned_paths != NULL) {
        for (size_t index = 0; index < kept_count; ++index) free(owned_paths[index]);
    }
    free(owned_paths);
    free(paths);
    free(texts);
    free(kept);
    bone_declaration_index_free(&merged_index);
    bone_compilation_free(merged);
    bone_merge_free(&merge);
    return result;
}

/* ---- File mode ------------------------------------------------------------------ */

static bool bone_merge_read_file(const char *path, char **text, FILE *errors) {
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) {
        fprintf(errors, "bone: cannot open '%s': %s\n", path, strerror(errno));
        return false;
    }
    size_t length = 0;
    bool read = bone_patch_read_stream(stream, text, &length);
    (void)fclose(stream);
    if (!read) {
        fprintf(errors, "bone: cannot read '%s'\n", path);
        return false;
    }
    if (strlen(*text) != length) {
        fprintf(errors, "bone: '%s' contains a NUL byte\n", path);
        free(*text);
        *text = NULL;
        return false;
    }
    return true;
}

/* Replaces path with text through a synced sibling and a rename. */
static bool bone_merge_replace_file(const char *path, const char *text, FILE *errors) {
    struct stat status;
    mode_t mode = 0644;
    if (lstat(path, &status) == 0) {
        if (!S_ISREG(status.st_mode)) {
            fprintf(errors, "bone: refusing to replace non-regular file '%s'\n", path);
            return false;
        }
        mode = (mode_t)(status.st_mode & 07777);
    }
    char *temporary = NULL;
    int descriptor = -1;
    bool complete = bone_merge_reserve(path, ".bone-merge.XXXXXX", &temporary, &descriptor)
        && bone_merge_fill(descriptor, text, mode)
        && rename(temporary, path) == 0;
    if (!complete) {
        fprintf(errors, "bone: cannot write '%s': %s\n", path, strerror(errno));
        if (temporary != NULL) (void)unlink(temporary);
    } else {
        (void)bone_merge_sync_parent(path);
    }
    free(temporary);
    return complete;
}

int bone_merge_file(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *label,
    FILE *errors
) {
    const char *operands[BONE_SIDES] = {base, ours, theirs};
    const char *name = label != NULL ? label : ours;
    BoneMerge merge;
    bone_merge_init(&merge);
    char *texts[BONE_SIDES] = {NULL, NULL, NULL};
    int result = BONE_MERGE_EXIT_USAGE;
    bool no_memory = false;
    BoneText summary = {0};

    for (int side = 0; side < BONE_SIDES; ++side) {
        if (!bone_merge_read_file(operands[side], &texts[side], errors)) goto finish;
    }
    bool parsed = true;
    for (int side = 0; side < BONE_SIDES; ++side) {
        BoneMergeSide *current = &merge.sides[side];
        current->operand = operands[side];
        current->is_directory = false;
        BoneDiagnostics diagnostics;
        char error[512];
        bone_diagnostics_init(&diagnostics);
        const char *text = texts[side];
        current->package_live = true;
        bool loaded = bone_package_load_texts(&current->package, operands[side], false, 1,
            &operands[side], (const char *const *)&text, &diagnostics, error, sizeof(error));
        if (diagnostics.allocation_failed) {
            no_memory = true;
        } else if (!loaded || bone_diagnostics_has_errors(&diagnostics)) {
            fprintf(errors, "bone: merge-file %s: the %s version does not parse; "
                "leaving the file for git to report as conflicted\n", name,
                bone_merge_side_name[side]);
            if (!loaded) fprintf(errors, "bone: %s\n", error);
            else bone_package_diagnostics_render_human(errors, &current->package, &diagnostics);
            parsed = false;
        } else if (!bone_declaration_index_build(&current->index, &current->package, NULL)) {
            no_memory = true;
        }
        bone_diagnostics_free(&diagnostics);
        if (no_memory) goto finish;
    }
    if (!parsed) goto finish;
    if (!bone_merge_run(&merge)) {
        no_memory = true;
        goto finish;
    }
    bool conflicted = bone_merge_conflict_total(&merge) != 0;
    BoneMergeOutFile *file = merge.file_count != 0 ? &merge.files[0] : NULL;
    if (file == NULL || !bone_merge_render_file(&merge, file, true)) {
        no_memory = true;
        goto finish;
    }
    bool parses = true;
    if (!conflicted) {
        BoneMergeFormat formatted = bone_merge_format(&file->text, name);
        if (formatted == BONE_MERGE_FORMAT_NO_MEMORY) {
            no_memory = true;
            goto finish;
        }
        parses = formatted == BONE_MERGE_FORMATTED;
    }
    if (!bone_merge_replace_file(ours, file->text, errors)) goto finish;
    result = BONE_MERGE_EXIT_MERGED;
    if (!parses) {
        fprintf(errors, "bone: merge-file %s: the merged file does not format; "
            "review it before committing\n", name);
        result = BONE_MERGE_EXIT_CONFLICT;
    }
    if (conflicted) {
        result = BONE_MERGE_EXIT_CONFLICT;
        if (file->module_conflict) {
            bone_text_appendf(&summary, "bone: merge-file %s: conflict: module line differs\n",
                name);
        }
        BoneMergeSorted *sorted = bone_merge_sorted(&merge);
        if (sorted == NULL) {
            no_memory = true;
            goto finish;
        }
        for (size_t index = 0; index < merge.entry_count; ++index) {
            const BoneMergeEntry *entry = &merge.entries[sorted[index].entry];
            if (entry->action != BONE_MERGE_CONFLICT) continue;
            bone_text_appendf(&summary, "bone: merge-file %s: conflict: ", name);
            bone_merge_append_name(&summary, sorted[index].key);
            bone_text_appendf(&summary, " %s\n", bone_merge_conflict_phrase(entry->conflict));
        }
        free(sorted);
        if (!bone_text_finish(&summary)) {
            no_memory = true;
            goto finish;
        }
        fputs(summary.text, errors);
    }

finish:
    if (no_memory) {
        fprintf(errors, "bone: merge-file %s: out of memory\n", name);
        result = BONE_MERGE_EXIT_USAGE;
    }
    bone_text_free(&summary);
    for (int side = 0; side < BONE_SIDES; ++side) free(texts[side]);
    bone_merge_free(&merge);
    return result;
}
