#include "bone/lexer.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include "resource_internal.h"
#include <string.h>

typedef struct {
    const char *text;
    BoneTokenKind kind;
} BoneKeyword;

static const BoneKeyword BONE_KEYWORDS[] = {
    {"module", BONE_TOKEN_MODULE},
    {"use", BONE_TOKEN_USE},
    {"public", BONE_TOKEN_PUBLIC},
    {"private", BONE_TOKEN_PRIVATE},
    {"record", BONE_TOKEN_RECORD},
    {"enum", BONE_TOKEN_ENUM},
    {"type", BONE_TOKEN_TYPE},
    {"distinct", BONE_TOKEN_DISTINCT},
    {"refined", BONE_TOKEN_REFINED},
    {"where", BONE_TOKEN_WHERE},
    {"capability", BONE_TOKEN_CAPABILITY},
    {"trait", BONE_TOKEN_TRAIT},
    {"implementation", BONE_TOKEN_IMPLEMENTATION},
    {"for", BONE_TOKEN_FOR},
    {"function", BONE_TOKEN_FUNCTION},
    {"borrow", BONE_TOKEN_BORROW},
    {"inout", BONE_TOKEN_INOUT},
    {"test", BONE_TOKEN_TEST},
    {"effects", BONE_TOKEN_EFFECTS},
    {"requires", BONE_TOKEN_REQUIRES},
    {"ensures", BONE_TOKEN_ENSURES},
    {"pure", BONE_TOKEN_PURE},
    {"require", BONE_TOKEN_REQUIRE},
    {"panic", BONE_TOKEN_PANIC},
    {"unreachable", BONE_TOKEN_UNREACHABLE},
    {"let", BONE_TOKEN_LET},
    {"var", BONE_TOKEN_VAR},
    {"return", BONE_TOKEN_RETURN},
    {"if", BONE_TOKEN_IF},
    {"else", BONE_TOKEN_ELSE},
    {"match", BONE_TOKEN_MATCH},
    {"with", BONE_TOKEN_WITH},
    {"true", BONE_TOKEN_TRUE},
    {"false", BONE_TOKEN_FALSE},
    {"loop", BONE_TOKEN_LOOP},
    {"while", BONE_TOKEN_WHILE},
    {"invariant", BONE_TOKEN_INVARIANT},
    {"decreases", BONE_TOKEN_DECREASES},
    {"break", BONE_TOKEN_BREAK},
    {"continue", BONE_TOKEN_CONTINUE},
    {"fail", BONE_TOKEN_FAIL},
    {"try", BONE_TOKEN_TRY},
    {"recover", BONE_TOKEN_RECOVER},
    {"fails", BONE_TOKEN_FAILS},
    {"is", BONE_TOKEN_IS},
    {"when", BONE_TOKEN_WHEN},
};

void bone_tokens_init(BoneTokens *tokens) {
    memset(tokens, 0, sizeof(*tokens));
}

void bone_tokens_free(BoneTokens *tokens) {
    free(tokens->items);
    memset(tokens, 0, sizeof(*tokens));
}

static bool bone_tokens_add(BoneTokens *tokens, BoneTokenKind kind, size_t start, size_t end) {
    if (!bone_resource_charge_token()) return false;
    if (tokens->count == tokens->capacity) {
        if (tokens->capacity > SIZE_MAX / 2) {
            return false;
        }
        size_t capacity = tokens->capacity == 0 ? 64 : tokens->capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*tokens->items)) {
            return false;
        }
        BoneToken *items = realloc(tokens->items, capacity * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        tokens->items = items;
        tokens->capacity = capacity;
    }
    tokens->items[tokens->count++] = (BoneToken){
        .kind = kind,
        .span = {.start = start, .end = end},
    };
    return true;
}

