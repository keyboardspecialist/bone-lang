#include "sol/contract_diff.h"

#include "sol/parser.h"
#include "sol/token.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* An ordered list of owned strings, compared as a set or a sequence. */
typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} SolStrings;

/* The comparable facets of one declaration, all normalized single-line text. */
typedef struct {
    char *header;
    /* The interface a capability implements, or empty. */
    char *implements;
    char *signature;
    char *attributes;
    char *representation;
    char *predicate;
    SolStrings effects;
    SolStrings authority;
    SolStrings requires;
    SolStrings ensures;
    /* The measure of a recursive function. */
    SolStrings decreases;
    /* The lines of the `fails` clause, and the E of each `fails<E>` effect. */
    SolStrings fails;
    SolStrings error_types;
    /* Those `fails` lines that are guards, in the order they are tried. */
    SolStrings guards;
    SolStrings shape;
    /* The name of each shape entry: field, variant, operation or method. */
    SolStrings shape_names;
    char *docs;
    char *surface;
    char *body;
    bool failed;
} SolSurface;

typedef struct {
    const SolDeclarationIndex *index;
    const SolIndexDeclaration *declaration;
    const SolIndexFile *file;
    const SolSyntaxItem *item;
    SolSurface *surface;
} SolSurfaceBuilder;

