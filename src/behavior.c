#include "bone/behavior.h"

#include "interpreter_internal.h"
#include "validated_ir_internal.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Inputs both versions are run on, and how many may be generated to get them. */
#define BONE_BEHAVIOR_INPUTS 200
#define BONE_BEHAVIOR_ATTEMPTS 800
/* Inputs the old version may fail to finish on before the function is left. */
#define BONE_BEHAVIOR_UNFINISHED 40
/* Values one input may be built from before the rest are the smallest. */
#define BONE_BEHAVIOR_INPUT_NODES 60
#define BONE_BEHAVIOR_TYPE_DEPTH 24
#define BONE_BEHAVIOR_TYPE_ARGUMENTS 8
#define BONE_BEHAVIOR_REFINEMENT_TRIES 20
#define BONE_BEHAVIOR_POOL 96
#define BONE_BEHAVIOR_LOCAL_POOL 32
/* Functions whose literals count as a function's own: it and what it calls. */
#define BONE_BEHAVIOR_CALLEES 12
/* Values of one input that later values of it may repeat. */
#define BONE_BEHAVIOR_SEEN 256
/* How deep a value may be built by calling functions of the program. */
#define BONE_BEHAVIOR_FACTORY_DEPTH 2
/* Bytes of an input or an outcome shown in a result. */
#define BONE_BEHAVIOR_SHOWN 240
#define BONE_BEHAVIOR_STACK_BYTES ((size_t)4 * 1024 * 1024)

/* How many calls of one function are kept from the tests, how many values of
   one type, and how many steps one test may take. */
#define BONE_BEHAVIOR_TEST_CALLS 40
#define BONE_BEHAVIOR_WITNESSES 24
#define BONE_BEHAVIOR_TEST_STEPS 2000000
/* Room to remember every input tried for one function; more than the
   attempts there can be. */
#define BONE_BEHAVIOR_TRIED 2048
/* Generated inputs built from boundary values before random ones, the bounds
   read from one refinement, and the runs spent shrinking one input. */
#define BONE_BEHAVIOR_BOUNDARY_INPUTS 40
#define BONE_BEHAVIOR_BOUNDS 24
#define BONE_BEHAVIOR_BOUNDARY_LENGTH 64
#define BONE_BEHAVIOR_SHRINK_RUNS 500
#define BONE_BEHAVIOR_UNMAPPED (SIZE_MAX - 1)

struct BoneBehavior {
    const BoneValidatedIr *old_program;
    const BoneValidatedIr *new_program;
    /* Literals of both programs. Texts are borrowed from them. */
    int64_t integers[BONE_BEHAVIOR_POOL];
    size_t integer_count;
    const char *texts[BONE_BEHAVIOR_POOL];
    size_t text_count;
    /* For each definition of the old program the one with the same identity
       in the new program, BONE_IR_NONE, or BONE_BEHAVIOR_UNMAPPED; and the same
       for each definition of the new program. */
    BoneIrDefinitionId *definitions[2];
    /* Functions of the old program, and of the new one, that return a
       record, an enum or a distinct type: a value of such a type can be had
       by calling one. */
    struct Factory *factories[2];
    size_t factory_counts[2];
    /* What the tests of each program show: for each of its callables the
       arguments its tests call it with, directly or through other functions,
       and for each of its definitions values of the type found among those
       arguments. Filled in when the first function is run. */
    struct Calls *calls[2];
    struct Witnesses *witnesses[2];
    bool harvested;
    BoneInterpreterRequest budget;
    uint64_t seed;
};

/* The arguments of one call. */
typedef struct {
    BoneInterpreterValue *arguments;
    size_t count;
} Call;

typedef struct Calls {
    Call calls[BONE_BEHAVIOR_TEST_CALLS];
    size_t count;
} Calls;

/* Values of one type, borrowed from the calls. */
typedef struct Witnesses {
    const BoneInterpreterValue *values[BONE_BEHAVIOR_WITNESSES];
    size_t count;
} Witnesses;

typedef struct Factory {
    BoneIrDefinitionId result;
    BoneIrCallableId callable;
    /* It turned out not to be callable with generated arguments. */
    bool unusable;
} Factory;

typedef struct {
    int64_t integers[BONE_BEHAVIOR_LOCAL_POOL];
    size_t integer_count;
    const char *texts[BONE_BEHAVIOR_LOCAL_POOL];
    size_t text_count;
} Literals;

/* ---- Growable text ---------------------------------------------------------- */

typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
    bool failed;
} Text;

static void text_append(Text *text, const char *bytes, size_t length) {
    if (text->failed) return;
    if (length >= text->capacity - text->length || text->capacity == 0) {
        size_t capacity = text->capacity == 0 ? 128 : text->capacity;
        while (capacity - text->length <= length) {
            if (capacity > SIZE_MAX / 2) {
                text->failed = true;
                return;
            }
            capacity *= 2;
        }
        char *grown = realloc(text->bytes, capacity);
        if (grown == NULL) {
            text->failed = true;
            return;
        }
        text->bytes = grown;
        text->capacity = capacity;
    }
    if (length != 0) memcpy(text->bytes + text->length, bytes, length);
    text->length += length;
    text->bytes[text->length] = '\0';
}

static void text_append_string(Text *text, const char *string) {
    text_append(text, string, strlen(string));
}

static void text_append_value(Text *text, const BoneIr *ir, const BoneInterpreterValue *value) {
    size_t length = 0;
    char *rendered = bone_interpreter_value_render(ir, value, &length);
    if (rendered == NULL) {
        text->failed = true;
        return;
    }
    text_append(text, rendered, length);
    free(rendered);
}

/* An owned copy of text, cut to what a result shows. */
static char *text_shown(const Text *text) {
    size_t length = text->length;
    bool cut = length > BONE_BEHAVIOR_SHOWN;
    if (cut) {
        length = BONE_BEHAVIOR_SHOWN;
        /* Do not end inside a UTF-8 sequence. */
        while (length != 0 && ((unsigned char)text->bytes[length] & 0xC0) == 0x80) --length;
    }
    char *copy = malloc(length + 4);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, text->bytes, length);
    memcpy(copy + length, cut ? "..." : "", cut ? 4 : 1);
    return copy;
}

/* bytes[start, end) as shown: "..." where something was cut away, and no more
   than BONE_BEHAVIOR_SHOWN bytes of the text itself. */
static char *text_piece(const char *bytes, size_t length, size_t start, size_t end) {
    while (start != 0 && start < length && ((unsigned char)bytes[start] & 0xC0) == 0x80) {
        --start;
    }
    while (end < length && ((unsigned char)bytes[end] & 0xC0) == 0x80) ++end;
    if (end - start > BONE_BEHAVIOR_SHOWN) {
        end = start + BONE_BEHAVIOR_SHOWN;
        while (end > start && ((unsigned char)bytes[end] & 0xC0) == 0x80) --end;
    }
    char *copy = malloc(end - start + 7);
    if (copy == NULL) return NULL;
    size_t at = 0;
    if (start != 0) {
        memcpy(copy, "...", 3);
        at = 3;
    }
    if (end != start) memcpy(copy + at, bytes + start, end - start);
    at += end - start;
    if (end != length) {
        memcpy(copy + at, "...", 3);
        at += 3;
    }
    copy[at] = '\0';
    return copy;
}

/* Bytes the two outcomes of a difference keep on each side of where they
   differ. */
#define BONE_BEHAVIOR_AROUND 40

/*
 * Owned copies of two outcomes, cut to where they differ: what both start
 * with, up to BONE_BEHAVIOR_AROUND bytes before the first difference, and
 * what both end with, from as far after the last, is left out.
 */
static bool texts_shown_apart(const Text *was, const Text *now, char **was_shown,
    char **now_shown) {
    size_t shorter = was->length < now->length ? was->length : now->length;
    size_t prefix = 0;
    while (prefix < shorter && was->bytes[prefix] == now->bytes[prefix]) ++prefix;
    size_t suffix = 0;
    while (suffix < shorter - prefix
        && was->bytes[was->length - 1 - suffix] == now->bytes[now->length - 1 - suffix]) {
        ++suffix;
    }
    size_t start = prefix > BONE_BEHAVIOR_AROUND ? prefix - BONE_BEHAVIOR_AROUND : 0;
    /* Start at a word where one is near. */
    for (size_t back = 0; start != 0 && back < 16 && was->bytes[start - 1] != ' '; ++back) {
        --start;
    }
    if (start != 0 && was->bytes[start - 1] != ' ') {
        start = prefix > BONE_BEHAVIOR_AROUND ? prefix - BONE_BEHAVIOR_AROUND : 0;
    }
    size_t kept_end = suffix > BONE_BEHAVIOR_AROUND ? suffix - BONE_BEHAVIOR_AROUND : 0;
    *was_shown = text_piece(was->bytes, was->length, start, was->length - kept_end);
    *now_shown = text_piece(now->bytes, now->length, start, now->length - kept_end);
    return *was_shown != NULL && *now_shown != NULL;
}

/* ---- Generator -------------------------------------------------------------- */

typedef struct {
    uint64_t state;
} Random;

static uint64_t random_next(Random *random) {
    uint64_t value = random->state += UINT64_C(0x9E3779B97F4A7C15);
    value = (value ^ (value >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94D049BB133111EB);
    return value ^ (value >> 31);
}

static uint64_t random_below(Random *random, uint64_t bound) {
    return random_next(random) % bound;
}

/* Where the inputs of one function start: from its identity, so that they do
   not change when other functions do, and from the seed, which is 0 unless
   the user asks for other inputs. */
static uint64_t random_start(const BoneBehavior *behavior, BoneSemanticId function) {
    return function.high ^ (function.low * UINT64_C(0x9E3779B97F4A7C15))
        ^ (behavior->seed * UINT64_C(0xD1B54A32D192ED03));
}

/* The values at and next to the bounds a refinement states: for `self`, and
   for `length(self)`. */
typedef struct {
    int64_t integers[BONE_BEHAVIOR_BOUNDS];
    size_t integer_count;
    int64_t lengths[BONE_BEHAVIOR_BOUNDS];
    size_t length_count;
} Bounds;

/* The arguments the type parameters of one definition stand for. */
typedef struct TypeScope {
    const struct TypeScope *parent;
    size_t offset;
    size_t count;
    BoneIrTypeId arguments[BONE_BEHAVIOR_TYPE_ARGUMENTS];
} TypeScope;

typedef struct {
    BoneBehavior *behavior;
    const BoneValidatedIr *program;
    const BoneIr *ir;
    /* The functions of that program values can be had from. */
    struct Factory *factories;
    size_t factory_count;
    /* Values the tests of that program built, by definition; may be NULL. */
    const struct Witnesses *witnesses;
    Random random;
    size_t nodes;
    /* The literals of the function under comparison, in both versions. */
    const Literals *local;
    /* Values built so far for this input, which later ones may repeat, so
       that an input holds values that are related: a key that is in the
       map, a span that is one of the opening hours. */
    const BoneInterpreterValue *seen[BONE_BEHAVIOR_SEEN];
    size_t seen_count;
    size_t factory_depth;
    /* Why no value of a parameter's type can be generated. */
    const char *unsupported;
    /* No value satisfying a refined type's predicate was found this time. */
    bool rejected;
    bool exhausted;
    /* In the boundary phase, the number of the input, else SIZE_MAX; the
       boundary values drawn for it so far; and the bounds of the refinement
       whose representation is generated next, if any. */
    size_t boundary;
    size_t boundary_draws;
    const Bounds *bounds;
} Generator;

static BoneIrTypeId resolve_type(const BoneIr *ir, BoneIrTypeId type, const TypeScope *scope) {
    for (size_t hops = 0; hops < 64 && type < ir->type_count; ++hops) {
        if (ir->types[type].kind != BONE_IR_TYPE_PARAMETER) return type;
        size_t parameter = ir->types[type].definition;
        const TypeScope *found = scope;
        while (found != NULL && (parameter < found->offset
            || parameter - found->offset >= found->count)) found = found->parent;
        if (found == NULL) return BONE_IR_NONE;
        type = found->arguments[parameter - found->offset];
    }
    return BONE_IR_NONE;
}

static bool generate(Generator *generator, BoneIrTypeId type, const TypeScope *scope,
    size_t depth, BoneInterpreterValue *value);

/* One of the values of this input built so far that has the kind, and for a
   record, an enum or a distinct value the definition; NULL when there is none. */
static const BoneInterpreterValue *seen_value(Generator *generator,
    BoneInterpreterValueKind kind, BoneIrDefinitionId definition) {
    const BoneInterpreterValue *matches[BONE_BEHAVIOR_SEEN];
    size_t count = 0;
    for (size_t index = 0; index < generator->seen_count; ++index) {
        const BoneInterpreterValue *value = generator->seen[index];
        if (value->kind != kind) continue;
        if (kind == BONE_INTERPRETER_VALUE_DISTINCT
            ? value->as.distinct.definition != definition
            : (kind == BONE_INTERPRETER_VALUE_RECORD || kind == BONE_INTERPRETER_VALUE_ENUM)
                && value->as.aggregate.definition != definition) continue;
        matches[count++] = value;
    }
    return count == 0 ? NULL : matches[random_below(&generator->random, count)];
}

/* Notes a finished value and the values it is built from. */
static void see_value(Generator *generator, const BoneInterpreterValue *value, size_t depth) {
    if (depth > 64) return;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                see_value(generator, &value->as.aggregate.fields[index], depth + 1);
            }
            break;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            see_value(generator, value->as.distinct.value, depth + 1);
            break;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * value->as.collection->count : value->as.collection->count;
            for (size_t index = 0; index < items; ++index) {
                see_value(generator, &value->as.collection->items[index], depth + 1);
            }
            return;
        }
        case BONE_INTERPRETER_VALUE_INT64:
        case BONE_INTERPRETER_VALUE_TEXT:
            break;
        default:
            return;
    }
    if (value->kind != BONE_INTERPRETER_VALUE_TUPLE
        && generator->seen_count < BONE_BEHAVIOR_SEEN) {
        generator->seen[generator->seen_count++] = value;
    }
}

