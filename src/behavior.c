#include "sol/behavior.h"

#include "interpreter_internal.h"
#include "validated_ir_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Inputs both versions are run on, and how many may be generated to get them. */
#define SOL_BEHAVIOR_INPUTS 200
#define SOL_BEHAVIOR_ATTEMPTS 800
/* Inputs the old version may fail to finish on before the function is left. */
#define SOL_BEHAVIOR_UNFINISHED 40
/* Values one input may be built from before the rest are the smallest. */
#define SOL_BEHAVIOR_INPUT_NODES 60
#define SOL_BEHAVIOR_TYPE_DEPTH 24
#define SOL_BEHAVIOR_TYPE_ARGUMENTS 8
#define SOL_BEHAVIOR_REFINEMENT_TRIES 20
#define SOL_BEHAVIOR_POOL 96
#define SOL_BEHAVIOR_LOCAL_POOL 32
/* Functions whose literals count as a function's own: it and what it calls. */
#define SOL_BEHAVIOR_CALLEES 12
/* Values of one input that later values of it may repeat. */
#define SOL_BEHAVIOR_SEEN 256
/* How deep a value may be built by calling functions of the program. */
#define SOL_BEHAVIOR_FACTORY_DEPTH 2
/* Bytes of an input or an outcome shown in a result. */
#define SOL_BEHAVIOR_SHOWN 240
#define SOL_BEHAVIOR_STACK_BYTES ((size_t)4 * 1024 * 1024)

/* How many calls of one function are kept from the tests, how many values of
   one type, and how many steps one test may take. */
#define SOL_BEHAVIOR_TEST_CALLS 40
#define SOL_BEHAVIOR_WITNESSES 24
#define SOL_BEHAVIOR_TEST_STEPS 2000000
/* Room to remember every input tried for one function; more than the
   attempts there can be. */
#define SOL_BEHAVIOR_TRIED 2048
#define SOL_BEHAVIOR_UNMAPPED (SIZE_MAX - 1)

struct SolBehavior {
    const SolValidatedIr *old_program;
    const SolValidatedIr *new_program;
    /* Literals of both programs. Texts are borrowed from them. */
    int64_t integers[SOL_BEHAVIOR_POOL];
    size_t integer_count;
    const char *texts[SOL_BEHAVIOR_POOL];
    size_t text_count;
    /* For each definition of the old program the one with the same identity
       in the new program, SOL_IR_NONE, or SOL_BEHAVIOR_UNMAPPED; and the same
       for each definition of the new program. */
    SolIrDefinitionId *definitions[2];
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
    SolInterpreterRequest budget;
};

/* The arguments of one call. */
typedef struct {
    SolInterpreterValue *arguments;
    size_t count;
} Call;

typedef struct Calls {
    Call calls[SOL_BEHAVIOR_TEST_CALLS];
    size_t count;
} Calls;

/* Values of one type, borrowed from the calls. */
typedef struct Witnesses {
    const SolInterpreterValue *values[SOL_BEHAVIOR_WITNESSES];
    size_t count;
} Witnesses;

typedef struct Factory {
    SolIrDefinitionId result;
    SolIrCallableId callable;
    /* It turned out not to be callable with generated arguments. */
    bool unusable;
} Factory;

