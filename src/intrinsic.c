#include "sol/intrinsic.h"

#include <string.h>

static const struct {
    const char *name;
    SolIntrinsic intrinsic;
} intrinsics[] = {
    {"list", SOL_INTRINSIC_LIST},
    {"map", SOL_INTRINSIC_MAP},
    {"text.length", SOL_INTRINSIC_TEXT_LENGTH},
    {"int.to_text", SOL_INTRINSIC_INT_TO_TEXT},
    {"text.to_int", SOL_INTRINSIC_TEXT_TO_INT},
    {"list.length", SOL_INTRINSIC_LIST_LENGTH},
    {"map.length", SOL_INTRINSIC_MAP_LENGTH},
    {"map.get", SOL_INTRINSIC_MAP_GET},
    {"map.remove", SOL_INTRINSIC_MAP_REMOVE},
};

SolIntrinsic sol_intrinsic_named(const char *name, size_t length) {
    for (size_t index = 0; index < sizeof(intrinsics) / sizeof(intrinsics[0]); ++index) {
        if (strlen(intrinsics[index].name) == length
            && memcmp(intrinsics[index].name, name, length) == 0) {
            return intrinsics[index].intrinsic;
        }
    }
    return SOL_INTRINSIC_NONE;
}