/* A value next to one the code or the input mentions: the value itself half
   of the time, else one more or one less. */
static int64_t near_integer(Random *random, int64_t value) {
    uint64_t choice = random_below(random, 4);
    if (choice == 2 && value != INT64_MAX) return value + 1;
    if (choice == 3 && value != INT64_MIN) return value - 1;
    return value;
}

/* In the boundary phase: which of count boundary values to take. The first
   value of the input goes through all of them, input by input; the others
   are drawn at random. */
static size_t boundary_pick(Generator *generator, size_t count) {
    size_t draw = generator->boundary_draws++;
    return draw == 0 ? generator->boundary % count
        : (size_t)random_below(&generator->random, count);
}

/* The boundary values of an Int64, or of the length of a text or collection:
   the generic ones and those the refinement states. */
static size_t boundary_values(const Bounds *bounds, bool lengths, int64_t *values) {
    static const int64_t integers[] = {0, 1, -1, INT64_MIN, INT64_MAX};
    size_t count = 0;
    if (lengths) values[count++] = 0;
    else for (size_t index = 0; index < 5; ++index) values[count++] = integers[index];
    size_t stated = bounds == NULL ? 0 : lengths ? bounds->length_count : bounds->integer_count;
    for (size_t index = 0; index < stated; ++index) {
        int64_t value = lengths ? bounds->lengths[index] : bounds->integers[index];
        if (lengths && (value < 0 || value > BONE_BEHAVIOR_BOUNDARY_LENGTH)) continue;
        values[count++] = value;
    }
    return count;
}

static int64_t generate_integer(Generator *generator, bool smallest, const Bounds *bounds) {
    if (smallest) return 0;
    if (generator->boundary != SIZE_MAX) {
        int64_t values[5 + BONE_BEHAVIOR_BOUNDS];
        size_t count = boundary_values(bounds, false, values);
        return values[boundary_pick(generator, count)];
    }
    const BoneBehavior *behavior = generator->behavior;
    const Literals *local = generator->local;
    Random *random = &generator->random;
    if (local->integer_count != 0 && random_below(random, 100) < 40) {
        return near_integer(random,
            local->integers[random_below(random, local->integer_count)]);
    }
    if (random_below(random, 100) < 25) {
        const BoneInterpreterValue *seen = seen_value(generator,
            BONE_INTERPRETER_VALUE_INT64, BONE_IR_NONE);
        if (seen != NULL) return near_integer(random, seen->as.integer);
    }
    uint64_t choice = random_below(random, 100);
    if (choice < 45) return (int64_t)random_below(random, 15) - 2;
    if (choice < 65 && behavior->integer_count != 0) {
        return near_integer(random,
            behavior->integers[random_below(random, behavior->integer_count)]);
    }
    if (choice < 85) return (int64_t)random_below(random, 1101) - 100;
    if (choice < 98) return (int64_t)random_below(random, 200001) - 100000;
    return choice == 98 ? INT64_MAX - (int64_t)random_below(random, 2)
        : INT64_MIN + (int64_t)random_below(random, 2);
}

static bool generate_text(Generator *generator, bool smallest, const Bounds *bounds,
    BoneInterpreterValue *value) {
    if (!smallest && generator->boundary != SIZE_MAX) {
        int64_t lengths[1 + BONE_BEHAVIOR_BOUNDS];
        size_t length = (size_t)lengths[boundary_pick(generator,
            boundary_values(bounds, true, lengths))];
        char letters[BONE_BEHAVIOR_BOUNDARY_LENGTH];
        memset(letters, 'a', sizeof(letters));
        if (bone_interpreter_value_text(value, letters, length)) return true;
        generator->exhausted = true;
        return false;
    }
    const BoneBehavior *behavior = generator->behavior;
    Random *random = &generator->random;
    const Literals *local = generator->local;
    char built[80];
    const char *bytes = "";
    size_t length = 0;
    const char *literal = NULL;
    if (!smallest && local->text_count != 0 && random_below(random, 100) < 35) {
        literal = local->texts[random_below(random, local->text_count)];
    }
    if (!smallest && literal == NULL && random_below(random, 100) < 35) {
        const BoneInterpreterValue *seen = seen_value(generator, BONE_INTERPRETER_VALUE_TEXT,
            BONE_IR_NONE);
        if (seen != NULL) {
            if (bone_interpreter_value_text(value, seen->as.text.bytes,
                seen->as.text.length)) return true;
            generator->exhausted = true;
            return false;
        }
    }
    uint64_t choice = smallest ? 60 : random_below(random, 100);
    if (literal == NULL && choice < 25 && behavior->text_count != 0) {
        literal = behavior->texts[random_below(random, behavior->text_count)];
    }
    if (literal != NULL) {
        /* A literal of the programs, or one a byte shorter or longer. */
        length = strlen(literal);
        bytes = literal;
        if (random_below(random, 4) == 0 && length + 2 < sizeof(built)) {
            memcpy(built, literal, length);
            if (length != 0 && random_below(random, 2) == 0) --length;
            else built[length++] = "a0 "[random_below(random, 3)];
            bytes = built;
        }
    } else if (choice < 55) {
        /* A number as text, sometimes written unusually. */
        static const char *const forms[] = {"%lld", "%lld", "%lld", "0%lld", "+%lld", " %lld"};
        /* One draw per statement: the order in which the arguments of a call
           are evaluated is not fixed, and the inputs must not depend on it. */
        const char *form = forms[random_below(random, 6)];
        int written = snprintf(built, sizeof(built), form,
            (long long)generate_integer(generator, false, NULL));
        bytes = built;
        length = written < 0 ? 0 : (size_t)written;
    } else if (choice >= 65) {
        /* Few distinct letters, so that equal texts turn up. */
        length = 1 + (size_t)random_below(random, 3);
        for (size_t index = 0; index < length; ++index) {
            built[index] = "abc"[random_below(random, 3)];
        }
        bytes = built;
    }
    if (bone_interpreter_value_text(value, bytes, length)) return true;
    generator->exhausted = true;
    return false;
}

static size_t generate_length(Generator *generator, bool smallest, const Bounds *bounds) {
    if (smallest) return 0;
    if (generator->boundary != SIZE_MAX) {
        int64_t lengths[1 + BONE_BEHAVIOR_BOUNDS];
        return (size_t)lengths[boundary_pick(generator, boundary_values(bounds, true, lengths))];
    }
    uint64_t choice = random_below(&generator->random, 100);
    if (choice < 15) return 0;
    if (choice < 35) return 1;
    if (choice < 60) return 2;
    if (choice < 80) return 3;
    return 4 + (size_t)random_below(&generator->random, 3);
}

static void free_values(BoneInterpreterValue *values, size_t count) {
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_free(&values[index]);
}

/*
 * Has a function of the program that returns the type build the value, from
 * generated arguments: what a program builds is more often well formed than
 * what is put together field by field. False when no value came of it; the
 * caller then builds one itself.
 */
static bool generate_by_call(Generator *generator, BoneIrDefinitionId definition,
    size_t depth, BoneInterpreterValue *value) {
    BoneBehavior *behavior = generator->behavior;
    if (generator->factory_depth >= BONE_BEHAVIOR_FACTORY_DEPTH) return false;
    Factory *candidates[16];
    size_t count = 0;
    for (size_t index = 0; index < generator->factory_count && count < 16; ++index) {
        Factory *factory = &generator->factories[index];
        if (factory->result == definition && !factory->unusable) candidates[count++] = factory;
    }
    if (count == 0) return false;
    Factory *factory = candidates[random_below(&generator->random, count)];
    const BoneIr *ir = generator->ir;
    const BoneIrCallable *callable = &ir->callables[factory->callable];
    size_t parameters = callable->parameters.count;
    BoneInterpreterValue *arguments = calloc(parameters == 0 ? 1 : parameters,
        sizeof(*arguments));
    if (arguments == NULL) {
        generator->exhausted = true;
        return false;
    }
    /* The arguments are freed below, so nothing of them stays noted, and
       what goes wrong with them is no obstacle to building the value. */
    size_t seen = generator->seen_count;
    const char *unsupported = generator->unsupported;
    bool rejected = generator->rejected;
    ++generator->factory_depth;
    bool built = true;
    for (size_t index = 0; built && index < parameters; ++index) {
        built = generate(generator, ir->locals[ir->roots[callable->parameters.offset
            + index]].type, NULL, depth + 1, &arguments[index]);
    }
    --generator->factory_depth;
    bool made = false;
    if (built) {
        BoneInterpreterRequest request = behavior->budget;
        request.callable = factory->callable;
        request.definition = BONE_IR_NONE;
        request.arguments = arguments;
        request.argument_count = parameters;
        BoneInterpreterResult result;
        if (bone_validated_ir_interpret_function(generator->program, &request, &result)) {
            *value = result.value;
            bone_interpreter_value_init(&result.value);
            made = true;
        }
        bone_interpreter_result_free(&result);
    } else if (generator->unsupported != unsupported) {
        factory->unusable = true;
    }
    generator->unsupported = unsupported;
    generator->rejected = rejected;
    generator->seen_count = seen;
    free_values(arguments, parameters);
    free(arguments);
    return made;
}

static bool generate_fields(Generator *generator, const BoneIrTypeId *types,
    const BoneIrField *fields, size_t count, const TypeScope *scope, size_t depth,
    BoneInterpreterValue *aggregate) {
    aggregate->as.aggregate.fields = NULL;
    aggregate->as.aggregate.field_count = count;
    if (count == 0) return true;
    BoneInterpreterValue *values = bone_interpreter_parts_new(count);
    if (values == NULL) {
        generator->exhausted = true;
        return false;
    }
    aggregate->as.aggregate.fields = values;
    for (size_t index = 0; index < count; ++index) {
        if (!generate(generator, types != NULL ? types[index] : fields[index].type,
            scope, depth + 1, &values[index])) return false;
    }
    return true;
}

static bool generate_collection(Generator *generator, BoneIrTypeId key, BoneIrTypeId element,
    const TypeScope *scope, size_t depth, bool smallest, const Bounds *bounds,
    BoneInterpreterValue *value) {
    bool map = key != BONE_IR_NONE;
    size_t length = generate_length(generator, smallest, bounds);
    BoneInterpreterCollection *collection = calloc(1, sizeof(*collection));
    size_t capacity = map ? 2 * length : length;
    if (collection != NULL && capacity != 0) {
        collection->items = calloc(capacity, sizeof(*collection->items));
    }
    if (collection == NULL || (capacity != 0 && collection->items == NULL)) {
        free(collection);
        generator->exhausted = true;
        return false;
    }
    collection->references = 1;
    collection->capacity = capacity;
    value->kind = map ? BONE_INTERPRETER_VALUE_MAP : BONE_INTERPRETER_VALUE_LIST;
    value->as.collection = collection;
    for (size_t index = 0; index < length; ++index) {
        BoneInterpreterValue *slot = &collection->items[map ? 2 * collection->count
            : collection->count];
        /* An item is counted only once it is whole; one that is not is freed
           here, since freeing the collection frees the counted items. */
        size_t seen = generator->seen_count;
        bool built = generate(generator, map ? key : element, scope, depth + 1, slot);
        bool repeated = false;
        for (size_t earlier = 0; map && built && !repeated && earlier < collection->count;
            ++earlier) {
            bool supported = true;
            repeated = bone_interpreter_values_equal(&collection->items[2 * earlier], slot,
                &supported);
            if (!supported) {
                generator->unsupported = "takes a map whose keys cannot be compared";
                built = false;
            }
        }
        if (map && built && !repeated) {
            built = generate(generator, element, scope, depth + 1, slot + 1);
            if (!built) bone_interpreter_value_free(slot + 1);
        }
        if (!built || repeated) {
            bone_interpreter_value_free(slot);
            generator->seen_count = seen;
        }
        if (!built) return false;
        if (!repeated) ++collection->count;
    }
    return true;
}

/* Adds a bound and the values next to it, each once, while there is room. */
static void bound_add(int64_t *values, size_t *count, int64_t bound) {
    int64_t near[3] = {bound, bound, bound};
    if (bound != INT64_MIN) near[1] = bound - 1;
    if (bound != INT64_MAX) near[2] = bound + 1;
    for (size_t index = 0; index < 3; ++index) {
        bool known = false;
        for (size_t other = 0; !known && other < *count; ++other) {
            known = values[other] == near[index];
        }
        if (!known && *count < BONE_BEHAVIOR_BOUNDS) values[(*count)++] = near[index];
    }
}

