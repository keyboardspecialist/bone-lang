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
    /*
     * Owned, NUL-terminated message when a target does not name exactly one
     * declaration; nothing else is set then. NULL otherwise.
     */
    char *unresolved;
};

typedef struct BoneContractView BoneContractView;

/*
 * A line to print, as a `//` comment, above a shown declaration: NULL for
 * none. has_clauses says whether the declaration states a `requires`,
 * `ensures` or `fails` clause. The text is borrowed until the next call.
 */
typedef const char *(*BoneContractViewNote)(void *context,
    const BoneIndexDeclaration *declaration, bool has_clauses);

/*
 * What the view shows. It starts from a set of declarations: the named
 * targets (as bone_declaration_resolve accepts them) when there are any, else
 * every declaration with all, else the public ones. It then adds, until
 * nothing changes, every type, capability or trait declaration named in the
 * text shown of a declaration already in it, every function called there (so
 * in a signature, `requires`, `ensures` or `fails`, never in a body), and
 * every implementation whose trait and target type are both shown. With
 * calls, what the targets' own bodies name and call is added too, one level:
 * those declarations bring their contracts' dependencies but not their
 * bodies' calls.
 */
typedef struct {
    bool all;
    const char *const *targets;
    size_t target_count;
    bool calls;
    /* Precede each declaration by its target header comment: kind,
       module::name, semantic ID and fingerprint. */
    bool headers;
    /* Optional line above each declaration. */
    BoneContractViewNote note;
    void *context;
} BoneContractViewOptions;

void bone_contract_view_init(BoneContractView *view);
void bone_contract_view_free(BoneContractView *view);

/*
 * Renders the view of a successfully parsed and checked package from its
 * declaration index (see bone/declaration_index.h) into an initialized view.
 * Returns false only when memory runs out; the view is then left empty.
 */
bool bone_contract_view_render(
    const BoneDeclarationIndex *index,
    const BonePackage *package,
    const BoneContractViewOptions *options,
    BoneContractView *view
);

#endif
