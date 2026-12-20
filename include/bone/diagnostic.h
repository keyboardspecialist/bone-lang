#ifndef BONE_DIAGNOSTIC_H
#define BONE_DIAGNOSTIC_H

#include "bone/source.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef enum {
    BONE_SEVERITY_ERROR,
    BONE_SEVERITY_WARNING,
} BoneSeverity;

typedef struct {
    char code[32];
    BoneSeverity severity;
    char message[256];
    BoneSpan span;
    /* A second location, such as the manifest line a boundary error breaks. */
    bool has_secondary;
    BoneSpan secondary;
} BoneDiagnostic;

typedef struct {
    BoneDiagnostic *items;
    size_t count;
    size_t capacity;
    bool allocation_failed;
} BoneDiagnostics;

void bone_diagnostics_init(BoneDiagnostics *diagnostics);
void bone_diagnostics_free(BoneDiagnostics *diagnostics);
bool bone_diagnostics_add(
    BoneDiagnostics *diagnostics,
    const char *code,
    BoneSeverity severity,
    BoneSpan span,
    const char *format,
    ...
);
/* Gives the diagnostic added last a second location. */
void bone_diagnostics_set_secondary(BoneDiagnostics *diagnostics, BoneSpan span);
bool bone_diagnostics_has_errors(const BoneDiagnostics *diagnostics);
/* Puts the diagnostics in source order: by the start of the primary
   location, whose offsets list the files in package order, then by code,
   then by message; the order is otherwise kept. Of diagnostics with the
   same code, location and message, only the first is kept. */
void bone_diagnostics_sort(BoneDiagnostics *diagnostics);
void bone_diagnostics_render_human(
    FILE *stream,
    const BoneSource *source,
    const BoneDiagnostics *diagnostics
);

#endif
