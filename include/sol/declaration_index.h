#ifndef SOL_DECLARATION_INDEX_H
#define SOL_DECLARATION_INDEX_H

#include "sol/hir.h"
#include "sol/package.h"
#include "sol/token.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * The top-level declarations of a checked package, read from each file's
 * canonically formatted text (the author's text when the formatter declines),
 * with their semantic identity, kind, name, spans and normalized text. Shared
 * by `sol contracts`, `sol diff`, `sol show` and `sol patch`.
 */

/* Growable NUL-terminated text; failed records exhaustion and stops appends. */
typedef struct {
    char *text;
    size_t length;
    size_t capacity;
    bool failed;
} SolText;

void sol_text_append(SolText *text, const char *bytes, size_t length);
void sol_text_append_string(SolText *text, const char *string);
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void sol_text_appendf(SolText *text, const char *format, ...);
/* Makes text non-NULL (possibly empty); false when any append failed. */
bool sol_text_finish(SolText *text);
void sol_text_free(SolText *text);

typedef struct {
    /* Borrowed from the package. */
    const char *path;
    /* The view text: formatter output, or the author's text as a fallback. */
    SolSource source;
    bool source_live;
    bool formatted;
    SolTokens tokens;
    SolSyntaxTree tree;
    /* Owned module path with whitespace and comments removed. */
    char *module;
} SolIndexFile;

typedef struct {
    size_t file;
    size_t item;
    SolItemKind kind;
    /* Borrowed from the file. */
    const char *module;
    /* Owned; test names keep their quotes. */
    char *name;
    /* Owned @stable token without quotes, or NULL. */
    char *stable;
    bool is_public;
    bool is_entrypoint;
    bool has_id;
    SolSemanticId id;
    /* Byte range in the file's view text; start includes attached `///` lines. */
    size_t start;
    size_t end;
    /* Start of the declaration proper, after its doc comments. */
    size_t code_start;
    /* Implementation bodies inside the range, as indexes into the hole array. */
    size_t first_hole;
    size_t hole_count;
    /* Owned normalized declaration text (the range plus a final newline). */
    char *text;
    size_t text_length;
    /* First 16 hex digits of SHA-256 over text. */
    char fingerprint[17];
} SolIndexDeclaration;

typedef struct SolDeclarationIndex {
    SolIndexFile *files;
    size_t file_count;
    SolIndexDeclaration *declarations;
    size_t declaration_count;
    SolSpan *holes;
    size_t hole_count;
    size_t hole_capacity;
} SolDeclarationIndex;

void sol_declaration_index_init(SolDeclarationIndex *index);
void sol_declaration_index_free(SolDeclarationIndex *index);

/*
 * Builds the index of a successfully parsed and checked package. hir may be
 * NULL, in which case no declaration has an identity. Returns false only when
 * memory runs out; the index is then left empty.
 */
bool sol_declaration_index_build(
    SolDeclarationIndex *index,
    const SolPackage *package,
    const SolHirModule *hir
);

const char *sol_declaration_kind_word(SolItemKind kind);
/* Parses a kind word; false when word (of length length) names no kind. */
bool sol_declaration_kind_parse(const char *word, size_t length, SolItemKind *kind);

/* Owned name of a parsed item as the index spells it (tests keep quotes). */
char *sol_declaration_item_name(const SolSource *source, const SolSyntaxItem *item);
/* Owned @stable token of a parsed item without quotes; empty when absent. */
char *sol_declaration_item_stable(const SolSource *source, const SolSyntaxItem *item);

const SolSyntaxItem *sol_declaration_item(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration
);

/* Index of the first token that starts at or after offset. */
size_t sol_declaration_token_at(const SolTokens *tokens, size_t offset);
bool sol_declaration_is_doc_comment(const SolSource *source, SolToken token);
/* True when offset lies inside one of the declaration's implementation bodies. */
bool sol_declaration_in_body(
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration,
    size_t offset
);

/* Appends "sem:1:<32 hex>". */
void sol_declaration_append_id(SolText *text, SolSemanticId id);
/* Appends "<module>::<name>". */
void sol_declaration_append_path(SolText *text, const SolIndexDeclaration *declaration);
/* Appends "// <kind> <module::name>  <sem id>  base fp:<16 hex>\n". */
void sol_declaration_append_header(SolText *text, const SolIndexDeclaration *declaration);

/*
 * Resolves a target: "[kind ]module.path::name", "stable:<token>" or
 * "sem:1:<hex>". Writes up to capacity matching declaration indexes and
 * returns the total number of matches.
 */
size_t sol_declaration_resolve(
    const SolDeclarationIndex *index,
    const char *target,
    size_t *matches,
    size_t capacity
);
/* Appends one "  <kind> <module::name>  <sem id>" line per plausible
   candidate for a target that resolved to no declaration. */
void sol_declaration_append_candidates(
    SolText *text,
    const SolDeclarationIndex *index,
    const char *target
);

#endif