/* An integer literal, possibly negated. */
static bool literal_integer(const BoneIr *ir, BoneIrExpressionId id, int64_t *value) {
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_INTEGER) {
        *value = expression->as.integer;
        return true;
    }
    if (expression->kind != BONE_IR_EXPR_UNARY
        || expression->as.unary.operator_kind != BONE_TOKEN_MINUS
        || ir->expressions[expression->as.unary.operand].kind != BONE_IR_EXPR_INTEGER
        || ir->expressions[expression->as.unary.operand].as.integer == INT64_MIN) return false;
    *value = -ir->expressions[expression->as.unary.operand].as.integer;
    return true;
}

/* Whether the expression is `self` (1), `length(self)` (2) or neither (0). */
static int bounded_part(const BoneIr *ir, BoneIrExpressionId id) {
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind == BONE_IR_EXPR_REFINEMENT_SELF) return 1;
    if (expression->kind != BONE_IR_EXPR_CALL
        || expression->as.call.kind != BONE_IR_CALL_FUNCTION
        || expression->as.call.callable >= ir->callable_count
        || expression->as.call.operands.count != 1) return 0;
    BoneIntrinsic intrinsic = ir->definitions[ir->callables[
        expression->as.call.callable].owner].intrinsic;
    if (intrinsic != BONE_INTRINSIC_TEXT_LENGTH && intrinsic != BONE_INTRINSIC_LIST_LENGTH
        && intrinsic != BONE_INTRINSIC_MAP_LENGTH) return 0;
    BoneIrExpressionId operand = ir->operands[expression->as.call.operands.offset].value;
    return ir->expressions[operand].kind == BONE_IR_EXPR_REFINEMENT_SELF ? 2 : 0;
}

/* Reads the bounds a predicate states: comparisons of `self` or
   `length(self)` with an integer literal, joined by `&&` and `||`. What it
   cannot read so simply it leaves out. */
static void predicate_bounds(const BoneIr *ir, BoneIrExpressionId id, Bounds *bounds,
    size_t depth) {
    if (id >= ir->expression_count || depth > 32) return;
    const BoneIrExpression *expression = &ir->expressions[id];
    if (expression->kind != BONE_IR_EXPR_BINARY) return;
    BoneTokenKind operator_kind = expression->as.binary.operator_kind;
    BoneIrExpressionId left = expression->as.binary.left;
    BoneIrExpressionId right = expression->as.binary.right;
    if (operator_kind == BONE_TOKEN_AMP_AMP || operator_kind == BONE_TOKEN_PIPE_PIPE) {
        predicate_bounds(ir, left, bounds, depth + 1);
        predicate_bounds(ir, right, bounds, depth + 1);
        return;
    }
    if (operator_kind != BONE_TOKEN_LESS && operator_kind != BONE_TOKEN_LESS_EQUAL
        && operator_kind != BONE_TOKEN_GREATER && operator_kind != BONE_TOKEN_GREATER_EQUAL
        && operator_kind != BONE_TOKEN_EQUAL_EQUAL && operator_kind != BONE_TOKEN_BANG_EQUAL) return;
    int64_t bound = 0;
    int part = 0;
    if (literal_integer(ir, right, &bound)) part = bounded_part(ir, left);
    else if (literal_integer(ir, left, &bound)) part = bounded_part(ir, right);
    if (part == 1) bound_add(bounds->integers, &bounds->integer_count, bound);
    if (part == 2) bound_add(bounds->lengths, &bounds->length_count, bound);
}

static void refinement_bounds(const BoneIr *ir, BoneIrDefinitionId definition, Bounds *bounds) {
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (obligation->owner_kind == BONE_CONTRACT_OWNER_TYPE
            && obligation->owner == definition) {
            predicate_bounds(ir, obligation->predicate, bounds, 0);
        }
    }
}

static bool generate_nominal(Generator *generator, BoneIrTypeId type_id,
    const TypeScope *scope, size_t depth, bool smallest, const Bounds *bounds,
    BoneInterpreterValue *value) {
    const BoneIr *ir = generator->ir;
    const BoneIrType *type = &ir->types[type_id];
    if (type->definition >= ir->definition_count) return false;
    const BoneIrDefinition *definition = &ir->definitions[type->definition];
    if (definition->kind == BONE_IR_DEFINITION_CAPABILITY) {
        generator->unsupported = "takes a capability";
        return false;
    }
    if (definition->generic_parameters.count != type->argument_count
        || type->argument_count > BONE_BEHAVIOR_TYPE_ARGUMENTS) {
        generator->unsupported = "takes a type with too many type arguments";
        return false;
    }
    TypeScope inner = {
        .parent = scope,
        .offset = definition->generic_parameters.offset,
        .count = type->argument_count,
    };
    for (size_t index = 0; index < type->argument_count; ++index) {
        inner.arguments[index] = resolve_type(ir,
            ir->type_ids[type->argument_offset + index], scope);
    }
    BoneIrTypeId key = BONE_IR_NONE;
    BoneIrTypeId element = BONE_IR_NONE;
    if (bone_ir_type_list_element(ir, type_id, &element)) {
        return generate_collection(generator, BONE_IR_NONE, element, scope, depth, smallest,
            bounds, value);
    }
    if (bone_ir_type_map_entry(ir, type_id, &key, &element)) {
        return generate_collection(generator, key, element, scope, depth, smallest, bounds,
            value);
    }
    if (definition->intrinsic != BONE_INTRINSIC_NONE) {
        generator->unsupported = "takes a built-in type that cannot be generated";
        return false;
    }
    BoneInterpreterValueKind kind = definition->kind == BONE_IR_DEFINITION_RECORD
        ? BONE_INTERPRETER_VALUE_RECORD : definition->kind == BONE_IR_DEFINITION_ENUM
        ? BONE_INTERPRETER_VALUE_ENUM : BONE_INTERPRETER_VALUE_DISTINCT;
    if (!smallest && generator->boundary == SIZE_MAX && type->argument_count == 0
        && (definition->kind == BONE_IR_DEFINITION_RECORD
            || definition->kind == BONE_IR_DEFINITION_ENUM
            || definition->kind == BONE_IR_DEFINITION_DISTINCT
            || definition->kind == BONE_IR_DEFINITION_REFINED)) {
        /* A value the program's tests built: for a type with an invariant
           often the only kind that is well formed. */
        const Witnesses *known = generator->witnesses == NULL ? NULL
            : &generator->witnesses[type->definition];
        if (known != NULL && known->count != 0
            && random_below(&generator->random, 100) < 35) {
            if (bone_interpreter_value_clone(value,
                known->values[random_below(&generator->random, known->count)])) return true;
            generator->exhausted = true;
            return false;
        }
        if (random_below(&generator->random, 100) < 30) {
            const BoneInterpreterValue *seen = seen_value(generator, kind, type->definition);
            if (seen != NULL) {
                if (bone_interpreter_value_clone(value, seen)) return true;
                generator->exhausted = true;
                return false;
            }
        }
        if (random_below(&generator->random, 100) < 30
            && generate_by_call(generator, type->definition, depth, value)) return true;
        if (generator->exhausted) return false;
    }
    switch (definition->kind) {
        case BONE_IR_DEFINITION_RECORD:
            value->kind = BONE_INTERPRETER_VALUE_RECORD;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = BONE_IR_NONE;
            return generate_fields(generator, NULL, ir->fields + definition->fields.offset,
                definition->fields.count, &inner, depth, value);
        case BONE_IR_DEFINITION_ENUM: {
            if (definition->variants.count == 0) {
                generator->unsupported = "takes an enum without variants";
                return false;
            }
            size_t chosen = (size_t)random_below(&generator->random,
                definition->variants.count);
            if (smallest) {
                chosen = 0;
                for (size_t index = 1; index < definition->variants.count; ++index) {
                    if (ir->variants[definition->variants.offset + index].fields.count
                        < ir->variants[definition->variants.offset + chosen].fields.count) {
                        chosen = index;
                    }
                }
            }
            const BoneIrVariant *variant = &ir->variants[definition->variants.offset + chosen];
            value->kind = BONE_INTERPRETER_VALUE_ENUM;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = definition->variants.offset + chosen;
            return generate_fields(generator, NULL, ir->fields + variant->fields.offset,
                variant->fields.count, &inner, depth, value);
        }
        case BONE_IR_DEFINITION_DISTINCT:
        case BONE_IR_DEFINITION_REFINED: {
            bool refined = definition->kind == BONE_IR_DEFINITION_REFINED;
            if (refined && type->argument_count != 0) {
                generator->unsupported = "takes a refined type with type parameters";
                return false;
            }
            BoneInterpreterValue *inside = bone_interpreter_parts_new(1);
            if (inside == NULL) {
                generator->exhausted = true;
                return false;
            }
            value->kind = BONE_INTERPRETER_VALUE_DISTINCT;
            value->as.distinct.definition = type->definition;
            value->as.distinct.value = inside;
            bool found = false;
            size_t seen = generator->seen_count;
            Bounds stated = {0};
            if (refined && generator->boundary != SIZE_MAX) {
                refinement_bounds(ir, type->definition, &stated);
            }
            for (size_t tries = 0; !found && tries < BONE_BEHAVIOR_REFINEMENT_TRIES; ++tries) {
                generator->seen_count = seen;
                bone_interpreter_value_init(inside);
                generator->bounds = &stated;
                if (!generate(generator, definition->representation, &inner, depth + 1,
                    inside)) return false;
                found = !refined;
                if (refined) {
                    BoneInterpreterResult check;
                    found = bone_validated_ir_refinement_holds(generator->program,
                        type->definition, inside, &generator->behavior->budget, &check);
                    bone_interpreter_result_free(&check);
                }
                if (!found) bone_interpreter_value_free(inside);
            }
            if (!found) {
                bone_interpreter_value_free(value);
                generator->seen_count = seen;
                const Witnesses *known = generator->witnesses == NULL ? NULL
                    : &generator->witnesses[type->definition];
                if (known != NULL && known->count != 0) {
                    if (bone_interpreter_value_clone(value,
                        known->values[random_below(&generator->random, known->count)])) {
                        return true;
                    }
                    generator->exhausted = true;
                    return false;
                }
                generator->rejected = true;
                return false;
            }
            return true;
        }
        default:
            generator->unsupported = "takes a type that cannot be generated";
            return false;
    }
}

static bool generate_plain(Generator *generator, BoneIrTypeId type_id, const TypeScope *scope,
    size_t depth, BoneInterpreterValue *value);

/* Builds a value of the type in *value, which is initialized. On failure the
   caller frees what was built. */
static bool generate(Generator *generator, BoneIrTypeId type_id, const TypeScope *scope,
    size_t depth, BoneInterpreterValue *value) {
    size_t seen = generator->seen_count;
    if (!generate_plain(generator, type_id, scope, depth, value)) return false;
    /* What the value is built from was noted as it was built, except in a
       value that a function returned or that repeats an earlier one. */
    if (value->kind == BONE_INTERPRETER_VALUE_LIST || value->kind == BONE_INTERPRETER_VALUE_MAP
        || value->kind == BONE_INTERPRETER_VALUE_TUPLE) return true;
    if (generator->seen_count == seen) see_value(generator, value, 0);
    else if (generator->seen_count < BONE_BEHAVIOR_SEEN) {
        generator->seen[generator->seen_count++] = value;
    }
    return true;
}

static bool generate_plain(Generator *generator, BoneIrTypeId type_id, const TypeScope *scope,
    size_t depth, BoneInterpreterValue *value) {
    const BoneIr *ir = generator->ir;
    /* A refinement's bounds are for the value it refines, not for its parts. */
    const Bounds *bounds = generator->bounds;
    generator->bounds = NULL;
    type_id = resolve_type(ir, type_id, scope);
    if (type_id == BONE_IR_NONE || depth > BONE_BEHAVIOR_TYPE_DEPTH) {
        generator->unsupported = type_id == BONE_IR_NONE
            ? "takes a type that cannot be generated"
            : "takes a type nested too deeply to generate";
        return false;
    }
    bool smallest = generator->nodes >= BONE_BEHAVIOR_INPUT_NODES;
    ++generator->nodes;
    const BoneIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case BONE_IR_TYPE_INT64:
            return bone_interpreter_value_int64(value,
                generate_integer(generator, smallest, bounds));
        case BONE_IR_TYPE_BOOL:
            return bone_interpreter_value_bool(value,
                !smallest && random_below(&generator->random, 2) == 1);
        case BONE_IR_TYPE_TEXT:
            return generate_text(generator, smallest, bounds, value);
        case BONE_IR_TYPE_UNIT:
            return bone_interpreter_value_unit(value);
        case BONE_IR_TYPE_TUPLE:
            value->kind = BONE_INTERPRETER_VALUE_TUPLE;
            value->as.aggregate.definition = BONE_IR_NONE;
            value->as.aggregate.variant = BONE_IR_NONE;
            return generate_fields(generator, ir->type_ids + type->argument_offset, NULL,
                type->argument_count, scope, depth, value);
        case BONE_IR_TYPE_NOMINAL:
            return generate_nominal(generator, type_id, scope, depth, smallest, bounds, value);
        case BONE_IR_TYPE_FUNCTION:
            generator->unsupported = "takes a function";
            return false;
        default:
            generator->unsupported = "takes a type that cannot be generated";
            return false;
    }
}

