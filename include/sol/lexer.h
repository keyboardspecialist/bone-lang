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

#endif