bool bone_token_is_trivia(BoneTokenKind kind) {
    return kind == BONE_TOKEN_WHITESPACE || kind == BONE_TOKEN_NEWLINE
        || kind == BONE_TOKEN_LINE_COMMENT || kind == BONE_TOKEN_BLOCK_COMMENT;
}

bool bone_token_text_equal(const BoneSource *source, BoneToken token, const char *text) {
    size_t length = token.span.end - token.span.start;
    return strlen(text) == length
        && memcmp(source->text + token.span.start, text, length) == 0;
}

static BoneTokenKind bone_identifier_kind(const BoneSource *source, size_t start, size_t end) {
    BoneToken token = {.span = {.start = start, .end = end}};
    size_t keyword_count = sizeof(BONE_KEYWORDS) / sizeof(BONE_KEYWORDS[0]);
    for (size_t index = 0; index < keyword_count; ++index) {
        if (bone_token_text_equal(source, token, BONE_KEYWORDS[index].text)) {
            return BONE_KEYWORDS[index].kind;
        }
    }
    return BONE_TOKEN_IDENTIFIER;
}

static bool bone_is_identifier_start(unsigned char byte) {
    return byte == '_' || isalpha(byte) != 0;
}

static bool bone_is_identifier_continue(unsigned char byte) {
    return byte == '_' || isalnum(byte) != 0;
}

static bool bone_lex_string(
    const BoneSource *source,
    BoneTokens *tokens,
    BoneDiagnostics *diagnostics,
    size_t *cursor
) {
    size_t start = *cursor;
    ++*cursor;
    bool terminated = false;
    while (*cursor < source->length) {
        char current = source->text[*cursor];
        if (current == '"') {
            ++*cursor;
            terminated = true;
            break;
        }
        if (current == '\n' || current == '\r') {
            break;
        }
        if (current == '\\' && *cursor + 1 < source->length) {
            char escaped = source->text[*cursor + 1];
            if (escaped != 'n' && escaped != 'r' && escaped != 't'
                && escaped != '\\' && escaped != '"') {
                bone_diagnostics_add(
                    diagnostics,
                    "BONE-LEX-003",
                    BONE_SEVERITY_ERROR,
                    (BoneSpan){.start = *cursor, .end = *cursor + 2},
                    "unsupported string escape"
                );
            }
            *cursor += 2;
        } else {
            ++*cursor;
        }
    }
    if (!terminated) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-LEX-002",
            BONE_SEVERITY_ERROR,
            (BoneSpan){.start = start, .end = *cursor},
            "unterminated string literal"
        );
    }
    return bone_tokens_add(tokens, BONE_TOKEN_STRING, start, *cursor);
}

static bool bone_lex_block_comment(
    const BoneSource *source,
    BoneTokens *tokens,
    BoneDiagnostics *diagnostics,
    size_t *cursor
) {
    size_t start = *cursor;
    *cursor += 2;
    size_t depth = 1;
    while (*cursor < source->length && depth > 0) {
        if (*cursor + 1 < source->length
            && source->text[*cursor] == '/'
            && source->text[*cursor + 1] == '*') {
            ++depth;
            *cursor += 2;
        } else if (*cursor + 1 < source->length
            && source->text[*cursor] == '*'
            && source->text[*cursor + 1] == '/') {
            --depth;
            *cursor += 2;
        } else {
            ++*cursor;
        }
    }
    if (depth != 0) {
        bone_diagnostics_add(
            diagnostics,
            "BONE-LEX-003",
            BONE_SEVERITY_ERROR,
            (BoneSpan){.start = start, .end = *cursor},
            "unterminated block comment"
        );
    }
    return bone_tokens_add(tokens, BONE_TOKEN_BLOCK_COMMENT, start, *cursor);
}

#define BONE_ADD_SINGLE(kind) \
    do { \
        if (!bone_tokens_add(tokens, (kind), cursor, cursor + 1)) return false; \
        ++cursor; \
    } while (0)