/* ---- Old values in the new program ----------------------------------------- */

static bool same_identity(BoneSemanticId left, BoneSemanticId right) {
    return left.high == right.high && left.low == right.low;
}

/* The definition of the other program that has the identity and the name of
   this one: of the new program for one of the old, or, with to_old, of the
   old program for one of the new. */
static BoneIrDefinitionId new_definition(BoneBehavior *behavior, bool to_old,
    BoneIrDefinitionId old_id) {
    const BoneIr *old_ir = to_old ? &behavior->new_program->ir : &behavior->old_program->ir;
    const BoneIr *new_ir = to_old ? &behavior->old_program->ir : &behavior->new_program->ir;
    BoneIrDefinitionId *known = behavior->definitions[to_old ? 1 : 0];
    if (old_id >= old_ir->definition_count) return BONE_IR_NONE;
    if (known[old_id] != BONE_BEHAVIOR_UNMAPPED) return known[old_id];
    const BoneIrDefinition *old_definition = &old_ir->definitions[old_id];
    BoneIrDefinitionId found = BONE_IR_NONE;
    for (size_t index = 0; found == BONE_IR_NONE && index < new_ir->definition_count; ++index) {
        const BoneIrDefinition *candidate = &new_ir->definitions[index];
        if (same_identity(candidate->semantic_id, old_definition->semantic_id)
            && candidate->name != NULL && old_definition->name != NULL
            && strcmp(candidate->name, old_definition->name) == 0) found = index;
    }
    known[old_id] = found;
    return found;
}

typedef struct {
    BoneBehavior *behavior;
    /* The value is one of the new program and is wanted in the old one. In
       what follows "old" is then the new program and "new" the old one. */
    bool to_old;
    /* The refined type of the new program a value no longer satisfies. */
    const char *invalid;
    /* The value has no counterpart: a type it is built from changed shape. */
    bool changed;
    bool exhausted;
} Translation;

static bool translate(Translation *translation, const BoneInterpreterValue *source,
    BoneInterpreterValue *target);

static bool translate_fields(Translation *translation, const BoneInterpreterValue *source,
    BoneInterpreterValue *target) {
    size_t count = source->as.aggregate.field_count;
    target->as.aggregate.field_count = count;
    target->as.aggregate.fields = NULL;
    if (count == 0) return true;
    target->as.aggregate.fields = bone_interpreter_parts_new(count);
    if (target->as.aggregate.fields == NULL) {
        translation->exhausted = true;
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        if (!translate(translation, &source->as.aggregate.fields[index],
            &target->as.aggregate.fields[index])) return false;
    }
    return true;
}

static bool same_fields(const BoneIr *old_ir, BoneIrSlice old_fields, const BoneIr *new_ir,
    BoneIrSlice new_fields) {
    if (old_fields.count != new_fields.count) return false;
    for (size_t index = 0; index < old_fields.count; ++index) {
        if (strcmp(old_ir->fields[old_fields.offset + index].name,
            new_ir->fields[new_fields.offset + index].name) != 0) return false;
    }
    return true;
}

/* Builds in *target, which is initialized, the value of the new program that
   is written like source, a value of the old one. On failure the caller
   frees what was built. */
static bool translate(Translation *translation, const BoneInterpreterValue *source,
    BoneInterpreterValue *target) {
    BoneBehavior *behavior = translation->behavior;
    const BoneValidatedIr *new_program = translation->to_old ? behavior->old_program
        : behavior->new_program;
    const BoneIr *old_ir = translation->to_old ? &behavior->new_program->ir
        : &behavior->old_program->ir;
    const BoneIr *new_ir = &new_program->ir;
    switch (source->kind) {
        case BONE_INTERPRETER_VALUE_INT64:
        case BONE_INTERPRETER_VALUE_BOOL:
        case BONE_INTERPRETER_VALUE_UNIT:
            *target = *source;
            return true;
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
            if (bone_interpreter_value_text(target, source->as.text.bytes,
                source->as.text.length)) {
                target->kind = source->kind;
                return true;
            }
            translation->exhausted = true;
            return false;
        case BONE_INTERPRETER_VALUE_TUPLE:
            target->kind = BONE_INTERPRETER_VALUE_TUPLE;
            target->as.aggregate.definition = BONE_IR_NONE;
            target->as.aggregate.variant = BONE_IR_NONE;
            return translate_fields(translation, source, target);
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM: {
            BoneIrDefinitionId old_id = source->as.aggregate.definition;
            BoneIrDefinitionId new_id = new_definition(behavior, translation->to_old, old_id);
            translation->changed = true;
            if (new_id == BONE_IR_NONE) return false;
            const BoneIrDefinition *was = &old_ir->definitions[old_id];
            const BoneIrDefinition *now = &new_ir->definitions[new_id];
            if (was->kind != now->kind) return false;
            BoneIrVariantId variant = BONE_IR_NONE;
            if (source->kind == BONE_INTERPRETER_VALUE_RECORD) {
                if (!same_fields(old_ir, was->fields, new_ir, now->fields)) return false;
            } else {
                if (source->as.aggregate.variant >= old_ir->variant_count) return false;
                const BoneIrVariant *old_variant
                    = &old_ir->variants[source->as.aggregate.variant];
                for (size_t index = 0; index < now->variants.count; ++index) {
                    const BoneIrVariant *candidate
                        = &new_ir->variants[now->variants.offset + index];
                    if (strcmp(candidate->name, old_variant->name) != 0) continue;
                    if (candidate->fields.count == old_variant->fields.count) {
                        variant = now->variants.offset + index;
                    }
                    break;
                }
                if (variant == BONE_IR_NONE) return false;
            }
            translation->changed = false;
            target->kind = source->kind;
            target->as.aggregate.definition = new_id;
            target->as.aggregate.variant = variant;
            return translate_fields(translation, source, target);
        }
        case BONE_INTERPRETER_VALUE_DISTINCT: {
            BoneIrDefinitionId new_id = new_definition(behavior, translation->to_old,
                source->as.distinct.definition);
            if (new_id == BONE_IR_NONE
                || (new_ir->definitions[new_id].kind != BONE_IR_DEFINITION_DISTINCT
                    && new_ir->definitions[new_id].kind != BONE_IR_DEFINITION_REFINED)) {
                translation->changed = true;
                return false;
            }
            BoneInterpreterValue *inside = bone_interpreter_parts_new(1);
            if (inside == NULL) {
                translation->exhausted = true;
                return false;
            }
            target->kind = BONE_INTERPRETER_VALUE_DISTINCT;
            target->as.distinct.definition = new_id;
            target->as.distinct.value = inside;
            if (!translate(translation, source->as.distinct.value, inside)) return false;
            if (new_ir->definitions[new_id].kind == BONE_IR_DEFINITION_REFINED) {
                BoneInterpreterResult check;
                bool holds = bone_validated_ir_refinement_holds(new_program, new_id,
                    inside, &behavior->budget, &check);
                bool violated = check.diagnostic.code == BONE_INTERPRETER_REFINEMENT_VIOLATION;
                bone_interpreter_result_free(&check);
                if (!holds && !violated) translation->changed = true;
                if (!holds) translation->invalid = new_ir->definitions[new_id].name;
                if (!holds) return false;
            }
            return true;
        }
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            const BoneInterpreterCollection *from = source->as.collection;
            size_t items = source->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * from->count : from->count;
            BoneInterpreterCollection *collection = calloc(1, sizeof(*collection));
            if (collection != NULL && items != 0) {
                collection->items = calloc(items, sizeof(*collection->items));
            }
            if (collection == NULL || (items != 0 && collection->items == NULL)) {
                free(collection);
                translation->exhausted = true;
                return false;
            }
            collection->references = 1;
            collection->capacity = items;
            collection->count = from->count;
            target->kind = source->kind;
            target->as.collection = collection;
            for (size_t index = 0; index < items; ++index) {
                if (!translate(translation, &from->items[index], &collection->items[index])) {
                    return false;
                }
            }
            return true;
        }
        default:
            translation->changed = true;
            return false;
    }
}

/* ---- Literals --------------------------------------------------------------- */

/* Adds the integer and text literals written inside span, each once, while
   there is room. Texts are borrowed from the program. */
static void add_literals(const BoneIr *ir, BoneSpan span, int64_t *integers,
    size_t *integer_count, const char **texts, size_t *text_count, size_t capacity) {
    for (size_t index = 0; index < ir->expression_count; ++index) {
        const BoneIrExpression *expression = &ir->expressions[index];
        if (expression->span.start < span.start || expression->span.end > span.end) continue;
        if (expression->kind == BONE_IR_EXPR_INTEGER) {
            bool known = false;
            for (size_t other = 0; !known && other < *integer_count; ++other) {
                known = integers[other] == expression->as.integer;
            }
            if (!known && *integer_count < capacity) {
                integers[(*integer_count)++] = expression->as.integer;
            }
        } else if (expression->kind == BONE_IR_EXPR_STRING
            && expression->as.string.bytes != NULL) {
            bool known = false;
            for (size_t other = 0; !known && other < *text_count; ++other) {
                known = strcmp(texts[other], expression->as.string.bytes) == 0;
            }
            if (!known && *text_count < capacity) {
                texts[(*text_count)++] = expression->as.string.bytes;
            }
        }
    }
}

/* The literals of a function and of the functions of the program it calls,
   directly or through a few others: the values its behavior turns on. */
static void collect_local_literals(Literals *local, const BoneIr *ir,
    BoneIrDefinitionId function) {
    BoneIrDefinitionId reached[BONE_BEHAVIOR_CALLEES];
    size_t count = 0;
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    reached[count++] = function;
    for (size_t next = 0; next < count; ++next) {
        BoneSpan span = ir->definitions[reached[next]].span;
        add_literals(ir, span, local->integers, &local->integer_count, local->texts,
            &local->text_count, BONE_BEHAVIOR_LOCAL_POOL);
        for (size_t index = 0; index < ir->expression_count
            && count < BONE_BEHAVIOR_CALLEES; ++index) {
            const BoneIrExpression *expression = &ir->expressions[index];
            if (expression->kind != BONE_IR_EXPR_CALL
                || expression->as.call.kind != BONE_IR_CALL_FUNCTION
                || expression->span.start < span.start || expression->span.end > span.end
                || expression->as.call.callable >= ir->callable_count) continue;
            BoneIrDefinitionId callee = ir->callables[expression->as.call.callable].owner;
            bool known = callee >= own;
            for (size_t other = 0; !known && other < count; ++other) {
                known = reached[other] == callee;
            }
            if (!known) reached[count++] = callee;
        }
    }
}

/* ---- Running ---------------------------------------------------------------- */

typedef enum {
    /* Returned, failed or stopped: something a caller observes. */
    OUTCOME_OBSERVED,
    /* The arguments do not satisfy the function's `requires`. */
    OUTCOME_REFUSED,
    /* A budget ran out before the call ended. */
    OUTCOME_UNFINISHED,
    /* The call could not be made with these arguments. */
    OUTCOME_INVALID,
} OutcomeKind;

typedef struct {
    OutcomeKind kind;
    bool returned;
    /* It stopped on a contract that is checked as the program runs: an
       `ensures`, a `fails` clause, a refinement, or the `requires` of
       something it called. */
    bool broke_contract;
    /* It stopped on a defect no contract describes, such as an overflow. */
    bool defect;
    /* Where and why it stopped, for telling one failure from another. */
    BoneInterpreterCode code;
    BoneSpan span;
    Text text;
} Outcome;

typedef struct {
    const BoneValidatedIr *program;
    BoneIrCallableId callable;
    BoneIrTypeId type_arguments[BONE_BEHAVIOR_TYPE_ARGUMENTS];
    size_t type_argument_count;
} Function;

/* Names the function a contract was broken in, when it is not the one that
   was called: " (in take)". */
static void text_append_place(Text *text, const BoneIr *ir, BoneSpan span,
    BoneIrCallableId called) {
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    for (size_t index = 0; index < own; ++index) {
        const BoneIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != BONE_IR_DEFINITION_FUNCTION || definition->name == NULL
            || span.start < definition->span.start || span.end > definition->span.end) continue;
        if (index == ir->callables[called].owner) return;
        text_append_string(text, " (in ");
        text_append_string(text, definition->name);
        text_append_string(text, ")");
        return;
    }
}

