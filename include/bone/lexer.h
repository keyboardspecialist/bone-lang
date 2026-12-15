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
/* Decodes an integer literal span: decimal digits with optional '_' separators.
   Returns false when the span is not such a literal or its value exceeds Int64. */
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
/* Whether two text literal spans, quotes included, decode to the same text. */
bool bone_text_literals_equal(
    const BoneSource *source,
    BoneSpan left,
    BoneSpan right
);

#endif
