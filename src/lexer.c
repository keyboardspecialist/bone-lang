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

size_t bone_utf8_decode(const char *text, size_t length, uint32_t *code_point) {
    const unsigned char *bytes = (const unsigned char *)text;
    if (length == 0) return 0;
    uint32_t value = bytes[0];
    size_t count;
    uint32_t least;
    if (value < 0x80) {
        *code_point = value;
        return 1;
    } else if (value >= 0xC2 && value <= 0xDF) {
        count = 2;
        value &= 0x1F;
        least = 0x80;
    } else if (value >= 0xE0 && value <= 0xEF) {
        count = 3;
        value &= 0x0F;
        least = 0x800;
    } else if (value >= 0xF0 && value <= 0xF4) {
        count = 4;
        value &= 0x07;
        least = 0x10000;
    } else {
        return 0;
    }
    if (length < count) return 0;
    for (size_t index = 1; index < count; ++index) {
        if ((bytes[index] & 0xC0) != 0x80) return 0;
        value = (value << 6) | (bytes[index] & 0x3F);
    }
    if (value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    *code_point = value;
    return count;
}

size_t bone_utf8_encode(uint32_t code_point, char output[4]) {
    if (code_point < 0x80) {
        output[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800) {
        output[0] = (char)(0xC0 | (code_point >> 6));
        output[1] = (char)(0x80 | (code_point & 0x3F));
        return 2;
    }
    if (code_point < 0x10000) {
        output[0] = (char)(0xE0 | (code_point >> 12));
        output[1] = (char)(0x80 | ((code_point >> 6) & 0x3F));
        output[2] = (char)(0x80 | (code_point & 0x3F));
        return 3;
    }
    output[0] = (char)(0xF0 | (code_point >> 18));
    output[1] = (char)(0x80 | ((code_point >> 12) & 0x3F));
    output[2] = (char)(0x80 | ((code_point >> 6) & 0x3F));
    output[3] = (char)(0x80 | (code_point & 0x3F));
    return 4;
}

BoneEscape bone_escape_read(
    const char *text, size_t length, size_t *index, uint32_t *code_point
) {
    size_t at = *index + 1;
    char escaped = at < length ? text[at] : '\0';
    *index += 2;
    switch (escaped) {
        case 'n': *code_point = '\n'; return BONE_ESCAPE_VALID;
        case 'r': *code_point = '\r'; return BONE_ESCAPE_VALID;
        case 't': *code_point = '\t'; return BONE_ESCAPE_VALID;
        case '\\': case '"': case '\'':
            *code_point = (unsigned char)escaped;
            return BONE_ESCAPE_VALID;
        case 'u': break;
        default: return BONE_ESCAPE_UNKNOWN;
    }
    /* `\u{h}`: one to six hexadecimal digits naming a scalar value. After a
       malformed one, reading goes on after the `\u`. */
    ++at;
    if (at >= length || text[at] != '{') return BONE_ESCAPE_MALFORMED;
    ++at;
    uint32_t value = 0;
    size_t digits = 0;
    while (at < length && isxdigit((unsigned char)text[at]) != 0 && digits < 7) {
        unsigned char digit = (unsigned char)text[at];
        value = value * 16 + (uint32_t)(isdigit(digit) != 0 ? digit - '0' : tolower(digit) - 'a' + 10);
        ++digits;
        ++at;
    }
    if (digits == 0 || digits > 6 || at >= length || text[at] != '}'
        || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return BONE_ESCAPE_MALFORMED;
    }
    *code_point = value;
    *index = at + 1;
    return BONE_ESCAPE_VALID;
}

/* Checks the characters of a quoted literal from start up to end, its
   quotes excluded: every escape (BONE-LEX-003, BONE-LEX-006) and every
   other byte (BONE-LEX-007, once). Returns how many characters there are. */
static size_t bone_lex_literal_body(
    const BoneSource *source, BoneDiagnostics *diagnostics, size_t start, size_t end
) {
    size_t count = 0;
    size_t at = start;
    bool reported = false;
    while (at < end) {
        size_t from = at;
        uint32_t code_point = 0;
        if (source->text[at] == '\\' && at + 1 < end) {
            BoneEscape escape = bone_escape_read(source->text, end, &at, &code_point);
            if (escape == BONE_ESCAPE_UNKNOWN) {
                bone_diagnostics_add(diagnostics, "BONE-LEX-003", BONE_SEVERITY_ERROR,
                    (BoneSpan){.start = from, .end = from + 2},
                    "unknown escape; the escapes are \\n, \\r, \\t, \\\\, \\\", \\\' and \\u{h}");
            } else if (escape == BONE_ESCAPE_MALFORMED) {
                bone_diagnostics_add(diagnostics, "BONE-LEX-006", BONE_SEVERITY_ERROR,
                    (BoneSpan){.start = from, .end = from + 2},
                    "a \\u escape is \\u{h} with one to six hexadecimal digits naming "
                    "a Unicode scalar value");
            }
        } else {
            size_t size = bone_utf8_decode(source->text + at, end - at, &code_point);
            if (size == 0) {
                /* One error for a literal, at its first such byte. */
                if (!reported) {
                    bone_diagnostics_add(diagnostics, "BONE-LEX-007", BONE_SEVERITY_ERROR,
                        (BoneSpan){.start = at, .end = at + 1},
                        "a literal must be well-formed UTF-8; byte 0x%02x is not",
                        (unsigned int)(unsigned char)source->text[at]);
                }
                reported = true;
                size = 1;
            }
            at += size;
        }
        ++count;
    }
    return count;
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
        *cursor += current == '\\' && *cursor + 1 < source->length ? 2 : 1;
    }
    (void)bone_lex_literal_body(source, diagnostics, start + 1,
        terminated ? *cursor - 1 : *cursor);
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

/* Checks that the bytes from start up to end are well-formed UTF-8
   (BONE-LEX-007, once). */
static void bone_lex_utf8(
    const BoneSource *source, BoneDiagnostics *diagnostics, size_t start, size_t end
) {
    for (size_t at = start; at < end;) {
        uint32_t code_point = 0;
        size_t size = bone_utf8_decode(source->text + at, end - at, &code_point);
        if (size == 0) {
            /* One error for a literal, at its first such byte. */
            bone_diagnostics_add(diagnostics, "BONE-LEX-007", BONE_SEVERITY_ERROR,
                (BoneSpan){.start = at, .end = at + 1},
                "a literal must be well-formed UTF-8; byte 0x%02x is not",
                (unsigned int)(unsigned char)source->text[at]);
            return;
        }
        at += size;
    }
}

/* Whether a byte may be part of a raw text literal's delimiter: printable
   ASCII other than a space, a parenthesis and a backslash. */
static bool bone_is_raw_delimiter(unsigned char byte) {
    return byte > ' ' && byte < 0x7F && byte != '(' && byte != ')' && byte != '\\';
}

/* The longest delimiter of a raw text literal. */
enum { BONE_RAW_DELIMITER_LIMIT = 16 };

/* A raw text literal, `R"(…)"` or `R"delim(…)delim"`: every byte between the
   parentheses, up to the first `)` followed by the delimiter and `"`. */
static bool bone_lex_raw_string(
    const BoneSource *source,
    BoneTokens *tokens,
    BoneDiagnostics *diagnostics,
    size_t *cursor
) {
    size_t start = *cursor;
    size_t delimiter = start + 2;
    size_t at = delimiter;
    while (at < source->length && at - delimiter < BONE_RAW_DELIMITER_LIMIT
        && bone_is_raw_delimiter((unsigned char)source->text[at])) {
        ++at;
    }
    if (at >= source->length || source->text[at] != '(') {
        bone_diagnostics_add(diagnostics, "BONE-LEX-002", BONE_SEVERITY_ERROR,
            (BoneSpan){.start = start, .end = at},
            "a raw text literal begins with R\", a delimiter of at most 16 characters "
            "other than spaces, parentheses and backslashes, and '('");
        *cursor = at;
        return bone_tokens_add(tokens, BONE_TOKEN_STRING, start, at);
    }
    size_t size = at - delimiter;
    size_t body = at + 1;
    for (size_t close = body; close + size + 2 <= source->length; ++close) {
        if (source->text[close] == ')' && source->text[close + size + 1] == '"'
            && memcmp(source->text + close + 1, source->text + delimiter, size) == 0) {
            bone_lex_utf8(source, diagnostics, body, close);
            *cursor = close + size + 2;
            return bone_tokens_add(tokens, BONE_TOKEN_STRING, start, *cursor);
        }
    }
    bone_lex_utf8(source, diagnostics, body, source->length);
    bone_diagnostics_add(diagnostics, "BONE-LEX-002", BONE_SEVERITY_ERROR,
        (BoneSpan){.start = start, .end = source->length}, "unterminated raw text literal");
    *cursor = source->length;
    return bone_tokens_add(tokens, BONE_TOKEN_STRING, start, *cursor);
}

/* A character literal, `'a'`: one character or escape in single quotes,
   on one line. */
static bool bone_lex_character(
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
        if (current == '\'') {
            ++*cursor;
            terminated = true;
            break;
        }
        if (current == '\n' || current == '\r') break;
        *cursor += current == '\\' && *cursor + 1 < source->length ? 2 : 1;
    }
    size_t reported = diagnostics->count;
    size_t characters = bone_lex_literal_body(source, diagnostics, start + 1,
        terminated ? *cursor - 1 : *cursor);
    if (!terminated) {
        bone_diagnostics_add(diagnostics, "BONE-LEX-005", BONE_SEVERITY_ERROR,
            (BoneSpan){.start = start, .end = *cursor}, "unterminated character literal");
    } else if (characters != 1 && diagnostics->count == reported) {
        /* After an invalid escape the count says nothing. */
        bone_diagnostics_add(diagnostics, "BONE-LEX-005", BONE_SEVERITY_ERROR,
            (BoneSpan){.start = start, .end = *cursor},
            "a character literal holds one character; write a text in double quotes");
    }
    return bone_tokens_add(tokens, BONE_TOKEN_CHARACTER, start, *cursor);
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

        if (byte == 'R' && cursor + 1 < source->length && source->text[cursor + 1] == '"') {
            if (!bone_lex_raw_string(source, tokens, diagnostics, &cursor)) return false;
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

        if (byte == '\'') {
            if (!bone_lex_character(source, tokens, diagnostics, &cursor)) return false;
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
                if (cursor + 2 < source->length && source->text[cursor + 1] == '.'
                    && source->text[cursor + 2] == '=') {
                    if (!bone_tokens_add(tokens, BONE_TOKEN_DOT_DOT_EQUAL, cursor, cursor + 3)) {
                        return false;
                    }
                    cursor += 3;
                } else if (cursor + 1 < source->length && source->text[cursor + 1] == '.') {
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

/* The code point of a character literal, quotes included: its one
   character or escape. False when it is malformed. */
static bool bone_character_literal_value(
    const BoneSource *source, BoneSpan span, uint64_t *value
) {
    if (span.end - span.start < 3 || source->text[span.end - 1] != '\'') return false;
    size_t end = span.end - 1;
    size_t index = span.start + 1;
    uint32_t code_point = 0;
    if (source->text[index] == '\\') {
        if (bone_escape_read(source->text, end, &index, &code_point) != BONE_ESCAPE_VALID) {
            return false;
        }
    } else {
        size_t size = bone_utf8_decode(source->text + index, end - index, &code_point);
        if (size == 0) return false;
        index += size;
    }
    *value = code_point;
    return index == end;
}

static bool bone_integer_literal_magnitude(
    const BoneSource *source,
    BoneSpan span,
    uint64_t limit,
    uint64_t *magnitude
) {
    if (source != NULL && source->text != NULL && magnitude != NULL
        && span.start < span.end && span.end <= source->length
        && source->text[span.start] == '\'') {
        return bone_character_literal_value(source, span, magnitude);
    }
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
    while (literal < span.end && isdigit((unsigned char)source->text[literal]) == 0
        && source->text[literal] != '\'') {
        ++literal;
    }
    return bone_negated_integer_literal_value(source, span,
        (BoneSpan){.start = literal, .end = span.end}, value);
}

bool bone_text_literal_value(
    const BoneSource *source, BoneSpan span, char **bytes, size_t *length
) {
    if (source == NULL || source->text == NULL || span.end > source->length
        || span.end - span.start < 2) return false;
    size_t capacity = span.end - span.start;
    char *decoded = malloc(capacity + 1);
    if (decoded == NULL) return false;
    size_t count = 0;
    if (source->text[span.start] == 'R') {
        /* Raw: the bytes between the parentheses, each line break a line
           feed. */
        size_t open = span.start + 2;
        while (open < span.end && source->text[open] != '(') ++open;
        size_t size = open - (span.start + 2);
        size_t end = span.end >= open + size + 3 ? span.end - size - 2 : open;
        for (size_t index = open + 1; index < end; ++index) {
            char byte = source->text[index];
            if (byte == '\r') {
                if (index + 1 < end && source->text[index + 1] == '\n') ++index;
                byte = '\n';
            }
            decoded[count++] = byte;
        }
        decoded[count] = '\0';
        *bytes = decoded;
        *length = count;
        return true;
    }
    size_t end = span.end - 1;
    for (size_t index = span.start + 1; index < end;) {
        uint32_t code_point = 0;
        size_t from = index;
        if (source->text[index] == '\\' && index + 1 < end
            && bone_escape_read(source->text, end, &index, &code_point) == BONE_ESCAPE_VALID) {
            /* An escape is never shorter than its UTF-8 encoding. */
            count += bone_utf8_encode(code_point, decoded + count);
        } else {
            index = from + 1;
            decoded[count++] = source->text[from];
        }
    }
    decoded[count] = '\0';
    *bytes = decoded;
    *length = count;
    return true;
}

bool bone_text_literals_equal(
    const BoneSource *source,
    BoneSpan left,
    BoneSpan right
) {
    char *left_bytes = NULL;
    char *right_bytes = NULL;
    size_t left_length = 0;
    size_t right_length = 0;
    bool equal = bone_text_literal_value(source, left, &left_bytes, &left_length)
        && bone_text_literal_value(source, right, &right_bytes, &right_length)
        && left_length == right_length
        && memcmp(left_bytes, right_bytes, left_length) == 0;
    free(left_bytes);
    free(right_bytes);
    return equal;
}

const char *bone_token_kind_name(BoneTokenKind kind) {
    static const char *names[] = {
        "end of file", "invalid token", "whitespace", "newline", "line comment",
        "block comment", "identifier", "integer", "string", "character", "module",
        "use", "public", "private", "record", "enum", "type", "distinct", "refined", "where", "capability",
        "trait", "implementation", "for", "function", "borrow", "inout", "test", "effects", "requires", "ensures", "pure", "require", "panic", "unreachable", "let", "var", "return",
        "if", "else", "match", "with", "true", "false", "loop", "while", "invariant", "decreases", "break", "continue",
        "fail", "try", "recover", "fails", "is", "when", "(", ")", "{", "}", "[",
        "]", "<", ">", "<=", ">=", "=", "==", "!", "!=", "+", "-", "*",
        "/", "%", "+=", "-=", "*=", "/=", "%=", "&&", "||", ".", ",", ":", "@", "->", "=>",
        "..", "..=", "|",
    };
    size_t count = sizeof(names) / sizeof(names[0]);
    size_t index = (size_t)kind;
    return index < count ? names[index] : "unknown token";
}