#define BONE_ADD_DOUBLE(kind) \
    do { \
        if (!bone_tokens_add(tokens, (kind), cursor, cursor + 2)) return false; \
        cursor += 2; \
    } while (0)

bool bone_lex(
    const BoneSource *source,
    BoneTokens *tokens,
    BoneDiagnostics *diagnostics
) {
    size_t cursor = 0;
    while (cursor < source->length) {
        unsigned char byte = (unsigned char)source->text[cursor];
        size_t start = cursor;

        if (byte == ' ' || byte == '\t') {
            do {
                ++cursor;
            } while (cursor < source->length
                && (source->text[cursor] == ' ' || source->text[cursor] == '\t'));
            if (!bone_tokens_add(tokens, BONE_TOKEN_WHITESPACE, start, cursor)) return false;
            continue;
        }

        if (byte == '\n' || byte == '\r') {
            if (byte == '\r' && cursor + 1 < source->length && source->text[cursor + 1] == '\n') {
                cursor += 2;
            } else {
                ++cursor;
            }
            if (!bone_tokens_add(tokens, BONE_TOKEN_NEWLINE, start, cursor)) return false;
            continue;
        }

        if (bone_is_identifier_start(byte)) {
            ++cursor;
            while (cursor < source->length
                && bone_is_identifier_continue((unsigned char)source->text[cursor])) {
                ++cursor;
            }
            BoneTokenKind kind = bone_identifier_kind(source, start, cursor);
            if (!bone_tokens_add(tokens, kind, start, cursor)) return false;
            continue;
        }

        if (byte == '0' && cursor + 1 < source->length && source->text[cursor + 1] == 'x') {
            /* A hexadecimal literal: `0x`, then hex digits with `_` between
               them. Every letter, digit and `_` that follows is part of it. */
            cursor += 2;
            bool valid = true;
            bool after_digit = false;
            while (cursor < source->length
                && bone_is_identifier_continue((unsigned char)source->text[cursor])) {
                char current = source->text[cursor];
                if (current == '_') {
                    valid = valid && after_digit;
                    after_digit = false;
                } else {
                    valid = valid && isxdigit((unsigned char)current) != 0;
                    after_digit = true;
                }
                ++cursor;
            }
            if (!valid || !after_digit) {
                bone_diagnostics_add(diagnostics, "BONE-LEX-004", BONE_SEVERITY_ERROR,
                    (BoneSpan){.start = start, .end = cursor},
                    "malformed hexadecimal literal");
            }
            if (!bone_tokens_add(tokens, BONE_TOKEN_INTEGER, start, cursor)) return false;
            continue;
        }

        if (isdigit(byte) != 0) {
            ++cursor;
            while (cursor < source->length
                && (isdigit((unsigned char)source->text[cursor]) != 0
                    || source->text[cursor] == '_')) {
                ++cursor;
            }
            if (!bone_tokens_add(tokens, BONE_TOKEN_INTEGER, start, cursor)) return false;
            continue;
        }

        if (byte == '"') {
            if (!bone_lex_string(source, tokens, diagnostics, &cursor)) return false;
            continue;
        }

        if (byte == '/' && cursor + 1 < source->length && source->text[cursor + 1] == '/') {
            cursor += 2;
            while (cursor < source->length
                && source->text[cursor] != '\n' && source->text[cursor] != '\r') {
                ++cursor;
            }
            if (!bone_tokens_add(tokens, BONE_TOKEN_LINE_COMMENT, start, cursor)) return false;
            continue;
        }

        if (byte == '/' && cursor + 1 < source->length && source->text[cursor + 1] == '*') {
            if (!bone_lex_block_comment(source, tokens, diagnostics, &cursor)) return false;
            continue;
        }

        switch (byte) {
            case '(': BONE_ADD_SINGLE(BONE_TOKEN_LEFT_PAREN); break;
            case ')': BONE_ADD_SINGLE(BONE_TOKEN_RIGHT_PAREN); break;
            case '{': BONE_ADD_SINGLE(BONE_TOKEN_LEFT_BRACE); break;
            case '}': BONE_ADD_SINGLE(BONE_TOKEN_RIGHT_BRACE); break;
            case '[': BONE_ADD_SINGLE(BONE_TOKEN_LEFT_BRACKET); break;
            case ']': BONE_ADD_SINGLE(BONE_TOKEN_RIGHT_BRACKET); break;
            case '+':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_PLUS_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_PLUS);
                }
                break;
            case '*':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_STAR_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_STAR);
                }
                break;
            case '%':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_PERCENT_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_PERCENT);
                }
                break;
            case '.':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '.') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_DOT_DOT);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_DOT);
                }
                break;
            case ',': BONE_ADD_SINGLE(BONE_TOKEN_COMMA); break;
            case ':': BONE_ADD_SINGLE(BONE_TOKEN_COLON); break;
            case '@': BONE_ADD_SINGLE(BONE_TOKEN_AT); break;
            case '/':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_SLASH_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_SLASH);
                }
                break;
            case '-':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '>') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_ARROW);
                } else if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_MINUS_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_MINUS);
                }
                break;
            case '=':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_EQUAL_EQUAL);
                } else if (cursor + 1 < source->length && source->text[cursor + 1] == '>') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_FAT_ARROW);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_EQUAL);
                }
                break;
            case '!':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_BANG_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_BANG);
                }
                break;
            case '<':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_LESS_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_LESS);
                }
                break;
            case '>':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '=') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_GREATER_EQUAL);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_GREATER);
                }
                break;
            case '&':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '&') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_AMP_AMP);
                } else {
                    goto invalid_character;
                }
                break;
            case '|':
                if (cursor + 1 < source->length && source->text[cursor + 1] == '|') {
                    BONE_ADD_DOUBLE(BONE_TOKEN_PIPE_PIPE);
                } else {
                    BONE_ADD_SINGLE(BONE_TOKEN_PIPE);
                }
                break;
            default:
