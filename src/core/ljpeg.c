/* SPDX-License-Identifier: MIT */
/* Lossless JPEG, the format of raw data in DNG files. Source: ITU-T T.81,
 * annex H (lossless mode), annex C and F.2.2 (Huffman codes). */
#include "formats.h"

#include <stdlib.h>
#include <string.h>

typedef struct huff {
    bool set;
    uint8_t len[65536];
    uint8_t val[65536];
} huff; /* by the next 16 bits */
typedef struct reader {
    const uint8_t *d;
    size_t n, at;
    uint64_t acc;
    int have;
} reader;

static void refill(reader *r) {
    while (r->have <= 48) {
        uint8_t b = 0; /* zeros after the end and before markers */
        if (r->at < r->n) {
            b = r->d[r->at];
            if (b != 0xFF)
                r->at++;
            else if (r->at + 1 < r->n && r->d[r->at + 1] == 0)
                r->at += 2;
            else
                b = 0;
        }
        r->acc = r->acc << 8 | b;
        r->have += 8;
    }
}
static unsigned take(reader *r, int n) {
    r->have -= n;
    return (unsigned)(r->acc >> r->have) & ((1u << n) - 1);
}

static bool make_table(huff *h, const uint8_t *count, const uint8_t *val, size_t vn) {
    unsigned code = 0;
    size_t k = 0;
    memset(h, 0, sizeof *h);
    for (int len = 1; len <= 16; len++, code <<= 1) {
        for (int i = 0; i < count[len - 1]; i++, k++, code++) {
            if (k >= vn || val[k] > 16 || code >= 1u << len) return false;
            const unsigned from = code << (16 - len), n = 1u << (16 - len);
            memset(h->len + from, len, n);
            memset(h->val + from, val[k], n);
        }
    }
    h->set = true;
    return true;
}

static int difference(reader *r, const huff *h) {
    refill(r);
    const unsigned peek = (unsigned)(r->acc >> (r->have - 16)) & 0xFFFF;
    const int len = h->len[peek], s = h->val[peek];
    if (!len) {
        r->have -= 16;
        return 0;
    }
    r->have -= len;
    if (s == 0) return 0;
    if (s == 16) return 32768;
    const int v = (int)take(r, s);
    return v < 1 << (s - 1) ? v - (1 << s) + 1 : v;
}

bool ljpeg_decode(const uint8_t *d, size_t n, uint16_t *out, size_t want) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    huff *tab = (huff *)calloc(4, sizeof *tab);
    uint16_t *above = NULL;
    bool ok = false;
    int comps = 0, prec = 0, restart = 0;
    size_t w = 0, h = 0;
    uint8_t ids[4] = { 0, 0, 0, 0 };
    for (size_t p = 2; tab && p + 4 <= n;) {
        if (d[p] != 0xFF) goto done;
        const uint8_t m = d[p + 1];
        if (m == 0xFF) {
            p++;
            continue;
        }
        const size_t len = (size_t)d[p + 2] << 8 | d[p + 3];
        if (len < 2 || len > n - p - 2) goto done;
        const uint8_t *s = d + p + 4;
        const size_t sn = len - 2;
        p += 2 + len;
        if (m == 0xC4) {
            for (size_t i = 0; i + 17 <= sn;) {
                size_t total = 0;
                for (int k = 0; k < 16; k++) total += s[i + 1 + (size_t)k];
                if ((s[i] & 0xFC) || i + 17 + total > sn || !make_table(&tab[s[i]], s + i + 1, s + i + 17, total))
                    goto done;
                i += 17 + total;
            }
        } else if (m == 0xC3) {
            if (sn < 6) goto done;
            prec = s[0];
            h = (size_t)s[1] << 8 | s[2];
            w = (size_t)s[3] << 8 | s[4];
            comps = s[5];
            if (prec < 2 || prec > 16 || !w || !h || comps < 1 || comps > 4 || sn < 6 + (size_t)comps * 3) goto done;
            for (int c = 0; c < comps; c++) {
                ids[c] = s[6 + c * 3];
                if (s[7 + c * 3] != 0x11) goto done; /* no subsampling here */
            }
        } else if (m == 0xDD) {
            if (sn >= 2) restart = s[0] << 8 | s[1];
        } else if (m == 0xDA) {
            const huff *use[4];
            if (!comps || sn < 4 + (size_t)comps * 2 || s[0] != comps) goto done;
            for (int c = 0; c < comps; c++) {
                if (s[1 + c * 2] != ids[c] || s[2 + c * 2] >> 4 > 3 || !tab[s[2 + c * 2] >> 4].set) goto done;
                use[c] = &tab[s[2 + c * 2] >> 4];
            }
            const int pred = s[1 + comps * 2], shift = s[3 + comps * 2] & 15;
            if (pred < 1 || pred > 7 || shift >= prec) goto done;
            const size_t C = (size_t)comps, row = w * C;
            if (!(above = (uint16_t *)calloc(row * 2, sizeof *above))) goto done;
            uint16_t *up = above, *cur = above + row;
            reader r = { d, n, p, 0, 0 };
            const int start = 1 << (prec - shift - 1);
            size_t k = 0;
            int left = restart;
            bool fresh = true; /* the first line, also after a restart */
            for (size_t y = 0; y < h && k < want; y++) {
                bool first = true;
                for (size_t x = 0; x < w; x++) {
                    if (restart && left == 0) {
                        while (r.at + 1 < n && !(d[r.at] == 0xFF && d[r.at + 1] >= 0xD0 && d[r.at + 1] <= 0xD7)) r.at++;
                        r.at += 2;
                        r.have = 0;
                        r.acc = 0;
                        left = restart;
                        fresh = first = true;
                    }
                    left--;
                    for (size_t c = 0; c < C; c++) {
                        const size_t i = x * C + c;
                        int v;
                        if (first)
                            v = fresh ? start : up[i];
                        else if (fresh || pred == 1)
                            v = cur[i - C];
                        else {
                            const int a = cur[i - C], b = up[i], q = up[i - C];
                            switch (pred) {
                            case 2: v = b; break;
                            case 3: v = q; break;
                            case 4: v = a + b - q; break;
                            case 5: v = a + ((b - q) >> 1); break;
                            case 6: v = b + ((a - q) >> 1); break;
                            default: v = (a + b) >> 1; break;
                            }
                        }
                        cur[i] = (uint16_t)(v + difference(&r, use[c]));
                    }
                    first = false;
                }
                fresh = false;
                for (size_t i = 0; i < row && k < want; i++) out[k++] = (uint16_t)(cur[i] << shift);
                uint16_t *t = up;
                up = cur;
                cur = t;
            }
            ok = k == want;
            goto done;
        } else if (m == 0xD9 || (m >= 0xC0 && m <= 0xCF))
            goto done; /* another kind of JPEG */
    }
done:
    free(above);
    free(tab);
    return ok;
}
