/* SPDX-License-Identifier: MIT */
/* Photos as cameras store them.
 *
 * DNG is developed from the sensor data. Sources: Adobe's published Digital
 * Negative specification (tags, colour model, opcode lists); Malvar, He and
 * Cutler, "High-quality linear interpolation for demosaicing of Bayer-patterned
 * color images" (2004); McCamy (1992) for colour temperature; Lindbloom's
 * published Bradford matrices.
 *
 * The makers' own formats have no public description, and the known readers are
 * under licences that CLEANROOM.md rules out. Every such file also holds a
 * finished JPEG made by the camera. It is found by looking for JPEG data, which
 * needs no knowledge of the format around it. */
#include "formats.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

/* ---- small matrices ---- */

typedef struct mat {
    double m[9];
} mat;
static const mat UNIT = { { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
static mat mul(mat a, mat b) {
    mat r;
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++)
            r.m[i * 3 + k] = a.m[i * 3] * b.m[k] + a.m[i * 3 + 1] * b.m[3 + k] + a.m[i * 3 + 2] * b.m[6 + k];
    return r;
}
static void apply(mat a, const double v[3], double o[3]) {
    double r[3];
    for (int i = 0; i < 3; i++) r[i] = a.m[i * 3] * v[0] + a.m[i * 3 + 1] * v[1] + a.m[i * 3 + 2] * v[2];
    memcpy(o, r, sizeof r);
}
static mat diag(double a, double b, double c) {
    const mat r = { { a, 0, 0, 0, b, 0, 0, 0, c } };
    return r;
}
static bool invert(mat a, mat *o) {
    const double *m = a.m;
    const double c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[3] * m[8], c2 = m[3] * m[7] - m[4] * m[6];
    const double det = m[0] * c0 + m[1] * c1 + m[2] * c2;
    if (!(fabs(det) > 1e-12)) return false;
    const mat r = { { c0 / det, (m[2] * m[7] - m[1] * m[8]) / det, (m[1] * m[5] - m[2] * m[4]) / det, c1 / det,
                      (m[0] * m[8] - m[2] * m[6]) / det, (m[2] * m[3] - m[0] * m[5]) / det, c2 / det,
                      (m[1] * m[6] - m[0] * m[7]) / det, (m[0] * m[4] - m[1] * m[3]) / det } };
    *o = r;
    return true;
}
static mat blend(mat a, mat b, double t) {
    for (int i = 0; i < 9; i++) a.m[i] = a.m[i] * t + b.m[i] * (1 - t);
    return a;
}

/* ---- the camera's own JPEG ---- */

/* Size of the picture in a JPEG that starts at d, 0 when it is none that can
 * be shown. */
static uint64_t jpeg_size(const uint8_t *d, size_t n) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    for (size_t p = 2; p + 4 <= n && d[p] == 0xFF;) {
        const uint8_t m = d[p + 1];
        if (m == 0xFF) {
            p++;
            continue;
        }
        if (m < 0xC0 || m == 0xD8 || m == 0xD9 || m == 0xDA) return 0;
        const size_t len = (size_t)d[p + 2] << 8 | d[p + 3];
        if (len < 2 || len > n - p - 2) return 0;
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (m > 0xC2 || len < 8 || d[p + 4] != 8 || (d[p + 9] != 3 && d[p + 9] != 1)) return 0;
            return (uint64_t)((unsigned)d[p + 5] << 8 | d[p + 6]) * ((unsigned)d[p + 7] << 8 | d[p + 8]);
        }
        p += 2 + len;
    }
    return 0;
}

static size_t largest_jpeg(const uint8_t *d, size_t n, uint64_t below, uint64_t *size) {
    size_t best = 0;
    *size = 0;
    for (size_t i = 0; i + 4 < n;) {
        const uint8_t *f = (const uint8_t *)memchr(d + i, 0xFF, n - 4 - i);
        if (!f) break;
        i = (size_t)(f - d);
        if (f[1] == 0xD8 && f[2] == 0xFF) {
            const uint64_t s = jpeg_size(f, n - i);
            if (s > *size && s < below) {
                *size = s;
                best = i;
            }
        }
        i++;
    }
    return best;
}

/* The way the camera was held, from the first TIFF block in the file. */
static int container_orientation(const uint8_t *d, size_t n) {
    const int o = fmt_orientation(d, n);
    if (o) return o;
    const size_t stop = n < 1 << 20 ? n : 1 << 20;
    for (size_t i = 0; i + 8 < stop; i++)
        if (!memcmp(d + i, "II*\0\x08\0\0\0", 8) || !memcmp(d + i, "MM\0*\0\0\0\x08", 8)) {
            const int v = fmt_orientation(d + i, n - i);
            if (v) return v;
        }
    return 0;
}

