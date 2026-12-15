#ifndef BONE_LEXER_H
#define BONE_LEXER_H

#include "bone/diagnostic.h"
#include "bone/token.h"

#include <stdbool.h>
#include <stdint.h>

void bone_tokens_init(BoneTokens *tokens);
void bone_tokens_free(BoneTokens *tokens);
bool bone_lex(
    const BoneSource *source,
    BoneTokens *tokens,
    BoneDiagnostics *diagnostics
);
/* Decodes an integer literal span: decimal or hexadecimal digits with
   optional '_' separators, or a character literal, `'a'`, whose value is its
   code point. Returns false when the span is not such a literal or its value
   exceeds Int64. */
bool bone_integer_literal_value(
    const BoneSource *source,
    BoneSpan span,
    int64_t *value
);
/* Decodes a negated integer literal: `negation` is a unary minus expression
   whose operand is the literal at `literal`, written directly after the `-`
   (whitespace aside, no parentheses). Yields the negated value, so the
   magnitude 9223372036854775808 is admitted here and only here. */
bool bone_negated_integer_literal_value(
    const BoneSource *source,
    BoneSpan negation,
    BoneSpan literal,
    int64_t *value
);
/* Decodes an integer literal pattern: a literal, or `-` and a literal. */
bool bone_integer_pattern_value(
    const BoneSource *source,
    BoneSpan span,
    int64_t *value
);
/* The bytes of a text literal, quotes included: a new buffer of *length
   bytes and a terminating NUL, which the caller frees. False when the span is
   not a literal or memory runs out. */
bool bone_text_literal_value(
    const BoneSource *source,
    BoneSpan span,
    char **bytes,
    size_t *length
);
/* Whether two text literal spans, quotes included, decode to the same text. */
bool bone_text_literals_equal(
    const BoneSource *source,
    BoneSpan left,
    BoneSpan right
);

/* The well-formed UTF-8 sequence at text: its length and its code point, or
   0 when the bytes there, at most length of them, are not one. */
size_t bone_utf8_decode(const char *text, size_t length, uint32_t *code_point);
/* Writes the UTF-8 encoding of a scalar value and returns its length. */
size_t bone_utf8_encode(uint32_t code_point, char output[4]);

typedef enum {
    BONE_ESCAPE_VALID,
    /* A backslash before a character that starts no escape: BONE-LEX-003. */
    BONE_ESCAPE_UNKNOWN,
    /* `\u` not followed by `{`, one to six hexadecimal digits naming a
       Unicode scalar value, and `}`: BONE-LEX-006. */
    BONE_ESCAPE_MALFORMED,
} BoneEscape;

/* Reads the escape whose backslash is text[*index], within text[0, length):
   `\n \r \t \\ \" \'` or `\u{h}`, the escapes of a text or character
   literal and of a program argument. Stores its code point and moves *index
   past it; after an invalid escape *index is past the backslash and the
   character after it. */
BoneEscape bone_escape_read(
    const char *text, size_t length, size_t *index, uint32_t *code_point
);

#endif
