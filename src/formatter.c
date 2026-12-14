#include "sol/formatter.h"

#include "sol/lexer.h"
#include "sol/parser.h"
#include "sol/token.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    SolFormatted *output;
    bool allocation_failed;
} SolFormatWriter;

/* Trailing-comma edits, per token: an existing trailing comma of a list is
   dropped, and a multi-line list gets its comma directly after its last item. */
enum {
    SOL_FORMAT_TRAILING_COMMA = 1,
    SOL_FORMAT_COMMA_AFTER = 2,
};

typedef enum {
    SOL_FORMAT_ANGLE_NONE,
    SOL_FORMAT_ANGLE_DELIMITER,
    SOL_FORMAT_ANGLE_COMPARISON,
} SolFormatAngleRole;

static bool sol_format_reserve(SolFormatWriter *writer, size_t additional) {
    SolFormatted *output = writer->output;
    if (additional > SIZE_MAX - output->length - 1) {
        writer->allocation_failed = true;
        return false;
    }
    size_t required = output->length + additional + 1;
    if (required <= output->capacity) return true;

    size_t capacity = output->capacity == 0 ? 256 : output->capacity;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    char *text = realloc(output->text, capacity);
    if (text == NULL) {
        writer->allocation_failed = true;
        return false;
    }
    output->text = text;
    output->capacity = capacity;
    return true;
}

static bool sol_format_append_bytes(SolFormatWriter *writer, const char *text, size_t length) {
    if (!sol_format_reserve(writer, length)) return false;
    memcpy(writer->output->text + writer->output->length, text, length);
    writer->output->length += length;
    writer->output->text[writer->output->length] = '\0';
    return true;
}

static bool sol_format_append_byte(SolFormatWriter *writer, char byte) {
    return sol_format_append_bytes(writer, &byte, 1);
}

static bool sol_format_at_line_start(const SolFormatted *output) {
    return output->length == 0 || output->text[output->length - 1] == '\n';
}

static bool sol_format_indent(SolFormatWriter *writer, size_t depth) {
    static const char spaces[] = "                                ";
    if (depth > SIZE_MAX / 4) {
        writer->allocation_failed = true;
        return false;
    }
    size_t remaining = depth * 4;
    while (remaining != 0) {
        size_t count = remaining < sizeof(spaces) - 1 ? remaining : sizeof(spaces) - 1;
        if (!sol_format_append_bytes(writer, spaces, count)) return false;
        remaining -= count;
    }
    return true;
}

static bool sol_format_break(SolFormatWriter *writer, size_t count) {
    size_t wanted = count > 2 ? 2 : count;
    size_t present = 0;
    size_t cursor = writer->output->length;
    while (cursor != 0 && writer->output->text[cursor - 1] == '\n') {
        --cursor;
        ++present;
    }
    while (present < wanted) {
        if (!sol_format_append_byte(writer, '\n')) return false;
        ++present;
    }
    return true;
}

static bool sol_format_is_word(SolTokenKind kind) {
    return (kind >= SOL_TOKEN_IDENTIFIER && kind <= SOL_TOKEN_WHEN);
}

static bool sol_format_is_keyword(SolTokenKind kind) {
    return kind > SOL_TOKEN_STRING && kind <= SOL_TOKEN_WHEN;
}

static bool sol_format_is_binary(SolTokenKind kind) {
    switch (kind) {
        case SOL_TOKEN_LESS_EQUAL:
        case SOL_TOKEN_GREATER_EQUAL:
        case SOL_TOKEN_EQUAL:
        case SOL_TOKEN_EQUAL_EQUAL:
        case SOL_TOKEN_BANG_EQUAL:
        case SOL_TOKEN_PLUS:
        case SOL_TOKEN_MINUS:
        case SOL_TOKEN_STAR:
        case SOL_TOKEN_SLASH:
        case SOL_TOKEN_PERCENT:
        case SOL_TOKEN_PLUS_EQUAL:
        case SOL_TOKEN_MINUS_EQUAL:
        case SOL_TOKEN_STAR_EQUAL:
        case SOL_TOKEN_SLASH_EQUAL:
        case SOL_TOKEN_PERCENT_EQUAL:
        case SOL_TOKEN_AMP_AMP:
        case SOL_TOKEN_PIPE_PIPE:
        case SOL_TOKEN_ARROW:
        case SOL_TOKEN_FAT_ARROW:
        case SOL_TOKEN_DOT_DOT:
            return true;
        default:
            return false;
    }
}

