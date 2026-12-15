#ifndef BONE_SOURCE_INTERNAL_H
#define BONE_SOURCE_INTERNAL_H

#include "bone/source.h"

#include <stdint.h>

typedef enum {
    BONE_SOURCE_LOAD_SUCCEEDED,
    BONE_SOURCE_LOAD_IO_FAILED,
    BONE_SOURCE_LOAD_RESOURCE_FAILED,
} BoneSourceLoadOutcome;

typedef struct {
    uintmax_t device;
    uintmax_t inode;
} BoneSourceIdentity;

BoneSourceLoadOutcome bone_source_load_expected(
    BoneSource *source,
    const char *path,
    const BoneSourceIdentity *expected,
    char *error,
    size_t error_size
);

#endif
