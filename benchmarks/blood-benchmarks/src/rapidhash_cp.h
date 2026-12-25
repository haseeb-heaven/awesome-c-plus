/* rapidhash V3 (withSeed, compact + fast, little-endian) in C+.
 * Bit-identical to upstream Nicoshev/rapidhash @1ae7842f, the C rival used by
 * anomalyco/blood-benchmarks benches/smhasher3-hash. */
#ifndef RAPIDHASH_CP_H
#define RAPIDHASH_CP_H

#include <stdint.h>
#include <string.h>

static const uint64_t RAPID_SECRET[8] = {
    0x2d358dccaa6c78a5ULL,
    0x8bb84b93962eacc9ULL,
    0x4b33a62ed433d4a3ULL,
    0x4d5a2da51de1aa47ULL,
    0xa0761d6478bd642fULL,
    0xe7037ed1a0b428dbULL,
    0x90ed1765281c388cULL,
    0xaaaaaaaaaaaaaaaaULL,
};

static inline uint64_t rapid_load64(const uint8_t *p) {
    uint64_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint32_t rapid_load32(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint64_t rapid_mul_lo(uint64_t a, uint64_t b) {
    return (uint64_t)((unsigned __int128)a * (unsigned __int128)b);
}

static inline uint64_t rapid_mul_hi(uint64_t a, uint64_t b) {
    return (uint64_t)(((unsigned __int128)a * (unsigned __int128)b) >> 64);
}

static inline uint64_t rapid_mix(uint64_t a, uint64_t b) {
    return rapid_mul_lo(a, b) ^ rapid_mul_hi(a, b);
}

static inline uint64_t rapid_mix_xor(uint64_t a, uint64_t b, uint64_t c) {
    return (rapid_mul_lo(a, b) ^ c) ^ rapid_mul_hi(a, b);
}

static inline uint64_t rapidhash_with_seed(const uint8_t *key, uint64_t len, uint64_t seed_in) {
    uint64_t seed = seed_in ^ rapid_mix(RAPID_SECRET[1], seed_in ^ RAPID_SECRET[2]);
    uint64_t a = 0;
    uint64_t b = 0;
    uint64_t i = len;
    if (len <= 16) {
        if (len >= 4) {
            seed = seed ^ len;
            if (len >= 8) {
                a = rapid_load64(key);
                b = rapid_load64(key + len - 8);
            } else {
                a = (uint64_t)rapid_load32(key);
                b = (uint64_t)rapid_load32(key + len - 4);
            }
        } else if (len > 0) {
            uint8_t b0 = 0, bl = 0, bm = 0;
            memcpy(&b0, key, 1);
            memcpy(&bl, key + len - 1, 1);
            memcpy(&bm, key + (len >> 1), 1);
            a = ((uint64_t)b0 << 45) | (uint64_t)bl;
            b = (uint64_t)bm;
        }
    } else {
        const uint8_t *tail = key;
        uint64_t tail_len = len;
        if (len > 112) {
            uint64_t see1 = seed, see2 = seed, see3 = seed, see4 = seed, see5 = seed, see6 = seed;
            while (tail_len > 112) {
                seed = rapid_mix(rapid_load64(tail) ^ RAPID_SECRET[0], rapid_load64(tail + 8) ^ seed);
                see1 = rapid_mix(rapid_load64(tail + 16) ^ RAPID_SECRET[1], rapid_load64(tail + 24) ^ see1);
                see2 = rapid_mix(rapid_load64(tail + 32) ^ RAPID_SECRET[2], rapid_load64(tail + 40) ^ see2);
                see3 = rapid_mix(rapid_load64(tail + 48) ^ RAPID_SECRET[3], rapid_load64(tail + 56) ^ see3);
                see4 = rapid_mix(rapid_load64(tail + 64) ^ RAPID_SECRET[4], rapid_load64(tail + 72) ^ see4);
                see5 = rapid_mix(rapid_load64(tail + 80) ^ RAPID_SECRET[5], rapid_load64(tail + 88) ^ see5);
                see6 = rapid_mix(rapid_load64(tail + 96) ^ RAPID_SECRET[6], rapid_load64(tail + 104) ^ see6);
                tail += 112;
                tail_len -= 112;
            }
            seed = seed ^ see1;
            see2 = see2 ^ see3;
            see4 = see4 ^ see5;
            seed = seed ^ see6;
            see2 = see2 ^ see4;
            seed = seed ^ see2;
        }
        i = tail_len;
        a = rapid_load64(key + len - 16) ^ i;
        b = rapid_load64(key + len - 8);
        uint64_t bb;
        if (i > 16) {
            uint64_t x0 = rapid_load64(tail) ^ RAPID_SECRET[2];
            uint64_t y0 = rapid_load64(tail + 8) ^ seed;
            if (i > 32) {
                uint64_t y1 = rapid_mix_xor(x0, y0, rapid_load64(tail + 24));
                uint64_t x1 = rapid_load64(tail + 16) ^ RAPID_SECRET[2];
                if (i > 48) {
                    uint64_t y2 = rapid_mix_xor(x1, y1, rapid_load64(tail + 40));
                    uint64_t x2 = rapid_load64(tail + 32) ^ RAPID_SECRET[1];
                    if (i > 64) {
                        uint64_t y3 = rapid_mix_xor(x2, y2, rapid_load64(tail + 56));
                        uint64_t x3 = rapid_load64(tail + 48) ^ RAPID_SECRET[1];
                        if (i > 80) {
                            uint64_t y4 = rapid_mix_xor(x3, y3, rapid_load64(tail + 72));
                            uint64_t x4 = rapid_load64(tail + 64) ^ RAPID_SECRET[2];
                            if (i > 96) {
                                uint64_t y5 = rapid_mix_xor(x4, y4, rapid_load64(tail + 88));
                                uint64_t x5 = rapid_load64(tail + 80) ^ RAPID_SECRET[1];
                                bb = rapid_mix_xor(x5, y5, b);
                            } else {
                                bb = rapid_mix_xor(x4, y4, b);
                            }
                        } else {
                            bb = rapid_mix_xor(x3, y3, b);
                        }
                    } else {
                        bb = rapid_mix_xor(x2, y2, b);
                    }
                } else {
                    bb = rapid_mix_xor(x1, y1, b);
                }
            } else {
                bb = rapid_mix_xor(x0, y0, b);
            }
        } else {
            bb = b ^ seed;
        }
        uint64_t aa = a ^ RAPID_SECRET[1];
        uint64_t lo = rapid_mul_lo(aa, bb);
        uint64_t hi = rapid_mul_hi(aa, bb);
        return rapid_mix(lo ^ RAPID_SECRET[7], hi ^ (RAPID_SECRET[1] ^ i));
    }
    uint64_t aa = a ^ RAPID_SECRET[1];
    uint64_t bb = b ^ seed;
    uint64_t lo = rapid_mul_lo(aa, bb);
    uint64_t hi = rapid_mul_hi(aa, bb);
    return rapid_mix(lo ^ RAPID_SECRET[7], hi ^ RAPID_SECRET[1] ^ i);
}

#endif
