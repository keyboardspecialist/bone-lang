#ifndef BONE_RESOURCE_INTERNAL_H
#define BONE_RESOURCE_INTERNAL_H

#include "bone/compilation.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    BoneCompilationLimits limits;
    size_t source_bytes;
    size_t files;
    size_t directory_entries;
    size_t tokens;
    size_t arena_entries;
    size_t diagnostics;
    size_t allocation_bytes;
    size_t allocation_count;
    const char *failure;
} BoneResourceBudget;

void bone_resource_begin(BoneResourceBudget *budget);
void bone_resource_end(BoneResourceBudget *budget);
const char *bone_resource_failure(const BoneResourceBudget *budget);
bool bone_resource_charge_source(size_t bytes);
bool bone_resource_charge_file(void);
bool bone_resource_charge_directory(size_t depth);
bool bone_resource_charge_token(void);
bool bone_resource_charge_arena(size_t entries);
bool bone_resource_charge_diagnostic(void);

void *bone_resource_malloc(size_t size);
void *bone_resource_calloc(size_t count, size_t size);
void *bone_resource_realloc(void *allocation, size_t size);

#define malloc(size) bone_resource_malloc(size)
#define calloc(count, size) bone_resource_calloc(count, size)
#define realloc(allocation, size) bone_resource_realloc(allocation, size)

#endif
