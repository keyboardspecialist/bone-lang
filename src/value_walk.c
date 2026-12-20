/*
 * The stack the interpreter's walks over values keep (interpreter_internal.h).
 * In a file of its own so compilers do not inline it into each walk, where the
 * item size is not known and GCC reports the copies as out of bounds.
 */
#include "interpreter_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

bool bone_value_walk_push(BoneValueWalk *walk, const void *item) {
    if (walk->count == walk->capacity) {
        size_t capacity = walk->capacity == 0 ? 64 : walk->capacity * 2;
        if (capacity < walk->capacity || capacity > SIZE_MAX / walk->size) return false;
        unsigned char *items = realloc(walk->items, capacity * walk->size);
        if (items == NULL) return false;
        walk->items = items;
        walk->capacity = capacity;
    }
    memcpy(walk->items + walk->count++ * walk->size, item, walk->size);
    return true;
}

bool bone_value_walk_pop(BoneValueWalk *walk, void *item) {
    if (walk->count == 0) return false;
    memcpy(item, walk->items + --walk->count * walk->size, walk->size);
    return true;
}

void bone_value_walk_free(BoneValueWalk *walk) {
    free(walk->items);
    walk->items = NULL;
    walk->count = 0;
    walk->capacity = 0;
}
