#ifndef BONE_TOKEN_H
#define BONE_TOKEN_H

#include "bone/source.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    BONE_TOKEN_EOF,
    BONE_TOKEN_INVALID,
    BONE_TOKEN_WHITESPACE,
    BONE_TOKEN_NEWLINE,
    BONE_TOKEN_LINE_COMMENT,
    BONE_TOKEN_BLOCK_COMMENT,
    BONE_TOKEN_IDENTIFIER,
    BONE_TOKEN_INTEGER,
    BONE_TOKEN_STRING,
    /* `'a'`: an Int64 literal, the code point of the one character. */
    BONE_TOKEN_CHARACTER,

    BONE_TOKEN_MODULE,
    BONE_TOKEN_USE,
    BONE_TOKEN_PUBLIC,
    BONE_TOKEN_PRIVATE,
    BONE_TOKEN_RECORD,
    BONE_TOKEN_ENUM,
    BONE_TOKEN_TYPE,
    BONE_TOKEN_DISTINCT,
    BONE_TOKEN_REFINED,
    BONE_TOKEN_WHERE,
    BONE_TOKEN_CAPABILITY,
    BONE_TOKEN_TRAIT,
    BONE_TOKEN_IMPLEMENTATION,
    BONE_TOKEN_FOR,
    BONE_TOKEN_FUNCTION,
    BONE_TOKEN_BORROW,
    BONE_TOKEN_INOUT,
    BONE_TOKEN_TEST,
    BONE_TOKEN_EFFECTS,
    BONE_TOKEN_REQUIRES,
    BONE_TOKEN_ENSURES,
    BONE_TOKEN_PURE,
    BONE_TOKEN_REQUIRE,
    BONE_TOKEN_PANIC,
    BONE_TOKEN_UNREACHABLE,
    BONE_TOKEN_LET,
    BONE_TOKEN_VAR,
    BONE_TOKEN_RETURN,
    BONE_TOKEN_IF,
    BONE_TOKEN_ELSE,
    BONE_TOKEN_MATCH,
    BONE_TOKEN_WITH,
    BONE_TOKEN_TRUE,
    BONE_TOKEN_FALSE,
    BONE_TOKEN_LOOP,
    BONE_TOKEN_WHILE,
    BONE_TOKEN_INVARIANT,
    BONE_TOKEN_DECREASES,
    BONE_TOKEN_BREAK,
    BONE_TOKEN_CONTINUE,
    BONE_TOKEN_FAIL,
    BONE_TOKEN_TRY,
    BONE_TOKEN_RECOVER,
    BONE_TOKEN_FAILS,
    BONE_TOKEN_IS,
    /* The last keyword: word tokens are BONE_TOKEN_IDENTIFIER..BONE_TOKEN_WHEN. */
    BONE_TOKEN_WHEN,

    BONE_TOKEN_LEFT_PAREN,
    BONE_TOKEN_RIGHT_PAREN,
    BONE_TOKEN_LEFT_BRACE,
    BONE_TOKEN_RIGHT_BRACE,
    BONE_TOKEN_LEFT_BRACKET,
    BONE_TOKEN_RIGHT_BRACKET,
    BONE_TOKEN_LESS,
    BONE_TOKEN_GREATER,
    BONE_TOKEN_LESS_EQUAL,
    BONE_TOKEN_GREATER_EQUAL,
    BONE_TOKEN_EQUAL,
    BONE_TOKEN_EQUAL_EQUAL,
    BONE_TOKEN_BANG,
    BONE_TOKEN_BANG_EQUAL,
    BONE_TOKEN_PLUS,
    BONE_TOKEN_MINUS,
    BONE_TOKEN_STAR,
    BONE_TOKEN_SLASH,
    BONE_TOKEN_PERCENT,
    BONE_TOKEN_PLUS_EQUAL,
    BONE_TOKEN_MINUS_EQUAL,
    BONE_TOKEN_STAR_EQUAL,
    BONE_TOKEN_SLASH_EQUAL,
    BONE_TOKEN_PERCENT_EQUAL,
    BONE_TOKEN_AMP_AMP,
    BONE_TOKEN_PIPE_PIPE,
    BONE_TOKEN_DOT,
    BONE_TOKEN_COMMA,
    BONE_TOKEN_COLON,
    BONE_TOKEN_AT,
    BONE_TOKEN_ARROW,
    BONE_TOKEN_FAT_ARROW,
    /* `..`, between the bounds of a range in `for` and the quantifiers. */
    BONE_TOKEN_DOT_DOT,
    /* `..=`, between the bounds of a closed range pattern. */
    BONE_TOKEN_DOT_DOT_EQUAL,
    /* `|`, between the alternatives of a pattern. */
    BONE_TOKEN_PIPE,
} BoneTokenKind;

typedef struct {
    BoneTokenKind kind;
    BoneSpan span;
} BoneToken;

typedef struct {
    BoneToken *items;
    size_t count;
    size_t capacity;
} BoneTokens;

bool bone_token_is_trivia(BoneTokenKind kind);
const char *bone_token_kind_name(BoneTokenKind kind);
bool bone_token_text_equal(const BoneSource *source, BoneToken token, const char *text);

#endif
