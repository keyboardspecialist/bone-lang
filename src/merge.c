#define _POSIX_C_SOURCE 200809L

#include "sol/merge.h"

#include "sol/compilation.h"
#include "sol/contract_diff.h"
#include "sol/declaration_index.h"
#include "sol/diagnostic.h"
#include "sol/formatter.h"
#include "sol/package.h"
#include "sol/patch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SOL_MERGE_NONE SIZE_MAX

enum { SOL_BASE, SOL_OURS, SOL_THEIRS, SOL_SIDES };

static const char *const sol_merge_side_name[SOL_SIDES] = {"base", "ours", "theirs"};

typedef enum {
    SOL_CHANGE_ABSENT,
    SOL_CHANGE_UNCHANGED,
    SOL_CHANGE_CHANGED,
    SOL_CHANGE_ADDED,
    SOL_CHANGE_REMOVED,
} SolMergeChange;

typedef enum {
    SOL_MERGE_KEEP,
    SOL_MERGE_REMOVE,
    SOL_MERGE_CONFLICT,
} SolMergeAction;

typedef enum {
    SOL_CONFLICT_NONE,
    SOL_CONFLICT_CHANGED_BOTH,
    SOL_CONFLICT_REMOVED_CHANGED,
    SOL_CONFLICT_ADDED_BOTH,
} SolMergeConflict;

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
    SolSpan *use_spans;
    bool *use_grouped;
    size_t use_count;
} SolMergeFile;

typedef struct {
    const char *operand;
    bool is_directory;
    SolCompilationSession *session;
    SolPackage package;
    bool package_live;
    SolDeclarationIndex index;
    SolMergeFile *files;
    size_t file_count;
    /* Per declaration: start of the text between it and what precedes it. */
    size_t *gap_start;
    /* Per declaration: its merge entry. */
    size_t *entry;
} SolMergeSide;

typedef struct {
    size_t declaration[SOL_SIDES];
    SolMergeChange change[SOL_SIDES];
    SolMergeAction action;
    SolMergeConflict conflict;
    /* The side whose text (KEEP) and whose file (KEEP, CONFLICT) the result uses. */
    int text_side;
    int file_side;
    /* The supplying side put the declaration in another file than base. */
    bool moved;
    size_t file;
    bool placed;
} SolMergeEntry;

typedef struct {
    const char *relative;
    size_t side_file[SOL_SIDES];
    size_t *order;
    size_t order_count;
    bool keep;
    bool module_conflict;
    char *text;
} SolMergeOutFile;

typedef struct {
    SolMergeSide sides[SOL_SIDES];
    SolMergeEntry *entries;
    size_t entry_count;
    size_t entry_capacity;
    SolMergeOutFile *files;
    size_t file_count;
    size_t file_capacity;
    size_t conflicts[4];
    size_t module_conflicts;
    bool failed;
} SolMerge;

/* ---- Small helpers --------------------------------------------------------- */

static char *sol_merge_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static char *sol_merge_copy_string(const char *string) {
    return sol_merge_copy(string, strlen(string));
}

