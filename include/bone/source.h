#ifndef BONE_SOURCE_H
#define BONE_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *path;
    char *text;
    size_t length;
    size_t *line_starts;
    size_t line_count;
} BoneSource;

typedef struct {
    size_t start;
    size_t end;
} BoneSpan;

typedef struct {
    size_t line;
    size_t column;
} BonePosition;

bool bone_source_from_text(BoneSource *source, const char *path, const char *text);
void bone_source_free(BoneSource *source);
BonePosition bone_source_position(const BoneSource *source, size_t offset);

#endif
