#include "bone/contract_diff.h"

#include "bone/parser.h"
#include "bone/token.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* An ordered list of owned strings, compared as a set or a sequence. */
typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} BoneStrings;

/* The comparable facets of one declaration, all normalized single-line text. */
typedef struct {
    char *header;
    /* The interface a capability implements, or empty. */
    char *implements;
    char *signature;
    char *attributes;
    char *representation;
    char *predicate;
    BoneStrings effects;
    BoneStrings authority;
    BoneStrings requires;
    BoneStrings ensures;
    /* The measure of a recursive function. */
    BoneStrings decreases;
    /* The lines of the `fails` clause, and the E of each `fails<E>` effect. */
    BoneStrings fails;
    BoneStrings error_types;
    /* Those `fails` lines that are guards, in the order they are tried. */
    BoneStrings guards;
    BoneStrings shape;
    /* The name of each shape entry: field, variant, operation or method. */
    BoneStrings shape_names;
    char *docs;
    char *surface;
    char *body;
    bool failed;
} BoneSurface;

typedef struct {
    const BoneDeclarationIndex *index;
    const BoneIndexDeclaration *declaration;
    const BoneIndexFile *file;
    const BoneSyntaxItem *item;
    BoneSurface *surface;
} BoneSurfaceBuilder;

