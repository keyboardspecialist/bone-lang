#include "bone/diagnostic.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

void bone_diagnostics_init(BoneDiagnostics *diagnostics) {
    memset(diagnostics, 0, sizeof(*diagnostics));
}

void bone_diagnostics_free(BoneDiagnostics *diagnostics) {
    free(diagnostics->items);
    memset(diagnostics, 0, sizeof(*diagnostics));
}

bool bone_diagnostics_add(
    BoneDiagnostics *diagnostics,
    const char *code,
    BoneSeverity severity,
    BoneSpan span,
    const char *format,
    ...
) {
    if (!bone_resource_charge_diagnostic()) {
        diagnostics->allocation_failed = true;
        return false;
    }
    if (diagnostics->count == diagnostics->capacity) {
        if (diagnostics->capacity > SIZE_MAX / 2) {
            diagnostics->allocation_failed = true;
            return false;
        }
        size_t capacity = diagnostics->capacity == 0 ? 8 : diagnostics->capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*diagnostics->items)) {
            diagnostics->allocation_failed = true;
            return false;
        }
        BoneDiagnostic *items = realloc(diagnostics->items, capacity * sizeof(*items));
        if (items == NULL) {
            diagnostics->allocation_failed = true;
            return false;
        }
        diagnostics->items = items;
        diagnostics->capacity = capacity;
    }

    BoneDiagnostic *diagnostic = &diagnostics->items[diagnostics->count++];
    memset(diagnostic, 0, sizeof(*diagnostic));
    snprintf(diagnostic->code, sizeof(diagnostic->code), "%s", code);
    diagnostic->severity = severity;
    diagnostic->span = span;

    va_list arguments;
    va_start(arguments, format);
    vsnprintf(diagnostic->message, sizeof(diagnostic->message), format, arguments);
    va_end(arguments);
    return true;
}

void bone_diagnostics_set_secondary(BoneDiagnostics *diagnostics, BoneSpan span) {
    if (diagnostics->count == 0) return;
    diagnostics->items[diagnostics->count - 1].has_secondary = true;
    diagnostics->items[diagnostics->count - 1].secondary = span;
}

bool bone_diagnostics_has_errors(const BoneDiagnostics *diagnostics) {
    if (diagnostics->allocation_failed) {
        return true;
    }
    for (size_t index = 0; index < diagnostics->count; ++index) {
        if (diagnostics->items[index].severity == BONE_SEVERITY_ERROR) {
            return true;
        }
    }
    return false;
}

static const char *bone_severity_name(BoneSeverity severity) {
    return severity == BONE_SEVERITY_ERROR ? "error" : "warning";
}

void bone_diagnostics_render_human(
    FILE *stream,
    const BoneSource *source,
    const BoneDiagnostics *diagnostics
) {
    for (size_t index = 0; index < diagnostics->count; ++index) {
        const BoneDiagnostic *diagnostic = &diagnostics->items[index];
        BonePosition position = bone_source_position(source, diagnostic->span.start);
        fprintf(
            stream,
            "%s:%zu:%zu: %s[%s]: %s\n",
            source->path,
            position.line,
            position.column,
            bone_severity_name(diagnostic->severity),
            diagnostic->code,
            diagnostic->message
        );
    }
}