invalid_character:
                ++cursor;
                if (!bone_tokens_add(tokens, BONE_TOKEN_INVALID, start, cursor)) return false;
                bone_diagnostics_add(
                    diagnostics,
                    "BONE-LEX-001",
                    BONE_SEVERITY_ERROR,
                    (BoneSpan){.start = start, .end = cursor},
                    "invalid source byte 0x%02x",
                    (unsigned int)byte
                );
                break;
        }
    }

    return bone_tokens_add(tokens, BONE_TOKEN_EOF, source->length, source->length)
        && !diagnostics->allocation_failed;
}

#undef BONE_ADD_SINGLE
#undef BONE_ADD_DOUBLE

static bool bone_integer_literal_magnitude(
    const BoneSource *source,
    BoneSpan span,
    uint64_t limit,
    uint64_t *magnitude
) {
    if (source == NULL || source->text == NULL || magnitude == NULL
        || span.start >= span.end || span.end > source->length
        || isdigit((unsigned char)source->text[span.start]) == 0) return false;
    uint64_t total = 0;
    uint64_t base = 10;
    size_t first = span.start;
    if (span.end - span.start > 2 && source->text[span.start] == '0'
        && source->text[span.start + 1] == 'x') {
        base = 16;
        first += 2;
    }
    for (size_t index = first; index < span.end; ++index) {
        unsigned char byte = (unsigned char)source->text[index];
        if (byte == '_') continue;
        uint64_t digit;
        if (isdigit(byte) != 0) digit = (uint64_t)(byte - '0');
        else if (base == 16 && isxdigit(byte) != 0) {
            digit = (uint64_t)(tolower(byte) - 'a' + 10);
        } else return false;
        if (total > (limit - digit) / base) return false;
        total = total * base + digit;
    }
    *magnitude = total;
    return true;
}