static void run(BoneBehavior *behavior, const Function *function,
    const BoneInterpreterValue *arguments, BoneInterpreterValue *writebacks, Outcome *outcome) {
    const BoneIr *ir = &function->program->ir;
    const BoneIrCallable *callable = &ir->callables[function->callable];
    size_t count = callable->parameters.count;
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_init(&writebacks[index]);
    BoneInterpreterRequest request = behavior->budget;
    request.callable = function->callable;
    request.definition = BONE_IR_NONE;
    request.arguments = arguments;
    request.argument_count = count;
    request.argument_writebacks = writebacks;
    request.type_arguments = function->type_arguments;
    request.type_argument_count = function->type_argument_count;
    BoneInterpreterResult result;
    bool returned = bone_validated_ir_interpret_function(function->program, &request, &result);
    Text *text = &outcome->text;
    outcome->kind = OUTCOME_OBSERVED;
    outcome->returned = returned;
    outcome->code = returned ? BONE_INTERPRETER_OK : result.diagnostic.code;
    outcome->span = returned ? (BoneSpan){0, 0} : result.diagnostic.span;
    if (returned) {
        text_append_string(text, "returned ");
        text_append_value(text, ir, &result.value);
        for (size_t index = 0; index < count; ++index) {
            if (writebacks[index].kind == BONE_INTERPRETER_VALUE_INVALID) continue;
            text_append_string(text, "; ");
            text_append_string(text, ir->locals[ir->roots[callable->parameters.offset
                + index]].name);
            text_append_string(text, " = ");
            text_append_value(text, ir, &writebacks[index]);
        }
    } else {
        switch (result.diagnostic.code) {
            case BONE_INTERPRETER_UNHANDLED_FAILURE:
                text_append_string(text, "failed with ");
                text_append_value(text, ir, &result.value);
                break;
            case BONE_INTERPRETER_STEP_LIMIT:
            case BONE_INTERPRETER_CALL_DEPTH_LIMIT:
            case BONE_INTERPRETER_VALUE_LIMIT:
            case BONE_INTERPRETER_TEXT_LIMIT:
            case BONE_INTERPRETER_HOST_CALL_LIMIT:
                outcome->kind = OUTCOME_UNFINISHED;
                text_append_string(text, "did not finish: ");
                text_append_string(text, result.diagnostic.message);
                break;
            case BONE_INTERPRETER_OK:
            case BONE_INTERPRETER_INVALID_REQUEST:
            case BONE_INTERPRETER_TYPE_INVARIANT:
            case BONE_INTERPRETER_INTERNAL_INVARIANT:
            case BONE_INTERPRETER_UNBOUND_OPERATION:
            case BONE_INTERPRETER_HOST_ERROR:
                outcome->kind = OUTCOME_INVALID;
                break;
            case BONE_INTERPRETER_REQUIRE_VIOLATION:
                if (result.diagnostic.call_depth == 1) {
                    outcome->kind = OUTCOME_REFUSED;
                    text_append_string(text, "refused: its requires does not hold");
                    break;
                }
                /* fall through */
            case BONE_INTERPRETER_REQUIRE_FALLBACK_RETURNED:
            case BONE_INTERPRETER_ENSURE_VIOLATION:
            case BONE_INTERPRETER_FAILS_VIOLATION:
            case BONE_INTERPRETER_REFINEMENT_VIOLATION:
            case BONE_INTERPRETER_LOOP_INVARIANT_VIOLATION:
            case BONE_INTERPRETER_LOOP_MEASURE_VIOLATION:
                outcome->broke_contract = true;
                text_append_string(text, "stopped: ");
                text_append_string(text, result.diagnostic.message);
                text_append_place(text, ir, result.diagnostic.span, function->callable);
                break;
            default:
                outcome->defect = true;
                text_append_string(text, "stopped: ");
                text_append_string(text, result.diagnostic.message);
                break;
        }
    }
    for (size_t index = 0; index < count; ++index) bone_interpreter_value_free(&writebacks[index]);
    bone_interpreter_result_free(&result);
}

static BoneIrDefinitionId function_with_identity(const BoneIr *ir, BoneSemanticId identity) {
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == BONE_IR_DEFINITION_FUNCTION
            && same_identity(ir->definitions[index].semantic_id, identity)) return index;
    }
    return BONE_IR_NONE;
}

/* Fills in the callable and, for a function with type parameters, Int64 for
   each of them. Returns why the function cannot be called, or NULL. */
static const char *function_prepare(Function *function, const BoneValidatedIr *program,
    BoneIrDefinitionId definition) {
    const BoneIr *ir = &program->ir;
    function->program = program;
    function->callable = ir->definitions[definition].callable;
    if (function->callable >= ir->callable_count) return "has no body";
    const BoneIrCallable *callable = &ir->callables[function->callable];
    if (callable->kind != BONE_IR_CALLABLE_FUNCTION || callable->body == BONE_IR_NONE) {
        return "has no body";
    }
    if (callable->effect_parameters.count != 0) return "takes an effect parameter";
    if (callable->generic_parameters.count > BONE_BEHAVIOR_TYPE_ARGUMENTS) {
        return "takes too many type parameters";
    }
    BoneIrTypeId integer = BONE_IR_NONE;
    for (size_t index = 0; integer == BONE_IR_NONE && index < ir->type_count; ++index) {
        if (ir->types[index].kind == BONE_IR_TYPE_INT64) integer = index;
    }
    function->type_argument_count = callable->generic_parameters.count;
    for (size_t index = 0; index < callable->generic_parameters.count; ++index) {
        if (ir->generic_parameters[callable->generic_parameters.offset + index].trait_bound
            != BONE_IR_NONE) return "takes a type parameter with a trait bound";
        if (integer == BONE_IR_NONE) return "takes a type parameter";
        function->type_arguments[index] = integer;
    }
    return NULL;
}

/* ---- What the tests show ---------------------------------------------------- */

typedef struct {
    const BoneIr *ir;
    Calls *calls;
    bool failed;
} Harvest;

/* Whether a value can be given to a function again: it holds no capability
   and no function. */
static bool plain_value(const BoneInterpreterValue *value, size_t depth) {
    if (depth > 64) return false;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_INT64:
        case BONE_INTERPRETER_VALUE_BOOL:
        case BONE_INTERPRETER_VALUE_TEXT:
        case BONE_INTERPRETER_VALUE_BYTES:
        case BONE_INTERPRETER_VALUE_UNIT:
            return true;
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!plain_value(&value->as.aggregate.fields[index], depth + 1)) return false;
            }
            return true;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            return plain_value(value->as.distinct.value, depth + 1);
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * value->as.collection->count : value->as.collection->count;
            for (size_t index = 0; index < items; ++index) {
                if (!plain_value(&value->as.collection->items[index], depth + 1)) return false;
            }
            return true;
        }
        default:
            return false;
    }
}

/* Keeps the arguments of a call a test makes, while there is room and no
   call with the same arguments is kept already. */
static void observe_call(void *context, BoneIrCallableId callable,
    const BoneInterpreterValue *arguments, size_t count) {
    Harvest *harvest = context;
    if (harvest->failed || count == 0 || callable >= harvest->ir->callable_count) return;
    Calls *calls = &harvest->calls[callable];
    if (calls->count >= BONE_BEHAVIOR_TEST_CALLS) return;
    for (size_t index = 0; index < count; ++index) {
        if (!plain_value(&arguments[index], 0)) return;
    }
    for (size_t earlier = 0; earlier < calls->count; ++earlier) {
        bool same = true;
        for (size_t index = 0; same && index < count; ++index) {
            bool supported = true;
            same = bone_interpreter_values_equal(&calls->calls[earlier].arguments[index],
                &arguments[index], &supported) && supported;
        }
        if (same) return;
    }
    BoneInterpreterValue *kept = calloc(count, sizeof(*kept));
    if (kept == NULL) {
        harvest->failed = true;
        return;
    }
    for (size_t index = 0; index < count; ++index) {
        if (!bone_interpreter_value_clone(&kept[index], &arguments[index])) {
            free_values(kept, count);
            free(kept);
            harvest->failed = true;
            return;
        }
    }
    calls->calls[calls->count++] = (Call){.arguments = kept, .count = count};
}

/* Notes a value and the values it is built from under their types. */
static void note_witnesses(Witnesses *witnesses, const BoneIr *ir,
    const BoneInterpreterValue *value, size_t depth) {
    if (depth > 64) return;
    BoneIrDefinitionId definition = BONE_IR_NONE;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            definition = value->as.aggregate.definition;
            /* fall through */
        case BONE_INTERPRETER_VALUE_TUPLE:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                note_witnesses(witnesses, ir, &value->as.aggregate.fields[index], depth + 1);
            }
            break;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            definition = value->as.distinct.definition;
            note_witnesses(witnesses, ir, value->as.distinct.value, depth + 1);
            break;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * value->as.collection->count : value->as.collection->count;
            for (size_t index = 0; index < items; ++index) {
                note_witnesses(witnesses, ir, &value->as.collection->items[index], depth + 1);
            }
            return;
        }
        default:
            return;
    }
    if (definition >= ir->definition_count) return;
    Witnesses *known = &witnesses[definition];
    if (known->count >= BONE_BEHAVIOR_WITNESSES) return;
    for (size_t index = 0; index < known->count; ++index) {
        bool supported = true;
        if (bone_interpreter_values_equal(known->values[index], value, &supported)
            && supported) return;
    }
    known->values[known->count++] = value;
}

/*
 * Runs the tests of both programs once and keeps the calls they make: inputs
 * that a person chose, and the only well-formed values of many types with
 * invariants. A test that fails or does not finish still shows the calls it
 * made. False when memory runs out.
 */
static bool harvest_tests(BoneBehavior *behavior) {
    if (behavior->harvested) return true;
    behavior->harvested = true;
    for (size_t side = 0; side < 2; ++side) {
        const BoneValidatedIr *program = side == 0 ? behavior->old_program
            : behavior->new_program;
        const BoneIr *ir = &program->ir;
        behavior->calls[side] = calloc(ir->callable_count == 0 ? 1 : ir->callable_count,
            sizeof(*behavior->calls[side]));
        behavior->witnesses[side] = calloc(ir->definition_count == 0 ? 1
            : ir->definition_count, sizeof(*behavior->witnesses[side]));
        if (behavior->calls[side] == NULL || behavior->witnesses[side] == NULL) return false;
        /* One program on both sides, as when a package's own contracts are
           checked: its tests are run once, for the new side. */
        if (side == 0 && behavior->old_program == behavior->new_program) continue;
        Harvest harvest = {.ir = ir, .calls = behavior->calls[side]};
        for (size_t index = 0; index < ir->definition_count && !harvest.failed; ++index) {
            const BoneIrDefinition *definition = &ir->definitions[index];
            if (definition->kind != BONE_IR_DEFINITION_TEST
                || definition->callable >= ir->callable_count) continue;
            BoneInterpreterRequest request = behavior->budget;
            request.limits.steps = BONE_BEHAVIOR_TEST_STEPS;
            request.limits.value_nodes = BONE_BEHAVIOR_TEST_STEPS;
            request.callable = definition->callable;
            request.definition = BONE_IR_NONE;
            request.test_entry = true;
            request.observe_call = observe_call;
            request.observe_context = &harvest;
            BoneInterpreterResult result;
            (void)bone_validated_ir_interpret_function(program, &request, &result);
            bone_interpreter_result_free(&result);
        }
        if (harvest.failed) return false;
        for (size_t callable = 0; callable < ir->callable_count; ++callable) {
            const Calls *calls = &behavior->calls[side][callable];
            for (size_t call = 0; call < calls->count; ++call) {
                for (size_t index = 0; index < calls->calls[call].count; ++index) {
                    note_witnesses(behavior->witnesses[side], ir,
                        &calls->calls[call].arguments[index], 0);
                }
            }
        }
    }
    return true;
}

/* Copies the arguments of the call into arguments. False when memory runs out. */
static bool take_call(const Call *call, BoneInterpreterValue *arguments) {
    for (size_t index = 0; index < call->count; ++index) {
        if (!bone_interpreter_value_clone(&arguments[index], &call->arguments[index])) {
            return false;
        }
    }
    return true;
}

/* The inputs a function was given already, by a hash of how they print. */
typedef struct {
    uint64_t slots[BONE_BEHAVIOR_TRIED];
} Tried;

/* Whether the input was given before; it counts as given from now on. */
static bool tried_before(Tried *tried, const Text *input) {
    uint64_t hash = UINT64_C(0xCBF29CE484222325);
    for (size_t index = 0; index < input->length; ++index) {
        hash = (hash ^ (unsigned char)input->bytes[index]) * UINT64_C(0x100000001B3);
    }
    if (hash == 0) hash = 1;
    for (size_t probe = 0; probe < BONE_BEHAVIOR_TRIED; ++probe) {
        uint64_t *slot = &tried->slots[(hash + probe) % BONE_BEHAVIOR_TRIED];
        if (*slot == hash) return true;
        if (*slot == 0) {
            *slot = hash;
            return false;
        }
    }
    return false;
}

/* ---- Shrinking -------------------------------------------------------------- */

/*
 * An input that broke a contract, or told two versions apart, made smaller
 * while it still does the same: each integer toward 0, each text, list and
 * map shorter, each enum a variant with fewer fields. A candidate is kept
 * when the refinements inside the arguments hold and `fails` says that the
 * same failure still occurs on it. At most BONE_BEHAVIOR_SHRINK_RUNS runs.
 */
typedef struct Shrink {
    /* The generator of the program the arguments are values of. */
    Generator *generator;
    BoneInterpreterValue *arguments;
    size_t count;
    size_t runs;
    size_t kept;
    bool exhausted;
    bool (*fails)(struct Shrink *shrink);
    void *context;
} Shrink;

static bool shrink_done(const Shrink *shrink) {
    return shrink->exhausted || shrink->runs >= BONE_BEHAVIOR_SHRINK_RUNS;
}