/* Whether a `[` begins a list or map rather than an index: after a word it
   is then set off by a space, as in `return [a, b]` and `for x in [a, b]`. */
static bool sol_format_begins_collection(const SolSyntaxTree *tree, SolToken token) {
    if (token.kind != SOL_TOKEN_LEFT_BRACKET) return false;
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const SolExpr *expression = &tree->expressions[index];
        if (expression->kind == SOL_EXPR_COLLECTION
            && expression->span.start == token.span.start) return true;
    }
    return false;
}

/* Whether a `(` begins the `(key, value)` of a `for` loop or a quantifier,
   which a space sets off from the word before it: `all (k, v) in m`. */
static bool sol_format_begins_iteration_pattern(const SolSyntaxTree *tree, SolToken token) {
    if (token.kind != SOL_TOKEN_LEFT_PAREN) return false;
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const SolExpr *expression = &tree->expressions[index];
        if (expression->kind == SOL_EXPR_ITERATION
            && expression->as.iteration.pattern < tree->pattern_count
            && tree->patterns[expression->as.iteration.pattern].span.start
                == token.span.start) return true;
    }
    return false;
}

static bool sol_format_is_left_delimiter(SolTokenKind kind) {
    return kind == SOL_TOKEN_LEFT_PAREN || kind == SOL_TOKEN_LEFT_BRACKET;
}

static bool sol_format_is_right_delimiter(SolTokenKind kind) {
    return kind == SOL_TOKEN_RIGHT_PAREN || kind == SOL_TOKEN_RIGHT_BRACKET;
}

static bool sol_format_is_unary(
    const SolSyntaxTree *tree,
    SolToken token
) {
    if (token.kind != SOL_TOKEN_MINUS && token.kind != SOL_TOKEN_BANG) return false;
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const SolExpr *expression = &tree->expressions[index];
        if (expression->kind == SOL_EXPR_UNARY
            && expression->span.start == token.span.start
            && expression->as.unary.operator_kind == token.kind) {
            return true;
        }
    }
    /* The `-` of a negative literal pattern, `-1`. */
    for (size_t index = 0; token.kind == SOL_TOKEN_MINUS
        && index < tree->pattern_count; ++index) {
        if (tree->patterns[index].kind == SOL_PATTERN_INTEGER
            && tree->patterns[index].span.start == token.span.start) {
            return true;
        }
    }
    return false;
}