static void sol_strings_add(SolSurface *surface, SolStrings *list, char *item) {
    if (item == NULL) {
        surface->failed = true;
        return;
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        char **grown = capacity > SIZE_MAX / sizeof(*grown)
            ? NULL : realloc(list->items, capacity * sizeof(*grown));
        if (grown == NULL) {
            free(item);
            surface->failed = true;
            return;
        }
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = item;
}

static void sol_strings_free(SolStrings *list) {
    for (size_t index = 0; index < list->count; ++index) free(list->items[index]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static bool sol_strings_contains(const SolStrings *list, const char *item) {
    for (size_t index = 0; index < list->count; ++index) {
        if (strcmp(list->items[index], item) == 0) return true;
    }
    return false;
}

static bool sol_strings_same_sequence(const SolStrings *left, const SolStrings *right) {
    if (left->count != right->count) return false;
    for (size_t index = 0; index < left->count; ++index) {
        if (strcmp(left->items[index], right->items[index]) != 0) return false;
    }
    return true;
}

static void sol_surface_free(SolSurface *surface) {
    free(surface->header);
    free(surface->implements);
    free(surface->signature);
    free(surface->attributes);
    free(surface->representation);
    free(surface->predicate);
    sol_strings_free(&surface->effects);
    sol_strings_free(&surface->authority);
    sol_strings_free(&surface->requires);
    sol_strings_free(&surface->ensures);
    sol_strings_free(&surface->decreases);
    sol_strings_free(&surface->fails);
    sol_strings_free(&surface->error_types);
    sol_strings_free(&surface->guards);
    sol_strings_free(&surface->shape);
    sol_strings_free(&surface->shape_names);
    free(surface->docs);
    free(surface->surface);
    free(surface->body);
    memset(surface, 0, sizeof(*surface));
}

static bool sol_diff_trivia(SolTokenKind kind) {
    return kind == SOL_TOKEN_WHITESPACE || kind == SOL_TOKEN_NEWLINE
        || kind == SOL_TOKEN_LINE_COMMENT || kind == SOL_TOKEN_BLOCK_COMMENT;
}

static bool sol_diff_skipped(const SolSurfaceBuilder *builder, SolToken token, bool skip_bodies) {
    return sol_diff_trivia(token.kind)
        || (skip_bodies && sol_declaration_in_body(builder->index, builder->declaration,
            token.span.start));
}

/*
 * Joins the significant tokens in [from, to) into one line: a single space
 * where the source had any whitespace, none just inside brackets, and no
 * trailing comma before a closing bracket. Comments are dropped.
 */
static char *sol_diff_collapse(
    const SolSurfaceBuilder *builder,
    size_t from,
    size_t to,
    bool skip_bodies
) {
    const SolTokens *tokens = &builder->file->tokens;
    const char *source = builder->file->source.text;
    SolText text = {0};
    bool gap = false;
    bool have_previous = false;
    SolTokenKind previous = SOL_TOKEN_EOF;
    for (size_t index = sol_declaration_token_at(tokens, from); index < tokens->count; ++index) {
        SolToken token = tokens->items[index];
        if (token.kind == SOL_TOKEN_EOF || token.span.start >= to) break;
        if (sol_diff_skipped(builder, token, skip_bodies)) {
            gap = true;
            continue;
        }
        if (token.kind == SOL_TOKEN_COMMA) {
            size_t next = index + 1;
            while (next < tokens->count && tokens->items[next].kind != SOL_TOKEN_EOF
                && tokens->items[next].span.start < to
                && sol_diff_skipped(builder, tokens->items[next], skip_bodies)) ++next;
            SolTokenKind following = next < tokens->count
                && tokens->items[next].span.start < to
                ? tokens->items[next].kind : SOL_TOKEN_EOF;
            if (following == SOL_TOKEN_RIGHT_PAREN || following == SOL_TOKEN_RIGHT_BRACKET
                || following == SOL_TOKEN_RIGHT_BRACE || following == SOL_TOKEN_GREATER
                || following == SOL_TOKEN_EOF) {
                gap = true;
                continue;
            }
        }
        if (have_previous && gap && previous != SOL_TOKEN_LEFT_PAREN
            && previous != SOL_TOKEN_LEFT_BRACKET && token.kind != SOL_TOKEN_RIGHT_PAREN
            && token.kind != SOL_TOKEN_RIGHT_BRACKET) {
            sol_text_append(&text, " ", 1);
        }
        sol_text_append(&text, source + token.span.start, token.span.end - token.span.start);
        previous = token.kind;
        have_previous = true;
        gap = false;
    }
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return NULL;
    }
    return text.text;
}

static char *sol_diff_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static char *sol_diff_prefixed(const char *prefix, char *text) {
    if (text == NULL) return NULL;
    if (prefix == NULL) return text;
    SolText joined = {0};
    sol_text_append_string(&joined, prefix);
    sol_text_append_string(&joined, ": ");
    sol_text_append_string(&joined, text);
    free(text);
    if (!sol_text_finish(&joined)) {
        sol_text_free(&joined);
        return NULL;
    }
    return joined.text;
}

/* Finds the first token of kind at bracket depth zero in [from, to). */
static bool sol_diff_find(
    const SolSurfaceBuilder *builder,
    size_t from,
    size_t to,
    SolTokenKind kind,
    bool track_angles,
    SolToken *found
) {
    const SolTokens *tokens = &builder->file->tokens;
    int depth = 0;
    for (size_t index = sol_declaration_token_at(tokens, from); index < tokens->count; ++index) {
        SolToken token = tokens->items[index];
        if (token.kind == SOL_TOKEN_EOF || token.span.start >= to) break;
        if (sol_diff_trivia(token.kind)) continue;
        if (depth == 0 && token.kind == kind) {
            *found = token;
            return true;
        }
        if (token.kind == SOL_TOKEN_LEFT_PAREN || token.kind == SOL_TOKEN_LEFT_BRACKET
            || token.kind == SOL_TOKEN_LEFT_BRACE
            || (track_angles && token.kind == SOL_TOKEN_LESS)) ++depth;
        if (token.kind == SOL_TOKEN_RIGHT_PAREN || token.kind == SOL_TOKEN_RIGHT_BRACKET
            || token.kind == SOL_TOKEN_RIGHT_BRACE
            || (track_angles && token.kind == SOL_TOKEN_GREATER)) --depth;
    }
    return false;
}

/* End of a parameter list that opens at open, or open's end when unbalanced. */
static size_t sol_diff_parameters_end(const SolSurfaceBuilder *builder, SolToken open) {
    const SolTokens *tokens = &builder->file->tokens;
    int depth = 0;
    for (size_t index = sol_declaration_token_at(tokens, open.span.start);
         index < tokens->count; ++index) {
        SolToken token = tokens->items[index];
        if (token.kind == SOL_TOKEN_EOF) break;
        if (token.kind == SOL_TOKEN_LEFT_PAREN) ++depth;
        if (token.kind == SOL_TOKEN_RIGHT_PAREN && --depth == 0) return token.span.end;
    }
    return open.span.end;
}

/* Generic parameters, parameters with access modes, and the result type. */
static char *sol_diff_function_signature(
    const SolSurfaceBuilder *builder,
    SolSpan name,
    SolSpan return_type,
    size_t end
) {
    SolToken open;
    if (!sol_diff_find(builder, name.end, end, SOL_TOKEN_LEFT_PAREN, true, &open)) {
        return sol_diff_collapse(builder, name.end, name.end, false);
    }
    size_t signature_end = sol_diff_parameters_end(builder, open);
    if (return_type.end > signature_end && return_type.end <= end) {
        signature_end = return_type.end;
    }
    return sol_diff_collapse(builder, name.end, signature_end, false);
}

static void sol_diff_effects(
    SolSurfaceBuilder *builder,
    SolEffectId first,
    bool has_clause,
    const char *prefix
) {
    const SolSyntaxTree *tree = &builder->file->tree;
    if (!has_clause) {
        sol_strings_add(builder->surface, &builder->surface->effects,
            sol_diff_prefixed(prefix, sol_diff_copy("(no effects clause)", 19)));
        return;
    }
    size_t steps = 0;
    for (SolEffectId effect = first; effect != SOL_AST_NONE && effect < tree->effect_count
         && steps++ < tree->effect_count; effect = tree->effects[effect].next) {
        SolSpan span = tree->effects[effect].span;
        /* What a declaration can fail with is compared as its own facet. */
        if (tree->effects[effect].is_fails
            && tree->effects[effect].error_type < tree->type_count) {
            SolSpan type = tree->types[tree->effects[effect].error_type].span;
            sol_strings_add(builder->surface, &builder->surface->error_types,
                sol_diff_prefixed(prefix,
                    sol_diff_collapse(builder, type.start, type.end, false)));
            continue;
        }
        sol_strings_add(builder->surface, &builder->surface->effects,
            sol_diff_prefixed(prefix, sol_diff_collapse(builder, span.start, span.end, false)));
    }
}

static void sol_diff_authority(SolSurfaceBuilder *builder, SolParameterId first, const char *prefix) {
    const SolSyntaxTree *tree = &builder->file->tree;
    size_t steps = 0;
    for (SolParameterId parameter = first;
         parameter != SOL_AST_NONE && parameter < tree->parameter_count
             && steps++ < tree->parameter_count;
         parameter = tree->parameters[parameter].next) {
        const SolParameter *entry = &tree->parameters[parameter];
        if (entry->type_id == SOL_AST_NONE || entry->type_id >= tree->type_count
            || !tree->types[entry->type_id].is_capability) continue;
        sol_strings_add(builder->surface, &builder->surface->authority,
            sol_diff_prefixed(prefix,
                sol_diff_collapse(builder, entry->name.start, entry->type.end, false)));
    }
}

static void sol_diff_contracts(
    SolSurfaceBuilder *builder,
    SolContractClauseId first,
    const char *prefix
) {
    const SolSyntaxTree *tree = &builder->file->tree;
    size_t steps = 0;
    for (SolContractClauseId clause = first;
         clause != SOL_AST_NONE && clause < tree->contract_clause_count
             && steps++ < tree->contract_clause_count;
         clause = tree->contract_clauses[clause].next) {
        SolContractClauseKind kind = tree->contract_clauses[clause].kind;
        SolStrings *list = kind == SOL_CONTRACT_REQUIRES ? &builder->surface->requires
            : kind == SOL_CONTRACT_FAILS ? &builder->surface->fails
            : kind == SOL_CONTRACT_DECREASES ? &builder->surface->decreases
            : &builder->surface->ensures;
        size_t inner = 0;
        for (SolContractConditionId condition = tree->contract_clauses[clause].first_condition;
             condition != SOL_AST_NONE && condition < tree->contract_condition_count
                 && inner++ < tree->contract_condition_count;
             condition = tree->contract_conditions[condition].next) {
            SolSpan span = tree->contract_conditions[condition].span;
            sol_strings_add(builder->surface, list, sol_diff_prefixed(prefix,
                sol_diff_collapse(builder, span.start, span.end, false)));
            if (kind == SOL_CONTRACT_FAILS
                && tree->contract_conditions[condition].error != SOL_AST_NONE) {
                sol_strings_add(builder->surface, &builder->surface->guards,
                    sol_diff_prefixed(prefix,
                        sol_diff_collapse(builder, span.start, span.end, false)));
            }
        }
    }
}

static char *sol_diff_span_name(const SolSurfaceBuilder *builder, SolSpan span) {
    return sol_diff_collapse(builder, span.start, span.end, false);
}

static void sol_diff_members(SolSurfaceBuilder *builder) {
    const SolSyntaxTree *tree = &builder->file->tree;
    const SolSyntaxItem *item = builder->item;
    SolSurface *surface = builder->surface;
    if (item->kind == SOL_ITEM_CAPABILITY) {
        size_t steps = 0;
        for (SolCapabilityMemberId member = item->first_member;
             member != SOL_AST_NONE && member < tree->capability_member_count
                 && steps++ < tree->capability_member_count;
             member = tree->capability_members[member].next) {
            const SolCapabilityMember *entry = &tree->capability_members[member];
            char *name = sol_diff_span_name(builder, entry->name);
            if (name == NULL) {
                surface->failed = true;
                return;
            }
            sol_strings_add(surface, &surface->shape,
                sol_diff_collapse(builder, entry->span.start, entry->span.end, true));
            sol_diff_effects(builder, entry->first_effect, entry->has_effect_clause, name);
            sol_diff_authority(builder, entry->first_parameter, name);
            sol_diff_contracts(builder, entry->first_contract, name);
            sol_strings_add(surface, &surface->shape_names, name);
        }
        return;
    }
    size_t steps = 0;
    for (SolTraitMethodId method = item->first_trait_method;
         method != SOL_AST_NONE && method < tree->trait_method_count
             && steps++ < tree->trait_method_count;
         method = tree->trait_methods[method].next) {
        const SolTraitMethod *entry = &tree->trait_methods[method];
        char *name = sol_diff_span_name(builder, entry->name);
        if (name == NULL) {
            surface->failed = true;
            return;
        }
        sol_strings_add(surface, &surface->shape,
            sol_diff_collapse(builder, entry->span.start, entry->span.end, true));
        sol_diff_effects(builder, entry->first_effect, entry->has_effect_clause, name);
        sol_diff_authority(builder, entry->first_parameter, name);
        sol_diff_contracts(builder, entry->first_contract, name);
        sol_strings_add(surface, &surface->shape_names, name);
    }
}

static void sol_diff_type_shape(SolSurfaceBuilder *builder) {
    const SolSyntaxItem *item = builder->item;
    const SolSyntaxTree *tree = &builder->file->tree;
    SolSurface *surface = builder->surface;
    size_t end = builder->declaration->end;
    if (item->kind == SOL_ITEM_RECORD) {
        size_t steps = 0;
        for (SolFieldId field = item->first_field;
             field != SOL_AST_NONE && field < tree->field_count && steps++ < tree->field_count;
             field = tree->fields[field].next) {
            SolSpan span = tree->fields[field].span;
            sol_strings_add(surface, &surface->shape,
                sol_diff_collapse(builder, span.start, span.end, false));
            sol_strings_add(surface, &surface->shape_names,
                sol_diff_span_name(builder, tree->fields[field].name));
        }
    } else if (item->kind == SOL_ITEM_ENUM) {
        size_t steps = 0;
        for (SolVariantId variant = item->first_variant;
             variant != SOL_AST_NONE && variant < tree->variant_count
                 && steps++ < tree->variant_count;
             variant = tree->variants[variant].next) {
            SolSpan span = tree->variants[variant].span;
            sol_strings_add(surface, &surface->shape,
                sol_diff_collapse(builder, span.start, span.end, false));
            sol_strings_add(surface, &surface->shape_names,
                sol_diff_span_name(builder, tree->variants[variant].name));
        }
    } else if (item->kind == SOL_ITEM_TYPE) {
        SolToken equal;
        SolToken where;
        size_t start = sol_diff_find(builder, item->name.end, end, SOL_TOKEN_EQUAL, true, &equal)
            ? equal.span.end : item->name.end;
        bool refined = sol_diff_find(builder, start, end, SOL_TOKEN_WHERE, false, &where);
        surface->representation = sol_diff_collapse(builder, start,
            refined ? where.span.start : end, false);
        surface->predicate = refined
            ? sol_diff_collapse(builder, where.span.end, end, false)
            : sol_diff_copy("(none)", 6);
        if (surface->representation == NULL || surface->predicate == NULL) {
            surface->failed = true;
        }
    }
}

static char *sol_diff_docs(const SolSurfaceBuilder *builder) {
    const SolTokens *tokens = &builder->file->tokens;
    SolText text = {0};
    for (size_t index = sol_declaration_token_at(tokens, builder->declaration->start);
         index < tokens->count; ++index) {
        SolToken token = tokens->items[index];
        if (token.kind == SOL_TOKEN_EOF || token.span.start >= builder->declaration->code_start) {
            break;
        }
        if (!sol_declaration_is_doc_comment(&builder->file->source, token)) continue;
        sol_text_append(&text, builder->file->source.text + token.span.start,
            token.span.end - token.span.start);
        sol_text_append(&text, "\n", 1);
    }
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return NULL;
    }
    return text.text;
}

static char *sol_diff_body(const SolSurfaceBuilder *builder) {
    const SolIndexDeclaration *declaration = builder->declaration;
    const char *source = builder->file->source.text;
    SolText text = {0};
    if (builder->item->kind == SOL_ITEM_TEST) {
        sol_text_append(&text, source + builder->item->name.end,
            declaration->end - builder->item->name.end);
    }
    for (size_t hole = 0; hole < declaration->hole_count; ++hole) {
        SolSpan span = builder->index->holes[declaration->first_hole + hole];
        sol_text_append(&text, source + span.start, span.end - span.start);
        sol_text_append(&text, "\n", 1);
    }
    if (!sol_text_finish(&text)) {
        sol_text_free(&text);
        return NULL;
    }
    return text.text;
}

static bool sol_surface_build(
    SolSurface *surface,
    const SolDeclarationIndex *index,
    const SolIndexDeclaration *declaration
) {
    memset(surface, 0, sizeof(*surface));
    SolSurfaceBuilder builder = {
        .index = index,
        .declaration = declaration,
        .file = &index->files[declaration->file],
        .item = sol_declaration_item(index, declaration),
        .surface = surface,
    };
    const SolSyntaxItem *item = builder.item;
    size_t end = declaration->end;

    SolText attributes = {0};
    if (declaration->is_entrypoint) sol_text_append_string(&attributes, "@entry");
    if (declaration->stable != NULL) {
        if (attributes.length != 0) sol_text_append_string(&attributes, " ");
        sol_text_appendf(&attributes, "@stable(\"%s\")", declaration->stable);
    }
    if (attributes.length == 0) sol_text_append_string(&attributes, "(none)");
    if (sol_text_finish(&attributes)) surface->attributes = attributes.text;
    else sol_text_free(&attributes);

    if (item->kind == SOL_ITEM_FUNCTION) {
        surface->signature = sol_diff_function_signature(&builder, item->name,
            item->return_type, end);
        sol_diff_effects(&builder, item->first_effect, item->has_effect_clause, NULL);
        sol_diff_authority(&builder, item->first_parameter, NULL);
        sol_diff_contracts(&builder, item->first_contract, NULL);
    } else if (item->kind == SOL_ITEM_TEST) {
        surface->header = sol_diff_copy("", 0);
    } else if (item->kind == SOL_ITEM_TYPE) {
        SolToken equal;
        surface->header = sol_diff_find(&builder, item->name.end, end, SOL_TOKEN_EQUAL, true,
            &equal) ? sol_diff_collapse(&builder, item->name.end, equal.span.start, false)
            : sol_diff_copy("", 0);
    } else {
        /* A capability's `: Interface` is its own facet; the header is the
           rest, such as a wrapper's source. */
        size_t header_start = item->name.end;
        if (item->kind == SOL_ITEM_CAPABILITY && item->trait_name.end > item->trait_name.start) {
            surface->implements = sol_diff_copy(builder.file->source.text + item->trait_name.start,
                item->trait_name.end - item->trait_name.start);
            header_start = item->trait_name.end;
        }
        SolToken brace;
        surface->header = sol_diff_find(&builder, header_start, end, SOL_TOKEN_LEFT_BRACE,
            false, &brace) ? sol_diff_collapse(&builder, header_start, brace.span.start, false)
            : sol_diff_copy("", 0);
    }
    if (item->kind == SOL_ITEM_CAPABILITY || item->kind == SOL_ITEM_TRAIT
        || item->kind == SOL_ITEM_IMPLEMENTATION) {
        sol_diff_members(&builder);
    }
    sol_diff_type_shape(&builder);
    if (surface->signature == NULL) surface->signature = sol_diff_copy("", 0);
    if (surface->header == NULL) surface->header = sol_diff_copy("", 0);
    if (surface->implements == NULL) surface->implements = sol_diff_copy("", 0);
    if (surface->representation == NULL) surface->representation = sol_diff_copy("", 0);
    if (surface->predicate == NULL) surface->predicate = sol_diff_copy("", 0);
    surface->docs = sol_diff_docs(&builder);
    surface->surface = sol_diff_collapse(&builder, declaration->code_start,
        item->kind == SOL_ITEM_TEST ? item->name.end : end, true);
    surface->body = sol_diff_body(&builder);
    if (surface->attributes == NULL || surface->signature == NULL || surface->header == NULL
        || surface->implements == NULL
        || surface->representation == NULL || surface->predicate == NULL
        || surface->docs == NULL || surface->surface == NULL || surface->body == NULL) {
        surface->failed = true;
    }
    return !surface->failed;
}

/* ---- Report ---------------------------------------------------------------- */

typedef struct {
    size_t old_index;
    size_t new_index;
    /* The side that names the entry: new when present, else old. */
    const SolIndexDeclaration *key;
} SolDiffPair;

#define SOL_DIFF_NONE SIZE_MAX

typedef struct {
    const SolDeclarationIndex *old_index;
    const SolDeclarationIndex *new_index;
    SolText *out;
    size_t public_added;
    size_t public_removed;
    size_t public_changed;
    size_t effect_declarations;
    size_t effects_added;
    size_t effects_removed;
    size_t authority_declarations;
    size_t authority_added;
    size_t authority_removed;
    size_t contracts_compatible;
    size_t contracts_breaking;
    size_t contracts_unknown;
    /* Declarations whose `decreases` changed: callers see no difference. */
    size_t measures;
    size_t failure_compatible;
    size_t failure_breaking;
    size_t failure_unknown;
    size_t implementation_changed;
    size_t implementation_only;
    size_t documentation;
    size_t tests_added;
    size_t tests_removed;
    size_t tests_changed;
    size_t entries;
    /* Which changed lines of declarations and sources of added ones to print. */
    SolContractDiffSource source;
    /* Set by sol_diff_changed: the facet lines do not spell the change out,
       and whether all they leave out is a changed body. */
    bool source_wanted;
    bool source_body_only;
    /* Runs functions of both versions on generated inputs; may be NULL. */
    SolBehavior *behavior;
    /* Receives the paths of the functions that newly break a contract; may
       be NULL. */
    SolText *newly_broken;
    size_t honored;
    size_t honored_nothing;
    size_t honored_broken;
    size_t honored_broken_before;
    size_t honored_stopped;
    size_t honored_not_checked;
    size_t behavior_differing;
    size_t behavior_silent;
    /* Whether any function was run on a call the tests make. */
    bool inputs_from_tests;
    size_t behavior_same;
    size_t behavior_not_compared;
    bool failed;
} SolDiffReport;

static const SolIndexDeclaration *sol_diff_pair_side(
    const SolDiffReport *report,
    const SolDiffPair *pair,
    bool prefer_new
) {
    if (pair->new_index != SOL_DIFF_NONE && (prefer_new || pair->old_index == SOL_DIFF_NONE)) {
        return &report->new_index->declarations[pair->new_index];
    }
    return &report->old_index->declarations[pair->old_index];
}

static int sol_diff_compare_pairs(const void *left, const void *right) {
    const SolIndexDeclaration *a = ((const SolDiffPair *)left)->key;
    const SolIndexDeclaration *b = ((const SolDiffPair *)right)->key;
    int order = strcmp(a->module, b->module);
    /* Tests follow the declarations of their module. */
    if (order == 0) order = (a->kind == SOL_ITEM_TEST) - (b->kind == SOL_ITEM_TEST);
    if (order == 0) order = strcmp(a->name, b->name);
    if (order == 0) {
        order = strcmp(sol_declaration_kind_word(a->kind), sol_declaration_kind_word(b->kind));
    }
    if (order == 0) {
        const SolDiffPair *x = left;
        const SolDiffPair *y = right;
        size_t first = x->old_index == SOL_DIFF_NONE ? x->new_index : x->old_index;
        size_t second = y->old_index == SOL_DIFF_NONE ? y->new_index : y->old_index;
        order = first < second ? -1 : first > second ? 1 : 0;
    }
    return order;
}

static bool sol_diff_same_identity(
    const SolIndexDeclaration *left,
    const SolIndexDeclaration *right
) {
    if (left->has_id && right->has_id) {
        return left->id.high == right->id.high && left->id.low == right->id.low;
    }
    return left->kind == right->kind && strcmp(left->module, right->module) == 0
        && strcmp(left->name, right->name) == 0;
}

static void sol_diff_line(SolText *out, const char *label, const char *value) {
    sol_text_appendf(out, "    %-20s %s\n", label, value);
}

static void sol_diff_entry_header(
    SolText *out,
    const char *status,
    const SolIndexDeclaration *declaration
) {
    sol_text_appendf(out, "%-8s %-14s ", status, sol_declaration_kind_word(declaration->kind));
    sol_declaration_append_path(out, declaration);
    if (declaration->kind != SOL_ITEM_TEST && declaration->kind != SOL_ITEM_IMPLEMENTATION) {
        sol_text_append_string(out, declaration->is_public ? "  (public)" : "  (private)");
    }
    sol_text_append_string(out, "\n");
}

static void sol_diff_was_now(SolText *out, const char *facet, const char *was, const char *now) {
    char label[48];
    snprintf(label, sizeof(label), "%s was:", facet);
    sol_diff_line(out, label, was[0] == '\0' ? "(none)" : was);
    snprintf(label, sizeof(label), "%s now:", facet);
    sol_diff_line(out, label, now[0] == '\0' ? "(none)" : now);
}

/* Lists items of one side the other lacks; returns how many. */
static size_t sol_diff_set_lines(
    SolText *out,
    const char *label,
    const SolStrings *from,
    const SolStrings *against
) {
    size_t count = 0;
    for (size_t index = 0; index < from->count; ++index) {
        if (sol_strings_contains(against, from->items[index])) continue;
        sol_diff_line(out, label, from->items[index]);
        ++count;
    }
    return count;
}

/* Whether the guards both versions have are tried in a different order. */
static bool sol_diff_guards_reordered(const SolStrings *was, const SolStrings *now) {
    size_t next = 0;
    for (size_t index = 0; index < was->count; ++index) {
        if (!sol_strings_contains(now, was->items[index])) continue;
        while (next < now->count && !sol_strings_contains(was, now->items[next])) ++next;
        if (next == now->count || strcmp(was->items[index], now->items[next]) != 0) {
            return true;
        }
        ++next;
    }
    return false;
}

/* Whether a guard was taken away from before one that stays. */
static bool sol_diff_guards_exposed(const SolStrings *was, const SolStrings *now) {
    bool removed = false;
    for (size_t index = 0; index < was->count; ++index) {
        if (!sol_strings_contains(now, was->items[index])) removed = true;
        else if (removed) return true;
    }
    return false;
}

static void sol_diff_path_text(SolText *out, const SolIndexDeclaration *declaration) {
    sol_declaration_append_path(out, declaration);
}

/* Index of name in list, or SIZE_MAX. */
static size_t sol_strings_find(const SolStrings *list, const char *name) {
    for (size_t index = 0; index < list->count; ++index) {
        if (strcmp(list->items[index], name) == 0) return index;
    }
    return SIZE_MAX;
}

/*
 * Compares shape entries (fields, variants, operations, methods): entries
 * present on one side only by name are added or removed, entries whose text
 * differs under the same name are changed, and otherwise a different order is
 * reported. Returns whether anything differs.
 */
static bool sol_diff_shape(SolText *out, const char *noun, const SolSurface *was,
    const SolSurface *now) {
    char label[48];
    bool changed = false;
    bool aligned = was->shape.count == was->shape_names.count
        && now->shape.count == now->shape_names.count;
    for (size_t index = 0; index < now->shape.count; ++index) {
        if (sol_strings_contains(&was->shape, now->shape.items[index])) continue;
        size_t previous = aligned
            ? sol_strings_find(&was->shape_names, now->shape_names.items[index]) : SIZE_MAX;
        if (previous == SIZE_MAX) {
            snprintf(label, sizeof(label), "%s added:", noun);
            sol_diff_line(out, label, now->shape.items[index]);
        } else {
            snprintf(label, sizeof(label), "%s was:", noun);
            sol_diff_line(out, label, was->shape.items[previous]);
            snprintf(label, sizeof(label), "%s now:", noun);
            sol_diff_line(out, label, now->shape.items[index]);
        }
        changed = true;
    }
    for (size_t index = 0; index < was->shape.count; ++index) {
        if (sol_strings_contains(&now->shape, was->shape.items[index])) continue;
        if (aligned && sol_strings_find(&now->shape_names, was->shape_names.items[index])
            != SIZE_MAX) continue;
        snprintf(label, sizeof(label), "%s removed:", noun);
        sol_diff_line(out, label, was->shape.items[index]);
        changed = true;
    }
    if (!changed && !sol_strings_same_sequence(&was->shape, &now->shape)) {
        snprintf(label, sizeof(label), "%ss:", noun);
        sol_diff_line(out, label, "reordered");
        changed = true;
    }
    return changed;
}

/* ---- Source lines ----------------------------------------------------------- */

typedef struct {
    const char *start;
    size_t length;
} SolDiffSourceLine;

typedef struct {
    char mark;
    SolDiffSourceLine line;
} SolDiffEdit;

/* Unchanged lines kept on each side of a change. */
#define SOL_DIFF_CONTEXT 3
/* Above this many cell pairs the middle of a change is not aligned. */
#define SOL_DIFF_ALIGN_LIMIT ((size_t)1 << 22)

static SolDiffSourceLine *sol_diff_split_lines(const char *text, size_t length, size_t *count) {
    size_t lines = 0;
    for (size_t index = 0; index < length; ++index) lines += text[index] == '\n';
    if (length != 0 && text[length - 1] != '\n') ++lines;
    SolDiffSourceLine *list = calloc(lines == 0 ? 1 : lines, sizeof(*list));
    if (list == NULL) return NULL;
    size_t start = 0;
    size_t next = 0;
    for (size_t index = 0; index <= length && next < lines; ++index) {
        if (index != length && text[index] != '\n') continue;
        list[next++] = (SolDiffSourceLine){text + start, index - start};
        start = index + 1;
    }
    *count = lines;
    return list;
}

static bool sol_diff_same_line(SolDiffSourceLine left, SolDiffSourceLine right) {
    return left.length == right.length && memcmp(left.start, right.start, left.length) == 0;
}

static void sol_diff_source_line(SolText *out, char mark, SolDiffSourceLine line) {
    /* Four spaces, the mark and a space; no trailing spaces on an empty line. */
    char prefix[] = "      ";
    prefix[4] = mark;
    size_t width = line.length != 0 ? 6 : mark != ' ' ? 5 : 0;
    sol_text_append(out, prefix, width);
    sol_text_append(out, line.start, line.length);
    sol_text_append(out, "\n", 1);
}

/*
 * Prints the lines of a changed declaration: removed lines marked '-', added
 * lines '+', and up to SOL_DIFF_CONTEXT unchanged lines around each change,
 * with longer unchanged runs replaced by their length. The alignment is a
 * longest common subsequence of whole lines.
 */
static void sol_diff_source_changes(
    SolDiffReport *report,
    const SolIndexDeclaration *old_declaration,
    const SolIndexDeclaration *new_declaration
) {
    SolText *out = report->out;
    size_t old_count = 0;
    size_t new_count = 0;
    SolDiffSourceLine *was = sol_diff_split_lines(old_declaration->text,
        old_declaration->text_length, &old_count);
    SolDiffSourceLine *now = sol_diff_split_lines(new_declaration->text,
        new_declaration->text_length, &new_count);
    SolDiffEdit *edits = was == NULL || now == NULL || old_count > SIZE_MAX / 2 - new_count
        ? NULL : calloc(old_count + new_count + 1, sizeof(*edits));
    if (edits == NULL) {
        free(was);
        free(now);
        report->failed = true;
        return;
    }
    size_t head = 0;
    while (head < old_count && head < new_count && sol_diff_same_line(was[head], now[head])) {
        ++head;
    }
    size_t tail = 0;
    while (tail < old_count - head && tail < new_count - head
        && sol_diff_same_line(was[old_count - 1 - tail], now[new_count - 1 - tail])) ++tail;
    size_t rows = old_count - head - tail;
    size_t columns = new_count - head - tail;
    size_t count = 0;
    for (size_t index = 0; index < head; ++index) edits[count++] = (SolDiffEdit){' ', now[index]};

    /* lengths[row * (columns + 1) + column]: the longest common subsequence
       of the old lines from row and the new lines from column. */
    uint32_t *lengths = NULL;
    if (rows != 0 && columns != 0 && rows <= SOL_DIFF_ALIGN_LIMIT / columns) {
        lengths = calloc((rows + 1) * (columns + 1), sizeof(*lengths));
    }
    if (lengths != NULL) {
        for (size_t row = rows; row-- > 0;) {
            for (size_t column = columns; column-- > 0;) {
                uint32_t *cell = &lengths[row * (columns + 1) + column];
                if (sol_diff_same_line(was[head + row], now[head + column])) {
                    *cell = lengths[(row + 1) * (columns + 1) + column + 1] + 1;
                } else {
                    uint32_t down = lengths[(row + 1) * (columns + 1) + column];
                    uint32_t right = lengths[row * (columns + 1) + column + 1];
                    *cell = down > right ? down : right;
                }
            }
        }
        size_t row = 0;
        size_t column = 0;
        while (row < rows || column < columns) {
            if (row < rows && column < columns
                && sol_diff_same_line(was[head + row], now[head + column])) {
                edits[count++] = (SolDiffEdit){' ', now[head + column]};
                ++row;
                ++column;
            } else if (row < rows && (column == columns
                || lengths[(row + 1) * (columns + 1) + column]
                    >= lengths[row * (columns + 1) + column + 1])) {
                edits[count++] = (SolDiffEdit){'-', was[head + row++]};
            } else {
                edits[count++] = (SolDiffEdit){'+', now[head + column++]};
            }
        }
        free(lengths);
    } else {
        for (size_t row = 0; row < rows; ++row) {
            edits[count++] = (SolDiffEdit){'-', was[head + row]};
        }
        for (size_t column = 0; column < columns; ++column) {
            edits[count++] = (SolDiffEdit){'+', now[head + column]};
        }
    }
    for (size_t index = 0; index < tail; ++index) {
        edits[count++] = (SolDiffEdit){' ', now[new_count - tail + index]};
    }

    sol_text_append_string(out, "    source:\n");
    size_t index = 0;
    while (index < count) {
        if (edits[index].mark != ' ') {
            sol_diff_source_line(out, edits[index].mark, edits[index].line);
            ++index;
            continue;
        }
        size_t end = index;
        while (end < count && edits[end].mark == ' ') ++end;
        size_t leading = index == 0 ? 0 : SOL_DIFF_CONTEXT;
        size_t trailing = end == count ? 0 : SOL_DIFF_CONTEXT;
        size_t length = end - index;
        if (length <= leading + trailing + 1) {
            for (; index < end; ++index) sol_diff_source_line(out, ' ', edits[index].line);
            continue;
        }
        for (size_t line = 0; line < leading; ++line) {
            sol_diff_source_line(out, ' ', edits[index + line].line);
        }
        sol_text_appendf(out, "      (%zu unchanged lines)\n", length - leading - trailing);
        for (size_t line = end - trailing; line < end; ++line) {
            sol_diff_source_line(out, ' ', edits[line].line);
        }
        index = end;
    }
    free(edits);
    free(was);
    free(now);
}

/* Prints every line of an added declaration marked '+'. */
static void sol_diff_source_added(SolDiffReport *report, const SolIndexDeclaration *declaration) {
    size_t count = 0;
    SolDiffSourceLine *lines = sol_diff_split_lines(declaration->text,
        declaration->text_length, &count);
    if (lines == NULL) {
        report->failed = true;
        return;
    }
    sol_text_append_string(report->out, "    source:\n");
    for (size_t index = 0; index < count; ++index) {
        sol_diff_source_line(report->out, '+', lines[index]);
    }
    free(lines);
}

static void sol_diff_changed(
    SolDiffReport *report,
    const SolIndexDeclaration *old_declaration,
    const SolIndexDeclaration *new_declaration,
    const SolSurface *was,
    const SolSurface *now
) {
    SolText *out = report->out;
    bool is_test = new_declaration->kind == SOL_ITEM_TEST
        && old_declaration->kind == SOL_ITEM_TEST;
    bool is_public = old_declaration->is_public || new_declaration->is_public;
    bool shape_changed = false;
    bool contract_facets = false;

    if (old_declaration->kind != new_declaration->kind) {
        sol_diff_was_now(out, "kind", sol_declaration_kind_word(old_declaration->kind),
            sol_declaration_kind_word(new_declaration->kind));
        shape_changed = true;
    }
    if (strcmp(old_declaration->module, new_declaration->module) != 0
        || strcmp(old_declaration->name, new_declaration->name) != 0) {
        SolText old_path = {0};
        SolText new_path = {0};
        sol_diff_path_text(&old_path, old_declaration);
        sol_diff_path_text(&new_path, new_declaration);
        if (sol_text_finish(&old_path) && sol_text_finish(&new_path)) {
            sol_diff_was_now(out, "name", old_path.text, new_path.text);
        } else {
            report->failed = true;
        }
        sol_text_free(&old_path);
        sol_text_free(&new_path);
        shape_changed = true;
    }
    if (old_declaration->is_public != new_declaration->is_public
        && new_declaration->kind != SOL_ITEM_TEST
        && new_declaration->kind != SOL_ITEM_IMPLEMENTATION) {
        sol_diff_was_now(out, "visibility", old_declaration->is_public ? "public" : "private",
            new_declaration->is_public ? "public" : "private");
        if (new_declaration->is_public) ++report->public_added;
        else ++report->public_removed;
        contract_facets = true;
    }
    if (strcmp(was->attributes, now->attributes) != 0) {
        sol_diff_was_now(out, "attributes", was->attributes, now->attributes);
        shape_changed = true;
    }
    if (strcmp(was->header, now->header) != 0) {
        sol_diff_was_now(out, "header", was->header, now->header);
        shape_changed = true;
    }
    /* Implementing an interface makes the capability usable where the
       interface is expected, and binds it to the interface's contracts. */
    if (strcmp(was->implements, now->implements) != 0) {
        if (was->implements[0] != '\0') sol_diff_line(out, "implements removed:", was->implements);
        if (now->implements[0] != '\0') sol_diff_line(out, "implements added:", now->implements);
        shape_changed = true;
    }
    if (strcmp(was->signature, now->signature) != 0) {
        sol_diff_was_now(out, "signature", was->signature, now->signature);
        shape_changed = true;
    }
    if (strcmp(was->representation, now->representation) != 0) {
        sol_diff_was_now(out, "representation", was->representation, now->representation);
        shape_changed = true;
    }
    if (strcmp(was->predicate, now->predicate) != 0) {
        sol_diff_was_now(out, "predicate", was->predicate, now->predicate);
        shape_changed = true;
    }
    const char *noun = new_declaration->kind == SOL_ITEM_RECORD ? "field"
        : new_declaration->kind == SOL_ITEM_ENUM ? "variant"
        : new_declaration->kind == SOL_ITEM_CAPABILITY ? "operation" : "method";
    if (sol_diff_shape(out, noun, was, now)) shape_changed = true;

    size_t effects_added = sol_diff_set_lines(out, "effects added:", &now->effects, &was->effects);
    size_t effects_removed
        = sol_diff_set_lines(out, "effects removed:", &was->effects, &now->effects);
    if (effects_added + effects_removed != 0) {
        ++report->effect_declarations;
        report->effects_added += effects_added;
        report->effects_removed += effects_removed;
        contract_facets = true;
    }
    size_t authority_added
        = sol_diff_set_lines(out, "authority added:", &now->authority, &was->authority);
    size_t authority_removed
        = sol_diff_set_lines(out, "authority removed:", &was->authority, &now->authority);
    if (authority_added + authority_removed != 0) {
        ++report->authority_declarations;
        report->authority_added += authority_added;
        report->authority_removed += authority_removed;
        contract_facets = true;
    }

    size_t requires_added
        = sol_diff_set_lines(out, "requires added:", &now->requires, &was->requires);
    size_t requires_removed
        = sol_diff_set_lines(out, "requires removed:", &was->requires, &now->requires);
    size_t ensures_added = sol_diff_set_lines(out, "ensures added:", &now->ensures, &was->ensures);
    size_t ensures_removed
        = sol_diff_set_lines(out, "ensures removed:", &was->ensures, &now->ensures);
    if (requires_added + requires_removed + ensures_added + ensures_removed != 0) {
        const char *classification;
        if (ensures_removed == 0 && requires_added == 0) {
            classification = "guarantees more / demands less (compatible for callers)";
            ++report->contracts_compatible;
        } else if (ensures_added == 0 && requires_removed == 0) {
            classification = "guarantees less / demands more (may break callers)";
            ++report->contracts_breaking;
        } else {
            classification = "changed (unknown)";
            ++report->contracts_unknown;
        }
        sol_diff_line(out, "contract:", classification);
        contract_facets = true;
    }

    /* The measure is what shows that a recursive function ends. */
    if (sol_diff_set_lines(out, "decreases added:", &now->decreases, &was->decreases)
        + sol_diff_set_lines(out, "decreases removed:", &was->decreases, &now->decreases)
        != 0) {
        ++report->measures;
        contract_facets = true;
    }

    /* Failure: a caller is only safe from a change that takes failures away. */
    size_t failure_added
        = sol_diff_set_lines(out, "error types added:", &now->error_types, &was->error_types)
        + sol_diff_set_lines(out, "fails added:", &now->fails, &was->fails);
    size_t failure_removed
        = sol_diff_set_lines(out, "error types removed:", &was->error_types,
            &now->error_types)
        + sol_diff_set_lines(out, "fails removed:", &was->fails, &now->fails);
    /* Guards are tried in written order, and one that holds keeps the later
       ones from being evaluated. So the order of the guards both versions
       have is part of when the function fails, and taking away a guard from
       before one that stays changes which cases reach that one. */
    bool guards_reordered = sol_diff_guards_reordered(&was->guards, &now->guards);
    bool guards_exposed = sol_diff_guards_exposed(&was->guards, &now->guards);
    if (guards_reordered) sol_diff_line(out, "fails order:", "guards reordered");
    if (failure_added + failure_removed != 0 || guards_reordered) {
        const char *classification;
        if (guards_reordered || (failure_added == 0 && guards_exposed)) {
            classification = "changed (unknown)";
            ++report->failure_unknown;
        } else if (failure_added == 0) {
            classification = "fails less (compatible for callers)";
            ++report->failure_compatible;
        } else if (failure_removed == 0) {
            classification = "fails more (may break callers)";
            ++report->failure_breaking;
        } else {
            classification = "changed (unknown)";
            ++report->failure_unknown;
        }
        sol_diff_line(out, "failure:", classification);
        contract_facets = true;
    }

    bool docs_changed = strcmp(was->docs, now->docs) != 0;
    if (docs_changed) {
        sol_diff_line(out, "documentation:", "changed");
        ++report->documentation;
    }
    bool classified = shape_changed || contract_facets;
    /* A difference the facet lines do not spell out. */
    bool unexplained = docs_changed;
    if (!classified && strcmp(was->surface, now->surface) != 0) {
        sol_diff_line(out, "declaration:", "changed (not classified)");
        classified = true;
        shape_changed = true;
        unexplained = true;
    }
    bool body_changed = strcmp(was->body, now->body) != 0;
    if (body_changed && is_test) {
        sol_diff_line(out, "test:", "changed");
    } else if (body_changed && classified) {
        sol_diff_line(out, "implementation:", "also changed");
        ++report->implementation_changed;
    } else if (body_changed) {
        sol_diff_line(out, "implementation:", "changed (contract unchanged)");
        ++report->implementation_changed;
        ++report->implementation_only;
    } else if (!classified && !docs_changed) {
        sol_diff_line(out, "comments:", "changed (no other difference)");
        unexplained = true;
    }
    /* Source lines show what the facet lines do not spell out: a changed
       body, changed documentation or comments, and an unclassified change. */
    report->source_wanted = body_changed || unexplained;
    report->source_body_only = body_changed && !unexplained && !is_test;
    if (is_test) ++report->tests_changed;
    if (shape_changed && is_public && old_declaration->is_public == new_declaration->is_public) {
        ++report->public_changed;
    }
}

static const char *sol_diff_plural(size_t count, const char *one, const char *many) {
    return count == 1 ? one : many;
}

/*
 * "on 3 of 200 generated inputs"; with inputs that are calls the tests make,
 * "on 3 of 212 inputs (12 from the tests)".
 */
static void sol_diff_inputs(char *line, size_t capacity, size_t count, size_t of,
    size_t from_tests) {
    int written = count == of
        ? snprintf(line, capacity, "on %zu %s%s", of, from_tests == 0 ? "generated " : "",
            sol_diff_plural(of, "input", "inputs"))
        : snprintf(line, capacity, "on %zu of %zu %s%s", count, of,
            from_tests == 0 ? "generated " : "", sol_diff_plural(of, "input", "inputs"));
    if (from_tests != 0 && written > 0 && (size_t)written < capacity) {
        snprintf(line + written, capacity - (size_t)written, " (%zu from the tests)",
            from_tests);
    }
}

/* What running a function of the new version against its contract showed. */
typedef struct {
    /* It ran on at least one input and broke no contract that the old
       version did not break on the same input. */
    bool kept;
    bool has_ensures;
} SolDiffChecked;

/*
 * Runs a function of the new version on generated inputs its `requires`
 * admits, with its contracts checked, and prints what came of it. With
 * old_declaration, the same function in the old version, an input the new
 * version stops on is given to the old one too, and the line says how much
 * was there before the change. An input on which it stopped on a defect is
 * shown only when show_defect is set: where the versions were compared, the
 * comparison says whether the defect is new.
 */
static SolDiffChecked sol_diff_honored(SolDiffReport *report,
    const SolIndexDeclaration *old_declaration, const SolIndexDeclaration *declaration,
    bool show_defect) {
    SolDiffChecked checked = {0};
    if (report->behavior == NULL || declaration->kind != SOL_ITEM_FUNCTION) return checked;
    SolText *out = report->out;
    SolBehaviorCheck check = {0};
    if (!declaration->has_id) {
        snprintf(check.reason, sizeof(check.reason), "it has no identity");
    } else if (!sol_behavior_check(report->behavior,
        old_declaration != NULL && old_declaration->has_id ? &old_declaration->id : NULL,
        declaration->id, &check)) {
        report->failed = true;
        return checked;
    }
    checked.has_ensures = check.has_ensures;
    if (check.from_tests != 0) report->inputs_from_tests = true;
    char line[224];
    char inputs[96];
    bool example = show_defect;
    if (check.verdict == SOL_BEHAVIOR_NOT_CHECKED) {
        ++report->honored_not_checked;
        snprintf(line, sizeof(line), "not run (%s)", check.reason);
        sol_diff_line(out, "contract check:", line);
    } else if (check.verdict == SOL_BEHAVIOR_BROKEN) {
        /* What the old version broke on the same input is not the change's. */
        checked.kept = check.broken == check.broken_before;
        if (checked.kept) {
            ++report->honored_broken_before;
        } else {
            ++report->honored_broken;
            if (report->newly_broken != NULL) {
                if (report->newly_broken->length != 0) {
                    sol_text_append_string(report->newly_broken, ", ");
                }
                sol_declaration_append_path(report->newly_broken, declaration);
            }
        }
        example = true;
        size_t length = 0;
        if (!check.takes_arguments) {
            snprintf(line, sizeof(line), "when run (it takes no arguments)");
        } else {
            sol_diff_inputs(line, sizeof(line), check.broken, check.inputs, check.from_tests);
        }
        length = strlen(line);
        if (checked.kept) {
            snprintf(line + length, sizeof(line) - length, ", as before the change");
        } else if (check.broken_before != 0) {
            snprintf(line + length, sizeof(line) - length,
                ", on %zu of them as before the change", check.broken_before);
        }
        length = strlen(line);
        if (check.stopped != 0 && check.takes_arguments) {
            snprintf(line + length, sizeof(line) - length,
                "; stopped on a defect on %zu more", check.stopped);
        }
        sol_diff_line(out, "contract broken:", line);
    } else {
        checked.kept = true;
        if (check.stopped != 0) ++report->honored_stopped;
        else if (check.has_ensures) ++report->honored;
        else ++report->honored_nothing;
        /* Without an `ensures` there is nothing about the result to honor,
           and the line does not say that anything was. */
        const char *label = check.has_ensures ? "contract honored:" : "contract check:";
        char said[160];
        if (!check.takes_arguments) {
            snprintf(said, sizeof(said), "%s", check.stopped != 0
                ? "stopped on a defect when run; it takes no arguments"
                : check.has_ensures ? "when run (it takes no arguments)"
                : "ran once; it takes no arguments");
        } else if (check.stopped != 0 && check.has_ensures) {
            sol_diff_inputs(inputs, sizeof(inputs), check.inputs - check.stopped,
                check.inputs, check.from_tests);
            snprintf(said, sizeof(said), "%s; stopped on a defect on the other %zu", inputs,
                check.stopped);
        } else if (check.stopped != 0) {
            sol_diff_inputs(inputs, sizeof(inputs), check.stopped, check.inputs, check.from_tests);
            snprintf(said, sizeof(said), "stopped on a defect %s", inputs);
        } else {
            sol_diff_inputs(inputs, sizeof(inputs), check.inputs, check.inputs, check.from_tests);
            snprintf(said, sizeof(said), "%s%s", check.has_ensures ? "" : "ran ", inputs);
        }
        snprintf(line, sizeof(line), check.has_ensures ? "%s" : "no ensures to check (%s)",
            said);
        sol_diff_line(out, label, line);
    }
    if (example && check.outcome != NULL) {
        if (check.input != NULL) sol_diff_line(out, "  with:", check.input);
        sol_diff_line(out, "  result:", check.outcome);
    }
    sol_behavior_check_free(&check);
    return checked;
}

/*
 * Runs a function both versions have on generated inputs. In the entry of a
 * changed function every verdict gets a line, after the check of the new
 * version against its contract; a function whose text is unchanged gets an
 * entry of its own, `affected`, only when it was seen to behave differently.
 * Returns whether the function was run and nothing asks for a look at its
 * source: the versions did the same and the contract was honored.
 */
static bool sol_diff_behavior(
    SolDiffReport *report,
    const SolIndexDeclaration *old_declaration,
    const SolIndexDeclaration *new_declaration,
    bool in_entry,
    bool same_signature
) {
    if (report->behavior == NULL || old_declaration->kind != SOL_ITEM_FUNCTION
        || new_declaration->kind != SOL_ITEM_FUNCTION) return false;
    SolText *out = report->out;
    SolBehaviorResult result = {0};
    if (!same_signature) {
        snprintf(result.reason, sizeof(result.reason), "its signature changed");
    } else if (!old_declaration->has_id || !new_declaration->has_id) {
        snprintf(result.reason, sizeof(result.reason), "it has no identity");
    } else if (!sol_behavior_compare(report->behavior, old_declaration->id,
        new_declaration->id, &result)) {
        report->failed = true;
        return false;
    }
    if (result.from_tests != 0) report->inputs_from_tests = true;
    if (!in_entry && result.verdict != SOL_BEHAVIOR_DIFFERS) {
        if (result.verdict == SOL_BEHAVIOR_SAME) ++report->behavior_same;
        else ++report->behavior_not_compared;
        sol_behavior_result_free(&result);
        return false;
    }
    if (!in_entry) {
        sol_diff_entry_header(out, "affected", new_declaration);
        ++report->entries;
    }
    SolDiffChecked checked = sol_diff_honored(report,
        same_signature ? old_declaration : NULL, new_declaration,
        result.verdict == SOL_BEHAVIOR_NOT_COMPARED);
    if (report->failed) {
        sol_behavior_result_free(&result);
        return false;
    }
    char line[224];
    switch (result.verdict) {
        case SOL_BEHAVIOR_NOT_COMPARED:
            ++report->behavior_not_compared;
            snprintf(line, sizeof(line), "not compared (%s)", result.reason);
            sol_diff_line(out, "behavior:", line);
            break;
        case SOL_BEHAVIOR_SAME:
            ++report->behavior_same;
            if (!result.takes_arguments) {
                snprintf(line, sizeof(line), "same (it takes no arguments)");
            } else {
                char inputs[96];
                sol_diff_inputs(inputs, sizeof(inputs), result.inputs, result.inputs,
                    result.from_tests);
                /* How much of the evidence is about calls that succeed. */
                if (result.returned != result.inputs) {
                    snprintf(line, sizeof(line), "same %s, %zu of which returned", inputs,
                        result.returned);
                } else {
                    snprintf(line, sizeof(line), "same %s", inputs);
                }
            }
            sol_diff_line(out, "behavior:", line);
            break;
        case SOL_BEHAVIOR_DIFFERS: {
            ++report->behavior_differing;
            if (!result.takes_arguments) {
                snprintf(line, sizeof(line), "differs (it takes no arguments)");
            } else {
                char inputs[96];
                sol_diff_inputs(inputs, sizeof(inputs), result.differing, result.inputs,
                    result.from_tests);
                snprintf(line, sizeof(line), "differs %s", inputs);
            }
            sol_diff_line(out, "behavior:", line);
            /* What the contract says about the differences: where the new
               version does something its contract allows, the contract does
               not tell the versions apart. */
            size_t allowed = result.differing - result.breaking - result.refused
                - result.stopped;
            if (allowed == result.differing) {
                ++report->behavior_silent;
                sol_diff_line(out, "  of these:", !checked.has_ensures
                    ? "none against a contract: it states no ensures to tell the versions apart"
                    : result.differing == 1
                    ? "allowed by the contract, which is silent on the difference"
                    : "all allowed by the contract, which is silent on the difference");
            } else {
                size_t length = 0;
                const struct { size_t count; const char *what; } parts[] = {
                    {result.breaking, "break a contract"},
                    {result.refused, "refused by the new version"},
                    {result.stopped, "stop on a defect"},
                    {allowed, "allowed by the contract"},
                };
                line[0] = '\0';
                for (size_t index = 0; index < sizeof(parts) / sizeof(parts[0]); ++index) {
                    if (parts[index].count == 0 || length >= sizeof(line)) continue;
                    int written = snprintf(line + length, sizeof(line) - length, "%s%zu %s",
                        length == 0 ? "" : ", ", parts[index].count, parts[index].what);
                    if (written > 0) length += (size_t)written;
                }
                sol_diff_line(out, "  of these:", line);
            }
            if (result.input != NULL) sol_diff_line(out, "  with:", result.input);
            sol_diff_line(out, "  was:", result.was);
            sol_diff_line(out, "  now:", result.now);
            break;
        }
    }
    bool settled = checked.kept && result.verdict == SOL_BEHAVIOR_SAME;
    sol_behavior_result_free(&result);
    return settled;
}

static void sol_diff_pair(SolDiffReport *report, const SolDiffPair *pair) {
    SolText *out = report->out;
    if (pair->old_index == SOL_DIFF_NONE || pair->new_index == SOL_DIFF_NONE) {
        bool added = pair->old_index == SOL_DIFF_NONE;
        const SolIndexDeclaration *declaration = sol_diff_pair_side(report, pair, added);
        sol_diff_entry_header(out, added ? "added" : "removed", declaration);
        if (added) (void)sol_diff_honored(report, NULL, declaration, true);
        if (added && report->source != SOL_DIFF_SOURCE_NONE && !report->failed) {
            sol_diff_source_added(report, declaration);
        }
        ++report->entries;
        if (declaration->kind == SOL_ITEM_TEST) {
            if (added) ++report->tests_added;
            else ++report->tests_removed;
        } else if (declaration->is_public) {
            if (added) ++report->public_added;
            else ++report->public_removed;
        }
        return;
    }
    const SolIndexDeclaration *old_declaration
        = &report->old_index->declarations[pair->old_index];
    const SolIndexDeclaration *new_declaration
        = &report->new_index->declarations[pair->new_index];
    if (old_declaration->text_length == new_declaration->text_length
        && memcmp(old_declaration->text, new_declaration->text,
            old_declaration->text_length) == 0
        && old_declaration->kind == new_declaration->kind
        && strcmp(old_declaration->module, new_declaration->module) == 0
        && strcmp(old_declaration->name, new_declaration->name) == 0) {
        /* Its text is the same; what it calls may not be. */
        (void)sol_diff_behavior(report, old_declaration, new_declaration, false, true);
        return;
    }
    SolSurface was;
    SolSurface now;
    bool built = sol_surface_build(&was, report->old_index, old_declaration);
    built = sol_surface_build(&now, report->new_index, new_declaration) && built;
    if (built) {
        sol_diff_entry_header(out, "changed", new_declaration);
        sol_diff_changed(report, old_declaration, new_declaration, &was, &now);
        bool settled = sol_diff_behavior(report, old_declaration, new_declaration, true,
            strcmp(was.signature, now.signature) == 0);
        if (report->source_wanted && !report->failed
            && report->source != SOL_DIFF_SOURCE_NONE) {
            /* A changed body that was seen to honor its contract and to do
               what the old one did is not shown unless asked for. */
            if (report->source == SOL_DIFF_SOURCE_WHERE_NEEDED && settled
                && report->source_body_only) {
                sol_diff_line(out, "source:", "not shown: the behavior is the same and "
                    "no contract newly broken (--source shows it)");
            } else {
                sol_diff_source_changes(report, old_declaration, new_declaration);
            }
        }
        ++report->entries;
    } else {
        report->failed = true;
    }
    sol_surface_free(&was);
    sol_surface_free(&now);
}

static void sol_diff_summary(SolDiffReport *report) {
    SolText *out = report->out;
    if (report->entries == 0) sol_text_append_string(out, "no declaration changes\n");
    sol_text_append_string(out, "\nsummary\n");
    if (report->public_added + report->public_removed + report->public_changed == 0) {
        sol_text_append_string(out, "  public API:      unchanged\n");
    } else {
        sol_text_appendf(out,
            "  public API:      changed (%zu added, %zu removed, %zu changed in signature or shape)\n",
            report->public_added, report->public_removed, report->public_changed);
    }
    if (report->effect_declarations == 0) {
        sol_text_append_string(out, "  effects:         unchanged\n");
    } else {
        sol_text_appendf(out,
            "  effects:         changed in %zu %s (%zu added, %zu removed)\n",
            report->effect_declarations,
            sol_diff_plural(report->effect_declarations, "declaration", "declarations"),
            report->effects_added, report->effects_removed);
    }
    if (report->authority_declarations == 0) {
        sol_text_append_string(out, "  authority:       unchanged\n");
    } else {
        sol_text_appendf(out,
            "  authority:       changed in %zu %s (%zu capability %s added, %zu removed)\n",
            report->authority_declarations,
            sol_diff_plural(report->authority_declarations, "declaration", "declarations"),
            report->authority_added,
            sol_diff_plural(report->authority_added, "parameter", "parameters"),
            report->authority_removed);
    }
    if (report->contracts_compatible + report->contracts_breaking
        + report->contracts_unknown + report->measures == 0) {
        sol_text_append_string(out, "  contracts:       unchanged\n");
    } else {
        sol_text_appendf(out,
            "  contracts:       %zu compatible, %zu may break callers, %zu unknown",
            report->contracts_compatible, report->contracts_breaking,
            report->contracts_unknown);
        if (report->measures != 0) {
            sol_text_appendf(out, "; %zu recursion %s changed", report->measures,
                sol_diff_plural(report->measures, "measure", "measures"));
        }
        sol_text_append_string(out, "\n");
    }
    if (report->failure_compatible + report->failure_breaking
        + report->failure_unknown == 0) {
        sol_text_append_string(out, "  failure:         unchanged\n");
    } else {
        sol_text_appendf(out,
            "  failure:         %zu compatible, %zu may break callers, %zu unknown\n",
            report->failure_compatible, report->failure_breaking,
            report->failure_unknown);
    }
    if (report->implementation_changed == 0) {
        sol_text_append_string(out, "  implementation:  unchanged\n");
    } else {
        sol_text_appendf(out, "  implementation:  changed in %zu %s",
            report->implementation_changed,
            sol_diff_plural(report->implementation_changed, "declaration", "declarations"));
        if (report->implementation_only != 0) {
            sol_text_appendf(out, " (%zu with no contract change)", report->implementation_only);
        }
        sol_text_append_string(out, "\n");
    }
    if (report->documentation == 0) {
        sol_text_append_string(out, "  documentation:   unchanged\n");
    } else {
        sol_text_appendf(out, "  documentation:   changed in %zu %s\n", report->documentation,
            sol_diff_plural(report->documentation, "declaration", "declarations"));
    }
    if (report->tests_added + report->tests_removed + report->tests_changed == 0) {
        sol_text_append_string(out, "  tests:           unchanged\n");
    } else {
        sol_text_appendf(out, "  tests:           %zu added, %zu removed, %zu changed\n",
            report->tests_added, report->tests_removed, report->tests_changed);
    }
    if (report->behavior == NULL) {
        sol_text_append_string(out, "  behavior:        unknown (not analyzed)\n");
        return;
    }
    /* The functions that were changed, added or affected. */
    const char *inputs = report->inputs_from_tests ? "test and generated inputs"
        : "generated inputs";
    sol_text_appendf(out, "  honored:         %zu %s on %s, %zu %s",
        report->honored,
        sol_diff_plural(report->honored, "function honors its contract",
            "functions honor their contracts"), inputs,
        report->honored_broken,
        sol_diff_plural(report->honored_broken, "breaks one", "break one"));
    if (report->honored_broken_before != 0) {
        sol_text_appendf(out, ", %zu %s one as before", report->honored_broken_before,
            sol_diff_plural(report->honored_broken_before, "breaks", "break"));
    }
    if (report->honored_nothing != 0) {
        sol_text_appendf(out, ", %zu %s no ensures", report->honored_nothing,
            sol_diff_plural(report->honored_nothing, "states", "state"));
    }
    if (report->honored_stopped != 0) {
        sol_text_appendf(out, ", %zu %s on a defect", report->honored_stopped,
            sol_diff_plural(report->honored_stopped, "stops", "stop"));
    }
    sol_text_appendf(out, ", %zu not checked\n", report->honored_not_checked);
    sol_text_appendf(out, "  behavior:        %zu %s", report->behavior_differing,
        sol_diff_plural(report->behavior_differing, "function differs", "functions differ"));
    if (report->behavior_differing != 0) {
        sol_text_appendf(out, " (%zu only where the contract is silent)",
            report->behavior_silent);
    }
    sol_text_appendf(out, ", %zu same on %s, %zu not compared\n",
        report->behavior_same, inputs, report->behavior_not_compared);
    uint64_t seed = sol_behavior_seed(report->behavior);
    if (seed != 0) {
        sol_text_appendf(out, "  seed:            %llu\n", (unsigned long long)seed);
    }
}

bool sol_contract_diff_render(
    SolText *out,
    const SolDeclarationIndex *old_index,
    const SolDeclarationIndex *new_index,
    const SolContractDiffOptions *options
) {
    if (out == NULL || old_index == NULL || new_index == NULL) return false;
    size_t capacity = old_index->declaration_count + new_index->declaration_count;
    SolDiffPair *pairs = capacity == 0 ? NULL : calloc(capacity, sizeof(*pairs));
    bool *matched = new_index->declaration_count == 0
        ? NULL : calloc(new_index->declaration_count, sizeof(*matched));
    if ((capacity != 0 && pairs == NULL)
        || (new_index->declaration_count != 0 && matched == NULL)) {
        free(pairs);
        free(matched);
        out->failed = true;
        return false;
    }
    size_t count = 0;
    for (size_t old_position = 0; old_position < old_index->declaration_count; ++old_position) {
        SolDiffPair pair = {old_position, SOL_DIFF_NONE,
            &old_index->declarations[old_position]};
        for (size_t new_position = 0; new_position < new_index->declaration_count;
             ++new_position) {
            if (matched[new_position] || !sol_diff_same_identity(
                &old_index->declarations[old_position],
                &new_index->declarations[new_position])) continue;
            matched[new_position] = true;
            pair.new_index = new_position;
            pair.key = &new_index->declarations[new_position];
            break;
        }
        pairs[count++] = pair;
    }
    for (size_t new_position = 0; new_position < new_index->declaration_count; ++new_position) {
        if (!matched[new_position]) {
            pairs[count++] = (SolDiffPair){SOL_DIFF_NONE, new_position,
                &new_index->declarations[new_position]};
        }
    }
    SolDiffReport report = {
        .old_index = old_index,
        .new_index = new_index,
        .out = out,
        .source = options != NULL ? options->source : SOL_DIFF_SOURCE_NONE,
        .newly_broken = options != NULL ? options->newly_broken : NULL,
    };
    /* Two programs with the same declarations are not run against each
       other. */
    for (size_t index = 0; options != NULL && report.behavior == NULL && index < count;
        ++index) {
        const SolIndexDeclaration *was = pairs[index].old_index == SOL_DIFF_NONE
            ? NULL : &old_index->declarations[pairs[index].old_index];
        const SolIndexDeclaration *now = pairs[index].new_index == SOL_DIFF_NONE
            ? NULL : &new_index->declarations[pairs[index].new_index];
        if (was == NULL || now == NULL || was->text_length != now->text_length
            || memcmp(was->text, now->text, was->text_length) != 0) {
            report.behavior = options->behavior;
        }
    }
    if (count > 1) qsort(pairs, count, sizeof(*pairs), sol_diff_compare_pairs);
    for (size_t index = 0; index < count && !report.failed; ++index) {
        sol_diff_pair(&report, &pairs[index]);
    }
    if (!report.failed) sol_diff_summary(&report);
    free(pairs);
    free(matched);
    if (report.failed || (report.newly_broken != NULL && report.newly_broken->failed)) {
        out->failed = true;
    }
    return !out->failed;
}

bool sol_contract_diff_render_declaration(
    SolText *out,
    const SolDeclarationIndex *old_index,
    const SolIndexDeclaration *old_declaration,
    const SolDeclarationIndex *new_index,
    const SolIndexDeclaration *new_declaration
) {
    if (out == NULL || old_index == NULL || old_declaration == NULL || new_index == NULL
        || new_declaration == NULL) return false;
    SolDiffReport report = {
        .old_index = old_index,
        .new_index = new_index,
        .out = out,
    };
    SolSurface was;
    SolSurface now;
    bool built = sol_surface_build(&was, old_index, old_declaration);
    built = sol_surface_build(&now, new_index, new_declaration) && built;
    if (built) sol_diff_changed(&report, old_declaration, new_declaration, &was, &now);
    sol_surface_free(&was);
    sol_surface_free(&now);
    if (!built || report.failed) out->failed = true;
    return !out->failed;
}

bool sol_compilation_contract_diff_render(
    FILE *stream,
    const SolCompilationSession *old_session,
    const SolCompilationSession *new_session,
    SolContractDiffSource source,
    bool compare_behavior,
    uint64_t seed
) {
    SolDeclarationIndex old_index;
    SolDeclarationIndex new_index;
    sol_declaration_index_init(&old_index);
    sol_declaration_index_init(&new_index);
    SolText out = {0};
    SolContractDiffOptions options = {.source = source};
    if (compare_behavior) {
        options.behavior = sol_behavior_open(sol_compilation_program(old_session),
            sol_compilation_program(new_session), seed);
    }
    bool complete = (!compare_behavior || options.behavior != NULL)
        && sol_compilation_declaration_index(old_session, &old_index)
        && sol_compilation_declaration_index(new_session, &new_index)
        && sol_contract_diff_render(&out, &old_index, &new_index, &options)
        && sol_text_finish(&out);
    if (complete) (void)fwrite(out.text, 1, out.length, stream);
    sol_behavior_close(options.behavior);
    sol_text_free(&out);
    sol_declaration_index_free(&old_index);
    sol_declaration_index_free(&new_index);
    return complete;
}

SolShowOutcome sol_compilation_show_render(
    FILE *stream,
    FILE *errors,
    const SolCompilationSession *session,
    const char *target
) {
    SolDeclarationIndex index;
    sol_declaration_index_init(&index);
    if (!sol_compilation_declaration_index(session, &index)) return SOL_SHOW_NO_MEMORY;
    size_t matches[16];
    size_t count = sol_declaration_resolve(&index, target, matches,
        sizeof(matches) / sizeof(matches[0]));
    SolText out = {0};
    SolShowOutcome outcome = SOL_SHOW_PRINTED;
    if (count == 1) {
        const SolIndexDeclaration *declaration = &index.declarations[matches[0]];
        sol_declaration_append_header(&out, declaration);
        sol_text_append(&out, declaration->text, declaration->text_length);
    } else {
        outcome = SOL_SHOW_NOT_FOUND;
        if (count == 0) {
            sol_text_appendf(&out, "sol: no declaration matches target '%s'\n", target);
            if (strstr(target, "::") == NULL && strncmp(target, "stable:", 7) != 0
                && strncmp(target, "sem:1:", 6) != 0) {
                sol_text_append_string(&out, "sol: a target is [kind] module.path::name, "
                    "stable:<token> or sem:1:<32 hex digits>\n");
            }
            SolText candidates = {0};
            sol_declaration_append_candidates(&candidates, &index, target);
            if (sol_text_finish(&candidates) && candidates.length != 0) {
                sol_text_append_string(&out, "candidates:\n");
                sol_text_append(&out, candidates.text, candidates.length);
            } else if (candidates.failed) {
                out.failed = true;
            }
            sol_text_free(&candidates);
        } else {
            sol_text_appendf(&out, "sol: target '%s' is ambiguous; candidates:\n", target);
            for (size_t position = 0; position < count && position < 16; ++position) {
                const SolIndexDeclaration *declaration = &index.declarations[matches[position]];
                sol_text_appendf(&out, "  %s ", sol_declaration_kind_word(declaration->kind));
                sol_declaration_append_path(&out, declaration);
                if (declaration->has_id) {
                    sol_text_append_string(&out, "  ");
                    sol_declaration_append_id(&out, declaration->id);
                }
                sol_text_append_string(&out, "\n");
            }
        }
    }
    if (!sol_text_finish(&out)) {
        outcome = SOL_SHOW_NO_MEMORY;
    } else {
        (void)fwrite(out.text, 1, out.length, outcome == SOL_SHOW_PRINTED ? stream : errors);
    }
    sol_text_free(&out);
    sol_declaration_index_free(&index);
    return outcome;
}
