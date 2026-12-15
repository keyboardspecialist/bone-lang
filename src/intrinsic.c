#include "bone/intrinsic.h"

#include <string.h>

static const struct {
    const char *name;
    BoneIntrinsic intrinsic;
} intrinsics[] = {
    {"list", BONE_INTRINSIC_LIST},
    {"map", BONE_INTRINSIC_MAP},
    {"bytes", BONE_INTRINSIC_BYTES},
    {"text.length", BONE_INTRINSIC_TEXT_LENGTH},
    {"int.to_text", BONE_INTRINSIC_INT_TO_TEXT},
    {"text.to_int", BONE_INTRINSIC_TEXT_TO_INT},
    {"text.byte_length", BONE_INTRINSIC_TEXT_BYTE_LENGTH},
    {"text.is_boundary", BONE_INTRINSIC_TEXT_IS_BOUNDARY},
    {"text.slice", BONE_INTRINSIC_TEXT_SLICE},
    {"text.find_from", BONE_INTRINSIC_TEXT_FIND_FROM},
    {"text.matches_at", BONE_INTRINSIC_TEXT_MATCHES_AT},
    {"text.to_bytes", BONE_INTRINSIC_TEXT_TO_BYTES},
    {"bytes.length", BONE_INTRINSIC_BYTES_LENGTH},
    {"bytes.slice", BONE_INTRINSIC_BYTES_SLICE},
    {"bytes.find_from", BONE_INTRINSIC_BYTES_FIND_FROM},
    {"bytes.to_text", BONE_INTRINSIC_BYTES_TO_TEXT},
    {"list.length", BONE_INTRINSIC_LIST_LENGTH},
    {"map.length", BONE_INTRINSIC_MAP_LENGTH},
    {"map.get", BONE_INTRINSIC_MAP_GET},
    {"map.remove", BONE_INTRINSIC_MAP_REMOVE},
};

BoneIntrinsic bone_intrinsic_named(const char *name, size_t length) {
    for (size_t index = 0; index < sizeof(intrinsics) / sizeof(intrinsics[0]); ++index) {
        if (strlen(intrinsics[index].name) == length
            && memcmp(intrinsics[index].name, name, length) == 0) {
            return intrinsics[index].intrinsic;
        }
    }
    return BONE_INTRINSIC_NONE;
}