static bool sol_format_needs_space(
    SolTokenKind previous,
    SolTokenKind current,
    SolFormatAngleRole previous_angle,
    SolFormatAngleRole current_angle,
    bool previous_unary,
    bool current_unary
) {
    if (current == SOL_TOKEN_LINE_COMMENT || current == SOL_TOKEN_BLOCK_COMMENT
        || previous == SOL_TOKEN_LINE_COMMENT || previous == SOL_TOKEN_BLOCK_COMMENT) {
        return true;
    }
    if (previous_angle == SOL_FORMAT_ANGLE_COMPARISON
        || current_angle == SOL_FORMAT_ANGLE_COMPARISON) {
        return true;
    }
    if (current_angle == SOL_FORMAT_ANGLE_DELIMITER
        || (previous_angle == SOL_FORMAT_ANGLE_DELIMITER
            && previous == SOL_TOKEN_LESS)) {
        return false;
    }
    if (previous_angle == SOL_FORMAT_ANGLE_DELIMITER
        && previous == SOL_TOKEN_GREATER
        && sol_format_is_word(current)) {
        return true;
    }
    if (current == SOL_TOKEN_COMMA || current == SOL_TOKEN_DOT
        || current == SOL_TOKEN_COLON
        || sol_format_is_right_delimiter(current)) {
        return false;
    }
    if (previous == SOL_TOKEN_DOT || previous == SOL_TOKEN_AT
        || sol_format_is_left_delimiter(previous)) {
        return false;
    }
    if (previous == SOL_TOKEN_COMMA || previous == SOL_TOKEN_COLON
        || (sol_format_is_binary(previous) && !previous_unary)
        || (sol_format_is_binary(current) && !current_unary)) {
        return true;
    }
    if (current_unary && sol_format_is_word(previous)) return true;
    if (previous_unary) return false;
    if (previous == SOL_TOKEN_LEFT_BRACE) {
        return current != SOL_TOKEN_RIGHT_BRACE;
    }
    if (current == SOL_TOKEN_RIGHT_BRACE) {
        return previous != SOL_TOKEN_LEFT_BRACE;
    }
    if (previous == SOL_TOKEN_RIGHT_BRACE && sol_format_is_word(current)) return true;
    if (previous == SOL_TOKEN_RIGHT_BRACE && current == SOL_TOKEN_ELSE) return true;
    if (current == SOL_TOKEN_IF && sol_format_is_right_delimiter(previous)) return true;
    /* `-> () effects`, `f(x) else`: a parenthesis never joins the next word. */
    if (previous == SOL_TOKEN_RIGHT_PAREN && sol_format_is_word(current)) return true;
    /* `return (a, b)`, `if (a) == b`: only a callee or a function type, never
       another keyword, is followed directly by its parenthesis. */
    if (current == SOL_TOKEN_LEFT_PAREN && sol_format_is_keyword(previous)
        && previous != SOL_TOKEN_FUNCTION) return true;
    if (current == SOL_TOKEN_LEFT_BRACE) return true;
    if (sol_format_is_word(previous) && sol_format_is_word(current)) return true;
    return false;
}

static bool sol_format_append_token_text(
    SolFormatWriter *writer,
    const SolSource *source,
    SolToken token
) {
    const char *text = source->text + token.span.start;
    size_t length = token.span.end - token.span.start;
    return sol_format_append_bytes(writer, text, length);
}

