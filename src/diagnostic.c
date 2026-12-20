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

static int bone_diagnostic_compare(const BoneDiagnostic *left, const BoneDiagnostic *right) {
    if (left->span.start != right->span.start) {
        return left->span.start < right->span.start ? -1 : 1;
    }
    int code = strcmp(left->code, right->code);
    if (code != 0) return code;
    return strcmp(left->message, right->message);
}

void bone_diagnostics_sort(BoneDiagnostics *diagnostics) {
    size_t count = diagnostics->count;
    if (count < 2) return;
    BoneDiagnostic *spare = malloc(count * sizeof(*spare));
    if (spare == NULL) {
        diagnostics->allocation_failed = true;
        return;
    }
    /* A bottom-up merge sort, which keeps equal diagnostics in their order. */
    BoneDiagnostic *from = diagnostics->items;
    BoneDiagnostic *to = spare;
    for (size_t width = 1; width < count; width *= 2) {
        for (size_t low = 0; low < count; low += 2 * width) {
            size_t middle = low + width < count ? low + width : count;
            size_t high = middle + width < count ? middle + width : count;
            size_t left = low;
            size_t right = middle;
            size_t at = low;
            while (left < middle && right < high) {
                to[at++] = bone_diagnostic_compare(&from[right], &from[left]) < 0
                    ? from[right++] : from[left++];
            }
            while (left < middle) to[at++] = from[left++];
            while (right < high) to[at++] = from[right++];
        }
        BoneDiagnostic *swap = from;
        from = to;
        to = swap;
    }
    if (from != diagnostics->items) memcpy(diagnostics->items, from, count * sizeof(*from));
    free(spare);
    size_t kept = 1;
    for (size_t index = 1; index < count; ++index) {
        if (bone_diagnostic_compare(&diagnostics->items[kept - 1], &diagnostics->items[index]) != 0) {
            diagnostics->items[kept++] = diagnostics->items[index];
        }
    }
    diagnostics->count = kept;
}
