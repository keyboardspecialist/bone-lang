#include "bone/compilation.h"

#include <stdint.h>
#include <stdlib.h>

#include "resource_internal.h"

#undef malloc
#undef calloc
#undef realloc

static _Thread_local BoneResourceBudget *bone_active_budget;

void bone_compilation_limits_default(BoneCompilationLimits *limits) {
    if (limits == NULL) return;
    *limits = (BoneCompilationLimits){
        .source_bytes_per_file = 8u * 1024u * 1024u,
        .package_source_bytes = 64u * 1024u * 1024u,
        .source_files = 1024,
        .directory_depth = 64,
        .directory_entries = 100000,
        /* Sized so one source file at the per-file byte limit fits: ordinary
           code measures about 0.5 tokens, 2.5 arena entries, and 160 cumulative
           allocation bytes per source byte. */
        .tokens = 16000000,
        .arena_entries = 64000000,
        .diagnostics = 256,
        .allocation_bytes = UINT64_C(4294967296) > SIZE_MAX
            ? SIZE_MAX : (size_t)UINT64_C(4294967296),
        .allocation_count = 16000000,
    };
}

void bone_resource_begin(BoneResourceBudget *budget) {
    bone_active_budget = budget;
}

void bone_resource_end(BoneResourceBudget *budget) {
    if (bone_active_budget == budget) bone_active_budget = NULL;
}

const char *bone_resource_failure(const BoneResourceBudget *budget) {
    return budget == NULL ? NULL : budget->failure;
}

static bool bone_resource_charge(
    size_t *used, size_t amount, size_t limit, const char *failure
) {
    if (bone_active_budget == NULL) return true;
    if (amount > SIZE_MAX - *used || *used + amount > limit) {
        if (bone_active_budget->failure == NULL) bone_active_budget->failure = failure;
        return false;
    }
    *used += amount;
    return true;
}

bool bone_resource_charge_source(size_t bytes) {
    if (bone_active_budget == NULL) return true;
    if (bytes > bone_active_budget->limits.source_bytes_per_file) {
        if (bone_active_budget->failure == NULL) {
            bone_active_budget->failure = "source file byte limit exceeded";
        }
        return false;
    }
    return bone_resource_charge(&bone_active_budget->source_bytes, bytes,
        bone_active_budget->limits.package_source_bytes,
        "package source byte limit exceeded");
}

bool bone_resource_charge_file(void) {
    if (bone_active_budget == NULL) return true;
    return bone_resource_charge(&bone_active_budget->files, 1,
        bone_active_budget->limits.source_files, "source file limit exceeded");
}

bool bone_resource_charge_directory(size_t depth) {
    if (bone_active_budget == NULL) return true;
    if (depth > bone_active_budget->limits.directory_depth) {
        if (bone_active_budget->failure == NULL) {
            bone_active_budget->failure = "directory depth limit exceeded";
        }
        return false;
    }
    return bone_resource_charge(&bone_active_budget->directory_entries, 1,
        bone_active_budget->limits.directory_entries,
        "directory entry limit exceeded");
}

bool bone_resource_charge_token(void) {
    if (bone_active_budget == NULL) return true;
    return bone_resource_charge(&bone_active_budget->tokens, 1,
        bone_active_budget->limits.tokens, "token limit exceeded");
}

bool bone_resource_charge_arena(size_t entries) {
    if (bone_active_budget == NULL) return true;
    return bone_resource_charge(&bone_active_budget->arena_entries, entries,
        bone_active_budget->limits.arena_entries, "compiler arena limit exceeded");
}

bool bone_resource_charge_diagnostic(void) {
    if (bone_active_budget == NULL) return true;
    return bone_resource_charge(&bone_active_budget->diagnostics, 1,
        bone_active_budget->limits.diagnostics, "diagnostic limit exceeded");
}

static bool bone_resource_charge_allocation(size_t size) {
    if (bone_active_budget == NULL) return true;
    if (!bone_resource_charge(&bone_active_budget->allocation_count, 1,
        bone_active_budget->limits.allocation_count,
        "compiler allocation count limit exceeded")) return false;
    return bone_resource_charge(&bone_active_budget->allocation_bytes, size,
        bone_active_budget->limits.allocation_bytes,
        "compiler allocation byte limit exceeded");
}

void *bone_resource_malloc(size_t size) {
    if (!bone_resource_charge_allocation(size)) return NULL;
    return malloc(size);
}

void *bone_resource_calloc(size_t count, size_t size) {
    if (size != 0 && count > SIZE_MAX / size) return NULL;
    if (!bone_resource_charge_allocation(count * size)) return NULL;
    return calloc(count, size);
}

void *bone_resource_realloc(void *allocation, size_t size) {
    if (!bone_resource_charge_allocation(size)) return NULL;
    return realloc(allocation, size);
}