/* Whether every refined value inside the value satisfies its predicate. */
static bool refinements_hold(Shrink *shrink, const BoneInterpreterValue *value, size_t depth) {
    if (depth > 64) return false;
    switch (value->kind) {
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
        case BONE_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!refinements_hold(shrink, &value->as.aggregate.fields[index], depth + 1)) {
                    return false;
                }
            }
            return true;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == BONE_INTERPRETER_VALUE_MAP
                ? 2 * value->as.collection->count : value->as.collection->count;
            for (size_t index = 0; index < items; ++index) {
                if (!refinements_hold(shrink, &value->as.collection->items[index], depth + 1)) {
                    return false;
                }
            }
            return true;
        }
        case BONE_INTERPRETER_VALUE_DISTINCT: {
            if (!refinements_hold(shrink, value->as.distinct.value, depth + 1)) return false;
            const Generator *generator = shrink->generator;
            BoneIrDefinitionId definition = value->as.distinct.definition;
            if (definition >= generator->ir->definition_count
                || generator->ir->definitions[definition].kind != BONE_IR_DEFINITION_REFINED
                || generator->ir->definitions[definition].generic_parameters.count != 0) {
                return true;
            }
            BoneInterpreterResult check;
            bool holds = bone_validated_ir_refinement_holds(generator->program, definition,
                value->as.distinct.value, &generator->behavior->budget, &check);
            bone_interpreter_result_free(&check);
            return holds;
        }
        default:
            return true;
    }
}

/* Puts the candidate in place of *slot and keeps it when the input still
   fails the same way. The candidate is consumed either way. */
static bool shrink_try(Shrink *shrink, BoneInterpreterValue *slot,
    BoneInterpreterValue *candidate) {
    if (shrink_done(shrink)) {
        bone_interpreter_value_free(candidate);
        return false;
    }
    BoneInterpreterValue saved = *slot;
    *slot = *candidate;
    bone_interpreter_value_init(candidate);
    bool kept = true;
    for (size_t index = 0; kept && index < shrink->count; ++index) {
        kept = refinements_hold(shrink, &shrink->arguments[index], 0);
    }
    if (kept) {
        ++shrink->runs;
        kept = shrink->fails(shrink);
    }
    if (kept) {
        bone_interpreter_value_free(&saved);
        ++shrink->kept;
    } else {
        bone_interpreter_value_free(slot);
        *slot = saved;
    }
    return kept;
}

static void shrink_integer(Shrink *shrink, BoneInterpreterValue *slot) {
    if (slot->as.integer == 0) return;
    BoneInterpreterValue candidate;
    (void)bone_interpreter_value_int64(&candidate, 0);
    if (shrink_try(shrink, slot, &candidate)) return;
    /* The value nearest 0 known not to fail; it and the value in place have
       the same sign, so their difference does not overflow. */
    int64_t closest = 0;
    for (;;) {
        int64_t step = (slot->as.integer - closest) / 2;
        if (step == 0 || shrink_done(shrink)) return;
        (void)bone_interpreter_value_int64(&candidate, closest + step);
        if (!shrink_try(shrink, slot, &candidate)) closest += step;
    }
}

static bool inside_character(const char *bytes, size_t length, size_t at) {
    return at < length && ((unsigned char)bytes[at] & 0xC0) == 0x80;
}

/* Leaves out ever smaller runs of characters, first all of them. */
static void shrink_text(Shrink *shrink, BoneInterpreterValue *slot) {
    for (size_t chunk = slot->as.text.length; chunk != 0; chunk /= 2) {
        for (size_t from = 0; from + chunk <= slot->as.text.length;) {
            if (shrink_done(shrink)) return;
            const char *bytes = slot->as.text.bytes;
            size_t length = slot->as.text.length;
            if (inside_character(bytes, length, from)
                || inside_character(bytes, length, from + chunk)) {
                ++from;
                continue;
            }
            char *shorter = malloc(length - chunk + 1);
            BoneInterpreterValue candidate;
            bool made = shorter != NULL;
            if (made) {
                memcpy(shorter, bytes, from);
                memcpy(shorter + from, bytes + from + chunk, length - from - chunk);
                made = bone_interpreter_value_text(&candidate, shorter, length - chunk);
            }
            free(shorter);
            if (!made) {
                shrink->exhausted = true;
                return;
            }
            if (!shrink_try(shrink, slot, &candidate)) from += chunk;
        }
    }
}

/* A copy of a list or map without `removed` of its entries from `from`. */
static bool collection_without(const BoneInterpreterValue *source, size_t from, size_t removed,
    BoneInterpreterValue *copy) {
    size_t width = source->kind == BONE_INTERPRETER_VALUE_MAP ? 2 : 1;
    const BoneInterpreterCollection *items = source->as.collection;
    size_t count = items->count - removed;
    BoneInterpreterCollection *collection = calloc(1, sizeof(*collection));
    if (collection != NULL && count != 0) {
        collection->items = calloc(width * count, sizeof(*collection->items));
    }
    if (collection == NULL || (count != 0 && collection->items == NULL)) {
        free(collection);
        return false;
    }
    collection->references = 1;
    collection->capacity = width * count;
    bone_interpreter_value_init(copy);
    copy->kind = source->kind;
    copy->as.collection = collection;
    for (size_t entry = 0; entry < items->count; ++entry) {
        if (entry >= from && entry - from < removed) continue;
        BoneInterpreterValue *slot = &collection->items[width * collection->count];
        bool cloned = true;
        for (size_t part = 0; cloned && part < width; ++part) {
            cloned = bone_interpreter_value_clone(&slot[part], &items->items[width * entry + part]);
        }
        if (!cloned) {
            /* The entry is not counted yet; its key may be. */
            bone_interpreter_value_free(&slot[0]);
            bone_interpreter_value_free(copy);
            return false;
        }
        ++collection->count;
    }
    return true;
}

static void shrink_value(Shrink *shrink, BoneInterpreterValue *slot, size_t depth);

/* Leaves out ever smaller runs of entries, first all of them, then shrinks
   each item, or each entry's value: the keys stay as they are, so that they
   stay distinct. */
static void shrink_collection(Shrink *shrink, BoneInterpreterValue *slot, size_t depth) {
    for (size_t chunk = slot->as.collection->count; chunk != 0; chunk /= 2) {
        for (size_t from = 0; from + chunk <= slot->as.collection->count;) {
            if (shrink_done(shrink)) return;
            BoneInterpreterValue candidate;
            if (!collection_without(slot, from, chunk, &candidate)) {
                shrink->exhausted = true;
                return;
            }
            if (!shrink_try(shrink, slot, &candidate)) from += chunk;
        }
    }
    /* A list or map may be shared; its items are changed in a copy of its own. */
    if (slot->as.collection->references != 1) {
        BoneInterpreterValue copy;
        if (!collection_without(slot, 0, 0, &copy)) {
            shrink->exhausted = true;
            return;
        }
        bone_interpreter_value_free(slot);
        *slot = copy;
    }
    size_t width = slot->kind == BONE_INTERPRETER_VALUE_MAP ? 2 : 1;
    for (size_t entry = 0; entry < slot->as.collection->count; ++entry) {
        shrink_value(shrink, &slot->as.collection->items[width * entry + width - 1], depth + 1);
    }
}

/* Tries the variants with fewer fields than the one in place, built from the
   smallest values. */
static void shrink_variant(Shrink *shrink, BoneInterpreterValue *slot) {
    Generator *generator = shrink->generator;
    const BoneIr *ir = generator->ir;
    BoneIrDefinitionId type = slot->as.aggregate.definition;
    if (type >= ir->definition_count
        || ir->definitions[type].generic_parameters.count != 0) return;
    const BoneIrDefinition *definition = &ir->definitions[type];
    for (size_t index = 0; index < definition->variants.count && !shrink_done(shrink);
        ++index) {
        BoneIrVariantId variant = definition->variants.offset + index;
        const BoneIrVariant *simpler = &ir->variants[variant];
        if (simpler->fields.count >= ir->variants[slot->as.aggregate.variant].fields.count) {
            continue;
        }
        BoneInterpreterValue candidate;
        bone_interpreter_value_init(&candidate);
        candidate.kind = BONE_INTERPRETER_VALUE_ENUM;
        candidate.as.aggregate.definition = type;
        candidate.as.aggregate.variant = variant;
        generator->nodes = BONE_BEHAVIOR_INPUT_NODES;
        generator->seen_count = 0;
        generator->boundary = SIZE_MAX;
        bool built = generate_fields(generator, NULL, ir->fields + simpler->fields.offset,
            simpler->fields.count, NULL, 0, &candidate);
        generator->unsupported = NULL;
        generator->rejected = false;
        if (!built) {
            bone_interpreter_value_free(&candidate);
            if (generator->exhausted) shrink->exhausted = true;
            continue;
        }
        (void)shrink_try(shrink, slot, &candidate);
    }
}

static void shrink_value(Shrink *shrink, BoneInterpreterValue *slot, size_t depth) {
    if (depth > 64 || shrink_done(shrink)) return;
    switch (slot->kind) {
        case BONE_INTERPRETER_VALUE_INT64:
            shrink_integer(shrink, slot);
            break;
        case BONE_INTERPRETER_VALUE_BOOL:
            if (slot->as.boolean) {
                BoneInterpreterValue candidate;
                (void)bone_interpreter_value_bool(&candidate, false);
                (void)shrink_try(shrink, slot, &candidate);
            }
            break;
        case BONE_INTERPRETER_VALUE_TEXT:
            shrink_text(shrink, slot);
            break;
        case BONE_INTERPRETER_VALUE_LIST:
        case BONE_INTERPRETER_VALUE_MAP:
            shrink_collection(shrink, slot, depth);
            break;
        case BONE_INTERPRETER_VALUE_ENUM:
            shrink_variant(shrink, slot);
            /* fall through */
        case BONE_INTERPRETER_VALUE_TUPLE:
        case BONE_INTERPRETER_VALUE_RECORD:
            /* Its parts may be shared; they are changed in a copy of its own. */
            if (!bone_interpreter_value_own(slot)) {
                shrink->exhausted = true;
                break;
            }
            for (size_t index = 0; index < slot->as.aggregate.field_count; ++index) {
                shrink_value(shrink, &slot->as.aggregate.fields[index], depth + 1);
            }
            break;
        case BONE_INTERPRETER_VALUE_DISTINCT:
            if (!bone_interpreter_value_own(slot)) {
                shrink->exhausted = true;
                break;
            }
            shrink_value(shrink, slot->as.distinct.value, depth + 1);
            break;
        default:
            break;
    }
}

/* Shrinks the arguments pass after pass while a pass still makes progress. */
static void shrink_input(Shrink *shrink) {
    size_t kept = 0;
    do {
        kept = shrink->kept;
        for (size_t index = 0; index < shrink->count; ++index) {
            shrink_value(shrink, &shrink->arguments[index], 0);
        }
    } while (shrink->kept != kept && !shrink_done(shrink));
}

/* "a = 1, b = 2" */
static void render_input(Text *input, const BoneIr *ir, const BoneIrCallable *callable,
    const BoneInterpreterValue *arguments, size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) text_append_string(input, ", ");
        text_append_string(input, ir->locals[ir->roots[callable->parameters.offset + index]].name);
        text_append_string(input, " = ");
        text_append_value(input, ir, &arguments[index]);
    }
}

static bool same_span(BoneSpan left, BoneSpan right) {
    return left.start == right.start && left.end == right.end;
}

/* Clones count values; false when memory runs out. */
static bool clone_values(BoneInterpreterValue *target, const BoneInterpreterValue *source,
    size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (!bone_interpreter_value_clone(&target[index], &source[index])) return false;
    }
    return true;
}

/* ---- Comparing and checking ------------------------------------------------- */

/* What the two versions did with one input of the old version. */
typedef struct {
    Outcome was;
    Outcome now;
    /* The input has a counterpart in the new version. */
    bool carried;
    /* The types of the parameters changed, or memory ran out. */
    bool changed;
    bool exhausted;
} Pair;

static void compare_input(BoneBehavior *behavior, const Function *was, const Function *now,
    const BoneInterpreterValue *arguments, size_t count, BoneInterpreterValue *translated,
    BoneInterpreterValue *writebacks, Pair *pair) {
    run(behavior, was, arguments, writebacks, &pair->was);
    if (pair->was.kind != OUTCOME_OBSERVED) return;
    Translation translation = {.behavior = behavior};
    pair->carried = true;
    for (size_t index = 0; pair->carried && index < count; ++index) {
        pair->carried = translate(&translation, &arguments[index], &translated[index]);
    }
    if (pair->carried) {
        run(behavior, now, translated, writebacks, &pair->now);
        if (pair->now.kind == OUTCOME_INVALID) translation.changed = true;
    } else if (translation.invalid != NULL && !translation.changed) {
        text_append_string(&pair->now.text, "refused: the input is not a valid ");
        text_append_string(&pair->now.text, translation.invalid);
    }
    pair->changed = translation.changed;
    pair->exhausted = translation.exhausted;
    free_values(translated, count);
}

static void pair_free(Pair *pair) {
    free(pair->was.text.bytes);
    free(pair->now.text.bytes);
}

/* What the new version did on an input the versions differ on: broke a
   contract (0), refused the input (1), stopped on a defect (2), or did
   something its contract allows (3). */
