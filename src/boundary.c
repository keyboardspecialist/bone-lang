#include "bone/boundary.h"

#include "bone/declaration_index.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A set of capabilities, ascending. */
typedef struct {
    size_t *items;
    size_t count;
    size_t capacity;
} BoneCapSet;

static bool bone_cap_set_add(BoneCapSet *set, size_t value) {
    size_t at = 0;
    while (at < set->count && set->items[at] < value) ++at;
    if (at < set->count && set->items[at] == value) return true;
    if (set->count == set->capacity) {
        size_t capacity = set->capacity == 0 ? 4 : set->capacity * 2;
        size_t *grown = realloc(set->items, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        set->items = grown;
        set->capacity = capacity;
    }
    memmove(set->items + at + 1, set->items + at, (set->count - at) * sizeof(*set->items));
    set->items[at] = value;
    ++set->count;
    return true;
}

/* What a file is: its package, module and path within its package. */
typedef struct {
    size_t package;
    char *module;
    char *path;
} BoneBoundaryFile;

/* A capability or place of a line, resolved. */
typedef struct {
    /* A capability: its declaration, or BONE_AST_NONE. */
    size_t capability;
    /* A module place: the package and module path, with star; a directory:
       the directory. */
    size_t package;
    char *module;
    char *directory;
    bool star;
} BoneResolvedItem;

typedef struct {
    const BonePackage *package;
    const BoneSource *source;
    const BoneSyntaxTree *syntax;
    const BoneHirModule *hir;
    const BoneTypeTable *types;
    BoneDiagnostics *diagnostics;
    size_t file_total;
    BoneBoundaryFile *files;
    /* Per unit, per boundary item. */
    BoneResolvedItem **resolved;
    /* reaches[a * count + b]: package a depends on b, or is b. */
    bool *reaches;
    /* Per definition: the capabilities its values hold, once computed. */
    BoneCapSet *definition_caps;
    unsigned char *definition_state;
    bool failed;
} BoneBoundaryChecker;

static char *bone_boundary_copy(const char *text, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

/* The text of span without blanks: a module path as written. */
static char *bone_boundary_path_text(const char *text, BoneSpan span) {
    char *copy = malloc(span.end - span.start + 1);
    if (copy == NULL) return NULL;
    size_t length = 0;
    for (size_t index = span.start; index < span.end; ++index) {
        char byte = text[index];
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') continue;
        copy[length++] = byte;
    }
    copy[length] = '\0';
    return copy;
}

static bool bone_boundary_is_prelude_item(const BoneSyntaxTree *syntax, size_t item) {
    return item >= syntax->item_count - syntax->prelude_item_count;
}

/* The top-level declaration a definition is part of: a lambda's owner. */
static size_t bone_boundary_top(const BoneSyntaxTree *syntax, size_t item) {
    size_t guard = 0;
    while (item < syntax->item_count && syntax->items[item].is_lambda && guard++ < 1024) {
        item = syntax->items[item].lambda_owner;
    }
    return item;
}

static size_t bone_boundary_item_file(const BoneBoundaryChecker *checker, size_t item) {
    if (item >= checker->syntax->item_count || checker->hir->item_files == NULL) return SIZE_MAX;
    size_t file = checker->hir->item_files[item];
    return file < checker->file_total ? file : SIZE_MAX;
}

/* Whether a capability is an interface: no source, no interface, no bodies. */
static bool bone_boundary_is_interface(const BoneSyntaxTree *syntax, const BoneHirModule *hir,
    size_t item) {
    const BoneSyntaxItem *entry = &syntax->items[item];
    if (entry->kind != BONE_ITEM_CAPABILITY || entry->capability_source != BONE_AST_NONE
        || entry->trait_name.start != entry->trait_name.end) return false;
    (void)hir;
    for (size_t member = entry->first_member; member != BONE_AST_NONE;
        member = syntax->capability_members[member].next) {
        if (syntax->capability_members[member].body != BONE_AST_NONE) return false;
    }
    return true;
}

/* Whether a top-level declaration holds anything: functions, capabilities
   that are not interfaces, implementations and tests. */
static bool bone_boundary_holder(const BoneBoundaryChecker *checker, size_t item) {
    if (item >= checker->syntax->item_count
        || bone_boundary_is_prelude_item(checker->syntax, item)) return false;
    switch (checker->syntax->items[item].kind) {
        case BONE_ITEM_FUNCTION:
        case BONE_ITEM_IMPLEMENTATION:
        case BONE_ITEM_TEST:
            return true;
        case BONE_ITEM_CAPABILITY:
            return !bone_boundary_is_interface(checker->syntax, checker->hir, item);
        default:
            return false;
    }
}

static bool bone_boundary_type_caps(
    BoneBoundaryChecker *checker, BoneType type, size_t owner, BoneCapSet *set, unsigned char *active);

static BoneType bone_boundary_declared(const BoneBoundaryChecker *checker, size_t type_id) {
    if (type_id == BONE_AST_NONE || type_id >= checker->types->declared_type_count) {
        return (BoneType){BONE_TYPE_UNKNOWN, 0};
    }
    return checker->types->declared_types[type_id];
}

/* The capabilities the fields, payloads or representation of a type
   declaration hold. */
static bool bone_boundary_definition_caps(
    BoneBoundaryChecker *checker, size_t definition, BoneCapSet *set, unsigned char *active
) {
    const BoneSyntaxTree *syntax = checker->syntax;
    if (definition >= syntax->item_count || active[definition]) return true;
    const BoneSyntaxItem *item = &syntax->items[definition];
    if (item->kind == BONE_ITEM_CAPABILITY) return bone_cap_set_add(set, definition);
    active[definition] = 1;
    bool complete = true;
    if (item->kind == BONE_ITEM_RECORD) {
        for (size_t field = item->first_field; complete && field != BONE_AST_NONE;
            field = syntax->fields[field].next) {
            complete = bone_boundary_type_caps(checker,
                bone_boundary_declared(checker, syntax->fields[field].type), BONE_AST_NONE, set, active);
        }
    } else if (item->kind == BONE_ITEM_ENUM) {
        for (size_t variant = item->first_variant; complete && variant != BONE_AST_NONE;
            variant = syntax->variants[variant].next) {
            for (size_t field = syntax->variants[variant].first_field;
                complete && field != BONE_AST_NONE; field = syntax->fields[field].next) {
                complete = bone_boundary_type_caps(checker,
                    bone_boundary_declared(checker, syntax->fields[field].type), BONE_AST_NONE,
                    set, active);
            }
        }
    } else if (item->kind == BONE_ITEM_TYPE && definition < checker->types->representation_count) {
        complete = bone_boundary_type_caps(checker,
            checker->types->representations[definition].representation, BONE_AST_NONE, set, active);
    }
    active[definition] = 0;
    return complete;
}

/* Adds the capabilities that occur in type to set. owner is the declaration
   the type is written in, for `Self`. */
static bool bone_boundary_type_caps(
    BoneBoundaryChecker *checker, BoneType type, size_t owner, BoneCapSet *set, unsigned char *active
) {
    const BoneSyntaxTree *syntax = checker->syntax;
    switch (type.kind) {
        case BONE_TYPE_NOMINAL: {
            size_t definition = type.definition;
            if (definition >= syntax->item_count) return true;
            if (active == NULL) {
                /* A whole definition is computed once. */
                if (checker->definition_state[definition] == 0) {
                    checker->definition_state[definition] = 1;
                    unsigned char *fresh = calloc(syntax->item_count, 1);
                    if (fresh == NULL) return false;
                    bool complete = bone_boundary_definition_caps(checker, definition,
                        &checker->definition_caps[definition], fresh);
                    free(fresh);
                    if (!complete) return false;
                    checker->definition_state[definition] = 2;
                }
                const BoneCapSet *known = &checker->definition_caps[definition];
                for (size_t index = 0; index < known->count; ++index) {
                    if (!bone_cap_set_add(set, known->items[index])) return false;
                }
                return true;
            }
            return bone_boundary_definition_caps(checker, definition, set, active);
        }
        case BONE_TYPE_APPLICATION: {
            const BoneTypeApplication *application = bone_type_application(checker->types, type);
            if (application == NULL) return true;
            if (application->constructor == BONE_TYPE_CONSTRUCTOR_TUPLE) {
                const BoneType *arguments = NULL;
                size_t count = 0;
                (void)bone_type_application_arguments(checker->types, type, &arguments, &count);
                for (size_t index = 0; index < count; ++index) {
                    if (!bone_boundary_type_caps(checker, arguments[index], owner, set, active)) {
                        return false;
                    }
                }
                return true;
            }
            /* Type arguments are data: the declaration's own fields say. */
            return bone_boundary_type_caps(checker,
                (BoneType){BONE_TYPE_NOMINAL, application->definition}, owner, set, active);
        }
        case BONE_TYPE_CAPABILITY_OPERATION:
            if (type.definition >= syntax->capability_member_count) return true;
            return bone_cap_set_add(set, syntax->capability_members[type.definition].owner_item);
        case BONE_TYPE_SELF:
            if (owner >= syntax->item_count) return true;
            if (syntax->items[owner].kind == BONE_ITEM_CAPABILITY) return bone_cap_set_add(set, owner);
            if (syntax->items[owner].kind == BONE_ITEM_IMPLEMENTATION
                && owner < checker->types->implementation_target_count
                && checker->types->implementation_targets[owner].kind != BONE_TYPE_SELF) {
                return bone_boundary_type_caps(checker,
                    checker->types->implementation_targets[owner], owner, set, active);
            }
            return true;
        default:
            return true;
    }
}

/* What the declarations hold: an occurrence of a type at a place. */
typedef struct {
    BoneBoundaryHold *items;
    size_t count;
    size_t capacity;
} BoneHoldList;

static bool bone_boundary_occurs(
    BoneBoundaryChecker *checker, BoneHoldList *holds, size_t item, BoneType type, BoneSpan at
) {
    item = bone_boundary_top(checker->syntax, item);
    if (!bone_boundary_holder(checker, item)) return true;
    BoneCapSet set = {0};
    if (!bone_boundary_type_caps(checker, type, item, &set, NULL)) {
        free(set.items);
        return false;
    }
    for (size_t index = 0; index < set.count; ++index) {
        if (holds->count == holds->capacity) {
            size_t capacity = holds->capacity == 0 ? 64 : holds->capacity * 2;
            BoneBoundaryHold *grown = realloc(holds->items, capacity * sizeof(*grown));
            if (grown == NULL) {
                free(set.items);
                return false;
            }
            holds->items = grown;
            holds->capacity = capacity;
        }
        holds->items[holds->count++] = (BoneBoundaryHold){item, set.items[index], at};
    }
    free(set.items);
    return true;
}

static int bone_boundary_compare_holds(const void *left, const void *right) {
    const BoneBoundaryHold *a = left;
    const BoneBoundaryHold *b = right;
    if (a->item != b->item) return a->item < b->item ? -1 : 1;
    if (a->capability != b->capability) return a->capability < b->capability ? -1 : 1;
    if (a->at.start != b->at.start) return a->at.start < b->at.start ? -1 : 1;
    return 0;
}

/* Every hold, then the first of each declaration and capability. */
static bool bone_boundary_collect(BoneBoundaryChecker *checker, BoneHoldList *holds) {
    const BoneSyntaxTree *syntax = checker->syntax;
    const BoneHirModule *hir = checker->hir;
    const BoneTypeTable *types = checker->types;
    for (size_t expression = 0; expression < syntax->expression_count
        && expression < types->expression_count; ++expression) {
        size_t owner = hir->expression_owners[expression];
        if (owner == BONE_AST_NONE) continue;
        if (!bone_boundary_occurs(checker, holds, owner, types->expressions[expression],
                syntax->expressions[expression].span)) return false;
    }
    for (size_t local = 0; local < hir->local_count && local < types->local_count; ++local) {
        if (hir->locals[local].owner == BONE_AST_NONE) continue;
        if (!bone_boundary_occurs(checker, holds, hir->locals[local].owner, types->locals[local],
                hir->locals[local].name)) return false;
    }
    for (size_t item = 0; item < syntax->item_count; ++item) {
        const BoneSyntaxItem *entry = &syntax->items[item];
        if (entry->return_type_id != BONE_AST_NONE && entry->kind == BONE_ITEM_FUNCTION
            && !bone_boundary_occurs(checker, holds, item,
                bone_boundary_declared(checker, entry->return_type_id), entry->return_type)) {
            return false;
        }
        if (entry->kind == BONE_ITEM_CAPABILITY && entry->capability_source != BONE_AST_NONE) {
            const BoneParameter *source = &syntax->parameters[entry->capability_source];
            if (!bone_boundary_occurs(checker, holds, item,
                    bone_boundary_declared(checker, source->type_id), source->name)) return false;
        }
    }
    for (size_t member = 0; member < syntax->capability_member_count; ++member) {
        const BoneCapabilityMember *entry = &syntax->capability_members[member];
        if (entry->return_type_id != BONE_AST_NONE && !bone_boundary_occurs(checker, holds,
                entry->owner_item, bone_boundary_declared(checker, entry->return_type_id),
                entry->return_type)) return false;
    }
    for (size_t method = 0; method < syntax->trait_method_count; ++method) {
        const BoneTraitMethod *entry = &syntax->trait_methods[method];
        if (entry->return_type_id != BONE_AST_NONE && !bone_boundary_occurs(checker, holds,
                entry->owner_item, bone_boundary_declared(checker, entry->return_type_id),
                entry->return_type)) return false;
    }
    if (holds->count != 0) {
        qsort(holds->items, holds->count, sizeof(*holds->items), bone_boundary_compare_holds);
    }
    size_t kept = 0;
    for (size_t index = 0; index < holds->count; ++index) {
        if (kept != 0 && holds->items[kept - 1].item == holds->items[index].item
            && holds->items[kept - 1].capability == holds->items[index].capability) continue;
        holds->items[kept++] = holds->items[index];
    }
    holds->count = kept;
    return true;
}

static void bone_boundary_checker_free(BoneBoundaryChecker *checker) {
    for (size_t index = 0; index < checker->file_total; ++index) {
        free(checker->files[index].module);
        free(checker->files[index].path);
    }
    free(checker->files);
    if (checker->resolved != NULL) {
        for (size_t unit = 0; unit < checker->package->package_count; ++unit) {
            const BonePackageUnit *entry = &checker->package->packages[unit];
            if (checker->resolved[unit] == NULL) continue;
            for (size_t item = 0; item < entry->boundary_item_count; ++item) {
                free(checker->resolved[unit][item].module);
                free(checker->resolved[unit][item].directory);
            }
            free(checker->resolved[unit]);
        }
    }
    free(checker->resolved);
    free(checker->reaches);
    if (checker->definition_caps != NULL) {
        for (size_t index = 0; index < checker->syntax->item_count; ++index) {
            free(checker->definition_caps[index].items);
        }
    }
    free(checker->definition_caps);
    free(checker->definition_state);
}

static bool bone_boundary_checker_init(
    BoneBoundaryChecker *checker,
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneDiagnostics *diagnostics
) {
    memset(checker, 0, sizeof(*checker));
    checker->package = package;
    checker->source = &package->source;
    checker->syntax = &package->syntax;
    checker->hir = hir;
    checker->types = types;
    checker->diagnostics = diagnostics;
    checker->file_total = package->file_count + package->dependency_file_count;
    size_t items = package->syntax.item_count == 0 ? 1 : package->syntax.item_count;
    checker->files = calloc(checker->file_total == 0 ? 1 : checker->file_total, sizeof(*checker->files));
    checker->definition_caps = calloc(items, sizeof(*checker->definition_caps));
    checker->definition_state = calloc(items, 1);
    size_t units = package->package_count == 0 ? 1 : package->package_count;
    checker->resolved = calloc(units, sizeof(*checker->resolved));
    checker->reaches = calloc(units * units, sizeof(*checker->reaches));
    if (checker->files == NULL || checker->definition_caps == NULL
        || checker->definition_state == NULL || checker->resolved == NULL
        || checker->reaches == NULL) return false;
    for (size_t index = 0; index < checker->file_total; ++index) {
        const BonePackageFile *file = &package->files[index];
        BoneBoundaryFile *entry = &checker->files[index];
        entry->package = file->package;
        entry->module = bone_boundary_path_text(package->source.text, file->module_name);
        const char *relative = file->path;
        if (file->package < package->package_count) {
            const char *directory = package->packages[file->package].load_directory;
            size_t length = directory == NULL ? 0 : strlen(directory);
            if (length != 0 && strncmp(relative, directory, length) == 0) {
                relative += length;
                while (*relative == '/') ++relative;
            }
        }
        entry->path = bone_boundary_copy(relative, strlen(relative));
        if (entry->module == NULL || entry->path == NULL) return false;
    }
    size_t count = package->package_count;
    for (size_t unit = 0; unit < count; ++unit) checker->reaches[unit * count + unit] = true;
    for (bool changed = true; changed; ) {
        changed = false;
        for (size_t from = 0; from < count; ++from) {
            const BonePackageUnit *entry = &package->packages[from];
            for (size_t index = 0; index < entry->dependency_count; ++index) {
                size_t to = entry->dependencies[index].package;
                for (size_t target = 0; target < count; ++target) {
                    if (checker->reaches[to * count + target]
                        && !checker->reaches[from * count + target]) {
                        checker->reaches[from * count + target] = true;
                        changed = true;
                    }
                }
            }
        }
    }
    return true;
}

static const char *bone_boundary_unit_text(const BonePackageUnit *unit) {
    return unit->manifest.source.text;
}

static BoneSpan bone_boundary_manifest_span(const BonePackageUnit *unit, BoneSpan span) {
    return (BoneSpan){unit->manifest.aggregate_start + span.start,
        unit->manifest.aggregate_start + span.end};
}

/* The manifest's name in messages: relative to the root package. */
static void bone_boundary_manifest_name(const BonePackageUnit *unit, char *out, size_t size) {
    if (unit->qualifier == NULL) snprintf(out, size, "%s", BONE_PACKAGE_MANIFEST);
    else snprintf(out, size, "%s/%s", unit->qualifier, BONE_PACKAGE_MANIFEST);
}

/* The package and module path a module path of unit's manifest names: a
   dependency's name first names that dependency. *rest receives the rest. */
static size_t bone_boundary_path_package(
    const BonePackage *package, size_t unit, const char *path, const char **rest
) {
    const BonePackageUnit *entry = &package->packages[unit];
    size_t first = strcspn(path, ".");
    for (size_t index = 0; index < entry->dependency_count; ++index) {
        const char *name = entry->dependencies[index].name;
        if (strlen(name) == first && strncmp(name, path, first) == 0) {
            *rest = path[first] == '.' ? path + first + 1 : path + first;
            return entry->dependencies[index].package;
        }
    }
    *rest = path;
    return unit;
}

static bool bone_boundary_module_matches(const char *module, const char *path, bool star) {
    if (strcmp(module, path) == 0) return true;
    if (!star) return false;
    size_t length = strlen(path);
    return length == 0 || (strncmp(module, path, length) == 0 && module[length] == '.');
}

static bool bone_boundary_directory_covers(const char *file, const char *directory) {
    size_t length = strlen(directory);
    return strncmp(file, directory, length) == 0 && file[length] == '/';
}

static bool bone_boundary_place_covers(
    const BoneResolvedItem *place, size_t unit, size_t package, const char *module,
    const char *file
) {
    if (place->directory != NULL) {
        return package == unit && bone_boundary_directory_covers(file, place->directory);
    }
    return package == place->package && place->module != NULL
        && bone_boundary_module_matches(module, place->module, place->star);
}

/* The item of module in package named name, outside the prelude. */
static size_t bone_boundary_find_item(
    const BoneBoundaryChecker *checker, size_t package, const char *module, const char *name
) {
    const BoneSyntaxTree *syntax = checker->syntax;
    size_t length = strlen(name);
    for (size_t item = 0; item < syntax->item_count; ++item) {
        const BoneSyntaxItem *entry = &syntax->items[item];
        if (entry->is_lambda || entry->kind == BONE_ITEM_TEST
            || entry->kind == BONE_ITEM_IMPLEMENTATION) continue;
        size_t file = bone_boundary_item_file(checker, item);
        if (file == SIZE_MAX || checker->files[file].package != package
            || strcmp(checker->files[file].module, module) != 0) continue;
        if (entry->name.end - entry->name.start == length
            && memcmp(checker->source->text + entry->name.start, name, length) == 0) return item;
    }
    return BONE_AST_NONE;
}

static size_t bone_boundary_prelude_capability(const BoneBoundaryChecker *checker, const char *name) {
    const BoneSyntaxTree *syntax = checker->syntax;
    size_t length = strlen(name);
    for (size_t item = syntax->item_count - syntax->prelude_item_count; item < syntax->item_count;
        ++item) {
        const BoneSyntaxItem *entry = &syntax->items[item];
        if (entry->is_lambda || entry->kind != BONE_ITEM_CAPABILITY || !entry->is_public) continue;
        if (entry->name.end - entry->name.start == length
            && memcmp(checker->source->text + entry->name.start, name, length) == 0) return item;
    }
    return BONE_AST_NONE;
}

static bool bone_boundary_module_exists(
    const BoneBoundaryChecker *checker, size_t package, const char *module, bool star
) {
    for (size_t file = 0; file < checker->file_total; ++file) {
        if (checker->files[file].package == package
            && bone_boundary_module_matches(checker->files[file].module, module, star)) return true;
    }
    return false;
}

static bool bone_boundary_error(
    BoneBoundaryChecker *checker, const char *code, BoneSpan span, const char *format, ...
) __attribute__((format(printf, 4, 5)));

static bool bone_boundary_error(
    BoneBoundaryChecker *checker, const char *code, BoneSpan span, const char *format, ...
) {
    char message[256];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    if (!bone_diagnostics_add(checker->diagnostics, code, BONE_SEVERITY_ERROR, span, "%s", message)) {
        checker->failed = true;
        return false;
    }
    return true;
}

/* The declaration's module, in its own package. */
static const char *bone_boundary_item_module(const BoneBoundaryChecker *checker, size_t item) {
    size_t file = bone_boundary_item_file(checker, item);
    return file == SIZE_MAX ? "" : checker->files[file].module;
}

static size_t bone_boundary_item_package(const BoneBoundaryChecker *checker, size_t item) {
    size_t file = bone_boundary_item_file(checker, item);
    return file == SIZE_MAX ? SIZE_MAX : checker->files[file].package;
}

/* Resolves the lines of every manifest; reports BONE-BOUNDARY-003 to -005. */
static bool bone_boundary_resolve(BoneBoundaryChecker *checker) {
    const BonePackage *package = checker->package;
    for (size_t unit = 0; unit < package->package_count; ++unit) {
        const BonePackageUnit *entry = &package->packages[unit];
        if (entry->boundary_item_count == 0) continue;
        checker->resolved[unit] = calloc(entry->boundary_item_count, sizeof(BoneResolvedItem));
        if (checker->resolved[unit] == NULL) return false;
        const char *text = bone_boundary_unit_text(entry);
        for (size_t line_index = 0; line_index < entry->boundary_count; ++line_index) {
            const BoneBoundaryLine *line = &entry->boundaries[line_index];
            for (size_t offset = 0; offset < line->capability_count + line->place_count; ++offset) {
                size_t index = line->first_capability + offset;
                const BoneBoundaryItem *item = &entry->boundary_items[index];
                BoneResolvedItem *resolved = &checker->resolved[unit][index];
                resolved->capability = BONE_AST_NONE;
                resolved->package = SIZE_MAX;
                BoneSpan at = bone_boundary_manifest_span(entry, item->span);
                char *path = bone_boundary_copy(text + item->path.start,
                    item->path.end - item->path.start);
                if (path == NULL) return false;
                if (offset < line->capability_count) {
                    char *name = bone_boundary_copy(text + item->name.start,
                        item->name.end - item->name.start);
                    if (name == NULL) {
                        free(path);
                        return false;
                    }
                    if (path[0] == '\0') {
                        resolved->capability = bone_boundary_prelude_capability(checker, name);
                        if (resolved->capability == BONE_AST_NONE) {
                            (void)bone_boundary_error(checker, "BONE-BOUNDARY-003", at,
                                "%s is not a capability of the prelude; a declared capability is "
                                "named module::%s", name, name);
                        }
                    } else {
                        const char *rest = NULL;
                        size_t target = bone_boundary_path_package(package, unit, path, &rest);
                        const char *module_text = rest;
                        if (rest[0] == '\0' || !bone_boundary_module_exists(checker, target, rest, false)) {
                            (void)bone_boundary_error(checker, "BONE-BOUNDARY-003", at,
                                "no module %s for the capability %s::%s", path, path, name);
                        } else {
                            size_t found = bone_boundary_find_item(checker, target, module_text, name);
                            if (found == BONE_AST_NONE) {
                                (void)bone_boundary_error(checker, "BONE-BOUNDARY-003", at,
                                    "module %s declares no %s", path, name);
                            } else if (checker->syntax->items[found].kind != BONE_ITEM_CAPABILITY) {
                                (void)bone_boundary_error(checker, "BONE-BOUNDARY-003", at,
                                    "%s::%s is a %s, not a capability", path, name,
                                    bone_declaration_kind_word(checker->syntax->items[found].kind));
                            } else {
                                resolved->capability = found;
                            }
                        }
                    }
                    free(name);
                    free(path);
                } else if (item->directory) {
                    resolved->directory = path;
                    bool found = false;
                    for (size_t file = 0; !found && file < checker->file_total; ++file) {
                        found = checker->files[file].package == unit
                            && bone_boundary_directory_covers(checker->files[file].path, path);
                    }
                    if (!found) {
                        (void)bone_boundary_error(checker, "BONE-BOUNDARY-004", at,
                            "no source file of the package is under \"%s\"", path);
                    }
                } else {
                    const char *rest = NULL;
                    size_t target = bone_boundary_path_package(package, unit, path, &rest);
                    resolved->package = target;
                    resolved->star = item->star;
                    resolved->module = bone_boundary_copy(rest, strlen(rest));
                    if (resolved->module == NULL) {
                        free(path);
                        return false;
                    }
                    bool exists = (rest[0] != '\0' || item->star)
                        && bone_boundary_module_exists(checker, target, rest, item->star);
                    if (!exists) {
                        (void)bone_boundary_error(checker, "BONE-BOUNDARY-004", at,
                            item->star ? "no module is %s or below it" : "no module %s",
                            path);
                    }
                    free(path);
                }
                if (checker->failed) return false;
            }
            if (line->kind != BONE_BOUNDARY_DENY) continue;
            for (size_t offset = 0; offset < line->capability_count; ++offset) {
                size_t capability = checker->resolved[unit][line->first_capability + offset].capability;
                if (capability == BONE_AST_NONE
                    || bone_boundary_is_prelude_item(checker->syntax, capability)) continue;
                size_t declared_in = bone_boundary_item_package(checker, capability);
                const char *declaring = bone_boundary_item_module(checker, capability);
                bool covered = false;
                for (size_t place = 0; !covered && place < line->place_count; ++place) {
                    const BoneResolvedItem *resolved
                        = &checker->resolved[unit][line->first_place + place];
                    for (size_t file = 0; !covered && file < checker->file_total; ++file) {
                        if (checker->files[file].package != declared_in
                            || strcmp(checker->files[file].module, declaring) != 0) continue;
                        covered = bone_boundary_place_covers(resolved, unit, declared_in,
                            declaring, checker->files[file].path);
                    }
                }
                if (covered) {
                    const BoneBoundaryItem *item
                        = &entry->boundary_items[line->first_capability + offset];
                    (void)bone_boundary_error(checker, "BONE-BOUNDARY-005",
                        bone_boundary_manifest_span(entry, line->span),
                        "this line denies %.*s in its declaring module %s, which may always hold it",
                        (int)(item->span.end - item->span.start), text + item->span.start, declaring);
                    if (checker->failed) return false;
                }
            }
        }
    }
    return true;
}

/* A line a declaration at file breaks by holding capability. */
typedef struct {
    size_t unit;
    size_t line;
} BoneBrokenLine;

/*
 * The lines that do not allow capability in file, in unit and line order:
 * at most capacity of them in broken; the count.
 */
static size_t bone_boundary_broken(
    const BoneBoundaryChecker *checker, size_t capability, size_t file,
    BoneBrokenLine *broken, size_t capacity
) {
    const BonePackage *package = checker->package;
    const BoneBoundaryFile *place = &checker->files[file];
    size_t count = 0;
    size_t declared_in = bone_boundary_is_prelude_item(checker->syntax, capability)
        ? SIZE_MAX : bone_boundary_item_package(checker, capability);
    if (declared_in == place->package
        && strcmp(bone_boundary_item_module(checker, capability), place->module) == 0) return 0;
    for (size_t unit = 0; unit < package->package_count; ++unit) {
        const BonePackageUnit *entry = &package->packages[unit];
        if (entry->boundary_count == 0 || checker->resolved[unit] == NULL
            || place->package >= package->package_count
            || !checker->reaches[unit * package->package_count + place->package]) continue;
        bool confined = false;
        bool inside = false;
        for (size_t pass = 0; pass < 2; ++pass) {
            for (size_t index = 0; index < entry->boundary_count; ++index) {
                const BoneBoundaryLine *line = &entry->boundaries[index];
                bool names = false;
                for (size_t offset = 0; offset < line->capability_count; ++offset) {
                    names = names || checker->resolved[unit][line->first_capability + offset].capability
                        == capability;
                }
                if (!names) continue;
                bool covers = false;
                for (size_t offset = 0; offset < line->place_count; ++offset) {
                    covers = covers || bone_boundary_place_covers(
                        &checker->resolved[unit][line->first_place + offset], unit, place->package,
                        place->module, place->path);
                }
                if (pass == 0) {
                    if (line->kind == BONE_BOUNDARY_CONFINE) {
                        confined = true;
                        inside = inside || covers;
                    }
                    continue;
                }
                bool breaks = line->kind == BONE_BOUNDARY_DENY ? covers : !inside;
                if (breaks && count < capacity) broken[count++] = (BoneBrokenLine){unit, index};
                (void)confined;
            }
        }
    }
    return count;
}

typedef struct {
    BoneSpan at;
    size_t unit;
    size_t line;
    int code;
    char message[256];
} BoneBoundaryViolation;

static int bone_boundary_compare_violations(const void *left, const void *right) {
    const BoneBoundaryViolation *a = left;
    const BoneBoundaryViolation *b = right;
    if (a->at.start != b->at.start) return a->at.start < b->at.start ? -1 : 1;
    if (a->unit != b->unit) return a->unit < b->unit ? -1 : 1;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    return a->code < b->code ? -1 : a->code > b->code;
}

/* The text of the line from its first place to its last. */
static void bone_boundary_places_text(
    const BonePackageUnit *entry, const BoneBoundaryLine *line, char *out, size_t size
) {
    const BoneBoundaryItem *first = &entry->boundary_items[line->first_place];
    const BoneBoundaryItem *last = &entry->boundary_items[line->first_place + line->place_count - 1];
    snprintf(out, size, "%.*s", (int)(last->span.end - first->span.start),
        entry->manifest.source.text + first->span.start);
}

/* The capability as the line writes it. */
static void bone_boundary_written_capability(
    const BoneBoundaryChecker *checker, const BonePackageUnit *entry, size_t unit,
    const BoneBoundaryLine *line, size_t capability, char *out, size_t size
) {
    for (size_t offset = 0; offset < line->capability_count; ++offset) {
        if (checker->resolved[unit][line->first_capability + offset].capability != capability) continue;
        const BoneBoundaryItem *item = &entry->boundary_items[line->first_capability + offset];
        snprintf(out, size, "%.*s", (int)(item->span.end - item->span.start),
            entry->manifest.source.text + item->span.start);
        return;
    }
    snprintf(out, size, "?");
}

/* What the line says about the capability: `confines to …` or `denies in …`. */
static void bone_boundary_rule_text(
    const BoneBoundaryChecker *checker, size_t unit, size_t line_index, char *out, size_t size
) {
    const BonePackageUnit *entry = &checker->package->packages[unit];
    const BoneBoundaryLine *line = &entry->boundaries[line_index];
    char manifest[128];
    char places[160];
    bone_boundary_manifest_name(entry, manifest, sizeof(manifest));
    bone_boundary_places_text(entry, line, places, sizeof(places));
    snprintf(out, size, "%s:%zu %s %s", manifest, line->line,
        line->kind == BONE_BOUNDARY_CONFINE ? "confines to" : "denies in", places);
}

typedef struct {
    BoneBoundaryViolation *items;
    size_t count;
    size_t capacity;
} BoneViolationList;

static BoneBoundaryViolation *bone_boundary_violation(BoneViolationList *list) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        BoneBoundaryViolation *grown = realloc(list->items, capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        list->items = grown;
        list->capacity = capacity;
    }
    BoneBoundaryViolation *added = &list->items[list->count++];
    memset(added, 0, sizeof(*added));
    return added;
}

/* Whether some line names the capability. */
static bool bone_boundary_named(const BoneBoundaryChecker *checker, size_t capability) {
    for (size_t unit = 0; unit < checker->package->package_count; ++unit) {
        const BonePackageUnit *entry = &checker->package->packages[unit];
        for (size_t index = 0; checker->resolved[unit] != NULL && index < entry->boundary_item_count;
            ++index) {
            if (checker->resolved[unit][index].capability == capability) return true;
        }
    }
    return false;
}

/* `module::Name`, or the bare name of a prelude declaration. */
static void bone_boundary_declaration_name(
    const BoneBoundaryChecker *checker, size_t item, char *out, size_t size
) {
    const BoneSyntaxItem *entry = &checker->syntax->items[item];
    if (bone_boundary_is_prelude_item(checker->syntax, item)) {
        snprintf(out, size, "%.*s", (int)(entry->name.end - entry->name.start),
            checker->source->text + entry->name.start);
        return;
    }
    char *name = bone_declaration_item_name(checker->source, entry);
    snprintf(out, size, "%s::%s", bone_boundary_item_module(checker, item), name == NULL ? "?" : name);
    free(name);
}

static bool bone_boundary_report(BoneBoundaryChecker *checker, const BoneHoldList *holds) {
    BoneViolationList list = {0};
    bool complete = true;
    for (size_t index = 0; complete && index < holds->count; ++index) {
        const BoneBoundaryHold *hold = &holds->items[index];
        size_t file = bone_boundary_item_file(checker, hold->item);
        if (file == SIZE_MAX) continue;
        BoneBrokenLine broken[64];
        size_t count = bone_boundary_broken(checker, hold->capability, file, broken, 64);
        char declaration[160];
        bone_boundary_declaration_name(checker, hold->item, declaration, sizeof(declaration));
        for (size_t at = 0; complete && at < count; ++at) {
            BoneBoundaryViolation *violation = bone_boundary_violation(&list);
            if (violation == NULL) {
                complete = false;
                break;
            }
            const BonePackageUnit *entry = &checker->package->packages[broken[at].unit];
            char written[128];
            char rule[200];
            bone_boundary_written_capability(checker, entry, broken[at].unit,
                &entry->boundaries[broken[at].line], hold->capability, written, sizeof(written));
            bone_boundary_rule_text(checker, broken[at].unit, broken[at].line, rule, sizeof(rule));
            violation->at = hold->at;
            violation->unit = broken[at].unit;
            violation->line = broken[at].line;
            violation->code = 1;
            snprintf(violation->message, sizeof(violation->message),
                "%s %s holds capability %s, which %s",
                bone_declaration_kind_word(checker->syntax->items[hold->item].kind), declaration,
                written, rule);
        }
    }
    const BoneTypeTable *types = checker->types;
    for (size_t index = 0; complete && index < types->interface_coercion_count; ++index) {
        const BoneInterfaceCoercion *coercion = &types->interface_coercions[index];
        if (coercion->expression >= checker->syntax->expression_count) continue;
        size_t owner = checker->hir->expression_owners[coercion->expression];
        if (owner == BONE_AST_NONE) continue;
        owner = bone_boundary_top(checker->syntax, owner);
        if (owner >= checker->syntax->item_count
            || bone_boundary_is_prelude_item(checker->syntax, owner)
            || !bone_boundary_named(checker, coercion->capability)) continue;
        for (size_t file = 0; file < checker->file_total; ++file) {
            BoneBrokenLine broken;
            if (bone_boundary_broken(checker, coercion->interface, file, &broken, 1) != 0
                || bone_boundary_broken(checker, coercion->capability, file, &broken, 1) == 0) continue;
            BoneBoundaryViolation *violation = bone_boundary_violation(&list);
            if (violation == NULL) {
                complete = false;
                break;
            }
            const BonePackageUnit *entry = &checker->package->packages[broken.unit];
            const BoneBoundaryLine *line = &entry->boundaries[broken.line];
            char written[128];
            char interface[160];
            char manifest[128];
            char places[160];
            bone_boundary_written_capability(checker, entry, broken.unit, line,
                coercion->capability, written, sizeof(written));
            bone_boundary_declaration_name(checker, coercion->interface, interface, sizeof(interface));
            bone_boundary_manifest_name(entry, manifest, sizeof(manifest));
            bone_boundary_places_text(entry, line, places, sizeof(places));
            violation->at = checker->syntax->expressions[coercion->expression].span;
            violation->unit = broken.unit;
            violation->line = broken.line;
            violation->code = 2;
            snprintf(violation->message, sizeof(violation->message),
                "capability %s given as capability %s, which %s may hold, where %s:%zu %s %s %s %s",
                written, interface, checker->files[file].module, manifest, line->line,
                line->kind == BONE_BOUNDARY_CONFINE ? "confines" : "denies", written,
                line->kind == BONE_BOUNDARY_CONFINE ? "to" : "in", places);
            break;
        }
    }
    if (complete && list.count != 0) {
        qsort(list.items, list.count, sizeof(*list.items), bone_boundary_compare_violations);
    }
    for (size_t index = 0; complete && index < list.count; ++index) {
        const BoneBoundaryViolation *violation = &list.items[index];
        const BonePackageUnit *entry = &checker->package->packages[violation->unit];
        if (!bone_boundary_error(checker, violation->code == 1 ? "BONE-BOUNDARY-001"
                : "BONE-BOUNDARY-002", violation->at, "%s", violation->message)) {
            complete = false;
            break;
        }
        bone_diagnostics_set_secondary(checker->diagnostics,
            bone_boundary_manifest_span(entry, entry->boundaries[violation->line].span));
    }
    free(list.items);
    return complete;
}

static bool bone_boundary_any_lines(const BonePackage *package) {
    for (size_t unit = 0; unit < package->package_count; ++unit) {
        if (package->packages[unit].boundary_count != 0) return true;
    }
    return false;
}

bool bone_boundary_check(
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneDiagnostics *diagnostics
) {
    if (!bone_boundary_any_lines(package)) return true;
    BoneBoundaryChecker checker;
    bool complete = bone_boundary_checker_init(&checker, package, hir, types, diagnostics);
    size_t before = diagnostics->count;
    complete = complete && bone_boundary_resolve(&checker);
    if (complete && diagnostics->count == before) {
        BoneHoldList holds = {0};
        complete = bone_boundary_collect(&checker, &holds) && bone_boundary_report(&checker, &holds);
        free(holds.items);
    }
    bone_boundary_checker_free(&checker);
    if (!complete) diagnostics->allocation_failed = true;
    return complete;
}

bool bone_boundary_holds(
    const BonePackage *package,
    const BoneHirModule *hir,
    const BoneTypeTable *types,
    BoneBoundaryHold **holds,
    size_t *count
) {
    *holds = NULL;
    *count = 0;
    BoneDiagnostics unused;
    bone_diagnostics_init(&unused);
    BoneBoundaryChecker checker;
    BoneHoldList list = {0};
    bool complete = bone_boundary_checker_init(&checker, package, hir, types, &unused)
        && bone_boundary_collect(&checker, &list);
    bone_boundary_checker_free(&checker);
    bone_diagnostics_free(&unused);
    if (!complete) {
        free(list.items);
        return false;
    }
    *holds = list.items;
    *count = list.count;
    return true;
}
