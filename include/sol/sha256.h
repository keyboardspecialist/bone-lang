#ifndef SOL_SHA256_H
#define SOL_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SOL_SHA256_DIGEST_SIZE 32

/* Incremental SHA-256 (FIPS 180-4). */
typedef struct {
    uint32_t state[8];
    uint64_t length;
    unsigned char block[64];
    size_t used;
} SolSha256;

void sol_sha256_init(SolSha256 *hash);
void sol_sha256_update(SolSha256 *hash, const void *bytes, size_t length);
void sol_sha256_final(SolSha256 *hash, unsigned char digest[SOL_SHA256_DIGEST_SIZE]);

/* Hashes one byte sequence in a single call. */
void sol_sha256(const void *bytes, size_t length, unsigned char digest[SOL_SHA256_DIGEST_SIZE]);

#endif