static bool preview(const uint8_t *d, size_t n, fmt_image *im, fmt_err e) {
    uint64_t below = UINT64_MAX;
    for (int tries = 0; tries < 8; tries++) {
        uint64_t size;
        const size_t at = largest_jpeg(d, n, below, &size);
        if (!size) break;
        below = size;
        const size_t left = n - at;
        const int len = left > INT_MAX ? INT_MAX : (int)left;
        int comp;
        if (!stbi_info_from_memory(d + at, len, &im->w, &im->h, &comp) || !ie_doc_size_ok(im->w, im->h)) continue;
        im->px = stbi_load_from_memory(d + at, len, &im->w, &im->h, &comp, 4);
        if (!im->px) continue;
        int o = io_jpeg_orientation(d + at, left);
        if (!o) o = container_orientation(d, n);
        im->simplified = true;
        snprintf(im->note, sizeof im->note, "This is the %d x %d picture the camera made, not the raw sensor data.",
                 im->w, im->h);
        im->px = io_orient(im->px, im->fmt, &im->w, &im->h, o);
        return im->px || fmt_fail(e, "Out of memory.");
    }
    return fmt_fail(
        e,
        "This raw photo holds no picture the editor can read. Adobe DNG Converter can turn it into a DNG file, which can be opened.");
}

/* ---- DNG ---- */

typedef struct dng {
    tiff_file t;
    tiff_ifd main, raw; /* the first directory, and that of the sensor data */
    tiff_layout l;
    size_t w, h;     /* the active area */
    int planes;      /* 1 = colour filter mosaic, 3 = one value per colour */
    float *v;        /* planes * w * h, 0 = black, 1 = white */
    int cw, ch;      /* the filter pattern */
    uint8_t cfa[64]; /* 0 red, 1 green, 2 blue */
} dng;

static double num(const dng *g, const tiff_ifd *d, unsigned id, uint64_t i, double def) {
    return tiff_num(&g->t, tiff_find(d, id), i, def);
}

/* Finds the full-size picture with sensor data among all directories. */
static bool find_raw(dng *g) {
    uint64_t todo[64];
    int n = 0;
    uint64_t best = 0;
    tiff_ifd *d = (tiff_ifd *)malloc(sizeof *d);
    if (!d) return false;
    todo[n++] = g->t.first;
    for (int i = 0; i < n; i++) {
        if (!tiff_read_ifd(&g->t, todo[i], d)) continue;
        if (d->next && n < 64) todo[n++] = d->next;
        const tiff_tag *sub = tiff_find(d, 330);
        for (uint64_t k = 0; sub && k < sub->count && n < 64; k++) todo[n++] = (uint64_t)tiff_num(&g->t, sub, k, 0);
        const uint64_t photo = tiff_int(&g->t, d, 262, 0, 0),
                       size = tiff_int(&g->t, d, 256, 0, 0) * tiff_int(&g->t, d, 257, 0, 0);
        if ((photo == 32803 || photo == 34892) && tiff_int(&g->t, d, 254, 0, 0) == 0 && size > best) {
            best = size;
            g->raw = *d;
        }
    }
    free(d);
    return best > 0;
}

