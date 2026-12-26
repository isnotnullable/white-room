/* SPDX-License-Identifier: MIT */
/* Writing GIF89a. Sources: the GIF89a specification (CompuServe, 1990) for the
 * container and its LZW; Heckbert, "Color image quantization for frame buffer
 * display" (1982) for median cut; Floyd and Steinberg (1976) for dithering. */
#include "formats.h"

#include <stdlib.h>
#include <string.h>

typedef struct bin {
    uint32_t n;
    uint32_t sum[3];
    uint16_t key;
} bin; /* one of 32^3 colour cells */
typedef struct box {
    int from, to;
    uint64_t n;
    int axis, spread;
} box;

static int g_axis; /* the core runs on one thread */
static int by_axis(const void *a, const void *b) {
    const int s = 10 - 5 * g_axis;
    return ((((const bin *)a)->key >> s) & 31) - ((((const bin *)b)->key >> s) & 31);
}

static void measure(const bin *b, box *x) {
    int lo[3] = { 31, 31, 31 }, hi[3] = { 0, 0, 0 };
    x->n = 0;
    for (int i = x->from; i < x->to; i++) {
        x->n += b[i].n;
        for (int c = 0; c < 3; c++) {
            const int v = b[i].key >> (10 - 5 * c) & 31;
            if (v < lo[c]) lo[c] = v;
            if (v > hi[c]) hi[c] = v;
        }
    }
    x->axis = 0;
    x->spread = 0;
    for (int c = 0; c < 3; c++)
        if (hi[c] - lo[c] > x->spread) {
            x->spread = hi[c] - lo[c];
            x->axis = c;
        }
}

/* Fills pal with at most `max` colours and returns how many. */
static int median_cut(const uint8_t *px, size_t n, uint8_t pal[256][3], int max) {
    bin *b = (bin *)calloc(32768, sizeof *b);
    if (!b) return 0;
    for (size_t i = 0; i < n; i++, px += 4) {
        if (px[3] < 128) continue;
        bin *t = &b[px[0] >> 3 << 10 | px[1] >> 3 << 5 | px[2] >> 3];
        if (t->sum[0] > 0xFFFFFF00u || t->sum[1] > 0xFFFFFF00u || t->sum[2] > 0xFFFFFF00u) continue;
        t->n++;
        for (int c = 0; c < 3; c++) t->sum[c] += px[c];
    }
    int used = 0;
    for (int i = 0; i < 32768; i++)
        if (b[i].n) {
            b[used] = b[i];
            b[used++].key = (uint16_t)i;
        }
    box q[256];
    int count = 1;
    q[0].from = 0;
    q[0].to = used;
    measure(b, &q[0]);
    while (count < max) {
        int pick = -1;
        double best = 0;
        for (int i = 0; i < count; i++) {
            const double s = (double)q[i].n * q[i].spread;
            if (s > best) {
                best = s;
                pick = i;
            }
        }
        if (pick < 0) break; /* every box holds one cell */
        box *x = &q[pick];
        g_axis = x->axis;
        qsort(b + x->from, (size_t)(x->to - x->from), sizeof *b, by_axis);
        uint64_t half = 0;
        int cut = x->from;
        while (cut < x->to - 1 && half < x->n / 2) half += b[cut++].n;
        if (cut == x->from) cut++;
        q[count].from = cut;
        q[count].to = x->to;
        x->to = cut;
        measure(b, x);
        measure(b, &q[count++]);
    }
    for (int i = 0; i < count; i++) {
        uint64_t s[3] = { 0, 0, 0 }, m = 0;
        for (int k = q[i].from; k < q[i].to; k++) {
            m += b[k].n;
            for (int c = 0; c < 3; c++) s[c] += b[k].sum[c];
        }
        for (int c = 0; c < 3; c++) pal[i][c] = (uint8_t)(m ? (s[c] + m / 2) / m : 0);
    }
    free(b);
    return count;
}