bool bone_integer_literal_value(
    const BoneSource *source,
    BoneSpan span,
    int64_t *value
) {
    uint64_t magnitude = 0;
    if (value == NULL || !bone_integer_literal_magnitude(source, span,
            (uint64_t)INT64_MAX, &magnitude)) return false;
    *value = (int64_t)magnitude;
    return true;
}

bool bone_negated_integer_literal_value(
    const BoneSource *source,
    BoneSpan negation,
    BoneSpan literal,
    int64_t *value
) {
    if (source == NULL || source->text == NULL || value == NULL
        || negation.start >= literal.start || negation.end != literal.end
        || literal.end > source->length || source->text[negation.start] != '-') return false;
    for (size_t index = negation.start + 1; index < literal.start; ++index) {
        char byte = source->text[index];
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n') return false;
    }
    uint64_t magnitude = 0;
    if (!bone_integer_literal_magnitude(source, literal, (uint64_t)INT64_MAX + 1u,
            &magnitude)) return false;
    *value = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)magnitude;
    return true;
}

bool bone_integer_pattern_value(
    const BoneSource *source,
    BoneSpan span,
    int64_t *value
) {
    if (source == NULL || source->text == NULL || span.start >= span.end
        || span.end > source->length) return false;
    if (source->text[span.start] != '-') {
        return bone_integer_literal_value(source, span, value);
    }
    size_t literal = span.start + 1;
    while (literal < span.end && isdigit((unsigned char)source->text[literal]) == 0) {
        ++literal;
    }
    return bone_negated_integer_literal_value(source, span,
        (BoneSpan){.start = literal, .end = span.end}, value);
}

/* The next byte of a text literal's value at *index, or -1 at its end. */
static int bone_text_literal_next(const BoneSource *source, BoneSpan span, size_t *index) {
    if (*index + 1 >= span.end) return -1;
    char value = source->text[(*index)++];
    if (value == '\\' && *index + 1 < span.end) {
        value = source->text[(*index)++];
        if (value == 'n') value = '\n';
        else if (value == 'r') value = '\r';
        else if (value == 't') value = '\t';
    }
    return (unsigned char)value;
}

bool bone_text_literals_equal(
    const BoneSource *source,
    BoneSpan left,
    BoneSpan right
) {
    if (source == NULL || source->text == NULL || left.end > source->length
        || right.end > source->length || left.end - left.start < 2
        || right.end - right.start < 2) return false;
    size_t left_index = left.start + 1;
    size_t right_index = right.start + 1;
    for (;;) {
        int left_byte = bone_text_literal_next(source, left, &left_index);
        int right_byte = bone_text_literal_next(source, right, &right_index);
        if (left_byte != right_byte) return false;
        if (left_byte < 0) return true;
    }
}

const char *bone_token_kind_name(BoneTokenKind kind) {
    static const char *names[] = {
        "end of file", "invalid token", "whitespace", "newline", "line comment",
        "block comment", "identifier", "integer", "string", "module",
        "use", "public", "private", "record", "enum", "type", "distinct", "refined", "where", "capability",
        "trait", "implementation", "for", "function", "borrow", "inout", "test", "effects", "requires", "ensures", "pure", "require", "panic", "unreachable", "let", "var", "return",
        "if", "else", "match", "with", "true", "false", "loop", "while", "invariant", "decreases", "break", "continue",
        "fail", "try", "recover", "fails", "is", "when", "(", ")", "{", "}", "[",
        "]", "<", ">", "<=", ">=", "=", "==", "!", "!=", "+", "-", "*",
        "/", "%", "+=", "-=", "*=", "/=", "%=", "&&", "||", ".", ",", ":", "@", "->", "=>",
        "..", "|",
    };
    size_t count = sizeof(names) / sizeof(names[0]);
    size_t index = (size_t)kind;
    return index < count ? names[index] : "unknown token";
}