/* One strip or tile as numbers. */
static bool raw_chunk(const dng *g, uint64_t i, float *o, size_t rows, fmt_err e) {
    const tiff_layout *l = &g->l;
    const size_t per = (size_t)l->cw * l->chunk_spp, want = per * rows;
    if (l->comp == 7) { /* lossless JPEG */
        const double at = tiff_num(&g->t, l->off, i, -1), cnt = tiff_num(&g->t, l->cnt, i, 0);
        if (at < 0 || cnt < 4 || at > (double)g->t.n || cnt > (double)g->t.n - at || want / 5000 > (size_t)cnt)
            return fmt_fail(e, "The raw photo is damaged.");
        uint16_t *u = (uint16_t *)malloc(want * sizeof *u);
        const bool ok = u && ljpeg_decode(g->t.d + (size_t)at, (size_t)cnt, u, want);
        for (size_t k = 0; ok && k < want; k++) o[k] = u[k];
        free(u);
        return ok || fmt_fail(e, "The raw photo is damaged.");
    }
    tiff_layout as = *l;
    if (l->comp == 34892) {
        as.comp = 7;
        as.photo = 2;
    } /* ordinary JPEG */
    uint8_t *b = tiff_chunk(&g->t, &as, i, e);
    if (!b) return false;
    const size_t row = tiff_row_bytes(l);
    for (size_t y = 0; y < rows; y++)
        for (size_t x = 0; x < per; x++)
            o[y * per + x] = l->sample == 3 ? tiff_sample_f(b + y * row, x, l->bps, g->t.le)
                                            : (float)tiff_sample(b + y * row, x, l->bps, g->t.le);
    free(b);
    return true;
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static float bef(const uint8_t *p) {
    const uint32_t u = be32(p);
    float f;
    memcpy(&f, &u, 4);
    return fmt_finite(f) ? f : 0;
}
static double bed(const uint8_t *p) {
    const uint64_t u = (uint64_t)be32(p) << 32 | be32(p + 4);
    double f;
    memcpy(&f, &u, 8);
    return fmt_finite(f) ? f : 0;
}

/* Opcode 9 of the DNG specification evens out light fall-off. Phones need it;
 * the others mostly straighten lines, and are left out. */
static void gain_maps(dng *g) {
    const tiff_tag *ops = tiff_find(&g->raw, 51009);
    if (!ops || ops->count < 4) return;
    const uint8_t *p = g->t.d + ops->at, *end = p + ops->count;
    const uint32_t count = be32(p);
    p += 4;
    for (uint32_t i = 0; i < count && end - p >= 16; i++) {
        const uint32_t id = be32(p), size = be32(p + 12);
        const uint8_t *q = p + 16;
        if (size > (size_t)(end - q)) return;
        p = q + size;
        if (id != 9 || size < 76) continue;
        const size_t top = be32(q), left = be32(q + 4), bottom = be32(q + 8), right = be32(q + 12);
        const uint32_t plane = be32(q + 16), planes = be32(q + 20), dy = be32(q + 24), dx = be32(q + 28),
                       nv = be32(q + 32), nh = be32(q + 36);
        const double sv = bed(q + 40), sh = bed(q + 48), ov = bed(q + 56), oh = bed(q + 64);
        const uint32_t mp = be32(q + 72);
        if (!dy || !dx || !nv || !nh || !mp || nv > 4096 || nh > 4096 || mp > 4 ||
            (uint64_t)nv * nh * mp * 4 > size - 76)
            continue;
        const uint8_t *map = q + 76;
        for (size_t y = top; y < bottom && y < g->h; y += dy) {
            double fy = sv > 0 ? (((double)y + 0.5) / (double)g->h - ov) / sv : 0;
            fy = fy < 0 ? 0 : fy > nv - 1 ? nv - 1 : fy;
            const uint32_t y0 = (uint32_t)fy, y1 = y0 + 1 < nv ? y0 + 1 : y0;
            const float ty = (float)(fy - y0);
            for (size_t x = left; x < right && x < g->w; x += dx) {
                double fx = sh > 0 ? (((double)x + 0.5) / (double)g->w - oh) / sh : 0;
                fx = fx < 0 ? 0 : fx > nh - 1 ? nh - 1 : fx;
                const uint32_t x0 = (uint32_t)fx, x1 = x0 + 1 < nh ? x0 + 1 : x0;
                const float tx = (float)(fx - x0);
                for (uint32_t c = plane; c < plane + planes && c < (uint32_t)g->planes; c++) {
                    const uint32_t k = c - plane < mp ? c - plane : mp - 1;
#define AT(yy, xx) bef(map + (((size_t)(yy) * nh + (xx)) * mp + k) * 4)
                    const float a = AT(y0, x0) * (1 - tx) + AT(y0, x1) * tx,
                                b = AT(y1, x0) * (1 - tx) + AT(y1, x1) * tx;
#undef AT
                    g->v[(y * g->w + x) * (size_t)g->planes + c] *= a * (1 - ty) + b * ty;
                }
            }
        }
    }
}

/* Reads the sensor data, and maps black to 0 and white to 1 as the
 * specification's chapter "Mapping Raw Values to Linear Reference Values". */
static bool load_raw(dng *g, fmt_err e) {
    const tiff_file *t = &g->t;
    const tiff_ifd *d = &g->raw;
    tiff_layout *l = &g->l;
    if (!tiff_get_layout(t, d, l, e)) return false;
    if (l->planar || (l->photo == 32803 ? l->spp != 1 : l->spp != 3) || !fmt_size_ok((int64_t)l->w, (int64_t)l->h, e))
        return fmt_fail(e, "This kind of raw photo is not supported.");
    const bool jpeg8 = l->comp == 34892 && l->bps == 8 && l->spp == 3;
    if (!(l->comp == 1 || l->comp == 7 || l->comp == 8 || l->comp == 32946 || jpeg8) || l->bps > 32 ||
        (l->sample == 3 && l->bps < 16) || l->w * l->h / 5000 > t->n)
        return fmt_fail(e, "This kind of raw photo is not supported.");
    g->planes = (int)l->spp;
    const size_t top = (size_t)tiff_int(t, d, 50829, 0, 0), left = (size_t)tiff_int(t, d, 50829, 1, 0);
    size_t bottom = (size_t)tiff_int(t, d, 50829, 2, l->h), right = (size_t)tiff_int(t, d, 50829, 3, l->w);
    if (bottom > l->h) bottom = (size_t)l->h;
    if (right > l->w) right = (size_t)l->w;
    if (top >= bottom || left >= right || bottom - top < 8 || right - left < 8)
        return fmt_fail(e, "The raw photo is damaged.");
    g->h = bottom - top;
    g->w = right - left;

    if (g->planes == 1) {
        g->ch = (int)tiff_int(t, d, 33421, 0, 2);
        g->cw = (int)tiff_int(t, d, 33421, 1, 2);
        const tiff_tag *cfa = tiff_find(d, 33422);
        if (g->cw < 1 || g->ch < 1 || g->cw > 8 || g->ch > 8 || !cfa || cfa->count < (uint64_t)(g->cw * g->ch) ||
            tiff_int(t, d, 50711, 0, 1) != 1)
            return fmt_fail(e, "This raw photo's sensor pattern is not supported.");
        unsigned seen = 0;
        for (int i = 0; i < g->cw * g->ch; i++) {
            const int c = (int)tiff_num(t, cfa, (uint64_t)i, 9);
            if (c > 2) return fmt_fail(e, "This raw photo's sensor pattern is not supported.");
            g->cfa[i] = (uint8_t)c;
            seen |= 1u << c;
        }
        if (seen != 7) return fmt_fail(e, "This raw photo's sensor pattern is not supported.");
    }
    const size_t P = (size_t)g->planes;
    float *chunk = (float *)malloc((size_t)l->cw * (size_t)l->ch * P * sizeof *chunk);
    g->v = (float *)calloc(g->w * g->h * P, sizeof *g->v);
    bool ok = (chunk && g->v) || fmt_fail(e, "Out of memory.");

    const tiff_tag *lin = tiff_find(d, 50712), *black = tiff_find(d, 50714), *dh = tiff_find(d, 50715),
                   *dv = tiff_find(d, 50716);
    const size_t br = (size_t)tiff_int(t, d, 50713, 0, 1), bc = (size_t)tiff_int(t, d, 50713, 1, 1);
    float *table = NULL;
    if (ok && lin) {
        table = (float *)malloc((size_t)lin->count * sizeof *table);
        ok = table || fmt_fail(e, "Out of memory.");
        for (uint64_t i = 0; ok && i < lin->count; i++) table[i] = (float)tiff_num(t, lin, i, 0);
    }
    if (!br || !bc || br > 64 || bc > 64) ok = fmt_fail(e, "The raw photo is damaged.");
    const double full = l->sample == 3 ? 1.0 : l->bps >= 32 ? 4294967295.0 : (double)((1u << l->bps) - 1);
    for (uint64_t c = 0; ok && c < l->across * l->down; c++) {
        const size_t rows = (size_t)tiff_chunk_rows(l, c), x0 = (size_t)(c % l->across * l->cw),
                     y0 = (size_t)(c / l->across * l->ch);
        if (x0 >= right || y0 >= bottom || x0 + l->cw <= left || y0 + rows <= top) continue;
        if (!(ok = raw_chunk(g, c, chunk, rows, e))) break;
        for (size_t y = y0 > top ? y0 : top; y < y0 + rows && y < bottom; y++) {
            const double by = tiff_num(t, dv, y - top, 0);
            for (size_t p = 0; p < P; p++) {
                const float white = (float)tiff_num(t, tiff_find(d, 50717), p,
                                                    tiff_num(t, tiff_find(d, 50717), 0, full));
                float base[64], span[64];
                float peak = 0;
                for (size_t k = 0; k < bc; k++) {
                    base[k] = (float)(tiff_num(t, black, ((y - top) % br * bc + k) * P + p, tiff_num(t, black, 0, 0)) +
                                      by);
                    if (base[k] > peak) peak = base[k];
                }
                for (size_t k = 0; k < bc; k++) span[k] = white > base[k] ? 1 / (white - base[k]) : 0;
                for (size_t x = x0 > left ? x0 : left; x < x0 + l->cw && x < right; x++) {
                    float v = chunk[((y - y0) * (size_t)l->cw + (x - x0)) * P + p];
                    if (table) {
                        const size_t k = v < 0 ? 0 : (size_t)v;
                        v = table[k < lin->count ? k : lin->count - 1];
                    }
                    const size_t k = (x - left) % bc;
                    v = (v - base[k] - (dh ? (float)tiff_num(t, dh, x - left, 0) : 0)) * span[k];
                    g->v[((y - top) * g->w + (x - left)) * P + p] = v;
                }
            }
        }
    }
    free(table);
    free(chunk);
    if (ok) gain_maps(g);
    return ok;
}

static double kelvin(uint64_t illuminant) { /* EXIF LightSource values */
    switch (illuminant) {
    case 1:
    case 4:
    case 9:
    case 18:
    case 20: return 5500;
    case 2:
    case 14: return 4200;
    case 3:
    case 17: return 2856;
    case 10:
    case 19:
    case 21: return 6500;
    case 11:
    case 22: return 7500;
    case 12: return 6400;
    case 13:
    case 23: return 5000;
    case 15: return 3450;
    case 16: return 2900;
    case 24: return 3200;
    default: return 0;
    }
}

static bool get_mat(const dng *g, unsigned id, mat *m) {
    const tiff_tag *t = tiff_find(&g->main, id);
    if (!t || t->count != 9) return false;
    for (unsigned i = 0; i < 9; i++) m->m[i] = tiff_num(&g->t, t, i, 0);
    return true;
}

/* gain[]: white balance, at least 1 each. m: balanced camera colours to linear
 * sRGB, with white staying white. The specification's chapter "Mapping Camera
 * Color Space to CIE XYZ Space". */
static bool colour_model(const dng *g, double gain[3], mat *m) {
    mat cm1, cm2, fm1, fm2, cc1 = UNIT, cc2 = UNIT, inv;
    const bool two = get_mat(g, 50722, &cm2);
    if (!get_mat(g, 50721, &cm1)) return false;
    if (!two) cm2 = cm1;
    const bool f1 = get_mat(g, 50964, &fm1), f2 = get_mat(g, 50965, &fm2);
    if (!f1 && f2) fm1 = fm2;
    if (!f2 && f1) fm2 = fm1;
    get_mat(g, 50723, &cc1);
    if (!get_mat(g, 50724, &cc2)) cc2 = cc1;
    const mat ab = diag(num(g, &g->main, 50727, 0, 1), num(g, &g->main, 50727, 1, 1), num(g, &g->main, 50727, 2, 1));
    const double k1 = kelvin(tiff_int(&g->t, &g->main, 50778, 0, 0)),
                 k2 = kelvin(tiff_int(&g->t, &g->main, 50779, 0, 0));

    double x = 0.3457, y = 0.3585, t = 1, neutral[3]; /* start at D50 */
    const tiff_tag *asn = tiff_find(&g->main, 50728);
    const bool have_neutral = asn && asn->count == 3;
    if (!have_neutral) {
        x = num(g, &g->main, 50729, 0, x);
        y = num(g, &g->main, 50729, 1, y);
    }
    for (int i = 0; i < 3; i++) neutral[i] = tiff_num(&g->t, asn, (uint64_t)i, 1);
    mat xyz2cam = UNIT;
    for (int pass = 0; pass < 20; pass++) {
        /* McCamy's formula; the matrices blend by inverse temperature. */
        const double n = (x - 0.3320) / (0.1858 - y), k = ((449 * n + 3525) * n + 6823.3) * n + 5520.33;
        if (two && k1 > 0 && k2 > 0 && k1 != k2 && k > 0) {
            t = (1 / k - 1 / k2) / (1 / k1 - 1 / k2);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
        }
        xyz2cam = mul(ab, mul(blend(cc1, cc2, t), blend(cm1, cm2, t)));
        if (!have_neutral) break;
        double w[3];
        if (!invert(xyz2cam, &inv)) return false;
        apply(inv, neutral, w);
        const double sum = w[0] + w[1] + w[2];
        if (!(sum > 0) || !(w[1] > 0)) return false;
        const double nx = w[0] / sum, ny = w[1] / sum, move = fabs(nx - x) + fabs(ny - y);
        x = nx;
        y = ny;
        if (move < 1e-7) break;
    }
    const double white[3] = { x / y, 1, (1 - x - y) / y };
    if (!have_neutral) apply(xyz2cam, white, neutral);
    double top = 0;
    for (int i = 0; i < 3; i++) {
        if (!(neutral[i] > 1e-4)) return false;
        if (neutral[i] > top) top = neutral[i];
    }
    for (int i = 0; i < 3; i++) gain[i] = top / neutral[i];

    static const mat BRADFORD = { { 0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296 } };
    static const mat D50_TO_SRGB = { { 3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415, 0.0334540, 0.0719453,
                                       -0.2289914, 1.4052427 } };
    mat to_d50;
    if (f1 || f2) {
        /* The forward matrix takes balanced colours. Without its own
         * calibration a camera's balanced values are those of the reference. */
        mat ref, back;
        double rn[3];
        if (!invert(mul(ab, blend(cc1, cc2, t)), &ref)) return false;
        apply(ref, neutral, rn);
        for (int i = 0; i < 3; i++)
            if (!(rn[i] > 1e-6)) return false;
        back = mul(diag(1 / rn[0], 1 / rn[1], 1 / rn[2]), mul(ref, diag(neutral[0], neutral[1], neutral[2])));
        to_d50 = mul(blend(fm1, fm2, t), back);
    } else {
        static const double D50[3] = { 0.9642, 1, 0.8251 };
        double a[3], b[3];
        mat bi;
        if (!invert(xyz2cam, &inv) || !invert(BRADFORD, &bi)) return false;
        apply(BRADFORD, white, a);
        apply(BRADFORD, D50, b);
        if (!(a[0] > 0 && a[1] > 0 && a[2] > 0)) return false;
        to_d50 = mul(mul(bi, mul(diag(b[0] / a[0], b[1] / a[1], b[2] / a[2]), BRADFORD)),
                     mul(inv, diag(neutral[0], neutral[1], neutral[2])));
    }
    *m = mul(D50_TO_SRGB, to_d50);
    for (int i = 0; i < 3; i++) { /* rounding in the tags must not tint white */
        const double s = m->m[i * 3] + m->m[i * 3 + 1] + m->m[i * 3 + 2];
        if (!(s > 1e-6)) return false;
        for (int k = 0; k < 3; k++) m->m[i * 3 + k] /= s;
    }
    return true;
}

static int cfa_at(const dng *g, long x, long y) {
    return g->cfa[(size_t)((y % g->ch + g->ch) % g->ch * g->cw + (x % g->cw + g->cw) % g->cw)];
}

/* Is it the usual 2 x 2 pattern with green on one diagonal? */
static bool is_bayer(const dng *g) {
    if (g->cw != 2 || g->ch != 2) return false;
    return (g->cfa[0] == 1 && g->cfa[3] == 1 && g->cfa[1] != 1 && g->cfa[2] != 1 && g->cfa[1] != g->cfa[2]) ||
           (g->cfa[1] == 1 && g->cfa[2] == 1 && g->cfa[0] != 1 && g->cfa[3] != 1 && g->cfa[0] != g->cfa[3]);
}

/* The three colours at (x, y) of the mosaic. */
static void demosaic(const dng *g, bool bayer, long x, long y, float o[3]) {
    const long w = (long)g->w, h = (long)g->h;
    const int own = cfa_at(g, x, y);
    if (bayer) {
        /* Mirrored at the edges, which keeps the pattern in step. */
#define V(dx, dy)                                                                                                      \
    (g->v[(size_t)((y + (dy) < 0    ? -(y + (dy))                                                                      \
                    : y + (dy) >= h ? 2 * h - 2 - (y + (dy))                                                           \
                                    : y + (dy)) *                                                                      \
                       w +                                                                                             \
                   (x + (dx) < 0    ? -(x + (dx))                                                                      \
                    : x + (dx) >= w ? 2 * w - 2 - (x + (dx))                                                           \
                                    : x + (dx)))])
        const float c = V(0, 0), up = V(0, -1), dn = V(0, 1), lf = V(-1, 0), rt = V(1, 0);
        const float u2 = V(0, -2), d2 = V(0, 2), l2 = V(-2, 0), r2 = V(2, 0);
        const float cross = up + dn + lf + rt, corners = V(-1, -1) + V(1, -1) + V(-1, 1) + V(1, 1),
                    far4 = u2 + d2 + l2 + r2;
#undef V
        o[own] = c;
        if (own != 1) {
            o[1] = (4 * c + 2 * cross - far4) / 8;
            o[2 - own] = (6 * c + 2 * corners - 1.5f * far4) / 8;
        } else {
            const int side = cfa_at(g, x + 1, y); /* red or blue, whichever is left and right */
            o[side] = (5 * c + 4 * (lf + rt) - corners - (l2 + r2) + 0.5f * (u2 + d2)) / 8;
            o[2 - side] = (5 * c + 4 * (up + dn) - corners - (u2 + d2) + 0.5f * (l2 + r2)) / 8;
        }
        return;
    }
    /* Any other pattern: a weighted mean of each colour close by. */
    float sum[3] = { 0, 0, 0 }, weight[3] = { 0, 0, 0 };
    for (int r = 2; r <= 8 && !(weight[0] > 0 && weight[1] > 0 && weight[2] > 0); r += 2) {
        memset(sum, 0, sizeof sum);
        memset(weight, 0, sizeof weight);
        for (long dy = -r; dy <= r; dy++)
            for (long dx = -r; dx <= r; dx++) {
                if (x + dx < 0 || y + dy < 0 || x + dx >= w || y + dy >= h) continue;
                const int c = cfa_at(g, x + dx, y + dy);
                const float k = 1.0f / (float)((1 + dx * dx + dy * dy) * (1 + dx * dx + dy * dy));
                sum[c] += g->v[(size_t)((y + dy) * w + x + dx)] * k;
                weight[c] += k;
            }
    }
    for (int c = 0; c < 3; c++) o[c] = weight[c] > 0 ? sum[c] / weight[c] : 0;
    o[own] = g->v[(size_t)(y * w + x)];
}

/* Linear 0..1 to an sRGB byte, with the photo's own tone curve or a mild S
 * shape of our own: a straight rendering looks flat on a screen. */
enum { TONES = 4096 };
static void tone_table(const dng *g, float *tab) {
    const tiff_tag *c = tiff_find(&g->main, 50940);
    /* A curve that comes with a map of local gains (tag 52525) is too dark
     * without it. */
    const uint64_t n = c && !tiff_find(&g->main, 52525) && !tiff_find(&g->raw, 52525) ? c->count / 2 : 0;
    uint64_t k = 0;
    for (int i = 0; i <= TONES; i++) {
        const double q = (double)i / TONES, x = q * q; /* finer steps in the shadows */
        double v;
        if (n >= 2) {
            while (k + 2 < n && tiff_num(&g->t, c, (k + 1) * 2, 1) < x) k++;
            const double x0 = tiff_num(&g->t, c, k * 2, 0), y0 = tiff_num(&g->t, c, k * 2 + 1, 0);
            const double x1 = tiff_num(&g->t, c, k * 2 + 2, 1), y1 = tiff_num(&g->t, c, k * 2 + 3, 1);
            const double s = x1 > x0 ? (x - x0) / (x1 - x0) : 0;
            v = ie_linear_to_srgb((float)(y0 + (y1 - y0) * (s < 0 ? 0 : s > 1 ? 1 : s)));
        } else {
            v = ie_linear_to_srgb((float)x);
            v = v + 0.35 * v * (1 - v) * (v - 0.25);
        }
        tab[i] = (float)((v < 0 ? 0 : v > 1 ? 1 : v) * 65535);
    }
}

static bool develop(dng *g, fmt_image *im, fmt_err e) {
    double gain[3];
    mat m;
    if (!load_raw(g, e)) return false;
    const bool known = colour_model(g, gain, &m);
    if (!known) {
        gain[0] = gain[1] = gain[2] = 1;
        m = UNIT;
    }

    /* The part of the active area that is meant to be seen. */
    double ox = num(g, &g->raw, 50719, 0, 0), oy = num(g, &g->raw, 50719, 1, 0),
           cw = num(g, &g->raw, 50720, 0, (double)g->w), ch = num(g, &g->raw, 50720, 1, (double)g->h);
    if (!(ox >= 0 && oy >= 0 && cw >= 1 && ch >= 1 && ox + cw <= (double)g->w && oy + ch <= (double)g->h)) {
        ox = oy = 0;
        cw = (double)g->w;
        ch = (double)g->h;
    }
    const long x0 = (long)ox, y0 = (long)oy;
    im->w = (int)cw;
    im->h = (int)ch;

    const size_t n = g->w * g->h;
    for (size_t i = 0; i < n; i++) { /* clip after balancing, so that blown-out areas are white */
        float *v = g->v + i * (size_t)g->planes;
        for (int p = 0; p < g->planes; p++) {
            const int c = g->planes == 3 ? p : cfa_at(g, (long)(i % g->w), (long)(i / g->w));
            const float k = v[p] * (float)gain[c];
            v[p] = k > 1 ? 1 : k > -0.1f ? k : -0.1f;
        }
    }
    double exposure = num(g, &g->main, 50730, 0, 0);
    exposure = pow(2, exposure < -5 ? -5 : exposure > 5 ? 5 : exposure);
    float f[9];
    for (int i = 0; i < 9; i++) f[i] = (float)(m.m[i] * exposure);
    float tab[TONES + 1];
    tone_table(g, tab);
    if (!(im->px = (uint8_t *)malloc((size_t)im->w * (size_t)im->h * 8))) return fmt_fail(e, "Out of memory.");
    im->fmt = IE_FMT_RGBA16;
    const bool bayer = g->planes == 1 && is_bayer(g);
    uint16_t *o = (uint16_t *)(void *)im->px;
    for (int y = 0; y < im->h; y++) {
        for (int x = 0; x < im->w; x++, o += 4) {
            float c[3];
            if (g->planes == 3)
                memcpy(c, g->v + ((size_t)(y + y0) * g->w + (size_t)(x + x0)) * 3, sizeof c);
            else
                demosaic(g, bayer, x + x0, y + y0, c);
            for (int k = 0; k < 3; k++) c[k] = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
            for (int k = 0; k < 3; k++) {
                const float v = f[k * 3] * c[0] + f[k * 3 + 1] * c[1] + f[k * 3 + 2] * c[2];
                const float at = v <= 0 ? 0 : v >= 1 ? TONES : sqrtf(v) * TONES;
                const int i = at < TONES ? (int)at : TONES - 1;
                o[k] = (uint16_t)(tab[i] + (tab[i + 1] - tab[i]) * (at - (float)i) + 0.5f);
            }
            o[3] = 65535;
        }
    }
    im->simplified = true;
    fmt_note(
        im,
        known
            ? "It was developed from the raw sensor data with standard settings."
            : "It was developed from the raw sensor data. The file does not describe the camera's colours, so they may look off.");
    im->px = io_orient(im->px, im->fmt, &im->w, &im->h, (int)tiff_int(&g->t, &g->main, 274, 0, 1));
    return im->px || fmt_fail(e, "Out of memory.");
}

/* ---- */

static bool other_container(const uint8_t *d, size_t n) {
    static const struct {
        int at;
        const char *magic;
        int len;
    } KNOWN[] = { { 0, "FUJIFILMCCD-RAW", 15 },
                  { 4, "ftypcrx ", 8 },
                  { 0, "FOVb", 4 },
                  { 0, "\0MRM", 4 },
                  { 0, "IIRO", 4 },
                  { 0, "IIRS", 4 },
                  { 0, "MMOR", 4 },
                  { 0, "IIU\0", 4 } };
    for (size_t i = 0; i < sizeof KNOWN / sizeof *KNOWN; i++)
        if (n >= 32 && !memcmp(d + KNOWN[i].at, KNOWN[i].magic, (size_t)KNOWN[i].len)) return true;
    return false;
}

/* A TIFF file with sensor data in it. */
bool raw_is(const uint8_t *d, size_t n) {
    if (other_container(d, n)) return true;
    if (!tiff_is(d, n)) return false;
    if (n > 10 && d[8] == 'C' && d[9] == 'R') return true;
    dng *g = (dng *)calloc(1, sizeof *g);
    const bool ok = g && tiff_open(&g->t, d, n) && tiff_read_ifd(&g->t, g->t.first, &g->main) &&
                    (tiff_find(&g->main, 50706) || find_raw(g));
    free(g);
    return ok;
}

bool raw_decode(const uint8_t *d, size_t n, fmt_image *im, fmt_err e) {
    dng *g = (dng *)calloc(1, sizeof *g);
    if (!g) return fmt_fail(e, "Out of memory.");
    bool ok = false, finished = false;
    if (!other_container(d, n) && tiff_open(&g->t, d, n) && tiff_read_ifd(&g->t, g->t.first, &g->main) &&
        tiff_find(&g->main, 50706)) {
        if (find_raw(g))
            ok = develop(g, im, e);
        else
            finished = true; /* an ordinary picture with DNG tags */
    }
    free(g->v);
    free(g);
    if (ok) return true;
    free(im->px);
    memset(im, 0, sizeof *im);
    if (finished && tiff_decode(d, n, im, e)) return true;
    return preview(d, n, im, e);
}
