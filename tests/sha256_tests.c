#include "bone/sha256.h"

#include <stdio.h>
#include <string.h>

static int check(const char *label, const void *bytes, size_t length, const char *expected) {
    unsigned char digest[BONE_SHA256_DIGEST_SIZE];
    char hex[BONE_SHA256_DIGEST_SIZE * 2 + 1];
    bone_sha256(bytes, length, digest);
    for (size_t index = 0; index < BONE_SHA256_DIGEST_SIZE; ++index) {
        snprintf(hex + index * 2, 3, "%02x", digest[index]);
    }
    if (strcmp(hex, expected) == 0) return 0;
    fprintf(stderr, "%s: got %s, expected %s\n", label, hex, expected);
    return 1;
}

int main(void) {
    int failures = 0;
    failures += check("empty", "", 0,
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    failures += check("abc", "abc", 3,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    failures += check("448 bits", two_blocks, strlen(two_blocks),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    static char million[1000000];
    memset(million, 'a', sizeof(million));
    failures += check("million a", million, sizeof(million),
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    /* Incremental updates across block boundaries match the one-shot digest. */
    BoneSha256 hash;
    unsigned char incremental[BONE_SHA256_DIGEST_SIZE];
    unsigned char whole[BONE_SHA256_DIGEST_SIZE];
    bone_sha256_init(&hash);
    for (size_t offset = 0; offset < 1000; offset += 7) {
        size_t length = offset + 7 <= 1000 ? 7 : 1000 - offset;
        bone_sha256_update(&hash, million + offset, length);
    }
    bone_sha256_final(&hash, incremental);
    bone_sha256(million, 1000, whole);
    if (memcmp(incremental, whole, sizeof(whole)) != 0) {
        fputs("incremental digest differs\n", stderr);
        ++failures;
    }
    return failures == 0 ? 0 : 1;
}