/* Indices for an image that has few enough colours. Returns how many, 0 when
 * there are too many. */
static int exact_colours(const uint8_t *px, size_t n, uint8_t pal[256][3], int max, uint8_t *idx, uint8_t clear) {
    int32_t slot[1024]; /* open addressing: colour index or -1 */
    memset(slot, -1, sizeof slot);
    int count = 0;
    for (size_t i = 0; i < n; i++, px += 4) {
        if (px[3] < 128) {
            idx[i] = clear;
            continue;
        }
        const uint32_t v = (uint32_t)px[0] << 16 | (uint32_t)px[1] << 8 | px[2];
        uint32_t k = (v * 2654435761u) >> 22;
        while (slot[k] >= 0 && memcmp(pal[slot[k]], px, 3) != 0) k = (k + 1) & 1023;
        if (slot[k] < 0) {
            if (count == max) return 0;
            memcpy(pal[count], px, 3);
            slot[k] = count++;
        }
        idx[i] = (uint8_t)slot[k];
    }
    return count ? count : 1;
}

static bool dither(const uint8_t *px, int w, int h, uint8_t pal[256][3], int count, uint8_t *idx, uint8_t clear) {
    int16_t *closest = (int16_t *)malloc(32768 * sizeof *closest); /* closest palette entry per cell */
    int *err = (int *)calloc((size_t)(w + 2) * 6, sizeof *err);
    if (!closest || !err) {
        free(closest);
        free(err);
        return false;
    }
    memset(closest, -1, 32768 * sizeof *closest);
    int *now = err, *next = err + (size_t)(w + 2) * 3;
    for (int y = 0; y < h; y++) {
        memset(next, 0, (size_t)(w + 2) * 3 * sizeof *next);
        for (int x = 0; x < w; x++, px += 4) {
            const size_t at = (size_t)y * (size_t)w + (size_t)x;
            if (px[3] < 128) {
                idx[at] = clear;
                continue;
            }
            int v[3];
            for (int c = 0; c < 3; c++) {
                v[c] = px[c] + now[(x + 1) * 3 + c] / 16;
                v[c] = v[c] < 0 ? 0 : v[c] > 255 ? 255 : v[c];
            }
            const int cell = v[0] >> 3 << 10 | v[1] >> 3 << 5 | v[2] >> 3;
            if (closest[cell] < 0) {
                int best = INT32_MAX;
                for (int i = 0; i < count; i++) {
                    int d = 0;
                    for (int c = 0; c < 3; c++) {
                        const int k = (v[c] & ~7) + 4 - pal[i][c];
                        d += k * k * (c == 1 ? 4 : c == 0 ? 2 : 1);
                    }
                    if (d < best) {
                        best = d;
                        closest[cell] = (int16_t)i;
                    }
                }
            }
            idx[at] = (uint8_t)closest[cell];
            for (int c = 0; c < 3; c++) {
                const int d = v[c] - pal[closest[cell]][c];
                now[(x + 2) * 3 + c] += d * 7;
                next[x * 3 + c] += d * 3;
                next[(x + 1) * 3 + c] += d * 5;
                next[(x + 2) * 3 + c] += d;
            }
        }
        int *t = now;
        now = next;
        next = t;
    }
    free(closest);
    free(err);
    return true;
}

typedef struct bits {
    ie_buf *out;
    uint32_t acc;
    int n;
    uint8_t block[256];
} bits;
static void put(bits *b, unsigned code, int size) {
    b->acc |= (uint32_t)code << b->n;
    for (b->n += size; b->n >= 8; b->n -= 8, b->acc >>= 8) {
        b->block[++b->block[0]] = (uint8_t)b->acc;
        if (b->block[0] == 255) {
            ie_buf_append(b->out, b->block, 256);
            b->block[0] = 0;
        }
    }
}

