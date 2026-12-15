#ifndef BONE_DECLARATION_INDEX_H
#define BONE_DECLARATION_INDEX_H

#include "bone/hir.h"
#include "bone/package.h"
#include "bone/token.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * The top-level declarations of a checked package, read from each file's
 * canonically formatted text (the author's text when the formatter declines),
 * with their semantic identity, kind, name, spans and normalized text. Shared
 * by `bone contracts`, `bone diff`, `bone show` and `bone patch`.
 */

/* Growable NUL-terminated text; failed records exhaustion and stops appends. */
typedef struct {
    char *text;
    size_t length;
    size_t capacity;
    bool failed;
} BoneText;

void bone_text_append(BoneText *text, const char *bytes, size_t length);
void bone_text_append_string(BoneText *text, const char *string);
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void bone_text_appendf(BoneText *text, const char *format, ...);
/* Makes text non-NULL (possibly empty); false when any append failed. */
bool bone_text_finish(BoneText *text);
void bone_text_free(BoneText *text);

typedef struct {
    /* Borrowed from the package. */
    const char *path;
    /* The view text: formatter output, or the author's text as a fallback. */
    BoneSource source;
    bool source_live;
    bool formatted;
    BoneTokens tokens;
    BoneSyntaxTree tree;
    /* Owned module path with whitespace and comments removed. */
    char *module;
} BoneIndexFile;

typedef struct {
    size_t file;
    size_t item;
    BoneItemKind kind;
    /* Borrowed from the file. */
    const char *module;
    /* Owned; test names keep their quotes. */
    char *name;
    /* Owned @stable token without quotes, or NULL. */
    char *stable;
    bool is_public;
    bool is_entrypoint;
    bool has_id;
    BoneSemanticId id;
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
} BoneIndexDeclaration;

typedef struct BoneDeclarationIndex {
    BoneIndexFile *files;
    size_t file_count;
    BoneIndexDeclaration *declarations;
    size_t declaration_count;
    BoneSpan *holes;
    size_t hole_count;
    size_t hole_capacity;
} BoneDeclarationIndex;

void bone_declaration_index_init(BoneDeclarationIndex *index);
void bone_declaration_index_free(BoneDeclarationIndex *index);

/*
 * Builds the index of a successfully parsed and checked package. hir may be
 * NULL, in which case no declaration has an identity. Returns false only when
 * memory runs out; the index is then left empty.
 */
bool bone_declaration_index_build(
    BoneDeclarationIndex *index,
    const BonePackage *package,
    const BoneHirModule *hir
);

const char *bone_declaration_kind_word(BoneItemKind kind);

/* Owned name of a parsed item as the index spells it (tests keep quotes). */
char *bone_declaration_item_name(const BoneSource *source, const BoneSyntaxItem *item);
/* Owned @stable token of a parsed item without quotes; empty when absent. */
char *bone_declaration_item_stable(const BoneSource *source, const BoneSyntaxItem *item);

const BoneSyntaxItem *bone_declaration_item(
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *declaration
);

/* Index of the first token that starts at or after offset. */
size_t bone_declaration_token_at(const BoneTokens *tokens, size_t offset);
bool bone_declaration_is_doc_comment(const BoneSource *source, BoneToken token);
/* True when offset lies inside one of the declaration's implementation bodies. */
bool bone_declaration_in_body(
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *declaration,
    size_t offset
);

/* Appends "sem:1:<32 hex>". */
void bone_declaration_append_id(BoneText *text, BoneSemanticId id);
/* Appends "<module>::<name>". */
void bone_declaration_append_path(BoneText *text, const BoneIndexDeclaration *declaration);
/* Appends "// <kind> <module::name>  <sem id>  base fp:<16 hex>\n". */
void bone_declaration_append_header(BoneText *text, const BoneIndexDeclaration *declaration);

/*
 * Resolves a target: "[kind ]module.path::name", "stable:<token>" or
 * "sem:1:<hex>". Writes up to capacity matching declaration indexes and
 * returns the total number of matches.
 */
size_t bone_declaration_resolve(
    const BoneDeclarationIndex *index,
    const char *target,
    size_t *matches,
    size_t capacity
);
/* Appends one "  <kind> <module::name>  <sem id>" line per plausible
   candidate for a target that resolved to no declaration. */
void bone_declaration_append_candidates(
    BoneText *text,
    const BoneDeclarationIndex *index,
    const char *target
);
/*
 * Appends why a target resolved to count declarations rather than one (count
 * as bone_declaration_resolve returned it, with up to capacity matches): no
 * match, with plausible candidates, or an ambiguous match, with each one.
 */
void bone_declaration_append_unresolved(
    BoneText *text,
    const BoneDeclarationIndex *index,
    const char *target,
    const size_t *matches,
    size_t count,
    size_t capacity
);

#endif
