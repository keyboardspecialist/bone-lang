#ifndef SOL_LEXER_H
#define SOL_LEXER_H

#include "sol/diagnostic.h"
#include "sol/token.h"

#include <stdbool.h>
#include <stdint.h>

void sol_tokens_init(SolTokens *tokens);
void sol_tokens_free(SolTokens *tokens);
bool sol_lex(
    const SolSource *source,
    SolTokens *tokens,
    SolDiagnostics *diagnostics
);
/* Decodes an integer literal span: decimal digits with optional '_' separators.
   Returns false when the span is not such a literal or its value exceeds Int64. */
bool sol_integer_literal_value(
    const SolSource *source,
    SolSpan span,
    int64_t *value
);
/* Decodes a negated integer literal: `negation` is a unary minus expression
   whose operand is the literal at `literal`, written directly after the `-`
   (whitespace aside, no parentheses). Yields the negated value, so the
   magnitude 9223372036854775808 is admitted here and only here. */
bool sol_negated_integer_literal_value(
    const SolSource *source,
    SolSpan negation,
    SolSpan literal,
    int64_t *value
);
/* Decodes an integer literal pattern: a literal, or `-` and a literal. */
bool sol_integer_pattern_value(
    const SolSource *source,
    SolSpan span,
    int64_t *value
);
/* Whether two text literal spans, quotes included, decode to the same text. */
bool sol_text_literals_equal(
    const SolSource *source,
    SolSpan left,
    SolSpan right
);

#endif