static unsigned difference_kind(const Pair *pair) {
    if (pair->now.broke_contract) return 0;
    if (pair->now.kind == OUTCOME_REFUSED || !pair->carried) return 1;
    if (pair->now.defect) return 2;
    return 3;
}

static unsigned abnormal_count(const Pair *pair) {
    return (pair->was.returned ? 0u : 1u) + (pair->now.returned ? 0u : 1u);
}

/* The difference an input of bone_behavior_compare is shrunk under, and what
   each version did with the input as it is now. */
typedef struct {
    BoneBehavior *behavior;
    const Function *was;
    const Function *now;
    BoneInterpreterValue *translated;
    BoneInterpreterValue *writebacks;
    unsigned kind;
    unsigned abnormal;
    BoneInterpreterCode code;
    BoneSpan span;
    Pair pair;
} Difference;

static bool still_differs(Shrink *shrink) {
    Difference *difference = shrink->context;
    Pair pair = {0};
    compare_input(difference->behavior, difference->was, difference->now, shrink->arguments,
        shrink->count, difference->translated, difference->writebacks, &pair);
    if (pair.exhausted || pair.was.text.failed || pair.now.text.failed) shrink->exhausted = true;
    bool same = !shrink->exhausted && pair.was.kind == OUTCOME_OBSERVED && !pair.changed
        && pair.was.text.bytes != NULL && pair.now.text.bytes != NULL
        && strcmp(pair.was.text.bytes, pair.now.text.bytes) != 0
        && difference_kind(&pair) == difference->kind
        && abnormal_count(&pair) == difference->abnormal
        && pair.now.code == difference->code && same_span(pair.now.span, difference->span);
    if (same) {
        pair_free(&difference->pair);
        difference->pair = pair;
    } else {
        pair_free(&pair);
    }
    return same;
}

static void not_compared(BoneBehaviorResult *result, const char *reason) {
    result->verdict = BONE_BEHAVIOR_NOT_COMPARED;
    snprintf(result->reason, sizeof(result->reason), "%s", reason);
}

bool bone_behavior_compare(BoneBehavior *behavior, BoneSemanticId old_function,
    BoneSemanticId new_function, BoneBehaviorResult *result) {
    memset(result, 0, sizeof(*result));
    const BoneIr *old_ir = &behavior->old_program->ir;
    const BoneIr *new_ir = &behavior->new_program->ir;
    BoneIrDefinitionId old_definition = function_with_identity(old_ir, old_function);
    BoneIrDefinitionId new_definition_id = function_with_identity(new_ir, new_function);
    if (old_definition == BONE_IR_NONE || new_definition_id == BONE_IR_NONE) {
        not_compared(result, "is not a function in both versions");
        return true;
    }
    Function was;
    Function now;
    const char *obstacle = function_prepare(&was, behavior->old_program, old_definition);
    if (obstacle == NULL) {
        obstacle = function_prepare(&now, behavior->new_program, new_definition_id);
    }
    if (obstacle != NULL) {
        not_compared(result, obstacle);
        return true;
    }
    const BoneIrCallable *callable = &old_ir->callables[was.callable];
    size_t count = callable->parameters.count;
    if (new_ir->callables[now.callable].parameters.count != count
        || now.type_argument_count != was.type_argument_count) {
        not_compared(result, "its parameters changed");
        return true;
    }
    result->takes_arguments = count != 0;
    if (!harvest_tests(behavior)) return false;
    /* The calls the old version's tests make come first, then generated
       inputs. */
    const Calls *tested = &behavior->calls[0][was.callable];
    BoneInterpreterValue *values = calloc(4 * (count == 0 ? 1 : count), sizeof(*values));
    Tried *tried = calloc(1, sizeof(*tried));
    if (values == NULL || tried == NULL) {
        free(values);
        free(tried);
        return false;
    }
    BoneInterpreterValue *arguments = values;
    BoneInterpreterValue *translated = values + count;
    BoneInterpreterValue *writebacks = values + 2 * count;
    /* The input shown, shrunk once all are run. */
    BoneInterpreterValue *example = values + 3 * count;
    TypeScope scope = {
        .offset = callable->generic_parameters.offset,
        .count = was.type_argument_count,
    };
    memcpy(scope.arguments, was.type_arguments, sizeof(scope.arguments));
    Literals local = {0};
    collect_local_literals(&local, old_ir, old_definition);
    collect_local_literals(&local, new_ir, new_definition_id);
    Generator generator = {
        .behavior = behavior,
        .program = behavior->old_program,
        .ir = old_ir,
        .factories = behavior->factories[0],
        .factory_count = behavior->factory_counts[0],
        .witnesses = behavior->witnesses[0],
        .local = &local,
        .random = {random_start(behavior, old_function)},
    };
    Difference difference = {
        .behavior = behavior, .was = &was, .now = &now, .translated = translated,
        .writebacks = writebacks,
    };
    size_t from_tests = count == 0 ? 0 : tested->count;
    size_t wanted = count == 0 ? 1 : BONE_BEHAVIOR_INPUTS;
    size_t attempts = count == 0 ? 1 : from_tests + BONE_BEHAVIOR_ATTEMPTS;
    size_t refused = 0;
    size_t unfinished = 0;
    size_t shortest = SIZE_MAX;
    unsigned fewest_abnormal = UINT_MAX;
    bool complete = true;
    const char *stopped = NULL;
    for (size_t attempt = 0; attempt < attempts
        && result->inputs - result->from_tests < wanted
        && stopped == NULL && complete; ++attempt) {
        generator.nodes = 0;
        generator.seen_count = 0;
        generator.rejected = false;
        bool generated = true;
        bool tested_call = attempt < from_tests;
        /* Boundary values first, then random ones. */
        generator.boundary = !tested_call && attempt - from_tests < BONE_BEHAVIOR_BOUNDARY_INPUTS
            ? attempt - from_tests : SIZE_MAX;
        generator.boundary_draws = 0;
        if (tested_call) {
            if (!take_call(&tested->calls[attempt], arguments)) generator.exhausted = true;
            generated = !generator.exhausted;
        }
        for (size_t index = 0; !tested_call && generated && index < count; ++index) {
            generated = generate(&generator, old_ir->locals[old_ir->roots[
                callable->parameters.offset + index]].type, &scope, 0, &arguments[index]);
        }
        Pair pair = {0};
        Text input = {0};
        if (!generated) {
            if (generator.exhausted) complete = false;
            else if (generator.rejected) ++refused;
            else stopped = generator.unsupported != NULL ? generator.unsupported
                : "takes a type that cannot be generated";
            goto next;
        }
        render_input(&input, old_ir, callable, arguments, count);
        if (input.failed) {
            complete = false;
            goto next;
        }
        /* An input is tried once: what is counted is distinct inputs. */
        if (count != 0 && tried_before(tried, &input)) goto next;
        compare_input(behavior, &was, &now, arguments, count, translated, writebacks, &pair);
        if (pair.was.kind == OUTCOME_REFUSED) ++refused;
        if (pair.was.kind == OUTCOME_UNFINISHED) {
            /* A function that keeps running out of budget is not worth the
               time of every attempt. */
            if (!tested_call && ++unfinished >= BONE_BEHAVIOR_UNFINISHED) attempts = attempt;
        }
        if (pair.was.kind == OUTCOME_INVALID && !tested_call) stopped = "could not be run";
        if (pair.was.kind != OUTCOME_OBSERVED) goto next;
        if (pair.exhausted) complete = false;
        else if (pair.changed) stopped = "the types of its parameters changed";
        if (!complete || stopped != NULL) goto next;
        if (pair.was.text.failed || pair.now.text.failed
            || pair.was.text.bytes == NULL || pair.now.text.bytes == NULL) {
            complete = false;
            goto next;
        }
        ++result->inputs;
        if (tested_call) ++result->from_tests;
        if (pair.was.returned) ++result->returned;
        if (strcmp(pair.was.text.bytes, pair.now.text.bytes) != 0) {
            ++result->differing;
            unsigned kind = difference_kind(&pair);
            if (kind == 0) ++result->breaking;
            else if (kind == 1) ++result->refused;
            else if (kind == 2) ++result->stopped;
            /* The example shown is one where both versions returned, when
               there is one, and among those the shortest input. */
            unsigned abnormal = abnormal_count(&pair);
            if (abnormal < fewest_abnormal
                || (abnormal == fewest_abnormal && input.length < shortest)) {
                fewest_abnormal = abnormal;
                shortest = input.length;
                free_values(example, count);
                if (!clone_values(example, arguments, count)) complete = false;
                pair_free(&difference.pair);
                difference.pair = pair;
                memset(&pair, 0, sizeof(pair));
                difference.kind = kind;
                difference.abnormal = abnormal;
                difference.code = difference.pair.now.code;
                difference.span = difference.pair.now.span;
            }
        }
    next:
        free(input.bytes);
        pair_free(&pair);
        free_values(arguments, count);
    }
    if (complete && stopped == NULL && result->differing != 0) {
        /* The example is shown as small as it still differs in the same way. */
        Shrink shrink = {
            .generator = &generator, .arguments = example, .count = count,
            .fails = still_differs, .context = &difference,
        };
        shrink_input(&shrink);
        Text input = {0};
        render_input(&input, old_ir, callable, example, count);
        result->input = count == 0 ? NULL : text_shown(&input);
        (void)texts_shown_apart(&difference.pair.was.text, &difference.pair.now.text,
            &result->was, &result->now);
        free(input.bytes);
        if (shrink.exhausted || input.failed || (count != 0 && result->input == NULL)
            || result->was == NULL || result->now == NULL) complete = false;
    }
    pair_free(&difference.pair);
    free_values(example, count);
    free(values);
    free(tried);
    if (!complete) {
        bone_behavior_result_free(result);
        return false;
    }
    if (stopped != NULL) {
        bone_behavior_result_free(result);
        memset(result, 0, sizeof(*result));
        not_compared(result, stopped);
    } else if (result->inputs == 0) {
        not_compared(result, refused != 0 ? "no generated input satisfied its requires"
            : unfinished != 0 ? "it did not finish on any generated input"
            : "no input could be generated");
    } else {
        result->verdict = result->differing != 0 ? BONE_BEHAVIOR_DIFFERS : BONE_BEHAVIOR_SAME;
    }
    return true;
}

static void not_checked(BoneBehaviorCheck *check, const char *reason) {
    check->verdict = BONE_BEHAVIOR_NOT_CHECKED;
    snprintf(check->reason, sizeof(check->reason), "%s", reason);
}

/* Whether the old version stops on the input just as the new one did. */
static bool stopped_before(BoneBehavior *behavior, const Function *was,
    const BoneInterpreterValue *arguments, size_t count, BoneInterpreterValue *translated,
    BoneInterpreterValue *writebacks, const Outcome *outcome, bool *exhausted) {
    Translation translation = {.behavior = behavior, .to_old = true};
    bool carried = true;
    for (size_t index = 0; carried && index < count; ++index) {
        carried = translate(&translation, &arguments[index], &translated[index]);
    }
    bool before = false;
    if (translation.exhausted) {
        *exhausted = true;
    } else if (carried) {
        Outcome old_outcome = {0};
        run(behavior, was, translated, writebacks, &old_outcome);
        before = old_outcome.text.bytes != NULL && !old_outcome.text.failed
            && strcmp(old_outcome.text.bytes, outcome->text.bytes) == 0;
        free(old_outcome.text.bytes);
    }
    free_values(translated, count);
    return before;
}

/* The failure an input of bone_behavior_check is shrunk under, and what
   happened on the input as it is now. */
typedef struct {
    BoneBehavior *behavior;
    const Function *function;
    /* The old version, when the input is given to it too. */
    const Function *was;
    BoneInterpreterValue *translated;
    BoneInterpreterValue *writebacks;
    bool broke_contract;
    bool before;
    BoneInterpreterCode code;
    BoneSpan span;
    Text outcome;
} Failure;

static bool still_fails(Shrink *shrink) {
    Failure *failure = shrink->context;
    Outcome outcome = {0};
    run(failure->behavior, failure->function, shrink->arguments, failure->writebacks,
        &outcome);
    if (outcome.text.failed) shrink->exhausted = true;
    bool same = !shrink->exhausted && outcome.kind == OUTCOME_OBSERVED
        && outcome.text.bytes != NULL && (outcome.broke_contract || outcome.defect)
        && outcome.broke_contract == failure->broke_contract
        && outcome.code == failure->code && same_span(outcome.span, failure->span);
    if (same && failure->was != NULL) {
        same = stopped_before(failure->behavior, failure->was, shrink->arguments,
            shrink->count, failure->translated, failure->writebacks, &outcome,
            &shrink->exhausted) == failure->before && !shrink->exhausted;
    }
    if (same) {
        free(failure->outcome.bytes);
        failure->outcome = outcome.text;
    } else {
        free(outcome.text.bytes);
    }
    return same;
}