static bool sol_merge_space(char byte) {
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

/* Copies bytes without any whitespace. */
static char *sol_merge_copy_compact(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    size_t used = 0;
    for (size_t index = 0; index < length; ++index) {
        if (!sol_merge_space(bytes[index])) copy[used++] = bytes[index];
    }
    copy[used] = '\0';
    return copy;
}

static bool sol_merge_trivia(SolTokenKind kind) {
    return kind == SOL_TOKEN_WHITESPACE || kind == SOL_TOKEN_NEWLINE
        || kind == SOL_TOKEN_LINE_COMMENT || kind == SOL_TOKEN_BLOCK_COMMENT;
}

static char *sol_merge_join_path(const char *root, const char *relative) {
    SolText path = {0};
    size_t length = strlen(root);
    while (length > 1 && root[length - 1] == '/') --length;
    sol_text_append(&path, root, length);
    if (relative[0] != '\0') {
        sol_text_append_string(&path, "/");
        sol_text_append_string(&path, relative);
    }
    if (!sol_text_finish(&path)) {
        sol_text_free(&path);
        return NULL;
    }
    return path.text;
}

static const char *sol_merge_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

/* A borrowed byte range of one side, or absent. */
typedef struct {
    const char *text;
    size_t length;
    bool present;
} SolSlice;

static bool sol_slice_equal(SolSlice left, SolSlice right) {
    if (left.present != right.present) return false;
    return !left.present || (left.length == right.length
        && (left.length == 0 || memcmp(left.text, right.text, left.length) == 0));
}

/* Text outside declarations: ours unless only theirs changed it. */
static int sol_merge_pick_side(SolSlice base, SolSlice ours, SolSlice theirs) {
    bool ours_changed = !sol_slice_equal(ours, base);
    bool theirs_changed = !sol_slice_equal(theirs, base);
    if (!ours.present || (!ours_changed && theirs_changed && theirs.present)) return SOL_THEIRS;
    return SOL_OURS;
}

/* ---- Sides ----------------------------------------------------------------- */

static void sol_merge_side_free(SolMergeSide *side) {
    for (size_t index = 0; index < side->file_count; ++index) {
        SolMergeFile *file = &side->files[index];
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
    sol_declaration_index_free(&side->index);
    if (side->package_live) sol_package_free(&side->package);
    sol_compilation_free(side->session);
    side->files = NULL;
    side->file_count = 0;
    side->gap_start = NULL;
    side->entry = NULL;
    side->package_live = false;
    side->session = NULL;
}

static const SolIndexDeclaration *sol_merge_declaration(
    const SolMerge *merge,
    const SolMergeEntry *entry,
    int side
) {
    size_t position = entry->declaration[side];
    if (position == SOL_MERGE_NONE) return NULL;
    return &merge->sides[side].index.declarations[position];
}

static const char *sol_merge_declaration_file(
    const SolMerge *merge,
    const SolMergeEntry *entry,
    int side
) {
    const SolIndexDeclaration *declaration = sol_merge_declaration(merge, entry, side);
    if (declaration == NULL) return NULL;
    return merge->sides[side].files[declaration->file].relative;
}

static char *sol_merge_relative(const SolMergeSide *side, const char *path) {
    if (!side->is_directory) return sol_merge_copy("", 0);
    size_t root = strlen(side->operand);
    while (root > 1 && side->operand[root - 1] == '/') --root;
    if (strncmp(path, side->operand, root) == 0 && (path[root] == '/' || path[root] == '\0')) {
        path += root;
        while (*path == '/') ++path;
    }
    return sol_merge_copy_string(path);
}

/* Finds the header, the `use` lines, the gaps and the trailing text of each file. */
static bool sol_merge_analyze(SolMergeSide *side) {
    const SolDeclarationIndex *index = &side->index;
    size_t file_count = index->file_count;
    side->files = calloc(file_count == 0 ? 1 : file_count, sizeof(*side->files));
    side->gap_start = calloc(index->declaration_count == 0 ? 1 : index->declaration_count,
        sizeof(*side->gap_start));
    side->entry = calloc(index->declaration_count == 0 ? 1 : index->declaration_count,
        sizeof(*side->entry));
    if (side->files == NULL || side->gap_start == NULL || side->entry == NULL) return false;
    size_t next_declaration = 0;
    for (size_t position = 0; position < file_count; ++position) {
        const SolIndexFile *source_file = &index->files[position];
        SolMergeFile *file = &side->files[position];
        side->file_count = position + 1;
        file->relative = sol_merge_relative(side, source_file->path);
        if (file->relative == NULL) return false;
        size_t first = next_declaration;
        size_t last = first;
        while (last < index->declaration_count && index->declarations[last].file == position) {
            ++last;
        }
        next_declaration = last;
        size_t limit = first < last ? index->declarations[first].start : source_file->source.length;
        const SolTokens *tokens = &source_file->tokens;
        size_t header_end = 0;
        for (size_t token = 0; token < tokens->count; ++token) {
            SolToken current = tokens->items[token];
            if (current.kind == SOL_TOKEN_EOF || current.span.start >= limit) break;
            if (!sol_merge_trivia(current.kind)) header_end = current.span.end;
        }
        file->header_end = header_end;
        SolText comments = {0};
        for (size_t token = 0; token < tokens->count; ++token) {
            SolToken current = tokens->items[token];
            if (current.kind == SOL_TOKEN_EOF || current.span.start >= header_end) break;
            if (current.kind != SOL_TOKEN_LINE_COMMENT && current.kind != SOL_TOKEN_BLOCK_COMMENT) {
                continue;
            }
            sol_text_append(&comments, source_file->source.text + current.span.start,
                current.span.end - current.span.start);
            sol_text_append(&comments, "\n", 1);
        }
        if (!sol_text_finish(&comments)) {
            sol_text_free(&comments);
            return false;
        }
        file->header_comments = comments.text;
        const SolSyntaxTree *tree = &source_file->tree;
        if (tree->import_count != 0) {
            file->uses = calloc(tree->import_count, sizeof(*file->uses));
            file->use_spans = calloc(tree->import_count, sizeof(*file->use_spans));
            file->use_grouped = calloc(tree->import_count, sizeof(*file->use_grouped));
            if (file->uses == NULL || file->use_spans == NULL || file->use_grouped == NULL) {
                return false;
            }
            for (size_t use = 0; use < tree->import_count; ++use) {
                SolImport import = tree->imports[use];
                bool grouped = import.group.end != import.group.start;
                SolSpan span = {import.module.start, grouped ? import.group.end : import.name.end};
                file->use_count = use + 1;
                file->use_spans[use] = span;
                file->use_grouped[use] = grouped;
                const char *text = source_file->source.text;
                char *module = sol_merge_copy_compact(text + import.module.start,
                    import.module.end - import.module.start);
                SolText path = {0};
                if (module != NULL) {
                    sol_text_appendf(&path, "%s.%.*s", module,
                        (int)(import.name.end - import.name.start), text + import.name.start);
                }
                free(module);
                if (module == NULL || !sol_text_finish(&path)) {
                    sol_text_free(&path);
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

static SolSlice sol_merge_header_comments(const SolMerge *merge, int side, size_t file) {
    if (file == SOL_MERGE_NONE) return (SolSlice){0};
    const char *text = merge->sides[side].files[file].header_comments;
    return (SolSlice){text, strlen(text), true};
}

/* ---- Matching and decisions ------------------------------------------------ */

static bool sol_merge_identity_matches(
    const SolIndexDeclaration *declaration,
    SolItemKind kind,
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

static bool sol_merge_same_identity(
    const SolIndexDeclaration *left,
    const SolIndexDeclaration *right
) {
    return sol_merge_identity_matches(left, right->kind, right->module, right->name,
        right->stable);
}

static bool sol_merge_same_text(
    const SolIndexDeclaration *left,
    const SolIndexDeclaration *right
) {
    return left->text_length == right->text_length
        && memcmp(left->text, right->text, left->text_length) == 0;
}

/* Any declaration of the entry, preferring ours, then theirs, then base. */
static const SolIndexDeclaration *sol_merge_any(const SolMerge *merge, const SolMergeEntry *entry) {
    static const int preference[] = {SOL_OURS, SOL_THEIRS, SOL_BASE};
    for (size_t index = 0; index < 3; ++index) {
        const SolIndexDeclaration *declaration
            = sol_merge_declaration(merge, entry, preference[index]);
        if (declaration != NULL) return declaration;
    }
    return NULL;
}

static SolMergeEntry *sol_merge_add_entry(SolMerge *merge) {
    if (merge->entry_count == merge->entry_capacity) {
        size_t capacity = merge->entry_capacity == 0 ? 32 : merge->entry_capacity * 2;
        SolMergeEntry *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(merge->entries, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        merge->entries = grown;
        merge->entry_capacity = capacity;
    }
    SolMergeEntry *entry = &merge->entries[merge->entry_count++];
    memset(entry, 0, sizeof(*entry));
    for (int side = 0; side < SOL_SIDES; ++side) entry->declaration[side] = SOL_MERGE_NONE;
    entry->file = SOL_MERGE_NONE;
    return entry;
}

static bool sol_merge_match(SolMerge *merge) {
    for (int side = 0; side < SOL_SIDES; ++side) {
        const SolDeclarationIndex *index = &merge->sides[side].index;
        for (size_t position = 0; position < index->declaration_count; ++position) {
            const SolIndexDeclaration *declaration = &index->declarations[position];
            size_t found = SOL_MERGE_NONE;
            for (size_t entry = 0; entry < merge->entry_count; ++entry) {
                if (merge->entries[entry].declaration[side] != SOL_MERGE_NONE) continue;
                if (sol_merge_same_identity(sol_merge_any(merge, &merge->entries[entry]),
                    declaration)) {
                    found = entry;
                    break;
                }
            }
            if (found == SOL_MERGE_NONE) {
                if (sol_merge_add_entry(merge) == NULL) return false;
                found = merge->entry_count - 1;
            }
            merge->entries[found].declaration[side] = position;
            merge->sides[side].entry[position] = found;
        }
    }
    return true;
}

static SolMergeChange sol_merge_change(
    const SolIndexDeclaration *base,
    const SolIndexDeclaration *side
) {
    if (base == NULL) return side == NULL ? SOL_CHANGE_ABSENT : SOL_CHANGE_ADDED;
    if (side == NULL) return SOL_CHANGE_REMOVED;
    return sol_merge_same_text(base, side) ? SOL_CHANGE_UNCHANGED : SOL_CHANGE_CHANGED;
}

static void sol_merge_decide(SolMerge *merge, SolMergeEntry *entry) {
    const SolIndexDeclaration *base = sol_merge_declaration(merge, entry, SOL_BASE);
    const SolIndexDeclaration *ours = sol_merge_declaration(merge, entry, SOL_OURS);
    const SolIndexDeclaration *theirs = sol_merge_declaration(merge, entry, SOL_THEIRS);
    SolMergeChange in_ours = sol_merge_change(base, ours);
    SolMergeChange in_theirs = sol_merge_change(base, theirs);
    entry->change[SOL_OURS] = in_ours;
    entry->change[SOL_THEIRS] = in_theirs;
    entry->action = SOL_MERGE_KEEP;
    entry->text_side = ours != NULL ? SOL_OURS : SOL_THEIRS;
    if (base != NULL) {
        if (in_ours == SOL_CHANGE_REMOVED || in_theirs == SOL_CHANGE_REMOVED) {
            SolMergeChange other = in_ours == SOL_CHANGE_REMOVED ? in_theirs : in_ours;
            if (other == SOL_CHANGE_CHANGED) {
                entry->action = SOL_MERGE_CONFLICT;
                entry->conflict = SOL_CONFLICT_REMOVED_CHANGED;
            } else {
                entry->action = SOL_MERGE_REMOVE;
            }
        } else if (in_ours == SOL_CHANGE_CHANGED && in_theirs == SOL_CHANGE_CHANGED
            && !sol_merge_same_text(ours, theirs)) {
            entry->action = SOL_MERGE_CONFLICT;
            entry->conflict = SOL_CONFLICT_CHANGED_BOTH;
        } else if (in_ours == SOL_CHANGE_UNCHANGED && in_theirs == SOL_CHANGE_CHANGED) {
            entry->text_side = SOL_THEIRS;
        }
    } else if (ours != NULL && theirs != NULL && !sol_merge_same_text(ours, theirs)) {
        entry->action = SOL_MERGE_CONFLICT;
        entry->conflict = SOL_CONFLICT_ADDED_BOTH;
    }
    if (entry->action == SOL_MERGE_CONFLICT) ++merge->conflicts[entry->conflict];
    entry->file_side = ours != NULL ? SOL_OURS : SOL_THEIRS;
    if (entry->action == SOL_MERGE_KEEP && ours != NULL && theirs != NULL && base != NULL) {
        const char *base_file = sol_merge_declaration_file(merge, entry, SOL_BASE);
        bool moved_ours = strcmp(sol_merge_declaration_file(merge, entry, SOL_OURS),
            base_file) != 0;
        bool moved_theirs = strcmp(sol_merge_declaration_file(merge, entry, SOL_THEIRS),
            base_file) != 0;
        if (moved_theirs && !moved_ours) entry->file_side = SOL_THEIRS;
    }
    if (base != NULL && entry->action != SOL_MERGE_REMOVE) {
        const char *file = sol_merge_declaration_file(merge, entry, entry->file_side);
        entry->moved = strcmp(file, sol_merge_declaration_file(merge, entry, SOL_BASE)) != 0;
    }
}

/* ---- Result files and placement -------------------------------------------- */

static size_t sol_merge_side_file(const SolMergeSide *side, const char *relative) {
    for (size_t index = 0; index < side->file_count; ++index) {
        if (strcmp(side->files[index].relative, relative) == 0) return index;
    }
    return SOL_MERGE_NONE;
}

static size_t sol_merge_out_file(SolMerge *merge, const char *relative) {
    for (size_t index = 0; index < merge->file_count; ++index) {
        if (strcmp(merge->files[index].relative, relative) == 0) return index;
    }
    if (merge->file_count == merge->file_capacity) {
        size_t capacity = merge->file_capacity == 0 ? 8 : merge->file_capacity * 2;
        SolMergeOutFile *grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(merge->files, capacity * sizeof(*grown));
        if (grown == NULL) return SOL_MERGE_NONE;
        merge->files = grown;
        merge->file_capacity = capacity;
    }
    SolMergeOutFile *file = &merge->files[merge->file_count];
    memset(file, 0, sizeof(*file));
    file->relative = relative;
    for (int side = 0; side < SOL_SIDES; ++side) {
        file->side_file[side] = sol_merge_side_file(&merge->sides[side], relative);
    }
    file->order = calloc(merge->entry_count == 0 ? 1 : merge->entry_count, sizeof(*file->order));
    if (file->order == NULL) return SOL_MERGE_NONE;
    return merge->file_count++;
}

static void sol_merge_insert(SolMergeOutFile *file, size_t at, size_t entry) {
    memmove(file->order + at + 1, file->order + at, (file->order_count - at) * sizeof(size_t));
    file->order[at] = entry;
    ++file->order_count;
}

static bool sol_merge_place(SolMerge *merge) {
    for (int side = SOL_OURS; side <= SOL_THEIRS; ++side) {
        for (size_t index = 0; index < merge->sides[side].file_count; ++index) {
            if (sol_merge_out_file(merge, merge->sides[side].files[index].relative)
                == SOL_MERGE_NONE) return false;
        }
    }
    for (size_t index = 0; index < merge->entry_count; ++index) {
        SolMergeEntry *entry = &merge->entries[index];
        if (entry->action == SOL_MERGE_REMOVE) continue;
        entry->file = sol_merge_out_file(merge,
            sol_merge_declaration_file(merge, entry, entry->file_side));
        if (entry->file == SOL_MERGE_NONE) return false;
    }
    const SolMergeSide *ours = &merge->sides[SOL_OURS];
    const SolMergeSide *theirs = &merge->sides[SOL_THEIRS];
    for (size_t index = 0; index < merge->file_count; ++index) {
        SolMergeOutFile *file = &merge->files[index];
        /* Ours' order first. */
        for (size_t position = 0; position < ours->index.declaration_count; ++position) {
            const SolIndexDeclaration *declaration = &ours->index.declarations[position];
            if (strcmp(ours->files[declaration->file].relative, file->relative) != 0) continue;
            SolMergeEntry *entry = &merge->entries[ours->entry[position]];
            if (entry->action == SOL_MERGE_REMOVE || entry->file != index || entry->placed) {
                continue;
            }
            file->order[file->order_count++] = ours->entry[position];
            entry->placed = true;
        }
        /* Then what only theirs supplies, after its nearest placed predecessor. */
        for (size_t position = 0; position < theirs->index.declaration_count; ++position) {
            const SolIndexDeclaration *declaration = &theirs->index.declarations[position];
            if (strcmp(theirs->files[declaration->file].relative, file->relative) != 0) continue;
            size_t entry_index = theirs->entry[position];
            SolMergeEntry *entry = &merge->entries[entry_index];
            if (entry->action == SOL_MERGE_REMOVE || entry->file != index || entry->placed) {
                continue;
            }
            size_t at = file->order_count;
            for (size_t previous = position; previous > 0; --previous) {
                const SolIndexDeclaration *before = &theirs->index.declarations[previous - 1];
                if (before->file != declaration->file) break;
                size_t anchor = theirs->entry[previous - 1];
                size_t found = SOL_MERGE_NONE;
                for (size_t slot = 0; slot < file->order_count; ++slot) {
                    if (file->order[slot] == anchor) found = slot;
                }
                if (found != SOL_MERGE_NONE) {
                    at = found + 1;
                    break;
                }
            }
            sol_merge_insert(file, at, entry_index);
            entry->placed = true;
        }
        for (size_t entry = 0; entry < merge->entry_count; ++entry) {
            if (merge->entries[entry].file == index && !merge->entries[entry].placed
                && merge->entries[entry].action != SOL_MERGE_REMOVE) {
                file->order[file->order_count++] = entry;
                merge->entries[entry].placed = true;
            }
        }
        bool in_base = file->side_file[SOL_BASE] != SOL_MERGE_NONE;
        bool in_ours = file->side_file[SOL_OURS] != SOL_MERGE_NONE;
        bool in_theirs = file->side_file[SOL_THEIRS] != SOL_MERGE_NONE;
        file->keep = file->order_count != 0
            || (in_ours && (in_theirs || !in_base))
            || (in_theirs && !in_ours && !in_base);
        if (in_ours && in_theirs) {
            const char *ours_module
                = ours->index.files[file->side_file[SOL_OURS]].module;
            const char *theirs_module
                = theirs->index.files[file->side_file[SOL_THEIRS]].module;
            if (strcmp(ours_module, theirs_module) != 0) {
                file->module_conflict = true;
                ++merge->module_conflicts;
            }
        }
    }
    return true;
}

static size_t sol_merge_conflict_total(const SolMerge *merge) {
    return merge->conflicts[SOL_CONFLICT_CHANGED_BOTH]
        + merge->conflicts[SOL_CONFLICT_REMOVED_CHANGED]
        + merge->conflicts[SOL_CONFLICT_ADDED_BOTH] + merge->module_conflicts;
}

/* ---- Rendering merged files ------------------------------------------------ */

static bool sol_merge_uses_contain(char **uses, size_t count, const char *use) {
    for (size_t index = 0; index < count; ++index) {
        if (strcmp(uses[index], use) == 0) return true;
    }
    return false;
}

static bool sol_merge_same_module(const char *left, const char *right) {
    size_t length = (size_t)(strrchr(left, '.') - left);
    return length == (size_t)(strrchr(right, '.') - right) && memcmp(left, right, length) == 0;
}

/* The first name of layout's first grouped `use` line for the module of use. */
static size_t sol_merge_group_of(const SolMergeFile *layout, const char *use) {
    for (size_t index = 0; index < layout->use_count; ++index) {
        if (layout->use_grouped[index] && sol_merge_same_module(layout->uses[index], use)) {
            while (index != 0
                && layout->use_spans[index - 1].start == layout->use_spans[index].start) --index;
            return index;
        }
    }
    return SOL_MERGE_NONE;
}

/* Appends the declaration name of path to the names of a rewritten group. */
static void sol_merge_append_group_name(SolText *names, const char *path,
    const char *separator, size_t position) {
    if (position != 0) sol_text_append_string(names, separator);
    sol_text_append_string(names, strrchr(path, '.') + 1);
}

static const SolMergeFile *sol_merge_side_layout(
    const SolMerge *merge,
    const SolMergeOutFile *file,
    int side
) {
    size_t index = file->side_file[side];
    return index == SOL_MERGE_NONE ? NULL : &merge->sides[side].files[index];
}

/* Whether use belongs to the merged `use` set of file. */
static bool sol_merge_use_kept(const SolMerge *merge, const SolMergeOutFile *file,
    const char *use) {
    const SolMergeFile *base = sol_merge_side_layout(merge, file, SOL_BASE);
    const SolMergeFile *ours = sol_merge_side_layout(merge, file, SOL_OURS);
    const SolMergeFile *theirs = sol_merge_side_layout(merge, file, SOL_THEIRS);
    bool in_ours = ours != NULL && sol_merge_uses_contain(ours->uses, ours->use_count, use);
    bool in_theirs = theirs != NULL
        && sol_merge_uses_contain(theirs->uses, theirs->use_count, use);
    if (ours == NULL) return in_theirs;
    if (theirs == NULL) return in_ours;
    bool in_base = base != NULL && sol_merge_uses_contain(base->uses, base->use_count, use);
    if (in_ours) return !(in_base && !in_theirs);
    return in_theirs && !in_base;
}

static void sol_merge_render_header(
    const SolMerge *merge,
    const SolMergeOutFile *file,
    bool markers,
    SolText *text
) {
    const SolMergeFile *ours = sol_merge_side_layout(merge, file, SOL_OURS);
    const SolMergeFile *theirs = sol_merge_side_layout(merge, file, SOL_THEIRS);
    if (file->module_conflict && markers) {
        const SolIndexFile *ours_file = &merge->sides[SOL_OURS].index.files[file->side_file[SOL_OURS]];
        const SolIndexFile *theirs_file
            = &merge->sides[SOL_THEIRS].index.files[file->side_file[SOL_THEIRS]];
        sol_text_append_string(text, "<<<<<<< ours\n");
        sol_text_append(text, ours_file->source.text, ours->header_end);
        sol_text_append_string(text, "\n=======\n");
        sol_text_append(text, theirs_file->source.text, theirs->header_end);
        sol_text_append_string(text, "\n>>>>>>> theirs");
        return;
    }
    int chosen = sol_merge_pick_side(
        sol_merge_header_comments(merge, SOL_BASE, file->side_file[SOL_BASE]),
        sol_merge_header_comments(merge, SOL_OURS, file->side_file[SOL_OURS]),
        sol_merge_header_comments(merge, SOL_THEIRS, file->side_file[SOL_THEIRS]));
    const SolMergeFile *layout = chosen == SOL_OURS ? ours : theirs;
    const char *source = merge->sides[chosen].index.files[file->side_file[chosen]].source.text;
    const SolMergeFile *other = chosen == SOL_OURS ? theirs : ours;
    /* The chosen header with its `use` lines restricted to the merged set: a
       line that keeps none of its names is deleted, and a group that loses
       names, or gains the names the other side adds for its module, is
       rewritten. */
    size_t cursor = 0;
    size_t kept = 0;
    for (size_t use = 0; use < layout->use_count;) {
        SolSpan span = layout->use_spans[use];
        size_t end = use + 1;
        while (end < layout->use_count && layout->use_spans[end].start == span.start) ++end;
        bool grouped = layout->use_grouped[use];
        bool lines = memchr(source + span.start, '\n', span.end - span.start) != NULL;
        const char *separator = lines ? ",\n" : ", ";
        bool unchanged = true;
        size_t remaining = 0;
        SolText names = {0};
        for (size_t name = use; name < end; ++name) {
            if (!sol_merge_use_kept(merge, file, layout->uses[name])) {
                unchanged = false;
                continue;
            }
            sol_merge_append_group_name(&names, layout->uses[name], separator, remaining++);
        }
        if (grouped && sol_merge_group_of(layout, layout->uses[use]) == use && other != NULL) {
            for (size_t added = 0; added < other->use_count; ++added) {
                const char *path = other->uses[added];
                if (!sol_merge_same_module(path, layout->uses[use])
                    || sol_merge_uses_contain(layout->uses, layout->use_count, path)
                    || !sol_merge_use_kept(merge, file, path)) continue;
                sol_merge_append_group_name(&names, path, separator, remaining++);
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
            sol_text_append(text, source + cursor, line - cursor);
            if (remaining != 0) {
                const char *path = layout->uses[use];
                sol_text_append(text, path, (size_t)(strrchr(path, '.') - path));
                sol_text_append_string(text, lines ? ".{\n" : ".{");
                sol_text_append(text, names.text, names.length);
                sol_text_append_string(text, lines ? ",\n}" : "}");
            }
            cursor = span.end;
        }
        sol_text_free(&names);
        use = end;
    }
    sol_text_append(text, source + cursor, layout->header_end - cursor);
    /* Then the other merged names the chosen header lacks, one `use` line each. */
    bool first_added = kept == 0;
    for (size_t use = 0; other != NULL && use < other->use_count; ++use) {
        const char *path = other->uses[use];
        if (sol_merge_uses_contain(layout->uses, layout->use_count, path)
            || !sol_merge_use_kept(merge, file, path)
            || sol_merge_group_of(layout, path) != SOL_MERGE_NONE) continue;
        sol_text_append_string(text, first_added ? "\n\nuse " : "\nuse ");
        sol_text_append_string(text, path);
        first_added = false;
    }
}

/* The text between a declaration and what precedes it in file, by the comment rule. */
static SolSlice sol_merge_gap(const SolMerge *merge, const SolMergeOutFile *file,
    const SolMergeEntry *entry, int side) {
    const SolIndexDeclaration *declaration = sol_merge_declaration(merge, entry, side);
    if (declaration == NULL) return (SolSlice){0};
    const SolMergeSide *owner = &merge->sides[side];
    if (strcmp(owner->files[declaration->file].relative, file->relative) != 0) {
        return (SolSlice){0};
    }
    size_t start = owner->gap_start[entry->declaration[side]];
    const char *source = owner->index.files[declaration->file].source.text;
    return (SolSlice){source + start, declaration->start - start, true};
}

static SolSlice sol_merge_trailer(const SolMerge *merge, const SolMergeOutFile *file, int side) {
    size_t index = file->side_file[side];
    if (index == SOL_MERGE_NONE) return (SolSlice){0};
    const SolMergeSide *owner = &merge->sides[side];
    const SolSource *source = &owner->index.files[index].source;
    size_t start = owner->files[index].eof_start;
    return (SolSlice){source->text + start, source->length - start, true};
}

static void sol_merge_append_between(SolText *text, SolSlice base, SolSlice ours,
    SolSlice theirs, const char *fallback) {
    SolSlice chosen = sol_merge_pick_side(base, ours, theirs) == SOL_OURS ? ours : theirs;
    if (!chosen.present || memchr(chosen.text, '\n', chosen.length) == NULL) {
        sol_text_append_string(text, fallback);
        return;
    }
    sol_text_append(text, chosen.text, chosen.length);
}

static void sol_merge_append_declaration(SolText *text, const SolIndexDeclaration *declaration) {
    if (declaration != NULL) sol_text_append(text, declaration->text, declaration->text_length);
}

static bool sol_merge_render_file(SolMerge *merge, SolMergeOutFile *file, bool markers) {
    SolText text = {0};
    sol_merge_render_header(merge, file, markers, &text);
    for (size_t position = 0; position < file->order_count; ++position) {
        const SolMergeEntry *entry = &merge->entries[file->order[position]];
        sol_merge_append_between(&text, sol_merge_gap(merge, file, entry, SOL_BASE),
            sol_merge_gap(merge, file, entry, SOL_OURS),
            sol_merge_gap(merge, file, entry, SOL_THEIRS), "\n\n");
        if (entry->action == SOL_MERGE_CONFLICT) {
            sol_text_append_string(&text, "<<<<<<< ours\n");
            sol_merge_append_declaration(&text, sol_merge_declaration(merge, entry, SOL_OURS));
            sol_text_append_string(&text, "=======\n");
            sol_merge_append_declaration(&text,
                sol_merge_declaration(merge, entry, SOL_THEIRS));
            sol_text_append_string(&text, ">>>>>>> theirs");
            continue;
        }
        const SolIndexDeclaration *declaration
            = sol_merge_declaration(merge, entry, entry->text_side);
        sol_text_append(&text, declaration->text, declaration->text_length - 1);
    }
    sol_merge_append_between(&text, sol_merge_trailer(merge, file, SOL_BASE),
        sol_merge_trailer(merge, file, SOL_OURS), sol_merge_trailer(merge, file, SOL_THEIRS),
        "\n");
    if (text.length == 0 || text.text[text.length - 1] != '\n') sol_text_append(&text, "\n", 1);
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return false;
    }
    free(file->text);
    file->text = text.text;
    return true;
}

typedef enum {
    SOL_MERGE_FORMATTED,
    SOL_MERGE_FORMAT_REJECTED,
    SOL_MERGE_FORMAT_NO_MEMORY,
} SolMergeFormat;

/* Formats text in place when the formatter accepts it. */
static SolMergeFormat sol_merge_format(char **text, const char *path) {
    SolSource source;
    if (!sol_source_from_text(&source, path, *text)) return SOL_MERGE_FORMAT_NO_MEMORY;
    SolFormatted formatted;
    SolDiagnostics diagnostics;
    sol_formatted_init(&formatted);
    sol_diagnostics_init(&diagnostics);
    bool accepted = sol_format_source(&source, &formatted, &diagnostics);
    bool exhausted = diagnostics.allocation_failed || (!accepted && diagnostics.count == 0);
    for (size_t index = 0; index < diagnostics.count; ++index) {
        if (strcmp(diagnostics.items[index].code, "SOL-INTERNAL-001") == 0) exhausted = true;
    }
    if (accepted && !exhausted) {
        free(*text);
        *text = formatted.text;
        sol_formatted_init(&formatted);
    }
    sol_formatted_free(&formatted);
    sol_diagnostics_free(&diagnostics);
    sol_source_free(&source);
    if (exhausted) return SOL_MERGE_FORMAT_NO_MEMORY;
    return accepted ? SOL_MERGE_FORMATTED : SOL_MERGE_FORMAT_REJECTED;
}

/* ---- Reports ----------------------------------------------------------------- */

static void sol_merge_append_name(SolText *out, const SolIndexDeclaration *declaration) {
    sol_text_appendf(out, "%s ", sol_declaration_kind_word(declaration->kind));
    sol_declaration_append_path(out, declaration);
}

typedef struct {
    size_t entry;
    const SolIndexDeclaration *key;
} SolMergeSorted;

static int sol_merge_compare_sorted(const void *left, const void *right) {
    const SolIndexDeclaration *a = ((const SolMergeSorted *)left)->key;
    const SolIndexDeclaration *b = ((const SolMergeSorted *)right)->key;
    int order = strcmp(a->module, b->module);
    if (order == 0) order = (a->kind == SOL_ITEM_TEST) - (b->kind == SOL_ITEM_TEST);
    if (order == 0) order = strcmp(a->name, b->name);
    if (order == 0) {
        order = strcmp(sol_declaration_kind_word(a->kind), sol_declaration_kind_word(b->kind));
    }
    if (order == 0) {
        size_t x = ((const SolMergeSorted *)left)->entry;
        size_t y = ((const SolMergeSorted *)right)->entry;
        order = x < y ? -1 : x > y ? 1 : 0;
    }
    return order;
}

/* Entries in `sol diff` order: module, declarations before tests, name, kind. */
static SolMergeSorted *sol_merge_sorted(const SolMerge *merge) {
    SolMergeSorted *sorted = calloc(merge->entry_count == 0 ? 1 : merge->entry_count,
        sizeof(*sorted));
    if (sorted == NULL) return NULL;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        sorted[index].entry = index;
        sorted[index].key = sol_merge_any(merge, &merge->entries[index]);
    }
    if (merge->entry_count > 1) {
        qsort(sorted, merge->entry_count, sizeof(*sorted), sol_merge_compare_sorted);
    }
    return sorted;
}

/* Appends `sol diff` facet lines indented by extra spaces. */
static void sol_merge_append_delta(
    SolText *out,
    const SolMerge *merge,
    int old_side,
    const SolIndexDeclaration *old_declaration,
    int new_side,
    const SolIndexDeclaration *new_declaration
) {
    SolText delta = {0};
    if (!sol_contract_diff_render_declaration(&delta, &merge->sides[old_side].index,
        old_declaration, &merge->sides[new_side].index, new_declaration)
        || !sol_text_finish(&delta)) {
        out->failed = true;
        sol_text_free(&delta);
        return;
    }
    const char *line = delta.text;
    while (*line != '\0') {
        const char *end = strchr(line, '\n');
        size_t length = end == NULL ? strlen(line) : (size_t)(end - line);
        sol_text_append_string(out, "    ");
        sol_text_append(out, line, length);
        sol_text_append_string(out, "\n");
        line += length + (end != NULL);
    }
    sol_text_free(&delta);
}

static const char *sol_merge_conflict_phrase(SolMergeConflict conflict) {
    switch (conflict) {
        case SOL_CONFLICT_CHANGED_BOTH: return "changed differently on both sides";
        case SOL_CONFLICT_REMOVED_CHANGED: return "removed on one side and changed on the other";
        case SOL_CONFLICT_ADDED_BOTH: return "added on both sides with different text";
        case SOL_CONFLICT_NONE: break;
    }
    return "conflict";
}

static void sol_merge_describe_side(SolText *out, const SolMerge *merge,
    const SolMergeEntry *entry, int side) {
    const SolIndexDeclaration *base = sol_merge_declaration(merge, entry, SOL_BASE);
    const SolIndexDeclaration *declaration = sol_merge_declaration(merge, entry, side);
    const char *name = sol_merge_side_name[side];
    switch (entry->change[side]) {
        case SOL_CHANGE_REMOVED:
            sol_text_appendf(out, "  %s removed it\n", name);
            break;
        case SOL_CHANGE_CHANGED:
            sol_text_appendf(out, "  %s changed it (in %s):\n", name,
                merge->sides[side].files[declaration->file].relative);
            sol_merge_append_delta(out, merge, SOL_BASE, base, side, declaration);
            break;
        case SOL_CHANGE_ADDED:
            if (side == SOL_THEIRS && entry->conflict == SOL_CONFLICT_ADDED_BOTH) {
                sol_text_appendf(out, "  theirs added it (in %s); compared with ours' version:\n",
                    merge->sides[side].files[declaration->file].relative);
                sol_merge_append_delta(out, merge, SOL_OURS,
                    sol_merge_declaration(merge, entry, SOL_OURS), side, declaration);
            } else {
                sol_text_appendf(out, "  %s added it (in %s)\n", name,
                    merge->sides[side].files[declaration->file].relative);
            }
            break;
        case SOL_CHANGE_UNCHANGED:
            sol_text_appendf(out, "  %s left it unchanged\n", name);
            break;
        case SOL_CHANGE_ABSENT:
            break;
    }
}

static void sol_merge_conflict_summary(SolText *out, const SolMerge *merge) {
    size_t total = sol_merge_conflict_total(merge);
    sol_text_appendf(out, "%zu conflict%s:", total, total == 1 ? "" : "s");
    const char *separator = " ";
    for (int kind = SOL_CONFLICT_CHANGED_BOTH; kind <= SOL_CONFLICT_ADDED_BOTH; ++kind) {
        if (merge->conflicts[kind] == 0) continue;
        sol_text_appendf(out, "%s%zu %s", separator, merge->conflicts[kind],
            sol_merge_conflict_phrase((SolMergeConflict)kind));
        separator = ", ";
    }
    if (merge->module_conflicts != 0) {
        sol_text_appendf(out, "%s%zu module line%s", separator, merge->module_conflicts,
            merge->module_conflicts == 1 ? "" : "s");
    }
    sol_text_append_string(out, "\n");
}

/* The conflict report of package mode. */
static bool sol_merge_conflict_report(SolText *out, const SolMerge *merge) {
    SolMergeSorted *sorted = sol_merge_sorted(merge);
    if (sorted == NULL) return false;
    for (size_t index = 0; index < merge->file_count; ++index) {
        const SolMergeOutFile *file = &merge->files[index];
        if (!file->module_conflict) continue;
        sol_text_appendf(out, "conflict  module line of %s\n", file->relative[0] == '\0'
            ? "the file" : file->relative);
        sol_text_appendf(out, "  ours declares:   module %s\n",
            merge->sides[SOL_OURS].index.files[file->side_file[SOL_OURS]].module);
        sol_text_appendf(out, "  theirs declares: module %s\n\n",
            merge->sides[SOL_THEIRS].index.files[file->side_file[SOL_THEIRS]].module);
    }
    for (size_t index = 0; index < merge->entry_count; ++index) {
        const SolMergeEntry *entry = &merge->entries[sorted[index].entry];
        if (entry->action != SOL_MERGE_CONFLICT) continue;
        sol_text_append_string(out, "conflict  ");
        sol_merge_append_name(out, sorted[index].key);
        sol_text_appendf(out, "  (%s)\n", sol_merge_conflict_phrase(entry->conflict));
        sol_merge_describe_side(out, merge, entry, SOL_OURS);
        sol_merge_describe_side(out, merge, entry, SOL_THEIRS);
        sol_text_append_string(out, "\n");
    }
    free(sorted);
    sol_merge_conflict_summary(out, merge);
    sol_text_append_string(out, "nothing was written\n");
    return !out->failed;
}

static const char *sol_merge_by(const SolMergeEntry *entry, SolMergeChange change) {
    bool ours = entry->change[SOL_OURS] == change;
    bool theirs = entry->change[SOL_THEIRS] == change;
    return ours && theirs ? "both sides" : ours ? "ours" : "theirs";
}

/* One line per declaration taken from theirs, added, removed or moved. */
static bool sol_merge_success_lines(SolText *out, const SolMerge *merge) {
    SolMergeSorted *sorted = sol_merge_sorted(merge);
    if (sorted == NULL) return false;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        const SolMergeEntry *entry = &merge->entries[sorted[index].entry];
        const SolIndexDeclaration *key = sorted[index].key;
        const char *file = entry->file == SOL_MERGE_NONE ? "" : merge->files[entry->file].relative;
        bool has_base = entry->declaration[SOL_BASE] != SOL_MERGE_NONE;
        const char *status = NULL;
        SolText detail = {0};
        if (entry->action == SOL_MERGE_REMOVE) {
            status = "removed";
            sol_text_appendf(&detail, "by %s", sol_merge_by(entry, SOL_CHANGE_REMOVED));
        } else if (!has_base) {
            status = "added";
            sol_text_appendf(&detail, "by %s", sol_merge_by(entry, SOL_CHANGE_ADDED));
            if (file[0] != '\0') sol_text_appendf(&detail, ", in %s", file);
        } else if (entry->change[SOL_OURS] == SOL_CHANGE_CHANGED
            && entry->change[SOL_THEIRS] == SOL_CHANGE_CHANGED) {
            status = "both";
            sol_text_append_string(&detail, "changed identically by both sides");
        } else if (entry->text_side == SOL_THEIRS) {
            status = "theirs";
            sol_text_append_string(&detail, "changed by theirs");
        }
        if (entry->moved && entry->file_side == SOL_THEIRS && entry->action == SOL_MERGE_KEEP) {
            if (status == NULL) status = "moved";
            else sol_text_append_string(&detail, ";");
            sol_text_appendf(&detail, "%smoved to %s by theirs",
                detail.length == 0 ? "" : " ", file);
        }
        if (status != NULL && sol_text_finish(&detail)) {
            sol_text_appendf(out, "%-8s %-14s ", status, sol_declaration_kind_word(key->kind));
            sol_declaration_append_path(out, key);
            sol_text_appendf(out, "  (%s)\n", detail.text);
        } else if (detail.failed) {
            out->failed = true;
        }
        sol_text_free(&detail);
    }
    free(sorted);
    for (size_t index = 0; index < merge->file_count; ++index) {
        const SolMergeOutFile *file = &merge->files[index];
        if (file->keep || file->side_file[SOL_OURS] == SOL_MERGE_NONE) continue;
        sol_text_appendf(out, "%-8s %-14s %s  (deleted by theirs; no declarations left)\n",
            "removed", "file", file->relative);
    }
    return !out->failed;
}

/* What happened to an entry, for attributing a diagnostic. */
static void sol_merge_history(SolText *out, const SolMerge *merge, const SolMergeEntry *entry) {
    if (entry->declaration[SOL_BASE] == SOL_MERGE_NONE) {
        sol_text_appendf(out, "added by %s", sol_merge_by(entry, SOL_CHANGE_ADDED));
    } else if (entry->change[SOL_OURS] == SOL_CHANGE_CHANGED
        && entry->change[SOL_THEIRS] == SOL_CHANGE_CHANGED) {
        sol_text_append_string(out, "changed identically by both sides");
    } else if (entry->change[SOL_OURS] == SOL_CHANGE_CHANGED) {
        sol_text_append_string(out, "last changed by ours");
    } else if (entry->change[SOL_THEIRS] == SOL_CHANGE_CHANGED) {
        sol_text_append_string(out, "last changed by theirs");
    } else {
        sol_text_append_string(out, "unchanged on both sides since base");
    }
    if (entry->moved) {
        sol_text_appendf(out, "; moved to %s by %s", merge->files[entry->file].relative,
            sol_merge_side_name[entry->file_side]);
    }
}

/* ---- Loading --------------------------------------------------------------- */

static void sol_merge_free(SolMerge *merge) {
    for (int side = 0; side < SOL_SIDES; ++side) sol_merge_side_free(&merge->sides[side]);
    for (size_t index = 0; index < merge->file_count; ++index) {
        free(merge->files[index].order);
        free(merge->files[index].text);
    }
    free(merge->files);
    free(merge->entries);
    memset(merge, 0, sizeof(*merge));
}

static void sol_merge_init(SolMerge *merge) {
    memset(merge, 0, sizeof(*merge));
    for (int side = 0; side < SOL_SIDES; ++side) {
        sol_package_init(&merge->sides[side].package);
        sol_declaration_index_init(&merge->sides[side].index);
    }
}

/* Matches, decides and places; false only when memory runs out. */
static bool sol_merge_run(SolMerge *merge) {
    for (int side = 0; side < SOL_SIDES; ++side) {
        if (!sol_merge_analyze(&merge->sides[side])) return false;
    }
    if (!sol_merge_match(merge)) return false;
    for (size_t index = 0; index < merge->entry_count; ++index) {
        sol_merge_decide(merge, &merge->entries[index]);
    }
    return sol_merge_place(merge);
}

static void sol_merge_render_compile_failure(FILE *errors, const SolCompilationSession *session) {
    (void)sol_compilation_diagnostics_render_human(errors, session);
    const char *limit = sol_compilation_resource_limit(session);
    if (limit != NULL) {
        fprintf(errors, "sol: compilation stopped at a compiler resource limit: %s\n", limit);
    } else if (sol_compilation_diagnostic_count(session) == 0) {
        const char *error = sol_compilation_error(session);
        fprintf(errors, "sol: %s\n", error != NULL ? error
            : "compilation stopped because the compiler ran out of memory");
    }
}

/* ---- Writing ------------------------------------------------------------------ */

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} SolMergePaths;

static bool sol_merge_paths_add(SolMergePaths *paths, char *path) {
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

static void sol_merge_paths_free(SolMergePaths *paths) {
    for (size_t index = 0; index < paths->count; ++index) free(paths->items[index]);
    free(paths->items);
    memset(paths, 0, sizeof(*paths));
}

static bool sol_merge_write_all(int descriptor, const char *text, size_t length) {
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
static bool sol_merge_fill(int descriptor, const char *text, mode_t mode) {
    bool complete = sol_merge_write_all(descriptor, text, strlen(text));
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

static bool sol_merge_sync_directory(const char *directory) {
    int descriptor = open(directory, O_RDONLY);
    if (descriptor < 0) return false;
    bool complete = fsync(descriptor) == 0;
    int error = errno;
    (void)close(descriptor);
    errno = error;
    return complete;
}

static char *sol_merge_parent(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) return sol_merge_copy(".", 1);
    if (slash == path) return sol_merge_copy("/", 1);
    return sol_merge_copy(path, (size_t)(slash - path));
}

static bool sol_merge_sync_parent(const char *path) {
    char *parent = sol_merge_parent(path);
    if (parent == NULL) {
        errno = ENOMEM;
        return false;
    }
    bool complete = sol_merge_sync_directory(parent);
    free(parent);
    return complete;
}

/* Creates the missing parent directories of root/relative, recording each. */
static bool sol_merge_make_parents(const char *root, const char *relative,
    SolMergePaths *created) {
    for (const char *slash = strchr(relative, '/'); slash != NULL;
         slash = strchr(slash + 1, '/')) {
        char *part = sol_merge_copy(relative, (size_t)(slash - relative));
        char *directory = part == NULL ? NULL : sol_merge_join_path(root, part);
        free(part);
        if (directory == NULL) {
            errno = ENOMEM;
            return false;
        }
        if (mkdir(directory, 0777) == 0) {
            if (!sol_merge_paths_add(created, directory)) {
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
    SOL_MERGE_OUTPUT_NEW,
    SOL_MERGE_OUTPUT_EMPTY,
    SOL_MERGE_OUTPUT_IN_PLACE,
} SolMergeOutputMode;

static bool sol_merge_directory_empty(const char *path, bool *empty) {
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
static bool sol_merge_output_mode(const char *output, const char *ours, bool directory,
    SolMergeOutputMode *mode, FILE *errors) {
    struct stat status;
    if (lstat(output, &status) != 0) {
        if (errno == ENOENT) {
            *mode = SOL_MERGE_OUTPUT_NEW;
            return true;
        }
        fprintf(errors, "sol: cannot inspect output '%s': %s\n", output, strerror(errno));
        return false;
    }
    if (!S_ISDIR(status.st_mode)) {
        fprintf(errors, "sol: output '%s' exists and is not a directory\n", output);
        return false;
    }
    struct stat ours_status;
    if (directory && stat(ours, &ours_status) == 0 && ours_status.st_dev == status.st_dev
        && ours_status.st_ino == status.st_ino) {
        *mode = SOL_MERGE_OUTPUT_IN_PLACE;
        return true;
    }
    bool empty = false;
    if (!sol_merge_directory_empty(output, &empty)) {
        fprintf(errors, "sol: cannot read output directory '%s': %s\n", output, strerror(errno));
        return false;
    }
    if (!empty) {
        fprintf(errors, "sol: output directory '%s' is not empty; give a new or empty directory, "
            "or ours' own package directory\n", output);
        return false;
    }
    *mode = SOL_MERGE_OUTPUT_EMPTY;
    return true;
}

/* Writes a new package directory: staged in a sibling, then renamed into place. */
static bool sol_merge_write_new(const char *output, const SolMerge *merge,
    const char *single_name, FILE *errors) {
    size_t length = strlen(output);
    while (length > 1 && output[length - 1] == '/') --length;
    SolText staging = {0};
    bool made = false;
    for (unsigned attempt = 0; attempt < 100 && !made; ++attempt) {
        staging.length = 0;
        sol_text_append(&staging, output, length);
        sol_text_appendf(&staging, ".sol-merge.%ld.%u", (long)getpid(), attempt);
        if (!sol_text_finish(&staging)) {
            sol_text_free(&staging);
            fputs("sol: out of memory while writing the merge\n", errors);
            return false;
        }
        made = mkdir(staging.text, 0777) == 0;
        if (!made && errno != EEXIST) break;
    }
    if (!made) {
        fprintf(errors, "sol: cannot create staging directory for '%s': %s\n", output,
            strerror(errno));
        sol_text_free(&staging);
        return false;
    }
    SolMergePaths created = {0};
    bool complete = true;
    for (size_t index = 0; index < merge->file_count && complete; ++index) {
        const SolMergeOutFile *file = &merge->files[index];
        if (!file->keep) continue;
        const char *relative = file->relative[0] == '\0' ? single_name : file->relative;
        complete = sol_merge_make_parents(staging.text, relative, &created);
        char *path = complete ? sol_merge_join_path(staging.text, relative) : NULL;
        if (complete && path == NULL) {
            complete = false;
            errno = ENOMEM;
        }
        int descriptor = complete ? open(path, O_WRONLY | O_CREAT | O_EXCL, 0666) : -1;
        if (descriptor < 0) {
            complete = false;
            free(path);
        } else if (!sol_merge_paths_add(&created, path)) {
            /* path is freed; remove the new file before reporting. */
            char *again = sol_merge_join_path(staging.text, relative);
            if (again != NULL) (void)unlink(again);
            free(again);
            (void)close(descriptor);
            complete = false;
            errno = ENOMEM;
        } else {
            complete = sol_merge_fill(descriptor, file->text, 0);
        }
        if (!complete) {
            fprintf(errors, "sol: cannot write merged '%s': %s\n", relative, strerror(errno));
        }
    }
    if (complete) {
        for (size_t index = created.count; index > 0 && complete; --index) {
            struct stat status;
            if (stat(created.items[index - 1], &status) == 0 && S_ISDIR(status.st_mode)) {
                complete = sol_merge_sync_directory(created.items[index - 1]);
            }
        }
        complete = complete && sol_merge_sync_directory(staging.text);
        if (complete && rename(staging.text, output) != 0) complete = false;
        if (!complete) {
            fprintf(errors, "sol: cannot move the merged package into '%s': %s\n", output,
                strerror(errno));
        } else if (!sol_merge_sync_parent(output)) {
            fprintf(errors, "sol: warning: cannot sync the parent of '%s': %s\n", output,
                strerror(errno));
        }
    }
    if (!complete) {
        for (size_t index = created.count; index > 0; --index) {
            const char *path = created.items[index - 1];
            if (remove(path) != 0) {
                fprintf(errors, "sol: warning: cannot remove staged '%s': %s\n", path,
                    strerror(errno));
            }
        }
        if (rmdir(staging.text) != 0) {
            fprintf(errors, "sol: warning: cannot remove staging directory '%s': %s\n",
                staging.text, strerror(errno));
        }
    }
    sol_merge_paths_free(&created);
    sol_text_free(&staging);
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
} SolMergeWrite;

static bool sol_merge_reserve(const char *path, const char *suffix, char **reserved, int *fd) {
    SolText name = {0};
    sol_text_append_string(&name, path);
    sol_text_append_string(&name, suffix);
    if (!sol_text_finish(&name)) {
        sol_text_free(&name);
        errno = ENOMEM;
        return false;
    }
    *fd = mkstemp(name.text);
    if (*fd < 0) {
        sol_text_free(&name);
        return false;
    }
    *reserved = name.text;
    return true;
}

static bool sol_merge_file_equals(const char *path, const char *text) {
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) return false;
    char *current = NULL;
    size_t length = 0;
    bool read = sol_patch_read_stream(stream, &current, &length);
    (void)fclose(stream);
    bool equal = read && length == strlen(text) && memcmp(current, text, length) == 0;
    free(current);
    return equal;
}

/* Rewrites ours' package directory in place, all files or none. */
static bool sol_merge_write_in_place(const char *root, const SolMerge *merge, FILE *errors,
    SolText *report, bool *wrote_any) {
    const SolMergeSide *ours = &merge->sides[SOL_OURS];
    size_t capacity = merge->file_count + ours->file_count;
    SolMergeWrite *writes = calloc(capacity == 0 ? 1 : capacity, sizeof(*writes));
    SolMergePaths created = {0};
    if (writes == NULL) {
        fputs("sol: out of memory while writing the merge\n", errors);
        return false;
    }
    size_t count = 0;
    bool complete = true;
    for (size_t index = 0; index < merge->file_count && complete; ++index) {
        const SolMergeOutFile *file = &merge->files[index];
        bool in_ours = file->side_file[SOL_OURS] != SOL_MERGE_NONE;
        if (!file->keep && !in_ours) continue;
        char *path = sol_merge_join_path(root, file->relative);
        if (path == NULL) {
            complete = false;
            errno = ENOMEM;
            break;
        }
        if (file->keep && sol_merge_file_equals(path, file->text)) {
            free(path);
            continue;
        }
        SolMergeWrite *write = &writes[count++];
        write->path = path;
        write->text = file->text;
        write->remove = !file->keep;
        struct stat status;
        write->exists = lstat(path, &status) == 0;
        write->mode = write->exists ? (mode_t)(status.st_mode & 07777) : (mode_t)0644;
        if (write->exists && !S_ISREG(status.st_mode)) {
            fprintf(errors, "sol: refusing to replace non-regular file '%s'\n", path);
            complete = false;
            break;
        }
        int descriptor = -1;
        if (!write->remove) {
            complete = sol_merge_make_parents(root, file->relative, &created)
                && sol_merge_reserve(path, ".sol-merge-stage.XXXXXX", &write->temporary,
                    &descriptor)
                && sol_merge_fill(descriptor, file->text, write->mode);
        }
        if (complete && write->exists) {
            complete = sol_merge_reserve(path, ".sol-merge-backup.XXXXXX", &write->backup,
                &descriptor) && close(descriptor) == 0;
        }
        if (!complete) fprintf(errors, "sol: cannot stage '%s': %s\n", path, strerror(errno));
    }
    size_t committed = 0;
    if (complete) {
        for (; committed < count; ++committed) {
            SolMergeWrite *write = &writes[committed];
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
            fprintf(errors, "sol: cannot commit '%s': %s\n", writes[committed].path,
                strerror(errno));
            complete = false;
        }
    }
    if (!complete) {
        for (size_t index = committed + 1; index > 0; --index) {
            if (index - 1 >= count) continue;
            SolMergeWrite *write = &writes[index - 1];
            if (!write->original_in_backup) {
                if (!write->exists && write->temporary == NULL && !write->remove) {
                    (void)unlink(write->path);
                }
                continue;
            }
            if (rename(write->backup, write->path) != 0) {
                fprintf(errors, "sol: cannot restore '%s' from '%s': %s\n", write->path,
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
        SolMergeWrite *write = &writes[index];
        if (complete) {
            (void)sol_merge_sync_parent(write->path);
            sol_text_appendf(report, "%s %s\n", write->remove ? "removed" : "wrote", write->path);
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
    sol_merge_paths_free(&created);
    return complete;
}

/* ---- Package mode -------------------------------------------------------------- */

/* Which merge entry an aggregate offset of the merged package falls in. */
static size_t sol_merge_locate(const SolMerge *merge, const SolPackage *package, size_t offset) {
    for (size_t index = 0; index < package->file_count; ++index) {
        const SolPackageFile *file = &package->files[index];
        if (offset < file->aggregate_start || offset > file->aggregate_end) continue;
        char *module = sol_merge_copy_compact(package->source.text + file->module_name.start,
            file->module_name.end - file->module_name.start);
        if (module == NULL) return SOL_MERGE_NONE;
        size_t found = SOL_MERGE_NONE;
        for (size_t item = file->item_start; item < file->item_start + file->item_count
             && found == SOL_MERGE_NONE; ++item) {
            const SolSyntaxItem *syntax = &package->syntax.items[item];
            if (offset < syntax->span.start || offset >= syntax->span.end) continue;
            char *name = sol_declaration_item_name(&package->source, syntax);
            char *stable = sol_declaration_item_stable(&package->source, syntax);
            for (size_t entry = 0; name != NULL && stable != NULL && entry < merge->entry_count;
                 ++entry) {
                const SolMergeEntry *candidate = &merge->entries[entry];
                if (candidate->action == SOL_MERGE_REMOVE) continue;
                if (sol_merge_identity_matches(sol_merge_any(merge, candidate), syntax->kind,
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
    return SOL_MERGE_NONE;
}

/* Explains a merged package that does not check: the semantic conflict. */
static void sol_merge_semantic_report(FILE *errors, const SolMerge *merge,
    const SolCompilationSession *session, size_t count, const char *root, bool is_directory,
    const char *const *paths, const char *const *texts) {
    fputs("sol: semantic conflict: the merged declarations do not check together; "
        "nothing was written\n"
        "sol: positions below refer to the merged text, which exists only in memory\n", errors);
    sol_merge_render_compile_failure(errors, session);
    SolPackage package;
    SolDiagnostics diagnostics;
    char error[256];
    sol_package_init(&package);
    sol_diagnostics_init(&diagnostics);
    bool loaded = sol_package_load_texts(&package, root, is_directory, count, paths, texts,
        &diagnostics, error, sizeof(error));
    SolText out = {0};
    sol_text_append_string(&out, "\nwhere the errors are, and which side last changed each "
        "declaration:\n");
    size_t diagnostic_count = sol_compilation_diagnostic_count(session);
    for (size_t index = 0; index < diagnostic_count; ++index) {
        SolCompilationDiagnosticView view;
        if (!sol_compilation_diagnostic_at(session, index, &view)
            || view.severity != SOL_COMPILATION_DIAGNOSTIC_ERROR) continue;
        size_t entry = loaded ? sol_merge_locate(merge, &package, view.span.start)
            : SOL_MERGE_NONE;
        sol_text_appendf(&out, "  %s ", view.code);
        if (entry == SOL_MERGE_NONE) {
            const SolPackageFile *file = loaded
                ? sol_package_file_at(&package, view.span.start) : NULL;
            if (file != NULL) {
                sol_text_appendf(&out, "outside any declaration of %s (module line or "
                    "`use` lines)\n", file->path);
            } else {
                sol_text_append_string(&out, "outside any declaration\n");
            }
            continue;
        }
        const SolMergeEntry *located = &merge->entries[entry];
        sol_text_append_string(&out, "in ");
        sol_merge_append_name(&out, sol_merge_any(merge, located));
        sol_text_append_string(&out, ": ");
        sol_merge_history(&out, merge, located);
        sol_text_append_string(&out, "\n");
    }
    SolMergeSorted *sorted = sol_merge_sorted(merge);
    if (sorted != NULL) {
        sol_text_append_string(&out, "\nwhat each side changed:\n");
        size_t listed = 0;
        for (int side = SOL_OURS; side <= SOL_THEIRS; ++side) {
            for (size_t index = 0; index < merge->entry_count; ++index) {
                const SolMergeEntry *entry = &merge->entries[sorted[index].entry];
                const char *verb = entry->change[side] == SOL_CHANGE_CHANGED ? "changed"
                    : entry->change[side] == SOL_CHANGE_ADDED ? "added"
                    : entry->change[side] == SOL_CHANGE_REMOVED ? "removed" : NULL;
                if (verb == NULL) continue;
                sol_text_appendf(&out, "  %-7s %-8s ", sol_merge_side_name[side], verb);
                sol_merge_append_name(&out, sorted[index].key);
                sol_text_append_string(&out, "\n");
                if (entry->change[side] == SOL_CHANGE_CHANGED) {
                    sol_merge_append_delta(&out, merge, SOL_BASE,
                        sol_merge_declaration(merge, entry, SOL_BASE), side,
                        sol_merge_declaration(merge, entry, side));
                }
                ++listed;
            }
        }
        if (listed == 0) sol_text_append_string(&out, "  (no declaration changes)\n");
        free(sorted);
    } else {
        out.failed = true;
    }
    if (sol_text_finish(&out)) fputs(out.text, errors);
    else fputs("sol: out of memory while explaining the semantic conflict\n", errors);
    sol_text_free(&out);
    sol_diagnostics_free(&diagnostics);
    sol_package_free(&package);
}

static int sol_merge_compare_files(const void *left, const void *right) {
    const SolMergeOutFile *a = *(const SolMergeOutFile *const *)left;
    const SolMergeOutFile *b = *(const SolMergeOutFile *const *)right;
    return strcmp(a->relative, b->relative);
}

int sol_merge_packages(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *output,
    bool dry_run,
    FILE *out,
    FILE *errors
) {
    const char *operands[SOL_SIDES] = {base, ours, theirs};
    bool directories[SOL_SIDES];
    for (int side = 0; side < SOL_SIDES; ++side) {
        struct stat status;
        if (stat(operands[side], &status) != 0) {
            fprintf(errors, "sol: cannot read %s '%s': %s\n", sol_merge_side_name[side],
                operands[side], strerror(errno));
            return SOL_MERGE_EXIT_CONFLICT;
        }
        directories[side] = S_ISDIR(status.st_mode);
    }
    if (directories[SOL_BASE] != directories[SOL_OURS]
        || directories[SOL_BASE] != directories[SOL_THEIRS]) {
        fputs("sol: merge needs three package directories or three source files\n", errors);
        return SOL_MERGE_EXIT_USAGE;
    }
    bool is_directory = directories[SOL_OURS];
    SolMergeOutputMode mode = SOL_MERGE_OUTPUT_NEW;
    if (output != NULL && !dry_run
        && !sol_merge_output_mode(output, ours, is_directory, &mode, errors)) {
        return SOL_MERGE_EXIT_USAGE;
    }

    SolMerge merge;
    sol_merge_init(&merge);
    int result = SOL_MERGE_EXIT_CONFLICT;
    SolCompilationSession *merged = NULL;
    SolDeclarationIndex merged_index;
    sol_declaration_index_init(&merged_index);
    SolMergeOutFile **kept = NULL;
    const char **paths = NULL;
    const char **texts = NULL;
    char **owned_paths = NULL;
    size_t kept_count = 0;
    SolText report = {0};
    bool no_memory = false;

    bool checked = true;
    for (int side = 0; side < SOL_SIDES; ++side) {
        SolMergeSide *current = &merge.sides[side];
        current->operand = operands[side];
        current->is_directory = is_directory;
        current->session = sol_compilation_create();
        if (current->session == NULL) {
            no_memory = true;
            goto finish;
        }
        SolCompilationOutcome outcome
            = sol_compilation_compile_path(current->session, operands[side]);
        if (outcome != SOL_COMPILATION_SUCCEEDED) {
            fprintf(errors, "sol: %s '%s' does not check; nothing was merged\n",
                sol_merge_side_name[side], operands[side]);
            sol_merge_render_compile_failure(errors, current->session);
            checked = false;
        } else if (!sol_compilation_declaration_index(current->session, &current->index)) {
            no_memory = true;
            goto finish;
        }
    }
    if (!checked) goto finish;
    if (!sol_merge_run(&merge)) {
        no_memory = true;
        goto finish;
    }
    if (sol_merge_conflict_total(&merge) != 0) {
        if (!sol_merge_conflict_report(&report, &merge) || !sol_text_finish(&report)) {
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
        SolMergeOutFile *file = &merge.files[index];
        if (!file->keep) continue;
        if (!sol_merge_render_file(&merge, file, false)) {
            no_memory = true;
            goto finish;
        }
        kept[kept_count++] = file;
    }
    if (kept_count > 1) qsort(kept, kept_count, sizeof(*kept), sol_merge_compare_files);
    const char *label_root = output != NULL ? output : ours;
    const char *single_name = sol_merge_basename(ours);
    paths = calloc(kept_count + 1, sizeof(*paths));
    texts = calloc(kept_count + 1, sizeof(*texts));
    owned_paths = calloc(kept_count + 1, sizeof(*owned_paths));
    if (paths == NULL || texts == NULL || owned_paths == NULL) {
        no_memory = true;
        goto finish;
    }
    for (size_t index = 0; index < kept_count; ++index) {
        const char *relative = kept[index]->relative;
        owned_paths[index] = is_directory ? sol_merge_join_path(label_root, relative)
            : output != NULL ? sol_merge_join_path(label_root, single_name)
            : sol_merge_copy_string(ours);
        if (owned_paths[index] == NULL) {
            no_memory = true;
            goto finish;
        }
        SolMergeFormat formatted = sol_merge_format(&kept[index]->text, owned_paths[index]);
        if (formatted == SOL_MERGE_FORMAT_NO_MEMORY) {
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
    merged = sol_compilation_create();
    if (merged == NULL) {
        no_memory = true;
        goto finish;
    }
    SolCompilationOutcome outcome = sol_compilation_compile_files(merged, compile_root,
        is_directory, kept_count, paths, texts);
    if (outcome != SOL_COMPILATION_SUCCEEDED) {
        sol_merge_semantic_report(errors, &merge, merged, kept_count, compile_root,
            is_directory, paths, texts);
        goto finish;
    }
    if (!sol_compilation_declaration_index(merged, &merged_index)
        || !sol_merge_success_lines(&report, &merge)) {
        no_memory = true;
        goto finish;
    }
    if (dry_run) {
        for (size_t index = 0; index < kept_count; ++index) {
            sol_text_appendf(&report, "dry run, would write %s\n", paths[index]);
        }
    } else if (mode == SOL_MERGE_OUTPUT_IN_PLACE) {
        bool wrote_any = false;
        if (!sol_merge_write_in_place(output, &merge, errors, &report, &wrote_any)) {
            goto finish;
        }
        if (!wrote_any) sol_text_appendf(&report, "%s already holds the merge\n", output);
    } else {
        if (!sol_merge_write_new(output, &merge, single_name, errors)) goto finish;
        for (size_t index = 0; index < kept_count; ++index) {
            sol_text_appendf(&report, "wrote %s\n", paths[index]);
        }
    }
    sol_text_append_string(&report, "\n");
    if (!sol_contract_diff_render(&report, &merge.sides[SOL_BASE].index, &merged_index, NULL)
        || !sol_text_finish(&report)) {
        no_memory = true;
        if (!dry_run) fputs("sol: the merge was written, but its report is incomplete\n", errors);
        goto finish;
    }
    fputs(report.text, out);
    result = SOL_MERGE_EXIT_MERGED;

finish:
    if (no_memory) fputs("sol: out of memory while merging\n", errors);
    sol_text_free(&report);
    if (owned_paths != NULL) {
        for (size_t index = 0; index < kept_count; ++index) free(owned_paths[index]);
    }
    free(owned_paths);
    free(paths);
    free(texts);
    free(kept);
    sol_declaration_index_free(&merged_index);
    sol_compilation_free(merged);
    sol_merge_free(&merge);
    return result;
}

/* ---- File mode ------------------------------------------------------------------ */

static bool sol_merge_read_file(const char *path, char **text, FILE *errors) {
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) {
        fprintf(errors, "sol: cannot open '%s': %s\n", path, strerror(errno));
        return false;
    }
    size_t length = 0;
    bool read = sol_patch_read_stream(stream, text, &length);
    (void)fclose(stream);
    if (!read) {
        fprintf(errors, "sol: cannot read '%s'\n", path);
        return false;
    }
    if (strlen(*text) != length) {
        fprintf(errors, "sol: '%s' contains a NUL byte\n", path);
        free(*text);
        *text = NULL;
        return false;
    }
    return true;
}

/* Replaces path with text through a synced sibling and a rename. */
static bool sol_merge_replace_file(const char *path, const char *text, FILE *errors) {
    struct stat status;
    mode_t mode = 0644;
    if (lstat(path, &status) == 0) {
        if (!S_ISREG(status.st_mode)) {
            fprintf(errors, "sol: refusing to replace non-regular file '%s'\n", path);
            return false;
        }
        mode = (mode_t)(status.st_mode & 07777);
    }
    char *temporary = NULL;
    int descriptor = -1;
    bool complete = sol_merge_reserve(path, ".sol-merge.XXXXXX", &temporary, &descriptor)
        && sol_merge_fill(descriptor, text, mode)
        && rename(temporary, path) == 0;
    if (!complete) {
        fprintf(errors, "sol: cannot write '%s': %s\n", path, strerror(errno));
        if (temporary != NULL) (void)unlink(temporary);
    } else {
        (void)sol_merge_sync_parent(path);
    }
    free(temporary);
    return complete;
}

int sol_merge_file(
    const char *base,
    const char *ours,
    const char *theirs,
    const char *label,
    FILE *errors
) {
    const char *operands[SOL_SIDES] = {base, ours, theirs};
    const char *name = label != NULL ? label : ours;
    SolMerge merge;
    sol_merge_init(&merge);
    char *texts[SOL_SIDES] = {NULL, NULL, NULL};
    int result = SOL_MERGE_EXIT_USAGE;
    bool no_memory = false;
    SolText summary = {0};

    for (int side = 0; side < SOL_SIDES; ++side) {
        if (!sol_merge_read_file(operands[side], &texts[side], errors)) goto finish;
    }
    bool parsed = true;
    for (int side = 0; side < SOL_SIDES; ++side) {
        SolMergeSide *current = &merge.sides[side];
        current->operand = operands[side];
        current->is_directory = false;
        SolDiagnostics diagnostics;
        char error[512];
        sol_diagnostics_init(&diagnostics);
        const char *text = texts[side];
        current->package_live = true;
        bool loaded = sol_package_load_texts(&current->package, operands[side], false, 1,
            &operands[side], (const char *const *)&text, &diagnostics, error, sizeof(error));
        if (diagnostics.allocation_failed) {
            no_memory = true;
        } else if (!loaded || sol_diagnostics_has_errors(&diagnostics)) {
            fprintf(errors, "sol: merge-file %s: the %s version does not parse; "
                "leaving the file for git to report as conflicted\n", name,
                sol_merge_side_name[side]);
            if (!loaded) fprintf(errors, "sol: %s\n", error);
            else sol_package_diagnostics_render_human(errors, &current->package, &diagnostics);
            parsed = false;
        } else if (!sol_declaration_index_build(&current->index, &current->package, NULL)) {
            no_memory = true;
        }
        sol_diagnostics_free(&diagnostics);
        if (no_memory) goto finish;
    }
    if (!parsed) goto finish;
    if (!sol_merge_run(&merge)) {
        no_memory = true;
        goto finish;
    }
    bool conflicted = sol_merge_conflict_total(&merge) != 0;
    SolMergeOutFile *file = merge.file_count != 0 ? &merge.files[0] : NULL;
    if (file == NULL || !sol_merge_render_file(&merge, file, true)) {
        no_memory = true;
        goto finish;
    }
    bool parses = true;
    if (!conflicted) {
        SolMergeFormat formatted = sol_merge_format(&file->text, name);
        if (formatted == SOL_MERGE_FORMAT_NO_MEMORY) {
            no_memory = true;
            goto finish;
        }
        parses = formatted == SOL_MERGE_FORMATTED;
    }
    if (!sol_merge_replace_file(ours, file->text, errors)) goto finish;
    result = SOL_MERGE_EXIT_MERGED;
    if (!parses) {
        fprintf(errors, "sol: merge-file %s: the merged file does not format; "
            "review it before committing\n", name);
        result = SOL_MERGE_EXIT_CONFLICT;
    }
    if (conflicted) {
        result = SOL_MERGE_EXIT_CONFLICT;
        if (file->module_conflict) {
            sol_text_appendf(&summary, "sol: merge-file %s: conflict: module line differs\n",
                name);
        }
        SolMergeSorted *sorted = sol_merge_sorted(&merge);
        if (sorted == NULL) {
            no_memory = true;
            goto finish;
        }
        for (size_t index = 0; index < merge.entry_count; ++index) {
            const SolMergeEntry *entry = &merge.entries[sorted[index].entry];
            if (entry->action != SOL_MERGE_CONFLICT) continue;
            sol_text_appendf(&summary, "sol: merge-file %s: conflict: ", name);
            sol_merge_append_name(&summary, sorted[index].key);
            sol_text_appendf(&summary, " %s\n", sol_merge_conflict_phrase(entry->conflict));
        }
        free(sorted);
        if (!sol_text_finish(&summary)) {
            no_memory = true;
            goto finish;
        }
        fputs(summary.text, errors);
    }

finish:
    if (no_memory) {
        fprintf(errors, "sol: merge-file %s: out of memory\n", name);
        result = SOL_MERGE_EXIT_USAGE;
    }
    sol_text_free(&summary);
    for (int side = 0; side < SOL_SIDES; ++side) free(texts[side]);
    sol_merge_free(&merge);
    return result;
}
