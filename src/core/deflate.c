/* SPDX-License-Identifier: MIT */
/* LZ77 with hash chains and the fixed Huffman code, written from RFC 1950 and
 * RFC 1951. */
#include "deflate.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WINDOW    32768
#define HASH_SIZE 32768
#define MAX_MATCH 258

typedef struct bits {
    uint8_t *data;
    size_t len, cap;
    uint64_t acc;
    int n;
    int failed;
} bits;

/* Room for a few symbols; callers check `failed` once per step. */
static void reserve(bits *b) {
    if (b->cap - b->len >= 64) return;
    const size_t cap = b->cap + b->cap / 2 + 65536;
    uint8_t *d = cap <= INT_MAX ? (uint8_t *)realloc(b->data, cap) : NULL;
    if (!d) {
        b->failed = 1;
        return;
    }
    b->data = d;
    b->cap = cap;
}

static void put(bits *b, unsigned v, int n) {
    b->acc |= (uint64_t)v << b->n;
    b->n += n;
    while (b->n >= 8) {
        b->data[b->len++] = (uint8_t)b->acc;
        b->acc >>= 8;
        b->n -= 8;
    }
}

/* Huffman codes go out most significant bit first. */
static unsigned reversed(unsigned v, int n) {
    unsigned r = 0;
    while (n--) {
        r = r << 1 | (v & 1);
        v >>= 1;
    }
    return r;
}

typedef struct code {
    uint16_t bits;
    uint8_t len;
} code;

static uint32_t hash3(const uint8_t *p) {
    const uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return (v * 2654435761u) >> 17;
}

unsigned char *ie_zlib_compress(unsigned char *src, int len, int *out_len, int quality) {
    static const uint16_t LBASE[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t LEXTRA[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t DBASE[30] = { 1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                        33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const uint8_t DEXTRA[30] = { 0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    code lit[288];
    uint8_t lcode[MAX_MATCH + 1];
    for (unsigned i = 0; i < 288; i++) {
        const int n = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        const unsigned v = i < 144 ? 0x30 + i : i < 256 ? 0x190 + i - 144 : i < 280 ? i - 256 : 0xC0 + i - 280;
        lit[i].bits = (uint16_t)reversed(v, n);
        lit[i].len = (uint8_t)n;
    }
    for (int l = 3, c = 0; l <= MAX_MATCH; l++) {
        while (c < 28 && LBASE[c + 1] <= l) c++;
        lcode[l] = (uint8_t)c;
    }

    int32_t *head = (int32_t *)malloc(HASH_SIZE * sizeof *head);
    int32_t *prev = (int32_t *)malloc(WINDOW * sizeof *prev);
    bits b;
    memset(&b, 0, sizeof b);
    reserve(&b);
    if (!head || !prev || b.failed || len < 0) {
        free(head);
        free(prev);
        free(b.data);
        return NULL;
    }
    for (int i = 0; i < HASH_SIZE; i++) head[i] = -1;
    b.data[b.len++] = 0x78;
    b.data[b.len++] = 0x5E;
    put(&b, 1, 1); /* last block */
    put(&b, 1, 2); /* fixed codes */

    int i = 0;
    while (i < len) {
        reserve(&b);
        if (b.failed) break;
        int best = 0, dist = 0;
        const int limit = len - i < MAX_MATCH ? len - i : MAX_MATCH;
        if (limit >= 3) {
            int tries = quality > 4 ? quality : 4;
            for (int32_t c = head[hash3(src + i)]; c >= 0 && i - c <= WINDOW && tries-- > 0;) {
                if (best == 0 || src[c + best] == src[i + best]) {
                    int l = 0;
                    while (l < limit && src[c + l] == src[i + l]) l++;
                    if (l > best) {
                        best = l;
                        dist = i - c;
                        if (l == limit) break;
                    }
                }
                const int32_t next = prev[c & (WINDOW - 1)];
                if (next >= c) break; /* slot was reused */
                c = next;
            }
        }
        int step = 1;
        if (best >= 3) {
            const int lc = lcode[best];
            int dc = 0;
            while (dc < 29 && DBASE[dc + 1] <= dist) dc++;
            put(&b, lit[257 + lc].bits, lit[257 + lc].len);
            put(&b, (unsigned)(best - LBASE[lc]), LEXTRA[lc]);
            put(&b, reversed((unsigned)dc, 5), 5);
            put(&b, (unsigned)(dist - DBASE[dc]), DEXTRA[dc]);
            step = best;
        } else
            put(&b, lit[src[i]].bits, lit[src[i]].len);
        for (; step > 0; step--, i++) {
            if (len - i < 3) continue;
            const uint32_t h = hash3(src + i);
            prev[i & (WINDOW - 1)] = head[h];
            head[h] = i;
        }
    }
    free(head);
    free(prev);
    if (!b.failed) reserve(&b);
    if (b.failed) {
        free(b.data);
        return NULL;
    }
    put(&b, lit[256].bits, lit[256].len);
    if (b.n) put(&b, 0, 8 - b.n);
    uint32_t s1 = 1, s2 = 0;
    for (int k = 0; k < len;) {
        const int end = len - k > 5552 ? k + 5552 : len;
        for (; k < end; k++) {
            s1 += src[k];
            s2 += s1;
        }
        s1 %= 65521;
        s2 %= 65521;
    }
    b.data[b.len++] = (uint8_t)(s2 >> 8);
    b.data[b.len++] = (uint8_t)s2;
    b.data[b.len++] = (uint8_t)(s1 >> 8);
    b.data[b.len++] = (uint8_t)s1;
    *out_len = (int)b.len;
    return b.data;
}
