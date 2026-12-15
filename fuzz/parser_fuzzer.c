#include "bone/lexer.h"
#include "bone/parser.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 262144 || size == SIZE_MAX) return 0;
    char *text = malloc(size + 1);
    if (text == NULL) return 0;
    for (size_t index = 0; index < size; ++index) {
        text[index] = data[index] == 0 ? (char)0xff : (char)data[index];
    }
    text[size] = '\0';

    BoneSource source;
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    BoneSyntaxTree syntax;
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    bone_syntax_tree_init(&syntax);
    bool loaded = bone_source_from_text(&source, "fuzz.bone", text);
    if (loaded && bone_lex(&source, &tokens, &diagnostics)) {
        (void)bone_parse(&source, &tokens, &syntax, &diagnostics);
    }
    bone_syntax_tree_free(&syntax);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    if (loaded) bone_source_free(&source);
    free(text);
    return 0;
}