static void bone_strings_add(BoneSurface *surface, BoneStrings *list, char *item) {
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

static void bone_strings_free(BoneStrings *list) {
    for (size_t index = 0; index < list->count; ++index) free(list->items[index]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static bool bone_strings_contains(const BoneStrings *list, const char *item) {
    for (size_t index = 0; index < list->count; ++index) {
        if (strcmp(list->items[index], item) == 0) return true;
    }
    return false;
}

static bool bone_strings_same_sequence(const BoneStrings *left, const BoneStrings *right) {
    if (left->count != right->count) return false;
    for (size_t index = 0; index < left->count; ++index) {
        if (strcmp(left->items[index], right->items[index]) != 0) return false;
    }
    return true;
}

static void bone_surface_free(BoneSurface *surface) {
    free(surface->header);
    free(surface->implements);
    free(surface->signature);
    free(surface->attributes);
    free(surface->representation);
    free(surface->predicate);
    bone_strings_free(&surface->effects);
    bone_strings_free(&surface->authority);
    bone_strings_free(&surface->requires);
    bone_strings_free(&surface->ensures);
    bone_strings_free(&surface->decreases);
    bone_strings_free(&surface->fails);
    bone_strings_free(&surface->error_types);
    bone_strings_free(&surface->guards);
    bone_strings_free(&surface->shape);
    bone_strings_free(&surface->shape_names);
    free(surface->docs);
    free(surface->surface);
    free(surface->body);
    memset(surface, 0, sizeof(*surface));
}

static bool bone_diff_trivia(BoneTokenKind kind) {
    return kind == BONE_TOKEN_WHITESPACE || kind == BONE_TOKEN_NEWLINE
        || kind == BONE_TOKEN_LINE_COMMENT || kind == BONE_TOKEN_BLOCK_COMMENT;
}

static bool bone_diff_skipped(const BoneSurfaceBuilder *builder, BoneToken token, bool skip_bodies) {
    return bone_diff_trivia(token.kind)
        || (skip_bodies && bone_declaration_in_body(builder->index, builder->declaration,
            token.span.start));
}

/*
 * Joins the significant tokens in [from, to) into one line: a single space
 * where the source had any whitespace, none just inside brackets, and no
 * trailing comma before a closing bracket. Comments are dropped.
 */
static char *bone_diff_collapse(
    const BoneSurfaceBuilder *builder,
    size_t from,
    size_t to,
    bool skip_bodies
) {
    const BoneTokens *tokens = &builder->file->tokens;
    const char *source = builder->file->source.text;
    BoneText text = {0};
    bool gap = false;
    bool have_previous = false;
    BoneTokenKind previous = BONE_TOKEN_EOF;
    for (size_t index = bone_declaration_token_at(tokens, from); index < tokens->count; ++index) {
        BoneToken token = tokens->items[index];
        if (token.kind == BONE_TOKEN_EOF || token.span.start >= to) break;
        if (bone_diff_skipped(builder, token, skip_bodies)) {
            gap = true;
            continue;
        }
        if (token.kind == BONE_TOKEN_COMMA) {
            size_t next = index + 1;
            while (next < tokens->count && tokens->items[next].kind != BONE_TOKEN_EOF
                && tokens->items[next].span.start < to
                && bone_diff_skipped(builder, tokens->items[next], skip_bodies)) ++next;
            BoneTokenKind following = next < tokens->count
                && tokens->items[next].span.start < to
                ? tokens->items[next].kind : BONE_TOKEN_EOF;
            if (following == BONE_TOKEN_RIGHT_PAREN || following == BONE_TOKEN_RIGHT_BRACKET
                || following == BONE_TOKEN_RIGHT_BRACE || following == BONE_TOKEN_GREATER
                || following == BONE_TOKEN_EOF) {
                gap = true;
                continue;
            }
        }
        if (have_previous && gap && previous != BONE_TOKEN_LEFT_PAREN
            && previous != BONE_TOKEN_LEFT_BRACKET && token.kind != BONE_TOKEN_RIGHT_PAREN
            && token.kind != BONE_TOKEN_RIGHT_BRACKET) {
            bone_text_append(&text, " ", 1);
        }
        bone_text_append(&text, source + token.span.start, token.span.end - token.span.start);
        previous = token.kind;
        have_previous = true;
        gap = false;
    }
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        return NULL;
    }
    return text.text;
}

static char *bone_diff_copy(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

static char *bone_diff_prefixed(const char *prefix, char *text) {
    if (text == NULL) return NULL;
    if (prefix == NULL) return text;
    BoneText joined = {0};
    bone_text_append_string(&joined, prefix);
    bone_text_append_string(&joined, ": ");
    bone_text_append_string(&joined, text);
    free(text);
    if (!bone_text_finish(&joined)) {
        bone_text_free(&joined);
        return NULL;
    }
    return joined.text;
}

/* Finds the first token of kind at bracket depth zero in [from, to). */
static bool bone_diff_find(
    const BoneSurfaceBuilder *builder,
    size_t from,
    size_t to,
    BoneTokenKind kind,
    bool track_angles,
    BoneToken *found
) {
    const BoneTokens *tokens = &builder->file->tokens;
    int depth = 0;
    for (size_t index = bone_declaration_token_at(tokens, from); index < tokens->count; ++index) {
        BoneToken token = tokens->items[index];
        if (token.kind == BONE_TOKEN_EOF || token.span.start >= to) break;
        if (bone_diff_trivia(token.kind)) continue;
        if (depth == 0 && token.kind == kind) {
            *found = token;
            return true;
        }
        if (token.kind == BONE_TOKEN_LEFT_PAREN || token.kind == BONE_TOKEN_LEFT_BRACKET
            || token.kind == BONE_TOKEN_LEFT_BRACE
            || (track_angles && token.kind == BONE_TOKEN_LESS)) ++depth;
        if (token.kind == BONE_TOKEN_RIGHT_PAREN || token.kind == BONE_TOKEN_RIGHT_BRACKET
            || token.kind == BONE_TOKEN_RIGHT_BRACE
            || (track_angles && token.kind == BONE_TOKEN_GREATER)) --depth;
    }
    return false;
}

/* End of a parameter list that opens at open, or open's end when unbalanced. */
static size_t bone_diff_parameters_end(const BoneSurfaceBuilder *builder, BoneToken open) {
    const BoneTokens *tokens = &builder->file->tokens;
    int depth = 0;
    for (size_t index = bone_declaration_token_at(tokens, open.span.start);
         index < tokens->count; ++index) {
        BoneToken token = tokens->items[index];
        if (token.kind == BONE_TOKEN_EOF) break;
        if (token.kind == BONE_TOKEN_LEFT_PAREN) ++depth;
        if (token.kind == BONE_TOKEN_RIGHT_PAREN && --depth == 0) return token.span.end;
    }
    return open.span.end;
}

/* Generic parameters, parameters with access modes, and the result type. */
static char *bone_diff_function_signature(
    const BoneSurfaceBuilder *builder,
    BoneSpan name,
    BoneSpan return_type,
    size_t end
) {
    BoneToken open;
    if (!bone_diff_find(builder, name.end, end, BONE_TOKEN_LEFT_PAREN, true, &open)) {
        return bone_diff_collapse(builder, name.end, name.end, false);
    }
    size_t signature_end = bone_diff_parameters_end(builder, open);
    if (return_type.end > signature_end && return_type.end <= end) {
        signature_end = return_type.end;
    }
    return bone_diff_collapse(builder, name.end, signature_end, false);
}

static void bone_diff_effects(
    BoneSurfaceBuilder *builder,
    BoneEffectId first,
    bool has_clause,
    const char *prefix
) {
    const BoneSyntaxTree *tree = &builder->file->tree;
    if (!has_clause) {
        bone_strings_add(builder->surface, &builder->surface->effects,
            bone_diff_prefixed(prefix, bone_diff_copy("(no effects clause)", 19)));
        return;
    }
    size_t steps = 0;
    for (BoneEffectId effect = first; effect != BONE_AST_NONE && effect < tree->effect_count
         && steps++ < tree->effect_count; effect = tree->effects[effect].next) {
        BoneSpan span = tree->effects[effect].span;
        /* What a declaration can fail with is compared as its own facet. */
        if (tree->effects[effect].is_fails
            && tree->effects[effect].error_type < tree->type_count) {
            BoneSpan type = tree->types[tree->effects[effect].error_type].span;
            bone_strings_add(builder->surface, &builder->surface->error_types,
                bone_diff_prefixed(prefix,
                    bone_diff_collapse(builder, type.start, type.end, false)));
            continue;
        }
        bone_strings_add(builder->surface, &builder->surface->effects,
            bone_diff_prefixed(prefix, bone_diff_collapse(builder, span.start, span.end, false)));
    }
}

static void bone_diff_authority(BoneSurfaceBuilder *builder, BoneParameterId first, const char *prefix) {
    const BoneSyntaxTree *tree = &builder->file->tree;
    size_t steps = 0;
    for (BoneParameterId parameter = first;
         parameter != BONE_AST_NONE && parameter < tree->parameter_count
             && steps++ < tree->parameter_count;
         parameter = tree->parameters[parameter].next) {
        const BoneParameter *entry = &tree->parameters[parameter];
        if (entry->type_id == BONE_AST_NONE || entry->type_id >= tree->type_count
            || !tree->types[entry->type_id].is_capability) continue;
        bone_strings_add(builder->surface, &builder->surface->authority,
            bone_diff_prefixed(prefix,
                bone_diff_collapse(builder, entry->name.start, entry->type.end, false)));
    }
}

static void bone_diff_contracts(
    BoneSurfaceBuilder *builder,
    BoneContractClauseId first,
    const char *prefix
) {
    const BoneSyntaxTree *tree = &builder->file->tree;
    size_t steps = 0;
    for (BoneContractClauseId clause = first;
         clause != BONE_AST_NONE && clause < tree->contract_clause_count
             && steps++ < tree->contract_clause_count;
         clause = tree->contract_clauses[clause].next) {
        BoneContractClauseKind kind = tree->contract_clauses[clause].kind;
        BoneStrings *list = kind == BONE_CONTRACT_REQUIRES ? &builder->surface->requires
            : kind == BONE_CONTRACT_FAILS ? &builder->surface->fails
            : kind == BONE_CONTRACT_DECREASES ? &builder->surface->decreases
            : &builder->surface->ensures;
        size_t inner = 0;
        for (BoneContractConditionId condition = tree->contract_clauses[clause].first_condition;
             condition != BONE_AST_NONE && condition < tree->contract_condition_count
                 && inner++ < tree->contract_condition_count;
             condition = tree->contract_conditions[condition].next) {
            BoneSpan span = tree->contract_conditions[condition].span;
            bone_strings_add(builder->surface, list, bone_diff_prefixed(prefix,
                bone_diff_collapse(builder, span.start, span.end, false)));
            if (kind == BONE_CONTRACT_FAILS
                && tree->contract_conditions[condition].error != BONE_AST_NONE) {
                bone_strings_add(builder->surface, &builder->surface->guards,
                    bone_diff_prefixed(prefix,
                        bone_diff_collapse(builder, span.start, span.end, false)));
            }
        }
    }
}

static char *bone_diff_span_name(const BoneSurfaceBuilder *builder, BoneSpan span) {
    return bone_diff_collapse(builder, span.start, span.end, false);
}

static void bone_diff_members(BoneSurfaceBuilder *builder) {
    const BoneSyntaxTree *tree = &builder->file->tree;
    const BoneSyntaxItem *item = builder->item;
    BoneSurface *surface = builder->surface;
    if (item->kind == BONE_ITEM_CAPABILITY) {
        size_t steps = 0;
        for (BoneCapabilityMemberId member = item->first_member;
             member != BONE_AST_NONE && member < tree->capability_member_count
                 && steps++ < tree->capability_member_count;
             member = tree->capability_members[member].next) {
            const BoneCapabilityMember *entry = &tree->capability_members[member];
            char *name = bone_diff_span_name(builder, entry->name);
            if (name == NULL) {
                surface->failed = true;
                return;
            }
            bone_strings_add(surface, &surface->shape,
                bone_diff_collapse(builder, entry->span.start, entry->span.end, true));
            bone_diff_effects(builder, entry->first_effect, entry->has_effect_clause, name);
            bone_diff_authority(builder, entry->first_parameter, name);
            bone_diff_contracts(builder, entry->first_contract, name);
            bone_strings_add(surface, &surface->shape_names, name);
        }
        return;
    }
    size_t steps = 0;
    for (BoneTraitMethodId method = item->first_trait_method;
         method != BONE_AST_NONE && method < tree->trait_method_count
             && steps++ < tree->trait_method_count;
         method = tree->trait_methods[method].next) {
        const BoneTraitMethod *entry = &tree->trait_methods[method];
        char *name = bone_diff_span_name(builder, entry->name);
        if (name == NULL) {
            surface->failed = true;
            return;
        }
        bone_strings_add(surface, &surface->shape,
            bone_diff_collapse(builder, entry->span.start, entry->span.end, true));
        bone_diff_effects(builder, entry->first_effect, entry->has_effect_clause, name);
        bone_diff_authority(builder, entry->first_parameter, name);
        bone_diff_contracts(builder, entry->first_contract, name);
        bone_strings_add(surface, &surface->shape_names, name);
    }
}

static void bone_diff_type_shape(BoneSurfaceBuilder *builder) {
    const BoneSyntaxItem *item = builder->item;
    const BoneSyntaxTree *tree = &builder->file->tree;
    BoneSurface *surface = builder->surface;
    size_t end = builder->declaration->end;
    if (item->kind == BONE_ITEM_RECORD) {
        size_t steps = 0;
        for (BoneFieldId field = item->first_field;
             field != BONE_AST_NONE && field < tree->field_count && steps++ < tree->field_count;
             field = tree->fields[field].next) {
            BoneSpan span = tree->fields[field].span;
            bone_strings_add(surface, &surface->shape,
                bone_diff_collapse(builder, span.start, span.end, false));
            bone_strings_add(surface, &surface->shape_names,
                bone_diff_span_name(builder, tree->fields[field].name));
        }
    } else if (item->kind == BONE_ITEM_ENUM) {
        size_t steps = 0;
        for (BoneVariantId variant = item->first_variant;
             variant != BONE_AST_NONE && variant < tree->variant_count
                 && steps++ < tree->variant_count;
             variant = tree->variants[variant].next) {
            BoneSpan span = tree->variants[variant].span;
            bone_strings_add(surface, &surface->shape,
                bone_diff_collapse(builder, span.start, span.end, false));
            bone_strings_add(surface, &surface->shape_names,
                bone_diff_span_name(builder, tree->variants[variant].name));
        }
    } else if (item->kind == BONE_ITEM_TYPE) {
        BoneToken equal;
        BoneToken where;
        size_t start = bone_diff_find(builder, item->name.end, end, BONE_TOKEN_EQUAL, true, &equal)
            ? equal.span.end : item->name.end;
        bool refined = bone_diff_find(builder, start, end, BONE_TOKEN_WHERE, false, &where);
        surface->representation = bone_diff_collapse(builder, start,
            refined ? where.span.start : end, false);
        surface->predicate = refined
            ? bone_diff_collapse(builder, where.span.end, end, false)
            : bone_diff_copy("(none)", 6);
        if (surface->representation == NULL || surface->predicate == NULL) {
            surface->failed = true;
        }
    }
}

static char *bone_diff_docs(const BoneSurfaceBuilder *builder) {
    const BoneTokens *tokens = &builder->file->tokens;
    BoneText text = {0};
    for (size_t index = bone_declaration_token_at(tokens, builder->declaration->start);
         index < tokens->count; ++index) {
        BoneToken token = tokens->items[index];
        if (token.kind == BONE_TOKEN_EOF || token.span.start >= builder->declaration->code_start) {
            break;
        }
        if (!bone_declaration_is_doc_comment(&builder->file->source, token)) continue;
        bone_text_append(&text, builder->file->source.text + token.span.start,
            token.span.end - token.span.start);
        bone_text_append(&text, "\n", 1);
    }
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        return NULL;
    }
    return text.text;
}

static char *bone_diff_body(const BoneSurfaceBuilder *builder) {
    const BoneIndexDeclaration *declaration = builder->declaration;
    const char *source = builder->file->source.text;
    BoneText text = {0};
    if (builder->item->kind == BONE_ITEM_TEST) {
        bone_text_append(&text, source + builder->item->name.end,
            declaration->end - builder->item->name.end);
    }
    for (size_t hole = 0; hole < declaration->hole_count; ++hole) {
        BoneSpan span = builder->index->holes[declaration->first_hole + hole];
        bone_text_append(&text, source + span.start, span.end - span.start);
        bone_text_append(&text, "\n", 1);
    }
    if (!bone_text_finish(&text)) {
        bone_text_free(&text);
        return NULL;
    }
    return text.text;
}

static bool bone_surface_build(
    BoneSurface *surface,
    const BoneDeclarationIndex *index,
    const BoneIndexDeclaration *declaration
) {
    memset(surface, 0, sizeof(*surface));
    BoneSurfaceBuilder builder = {
        .index = index,
        .declaration = declaration,
        .file = &index->files[declaration->file],
        .item = bone_declaration_item(index, declaration),
        .surface = surface,
    };
    const BoneSyntaxItem *item = builder.item;
    size_t end = declaration->end;

    BoneText attributes = {0};
    if (declaration->is_entrypoint) bone_text_append_string(&attributes, "@entry");
    if (declaration->stable != NULL) {
        if (attributes.length != 0) bone_text_append_string(&attributes, " ");
        bone_text_appendf(&attributes, "@stable(\"%s\")", declaration->stable);
    }
    if (attributes.length == 0) bone_text_append_string(&attributes, "(none)");
    if (bone_text_finish(&attributes)) surface->attributes = attributes.text;
    else bone_text_free(&attributes);

    if (item->kind == BONE_ITEM_FUNCTION) {
        surface->signature = bone_diff_function_signature(&builder, item->name,
            item->return_type, end);
        bone_diff_effects(&builder, item->first_effect, item->has_effect_clause, NULL);
        bone_diff_authority(&builder, item->first_parameter, NULL);
        bone_diff_contracts(&builder, item->first_contract, NULL);
    } else if (item->kind == BONE_ITEM_TEST) {
        surface->header = bone_diff_copy("", 0);
    } else if (item->kind == BONE_ITEM_TYPE) {
        BoneToken equal;
        surface->header = bone_diff_find(&builder, item->name.end, end, BONE_TOKEN_EQUAL, true,
            &equal) ? bone_diff_collapse(&builder, item->name.end, equal.span.start, false)
            : bone_diff_copy("", 0);
    } else {
        /* A capability's `: Interface` is its own facet; the header is the
           rest, such as a wrapper's source. */
        size_t header_start = item->name.end;
        if (item->kind == BONE_ITEM_CAPABILITY && item->trait_name.end > item->trait_name.start) {
            surface->implements = bone_diff_copy(builder.file->source.text + item->trait_name.start,
                item->trait_name.end - item->trait_name.start);
            header_start = item->trait_name.end;
        }
        BoneToken brace;
        surface->header = bone_diff_find(&builder, header_start, end, BONE_TOKEN_LEFT_BRACE,
            false, &brace) ? bone_diff_collapse(&builder, header_start, brace.span.start, false)
            : bone_diff_copy("", 0);
    }
    if (item->kind == BONE_ITEM_CAPABILITY || item->kind == BONE_ITEM_TRAIT
        || item->kind == BONE_ITEM_IMPLEMENTATION) {
        bone_diff_members(&builder);
    }
    bone_diff_type_shape(&builder);
    if (surface->signature == NULL) surface->signature = bone_diff_copy("", 0);
    if (surface->header == NULL) surface->header = bone_diff_copy("", 0);
    if (surface->implements == NULL) surface->implements = bone_diff_copy("", 0);
    if (surface->representation == NULL) surface->representation = bone_diff_copy("", 0);
    if (surface->predicate == NULL) surface->predicate = bone_diff_copy("", 0);
    surface->docs = bone_diff_docs(&builder);
    surface->surface = bone_diff_collapse(&builder, declaration->code_start,
        item->kind == BONE_ITEM_TEST ? item->name.end : end, true);
    surface->body = bone_diff_body(&builder);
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
    const BoneIndexDeclaration *key;
} BoneDiffPair;

#define BONE_DIFF_NONE SIZE_MAX

typedef struct {
    const BoneDeclarationIndex *old_index;
    const BoneDeclarationIndex *new_index;
    BoneText *out;
    size_t public_added;
    size_t public_removed;
    size_t public_changed;
    size_t effect_declarations;
    size_t effects_added;
    size_t effects_removed;
    size_t authority_declarations;
    size_t authority_added;
    size_t authority_removed;
    size_t holds_added;
    size_t holds_removed;
    const BoneContractDiffOptions *options;
    size_t contracts_compatible;
    size_t contracts_breaking;
    size_t contracts_unknown;
    /* Declarations whose `decreases` changed: callers see no difference. */
    size_t measures;
    size_t failure_compatible;
    size_t failure_breaking;
    size_t failure_unknown;
    size_t entries;
    /* Which changed lines of declarations and sources of added ones to print. */
    BoneContractDiffSource source;
    /* Set by bone_diff_changed: what changed besides the facets, for the
       entry header ("body", "documentation", "comments"); whether the facet
       lines leave something out that the source shows; and whether a run
       can settle what they leave out: a changed body, with or without
       changed documentation. */
    char other[40];
    bool source_wanted;
    bool body_settles;
    bool docs_changed;
    /* Set by bone_diff_behavior. */
    bool clean;
    /* The changed functions whose entries were left out: same behavior,
       contract kept, nothing else to show. */
    BoneText settled;
    /* Runs functions of both versions on generated inputs; may be NULL. */
    BoneBehavior *behavior;
    /* Receives the paths of the functions that newly break a contract; may
       be NULL. */
    BoneText *newly_broken;
    size_t honored;
    size_t honored_nothing;
    size_t honored_broken;
    size_t honored_broken_before;
    size_t honored_stopped;
    size_t honored_not_checked;
    size_t behavior_differing;
    size_t behavior_silent;
    size_t behavior_same;
    size_t behavior_not_compared;
    bool failed;
} BoneDiffReport;

static const BoneIndexDeclaration *bone_diff_pair_side(
    const BoneDiffReport *report,
    const BoneDiffPair *pair,
    bool prefer_new
) {
    if (pair->new_index != BONE_DIFF_NONE && (prefer_new || pair->old_index == BONE_DIFF_NONE)) {
        return &report->new_index->declarations[pair->new_index];
    }
    return &report->old_index->declarations[pair->old_index];
}

static int bone_diff_compare_pairs(const void *left, const void *right) {
    const BoneIndexDeclaration *a = ((const BoneDiffPair *)left)->key;
    const BoneIndexDeclaration *b = ((const BoneDiffPair *)right)->key;
    int order = strcmp(a->module, b->module);
    /* Tests follow the declarations of their module. */
    if (order == 0) order = (a->kind == BONE_ITEM_TEST) - (b->kind == BONE_ITEM_TEST);
    if (order == 0) order = strcmp(a->name, b->name);
    if (order == 0) {
        order = strcmp(bone_declaration_kind_word(a->kind), bone_declaration_kind_word(b->kind));
    }
    if (order == 0) {
        const BoneDiffPair *x = left;
        const BoneDiffPair *y = right;
        size_t first = x->old_index == BONE_DIFF_NONE ? x->new_index : x->old_index;
        size_t second = y->old_index == BONE_DIFF_NONE ? y->new_index : y->old_index;
        order = first < second ? -1 : first > second ? 1 : 0;
    }
    return order;
}

static bool bone_diff_same_identity(
    const BoneIndexDeclaration *left,
    const BoneIndexDeclaration *right
) {
    if (left->has_id && right->has_id) {
        return left->id.high == right->id.high && left->id.low == right->id.low;
    }
    return left->kind == right->kind && strcmp(left->module, right->module) == 0
        && strcmp(left->name, right->name) == 0;
}

static void bone_diff_line(BoneText *out, const char *label, const char *value) {
    bone_text_appendf(out, "  %s %s\n", label, value);
}

/* A line under another: the input and outcome of an example. */
static void bone_diff_detail(BoneText *out, const char *label, const char *value) {
    bone_text_appendf(out, "    %s %s\n", label, value);
}

/* "changed public function m::f (body)": what besides the facets changed is
   named in parentheses; a declaration that is not marked public is private. */
static void bone_diff_entry_header(
    BoneText *out,
    const char *status,
    const BoneIndexDeclaration *declaration,
    const char *other
) {
    bone_text_appendf(out, "%s %s%s ", status,
        declaration->is_public && declaration->kind != BONE_ITEM_TEST
            && declaration->kind != BONE_ITEM_IMPLEMENTATION ? "public " : "",
        bone_declaration_kind_word(declaration->kind));
    bone_declaration_append_path(out, declaration);
    if (other != NULL && other[0] != '\0') bone_text_appendf(out, " (%s)", other);
    bone_text_append_string(out, "\n");
}

static void bone_diff_was_now(BoneText *out, const char *facet, const char *was, const char *now) {
    char label[48];
    snprintf(label, sizeof(label), "%s was:", facet);
    bone_diff_line(out, label, was[0] == '\0' ? "(none)" : was);
    snprintf(label, sizeof(label), "%s now:", facet);
    bone_diff_line(out, label, now[0] == '\0' ? "(none)" : now);
}

/* Lists items of one side the other lacks; returns how many. */
static size_t bone_diff_set_lines(
    BoneText *out,
    const char *label,
    const BoneStrings *from,
    const BoneStrings *against
) {
    size_t count = 0;
    for (size_t index = 0; index < from->count; ++index) {
        if (bone_strings_contains(against, from->items[index])) continue;
        bone_diff_line(out, label, from->items[index]);
        ++count;
    }
    return count;
}

/* Whether the guards both versions have are tried in a different order. */
static bool bone_diff_guards_reordered(const BoneStrings *was, const BoneStrings *now) {
    size_t next = 0;
    for (size_t index = 0; index < was->count; ++index) {
        if (!bone_strings_contains(now, was->items[index])) continue;
        while (next < now->count && !bone_strings_contains(was, now->items[next])) ++next;
        if (next == now->count || strcmp(was->items[index], now->items[next]) != 0) {
            return true;
        }
        ++next;
    }
    return false;
}

/* Whether a guard was taken away from before one that stays. */
static bool bone_diff_guards_exposed(const BoneStrings *was, const BoneStrings *now) {
    bool removed = false;
    for (size_t index = 0; index < was->count; ++index) {
        if (!bone_strings_contains(now, was->items[index])) removed = true;
        else if (removed) return true;
    }
    return false;
}

static void bone_diff_path_text(BoneText *out, const BoneIndexDeclaration *declaration) {
    bone_declaration_append_path(out, declaration);
}

/* Index of name in list, or SIZE_MAX. */
static size_t bone_strings_find(const BoneStrings *list, const char *name) {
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
static bool bone_diff_shape(BoneText *out, const char *noun, const BoneSurface *was,
    const BoneSurface *now) {
    char label[48];
    bool changed = false;
    bool aligned = was->shape.count == was->shape_names.count
        && now->shape.count == now->shape_names.count;
    for (size_t index = 0; index < now->shape.count; ++index) {
        if (bone_strings_contains(&was->shape, now->shape.items[index])) continue;
        size_t previous = aligned
            ? bone_strings_find(&was->shape_names, now->shape_names.items[index]) : SIZE_MAX;
        if (previous == SIZE_MAX) {
            snprintf(label, sizeof(label), "%s added:", noun);
            bone_diff_line(out, label, now->shape.items[index]);
        } else {
            snprintf(label, sizeof(label), "%s was:", noun);
            bone_diff_line(out, label, was->shape.items[previous]);
            snprintf(label, sizeof(label), "%s now:", noun);
            bone_diff_line(out, label, now->shape.items[index]);
        }
        changed = true;
    }
    for (size_t index = 0; index < was->shape.count; ++index) {
        if (bone_strings_contains(&now->shape, was->shape.items[index])) continue;
        if (aligned && bone_strings_find(&now->shape_names, was->shape_names.items[index])
            != SIZE_MAX) continue;
        snprintf(label, sizeof(label), "%s removed:", noun);
        bone_diff_line(out, label, was->shape.items[index]);
        changed = true;
    }
    if (!changed && !bone_strings_same_sequence(&was->shape, &now->shape)) {
        snprintf(label, sizeof(label), "%ss:", noun);
        bone_diff_line(out, label, "reordered");
        changed = true;
    }
    return changed;
}

/* ---- Source lines ----------------------------------------------------------- */

typedef struct {
    const char *start;
    size_t length;
} BoneDiffSourceLine;

typedef struct {
    char mark;
    BoneDiffSourceLine line;
} BoneDiffEdit;

/* Unchanged lines kept on each side of a change. */
#define BONE_DIFF_CONTEXT 3
/* Above this many cell pairs the middle of a change is not aligned. */
#define BONE_DIFF_ALIGN_LIMIT ((size_t)1 << 22)

static BoneDiffSourceLine *bone_diff_split_lines(const char *text, size_t length, size_t *count) {
    size_t lines = 0;
    for (size_t index = 0; index < length; ++index) lines += text[index] == '\n';
    if (length != 0 && text[length - 1] != '\n') ++lines;
    BoneDiffSourceLine *list = calloc(lines == 0 ? 1 : lines, sizeof(*list));
    if (list == NULL) return NULL;
    size_t start = 0;
    size_t next = 0;
    for (size_t index = 0; index <= length && next < lines; ++index) {
        if (index != length && text[index] != '\n') continue;
        list[next++] = (BoneDiffSourceLine){text + start, index - start};
        start = index + 1;
    }
    *count = lines;
    return list;
}

static bool bone_diff_same_line(BoneDiffSourceLine left, BoneDiffSourceLine right) {
    return left.length == right.length && memcmp(left.start, right.start, left.length) == 0;
}

static void bone_diff_source_line(BoneText *out, char mark, BoneDiffSourceLine line) {
    /* The mark, as in a unified diff; no trailing space on an empty line. */
    if (line.length != 0 || mark != ' ') bone_text_append(out, &mark, 1);
    bone_text_append(out, line.start, line.length);
    bone_text_append(out, "\n", 1);
}

/*
 * Prints the lines of a changed text, a declaration or its documentation:
 * removed lines marked '-', added lines '+', and up to BONE_DIFF_CONTEXT
 * unchanged lines around each change, with longer unchanged runs replaced by
 * their length. The alignment is a longest common subsequence of whole lines.
 */
static void bone_diff_source_changes(
    BoneDiffReport *report,
    const char *old_text,
    size_t old_length,
    const char *new_text,
    size_t new_length
) {
    BoneText *out = report->out;
    size_t old_count = 0;
    size_t new_count = 0;
    BoneDiffSourceLine *was = bone_diff_split_lines(old_text, old_length, &old_count);
    BoneDiffSourceLine *now = bone_diff_split_lines(new_text, new_length, &new_count);
    BoneDiffEdit *edits = was == NULL || now == NULL || old_count > SIZE_MAX / 2 - new_count
        ? NULL : calloc(old_count + new_count + 1, sizeof(*edits));
    if (edits == NULL) {
        free(was);
        free(now);
        report->failed = true;
        return;
    }
    size_t head = 0;
    while (head < old_count && head < new_count && bone_diff_same_line(was[head], now[head])) {
        ++head;
    }
    size_t tail = 0;
    while (tail < old_count - head && tail < new_count - head
        && bone_diff_same_line(was[old_count - 1 - tail], now[new_count - 1 - tail])) ++tail;
    size_t rows = old_count - head - tail;
    size_t columns = new_count - head - tail;
    size_t count = 0;
    for (size_t index = 0; index < head; ++index) edits[count++] = (BoneDiffEdit){' ', now[index]};

    /* lengths[row * (columns + 1) + column]: the longest common subsequence
       of the old lines from row and the new lines from column. */
    uint32_t *lengths = NULL;
    if (rows != 0 && columns != 0 && rows <= BONE_DIFF_ALIGN_LIMIT / columns) {
        lengths = calloc((rows + 1) * (columns + 1), sizeof(*lengths));
    }
    if (lengths != NULL) {
        for (size_t row = rows; row-- > 0;) {
            for (size_t column = columns; column-- > 0;) {
                uint32_t *cell = &lengths[row * (columns + 1) + column];
                if (bone_diff_same_line(was[head + row], now[head + column])) {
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
                && bone_diff_same_line(was[head + row], now[head + column])) {
                edits[count++] = (BoneDiffEdit){' ', now[head + column]};
                ++row;
                ++column;
            } else if (row < rows && (column == columns
                || lengths[(row + 1) * (columns + 1) + column]
                    >= lengths[row * (columns + 1) + column + 1])) {
                edits[count++] = (BoneDiffEdit){'-', was[head + row++]};
            } else {
                edits[count++] = (BoneDiffEdit){'+', now[head + column++]};
            }
        }
        free(lengths);
    } else {
        for (size_t row = 0; row < rows; ++row) {
            edits[count++] = (BoneDiffEdit){'-', was[head + row]};
        }
        for (size_t column = 0; column < columns; ++column) {
            edits[count++] = (BoneDiffEdit){'+', now[head + column]};
        }
    }
    for (size_t index = 0; index < tail; ++index) {
        edits[count++] = (BoneDiffEdit){' ', now[new_count - tail + index]};
    }

    size_t index = 0;
    while (index < count) {
        if (edits[index].mark != ' ') {
            bone_diff_source_line(out, edits[index].mark, edits[index].line);
            ++index;
            continue;
        }
        size_t end = index;
        while (end < count && edits[end].mark == ' ') ++end;
        size_t leading = index == 0 ? 0 : BONE_DIFF_CONTEXT;
        size_t trailing = end == count ? 0 : BONE_DIFF_CONTEXT;
        size_t length = end - index;
        if (length <= leading + trailing + 1) {
            for (; index < end; ++index) bone_diff_source_line(out, ' ', edits[index].line);
            continue;
        }
        for (size_t line = 0; line < leading; ++line) {
            bone_diff_source_line(out, ' ', edits[index + line].line);
        }
        bone_text_appendf(out, "  (%zu unchanged lines)\n", length - leading - trailing);
        for (size_t line = end - trailing; line < end; ++line) {
            bone_diff_source_line(out, ' ', edits[line].line);
        }
        index = end;
    }
    free(edits);
    free(was);
    free(now);
}

/* Prints every line of an added declaration marked '+'. */
static void bone_diff_source_added(BoneDiffReport *report, const BoneIndexDeclaration *declaration) {
    size_t count = 0;
    BoneDiffSourceLine *lines = bone_diff_split_lines(declaration->text,
        declaration->text_length, &count);
    if (lines == NULL) {
        report->failed = true;
        return;
    }
    for (size_t index = 0; index < count; ++index) {
        bone_diff_source_line(report->out, '+', lines[index]);
    }
    free(lines);
}

/* The names held by the declaration with identity id, as a range of held. */
static void bone_diff_held_range(const BoneHeldName *held, size_t count,
    const BoneIndexDeclaration *declaration, size_t *first, size_t *end) {
    *first = 0;
    *end = 0;
    if (held == NULL || !declaration->has_id) return;
    size_t index = 0;
    while (index < count && (held[index].id.high != declaration->id.high
        || held[index].id.low != declaration->id.low)) ++index;
    *first = index;
    while (index < count && held[index].id.high == declaration->id.high
        && held[index].id.low == declaration->id.low) ++index;
    *end = index;
}

static bool bone_diff_held_has(const BoneHeldName *held, size_t first, size_t end, const char *name) {
    for (size_t index = first; index < end; ++index) {
        if (strcmp(held[index].name, name) == 0) return true;
    }
    return false;
}

/* The holds facets: what the declaration holds only now and only before,
   and for one that moved, all it holds. The number of lines of the first two. */
static size_t bone_diff_holds(
    BoneDiffReport *report,
    const BoneIndexDeclaration *old_declaration,
    const BoneIndexDeclaration *new_declaration,
    bool moved
) {
    const BoneContractDiffOptions *options = report->options;
    if (options == NULL) return 0;
    size_t was_first, was_end, now_first, now_end;
    bone_diff_held_range(options->old_held, options->old_held_count, old_declaration,
        &was_first, &was_end);
    bone_diff_held_range(options->new_held, options->new_held_count, new_declaration,
        &now_first, &now_end);
    size_t added = 0;
    size_t removed = 0;
    for (size_t index = now_first; index < now_end; ++index) {
        if (bone_diff_held_has(options->old_held, was_first, was_end, options->new_held[index].name)) continue;
        bone_diff_line(report->out, "holds added:", options->new_held[index].name);
        ++added;
    }
    for (size_t index = was_first; index < was_end; ++index) {
        if (bone_diff_held_has(options->new_held, now_first, now_end, options->old_held[index].name)) continue;
        bone_diff_line(report->out, "holds removed:", options->old_held[index].name);
        ++removed;
    }
    if (moved && now_end > now_first) {
        BoneText all = {0};
        for (size_t index = now_first; index < now_end; ++index) {
            if (index != now_first) bone_text_append_string(&all, ", ");
            bone_text_append_string(&all, options->new_held[index].name);
        }
        if (bone_text_finish(&all)) bone_diff_line(report->out, "holds:", all.text);
        else report->failed = true;
        bone_text_free(&all);
    }
    report->holds_added += added;
    report->holds_removed += removed;
    return added + removed;
}

static void bone_diff_changed(
    BoneDiffReport *report,
    const BoneIndexDeclaration *old_declaration,
    const BoneIndexDeclaration *new_declaration,
    const BoneSurface *was,
    const BoneSurface *now
) {
    BoneText *out = report->out;
    bool is_test = new_declaration->kind == BONE_ITEM_TEST
        && old_declaration->kind == BONE_ITEM_TEST;
    bool is_public = old_declaration->is_public || new_declaration->is_public;
    bool shape_changed = false;
    bool contract_facets = false;

    if (old_declaration->kind != new_declaration->kind) {
        bone_diff_line(out, "kind was:", bone_declaration_kind_word(old_declaration->kind));
        shape_changed = true;
    }
    if (strcmp(old_declaration->module, new_declaration->module) != 0
        || strcmp(old_declaration->name, new_declaration->name) != 0) {
        BoneText old_path = {0};
        bone_diff_path_text(&old_path, old_declaration);
        if (bone_text_finish(&old_path)) {
            /* The entry header names it now. */
            bone_diff_line(out, "name was:", old_path.text);
        } else {
            report->failed = true;
        }
        bone_text_free(&old_path);
        shape_changed = true;
    }
    if (old_declaration->is_public != new_declaration->is_public
        && new_declaration->kind != BONE_ITEM_TEST
        && new_declaration->kind != BONE_ITEM_IMPLEMENTATION) {
        bone_diff_line(out, "visibility was:", old_declaration->is_public ? "public" : "private");
        if (new_declaration->is_public) ++report->public_added;
        else ++report->public_removed;
        contract_facets = true;
    }
    if (strcmp(was->attributes, now->attributes) != 0) {
        bone_diff_was_now(out, "attributes", was->attributes, now->attributes);
        shape_changed = true;
    }
    if (strcmp(was->header, now->header) != 0) {
        bone_diff_was_now(out, "header", was->header, now->header);
        shape_changed = true;
    }
    /* Implementing an interface makes the capability usable where the
       interface is expected, and binds it to the interface's contracts. */
    if (strcmp(was->implements, now->implements) != 0) {
        if (was->implements[0] != '\0') bone_diff_line(out, "implements removed:", was->implements);
        if (now->implements[0] != '\0') bone_diff_line(out, "implements added:", now->implements);
        shape_changed = true;
    }
    if (strcmp(was->signature, now->signature) != 0) {
        bone_diff_was_now(out, "signature", was->signature, now->signature);
        shape_changed = true;
    }
    if (strcmp(was->representation, now->representation) != 0) {
        bone_diff_was_now(out, "representation", was->representation, now->representation);
        shape_changed = true;
    }
    if (strcmp(was->predicate, now->predicate) != 0) {
        bone_diff_was_now(out, "predicate", was->predicate, now->predicate);
        shape_changed = true;
    }
    const char *noun = new_declaration->kind == BONE_ITEM_RECORD ? "field"
        : new_declaration->kind == BONE_ITEM_ENUM ? "variant"
        : new_declaration->kind == BONE_ITEM_CAPABILITY ? "operation" : "method";
    if (bone_diff_shape(out, noun, was, now)) shape_changed = true;

    size_t effects_added = bone_diff_set_lines(out, "effects added:", &now->effects, &was->effects);
    size_t effects_removed
        = bone_diff_set_lines(out, "effects removed:", &was->effects, &now->effects);
    if (effects_added + effects_removed != 0) {
        ++report->effect_declarations;
        report->effects_added += effects_added;
        report->effects_removed += effects_removed;
        contract_facets = true;
    }
    size_t authority_added
        = bone_diff_set_lines(out, "authority added:", &now->authority, &was->authority);
    size_t authority_removed
        = bone_diff_set_lines(out, "authority removed:", &was->authority, &now->authority);
    bool moved = strcmp(old_declaration->module, new_declaration->module) != 0
        || strcmp(old_declaration->name, new_declaration->name) != 0;
    size_t holds_changed = bone_diff_holds(report, old_declaration, new_declaration, moved);
    if (authority_added + authority_removed + holds_changed != 0) {
        ++report->authority_declarations;
        report->authority_added += authority_added;
        report->authority_removed += authority_removed;
        contract_facets = true;
    }

    size_t requires_added
        = bone_diff_set_lines(out, "requires added:", &now->requires, &was->requires);
    size_t requires_removed
        = bone_diff_set_lines(out, "requires removed:", &was->requires, &now->requires);
    size_t ensures_added = bone_diff_set_lines(out, "ensures added:", &now->ensures, &was->ensures);
    size_t ensures_removed
        = bone_diff_set_lines(out, "ensures removed:", &was->ensures, &now->ensures);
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
        bone_diff_line(out, "contract:", classification);
        contract_facets = true;
    }

    /* The measure is what shows that a recursive function ends. */
    if (bone_diff_set_lines(out, "decreases added:", &now->decreases, &was->decreases)
        + bone_diff_set_lines(out, "decreases removed:", &was->decreases, &now->decreases)
        != 0) {
        ++report->measures;
        contract_facets = true;
    }

    /* Failure: a caller is only safe from a change that takes failures away. */
    size_t failure_added
        = bone_diff_set_lines(out, "error types added:", &now->error_types, &was->error_types)
        + bone_diff_set_lines(out, "fails added:", &now->fails, &was->fails);
    size_t failure_removed
        = bone_diff_set_lines(out, "error types removed:", &was->error_types,
            &now->error_types)
        + bone_diff_set_lines(out, "fails removed:", &was->fails, &now->fails);
    /* Guards are tried in written order, and one that holds keeps the later
       ones from being evaluated. So the order of the guards both versions
       have is part of when the function fails, and taking away a guard from
       before one that stays changes which cases reach that one. */
    bool guards_reordered = bone_diff_guards_reordered(&was->guards, &now->guards);
    bool guards_exposed = bone_diff_guards_exposed(&was->guards, &now->guards);
    if (guards_reordered) bone_diff_line(out, "fails order:", "guards reordered");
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
        bone_diff_line(out, "failure:", classification);
        contract_facets = true;
    }

    bool docs_changed = strcmp(was->docs, now->docs) != 0;
    bool classified = shape_changed || contract_facets;
    bool unclassified = false;
    if (!classified && strcmp(was->surface, now->surface) != 0) {
        bone_diff_line(out, "declaration:", "changed (not classified)");
        classified = true;
        shape_changed = true;
        unclassified = true;
    }
    bool body_changed = strcmp(was->body, now->body) != 0;
    bool comments_only = !body_changed && !classified && !docs_changed;
    snprintf(report->other, sizeof(report->other), "%s%s%s%s",
        body_changed && !is_test ? "body" : "",
        body_changed && !is_test && docs_changed ? ", " : "",
        docs_changed ? "documentation" : "", comments_only ? "comments" : "");
    /* Source lines show what the facet lines do not spell out: a changed
       body, changed documentation or comments, and an unclassified change. */
    report->source_wanted = body_changed || docs_changed || comments_only || unclassified;
    report->body_settles = body_changed && !unclassified && !is_test;
    report->docs_changed = docs_changed;
    if (shape_changed && is_public && old_declaration->is_public == new_declaration->is_public) {
        ++report->public_changed;
    }
}

static const char *bone_diff_plural(size_t count, const char *one, const char *many) {
    return count == 1 ? one : many;
}

/*
 * "on 3 of 200 generated inputs"; with inputs that are calls the tests make,
 * "on 3 of 212 inputs (12 from the tests)".
 */
static void bone_diff_inputs(char *line, size_t capacity, size_t count, size_t of,
    size_t from_tests) {
    int written = count == of
        ? snprintf(line, capacity, "on %zu %s%s", of, from_tests == 0 ? "generated " : "",
            bone_diff_plural(of, "input", "inputs"))
        : snprintf(line, capacity, "on %zu of %zu %s%s", count, of,
            from_tests == 0 ? "generated " : "", bone_diff_plural(of, "input", "inputs"));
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
    /* It ran and broke no contract, not even as before the change. */
    bool clean;
    bool has_ensures;
    /* Why it was not run, when it was not; the comparison then does not
       repeat the reason. */
    char not_run[96];
} BoneDiffChecked;

/*
 * Runs a function of the new version on generated inputs its `requires`
 * admits, with its contracts checked, and prints what came of it. With
 * old_declaration, the same function in the old version, an input the new
 * version stops on is given to the old one too, and the line says how much
 * was there before the change. An input on which it stopped on a defect is
 * shown only when show_defect is set: where the versions were compared, the
 * comparison says whether the defect is new. No input is shown when shown_now,
 * what the new version did with the input the comparison shows, is the same
 * outcome: that example shows it already.
 */
static BoneDiffChecked bone_diff_honored(BoneDiffReport *report,
    const BoneIndexDeclaration *old_declaration, const BoneIndexDeclaration *declaration,
    bool show_defect, const char *shown_now) {
    BoneDiffChecked checked = {0};
    if (report->behavior == NULL || declaration->kind != BONE_ITEM_FUNCTION) return checked;
    BoneText *out = report->out;
    BoneBehaviorCheck check = {0};
    if (!declaration->has_id) {
        snprintf(check.reason, sizeof(check.reason), "it has no identity");
    } else if (!bone_behavior_check(report->behavior,
        old_declaration != NULL && old_declaration->has_id ? &old_declaration->id : NULL,
        declaration->id, &check)) {
        report->failed = true;
        return checked;
    }
    checked.has_ensures = check.has_ensures;
    char line[224];
    char inputs[96];
    bool example = show_defect;
    if (check.verdict == BONE_BEHAVIOR_NOT_CHECKED) {
        ++report->honored_not_checked;
        snprintf(checked.not_run, sizeof(checked.not_run), "%s", check.reason);
        bone_diff_line(out, "not run:", check.reason);
    } else if (check.verdict == BONE_BEHAVIOR_BROKEN) {
        /* What the old version broke on the same input is not the change's. */
        checked.kept = check.broken == check.broken_before;
        if (checked.kept) {
            ++report->honored_broken_before;
        } else {
            ++report->honored_broken;
            if (report->newly_broken != NULL) {
                if (report->newly_broken->length != 0) {
                    bone_text_append_string(report->newly_broken, ", ");
                }
                bone_declaration_append_path(report->newly_broken, declaration);
            }
        }
        /* An input only for a contract the change broke: one the old
           version broke as well is a hole the package already had. */
        example = !checked.kept;
        size_t length = 0;
        if (!check.takes_arguments) {
            snprintf(line, sizeof(line), "when run (it takes no arguments)");
        } else {
            bone_diff_inputs(line, sizeof(line), check.broken, check.inputs, check.from_tests);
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
        bone_diff_line(out, "contract broken:", line);
    } else {
        checked.kept = true;
        checked.clean = true;
        if (check.stopped != 0) ++report->honored_stopped;
        else if (check.has_ensures) ++report->honored;
        else ++report->honored_nothing;
        /* Without an `ensures` there is nothing about the result to honor:
           a function that states none and did not stop gets no line, and
           the summary counts it. */
        if (!check.takes_arguments) {
            if (check.stopped != 0) {
                bone_diff_line(out, "stopped on a defect:", "when run (it takes no arguments)");
            } else if (check.has_ensures) {
                bone_diff_line(out, "contract honored:", "when run (it takes no arguments)");
            }
        } else if (check.stopped != 0 && check.has_ensures) {
            bone_diff_inputs(inputs, sizeof(inputs), check.inputs - check.stopped,
                check.inputs, check.from_tests);
            snprintf(line, sizeof(line), "%s; stopped on a defect on the other %zu", inputs,
                check.stopped);
            bone_diff_line(out, "contract honored:", line);
        } else if (check.stopped != 0) {
            bone_diff_inputs(inputs, sizeof(inputs), check.stopped, check.inputs, check.from_tests);
            bone_diff_line(out, "stopped on a defect:", inputs);
        } else if (check.has_ensures) {
            bone_diff_inputs(inputs, sizeof(inputs), check.inputs, check.inputs, check.from_tests);
            bone_diff_line(out, "contract honored:", inputs);
        }
    }
    if (example && check.outcome != NULL
        && (shown_now == NULL || strcmp(shown_now, check.outcome) != 0)) {
        if (check.input != NULL) bone_diff_detail(out, "with:", check.input);
        bone_diff_detail(out, "result:", check.outcome);
    }
    bone_behavior_check_free(&check);
    return checked;
}

/*
 * Runs a function both versions have on generated inputs. In the entry of a
 * changed function every verdict gets a line, after the check of the new
 * version against its contract; a function whose text is unchanged gets an
 * entry of its own, `affected`, only when it was seen to behave differently.
 * Returns whether the function was run and nothing asks for a look at its
 * source: the versions did the same and no contract was newly broken. Sets
 * report->clean when, besides, it broke no contract, not even as before.
 */
static bool bone_diff_behavior(
    BoneDiffReport *report,
    const BoneIndexDeclaration *old_declaration,
    const BoneIndexDeclaration *new_declaration,
    bool in_entry,
    bool same_signature
) {
    if (report->behavior == NULL || old_declaration->kind != BONE_ITEM_FUNCTION
        || new_declaration->kind != BONE_ITEM_FUNCTION) return false;
    BoneText *out = report->out;
    BoneBehaviorResult result = {0};
    if (!same_signature) {
        snprintf(result.reason, sizeof(result.reason), "its signature changed");
    } else if (!old_declaration->has_id || !new_declaration->has_id) {
        snprintf(result.reason, sizeof(result.reason), "it has no identity");
    } else if (!bone_behavior_compare(report->behavior, old_declaration->id,
        new_declaration->id, &result)) {
        report->failed = true;
        return false;
    }
    if (!in_entry && result.verdict != BONE_BEHAVIOR_DIFFERS) {
        if (result.verdict == BONE_BEHAVIOR_SAME) ++report->behavior_same;
        else ++report->behavior_not_compared;
        bone_behavior_result_free(&result);
        return false;
    }
    if (!in_entry) {
        bone_diff_entry_header(out, "affected", new_declaration, NULL);
        ++report->entries;
    }
    BoneDiffChecked checked = bone_diff_honored(report,
        same_signature ? old_declaration : NULL, new_declaration,
        result.verdict == BONE_BEHAVIOR_NOT_COMPARED,
        result.verdict == BONE_BEHAVIOR_DIFFERS ? result.now : NULL);
    if (report->failed) {
        bone_behavior_result_free(&result);
        return false;
    }
    char line[320];
    char inputs[96];
    switch (result.verdict) {
        case BONE_BEHAVIOR_NOT_COMPARED:
            ++report->behavior_not_compared;
            /* The check said why it did not run the function, when it is
               the same reason. */
            if (strcmp(checked.not_run, result.reason) != 0) {
                bone_diff_line(out, "not compared:", result.reason);
            }
            break;
        case BONE_BEHAVIOR_SAME:
            ++report->behavior_same;
            if (!result.takes_arguments) {
                snprintf(line, sizeof(line), "same (it takes no arguments)");
            } else {
                bone_diff_inputs(inputs, sizeof(inputs), result.inputs, result.inputs,
                    result.from_tests);
                /* How much of the evidence is about calls that succeed. */
                if (result.returned != result.inputs) {
                    snprintf(line, sizeof(line), "same %s, %zu of which returned", inputs,
                        result.returned);
                } else {
                    snprintf(line, sizeof(line), "same %s", inputs);
                }
            }
            bone_diff_line(out, "behavior:", line);
            break;
        case BONE_BEHAVIOR_DIFFERS: {
            ++report->behavior_differing;
            size_t length = 0;
            if (!result.takes_arguments) {
                length = (size_t)snprintf(line, sizeof(line), "differs (it takes no arguments)");
            } else {
                bone_diff_inputs(inputs, sizeof(inputs), result.differing, result.inputs,
                    result.from_tests);
                length = (size_t)snprintf(line, sizeof(line), "differs %s", inputs);
            }
            /* What the contract says about the differences: where the new
               version does something its contract allows, the contract does
               not tell the versions apart. */
            size_t allowed = result.differing - result.breaking - result.refused
                - result.stopped;
            if (allowed == result.differing) {
                ++report->behavior_silent;
                snprintf(line + length, sizeof(line) - length, "; %s",
                    !checked.has_ensures ? "no ensures to tell them apart"
                    : result.differing == 1 ? "allowed by the contract"
                    : "all allowed by the contract");
            } else {
                const struct { size_t count; const char *what; } parts[] = {
                    {result.breaking, "break a contract"},
                    {result.refused, "refused by the new version"},
                    {result.stopped, "stop on a defect"},
                    {allowed, "allowed by the contract"},
                };
                const char *separator = "; ";
                for (size_t index = 0; index < sizeof(parts) / sizeof(parts[0]); ++index) {
                    if (parts[index].count == 0 || length >= sizeof(line)) continue;
                    int written = snprintf(line + length, sizeof(line) - length, "%s%zu %s",
                        separator, parts[index].count, parts[index].what);
                    if (written > 0) length += (size_t)written;
                    separator = ", ";
                }
            }
            bone_diff_line(out, "behavior:", line);
            if (result.input != NULL) bone_diff_detail(out, "with:", result.input);
            bone_diff_detail(out, "was:", result.was);
            bone_diff_detail(out, "now:", result.now);
            break;
        }
    }
    bool settled = checked.kept && result.verdict == BONE_BEHAVIOR_SAME;
    report->clean = settled && checked.clean;
    bone_behavior_result_free(&result);
    return settled;
}

static void bone_diff_pair(BoneDiffReport *report, const BoneDiffPair *pair) {
    BoneText *out = report->out;
    if (pair->old_index == BONE_DIFF_NONE || pair->new_index == BONE_DIFF_NONE) {
        bool added = pair->old_index == BONE_DIFF_NONE;
        const BoneIndexDeclaration *declaration = bone_diff_pair_side(report, pair, added);
        bone_diff_entry_header(out, added ? "added" : "removed", declaration, NULL);
        if (added) (void)bone_diff_honored(report, NULL, declaration, true, NULL);
        if (added && report->source != BONE_DIFF_SOURCE_NONE && !report->failed) {
            bone_diff_source_added(report, declaration);
        }
        ++report->entries;
        if (declaration->kind != BONE_ITEM_TEST && declaration->is_public) {
            if (added) ++report->public_added;
            else ++report->public_removed;
        }
        return;
    }
    const BoneIndexDeclaration *old_declaration
        = &report->old_index->declarations[pair->old_index];
    const BoneIndexDeclaration *new_declaration
        = &report->new_index->declarations[pair->new_index];
    if (old_declaration->text_length == new_declaration->text_length
        && memcmp(old_declaration->text, new_declaration->text,
            old_declaration->text_length) == 0
        && old_declaration->kind == new_declaration->kind
        && strcmp(old_declaration->module, new_declaration->module) == 0
        && strcmp(old_declaration->name, new_declaration->name) == 0) {
        /* Its text is the same; what it calls, and so what it holds, may
           not be. */
        BoneText entry = {0};
        report->out = &entry;
        if (bone_diff_holds(report, old_declaration, new_declaration, false) != 0) {
            ++report->authority_declarations;
            report->out = out;
            bone_diff_entry_header(out, "changed", new_declaration, NULL);
            if (bone_text_finish(&entry)) bone_text_append(out, entry.text, entry.length);
            ++report->entries;
        }
        report->out = out;
        if (entry.failed) report->failed = true;
        bone_text_free(&entry);
        (void)bone_diff_behavior(report, old_declaration, new_declaration, false, true);
        return;
    }
    BoneSurface was;
    BoneSurface now;
    bool built = bone_surface_build(&was, report->old_index, old_declaration);
    built = bone_surface_build(&now, report->new_index, new_declaration) && built;
    if (built) {
        /* The entry is written apart first: it is left out when all it
           would say is that a body changed and was seen to keep its
           contract and to behave as before. */
        BoneText entry = {0};
        report->out = &entry;
        report->clean = false;
        bone_diff_changed(report, old_declaration, new_declaration, &was, &now);
        bool facets = entry.length != 0;
        bool settled = bone_diff_behavior(report, old_declaration, new_declaration, true,
            strcmp(was.signature, now.signature) == 0) && report->body_settles;
        bool shown = report->source == BONE_DIFF_SOURCE_ALL
            || (report->source == BONE_DIFF_SOURCE_WHERE_NEEDED && !settled);
        if (report->source_wanted && shown && !report->failed) {
            bone_diff_source_changes(report, old_declaration->text,
                old_declaration->text_length, new_declaration->text,
                new_declaration->text_length);
        } else if (settled && report->docs_changed && !report->failed
            && report->source != BONE_DIFF_SOURCE_NONE) {
            /* Documentation is read, not run. */
            bone_diff_source_changes(report, was.docs, strlen(was.docs), now.docs,
                strlen(now.docs));
        }
        report->out = out;
        if (settled && report->clean && !facets && !report->docs_changed
            && report->source != BONE_DIFF_SOURCE_ALL) {
            if (report->settled.length != 0) bone_text_append_string(&report->settled, ", ");
            bone_declaration_append_path(&report->settled, new_declaration);
        } else {
            bone_diff_entry_header(out, "changed", new_declaration, report->other);
            if (bone_text_finish(&entry)) bone_text_append(out, entry.text, entry.length);
            ++report->entries;
        }
        if (entry.failed) report->failed = true;
        bone_text_free(&entry);
    } else {
        report->failed = true;
    }
    bone_surface_free(&was);
    bone_surface_free(&now);
}

/*
 * The summary: a line for each facet callers depend on that changed, counted
 * by how it changed, then the counts of the runs and the changed functions
 * whose entries were left out. What the entries alone show, such as how many
 * bodies or tests changed, is not counted again.
 */
static void bone_diff_summary(BoneDiffReport *report) {
    BoneText *out = report->out;
    if (report->entries == 0 && report->settled.length == 0) {
        bone_text_append_string(out, "no declaration changes\n");
        return;
    }
    bone_text_append_string(out, "\nsummary\n");
    if (report->public_added + report->public_removed + report->public_changed != 0) {
        bone_text_appendf(out,
            "  public API: %zu added, %zu removed, %zu changed in signature or shape\n",
            report->public_added, report->public_removed, report->public_changed);
    }
    if (report->effect_declarations != 0) {
        bone_text_appendf(out, "  effects: changed in %zu %s (%zu added, %zu removed)\n",
            report->effect_declarations,
            bone_diff_plural(report->effect_declarations, "declaration", "declarations"),
            report->effects_added, report->effects_removed);
    }
    if (report->authority_declarations != 0) {
        bone_text_appendf(out,
            "  authority: changed in %zu %s (%zu capability %s added, %zu removed",
            report->authority_declarations,
            bone_diff_plural(report->authority_declarations, "declaration", "declarations"),
            report->authority_added,
            bone_diff_plural(report->authority_added, "parameter", "parameters"),
            report->authority_removed);
        if (report->holds_added + report->holds_removed != 0) {
            bone_text_appendf(out, "; %zu holds added, %zu removed",
                report->holds_added, report->holds_removed);
        }
        bone_text_append_string(out, ")\n");
    }
    if (report->options != NULL && report->options->boundaries_summary != NULL
        && report->options->boundaries_summary[0] != '\0') {
        bone_text_appendf(out, "  boundaries: %s\n", report->options->boundaries_summary);
    }
    if (report->contracts_compatible + report->contracts_breaking
        + report->contracts_unknown + report->measures != 0) {
        bone_text_appendf(out, "  contracts: %zu compatible, %zu may break callers, %zu unknown",
            report->contracts_compatible, report->contracts_breaking,
            report->contracts_unknown);
        if (report->measures != 0) {
            bone_text_appendf(out, "; %zu recursion %s changed", report->measures,
                bone_diff_plural(report->measures, "measure", "measures"));
        }
        bone_text_append_string(out, "\n");
    }
    if (report->failure_compatible + report->failure_breaking
        + report->failure_unknown != 0) {
        bone_text_appendf(out, "  failure: %zu compatible, %zu may break callers, %zu unknown\n",
            report->failure_compatible, report->failure_breaking,
            report->failure_unknown);
    }
    if (report->behavior == NULL) {
        bone_text_append_string(out, "  behavior: unknown (not analyzed)\n");
        return;
    }
    /* The functions that were changed, added or affected; a count of none
       is left out after the first. */
    bone_text_appendf(out, "  honored: %zu %s", report->honored,
        bone_diff_plural(report->honored, "function honors its contract",
            "functions honor their contracts"));
    const struct { size_t count; const char *one; const char *many; } parts[] = {
        {report->honored_broken, "breaks one", "break one"},
        {report->honored_broken_before, "breaks one as before", "break one as before"},
        {report->honored_nothing, "states no ensures", "state no ensures"},
        {report->honored_stopped, "stops on a defect", "stop on a defect"},
        {report->honored_not_checked, "not checked", "not checked"},
    };
    for (size_t index = 0; index < sizeof(parts) / sizeof(parts[0]); ++index) {
        if (parts[index].count == 0) continue;
        bone_text_appendf(out, ", %zu %s", parts[index].count,
            bone_diff_plural(parts[index].count, parts[index].one, parts[index].many));
    }
    bone_text_appendf(out, "\n  behavior: %zu %s", report->behavior_differing,
        bone_diff_plural(report->behavior_differing, "function differs", "functions differ"));
    if (report->behavior_silent != 0) {
        bone_text_appendf(out, " (%zu only where the contract is silent)",
            report->behavior_silent);
    }
    bone_text_appendf(out, ", %zu same", report->behavior_same);
    if (report->behavior_not_compared != 0) {
        bone_text_appendf(out, ", %zu not compared", report->behavior_not_compared);
    }
    bone_text_append_string(out, "\n");
    if (report->settled.length != 0 && bone_text_finish(&report->settled)) {
        bone_text_appendf(out, "  same behavior, contract kept, not listed: %s\n",
            report->settled.text);
    }
    uint64_t seed = bone_behavior_seed(report->behavior);
    if (seed != 0) {
        bone_text_appendf(out, "  seed: %llu\n", (unsigned long long)seed);
    }
}

bool bone_contract_diff_render(
    BoneText *out,
    const BoneDeclarationIndex *old_index,
    const BoneDeclarationIndex *new_index,
    const BoneContractDiffOptions *options
) {
    if (out == NULL || old_index == NULL || new_index == NULL) return false;
    size_t capacity = old_index->declaration_count + new_index->declaration_count;
    BoneDiffPair *pairs = capacity == 0 ? NULL : calloc(capacity, sizeof(*pairs));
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
        BoneDiffPair pair = {old_position, BONE_DIFF_NONE,
            &old_index->declarations[old_position]};
        for (size_t new_position = 0; new_position < new_index->declaration_count;
             ++new_position) {
            if (matched[new_position] || !bone_diff_same_identity(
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
            pairs[count++] = (BoneDiffPair){BONE_DIFF_NONE, new_position,
                &new_index->declarations[new_position]};
        }
    }
    BoneDiffReport report = {
        .old_index = old_index,
        .new_index = new_index,
        .out = out,
        .source = options != NULL ? options->source : BONE_DIFF_SOURCE_NONE,
        .newly_broken = options != NULL ? options->newly_broken : NULL,
        .options = options,
    };
    if (options != NULL && options->manifest_entry != NULL && options->manifest_entry[0] != '\0') {
        bone_text_append_string(out, options->manifest_entry);
        ++report.entries;
    }
    /* Two programs with the same declarations are not run against each
       other. */
    for (size_t index = 0; options != NULL && report.behavior == NULL && index < count;
        ++index) {
        const BoneIndexDeclaration *was = pairs[index].old_index == BONE_DIFF_NONE
            ? NULL : &old_index->declarations[pairs[index].old_index];
        const BoneIndexDeclaration *now = pairs[index].new_index == BONE_DIFF_NONE
            ? NULL : &new_index->declarations[pairs[index].new_index];
        if (was == NULL || now == NULL || was->text_length != now->text_length
            || memcmp(was->text, now->text, was->text_length) != 0) {
            report.behavior = options->behavior;
        }
    }
    if (count > 1) qsort(pairs, count, sizeof(*pairs), bone_diff_compare_pairs);
    for (size_t index = 0; index < count && !report.failed; ++index) {
        bone_diff_pair(&report, &pairs[index]);
    }
    if (!report.failed) bone_diff_summary(&report);
    if (report.settled.failed) report.failed = true;
    bone_text_free(&report.settled);
    free(pairs);
    free(matched);
    if (report.failed || (report.newly_broken != NULL && report.newly_broken->failed)) {
        out->failed = true;
    }
    return !out->failed;
}

bool bone_contract_diff_render_declaration(
    BoneText *out,
    const BoneDeclarationIndex *old_index,
    const BoneIndexDeclaration *old_declaration,
    const BoneDeclarationIndex *new_index,
    const BoneIndexDeclaration *new_declaration
) {
    if (out == NULL || old_index == NULL || old_declaration == NULL || new_index == NULL
        || new_declaration == NULL) return false;
    BoneDiffReport report = {
        .old_index = old_index,
        .new_index = new_index,
        .out = out,
    };
    BoneSurface was;
    BoneSurface now;
    bool built = bone_surface_build(&was, old_index, old_declaration);
    built = bone_surface_build(&now, new_index, new_declaration) && built;
    if (built) {
        bone_diff_changed(&report, old_declaration, new_declaration, &was, &now);
        if (report.other[0] != '\0') bone_diff_line(out, "changed:", report.other);
    }
    bone_surface_free(&was);
    bone_surface_free(&now);
    if (!built || report.failed) out->failed = true;
    return !out->failed;
}

bool bone_compilation_contract_diff_render(
    FILE *stream,
    const BoneCompilationSession *old_session,
    const BoneCompilationSession *new_session,
    BoneContractDiffSource source,
    bool compare_behavior,
    uint64_t seed
) {
    BoneDeclarationIndex old_index;
    BoneDeclarationIndex new_index;
    bone_declaration_index_init(&old_index);
    bone_declaration_index_init(&new_index);
    BoneText out = {0};
    BoneContractDiffOptions options = {.source = source};
    if (compare_behavior) {
        options.behavior = bone_behavior_open(bone_compilation_program(old_session),
            bone_compilation_program(new_session), seed);
    }
    BoneHeldName *old_held = NULL;
    BoneHeldName *new_held = NULL;
    BoneBoundaryMeaning *old_meaning = bone_compilation_boundary_meaning(old_session);
    BoneBoundaryMeaning *new_meaning = bone_compilation_boundary_meaning(new_session);
    BoneText manifest_entry = {0};
    BoneText boundaries = {0};
    bool boundaries_known = old_meaning != NULL && new_meaning != NULL
        && bone_compilation_boundary_held_names(old_session, &old_held, &options.old_held_count)
        && bone_compilation_boundary_held_names(new_session, &new_held, &options.new_held_count)
        && bone_boundary_compare(old_meaning, new_meaning, NULL, &manifest_entry, &boundaries, NULL)
        && bone_text_finish(&manifest_entry) && bone_text_finish(&boundaries);
    options.old_held = old_held;
    options.new_held = new_held;
    options.manifest_entry = manifest_entry.text;
    options.boundaries_summary = boundaries.text;
    bool complete = boundaries_known && (!compare_behavior || options.behavior != NULL)
        && bone_compilation_declaration_index(old_session, &old_index)
        && bone_compilation_declaration_index(new_session, &new_index)
        && bone_contract_diff_render(&out, &old_index, &new_index, &options)
        && bone_text_finish(&out);
    if (complete) (void)fwrite(out.text, 1, out.length, stream);
    bone_behavior_close(options.behavior);
    bone_text_free(&out);
    bone_text_free(&manifest_entry);
    bone_text_free(&boundaries);
    bone_boundary_meaning_free(old_meaning);
    bone_boundary_meaning_free(new_meaning);
    for (size_t index = 0; index < options.old_held_count; ++index) free(old_held[index].name);
    for (size_t index = 0; index < options.new_held_count; ++index) free(new_held[index].name);
    free(old_held);
    free(new_held);
    bone_declaration_index_free(&old_index);
    bone_declaration_index_free(&new_index);
    return complete;
}

BoneShowOutcome bone_compilation_show_render(
    FILE *stream,
    FILE *errors,
    const BoneCompilationSession *session,
    const char *target
) {
    BoneDeclarationIndex index;
    bone_declaration_index_init(&index);
    if (!bone_compilation_declaration_index(session, &index)) return BONE_SHOW_NO_MEMORY;
    size_t matches[16];
    size_t count = bone_declaration_resolve(&index, target, matches,
        sizeof(matches) / sizeof(matches[0]));
    BoneText out = {0};
    BoneShowOutcome outcome = BONE_SHOW_PRINTED;
    if (count == 1) {
        const BoneIndexDeclaration *declaration = &index.declarations[matches[0]];
        bone_declaration_append_header(&out, declaration);
        bone_text_append(&out, declaration->text, declaration->text_length);
    } else {
        outcome = BONE_SHOW_NOT_FOUND;
        bone_declaration_append_unresolved(&out, &index, target, matches, count,
            sizeof(matches) / sizeof(matches[0]));
    }
    if (!bone_text_finish(&out)) {
        outcome = BONE_SHOW_NO_MEMORY;
    } else {
        (void)fwrite(out.text, 1, out.length, outcome == BONE_SHOW_PRINTED ? stream : errors);
    }
    bone_text_free(&out);
    bone_declaration_index_free(&index);
    return outcome;
}
