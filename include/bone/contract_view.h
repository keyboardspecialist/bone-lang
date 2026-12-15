#ifndef BONE_CONTRACT_VIEW_H
#define BONE_CONTRACT_VIEW_H

#include "bone/declaration_index.h"
#include "bone/package.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * The compact contract view of a package: each file's module line followed by
 * its declarations in source order with implementations removed. Declaration
 * text is taken by span from the canonically formatted source (the author's
 * text when the formatter declines); ordinary comments are dropped and `///`
 * comment lines are kept.
 */
struct BoneContractView {
    /* Owned, NUL-terminated view text; empty when nothing is shown. */
    char *text;
    size_t length;
    size_t capacity;
    /* Total bytes of the package's source files. */
    size_t source_bytes;
    /* Public top-level functions, and those with at least one clause of each kind. */
    size_t public_functions;
    size_t public_functions_with_requires;
    size_t public_functions_with_ensures;
    size_t public_functions_with_fails;
    /*
     * Owned, NUL-terminated `--stats` lines naming the public functions with
     * no postcondition and the conditions that say nothing, among the
     * functions shown (bone/contract_vacuity.h); empty when there are none.
     */
    char *findings;
};

typedef struct BoneContractView BoneContractView;

void bone_contract_view_init(BoneContractView *view);
void bone_contract_view_free(BoneContractView *view);

/*
 * Renders the view of a successfully parsed and checked package. With all
 * false, only public declarations are shown, plus every non-public type,
 * capability or trait declaration they refer to (transitively), and
 * implementations whose trait and target type are both visible. Returns false
 * only when memory runs out; the view is then left empty.
 */
bool bone_contract_view_render(
    const BonePackage *package,
    bool all,
    BoneContractView *view
);

/*
 * Renders the same view from a declaration index of the package (see
 * bone/declaration_index.h). With targets, each declaration is preceded by its
 * target header comment: kind, module::name, semantic ID and fingerprint.
 */
bool bone_contract_view_render_index(
    const BoneDeclarationIndex *index,
    const BonePackage *package,
    bool all,
    bool targets,
    BoneContractView *view
);

/*
 * A line to print, as a `//` comment, above a shown declaration: NULL for
 * none. has_clauses says whether the declaration states a `requires`,
 * `ensures` or `fails` clause. The text is borrowed until the next call.
 */
typedef const char *(*BoneContractViewNote)(void *context,
    const BoneIndexDeclaration *declaration, bool has_clauses);

/* As bone_contract_view_render_index, with a note above each declaration. */
bool bone_contract_view_render_noted(
    const BoneDeclarationIndex *index,
    const BonePackage *package,
    bool all,
    bool targets,
    BoneContractViewNote note,
    void *context,
    BoneContractView *view
);

#endif