static bool lzw(const uint8_t *idx, size_t n, int depth, ie_buf *out) {
    enum { HASH = 1 << 14 };
    typedef struct ent {
        int32_t key;
        int32_t code;
    } ent;
    ent *tab = (ent *)malloc(HASH * sizeof *tab);
    if (!tab) return false;
    bits b;
    memset(&b, 0, sizeof b);
    b.out = out;
    const unsigned reset = 1u << depth;
    unsigned next = reset + 2, prefix = idx[0];
    int size = depth + 1;
    memset(tab, -1, HASH * sizeof *tab);
    put(&b, reset, size);
    for (size_t i = 1; i < n; i++) {
        const int32_t key = (int32_t)(prefix << 8 | idx[i]);
        uint32_t k = ((uint32_t)key * 2654435761u) >> 18;
        while (tab[k].key >= 0 && tab[k].key != key) k = (k + 1) & (HASH - 1);
        if (tab[k].key == key) {
            prefix = (unsigned)tab[k].code;
            continue;
        }
        put(&b, prefix, size);
        prefix = idx[i];
        if (next < 4096) {
            tab[k].key = key;
            tab[k].code = (int32_t)next;
            if (next == 1u << size) size++;
            next++;
        } else {
            put(&b, reset, size);
            memset(tab, -1, HASH * sizeof *tab);
            next = reset + 2;
            size = depth + 1;
        }
    }
    put(&b, prefix, size);
    if (next == 1u << size && size < 12) size++; /* the reader has added an entry by now */
    put(&b, reset + 1, size);
    if (b.n) put(&b, 0, 8 - b.n);
    if (b.block[0]) ie_buf_append(out, b.block, (size_t)b.block[0] + 1);
    free(tab);
    return true;
}

bool gif_encode(const uint8_t *px, int w, int h, ie_buf *out, bool *exact) {
    const size_t n = (size_t)w * (size_t)h;
    bool holes = false;
    *exact = true;
    for (size_t i = 0; i < n; i++) {
        const uint8_t a = px[i * 4 + 3];
        if (a == 255) continue;
        if (a < 128) holes = true;
        if (a) *exact = false;
    }
    uint8_t pal[256][3];
    memset(pal, 0, sizeof pal);
    uint8_t *idx = (uint8_t *)malloc(n);
    if (!idx) return false;
    const int max = holes ? 255 : 256;
    int count = exact_colours(px, n, pal, max, idx, 255);
    if (!count) {
        *exact = false;
        count = median_cut(px, n, pal, max);
        if (!count || !dither(px, w, h, pal, count, idx, 255)) {
            free(idx);
            return false;
        }
    }
    const int clear = count; /* right after the colours */
    if (holes)
        for (size_t i = 0; i < n; i++)
            if (px[i * 4 + 3] < 128) idx[i] = (uint8_t)clear;
    int depth = 1;
    while (1 << depth < count + (holes ? 1 : 0)) depth++;
    const uint8_t head[13] = { 'G',
                               'I',
                               'F',
                               '8',
                               '9',
                               'a',
                               (uint8_t)w,
                               (uint8_t)(w >> 8),
                               (uint8_t)h,
                               (uint8_t)(h >> 8),
                               (uint8_t)(0xF0 | (depth - 1)),
                               0,
                               0 };
    ie_buf_append(out, head, sizeof head);
    ie_buf_append(out, pal, (size_t)3 << depth);
    if (holes) {
        const uint8_t gce[8] = { 0x21, 0xF9, 4, 1, 0, 0, (uint8_t)clear, 0 };
        ie_buf_append(out, gce, sizeof gce);
    }
    const int lzw_depth = depth < 2 ? 2 : depth;
    const uint8_t image[11] = {
        0x2C, 0, 0, 0, 0, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 0, (uint8_t)lzw_depth
    };
    ie_buf_append(out, image, sizeof image);
    const bool ok = lzw(idx, n, lzw_depth, out);
    ie_buf_append(out, "\0;", 2);
    free(idx);
    return ok && !out->failed;
}
