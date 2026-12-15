#ifndef BONE_SHA256_H
#define BONE_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define BONE_SHA256_DIGEST_SIZE 32

/* Incremental SHA-256 (FIPS 180-4). */
typedef struct {
    uint32_t state[8];
    uint64_t length;
    unsigned char block[64];
    size_t used;
} BoneSha256;

void bone_sha256_init(BoneSha256 *hash);
void bone_sha256_update(BoneSha256 *hash, const void *bytes, size_t length);
void bone_sha256_final(BoneSha256 *hash, unsigned char digest[BONE_SHA256_DIGEST_SIZE]);

/* Hashes one byte sequence in a single call. */
void bone_sha256(const void *bytes, size_t length, unsigned char digest[BONE_SHA256_DIGEST_SIZE]);

#endif
