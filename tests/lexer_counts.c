/*
 * Prints how many tokens of each kind the C lexer finds in a file, in the
 * format of examples/lexer: one `kind count` line per kind. The kinds group
 * the lexer's token kinds as the example does. tests/lexer_example.py
 * compares the two.
 *
 *     bone_lexer_counts <file.bone>
 */

#include "bone/lexer.h"

#include <stdio.h>
#include <stdlib.h>

enum { WHITESPACE, NEWLINE, COMMENT, IDENTIFIER, KEYWORD, INTEGER, CHARACTER, TEXT, PUNCTUATION,
    INVALID, KINDS };

static const char *const NAMES[KINDS] = {
    "whitespace", "newline", "comment", "identifier", "keyword", "integer", "character", "text",
    "punctuation", "invalid",
};

static int group(BoneTokenKind kind) {
    switch (kind) {
        case BONE_TOKEN_WHITESPACE: return WHITESPACE;
        case BONE_TOKEN_NEWLINE: return NEWLINE;
        case BONE_TOKEN_LINE_COMMENT:
        case BONE_TOKEN_BLOCK_COMMENT: return COMMENT;
        case BONE_TOKEN_IDENTIFIER: return IDENTIFIER;
        case BONE_TOKEN_INTEGER: return INTEGER;
        case BONE_TOKEN_CHARACTER: return CHARACTER;
        case BONE_TOKEN_STRING: return TEXT;
        case BONE_TOKEN_INVALID: return INVALID;
        default: return kind > BONE_TOKEN_IDENTIFIER && kind <= BONE_TOKEN_WHEN
            ? KEYWORD : PUNCTUATION;
    }
}

static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    size_t capacity = 4096;
    size_t length = 0;
    char *text = malloc(capacity);
    size_t read;
    while (text != NULL && (read = fread(text + length, 1, capacity - length - 1, file)) > 0) {
        length += read;
        if (capacity - length - 1 == 0) {
            char *larger = realloc(text, capacity * 2);
            if (larger == NULL) free(text);
            text = larger;
            capacity *= 2;
        }
    }
    fclose(file);
    if (text != NULL) text[length] = '\0';
    return text;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: bone_lexer_counts <file.bone>\n", stderr);
        return 2;
    }
    char *text = read_file(argv[1]);
    BoneSource source;
    if (text == NULL || !bone_source_from_text(&source, argv[1], text)) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        free(text);
        return 1;
    }
    free(text);
    BoneTokens tokens;
    BoneDiagnostics diagnostics;
    bone_tokens_init(&tokens);
    bone_diagnostics_init(&diagnostics);
    long counts[KINDS] = {0};
    bool lexed = bone_lex(&source, &tokens, &diagnostics);
    for (size_t index = 0; lexed && index < tokens.count; ++index) {
        if (tokens.items[index].kind != BONE_TOKEN_EOF) ++counts[group(tokens.items[index].kind)];
    }
    for (int kind = 0; lexed && kind < KINDS; ++kind) printf("%s %ld\n", NAMES[kind], counts[kind]);
    bone_diagnostics_free(&diagnostics);
    bone_tokens_free(&tokens);
    bone_source_free(&source);
    return lexed ? 0 : 1;
}
