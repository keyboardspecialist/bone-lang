#include "bone/formatter.h"

#include "bone/lexer.h"
#include "bone/parser.h"
#include "bone/token.h"

#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    BoneFormatted *output;
    bool allocation_failed;
} BoneFormatWriter;

/* Trailing-comma edits, per token: an existing trailing comma of a list is
   dropped, and a multi-line list gets its comma directly after its last item. */
enum {
    BONE_FORMAT_TRAILING_COMMA = 1,
    BONE_FORMAT_COMMA_AFTER = 2,
};

typedef enum {
    BONE_FORMAT_ANGLE_NONE,
    BONE_FORMAT_ANGLE_DELIMITER,
    BONE_FORMAT_ANGLE_COMPARISON,
} BoneFormatAngleRole;

static bool bone_format_reserve(BoneFormatWriter *writer, size_t additional) {
    BoneFormatted *output = writer->output;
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

static bool bone_format_append_bytes(BoneFormatWriter *writer, const char *text, size_t length) {
    if (!bone_format_reserve(writer, length)) return false;
    memcpy(writer->output->text + writer->output->length, text, length);
    writer->output->length += length;
    writer->output->text[writer->output->length] = '\0';
    return true;
}

static bool bone_format_append_byte(BoneFormatWriter *writer, char byte) {
    return bone_format_append_bytes(writer, &byte, 1);
}

static bool bone_format_at_line_start(const BoneFormatted *output) {
    return output->length == 0 || output->text[output->length - 1] == '\n';
}

static bool bone_format_indent(BoneFormatWriter *writer, size_t depth) {
    static const char spaces[] = "                                ";
    if (depth > SIZE_MAX / 4) {
        writer->allocation_failed = true;
        return false;
    }
    size_t remaining = depth * 4;
    while (remaining != 0) {
        size_t count = remaining < sizeof(spaces) - 1 ? remaining : sizeof(spaces) - 1;
        if (!bone_format_append_bytes(writer, spaces, count)) return false;
        remaining -= count;
    }
    return true;
}

static bool bone_format_break(BoneFormatWriter *writer, size_t count) {
    size_t wanted = count > 2 ? 2 : count;
    size_t present = 0;
    size_t cursor = writer->output->length;
    while (cursor != 0 && writer->output->text[cursor - 1] == '\n') {
        --cursor;
        ++present;
    }
    while (present < wanted) {
        if (!bone_format_append_byte(writer, '\n')) return false;
        ++present;
    }
    return true;
}

static bool bone_format_is_word(BoneTokenKind kind) {
    return (kind >= BONE_TOKEN_IDENTIFIER && kind <= BONE_TOKEN_WHEN);
}

static bool bone_format_is_keyword(BoneTokenKind kind) {
    return kind > BONE_TOKEN_CHARACTER && kind <= BONE_TOKEN_WHEN;
}

static bool bone_format_is_binary(BoneTokenKind kind) {
    switch (kind) {
        case BONE_TOKEN_LESS_EQUAL:
        case BONE_TOKEN_GREATER_EQUAL:
        case BONE_TOKEN_EQUAL:
        case BONE_TOKEN_EQUAL_EQUAL:
        case BONE_TOKEN_BANG_EQUAL:
        case BONE_TOKEN_PLUS:
        case BONE_TOKEN_MINUS:
        case BONE_TOKEN_STAR:
        case BONE_TOKEN_SLASH:
        case BONE_TOKEN_PERCENT:
        case BONE_TOKEN_PLUS_EQUAL:
        case BONE_TOKEN_MINUS_EQUAL:
        case BONE_TOKEN_STAR_EQUAL:
        case BONE_TOKEN_SLASH_EQUAL:
        case BONE_TOKEN_PERCENT_EQUAL:
        case BONE_TOKEN_AMP_AMP:
        case BONE_TOKEN_PIPE_PIPE:
        case BONE_TOKEN_ARROW:
        case BONE_TOKEN_FAT_ARROW:
        case BONE_TOKEN_DOT_DOT:
        case BONE_TOKEN_DOT_DOT_EQUAL:
        case BONE_TOKEN_PIPE:
            return true;
        default:
            return false;
    }
}

/* What syntax begins at a source offset, for the spacing decisions below
   that depend on more than the tokens. */
enum {
    /* A list or map, rather than an index: after a word it is set off by a
       space, as in `return [a, b]` and `for x in [a, b]`. */
    BONE_FORMAT_BEGINS_COLLECTION = 1,
    BONE_FORMAT_BEGINS_NEGATION = 2,
    BONE_FORMAT_BEGINS_NOT = 4,
    /* An integer pattern, whose `-` is unary: `-1`. */
    BONE_FORMAT_BEGINS_INTEGER_PATTERN = 8,
    /* The pattern of a `for` or quantifier header, set off from the word
       before it as in `for (k, v) in m` and `all (k, v) in m`. */
    BONE_FORMAT_BEGINS_HEADER_PATTERN = 16,
    /* The source of a `for` or quantifier header, set off from `in` as in
       `for x in (xs)`: `in` is an identifier there, not a callee. */
    BONE_FORMAT_BEGINS_HEADER_SOURCE = 32,
};

/* Indexed by source offset; see the BONE_FORMAT_BEGINS_ flags. */
/* Where an expression's own first token is: a parenthesized expression's
   span takes in its parentheses, so the `(` tokens at the start of the span,
   and anything that is not code between them, are skipped. */
static size_t bone_format_own_start(const BoneTokens *tokens, size_t start) {
    size_t first = 0;
    size_t past = tokens->count;
    while (first < past) {
        size_t middle = first + (past - first) / 2;
        if (tokens->items[middle].span.start < start) first = middle + 1;
        else past = middle;
    }
    for (size_t index = first; index < tokens->count; ++index) {
        BoneTokenKind kind = tokens->items[index].kind;
        if (kind == BONE_TOKEN_LEFT_PAREN || kind == BONE_TOKEN_WHITESPACE
            || kind == BONE_TOKEN_NEWLINE || kind == BONE_TOKEN_LINE_COMMENT || kind == BONE_TOKEN_BLOCK_COMMENT) {
            continue;
        }
        return tokens->items[index].span.start;
    }
    return start;
}

static unsigned char *bone_format_beginnings(
    const BoneSource *source, const BoneTokens *tokens, const BoneSyntaxTree *tree
) {
    unsigned char *beginnings = calloc(source->length + 1, 1);
    if (beginnings == NULL) return NULL;
    for (size_t index = 0; index < tree->expression_count; ++index) {
        const BoneExpr *expression = &tree->expressions[index];
        size_t start = expression->span.start;
        if ((expression->kind == BONE_EXPR_COLLECTION || expression->kind == BONE_EXPR_UNARY)
            && start < source->length && source->text[start] == '(') {
            start = bone_format_own_start(tokens, start);
        }
        if (expression->kind == BONE_EXPR_COLLECTION && start <= source->length) {
            beginnings[start] |= BONE_FORMAT_BEGINS_COLLECTION;
        } else if (expression->kind == BONE_EXPR_UNARY && start <= source->length) {
            if (expression->as.unary.operator_kind == BONE_TOKEN_MINUS) {
                beginnings[start] |= BONE_FORMAT_BEGINS_NEGATION;
            } else if (expression->as.unary.operator_kind == BONE_TOKEN_BANG) {
                beginnings[start] |= BONE_FORMAT_BEGINS_NOT;
            }
        } else if (expression->kind == BONE_EXPR_ITERATION
            && expression->as.iteration.pattern < tree->pattern_count) {
            size_t pattern_start = tree->patterns[expression->as.iteration.pattern].span.start;
            if (pattern_start <= source->length) {
                beginnings[pattern_start] |= BONE_FORMAT_BEGINS_HEADER_PATTERN;
            }
            if (expression->as.iteration.source < tree->expression_count) {
                size_t source_start = tree->expressions[expression->as.iteration.source].span.start;
                if (source_start <= source->length) {
                    beginnings[source_start] |= BONE_FORMAT_BEGINS_HEADER_SOURCE;
                }
            }
        }
    }
    for (size_t index = 0; index < tree->pattern_count; ++index) {
        size_t start = tree->patterns[index].span.start;
        if (tree->patterns[index].kind == BONE_PATTERN_INTEGER && start <= source->length) {
            beginnings[start] |= BONE_FORMAT_BEGINS_INTEGER_PATTERN;
        }
    }
    return beginnings;
}

static bool bone_format_begins(
    const unsigned char *beginnings, BoneToken token, unsigned char flags
) {
    return (beginnings[token.span.start] & flags) != 0;
}

static bool bone_format_is_left_delimiter(BoneTokenKind kind) {
    return kind == BONE_TOKEN_LEFT_PAREN || kind == BONE_TOKEN_LEFT_BRACKET;
}

static bool bone_format_is_right_delimiter(BoneTokenKind kind) {
    return kind == BONE_TOKEN_RIGHT_PAREN || kind == BONE_TOKEN_RIGHT_BRACKET;
}

static bool bone_format_is_unary(const unsigned char *beginnings, BoneToken token) {
    if (token.kind == BONE_TOKEN_MINUS) {
        return bone_format_begins(beginnings, token,
            BONE_FORMAT_BEGINS_NEGATION | BONE_FORMAT_BEGINS_INTEGER_PATTERN);
    }
    return token.kind == BONE_TOKEN_BANG
        && bone_format_begins(beginnings, token, BONE_FORMAT_BEGINS_NOT);
}

/* Whether token is a binary operator: what a line that continues an
   expression begins or ends with. */
static bool bone_format_is_operator(
    BoneToken token, BoneFormatAngleRole angle, bool unary
) {
    if (angle == BONE_FORMAT_ANGLE_COMPARISON) return true;
    if (token.kind == BONE_TOKEN_IS) return true;
    return bone_format_is_binary(token.kind) && !unary;
}

static bool bone_format_needs_space(
    BoneTokenKind previous,
    BoneTokenKind current,
    BoneFormatAngleRole previous_angle,
    BoneFormatAngleRole current_angle,
    bool previous_unary,
    bool current_unary
) {
    if (current == BONE_TOKEN_LINE_COMMENT || current == BONE_TOKEN_BLOCK_COMMENT
        || previous == BONE_TOKEN_LINE_COMMENT || previous == BONE_TOKEN_BLOCK_COMMENT) {
        return true;
    }
    if (previous_angle == BONE_FORMAT_ANGLE_COMPARISON
        || current_angle == BONE_FORMAT_ANGLE_COMPARISON) {
        return true;
    }
    if (current_angle == BONE_FORMAT_ANGLE_DELIMITER
        || (previous_angle == BONE_FORMAT_ANGLE_DELIMITER
            && previous == BONE_TOKEN_LESS)) {
        return false;
    }
    if (previous_angle == BONE_FORMAT_ANGLE_DELIMITER
        && previous == BONE_TOKEN_GREATER
        && bone_format_is_word(current)) {
        return true;
    }
    if (current == BONE_TOKEN_COMMA || current == BONE_TOKEN_DOT
        || current == BONE_TOKEN_COLON
        || bone_format_is_right_delimiter(current)) {
        return false;
    }
    if (previous == BONE_TOKEN_DOT || previous == BONE_TOKEN_AT
        || bone_format_is_left_delimiter(previous)) {
        return false;
    }
    if (previous == BONE_TOKEN_COMMA || previous == BONE_TOKEN_COLON
        || (bone_format_is_binary(previous) && !previous_unary)
        || (bone_format_is_binary(current) && !current_unary)) {
        return true;
    }
    if (current_unary && bone_format_is_word(previous)) return true;
    if (previous_unary) return false;
    if (previous == BONE_TOKEN_LEFT_BRACE) {
        return current != BONE_TOKEN_RIGHT_BRACE;
    }
    if (current == BONE_TOKEN_RIGHT_BRACE) {
        return previous != BONE_TOKEN_LEFT_BRACE;
    }
    if (previous == BONE_TOKEN_RIGHT_BRACE && bone_format_is_word(current)) return true;
    if (previous == BONE_TOKEN_RIGHT_BRACE && current == BONE_TOKEN_ELSE) return true;
    if (current == BONE_TOKEN_IF && bone_format_is_right_delimiter(previous)) return true;
    /* `-> () effects`, `f(x) else`, `xs[0] is 1`: a closing parenthesis or
       bracket never joins the next word. */
    if (bone_format_is_right_delimiter(previous) && bone_format_is_word(current)) return true;
    /* `return (a, b)`, `if (a) == b`: only a callee, a function type or
       `panic`, whose message reads as an argument, is followed directly by its
       parenthesis. */
    if (current == BONE_TOKEN_LEFT_PAREN && bone_format_is_keyword(previous)
        && previous != BONE_TOKEN_FUNCTION && previous != BONE_TOKEN_PANIC) return true;
    if (current == BONE_TOKEN_LEFT_BRACE) return true;
    if (bone_format_is_word(previous) && bone_format_is_word(current)) return true;
    return false;
}

static bool bone_format_append_token_text(
    BoneFormatWriter *writer,
    const BoneSource *source,
    BoneToken token
) {
    const char *text = source->text + token.span.start;
    size_t length = token.span.end - token.span.start;
    return bone_format_append_bytes(writer, text, length);
}

static bool bone_format_classify_angles(
    const BoneTokens *tokens,
    const BoneSyntaxTree *tree,
    BoneFormatAngleRole *roles
) {
    for (size_t index = 0; index < tokens->count; ++index) {
        BoneTokenKind kind = tokens->items[index].kind;
        if (kind == BONE_TOKEN_LESS || kind == BONE_TOKEN_GREATER) {
            roles[index] = BONE_FORMAT_ANGLE_DELIMITER;
        }
    }

    for (size_t expression_index = 0;
         expression_index < tree->expression_count;
         ++expression_index) {
        const BoneExpr *expression = &tree->expressions[expression_index];
        if (expression->kind != BONE_EXPR_BINARY
            || (expression->as.binary.operator_kind != BONE_TOKEN_LESS
                && expression->as.binary.operator_kind != BONE_TOKEN_GREATER)) {
            continue;
        }
        if (expression->as.binary.left >= tree->expression_count
            || expression->as.binary.right >= tree->expression_count) {
            return false;
        }

        size_t left_end = tree->expressions[expression->as.binary.left].span.end;
        size_t right_start = tree->expressions[expression->as.binary.right].span.start;
        bool found = false;
        /* The first token at or after left_end; tokens are in source order. */
        size_t first = 0;
        size_t past = tokens->count;
        while (first < past) {
            size_t middle = first + (past - first) / 2;
            if (tokens->items[middle].span.start < left_end) first = middle + 1;
            else past = middle;
        }
        for (size_t token_index = first; token_index < tokens->count; ++token_index) {
            BoneToken token = tokens->items[token_index];
            if (token.span.end > right_start) break;
            if (token.kind == expression->as.binary.operator_kind) {
                roles[token_index] = BONE_FORMAT_ANGLE_COMPARISON;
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
static size_t bone_format_previous_significant(const BoneTokens *tokens, size_t index) {
    while (index != 0 && bone_token_is_trivia(tokens->items[index - 1].kind)) {
        --index;
    }
    return index - 1;
}

/*
 * A list whose closing delimiter is on a later line than its last item ends
 * with a comma directly after that item; any other list has no trailing comma.
 * The parser records the closing delimiter of every list that admits one.
 */
static unsigned char *bone_format_plan_commas(
    const BoneSource *source,
    const BoneTokens *tokens,
    const BoneSyntaxTree *tree
) {
    unsigned char *edits = calloc(tokens->count == 0 ? 1 : tokens->count, sizeof(*edits));
    if (edits == NULL) return NULL;
    for (size_t index = 0; index < tree->list_end_count; ++index) {
        size_t closing = tree->list_ends[index];
        size_t last = bone_format_previous_significant(tokens, closing);
        if (tokens->items[last].kind == BONE_TOKEN_COMMA) {
            edits[last] |= BONE_FORMAT_TRAILING_COMMA;
            last = bone_format_previous_significant(tokens, last);
        }
        size_t end = tokens->items[last].span.end;
        size_t start = tokens->items[closing].span.start;
        if (memchr(source->text + end, '\n', start - end) != NULL) {
            edits[last] |= BONE_FORMAT_COMMA_AFTER;
        }
    }
    return edits;
}

static bool bone_format_render_raw(
    const BoneSource *source,
    const BoneTokens *tokens,
    const BoneSyntaxTree *tree,
    const unsigned char *edits,
    BoneFormatted *output
) {
    BoneFormatWriter writer = {.output = output};
    BoneFormatAngleRole *angle_roles = NULL;
    if (tokens->count != 0) {
        angle_roles = calloc(tokens->count, sizeof(*angle_roles));
        if (angle_roles == NULL) return false;
    }
    unsigned char *beginnings = bone_format_beginnings(source, tokens, tree);
    if (beginnings == NULL || !bone_format_classify_angles(tokens, tree, angle_roles)) {
        free(beginnings);
        free(angle_roles);
        return false;
    }
    /* The brackets open, each with the output line it was opened on,
       whether that line continues an expression, and whether the bracket's
       contents begin on that line. A line is indented once for each earlier
       line that opened a bracket still open, and once more for each of those
       lines that is a continuation, so `f(function(x: Int64) -> Int64 {`
       indents what follows it once. A line that continues an expression, by
       beginning with a binary operator or following a line that ends with
       one, is indented once more itself, unless the innermost bracket open
       has contents on its first line, as in `f(a + b` above `+ c)`: there
       the bracket's indentation already sets the line off. A line that
       begins by closing a bracket is indented as the line that opened it, and
       the brackets it opens count as opened on that line, so the arm after
       `} else {` is indented as the arm after `h(if c {` is. */
    struct { size_t line; bool continues; bool hanging; } *open = tokens->count == 0 ? NULL
        : malloc(tokens->count * sizeof(*open));
    if (tokens->count != 0 && open == NULL) {
        free(beginnings);
        free(angle_roles);
        return false;
    }
    size_t open_count = 0;
    size_t line = 0;
    /* The line that brackets opened on the current line count as opened on. */
    size_t line_group = 0;
    bool line_continues = false;
    size_t pending_newlines = 0;
    /* Whether the last token that is not a comment is a binary operator, so
       that the next line continues its expression. */
    bool previous_operator = false;
    bool have_previous = false;
    bool previous_unary = false;
    BoneFormatAngleRole previous_angle = BONE_FORMAT_ANGLE_NONE;
    BoneTokenKind previous = BONE_TOKEN_EOF;
    /* Inside the braces of `use a.b.{C, D}`, which hug their names. */
    bool in_import_group = false;

    for (size_t index = 0; index < tokens->count; ++index) {
        BoneToken token = tokens->items[index];
        if (token.kind == BONE_TOKEN_EOF) break;
        if (token.kind == BONE_TOKEN_WHITESPACE) {
            continue;
        }
        if (token.kind == BONE_TOKEN_NEWLINE) {
            ++pending_newlines;
            continue;
        }
        if (edits[index] & BONE_FORMAT_TRAILING_COMMA) continue;

        bool current_unary = bone_format_is_unary(beginnings, token);
        BoneFormatAngleRole current_angle = angle_roles[index];
        if (pending_newlines != 0) {
            if (!bone_format_break(&writer, pending_newlines)) goto failure;
            line_group = ++line;
        } else if (have_previous && !bone_format_at_line_start(output)
            && !(in_import_group
                && (previous == BONE_TOKEN_LEFT_BRACE || token.kind == BONE_TOKEN_RIGHT_BRACE))
            && (bone_format_needs_space(
                previous,
                token.kind,
                previous_angle,
                current_angle,
                previous_unary,
                current_unary
            ) || (bone_format_is_word(previous) && token.kind == BONE_TOKEN_LEFT_BRACKET
                && bone_format_begins(beginnings, token, BONE_FORMAT_BEGINS_COLLECTION))
            || (bone_format_is_word(previous) && token.kind == BONE_TOKEN_LEFT_PAREN
                && bone_format_begins(beginnings, token,
                    BONE_FORMAT_BEGINS_HEADER_PATTERN | BONE_FORMAT_BEGINS_HEADER_SOURCE)))) {
            if (!bone_format_append_byte(&writer, ' ')) goto failure;
        }

        bool closer = token.kind == BONE_TOKEN_RIGHT_BRACE
            || token.kind == BONE_TOKEN_RIGHT_PAREN || token.kind == BONE_TOKEN_RIGHT_BRACKET;
        bool operator = bone_format_is_operator(token, current_angle, current_unary);
        if (bone_format_at_line_start(output)) {
            /* A closing bracket goes back to the line that opened it. */
            size_t limit = open_count;
            size_t token_depth = 0;
            line_continues = !closer && (operator || previous_operator)
                && !(open_count != 0 && open[open_count - 1].hanging);
            if (line_continues) ++token_depth;
            if (closer && limit != 0) {
                size_t opened = open[--limit].line;
                line_group = opened;
                if (open[limit].continues) ++token_depth;
                while (limit != 0 && open[limit - 1].line == opened) --limit;
            }
            for (size_t entry = 0; entry < limit; ++entry) {
                if (entry == 0 || open[entry].line != open[entry - 1].line) {
                    token_depth += open[entry].continues ? 2 : 1;
                }
            }
            if (!bone_format_indent(&writer, token_depth)) goto failure;
        }
        if (!bone_format_append_token_text(&writer, source, token)) goto failure;

        if (token.kind == BONE_TOKEN_LEFT_BRACE && previous == BONE_TOKEN_DOT) {
            in_import_group = true;
        } else if (token.kind == BONE_TOKEN_RIGHT_BRACE) {
            in_import_group = false;
        }
        bool comment = token.kind == BONE_TOKEN_LINE_COMMENT
            || token.kind == BONE_TOKEN_BLOCK_COMMENT;
        if (!comment && open_count != 0 && open[open_count - 1].line == line_group) {
            open[open_count - 1].hanging = true;
        }
        if (token.kind == BONE_TOKEN_LEFT_BRACE || token.kind == BONE_TOKEN_LEFT_PAREN
            || token.kind == BONE_TOKEN_LEFT_BRACKET) {
            open[open_count].line = line_group;
            open[open_count].hanging = false;
            open[open_count++].continues = line_continues;
        } else if (closer && open_count != 0) {
            --open_count;
        }
        if (!comment) previous_operator = operator;
        previous = token.kind;
        previous_angle = current_angle;
        previous_unary = current_unary;
        if (edits[index] & BONE_FORMAT_COMMA_AFTER) {
            if (!bone_format_append_byte(&writer, ',')) goto failure;
            previous = BONE_TOKEN_COMMA;
            previous_operator = false;
            previous_angle = BONE_FORMAT_ANGLE_NONE;
            previous_unary = false;
        }
        have_previous = true;
        pending_newlines = 0;
    }

    if (!bone_format_append_byte(&writer, '\n')) goto failure;
    free(open);
    free(beginnings);
    free(angle_roles);
    return !writer.allocation_failed;

failure:
    free(open);
    free(beginnings);
    free(angle_roles);
    return false;
}

/* Whether two token sequences are equal apart from layout and the trailing
   commas of lists. */
static bool bone_format_tokens_equal(
    const BoneSource *left_source,
    const BoneTokens *left,
    const unsigned char *left_edits,
    const BoneSource *right_source,
    const BoneTokens *right,
    const unsigned char *right_edits
) {
    size_t left_index = 0;
    size_t right_index = 0;
    for (;;) {
        while (left_index < left->count
            && (left->items[left_index].kind == BONE_TOKEN_WHITESPACE
                || left->items[left_index].kind == BONE_TOKEN_NEWLINE
                || (left_edits[left_index] & BONE_FORMAT_TRAILING_COMMA))) {
            ++left_index;
        }
        while (right_index < right->count
            && (right->items[right_index].kind == BONE_TOKEN_WHITESPACE
                || right->items[right_index].kind == BONE_TOKEN_NEWLINE
                || (right_edits[right_index] & BONE_FORMAT_TRAILING_COMMA))) {
            ++right_index;
        }
        if (left_index == left->count || right_index == right->count) {
            return left_index == left->count && right_index == right->count;
        }

        BoneToken left_token = left->items[left_index++];
        BoneToken right_token = right->items[right_index++];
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
        if (left_token.kind == BONE_TOKEN_EOF) return true;
    }
}

/* Whether the names at left and right are in byte order. */
static bool bone_format_names_ordered(const char *text, BoneSpan left, BoneSpan right) {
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
static char *bone_format_sort_imports(
    const BoneSource *source,
    const BoneTokens *tokens,
    const BoneSyntaxTree *tree
) {
    BoneFormatted sorted;
    bone_formatted_init(&sorted);
    BoneFormatWriter writer = {.output = &sorted};
    BoneSpan *names = calloc(tree->import_count == 0 ? 1 : tree->import_count, sizeof(*names));
    if (names == NULL) return NULL;
    size_t cursor = 0;
    for (size_t first = 0; first < tree->import_count;) {
        BoneSpan group = tree->imports[first].group;
        size_t end = first + 1;
        while (group.end != group.start && end < tree->import_count
            && tree->imports[end].group.start == group.start) ++end;
        bool commented = false;
        for (size_t index = 0; end - first > 1 && index < tokens->count; ++index) {
            BoneToken token = tokens->items[index];
            if (token.span.start >= group.start && token.span.end <= group.end
                && (token.kind == BONE_TOKEN_LINE_COMMENT
                    || token.kind == BONE_TOKEN_BLOCK_COMMENT)) commented = true;
        }
        for (size_t index = first; index < end; ++index) {
            BoneSpan name = tree->imports[index].name;
            size_t place = index - first;
            while (!commented && place != 0
                && !bone_format_names_ordered(source->text, names[place - 1], name)) {
                names[place] = names[place - 1];
                --place;
            }
            names[place] = name;
        }
        for (size_t index = first; index < end; ++index) {
            BoneSpan slot = tree->imports[index].name;
            BoneSpan name = names[index - first];
            bone_format_append_bytes(&writer, source->text + cursor, slot.start - cursor);
            bone_format_append_bytes(&writer, source->text + name.start, name.end - name.start);
            cursor = slot.end;
        }
        first = end;
    }
    bone_format_append_bytes(&writer, source->text + cursor, source->length - cursor);
    free(names);
    if (writer.allocation_failed) {
        bone_formatted_free(&sorted);
        return NULL;
    }
    return sorted.text;
}

static bool bone_format_add_error(
    BoneDiagnostics *diagnostics,
    const char *code,
    const char *message
) {
    return bone_diagnostics_add(
        diagnostics,
        code,
        BONE_SEVERITY_ERROR,
        (BoneSpan){0},
        "%s",
        message
    );
}

static void bone_format_report_oom(BoneDiagnostics *diagnostics) {
    bone_format_add_error(
        diagnostics,
        "BONE-INTERNAL-001",
        "out of memory while formatting source"
    );
}

void bone_formatted_init(BoneFormatted *formatted) {
    memset(formatted, 0, sizeof(*formatted));
}

void bone_formatted_free(BoneFormatted *formatted) {
    free(formatted->text);
    memset(formatted, 0, sizeof(*formatted));
}

bool bone_format_source(
    const BoneSource *source,
    BoneFormatted *formatted,
    BoneDiagnostics *diagnostics
) {
    BoneTokens original_tokens;
    BoneSyntaxTree original_tree;
    BoneFormatted first;
    BoneSource first_source;
    BoneSource sorted_source;
    bool sorted_source_initialized = false;
    char *sorted = NULL;
    BoneTokens first_tokens;
    BoneSyntaxTree first_tree;
    BoneDiagnostics validation_diagnostics;
    BoneFormatted second;
    unsigned char *original_edits = NULL;
    unsigned char *first_edits = NULL;
    bool first_source_initialized = false;
    bool success = false;

    bone_tokens_init(&original_tokens);
    bone_syntax_tree_init(&original_tree);
    bone_formatted_init(&first);
    memset(&first_source, 0, sizeof(first_source));
    bone_tokens_init(&first_tokens);
    bone_syntax_tree_init(&first_tree);
    bone_diagnostics_init(&validation_diagnostics);
    bone_formatted_init(&second);

    /* Loading a package rejects a NUL byte, and the lexer does not report
       one in a comment or literal, so a caller that bypasses loading is
       told of the first one here, as BONE-LEX-001. */
    const char *nul = memchr(source->text, '\0', source->length);
    if (nul != NULL) {
        size_t at = (size_t)(nul - source->text);
        bone_diagnostics_add(diagnostics, "BONE-LEX-001", BONE_SEVERITY_ERROR,
            (BoneSpan){.start = at, .end = at + 1}, "invalid source byte 0x00");
        goto cleanup;
    }

    if (!bone_lex(source, &original_tokens, diagnostics)) {
        if (!bone_diagnostics_has_errors(diagnostics)) bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (bone_diagnostics_has_errors(diagnostics)) goto cleanup;
    if (!bone_parse(source, &original_tokens, &original_tree, diagnostics)) goto cleanup;
    if (bone_diagnostics_has_errors(diagnostics)) goto cleanup;

    /* Formatting starts from the text with its import groups sorted. */
    sorted = bone_format_sort_imports(source, &original_tokens, &original_tree);
    if (sorted == NULL) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (strcmp(sorted, source->text) != 0) {
        bool loaded = bone_source_from_text(&sorted_source, source->path, sorted);
        free(sorted);
        if (!loaded) {
            bone_format_report_oom(diagnostics);
            goto cleanup;
        }
        sorted_source_initialized = true;
        source = &sorted_source;
        bone_tokens_free(&original_tokens);
        bone_syntax_tree_free(&original_tree);
        bone_tokens_init(&original_tokens);
        bone_syntax_tree_init(&original_tree);
        if (!bone_lex(source, &original_tokens, &validation_diagnostics)
            || !bone_parse(source, &original_tokens, &original_tree, &validation_diagnostics)
            || validation_diagnostics.allocation_failed) {
            bone_format_report_oom(diagnostics);
            goto cleanup;
        }
        if (bone_diagnostics_has_errors(&validation_diagnostics)) {
            bone_format_add_error(diagnostics, "BONE-FMT-001",
                "formatter produced source that does not parse");
            goto cleanup;
        }
    } else {
        free(sorted);
    }

    original_edits = bone_format_plan_commas(source, &original_tokens, &original_tree);
    if (original_edits == NULL
        || !bone_format_render_raw(
            source,
            &original_tokens,
            &original_tree,
            original_edits,
            &first
        )) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (!bone_source_from_text(&first_source, source->path, first.text)) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    first_source_initialized = true;
    if (!bone_lex(&first_source, &first_tokens, &validation_diagnostics)
        || validation_diagnostics.allocation_failed) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (bone_diagnostics_has_errors(&validation_diagnostics)) {
        bone_format_add_error(
            diagnostics,
            "BONE-FMT-001",
            "formatter produced source that does not lex"
        );
        goto cleanup;
    }
    if (!bone_parse(
        &first_source,
        &first_tokens,
        &first_tree,
        &validation_diagnostics
    )) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (bone_diagnostics_has_errors(&validation_diagnostics)) {
        bone_format_add_error(
            diagnostics,
            "BONE-FMT-001",
            "formatter produced source that does not parse"
        );
        goto cleanup;
    }
    first_edits = bone_format_plan_commas(&first_source, &first_tokens, &first_tree);
    if (first_edits == NULL) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (!bone_format_tokens_equal(
        source,
        &original_tokens,
        original_edits,
        &first_source,
        &first_tokens,
        first_edits
    )) {
        bone_format_add_error(
            diagnostics,
            "BONE-FMT-001",
            "formatter did not preserve the source token sequence"
        );
        goto cleanup;
    }
    if (!bone_format_render_raw(
        &first_source,
        &first_tokens,
        &first_tree,
        first_edits,
        &second
    )) {
        bone_format_report_oom(diagnostics);
        goto cleanup;
    }
    if (first.length != second.length
        || memcmp(first.text, second.text, first.length) != 0) {
        bone_format_add_error(
            diagnostics,
            "BONE-FMT-001",
            "formatter output is not idempotent"
        );
        goto cleanup;
    }

    free(formatted->text);
    *formatted = first;
    bone_formatted_init(&first);
    success = true;

cleanup:
    bone_tokens_free(&original_tokens);
    bone_syntax_tree_free(&original_tree);
    bone_formatted_free(&first);
    if (first_source_initialized) bone_source_free(&first_source);
    if (sorted_source_initialized) bone_source_free(&sorted_source);
    bone_tokens_free(&first_tokens);
    bone_syntax_tree_free(&first_tree);
    bone_diagnostics_free(&validation_diagnostics);
    bone_formatted_free(&second);
    free(original_edits);
    free(first_edits);
    bone_diagnostics_sort(diagnostics);
    return success && !diagnostics->allocation_failed;
}