typedef struct {
    int64_t integers[SOL_BEHAVIOR_LOCAL_POOL];
    size_t integer_count;
    const char *texts[SOL_BEHAVIOR_LOCAL_POOL];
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

static void text_append_value(Text *text, const SolIr *ir, const SolInterpreterValue *value) {
    size_t capacity = 256;
    for (;;) {
        char *buffer = malloc(capacity);
        if (buffer == NULL) {
            text->failed = true;
            return;
        }
        size_t length = sol_interpreter_value_render(ir, value, buffer, capacity);
        if (length < capacity || capacity > SIZE_MAX / 2) {
            text_append(text, buffer, length);
            free(buffer);
            return;
        }
        free(buffer);
        capacity *= 2;
    }
}

/* An owned copy of text, cut to what a result shows. */
static char *text_shown(const Text *text) {
    size_t length = text->length;
    bool cut = length > SOL_BEHAVIOR_SHOWN;
    if (cut) {
        length = SOL_BEHAVIOR_SHOWN;
        /* Do not end inside a UTF-8 sequence. */
        while (length != 0 && ((unsigned char)text->bytes[length] & 0xC0) == 0x80) --length;
    }
    char *copy = malloc(length + 4);
    if (copy == NULL) return NULL;
    if (length != 0) memcpy(copy, text->bytes, length);
    memcpy(copy + length, cut ? "..." : "", cut ? 4 : 1);
    return copy;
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

/* The arguments the type parameters of one definition stand for. */
typedef struct TypeScope {
    const struct TypeScope *parent;
    size_t offset;
    size_t count;
    SolIrTypeId arguments[SOL_BEHAVIOR_TYPE_ARGUMENTS];
} TypeScope;

typedef struct {
    SolBehavior *behavior;
    const SolValidatedIr *program;
    const SolIr *ir;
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
    const SolInterpreterValue *seen[SOL_BEHAVIOR_SEEN];
    size_t seen_count;
    size_t factory_depth;
    /* Why no value of a parameter's type can be generated. */
    const char *unsupported;
    /* No value satisfying a refined type's predicate was found this time. */
    bool rejected;
    bool exhausted;
} Generator;

static SolIrTypeId resolve_type(const SolIr *ir, SolIrTypeId type, const TypeScope *scope) {
    for (size_t hops = 0; hops < 64 && type < ir->type_count; ++hops) {
        if (ir->types[type].kind != SOL_IR_TYPE_PARAMETER) return type;
        size_t parameter = ir->types[type].definition;
        const TypeScope *found = scope;
        while (found != NULL && (parameter < found->offset
            || parameter - found->offset >= found->count)) found = found->parent;
        if (found == NULL) return SOL_IR_NONE;
        type = found->arguments[parameter - found->offset];
    }
    return SOL_IR_NONE;
}

static bool generate(Generator *generator, SolIrTypeId type, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value);

/* One of the values of this input built so far that has the kind, and for a
   record, an enum or a distinct value the definition; NULL when there is none. */
static const SolInterpreterValue *seen_value(Generator *generator,
    SolInterpreterValueKind kind, SolIrDefinitionId definition) {
    const SolInterpreterValue *matches[SOL_BEHAVIOR_SEEN];
    size_t count = 0;
    for (size_t index = 0; index < generator->seen_count; ++index) {
        const SolInterpreterValue *value = generator->seen[index];
        if (value->kind != kind) continue;
        if (kind == SOL_INTERPRETER_VALUE_DISTINCT
            ? value->as.distinct.definition != definition
            : (kind == SOL_INTERPRETER_VALUE_RECORD || kind == SOL_INTERPRETER_VALUE_ENUM)
                && value->as.aggregate.definition != definition) continue;
        matches[count++] = value;
    }
    return count == 0 ? NULL : matches[random_below(&generator->random, count)];
}

/* Notes a finished value and the values it is built from. */
static void see_value(Generator *generator, const SolInterpreterValue *value, size_t depth) {
    if (depth > 64) return;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                see_value(generator, &value->as.aggregate.fields[index], depth + 1);
            }
            break;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            see_value(generator, value->as.distinct.value, depth + 1);
            break;
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == SOL_INTERPRETER_VALUE_MAP
                ? 2 * value->as.collection->count : value->as.collection->count;
            for (size_t index = 0; index < items; ++index) {
                see_value(generator, &value->as.collection->items[index], depth + 1);
            }
            return;
        }
        case SOL_INTERPRETER_VALUE_INT64:
        case SOL_INTERPRETER_VALUE_TEXT:
            break;
        default:
            return;
    }
    if (value->kind != SOL_INTERPRETER_VALUE_TUPLE
        && generator->seen_count < SOL_BEHAVIOR_SEEN) {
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

static int64_t generate_integer(Generator *generator, bool smallest) {
    if (smallest) return 0;
    const SolBehavior *behavior = generator->behavior;
    const Literals *local = generator->local;
    Random *random = &generator->random;
    if (local->integer_count != 0 && random_below(random, 100) < 40) {
        return near_integer(random,
            local->integers[random_below(random, local->integer_count)]);
    }
    if (random_below(random, 100) < 25) {
        const SolInterpreterValue *seen = seen_value(generator,
            SOL_INTERPRETER_VALUE_INT64, SOL_IR_NONE);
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

static bool generate_text(Generator *generator, bool smallest, SolInterpreterValue *value) {
    const SolBehavior *behavior = generator->behavior;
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
        const SolInterpreterValue *seen = seen_value(generator, SOL_INTERPRETER_VALUE_TEXT,
            SOL_IR_NONE);
        if (seen != NULL) {
            if (sol_interpreter_value_text(value, seen->as.text.bytes,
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
            (long long)generate_integer(generator, false));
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
    if (sol_interpreter_value_text(value, bytes, length)) return true;
    generator->exhausted = true;
    return false;
}

static size_t generate_length(Generator *generator, bool smallest) {
    if (smallest) return 0;
    uint64_t choice = random_below(&generator->random, 100);
    if (choice < 15) return 0;
    if (choice < 35) return 1;
    if (choice < 60) return 2;
    if (choice < 80) return 3;
    return 4 + (size_t)random_below(&generator->random, 3);
}

static void free_values(SolInterpreterValue *values, size_t count) {
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_free(&values[index]);
}

/*
 * Has a function of the program that returns the type build the value, from
 * generated arguments: what a program builds is more often well formed than
 * what is put together field by field. False when no value came of it; the
 * caller then builds one itself.
 */
static bool generate_by_call(Generator *generator, SolIrDefinitionId definition,
    size_t depth, SolInterpreterValue *value) {
    SolBehavior *behavior = generator->behavior;
    if (generator->factory_depth >= SOL_BEHAVIOR_FACTORY_DEPTH) return false;
    Factory *candidates[16];
    size_t count = 0;
    for (size_t index = 0; index < generator->factory_count && count < 16; ++index) {
        Factory *factory = &generator->factories[index];
        if (factory->result == definition && !factory->unusable) candidates[count++] = factory;
    }
    if (count == 0) return false;
    Factory *factory = candidates[random_below(&generator->random, count)];
    const SolIr *ir = generator->ir;
    const SolIrCallable *callable = &ir->callables[factory->callable];
    size_t parameters = callable->parameters.count;
    SolInterpreterValue *arguments = calloc(parameters == 0 ? 1 : parameters,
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
        SolInterpreterRequest request = behavior->budget;
        request.callable = factory->callable;
        request.definition = SOL_IR_NONE;
        request.arguments = arguments;
        request.argument_count = parameters;
        SolInterpreterResult result;
        if (sol_validated_ir_interpret_function(generator->program, &request, &result)) {
            *value = result.value;
            sol_interpreter_value_init(&result.value);
            made = true;
        }
        sol_interpreter_result_free(&result);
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

static bool generate_fields(Generator *generator, const SolIrTypeId *types,
    const SolIrField *fields, size_t count, const TypeScope *scope, size_t depth,
    SolInterpreterValue *aggregate) {
    aggregate->as.aggregate.fields = NULL;
    aggregate->as.aggregate.field_count = count;
    if (count == 0) return true;
    SolInterpreterValue *values = calloc(count, sizeof(*values));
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

static bool generate_collection(Generator *generator, SolIrTypeId key, SolIrTypeId element,
    const TypeScope *scope, size_t depth, bool smallest, SolInterpreterValue *value) {
    bool map = key != SOL_IR_NONE;
    size_t length = generate_length(generator, smallest);
    SolInterpreterCollection *collection = calloc(1, sizeof(*collection));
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
    value->kind = map ? SOL_INTERPRETER_VALUE_MAP : SOL_INTERPRETER_VALUE_LIST;
    value->as.collection = collection;
    for (size_t index = 0; index < length; ++index) {
        SolInterpreterValue *slot = &collection->items[map ? 2 * collection->count
            : collection->count];
        /* An item is counted only once it is whole; one that is not is freed
           here, since freeing the collection frees the counted items. */
        size_t seen = generator->seen_count;
        bool built = generate(generator, map ? key : element, scope, depth + 1, slot);
        bool repeated = false;
        for (size_t earlier = 0; map && built && !repeated && earlier < collection->count;
            ++earlier) {
            bool supported = true;
            repeated = sol_interpreter_values_equal(&collection->items[2 * earlier], slot,
                &supported);
            if (!supported) {
                generator->unsupported = "takes a map whose keys cannot be compared";
                built = false;
            }
        }
        if (map && built && !repeated) {
            built = generate(generator, element, scope, depth + 1, slot + 1);
            if (!built) sol_interpreter_value_free(slot + 1);
        }
        if (!built || repeated) {
            sol_interpreter_value_free(slot);
            generator->seen_count = seen;
        }
        if (!built) return false;
        if (!repeated) ++collection->count;
    }
    return true;
}

static bool generate_nominal(Generator *generator, SolIrTypeId type_id,
    const TypeScope *scope, size_t depth, bool smallest, SolInterpreterValue *value) {
    const SolIr *ir = generator->ir;
    const SolIrType *type = &ir->types[type_id];
    if (type->definition >= ir->definition_count) return false;
    const SolIrDefinition *definition = &ir->definitions[type->definition];
    if (definition->kind == SOL_IR_DEFINITION_CAPABILITY) {
        generator->unsupported = "takes a capability";
        return false;
    }
    if (definition->generic_parameters.count != type->argument_count
        || type->argument_count > SOL_BEHAVIOR_TYPE_ARGUMENTS) {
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
    SolIrTypeId key = SOL_IR_NONE;
    SolIrTypeId element = SOL_IR_NONE;
    if (sol_ir_type_list_element(ir, type_id, &element)) {
        return generate_collection(generator, SOL_IR_NONE, element, scope, depth, smallest,
            value);
    }
    if (sol_ir_type_map_entry(ir, type_id, &key, &element)) {
        return generate_collection(generator, key, element, scope, depth, smallest, value);
    }
    if (definition->intrinsic != SOL_INTRINSIC_NONE) {
        generator->unsupported = "takes a built-in type that cannot be generated";
        return false;
    }
    SolInterpreterValueKind kind = definition->kind == SOL_IR_DEFINITION_RECORD
        ? SOL_INTERPRETER_VALUE_RECORD : definition->kind == SOL_IR_DEFINITION_ENUM
        ? SOL_INTERPRETER_VALUE_ENUM : SOL_INTERPRETER_VALUE_DISTINCT;
    if (!smallest && type->argument_count == 0
        && (definition->kind == SOL_IR_DEFINITION_RECORD
            || definition->kind == SOL_IR_DEFINITION_ENUM
            || definition->kind == SOL_IR_DEFINITION_DISTINCT
            || definition->kind == SOL_IR_DEFINITION_REFINED)) {
        /* A value the program's tests built: for a type with an invariant
           often the only kind that is well formed. */
        const Witnesses *known = generator->witnesses == NULL ? NULL
            : &generator->witnesses[type->definition];
        if (known != NULL && known->count != 0
            && random_below(&generator->random, 100) < 35) {
            if (sol_interpreter_value_clone(value,
                known->values[random_below(&generator->random, known->count)])) return true;
            generator->exhausted = true;
            return false;
        }
        if (random_below(&generator->random, 100) < 30) {
            const SolInterpreterValue *seen = seen_value(generator, kind, type->definition);
            if (seen != NULL) {
                if (sol_interpreter_value_clone(value, seen)) return true;
                generator->exhausted = true;
                return false;
            }
        }
        if (random_below(&generator->random, 100) < 30
            && generate_by_call(generator, type->definition, depth, value)) return true;
        if (generator->exhausted) return false;
    }
    switch (definition->kind) {
        case SOL_IR_DEFINITION_RECORD:
            value->kind = SOL_INTERPRETER_VALUE_RECORD;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = SOL_IR_NONE;
            return generate_fields(generator, NULL, ir->fields + definition->fields.offset,
                definition->fields.count, &inner, depth, value);
        case SOL_IR_DEFINITION_ENUM: {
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
            const SolIrVariant *variant = &ir->variants[definition->variants.offset + chosen];
            value->kind = SOL_INTERPRETER_VALUE_ENUM;
            value->as.aggregate.definition = type->definition;
            value->as.aggregate.variant = definition->variants.offset + chosen;
            return generate_fields(generator, NULL, ir->fields + variant->fields.offset,
                variant->fields.count, &inner, depth, value);
        }
        case SOL_IR_DEFINITION_DISTINCT:
        case SOL_IR_DEFINITION_REFINED: {
            bool refined = definition->kind == SOL_IR_DEFINITION_REFINED;
            if (refined && type->argument_count != 0) {
                generator->unsupported = "takes a refined type with type parameters";
                return false;
            }
            SolInterpreterValue *inside = malloc(sizeof(*inside));
            if (inside == NULL) {
                generator->exhausted = true;
                return false;
            }
            bool found = false;
            size_t seen = generator->seen_count;
            for (size_t tries = 0; !found && tries < SOL_BEHAVIOR_REFINEMENT_TRIES; ++tries) {
                generator->seen_count = seen;
                sol_interpreter_value_init(inside);
                if (!generate(generator, definition->representation, &inner, depth + 1,
                    inside)) {
                    sol_interpreter_value_free(inside);
                    free(inside);
                    return false;
                }
                found = !refined;
                if (refined) {
                    SolInterpreterResult check;
                    found = sol_validated_ir_refinement_holds(generator->program,
                        type->definition, inside, &generator->behavior->budget, &check);
                    sol_interpreter_result_free(&check);
                }
                if (!found) sol_interpreter_value_free(inside);
            }
            if (!found) {
                free(inside);
                generator->seen_count = seen;
                const Witnesses *known = generator->witnesses == NULL ? NULL
                    : &generator->witnesses[type->definition];
                if (known != NULL && known->count != 0) {
                    if (sol_interpreter_value_clone(value,
                        known->values[random_below(&generator->random, known->count)])) {
                        return true;
                    }
                    generator->exhausted = true;
                    return false;
                }
                generator->rejected = true;
                return false;
            }
            value->kind = SOL_INTERPRETER_VALUE_DISTINCT;
            value->as.distinct.definition = type->definition;
            value->as.distinct.value = inside;
            return true;
        }
        default:
            generator->unsupported = "takes a type that cannot be generated";
            return false;
    }
}

static bool generate_plain(Generator *generator, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value);

/* Builds a value of the type in *value, which is initialized. On failure the
   caller frees what was built. */
static bool generate(Generator *generator, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value) {
    size_t seen = generator->seen_count;
    if (!generate_plain(generator, type_id, scope, depth, value)) return false;
    /* What the value is built from was noted as it was built, except in a
       value that a function returned or that repeats an earlier one. */
    if (value->kind == SOL_INTERPRETER_VALUE_LIST || value->kind == SOL_INTERPRETER_VALUE_MAP
        || value->kind == SOL_INTERPRETER_VALUE_TUPLE) return true;
    if (generator->seen_count == seen) see_value(generator, value, 0);
    else if (generator->seen_count < SOL_BEHAVIOR_SEEN) {
        generator->seen[generator->seen_count++] = value;
    }
    return true;
}

static bool generate_plain(Generator *generator, SolIrTypeId type_id, const TypeScope *scope,
    size_t depth, SolInterpreterValue *value) {
    const SolIr *ir = generator->ir;
    type_id = resolve_type(ir, type_id, scope);
    if (type_id == SOL_IR_NONE || depth > SOL_BEHAVIOR_TYPE_DEPTH) {
        generator->unsupported = type_id == SOL_IR_NONE
            ? "takes a type that cannot be generated"
            : "takes a type nested too deeply to generate";
        return false;
    }
    bool smallest = generator->nodes >= SOL_BEHAVIOR_INPUT_NODES;
    ++generator->nodes;
    const SolIrType *type = &ir->types[type_id];
    switch (type->kind) {
        case SOL_IR_TYPE_INT64:
            return sol_interpreter_value_int64(value, generate_integer(generator, smallest));
        case SOL_IR_TYPE_BOOL:
            return sol_interpreter_value_bool(value,
                !smallest && random_below(&generator->random, 2) == 1);
        case SOL_IR_TYPE_TEXT:
            return generate_text(generator, smallest, value);
        case SOL_IR_TYPE_UNIT:
            return sol_interpreter_value_unit(value);
        case SOL_IR_TYPE_TUPLE:
            value->kind = SOL_INTERPRETER_VALUE_TUPLE;
            value->as.aggregate.definition = SOL_IR_NONE;
            value->as.aggregate.variant = SOL_IR_NONE;
            return generate_fields(generator, ir->type_ids + type->argument_offset, NULL,
                type->argument_count, scope, depth, value);
        case SOL_IR_TYPE_NOMINAL:
            return generate_nominal(generator, type_id, scope, depth, smallest, value);
        case SOL_IR_TYPE_FUNCTION:
            generator->unsupported = "takes a function";
            return false;
        default:
            generator->unsupported = "takes a type that cannot be generated";
            return false;
    }
}

/* ---- Old values in the new program ----------------------------------------- */

static bool same_identity(SolSemanticId left, SolSemanticId right) {
    return left.high == right.high && left.low == right.low;
}

/* The definition of the other program that has the identity and the name of
   this one: of the new program for one of the old, or, with to_old, of the
   old program for one of the new. */
static SolIrDefinitionId new_definition(SolBehavior *behavior, bool to_old,
    SolIrDefinitionId old_id) {
    const SolIr *old_ir = to_old ? &behavior->new_program->ir : &behavior->old_program->ir;
    const SolIr *new_ir = to_old ? &behavior->old_program->ir : &behavior->new_program->ir;
    SolIrDefinitionId *known = behavior->definitions[to_old ? 1 : 0];
    if (old_id >= old_ir->definition_count) return SOL_IR_NONE;
    if (known[old_id] != SOL_BEHAVIOR_UNMAPPED) return known[old_id];
    const SolIrDefinition *old_definition = &old_ir->definitions[old_id];
    SolIrDefinitionId found = SOL_IR_NONE;
    for (size_t index = 0; found == SOL_IR_NONE && index < new_ir->definition_count; ++index) {
        const SolIrDefinition *candidate = &new_ir->definitions[index];
        if (same_identity(candidate->semantic_id, old_definition->semantic_id)
            && candidate->name != NULL && old_definition->name != NULL
            && strcmp(candidate->name, old_definition->name) == 0) found = index;
    }
    known[old_id] = found;
    return found;
}

typedef struct {
    SolBehavior *behavior;
    /* The value is one of the new program and is wanted in the old one. In
       what follows "old" is then the new program and "new" the old one. */
    bool to_old;
    /* The refined type of the new program a value no longer satisfies. */
    const char *invalid;
    /* The value has no counterpart: a type it is built from changed shape. */
    bool changed;
    bool exhausted;
} Translation;

static bool translate(Translation *translation, const SolInterpreterValue *source,
    SolInterpreterValue *target);

static bool translate_fields(Translation *translation, const SolInterpreterValue *source,
    SolInterpreterValue *target) {
    size_t count = source->as.aggregate.field_count;
    target->as.aggregate.field_count = count;
    target->as.aggregate.fields = NULL;
    if (count == 0) return true;
    target->as.aggregate.fields = calloc(count, sizeof(*target->as.aggregate.fields));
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

static bool same_fields(const SolIr *old_ir, SolIrSlice old_fields, const SolIr *new_ir,
    SolIrSlice new_fields) {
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
static bool translate(Translation *translation, const SolInterpreterValue *source,
    SolInterpreterValue *target) {
    SolBehavior *behavior = translation->behavior;
    const SolValidatedIr *new_program = translation->to_old ? behavior->old_program
        : behavior->new_program;
    const SolIr *old_ir = translation->to_old ? &behavior->new_program->ir
        : &behavior->old_program->ir;
    const SolIr *new_ir = &new_program->ir;
    switch (source->kind) {
        case SOL_INTERPRETER_VALUE_INT64:
        case SOL_INTERPRETER_VALUE_BOOL:
        case SOL_INTERPRETER_VALUE_UNIT:
            *target = *source;
            return true;
        case SOL_INTERPRETER_VALUE_TEXT:
            if (sol_interpreter_value_text(target, source->as.text.bytes,
                source->as.text.length)) return true;
            translation->exhausted = true;
            return false;
        case SOL_INTERPRETER_VALUE_TUPLE:
            target->kind = SOL_INTERPRETER_VALUE_TUPLE;
            target->as.aggregate.definition = SOL_IR_NONE;
            target->as.aggregate.variant = SOL_IR_NONE;
            return translate_fields(translation, source, target);
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM: {
            SolIrDefinitionId old_id = source->as.aggregate.definition;
            SolIrDefinitionId new_id = new_definition(behavior, translation->to_old, old_id);
            translation->changed = true;
            if (new_id == SOL_IR_NONE) return false;
            const SolIrDefinition *was = &old_ir->definitions[old_id];
            const SolIrDefinition *now = &new_ir->definitions[new_id];
            if (was->kind != now->kind) return false;
            SolIrVariantId variant = SOL_IR_NONE;
            if (source->kind == SOL_INTERPRETER_VALUE_RECORD) {
                if (!same_fields(old_ir, was->fields, new_ir, now->fields)) return false;
            } else {
                if (source->as.aggregate.variant >= old_ir->variant_count) return false;
                const SolIrVariant *old_variant
                    = &old_ir->variants[source->as.aggregate.variant];
                for (size_t index = 0; index < now->variants.count; ++index) {
                    const SolIrVariant *candidate
                        = &new_ir->variants[now->variants.offset + index];
                    if (strcmp(candidate->name, old_variant->name) != 0) continue;
                    if (candidate->fields.count == old_variant->fields.count) {
                        variant = now->variants.offset + index;
                    }
                    break;
                }
                if (variant == SOL_IR_NONE) return false;
            }
            translation->changed = false;
            target->kind = source->kind;
            target->as.aggregate.definition = new_id;
            target->as.aggregate.variant = variant;
            return translate_fields(translation, source, target);
        }
        case SOL_INTERPRETER_VALUE_DISTINCT: {
            SolIrDefinitionId new_id = new_definition(behavior, translation->to_old,
                source->as.distinct.definition);
            if (new_id == SOL_IR_NONE
                || (new_ir->definitions[new_id].kind != SOL_IR_DEFINITION_DISTINCT
                    && new_ir->definitions[new_id].kind != SOL_IR_DEFINITION_REFINED)) {
                translation->changed = true;
                return false;
            }
            SolInterpreterValue *inside = malloc(sizeof(*inside));
            if (inside == NULL) {
                translation->exhausted = true;
                return false;
            }
            sol_interpreter_value_init(inside);
            target->kind = SOL_INTERPRETER_VALUE_DISTINCT;
            target->as.distinct.definition = new_id;
            target->as.distinct.value = inside;
            if (!translate(translation, source->as.distinct.value, inside)) return false;
            if (new_ir->definitions[new_id].kind == SOL_IR_DEFINITION_REFINED) {
                SolInterpreterResult check;
                bool holds = sol_validated_ir_refinement_holds(new_program, new_id,
                    inside, &behavior->budget, &check);
                bool violated = check.diagnostic.code == SOL_INTERPRETER_REFINEMENT_VIOLATION;
                sol_interpreter_result_free(&check);
                if (!holds && !violated) translation->changed = true;
                if (!holds) translation->invalid = new_ir->definitions[new_id].name;
                if (!holds) return false;
            }
            return true;
        }
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            const SolInterpreterCollection *from = source->as.collection;
            size_t items = source->kind == SOL_INTERPRETER_VALUE_MAP
                ? 2 * from->count : from->count;
            SolInterpreterCollection *collection = calloc(1, sizeof(*collection));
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
static void add_literals(const SolIr *ir, SolSpan span, int64_t *integers,
    size_t *integer_count, const char **texts, size_t *text_count, size_t capacity) {
    for (size_t index = 0; index < ir->expression_count; ++index) {
        const SolIrExpression *expression = &ir->expressions[index];
        if (expression->span.start < span.start || expression->span.end > span.end) continue;
        if (expression->kind == SOL_IR_EXPR_INTEGER) {
            bool known = false;
            for (size_t other = 0; !known && other < *integer_count; ++other) {
                known = integers[other] == expression->as.integer;
            }
            if (!known && *integer_count < capacity) {
                integers[(*integer_count)++] = expression->as.integer;
            }
        } else if (expression->kind == SOL_IR_EXPR_STRING && expression->as.string != NULL) {
            bool known = false;
            for (size_t other = 0; !known && other < *text_count; ++other) {
                known = strcmp(texts[other], expression->as.string) == 0;
            }
            if (!known && *text_count < capacity) {
                texts[(*text_count)++] = expression->as.string;
            }
        }
    }
}

/* The literals of a function and of the functions of the program it calls,
   directly or through a few others: the values its behavior turns on. */
static void collect_local_literals(Literals *local, const SolIr *ir,
    SolIrDefinitionId function) {
    SolIrDefinitionId reached[SOL_BEHAVIOR_CALLEES];
    size_t count = 0;
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    reached[count++] = function;
    for (size_t next = 0; next < count; ++next) {
        SolSpan span = ir->definitions[reached[next]].span;
        add_literals(ir, span, local->integers, &local->integer_count, local->texts,
            &local->text_count, SOL_BEHAVIOR_LOCAL_POOL);
        for (size_t index = 0; index < ir->expression_count
            && count < SOL_BEHAVIOR_CALLEES; ++index) {
            const SolIrExpression *expression = &ir->expressions[index];
            if (expression->kind != SOL_IR_EXPR_CALL
                || expression->as.call.kind != SOL_IR_CALL_FUNCTION
                || expression->span.start < span.start || expression->span.end > span.end
                || expression->as.call.callable >= ir->callable_count) continue;
            SolIrDefinitionId callee = ir->callables[expression->as.call.callable].owner;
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
    Text text;
} Outcome;

typedef struct {
    const SolValidatedIr *program;
    SolIrCallableId callable;
    SolIrTypeId type_arguments[SOL_BEHAVIOR_TYPE_ARGUMENTS];
    size_t type_argument_count;
} Function;

/* Names the function a contract was broken in, when it is not the one that
   was called: " (in take)". */
static void text_append_place(Text *text, const SolIr *ir, SolSpan span,
    SolIrCallableId called) {
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    for (size_t index = 0; index < own; ++index) {
        const SolIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != SOL_IR_DEFINITION_FUNCTION || definition->name == NULL
            || span.start < definition->span.start || span.end > definition->span.end) continue;
        if (index == ir->callables[called].owner) return;
        text_append_string(text, " (in ");
        text_append_string(text, definition->name);
        text_append_string(text, ")");
        return;
    }
}

static void run(SolBehavior *behavior, const Function *function,
    const SolInterpreterValue *arguments, SolInterpreterValue *writebacks, Outcome *outcome) {
    const SolIr *ir = &function->program->ir;
    const SolIrCallable *callable = &ir->callables[function->callable];
    size_t count = callable->parameters.count;
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_init(&writebacks[index]);
    SolInterpreterRequest request = behavior->budget;
    request.callable = function->callable;
    request.definition = SOL_IR_NONE;
    request.arguments = arguments;
    request.argument_count = count;
    request.argument_writebacks = writebacks;
    request.type_arguments = function->type_arguments;
    request.type_argument_count = function->type_argument_count;
    SolInterpreterResult result;
    bool returned = sol_validated_ir_interpret_function(function->program, &request, &result);
    Text *text = &outcome->text;
    outcome->kind = OUTCOME_OBSERVED;
    outcome->returned = returned;
    if (returned) {
        text_append_string(text, "returned ");
        text_append_value(text, ir, &result.value);
        for (size_t index = 0; index < count; ++index) {
            if (writebacks[index].kind == SOL_INTERPRETER_VALUE_INVALID) continue;
            text_append_string(text, "; ");
            text_append_string(text, ir->locals[ir->roots[callable->parameters.offset
                + index]].name);
            text_append_string(text, " = ");
            text_append_value(text, ir, &writebacks[index]);
        }
    } else {
        switch (result.diagnostic.code) {
            case SOL_INTERPRETER_UNHANDLED_FAILURE:
                text_append_string(text, "failed with ");
                text_append_value(text, ir, &result.value);
                break;
            case SOL_INTERPRETER_STEP_LIMIT:
            case SOL_INTERPRETER_CALL_DEPTH_LIMIT:
            case SOL_INTERPRETER_VALUE_LIMIT:
            case SOL_INTERPRETER_TEXT_LIMIT:
            case SOL_INTERPRETER_HOST_CALL_LIMIT:
                outcome->kind = OUTCOME_UNFINISHED;
                text_append_string(text, "did not finish: ");
                text_append_string(text, result.diagnostic.message);
                break;
            case SOL_INTERPRETER_OK:
            case SOL_INTERPRETER_INVALID_REQUEST:
            case SOL_INTERPRETER_INVALID_IR:
            case SOL_INTERPRETER_TYPE_INVARIANT:
            case SOL_INTERPRETER_INTERNAL_INVARIANT:
            case SOL_INTERPRETER_UNBOUND_OPERATION:
            case SOL_INTERPRETER_HOST_ERROR:
                outcome->kind = OUTCOME_INVALID;
                break;
            case SOL_INTERPRETER_REQUIRE_VIOLATION:
                if (result.diagnostic.call_depth == 1) {
                    outcome->kind = OUTCOME_REFUSED;
                    text_append_string(text, "refused: its requires does not hold");
                    break;
                }
                /* fall through */
            case SOL_INTERPRETER_REQUIRE_FALLBACK_RETURNED:
            case SOL_INTERPRETER_ENSURE_VIOLATION:
            case SOL_INTERPRETER_FAILS_VIOLATION:
            case SOL_INTERPRETER_REFINEMENT_VIOLATION:
            case SOL_INTERPRETER_LOOP_INVARIANT_VIOLATION:
            case SOL_INTERPRETER_LOOP_MEASURE_VIOLATION:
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
    for (size_t index = 0; index < count; ++index) sol_interpreter_value_free(&writebacks[index]);
    sol_interpreter_result_free(&result);
}

static SolIrDefinitionId function_with_identity(const SolIr *ir, SolSemanticId identity) {
    for (size_t index = 0; index < ir->definition_count; ++index) {
        if (ir->definitions[index].kind == SOL_IR_DEFINITION_FUNCTION
            && same_identity(ir->definitions[index].semantic_id, identity)) return index;
    }
    return SOL_IR_NONE;
}

/* Fills in the callable and, for a function with type parameters, Int64 for
   each of them. Returns why the function cannot be called, or NULL. */
static const char *function_prepare(Function *function, const SolValidatedIr *program,
    SolIrDefinitionId definition) {
    const SolIr *ir = &program->ir;
    function->program = program;
    function->callable = ir->definitions[definition].callable;
    if (function->callable >= ir->callable_count) return "has no body";
    const SolIrCallable *callable = &ir->callables[function->callable];
    if (callable->kind != SOL_IR_CALLABLE_FUNCTION || callable->body == SOL_IR_NONE) {
        return "has no body";
    }
    if (callable->effect_parameters.count != 0) return "takes an effect parameter";
    if (callable->generic_parameters.count > SOL_BEHAVIOR_TYPE_ARGUMENTS) {
        return "takes too many type parameters";
    }
    SolIrTypeId integer = SOL_IR_NONE;
    for (size_t index = 0; integer == SOL_IR_NONE && index < ir->type_count; ++index) {
        if (ir->types[index].kind == SOL_IR_TYPE_INT64) integer = index;
    }
    function->type_argument_count = callable->generic_parameters.count;
    for (size_t index = 0; index < callable->generic_parameters.count; ++index) {
        if (ir->generic_parameters[callable->generic_parameters.offset + index].trait_bound
            != SOL_IR_NONE) return "takes a type parameter with a trait bound";
        if (integer == SOL_IR_NONE) return "takes a type parameter";
        function->type_arguments[index] = integer;
    }
    return NULL;
}

/* ---- What the tests show ---------------------------------------------------- */

typedef struct {
    const SolIr *ir;
    Calls *calls;
    bool failed;
} Harvest;

/* Whether a value can be given to a function again: it holds no capability
   and no function. */
static bool plain_value(const SolInterpreterValue *value, size_t depth) {
    if (depth > 64) return false;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_INT64:
        case SOL_INTERPRETER_VALUE_BOOL:
        case SOL_INTERPRETER_VALUE_TEXT:
        case SOL_INTERPRETER_VALUE_UNIT:
            return true;
        case SOL_INTERPRETER_VALUE_TUPLE:
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                if (!plain_value(&value->as.aggregate.fields[index], depth + 1)) return false;
            }
            return true;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            return plain_value(value->as.distinct.value, depth + 1);
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == SOL_INTERPRETER_VALUE_MAP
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
static void observe_call(void *context, SolIrCallableId callable,
    const SolInterpreterValue *arguments, size_t count) {
    Harvest *harvest = context;
    if (harvest->failed || count == 0 || callable >= harvest->ir->callable_count) return;
    Calls *calls = &harvest->calls[callable];
    if (calls->count >= SOL_BEHAVIOR_TEST_CALLS) return;
    for (size_t index = 0; index < count; ++index) {
        if (!plain_value(&arguments[index], 0)) return;
    }
    for (size_t earlier = 0; earlier < calls->count; ++earlier) {
        bool same = true;
        for (size_t index = 0; same && index < count; ++index) {
            bool supported = true;
            same = sol_interpreter_values_equal(&calls->calls[earlier].arguments[index],
                &arguments[index], &supported) && supported;
        }
        if (same) return;
    }
    SolInterpreterValue *kept = calloc(count, sizeof(*kept));
    if (kept == NULL) {
        harvest->failed = true;
        return;
    }
    for (size_t index = 0; index < count; ++index) {
        if (!sol_interpreter_value_clone(&kept[index], &arguments[index])) {
            free_values(kept, count);
            free(kept);
            harvest->failed = true;
            return;
        }
    }
    calls->calls[calls->count++] = (Call){.arguments = kept, .count = count};
}

/* Notes a value and the values it is built from under their types. */
static void note_witnesses(Witnesses *witnesses, const SolIr *ir,
    const SolInterpreterValue *value, size_t depth) {
    if (depth > 64) return;
    SolIrDefinitionId definition = SOL_IR_NONE;
    switch (value->kind) {
        case SOL_INTERPRETER_VALUE_RECORD:
        case SOL_INTERPRETER_VALUE_ENUM:
            definition = value->as.aggregate.definition;
            /* fall through */
        case SOL_INTERPRETER_VALUE_TUPLE:
            for (size_t index = 0; index < value->as.aggregate.field_count; ++index) {
                note_witnesses(witnesses, ir, &value->as.aggregate.fields[index], depth + 1);
            }
            break;
        case SOL_INTERPRETER_VALUE_DISTINCT:
            definition = value->as.distinct.definition;
            note_witnesses(witnesses, ir, value->as.distinct.value, depth + 1);
            break;
        case SOL_INTERPRETER_VALUE_LIST:
        case SOL_INTERPRETER_VALUE_MAP: {
            size_t items = value->kind == SOL_INTERPRETER_VALUE_MAP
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
    if (known->count >= SOL_BEHAVIOR_WITNESSES) return;
    for (size_t index = 0; index < known->count; ++index) {
        bool supported = true;
        if (sol_interpreter_values_equal(known->values[index], value, &supported)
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
static bool harvest_tests(SolBehavior *behavior) {
    if (behavior->harvested) return true;
    behavior->harvested = true;
    for (size_t side = 0; side < 2; ++side) {
        const SolValidatedIr *program = side == 0 ? behavior->old_program
            : behavior->new_program;
        const SolIr *ir = &program->ir;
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
            const SolIrDefinition *definition = &ir->definitions[index];
            if (definition->kind != SOL_IR_DEFINITION_TEST
                || definition->callable >= ir->callable_count) continue;
            SolInterpreterRequest request = behavior->budget;
            request.limits.steps = SOL_BEHAVIOR_TEST_STEPS;
            request.limits.value_nodes = SOL_BEHAVIOR_TEST_STEPS;
            request.callable = definition->callable;
            request.definition = SOL_IR_NONE;
            request.test_entry = true;
            request.observe_call = observe_call;
            request.observe_context = &harvest;
            SolInterpreterResult result;
            (void)sol_validated_ir_interpret_function(program, &request, &result);
            sol_interpreter_result_free(&result);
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
static bool take_call(const Call *call, SolInterpreterValue *arguments) {
    for (size_t index = 0; index < call->count; ++index) {
        if (!sol_interpreter_value_clone(&arguments[index], &call->arguments[index])) {
            return false;
        }
    }
    return true;
}

/* The inputs a function was given already, by a hash of how they print. */
typedef struct {
    uint64_t slots[SOL_BEHAVIOR_TRIED];
} Tried;

/* Whether the input was given before; it counts as given from now on. */
static bool tried_before(Tried *tried, const Text *input) {
    uint64_t hash = UINT64_C(0xCBF29CE484222325);
    for (size_t index = 0; index < input->length; ++index) {
        hash = (hash ^ (unsigned char)input->bytes[index]) * UINT64_C(0x100000001B3);
    }
    if (hash == 0) hash = 1;
    for (size_t probe = 0; probe < SOL_BEHAVIOR_TRIED; ++probe) {
        uint64_t *slot = &tried->slots[(hash + probe) % SOL_BEHAVIOR_TRIED];
        if (*slot == hash) return true;
        if (*slot == 0) {
            *slot = hash;
            return false;
        }
    }
    return false;
}

static void not_compared(SolBehaviorResult *result, const char *reason) {
    result->verdict = SOL_BEHAVIOR_NOT_COMPARED;
    snprintf(result->reason, sizeof(result->reason), "%s", reason);
}

bool sol_behavior_compare(SolBehavior *behavior, SolSemanticId old_function,
    SolSemanticId new_function, SolBehaviorResult *result) {
    memset(result, 0, sizeof(*result));
    const SolIr *old_ir = &behavior->old_program->ir;
    const SolIr *new_ir = &behavior->new_program->ir;
    SolIrDefinitionId old_definition = function_with_identity(old_ir, old_function);
    SolIrDefinitionId new_definition_id = function_with_identity(new_ir, new_function);
    if (old_definition == SOL_IR_NONE || new_definition_id == SOL_IR_NONE) {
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
    const SolIrCallable *callable = &old_ir->callables[was.callable];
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
    SolInterpreterValue *values = calloc(4 * (count == 0 ? 1 : count), sizeof(*values));
    Tried *tried = calloc(1, sizeof(*tried));
    if (values == NULL || tried == NULL) {
        free(values);
        free(tried);
        return false;
    }
    SolInterpreterValue *arguments = values;
    SolInterpreterValue *translated = values + count;
    SolInterpreterValue *old_writebacks = values + 2 * count;
    SolInterpreterValue *new_writebacks = values + 3 * count;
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
        .random = {old_function.high ^ (old_function.low * UINT64_C(0x9E3779B97F4A7C15))},
    };
    size_t from_tests = count == 0 ? 0 : tested->count;
    size_t wanted = count == 0 ? 1 : SOL_BEHAVIOR_INPUTS;
    size_t attempts = count == 0 ? 1 : from_tests + SOL_BEHAVIOR_ATTEMPTS;
    size_t refused = 0;
    size_t unfinished = 0;
    size_t shortest = SIZE_MAX;
    size_t fewest_abnormal = SIZE_MAX;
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
        if (tested_call) {
            if (!take_call(&tested->calls[attempt], arguments)) generator.exhausted = true;
            generated = !generator.exhausted;
        }
        for (size_t index = 0; !tested_call && generated && index < count; ++index) {
            generated = generate(&generator, old_ir->locals[old_ir->roots[
                callable->parameters.offset + index]].type, &scope, 0, &arguments[index]);
        }
        Translation translation = {.behavior = behavior};
        Outcome old_outcome = {0};
        Outcome new_outcome = {0};
        Text input = {0};
        bool carried = true;
        if (!generated) {
            if (generator.exhausted) complete = false;
            else if (generator.rejected) ++refused;
            else stopped = generator.unsupported != NULL ? generator.unsupported
                : "takes a type that cannot be generated";
            goto next;
        }
        for (size_t index = 0; index < count; ++index) {
            if (index != 0) text_append_string(&input, ", ");
            text_append_string(&input, old_ir->locals[old_ir->roots[
                callable->parameters.offset + index]].name);
            text_append_string(&input, " = ");
            text_append_value(&input, old_ir, &arguments[index]);
        }
        if (input.failed) {
            complete = false;
            goto next;
        }
        /* An input is tried once: what is counted is distinct inputs. */
        if (count != 0 && tried_before(tried, &input)) goto next;
        run(behavior, &was, arguments, old_writebacks, &old_outcome);
        if (old_outcome.kind == OUTCOME_REFUSED) ++refused;
        if (old_outcome.kind == OUTCOME_UNFINISHED) {
            /* A function that keeps running out of budget is not worth the
               time of every attempt. */
            if (!tested_call && ++unfinished >= SOL_BEHAVIOR_UNFINISHED) attempts = attempt;
        }
        if (old_outcome.kind == OUTCOME_INVALID && !tested_call) stopped = "could not be run";
        if (old_outcome.kind != OUTCOME_OBSERVED) goto next;
        for (size_t index = 0; carried && index < count; ++index) {
            carried = translate(&translation, &arguments[index], &translated[index]);
        }
        if (carried) {
            run(behavior, &now, translated, new_writebacks, &new_outcome);
            if (new_outcome.kind == OUTCOME_INVALID) translation.changed = true;
        } else if (translation.invalid != NULL && !translation.changed) {
            text_append_string(&new_outcome.text, "refused: the input is not a valid ");
            text_append_string(&new_outcome.text, translation.invalid);
        }
        if (translation.exhausted) complete = false;
        else if (translation.changed) stopped = "the types of its parameters changed";
        if (!complete || stopped != NULL) goto next;
        if (input.failed || old_outcome.text.failed || new_outcome.text.failed
            || old_outcome.text.bytes == NULL || new_outcome.text.bytes == NULL) {
            complete = false;
            goto next;
        }
        ++result->inputs;
        if (tested_call) ++result->from_tests;
        if (old_outcome.returned) ++result->returned;
        if (strcmp(old_outcome.text.bytes, new_outcome.text.bytes) != 0) {
            ++result->differing;
            if (new_outcome.broke_contract) ++result->breaking;
            else if (new_outcome.kind == OUTCOME_REFUSED || !carried) ++result->refused;
            else if (new_outcome.defect) ++result->stopped;
            /* The example shown is one where both versions returned, when
               there is one, and among those the shortest input. */
            size_t abnormal = (old_outcome.returned ? 0u : 1u) + (new_outcome.returned ? 0u : 1u);
            if (abnormal < fewest_abnormal
                || (abnormal == fewest_abnormal && input.length < shortest)) {
                fewest_abnormal = abnormal;
                shortest = input.length;
                sol_behavior_result_free(result);
                result->input = count == 0 ? NULL : text_shown(&input);
                result->was = text_shown(&old_outcome.text);
                result->now = text_shown(&new_outcome.text);
                if ((count != 0 && result->input == NULL) || result->was == NULL
                    || result->now == NULL) complete = false;
            }
        }
    next:
        free(input.bytes);
        free(old_outcome.text.bytes);
        free(new_outcome.text.bytes);
        free_values(arguments, count);
        free_values(translated, count);
    }
    free(values);
    free(tried);
    if (!complete) {
        sol_behavior_result_free(result);
        return false;
    }
    if (stopped != NULL) {
        sol_behavior_result_free(result);
        memset(result, 0, sizeof(*result));
        not_compared(result, stopped);
    } else if (result->inputs == 0) {
        not_compared(result, refused != 0 ? "no generated input satisfied its requires"
            : unfinished != 0 ? "it did not finish on any generated input"
            : "no input could be generated");
    } else {
        result->verdict = result->differing != 0 ? SOL_BEHAVIOR_DIFFERS : SOL_BEHAVIOR_SAME;
    }
    return true;
}

static void not_checked(SolBehaviorCheck *check, const char *reason) {
    check->verdict = SOL_BEHAVIOR_NOT_CHECKED;
    snprintf(check->reason, sizeof(check->reason), "%s", reason);
}

bool sol_behavior_check(SolBehavior *behavior, const SolSemanticId *old_identity,
    SolSemanticId function_identity, SolBehaviorCheck *check) {
    memset(check, 0, sizeof(*check));
    const SolIr *ir = &behavior->new_program->ir;
    SolIrDefinitionId definition = function_with_identity(ir, function_identity);
    if (definition == SOL_IR_NONE) {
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
        const SolIrObligation *obligation = &ir->obligations[index];
        if (obligation->kind == SOL_CONTRACT_ENSURES
            && obligation->owner_kind == SOL_CONTRACT_OWNER_ITEM
            && obligation->owner == definition) check->has_ensures = true;
    }
    const SolIrCallable *callable = &ir->callables[function.callable];
    size_t count = callable->parameters.count;
    check->takes_arguments = count != 0;
    /* The old version, when there is one that takes the same parameters: an
       input the new version stops on is given to it too, to tell what the
       change brought from what was there before. */
    Function was;
    if (old_identity != NULL) {
        const SolIr *old_ir = &behavior->old_program->ir;
        SolIrDefinitionId old_definition = function_with_identity(old_ir, *old_identity);
        check->compared = old_definition != SOL_IR_NONE
            && function_prepare(&was, behavior->old_program, old_definition) == NULL
            && old_ir->callables[was.callable].parameters.count == count
            && was.type_argument_count == function.type_argument_count;
    }
    if (!harvest_tests(behavior)) return false;
    /* The calls the tests of the new version make come first, then generated
       inputs. */
    const Calls *tested = &behavior->calls[1][function.callable];
    SolInterpreterValue *values = calloc(3 * (count == 0 ? 1 : count), sizeof(*values));
    Tried *tried = calloc(1, sizeof(*tried));
    if (values == NULL || tried == NULL) {
        free(values);
        free(tried);
        return false;
    }
    SolInterpreterValue *arguments = values;
    SolInterpreterValue *writebacks = values + count;
    SolInterpreterValue *translated = values + 2 * count;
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
        .random = {function_identity.high
            ^ (function_identity.low * UINT64_C(0x9E3779B97F4A7C15))},
    };
    size_t from_tests = count == 0 ? 0 : tested->count;
    size_t wanted = count == 0 ? 1 : SOL_BEHAVIOR_INPUTS;
    size_t attempts = count == 0 ? 1 : from_tests + SOL_BEHAVIOR_ATTEMPTS;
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
        if (tested_call) {
            if (!take_call(&tested->calls[attempt], arguments)) generator.exhausted = true;
            generated = !generator.exhausted;
        }
        for (size_t index = 0; !tested_call && generated && index < count; ++index) {
            generated = generate(&generator, ir->locals[ir->roots[
                callable->parameters.offset + index]].type, &scope, 0, &arguments[index]);
        }
        Outcome outcome = {0};
        Outcome old_outcome = {0};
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
        for (size_t index = 0; index < count; ++index) {
            if (index != 0) text_append_string(&input, ", ");
            text_append_string(&input, ir->locals[ir->roots[
                callable->parameters.offset + index]].name);
            text_append_string(&input, " = ");
            text_append_value(&input, ir, &arguments[index]);
        }
        if (input.failed) {
            complete = false;
            goto next;
        }
        if (count != 0 && tried_before(tried, &input)) goto next;
        run(behavior, &function, arguments, writebacks, &outcome);
        if (outcome.kind == OUTCOME_REFUSED) ++refused;
        if (outcome.kind == OUTCOME_UNFINISHED && !tested_call
            && ++unfinished >= SOL_BEHAVIOR_UNFINISHED) attempts = attempt;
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
            Translation translation = {.behavior = behavior, .to_old = true};
            bool carried = true;
            for (size_t index = 0; carried && index < count; ++index) {
                carried = translate(&translation, &arguments[index], &translated[index]);
            }
            if (translation.exhausted) {
                complete = false;
                goto next;
            }
            if (carried) {
                run(behavior, &was, translated, writebacks, &old_outcome);
                before = old_outcome.text.bytes != NULL && !old_outcome.text.failed
                    && strcmp(old_outcome.text.bytes, outcome.text.bytes) == 0;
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
            sol_behavior_check_free(check);
            check->input = count == 0 ? NULL : text_shown(&input);
            check->outcome = text_shown(&outcome.text);
            if ((count != 0 && check->input == NULL) || check->outcome == NULL) complete = false;
        }
    next:
        free(input.bytes);
        free(outcome.text.bytes);
        free(old_outcome.text.bytes);
        free_values(arguments, count);
        free_values(translated, count);
    }
    free(values);
    free(tried);
    if (!complete) {
        sol_behavior_check_free(check);
        return false;
    }
    if (stopped != NULL) {
        sol_behavior_check_free(check);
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
        check->verdict = check->broken != 0 ? SOL_BEHAVIOR_BROKEN : SOL_BEHAVIOR_HONORED;
    }
    return true;
}

void sol_behavior_check_free(SolBehaviorCheck *check) {
    if (check == NULL) return;
    free(check->input);
    free(check->outcome);
    check->input = NULL;
    check->outcome = NULL;
}

void sol_behavior_result_free(SolBehaviorResult *result) {
    if (result == NULL) return;
    free(result->input);
    free(result->was);
    free(result->now);
    result->input = NULL;
    result->was = NULL;
    result->now = NULL;
}

/* ---- Setting up ------------------------------------------------------------- */

static void collect_literals(SolBehavior *behavior, const SolIr *ir) {
    add_literals(ir, (SolSpan){0, SIZE_MAX}, behavior->integers, &behavior->integer_count,
        behavior->texts, &behavior->text_count, SOL_BEHAVIOR_POOL);
}

/* The functions a value of a type can be had from: those of the program
   itself that take no type parameter and return a record, an enum or a
   distinct type. One that turns out to need a capability or a function is
   dropped when it is first tried. */
static bool collect_factories(const SolIr *ir, Factory **factories, size_t *factory_count) {
    size_t own = ir->definition_count - (ir->prelude_definition_count <= ir->definition_count
        ? ir->prelude_definition_count : ir->definition_count);
    *factories = calloc(own == 0 ? 1 : own, sizeof(**factories));
    if (*factories == NULL) return false;
    for (size_t index = 0; index < own; ++index) {
        const SolIrDefinition *definition = &ir->definitions[index];
        if (definition->kind != SOL_IR_DEFINITION_FUNCTION
            || definition->callable >= ir->callable_count) continue;
        const SolIrCallable *callable = &ir->callables[definition->callable];
        if (callable->kind != SOL_IR_CALLABLE_FUNCTION || callable->body == SOL_IR_NONE
            || callable->generic_parameters.count != 0
            || callable->effect_parameters.count != 0
            || callable->result >= ir->type_count) continue;
        const SolIrType *result = &ir->types[callable->result];
        if (result->kind != SOL_IR_TYPE_NOMINAL || result->argument_count != 0
            || result->definition >= ir->definition_count) continue;
        const SolIrDefinition *made = &ir->definitions[result->definition];
        if (made->intrinsic != SOL_INTRINSIC_NONE
            || (made->kind != SOL_IR_DEFINITION_RECORD && made->kind != SOL_IR_DEFINITION_ENUM
                && made->kind != SOL_IR_DEFINITION_DISTINCT
                && made->kind != SOL_IR_DEFINITION_REFINED)) continue;
        bool callable_directly = true;
        for (size_t parameter = 0; parameter < callable->parameters.count; ++parameter) {
            if (ir->locals[ir->roots[callable->parameters.offset + parameter]].access
                == SOL_ACCESS_EXCLUSIVE) callable_directly = false;
        }
        if (!callable_directly) continue;
        (*factories)[(*factory_count)++] = (Factory){
            .result = result->definition, .callable = definition->callable,
        };
    }
    return true;
}

SolBehavior *sol_behavior_open(const SolValidatedIr *old_program,
    const SolValidatedIr *new_program) {
    if (old_program == NULL || new_program == NULL) return NULL;
    SolBehavior *behavior = calloc(1, sizeof(*behavior));
    if (behavior == NULL) return NULL;
    behavior->old_program = old_program;
    behavior->new_program = new_program;
    for (size_t side = 0; side < 2; ++side) {
        size_t definitions = (side == 0 ? old_program : new_program)->ir.definition_count;
        behavior->definitions[side] = malloc((definitions == 0 ? 1 : definitions)
            * sizeof(*behavior->definitions[side]));
        if (behavior->definitions[side] == NULL) {
            sol_behavior_close(behavior);
            return NULL;
        }
        for (size_t index = 0; index < definitions; ++index) {
            behavior->definitions[side][index] = SOL_BEHAVIOR_UNMAPPED;
        }
    }
    /* The old program's literals first: the pools are filled in this order. */
    collect_literals(behavior, &old_program->ir);
    collect_literals(behavior, &new_program->ir);
    if (!collect_factories(&old_program->ir, &behavior->factories[0],
            &behavior->factory_counts[0])
        || !collect_factories(&new_program->ir, &behavior->factories[1],
            &behavior->factory_counts[1])) {
        sol_behavior_close(behavior);
        return NULL;
    }
    behavior->budget = (SolInterpreterRequest){
        .limits = {
            .steps = 100000,
            .call_depth = 128,
            .value_nodes = 100000,
            .text_bytes = 1024 * 1024,
            .host_calls = 1,
        },
        .stack_bytes = SOL_BEHAVIOR_STACK_BYTES,
    };
    return behavior;
}

void sol_behavior_close(SolBehavior *behavior) {
    if (behavior == NULL) return;
    free(behavior->definitions[0]);
    free(behavior->definitions[1]);
    free(behavior->factories[0]);
    free(behavior->factories[1]);
    for (size_t side = 0; side < 2; ++side) {
        const SolIr *ir = side == 0 ? &behavior->old_program->ir : &behavior->new_program->ir;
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
