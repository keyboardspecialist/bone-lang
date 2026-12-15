#include "bone/sha256.h"

#include <string.h>

static const uint32_t bone_sha256_constants[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t bone_sha256_rotate(uint32_t value, unsigned int count) {
    return (value >> count) | (value << (32u - count));
}

static void bone_sha256_block(BoneSha256 *hash, const unsigned char *block) {
    uint32_t words[64];
    for (size_t index = 0; index < 16; ++index) {
        words[index] = (uint32_t)block[index * 4] << 24
            | (uint32_t)block[index * 4 + 1] << 16
            | (uint32_t)block[index * 4 + 2] << 8
            | (uint32_t)block[index * 4 + 3];
    }
    for (size_t index = 16; index < 64; ++index) {
        uint32_t s0 = bone_sha256_rotate(words[index - 15], 7)
            ^ bone_sha256_rotate(words[index - 15], 18) ^ (words[index - 15] >> 3);
        uint32_t s1 = bone_sha256_rotate(words[index - 2], 17)
            ^ bone_sha256_rotate(words[index - 2], 19) ^ (words[index - 2] >> 10);
        words[index] = words[index - 16] + s0 + words[index - 7] + s1;
    }
    uint32_t a = hash->state[0];
    uint32_t b = hash->state[1];
    uint32_t c = hash->state[2];
    uint32_t d = hash->state[3];
    uint32_t e = hash->state[4];
    uint32_t f = hash->state[5];
    uint32_t g = hash->state[6];
    uint32_t h = hash->state[7];
    for (size_t index = 0; index < 64; ++index) {
        uint32_t s1 = bone_sha256_rotate(e, 6) ^ bone_sha256_rotate(e, 11)
            ^ bone_sha256_rotate(e, 25);
        uint32_t choice = (e & f) ^ (~e & g);
        uint32_t first = h + s1 + choice + bone_sha256_constants[index] + words[index];
        uint32_t s0 = bone_sha256_rotate(a, 2) ^ bone_sha256_rotate(a, 13)
            ^ bone_sha256_rotate(a, 22);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t second = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + first;
        d = c;
        c = b;
        b = a;
        a = first + second;
    }
    hash->state[0] += a;
    hash->state[1] += b;
    hash->state[2] += c;
    hash->state[3] += d;
    hash->state[4] += e;
    hash->state[5] += f;
    hash->state[6] += g;
    hash->state[7] += h;
}

void bone_sha256_init(BoneSha256 *hash) {
    static const uint32_t initial[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    memcpy(hash->state, initial, sizeof(initial));
    hash->length = 0;
    hash->used = 0;
}

void bone_sha256_update(BoneSha256 *hash, const void *bytes, size_t length) {
    const unsigned char *cursor = bytes;
    hash->length += (uint64_t)length;
    while (length != 0) {
        size_t take = sizeof(hash->block) - hash->used;
        if (take > length) take = length;
        memcpy(hash->block + hash->used, cursor, take);
        hash->used += take;
        cursor += take;
        length -= take;
        if (hash->used == sizeof(hash->block)) {
            bone_sha256_block(hash, hash->block);
            hash->used = 0;
        }
    }
}

void bone_sha256_final(BoneSha256 *hash, unsigned char digest[BONE_SHA256_DIGEST_SIZE]) {
    uint64_t bits = hash->length * 8u;
    hash->block[hash->used++] = 0x80;
    if (hash->used > 56) {
        memset(hash->block + hash->used, 0, sizeof(hash->block) - hash->used);
        bone_sha256_block(hash, hash->block);
        hash->used = 0;
    }
    memset(hash->block + hash->used, 0, 56 - hash->used);
    for (size_t index = 0; index < 8; ++index) {
        hash->block[56 + index] = (unsigned char)(bits >> (56 - 8 * index));
    }
    bone_sha256_block(hash, hash->block);
    for (size_t index = 0; index < 8; ++index) {
        digest[index * 4] = (unsigned char)(hash->state[index] >> 24);
        digest[index * 4 + 1] = (unsigned char)(hash->state[index] >> 16);
        digest[index * 4 + 2] = (unsigned char)(hash->state[index] >> 8);
        digest[index * 4 + 3] = (unsigned char)hash->state[index];
    }
}

void bone_sha256(const void *bytes, size_t length, unsigned char digest[BONE_SHA256_DIGEST_SIZE]) {
    BoneSha256 hash;
    bone_sha256_init(&hash);
    bone_sha256_update(&hash, bytes, length);
    bone_sha256_final(&hash, digest);
}