bool bone_behavior_check(BoneBehavior *behavior, const BoneSemanticId *old_identity,
    BoneSemanticId function_identity, BoneBehaviorCheck *check) {
    memset(check, 0, sizeof(*check));
    const BoneIr *ir = &behavior->new_program->ir;
    BoneIrDefinitionId definition = function_with_identity(ir, function_identity);
    if (definition == BONE_IR_NONE) {
        not_checked(check, "is not a function");
        return true;
    }
    Function function;
    const char *obstacle = function_prepare(&function, behavior->new_program, definition);
    if (obstacle != NULL) {
        not_checked(check, obstacle);
        return true;
    }
    for (size_t index = 0; index < ir->obligation_count; ++index) {
        const BoneIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == BONE_CONTRACT_ENSURES
            && obligation->owner_kind == BONE_CONTRACT_OWNER_ITEM
            && obligation->owner == definition) check->has_ensures = true;
    }
    const BoneIrCallable *callable = &ir->callables[function.callable];
    size_t count = callable->parameters.count;
    check->takes_arguments = count != 0;
    /* The old version, when there is one that takes the same parameters: an
       input the new version stops on is given to it too, to tell what the
       change brought from what was there before. */
    Function was;
    if (old_identity != NULL) {
        const BoneIr *old_ir = &behavior->old_program->ir;
        BoneIrDefinitionId old_definition = function_with_identity(old_ir, *old_identity);
        check->compared = old_definition != BONE_IR_NONE
            && function_prepare(&was, behavior->old_program, old_definition) == NULL
            && old_ir->callables[was.callable].parameters.count == count
            && was.type_argument_count == function.type_argument_count;
    }
    if (!harvest_tests(behavior)) return false;
    /* The calls the tests of the new version make come first, then generated
       inputs. */
    const Calls *tested = &behavior->calls[1][function.callable];
    BoneInterpreterValue *values = calloc(4 * (count == 0 ? 1 : count), sizeof(*values));
    Tried *tried = calloc(1, sizeof(*tried));
    if (values == NULL || tried == NULL) {
        free(values);
        free(tried);
        return false;
    }
    BoneInterpreterValue *arguments = values;
    BoneInterpreterValue *writebacks = values + count;
    BoneInterpreterValue *translated = values + 2 * count;
    /* The input shown, shrunk once all are run. */
    BoneInterpreterValue *example = values + 3 * count;
    TypeScope scope = {
        .offset = callable->generic_parameters.offset,
        .count = function.type_argument_count,
    };
    memcpy(scope.arguments, function.type_arguments, sizeof(scope.arguments));
    Literals local = {0};
    collect_local_literals(&local, ir, definition);
    Generator generator = {
        .behavior = behavior,
        .program = behavior->new_program,
        .ir = ir,
        .factories = behavior->factories[1],
        .factory_count = behavior->factory_counts[1],
        .witnesses = behavior->witnesses[1],
        .local = &local,
        .random = {random_start(behavior, function_identity)},
    };
    Failure failure = {
        .behavior = behavior, .function = &function,
        .was = check->compared ? &was : NULL,
        .translated = translated, .writebacks = writebacks,
    };
    size_t from_tests = count == 0 ? 0 : tested->count;
    size_t wanted = count == 0 ? 1 : BONE_BEHAVIOR_INPUTS;
    size_t attempts = count == 0 ? 1 : from_tests + BONE_BEHAVIOR_ATTEMPTS;
    size_t refused = 0;
    size_t unfinished = 0;
    size_t shortest = SIZE_MAX;
    unsigned shown = 0;
    bool complete = true;
    const char *stopped = NULL;
    for (size_t attempt = 0; attempt < attempts
        && check->inputs - check->from_tests < wanted
        && stopped == NULL && complete; ++attempt) {
        generator.nodes = 0;
        generator.seen_count = 0;
        generator.rejected = false;
        bool generated = true;
        bool tested_call = attempt < from_tests;
        /* Boundary values first, then random ones. */
        generator.boundary = !tested_call && attempt - from_tests < BONE_BEHAVIOR_BOUNDARY_INPUTS
            ? attempt - from_tests : SIZE_MAX;
        generator.boundary_draws = 0;
        if (tested_call) {
            if (!take_call(&tested->calls[attempt], arguments)) generator.exhausted = true;
            generated = !generator.exhausted;
        }
        for (size_t index = 0; !tested_call && generated && index < count; ++index) {
            generated = generate(&generator, ir->locals[ir->roots[
                callable->parameters.offset + index]].type, &scope, 0, &arguments[index]);
        }
        Outcome outcome = {0};
        Text input = {0};
        bool before = false;
        unsigned rank = 0;
        if (!generated) {
            if (generator.exhausted) complete = false;
            else if (generator.rejected) ++refused;
            else stopped = generator.unsupported != NULL ? generator.unsupported
                : "takes a type that cannot be generated";
            goto next;
        }
        render_input(&input, ir, callable, arguments, count);
        if (input.failed) {
            complete = false;
            goto next;
        }
        if (count != 0 && tried_before(tried, &input)) goto next;
        run(behavior, &function, arguments, writebacks, &outcome);
        if (outcome.kind == OUTCOME_REFUSED) ++refused;
        if (outcome.kind == OUTCOME_UNFINISHED && !tested_call
            && ++unfinished >= BONE_BEHAVIOR_UNFINISHED) attempts = attempt;
        if (outcome.kind == OUTCOME_INVALID && !tested_call) stopped = "could not be run";
        if (outcome.kind != OUTCOME_OBSERVED) goto next;
        if (outcome.text.failed || outcome.text.bytes == NULL) {
            complete = false;
            goto next;
        }
        ++check->inputs;
        if (tested_call) ++check->from_tests;
        if (!outcome.broke_contract && !outcome.defect) goto next;
        if (check->compared) {
            bool exhausted = false;
            before = stopped_before(behavior, &was, arguments, count, translated, writebacks,
                &outcome, &exhausted);
            if (exhausted) {
                complete = false;
                goto next;
            }
        }
        if (outcome.broke_contract) {
            ++check->broken;
            if (before) ++check->broken_before;
        } else {
            ++check->stopped;
            if (before) ++check->stopped_before;
        }
        /* The example shown is a broken contract rather than a defect, one
           the change brought rather than one that was there before, and
           among those the shortest input. */
        rank = (outcome.broke_contract ? 3u : 1u) + (before ? 0u : 1u);
        if (rank < shown) goto next;
        if (rank > shown || input.length < shortest) {
            shown = rank;
            shortest = input.length;
            free_values(example, count);
            if (!clone_values(example, arguments, count)) complete = false;
            free(failure.outcome.bytes);
            failure.outcome = outcome.text;
            outcome.text = (Text){0};
            failure.broke_contract = outcome.broke_contract;
            failure.before = before;
            failure.code = outcome.code;
            failure.span = outcome.span;
        }
    next:
        free(input.bytes);
        free(outcome.text.bytes);
        free_values(arguments, count);
    }
    if (complete && stopped == NULL && shown != 0) {
        /* The example is shown as small as it still fails in the same way. */
        Shrink shrink = {
            .generator = &generator, .arguments = example, .count = count,
            .fails = still_fails, .context = &failure,
        };
        shrink_input(&shrink);
        Text input = {0};
        render_input(&input, ir, callable, example, count);
        check->input = count == 0 ? NULL : text_shown(&input);
        check->outcome = text_shown(&failure.outcome);
        free(input.bytes);
        if (shrink.exhausted || input.failed || (count != 0 && check->input == NULL)
            || check->outcome == NULL) complete = false;
    }
    free(failure.outcome.bytes);
    free_values(example, count);
    free(values);
    free(tried);
    if (!complete) {
        bone_behavior_check_free(check);
        return false;
    }
    if (stopped != NULL) {
        bone_behavior_check_free(check);
        bool has_ensures = check->has_ensures;
        bool compared = check->compared;
        memset(check, 0, sizeof(*check));
        check->has_ensures = has_ensures;
        check->compared = compared;
        not_checked(check, stopped);
    } else if (check->inputs == 0) {
        not_checked(check, refused != 0 ? "no generated input satisfied its requires"
            : unfinished != 0 ? "it did not finish on any generated input"
            : "no input could be generated");
    } else {
        check->verdict = check->broken != 0 ? BONE_BEHAVIOR_BROKEN : BONE_BEHAVIOR_HONORED;
    }
    return true;
}

void bone_behavior_check_free(BoneBehaviorCheck *check) {
    if (check == NULL) return;
    free(check->input);
    free(check->outcome);
    check->input = NULL;
    check->outcome = NULL;
}

void bone_behavior_result_free(BoneBehaviorResult *result) {
    if (result == NULL) return;
    free(result->input);
    free(result->was);
    free(result->now);
    result->input = NULL;
    result->was = NULL;
    result->now = NULL;
}

/* ---- Setting up ------------------------------------------------------------- */

static void collect_literals(BoneBehavior *behavior, const BoneIr *ir) {
    add_literals(ir, (BoneSpan){0, SIZE_MAX}, behavior->integers, &behavior->integer_count,
        behavior->texts, &behavior->text_count, BONE_BEHAVIOR_POOL);
}

/* The functions a value of a type can be had from: those of the program
   itself that take no type parameter and return a record, an enum or a
   distinct type. One that turns out to need a capability or a function is
   dropped when it is first tried. */
static bool collect_factories(const BoneIr *ir, Factory **factories, size_t *factory_count) {
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    *factories = calloc(own == 0 ? 1 : own, sizeof(**factories));
    if (*factories == NULL) return false;
    for (size_t index = 0; index < own; ++index) {
        const BoneIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != BONE_IR_DEFINITION_FUNCTION
            || definition->callable >= ir->callable_count) continue;
        const BoneIrCallable *callable = &ir->callables[definition->callable];
        if (callable->kind != BONE_IR_CALLABLE_FUNCTION || callable->body == BONE_IR_NONE
            || callable->generic_parameters.count != 0
            || callable->effect_parameters.count != 0
            || callable->result >= ir->type_count) continue;
        const BoneIrType *result = &ir->types[callable->result];
        if (result->kind != BONE_IR_TYPE_NOMINAL || result->argument_count != 0
            || result->definition >= ir->definition_count) continue;
        const BoneIrDefinition *made = &ir->definitions[result->definition];
        if (made->intrinsic != BONE_INTRINSIC_NONE
            || (made->kind != BONE_IR_DEFINITION_RECORD && made->kind != BONE_IR_DEFINITION_ENUM
                && made->kind != BONE_IR_DEFINITION_DISTINCT
                && made->kind != BONE_IR_DEFINITION_REFINED)) continue;
        bool callable_directly = true;
        for (size_t parameter = 0; parameter < callable->parameters.count; ++parameter) {
            if (ir->locals[ir->roots[callable->parameters.offset + parameter]].access
                == BONE_ACCESS_EXCLUSIVE) callable_directly = false;
        }
        if (!callable_directly) continue;
        (*factories)[(*factory_count)++] = (Factory){
            .result = result->definition, .callable = definition->callable,
        };
    }
    return true;
}

BoneBehavior *bone_behavior_open(const BoneValidatedIr *old_program,
    const BoneValidatedIr *new_program, uint64_t seed) {
    if (old_program == NULL || new_program == NULL) return NULL;
    BoneBehavior *behavior = calloc(1, sizeof(*behavior));
    if (behavior == NULL) return NULL;
    behavior->seed = seed;
    behavior->old_program = old_program;
    behavior->new_program = new_program;
    for (size_t side = 0; side < 2; ++side) {
        size_t definitions = (side == 0 ? old_program : new_program)->ir.definition_count;
        behavior->definitions[side] = malloc((definitions == 0 ? 1 : definitions)
            * sizeof(*behavior->definitions[side]));
        if (behavior->definitions[side] == NULL) {
            bone_behavior_close(behavior);
            return NULL;
        }
        for (size_t index = 0; index < definitions; ++index) {
            behavior->definitions[side][index] = BONE_BEHAVIOR_UNMAPPED;
        }
    }
    /* The old program's literals first: the pools are filled in this order. */
    collect_literals(behavior, &old_program->ir);
    collect_literals(behavior, &new_program->ir);
    if (!collect_factories(&old_program->ir, &behavior->factories[0],
            &behavior->factory_counts[0])
        || !collect_factories(&new_program->ir, &behavior->factories[1],
            &behavior->factory_counts[1])) {
        bone_behavior_close(behavior);
        return NULL;
    }
    behavior->budget = (BoneInterpreterRequest){
        .limits = {
            .steps = 100000,
            .call_depth = 128,
            .value_nodes = 100000,
            .text_bytes = 1024 * 1024,
            .host_calls = 1,
        },
        .stack_bytes = BONE_BEHAVIOR_STACK_BYTES,
    };
    return behavior;
}

uint64_t bone_behavior_seed(const BoneBehavior *behavior) {
    return behavior->seed;
}

void bone_behavior_close(BoneBehavior *behavior) {
    if (behavior == NULL) return;
    free(behavior->definitions[0]);
    free(behavior->definitions[1]);
    free(behavior->factories[0]);
    free(behavior->factories[1]);
    for (size_t side = 0; side < 2; ++side) {
        const BoneIr *ir = side == 0 ? &behavior->old_program->ir : &behavior->new_program->ir;
        for (size_t callable = 0; behavior->calls[side] != NULL
            && callable < ir->callable_count; ++callable) {
            Calls *calls = &behavior->calls[side][callable];
            for (size_t call = 0; call < calls->count; ++call) {
                free_values(calls->calls[call].arguments, calls->calls[call].count);
                free(calls->calls[call].arguments);
            }
        }
        free(behavior->calls[side]);
        free(behavior->witnesses[side]);
    }
    free(behavior);
}
