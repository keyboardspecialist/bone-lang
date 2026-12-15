#ifndef BONE_FORMATTER_H
#define BONE_FORMATTER_H

#include "bone/diagnostic.h"
#include "bone/source.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *text;
    size_t length;
    size_t capacity;
} BoneFormatted;

void bone_formatted_init(BoneFormatted *formatted);
void bone_formatted_free(BoneFormatted *formatted);
bool bone_format_source(
    const BoneSource *source,
    BoneFormatted *formatted,
    BoneDiagnostics *diagnostics
);

#endif