static bool sol_format_classify_angles(
    const SolTokens *tokens,
    const SolSyntaxTree *tree,
    SolFormatAngleRole *roles
) {
    for (size_t index = 0; index < tokens->count; ++index) {
        SolTokenKind kind = tokens->items[index].kind;
        if (kind == SOL_TOKEN_LESS || kind == SOL_TOKEN_GREATER) {
            roles[index] = SOL_FORMAT_ANGLE_DELIMITER;
        }
    }

    for (size_t expression_index = 0;
         expression_index < tree->expression_count;
         ++expression_index) {
        const SolExpr *expression = &tree->expressions[expression_index];
        if (expression->kind != SOL_EXPR_BINARY
            || (expression->as.binary.operator_kind != SOL_TOKEN_LESS
                && expression->as.binary.operator_kind != SOL_TOKEN_GREATER)) {
            continue;
        }
        if (expression->as.binary.left >= tree->expression_count
            || expression->as.binary.right >= tree->expression_count) {
            return false;
        }

        size_t left_end = tree->expressions[expression->as.binary.left].span.end;
        size_t right_start = tree->expressions[expression->as.binary.right].span.start;
        bool found = false;
        for (size_t token_index = 0; token_index < tokens->count; ++token_index) {
            SolToken token = tokens->items[token_index];
            if (token.span.start < left_end) continue;
            if (token.span.end > right_start) break;
            if (token.kind == expression->as.binary.operator_kind) {
                roles[token_index] = SOL_FORMAT_ANGLE_COMPARISON;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

/* The index of the last token before index that is neither layout nor a
   comment. */
static size_t sol_format_previous_significant(const SolTokens *tokens, size_t index) {
    while (index != 0 && sol_token_is_trivia(tokens->items[index - 1].kind)) {
        --index;
    }
    return index - 1;
}

/*
 * A list whose closing delimiter is on a later line than its last item ends
 * with a comma directly after that item; any other list has no trailing comma.
 * The parser records the closing delimiter of every list that admits one.
 */
static unsigned char *sol_format_plan_commas(
    const SolSource *source,
    const SolTokens *tokens,
    const SolSyntaxTree *tree
) {
    unsigned char *edits = calloc(tokens->count == 0 ? 1 : tokens->count, sizeof(*edits));
    if (edits == NULL) return NULL;
    for (size_t index = 0; index < tree->list_end_count; ++index) {
        size_t closing = tree->list_ends[index];
        size_t last = sol_format_previous_significant(tokens, closing);
        if (tokens->items[last].kind == SOL_TOKEN_COMMA) {
            edits[last] |= SOL_FORMAT_TRAILING_COMMA;
            last = sol_format_previous_significant(tokens, last);
        }
        size_t end = tokens->items[last].span.end;
        size_t start = tokens->items[closing].span.start;
        if (memchr(source->text + end, '\n', start - end) != NULL) {
            edits[last] |= SOL_FORMAT_COMMA_AFTER;
        }
    }
    return edits;
}

static bool sol_format_render_raw(
    const SolSource *source,
    const SolTokens *tokens,
    const SolSyntaxTree *tree,
    const unsigned char *edits,
    SolFormatted *output
) {
    SolFormatWriter writer = {.output = output};
    SolFormatAngleRole *angle_roles = NULL;
    if (tokens->count != 0) {
        angle_roles = calloc(tokens->count, sizeof(*angle_roles));
        if (angle_roles == NULL) return false;
    }
    if (!sol_format_classify_angles(tokens, tree, angle_roles)) {
        free(angle_roles);
        return false;
    }
    size_t depth = 0;
    size_t continuation_depth = 0;
    size_t pending_newlines = 0;
    bool have_previous = false;
    bool previous_unary = false;
    SolFormatAngleRole previous_angle = SOL_FORMAT_ANGLE_NONE;
    SolTokenKind previous = SOL_TOKEN_EOF;
    /* Inside the braces of `use a.b.{C, D}`, which hug their names. */
    bool in_import_group = false;

    for (size_t index = 0; index < tokens->count; ++index) {
        SolToken token = tokens->items[index];
        if (token.kind == SOL_TOKEN_EOF) break;
        if (token.kind == SOL_TOKEN_WHITESPACE) {
            continue;
        }
        if (token.kind == SOL_TOKEN_NEWLINE) {
            ++pending_newlines;
            continue;
        }
        if (edits[index] & SOL_FORMAT_TRAILING_COMMA) continue;

        bool current_unary = sol_format_is_unary(tree, token);
        SolFormatAngleRole current_angle = angle_roles[index];
        if (pending_newlines != 0) {
            if (!sol_format_break(&writer, pending_newlines)) goto failure;
        } else if (have_previous && !sol_format_at_line_start(output)
            && !(in_import_group
                && (previous == SOL_TOKEN_LEFT_BRACE || token.kind == SOL_TOKEN_RIGHT_BRACE))
            && (sol_format_needs_space(
                previous,
                token.kind,
                previous_angle,
                current_angle,
                previous_unary,
                current_unary
            ) || (sol_format_is_word(previous)
                && (sol_format_begins_collection(tree, token)
                    || sol_format_begins_iteration_pattern(tree, token))))) {
            if (!sol_format_append_byte(&writer, ' ')) goto failure;
        }

        if (sol_format_at_line_start(output)) {
            size_t token_depth = depth + continuation_depth;
            if (token.kind == SOL_TOKEN_RIGHT_BRACE && token_depth != 0) --token_depth;
            if ((token.kind == SOL_TOKEN_RIGHT_PAREN
                    || token.kind == SOL_TOKEN_RIGHT_BRACKET)
                && token_depth != 0) {
                --token_depth;
            }
            if (!sol_format_indent(&writer, token_depth)) goto failure;
        }
        if (!sol_format_append_token_text(&writer, source, token)) goto failure;

        if (token.kind == SOL_TOKEN_LEFT_BRACE && previous == SOL_TOKEN_DOT) {
            in_import_group = true;
        } else if (token.kind == SOL_TOKEN_RIGHT_BRACE) {
            in_import_group = false;
        }
        if (token.kind == SOL_TOKEN_LEFT_BRACE) {
            ++depth;
        } else if (token.kind == SOL_TOKEN_RIGHT_BRACE && depth != 0) {
            --depth;
        } else if (token.kind == SOL_TOKEN_LEFT_PAREN
            || token.kind == SOL_TOKEN_LEFT_BRACKET) {
            ++continuation_depth;
        } else if ((token.kind == SOL_TOKEN_RIGHT_PAREN
                || token.kind == SOL_TOKEN_RIGHT_BRACKET)
            && continuation_depth != 0) {
            --continuation_depth;
        }
        previous = token.kind;
        previous_angle = current_angle;
        previous_unary = current_unary;
        if (edits[index] & SOL_FORMAT_COMMA_AFTER) {
            if (!sol_format_append_byte(&writer, ',')) goto failure;
            previous = SOL_TOKEN_COMMA;
            previous_angle = SOL_FORMAT_ANGLE_NONE;
            previous_unary = false;
        }
        have_previous = true;
        pending_newlines = 0;
    }

    if (!sol_format_append_byte(&writer, '\n')) goto failure;
    free(angle_roles);
    return !writer.allocation_failed;

failure:
    free(angle_roles);
    return false;
}

/* Whether two token sequences are equal apart from layout and the trailing
   commas of lists. */
static bool sol_format_tokens_equal(
    const SolSource *left_source,
    const SolTokens *left,
    const unsigned char *left_edits,
    const SolSource *right_source,
    const SolTokens *right,
    const unsigned char *right_edits
) {
    size_t left_index = 0;
    size_t right_index = 0;
    for (;;) {
        while (left_index < left->count
            && (left->items[left_index].kind == SOL_TOKEN_WHITESPACE
                || left->items[left_index].kind == SOL_TOKEN_NEWLINE
                || (left_edits[left_index] & SOL_FORMAT_TRAILING_COMMA))) {
            ++left_index;
        }
        while (right_index < right->count
            && (right->items[right_index].kind == SOL_TOKEN_WHITESPACE
                || right->items[right_index].kind == SOL_TOKEN_NEWLINE
                || (right_edits[right_index] & SOL_FORMAT_TRAILING_COMMA))) {
            ++right_index;
        }
        if (left_index == left->count || right_index == right->count) {
            return left_index == left->count && right_index == right->count;
        }

        SolToken left_token = left->items[left_index++];
        SolToken right_token = right->items[right_index++];
        size_t left_length = left_token.span.end - left_token.span.start;
        size_t right_length = right_token.span.end - right_token.span.start;
        if (left_token.kind != right_token.kind || left_length != right_length
            || memcmp(
                left_source->text + left_token.span.start,
                right_source->text + right_token.span.start,
                left_length
            ) != 0) {
            return false;
        }
        if (left_token.kind == SOL_TOKEN_EOF) return true;
    }
}

/* Whether the names at left and right are in byte order. */
static bool sol_format_names_ordered(const char *text, SolSpan left, SolSpan right) {
    size_t left_length = left.end - left.start;
    size_t right_length = right.end - right.start;
    int order = memcmp(text + left.start, text + right.start,
        left_length < right_length ? left_length : right_length);
    return order < 0 || (order == 0 && left_length <= right_length);
}

/*
 * The text with the names of every import group, `use a.b.{C, D}`, in byte
 * order. Each name takes the place of the one it replaces, so line breaks and
 * commas stay where the author put them. A group with a comment in it is left
 * as written. Returns NULL when out of memory.
 */
static char *sol_format_sort_imports(
    const SolSource *source,
    const SolTokens *tokens,
    const SolSyntaxTree *tree
) {
    SolFormatted sorted;
    sol_formatted_init(&sorted);
    SolFormatWriter writer = {.output = &sorted};
    SolSpan *names = calloc(tree->import_count == 0 ? 1 : tree->import_count, sizeof(*names));
    if (names == NULL) return NULL;
    size_t cursor = 0;
    for (size_t first = 0; first < tree->import_count;) {
        SolSpan group = tree->imports[first].group;
        size_t end = first + 1;
        while (group.end != group.start && end < tree->import_count
            && tree->imports[end].group.start == group.start) ++end;
        bool commented = false;
        for (size_t index = 0; end - first > 1 && index < tokens->count; ++index) {
            SolToken token = tokens->items[index];
            if (token.span.start >= group.start && token.span.end <= group.end
                && (token.kind == SOL_TOKEN_LINE_COMMENT
                    || token.kind == SOL_TOKEN_BLOCK_COMMENT)) commented = true;
        }
        for (size_t index = first; index < end; ++index) {
            SolSpan name = tree->imports[index].name;
            size_t place = index - first;
            while (!commented && place != 0
                && !sol_format_names_ordered(source->text, names[place - 1], name)) {
                names[place] = names[place - 1];
                --place;
            }
            names[place] = name;
        }
        for (size_t index = first; index < end; ++index) {
            SolSpan slot = tree->imports[index].name;
            SolSpan name = names[index - first];
            sol_format_append_bytes(&writer, source->text + cursor, slot.start - cursor);
            sol_format_append_bytes(&writer, source->text + name.start, name.end - name.start);
            cursor = slot.end;
        }
        first = end;
    }
    sol_format_append_bytes(&writer, source->text + cursor, source->length - cursor);
    free(names);
    if (writer.allocation_failed) {
        sol_formatted_free(&sorted);
        return NULL;
    }
    return sorted.text;
}

static bool sol_format_add_error(
    SolDiagnostics *diagnostics,
    const char *code,
    const char *message
) {
    return sol_diagnostics_add(
        diagnostics,
        code,
        SOL_SEVERITY_ERROR,
        (SolSpan){0},
        "%s",
        message
    );
}

static void sol_format_report_oom(SolDiagnostics *diagnostics) {
    sol_format_add_error(
        diagnostics,
        "SOL-INTERNAL-001",
        "out of memory while formatting source"
    );
}

void sol_formatted_init(SolFormatted *formatted) {
    memset(formatted, 0, sizeof(*formatted));
}

void sol_formatted_free(SolFormatted *formatted) {
    free(formatted->text);
    memset(formatted, 0, sizeof(*formatted));
}

bool sol_format_source(
    const SolSource *source,
    SolFormatted *formatted,
    SolDiagnostics *diagnostics
) {
    SolTokens original_tokens;
    SolSyntaxTree original_tree;
    SolFormatted first;
    SolSource first_source;
    SolSource sorted_source;
    bool sorted_source_initialized = false;
    char *sorted = NULL;
    SolTokens first_tokens;
    SolSyntaxTree first_tree;
    SolDiagnostics validation_diagnostics;
    SolFormatted second;
    unsigned char *original_edits = NULL;
    unsigned char *first_edits = NULL;
    bool first_source_initialized = false;
    bool success = false;

    sol_tokens_init(&original_tokens);
    sol_syntax_tree_init(&original_tree);
    sol_formatted_init(&first);
    memset(&first_source, 0, sizeof(first_source));
    sol_tokens_init(&first_tokens);
    sol_syntax_tree_init(&first_tree);
    sol_diagnostics_init(&validation_diagnostics);
    sol_formatted_init(&second);

    if (memchr(source->text, '\0', source->length) != NULL) {
        sol_format_add_error(
            diagnostics,
            "SOL-FMT-002",
            "formatter input contains an embedded NUL byte"
        );
        goto cleanup;
    }

    if (!sol_lex(source, &original_tokens, diagnostics)) {
        if (!sol_diagnostics_has_errors(diagnostics)) sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (sol_diagnostics_has_errors(diagnostics)) goto cleanup;
    if (!sol_parse(source, &original_tokens, &original_tree, diagnostics)) goto cleanup;
    if (sol_diagnostics_has_errors(diagnostics)) goto cleanup;

    /* Formatting starts from the text with its import groups sorted. */
    sorted = sol_format_sort_imports(source, &original_tokens, &original_tree);
    if (sorted == NULL) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (strcmp(sorted, source->text) != 0) {
        bool loaded = sol_source_from_text(&sorted_source, source->path, sorted);
        free(sorted);
        if (!loaded) {
            sol_format_report_oom(diagnostics);
            goto cleanup;
        }
        sorted_source_initialized = true;
        source = &sorted_source;
        sol_tokens_free(&original_tokens);
        sol_syntax_tree_free(&original_tree);
        sol_tokens_init(&original_tokens);
        sol_syntax_tree_init(&original_tree);
        if (!sol_lex(source, &original_tokens, &validation_diagnostics)
            || !sol_parse(source, &original_tokens, &original_tree, &validation_diagnostics)
            || validation_diagnostics.allocation_failed) {
            sol_format_report_oom(diagnostics);
            goto cleanup;
        }
        if (sol_diagnostics_has_errors(&validation_diagnostics)) {
            sol_format_add_error(diagnostics, "SOL-FMT-001",
                "formatter produced source that does not parse");
            goto cleanup;
        }
    } else {
        free(sorted);
    }

    original_edits = sol_format_plan_commas(source, &original_tokens, &original_tree);
    if (original_edits == NULL
        || !sol_format_render_raw(
            source,
            &original_tokens,
            &original_tree,
            original_edits,
            &first
        )) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (!sol_source_from_text(&first_source, source->path, first.text)) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    first_source_initialized = true;
    if (!sol_lex(&first_source, &first_tokens, &validation_diagnostics)
        || validation_diagnostics.allocation_failed) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (sol_diagnostics_has_errors(&validation_diagnostics)) {
        sol_format_add_error(
            diagnostics,
            "SOL-FMT-001",
            "formatter produced source that does not lex"
        );
        goto cleanup;
    }
    if (!sol_parse(
        &first_source,
        &first_tokens,
        &first_tree,
        &validation_diagnostics
    )) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (sol_diagnostics_has_errors(&validation_diagnostics)) {
        sol_format_add_error(
            diagnostics,
            "SOL-FMT-001",
            "formatter produced source that does not parse"
        );
        goto cleanup;
    }
    first_edits = sol_format_plan_commas(&first_source, &first_tokens, &first_tree);
    if (first_edits == NULL) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (!sol_format_tokens_equal(
        source,
        &original_tokens,
        original_edits,
        &first_source,
        &first_tokens,
        first_edits
    )) {
        sol_format_add_error(
            diagnostics,
            "SOL-FMT-001",
            "formatter did not preserve the source token sequence"
        );
        goto cleanup;
    }
    if (!sol_format_render_raw(
        &first_source,
        &first_tokens,
        &first_tree,
        first_edits,
        &second
    )) {
        sol_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (first.length != second.length
        || memcmp(first.text, second.text, first.length) != 0) {
        sol_format_add_error(
            diagnostics,
            "SOL-FMT-001",
            "formatter output is not idempotent"
        );
        goto cleanup;
    }

    free(formatted->text);
    *formatted = first;
    sol_formatted_init(&first);
    success = true;

cleanup:
    sol_tokens_free(&original_tokens);
    sol_syntax_tree_free(&original_tree);
    sol_formatted_free(&first);
    if (first_source_initialized) sol_source_free(&first_source);
    if (sorted_source_initialized) sol_source_free(&sorted_source);
    sol_tokens_free(&first_tokens);
    sol_syntax_tree_free(&first_tree);
    sol_diagnostics_free(&validation_diagnostics);
    sol_formatted_free(&second);
    free(original_edits);
    free(first_edits);
    return success && !diagnostics->allocation_failed;
}
