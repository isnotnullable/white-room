/* SPDX-License-Identifier: MIT */
/* Layer effects and adjustments of PSD files. The blocks are in Adobe's
 * published "Photoshop File Formats Specification"; the names inside the
 * effect descriptors, which it does not list, follow the MIT-licensed ag-psd. */
#include "psd_int.h"

#include <math.h>
#include <string.h>

static float within(double v, double lo, double hi) { return (float)(!(v >= lo) ? lo : v > hi ? hi : v); }

/* ---- layer effects ---- */

/* The blend modes of descriptors, in the order of ie_blend. */
static const char *const MODE[IE_BLEND_COUNT] = {
    "Nrml",         "Mltp",         "Scrn",        "Ovrl",       "Drkn",       "Lghn",
    "CDdg",         "CBrn",         "HrdL",        "SftL",       "Dfrn",       "Xclu",
    "H   ",         "Strt",         "Clr ",        "Lmns",       "Dslv",       "linearBurn",
    "linearDodge",  "darkerColor",  "lighterColor", "vividLight", "linearLight", "pinLight",
    "hardMix",      "blendSubtraction", "blendDivide", "Drkn",   "Lghn",       "SftL",
    "SftL",         "Mltp",         "Clr ",        "Lmns"
};

static int32_t mode_of(const pd_node *d, const char *key, unsigned *lost) {
    const char *s = pd_str(d, key);
    for (int i = 0; i < IE_BLEND_SOFT_DARKEN; i++)
        if (!strcmp(s, MODE[i])) return i;
    if (s[0]) *lost |= PSD_FX_DETAIL;
    return IE_BLEND_NORMAL;
}

static void colour_of(const pd_node *d, const char *key, uint8_t rgb[4]) {
    const pd_node *c = pd_get(d, key);
    if (!c) return;
    const double v[3] = { pd_num(c, "Rd  ", 0), pd_num(c, "Grn ", 0), pd_num(c, "Bl  ", 0) };
    for (int i = 0; i < 3; i++) rgb[i] = (uint8_t)(within(v[i], 0, 255) + 0.5f);
    rgb[3] = 0;
}

static const struct {
    const char *one, *many, *cls;
    int kind;
} FX[] = { { "DrSh", "dropShadowMulti", "DrSh", IE_STYLE_DROP_SHADOW },
           { "OrGl", NULL, "OrGl", IE_STYLE_OUTER_GLOW },
           { "IrSh", "innerShadowMulti", "IrSh", IE_STYLE_INNER_SHADOW },
           { "IrGl", NULL, "IrGl", IE_STYLE_INNER_GLOW },
           { "SoFi", "solidFillMulti", "SoFi", IE_STYLE_OVERLAY },
           { "ebbl", NULL, "ebbl", IE_STYLE_BEVEL },
           { "FrFX", "frameFXMulti", "FrFX", IE_STYLE_STROKE } };

/* The effect of this name to show: the first that is on, else the first. */
static const pd_node *pick(const pd_node *d, const char *one, const char *many, unsigned *lost) {
    const pd_node *list = many ? pd_get(d, many) : NULL, *best = NULL;
    if (!list) return pd_get(d, one);
    for (const pd_node *m = list->child; m; m = m->next) {
        if (!best) best = m;
        if (pd_num(m, "enab", 0) == 0) continue;
        if (pd_num(best, "enab", 0) == 0)
            best = m;
        else if (best != m)
            *lost |= PSD_FX_COPIES;
    }
    return best;
}

static bool on_somewhere(const pd_node *d, const char *one, const char *many) {
    unsigned unused = 0;
    return pd_num(pick(d, one, many, &unused), "enab", 0) != 0;
}

static void read_item(const pd_node *e, int kind, float angle, float altitude, ie_style_item *t, unsigned *lost) {
    *t = ie_style_default((ie_style_kind)kind);
    t->on = pd_num(e, "enab", 0) != 0;
    const bool global = pd_num(e, "uglg", 0) != 0;
    if (kind == IE_STYLE_BEVEL) {
        t->blend = mode_of(e, "hglM", lost);
        t->shade_blend = mode_of(e, "sdwM", lost);
        colour_of(e, "hglC", t->rgb);
        colour_of(e, "sdwC", t->shade);
        t->opacity = (float)(pd_num(e, "hglO", 75) / 100);
        t->shade_opacity = (float)(pd_num(e, "sdwO", 75) / 100);
        t->size = (float)pd_num(e, "blur", 5);
        t->soften = (float)pd_num(e, "Sftn", 0);
        t->spread = (float)(pd_num(e, "srgR", 100) / 100);
        t->angle = global ? angle : (float)pd_num(e, "lagl", 120);
        t->distance = global ? altitude : (float)pd_num(e, "Lald", 30);
        if (!strcmp(pd_str(e, "bvlD"), "Out ")) t->angle = t->angle > 0 ? t->angle - 180 : t->angle + 180;
        const char *s = pd_str(e, "bvlS");
        t->where = !strcmp(s, "OtrB") ? IE_BEVEL_OUTER : !strcmp(s, "InrB") ? IE_BEVEL_INNER : IE_BEVEL_EMBOSS;
        if (t->on && s[0] && strcmp(s, "OtrB") && strcmp(s, "InrB") && strcmp(s, "Embs")) *lost |= PSD_FX_DETAIL;
        return;
    }
    t->blend = mode_of(e, "Md  ", lost);
    colour_of(e, "Clr ", t->rgb);
    t->opacity = (float)(pd_num(e, "Opct", 75) / 100);
    if (kind == IE_STYLE_DROP_SHADOW || kind == IE_STYLE_INNER_SHADOW) {
        t->angle = global ? angle : (float)pd_num(e, "lagl", 120);
        t->distance = (float)pd_num(e, "Dstn", 0);
    }
    if (kind == IE_STYLE_STROKE) {
        t->size = (float)pd_num(e, "Sz  ", 3);
        const char *s = pd_str(e, "Styl"), *paint = pd_str(e, "PntT");
        t->where = !strcmp(s, "InsF") ? IE_STROKE_INSIDE : !strcmp(s, "CtrF") ? IE_STROKE_CENTRE : IE_STROKE_OUTSIDE;
        if (paint[0] && strcmp(paint, "SClr")) {
            if (t->on) *lost |= PSD_FX_GRADIENT;
            t->on = 0;
        }
    } else if (kind != IE_STYLE_OVERLAY) {
        t->size = (float)pd_num(e, "blur", 0);
        t->spread = (float)(pd_num(e, "Ckmt", 0) / 100);
        if (t->on && pd_num(e, "Nose", 0) > 0) *lost |= PSD_FX_DETAIL;
        if (t->on && pd_get(e, "Grad") && !pd_get(e, "Clr ")) *lost |= PSD_FX_GRADIENT;
    }
}

void psd_fx_read(const uint8_t *p, size_t n, float angle, float altitude, ie_style *s, unsigned *lost) {
    memset(s, 0, sizeof *s);
    pd_node *d = n > 8 ? pd_parse(p + 8, n - 8, NULL) : NULL; /* two versions first */
    if (!d) {
        *lost |= PSD_FX_DAMAGED;
        return;
    }
    const bool master = pd_num(d, "masterFXSwitch", 1) != 0;
    for (size_t i = 0; i < sizeof FX / sizeof *FX; i++) {
        unsigned mine = 0;
        const pd_node *e = pick(d, FX[i].one, FX[i].many, &mine);
        if (!e || pd_num(e, "present", 1) == 0) continue;
        read_item(e, FX[i].kind, angle, altitude, &s->item[FX[i].kind], &mine);
        if (!master) s->item[FX[i].kind].on = 0;
        if (s->item[FX[i].kind].on) *lost |= mine;
    }
    if (master) {
        if (on_somewhere(d, "GrFl", "gradientFillMulti")) *lost |= PSD_FX_GRADIENT;
        if (on_somewhere(d, "patternFill", NULL)) *lost |= PSD_FX_PATTERN;
        if (on_somewhere(d, "ChFX", NULL)) *lost |= PSD_FX_SATIN;
    }
    *s = ie_style_clean(s);
    pd_free(d);
}

static void put_colour(pd_out *o, const char *key, const uint8_t rgb[4]) {
    pd_open(o, key, "RGBC");
    pd_put_double(o, "Rd  ", rgb[0]);
    pd_put_double(o, "Grn ", rgb[1]);
    pd_put_double(o, "Bl  ", rgb[2]);
    pd_end(o);
}
static void put_mode(pd_out *o, const char *key, int32_t blend) {
    pd_put_enum(o, key, "BlnM", MODE[blend >= 0 && blend < IE_BLEND_COUNT ? blend : 0]);
}

bool psd_fx_write(const ie_style *s, ie_buf *out) {
    static const ie_style_item NEVER = { 0 };
    bool any = false;
    for (int k = 0; k < IE_STYLE_COUNT; k++) any |= memcmp(&s->item[k], &NEVER, sizeof NEVER) != 0;
    if (!any) return false;
    pd_w32(out, 0);
    pd_w32(out, 16);
    pd_out o;
    pd_begin(&o, out, "null");
    pd_put_unit(&o, "Scl ", "#Prc", 100);
    pd_put_bool(&o, "masterFXSwitch", true);
    for (size_t i = 0; i < sizeof FX / sizeof *FX; i++) {
        const int kind = FX[i].kind;
        const ie_style_item *t = &s->item[kind];
        if (!memcmp(t, &NEVER, sizeof NEVER)) continue;
        pd_open(&o, FX[i].one, FX[i].cls);
        pd_put_bool(&o, "enab", t->on != 0);
        pd_put_bool(&o, "present", true);
        pd_put_bool(&o, "showInDialog", true);
        if (kind == IE_STYLE_BEVEL) {
            put_mode(&o, "hglM", t->blend);
            put_colour(&o, "hglC", t->rgb);
            pd_put_unit(&o, "hglO", "#Prc", t->opacity * 100.0);
            put_mode(&o, "sdwM", t->shade_blend);
            put_colour(&o, "sdwC", t->shade);
            pd_put_unit(&o, "sdwO", "#Prc", t->shade_opacity * 100.0);
            pd_put_enum(&o, "bvlT", "bvlT", "SfBL");
            pd_put_enum(&o, "bvlS", "BESl",
                        t->where == IE_BEVEL_OUTER   ? "OtrB"
                        : t->where == IE_BEVEL_INNER ? "InrB"
                                                     : "Embs");
            pd_put_bool(&o, "uglg", false);
            pd_put_unit(&o, "lagl", "#Ang", t->angle);
            pd_put_unit(&o, "Lald", "#Ang", t->distance);
            pd_put_unit(&o, "srgR", "#Prc", t->spread * 100.0);
            pd_put_unit(&o, "blur", "#Pxl", t->size);
            pd_put_enum(&o, "bvlD", "BESs", "In  ");
            pd_put_unit(&o, "Sftn", "#Pxl", t->soften);
        } else {
            if (kind == IE_STYLE_STROKE) {
                pd_put_enum(&o, "Styl", "FStl",
                            t->where == IE_STROKE_INSIDE   ? "InsF"
                            : t->where == IE_STROKE_CENTRE ? "CtrF"
                                                           : "OutF");
                pd_put_enum(&o, "PntT", "FrFl", "SClr");
            }
            put_mode(&o, "Md  ", t->blend);
            pd_put_unit(&o, "Opct", "#Prc", t->opacity * 100.0);
            put_colour(&o, "Clr ", t->rgb);
            if (kind == IE_STYLE_STROKE)
                pd_put_unit(&o, "Sz  ", "#Pxl", t->size);
            else if (kind != IE_STYLE_OVERLAY) {
                if (kind == IE_STYLE_DROP_SHADOW || kind == IE_STYLE_INNER_SHADOW) {
                    pd_put_bool(&o, "uglg", false);
                    pd_put_unit(&o, "lagl", "#Ang", t->angle);
                    pd_put_unit(&o, "Dstn", "#Pxl", t->distance);
                } else
                    pd_put_enum(&o, "GlwT", "BETE", "SfBL");
                pd_put_unit(&o, "Ckmt", "#Pxl", t->spread * 100.0);
                pd_put_unit(&o, "blur", "#Pxl", t->size);
                pd_put_unit(&o, "Nose", "#Prc", 0);
                if (kind == IE_STYLE_INNER_GLOW) pd_put_enum(&o, "glwS", "IGSr", "SrcE");
                if (kind == IE_STYLE_DROP_SHADOW) pd_put_bool(&o, "layerConceals", true);
            }
        }
        pd_end(&o);
    }
    pd_end(&o);
    return !out->failed;
}

/* ---- adjustments ---- */

typedef struct num {
    const uint8_t *p;
    size_t n, at;
    bool bad;
} num;
static unsigned n8(num *r) {
    if (r->at >= r->n) {
        r->bad = true;
        return 0;
    }
    return r->p[r->at++];
}
static unsigned n16(num *r) {
    const unsigned a = n8(r);
    return a << 8 | n8(r);
}
static int ns16(num *r) { return (int16_t)n16(r); }
static uint32_t n32(num *r) {
    const uint32_t a = n16(r);
    return a << 16 | n16(r);
}
static float nf32(num *r) {
    const uint32_t u = n32(r);
    float f;
    memcpy(&f, &u, 4);
    return f - f == 0 ? f : 0;
}

bool psd_adjust_key(const char *key) {
    static const char *const KEY[] = { "blnc", "vibA", "expA", "blwh", "phfl", "mixr", "selc", "grdm" };
    for (size_t i = 0; i < sizeof KEY / sizeof *KEY; i++)
        if (!memcmp(key, KEY[i], 4)) return true;
    return false;
}

/* The colour of a tint, as a hue in degrees and how far from grey. */
static void hue_of(const uint8_t rgb[3], float *hue, float *amount) {
    const float r = rgb[0] / 255.0f, g = rgb[1] / 255.0f, b = rgb[2] / 255.0f;
    const float hi = fmaxf(r, fmaxf(g, b)), lo = fminf(r, fminf(g, b)), d = hi - lo;
    float h = 0;
    if (d > 0) h = hi == r ? (g - b) / d : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    *hue = (h < 0 ? h + 6 : h) * 60;
    *amount = d;
}

bool psd_adjust_read(const char *key, const uint8_t *p, size_t n, ie_adjust *a) {
    num r = { p, n, 0, false };
    if (!memcmp(key, "blnc", 4)) {
        *a = ie_adjust_default(IE_ADJUST_BALANCE);
        for (int i = 0; i < 9; i++) a->v[i] = (float)ns16(&r) / 100;
        a->v[9] = (float)(n8(&r) != 0);
    } else if (!memcmp(key, "expA", 4)) {
        *a = ie_adjust_default(IE_ADJUST_EXPOSURE);
        n16(&r);
        for (int i = 0; i < 3; i++) a->v[i] = nf32(&r);
    } else if (!memcmp(key, "vibA", 4) || !memcmp(key, "blwh", 4)) {
        pd_node *d = n > 4 ? pd_parse(p + 4, n - 4, NULL) : NULL;
        if (!d) return false;
        if (key[0] == 'v') {
            *a = ie_adjust_default(IE_ADJUST_VIBRANCE);
            a->v[0] = (float)(pd_num(d, "vibrance", 0) / 100);
            a->v[1] = (float)(pd_num(d, "Strt", 0) / 100);
        } else {
            static const char *const HUES[6] = { "Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt" };
            *a = ie_adjust_default(IE_ADJUST_MONO);
            for (int i = 0; i < 6; i++) a->v[i] = (float)(pd_num(d, HUES[i], a->v[i] * 100) / 100);
            if (pd_num(d, "useTint", 0) != 0) {
                uint8_t c[4] = { 225, 211, 179, 0 };
                colour_of(d, "tintColor", c);
                hue_of(c, &a->v[6], &a->v[7]);
            }
        }
        pd_free(d);
    } else if (!memcmp(key, "phfl", 4)) {
        *a = ie_adjust_default(IE_ADJUST_FILTER);
        if (n16(&r) != 2 || n16(&r) != 0) return false; /* only an RGB colour */
        for (int i = 0; i < 3; i++) a->v[i] = (float)n16(&r) / 65535;
        n16(&r);
        a->v[3] = (float)n32(&r) / 100;
        a->v[4] = (float)(n8(&r) != 0);
    } else if (!memcmp(key, "mixr", 4)) {
        *a = ie_adjust_default(IE_ADJUST_MIXER);
        if (n16(&r) != 1) return false;
        const bool mono = n16(&r) != 0;
        a->v[12] = mono;
        for (int row = 0; row < (mono ? 1 : 3); row++) {
            for (int k = 0; k < 3; k++) a->v[row * 3 + k] = (float)ns16(&r) / 100;
            n16(&r);
            a->v[9 + row] = (float)ns16(&r) / 100;
        }
    } else if (!memcmp(key, "selc", 4)) {
        *a = ie_adjust_default(IE_ADJUST_SELECTIVE);
        if (n16(&r) != 1) return false;
        a->v[36] = (float)(n16(&r) != 0);
        for (int i = 0; i < 4; i++) n16(&r);
        for (int i = 0; i < 36; i++) a->v[i] = (float)ns16(&r) / 100;
    } else if (!memcmp(key, "grdm", 4)) {
        *a = ie_adjust_default(IE_ADJUST_GRADIENT);
        const unsigned version = n16(&r);
        a->v[24] = (float)(n8(&r) != 0);
        n8(&r); /* dither */
        if (version == 3) n32(&r);
        r.at += (size_t)n32(&r) * 2; /* the name */
        if (r.at % 2) r.at++;
        /* Some writers pad the name to 4 bytes. */
        unsigned stops = n16(&r);
        if (!stops) stops = n16(&r);
        if (stops < 2 || stops > IE_CURVE_MAX) return false;
        memset(a->v, 0, sizeof(float) * 24);
        a->npts = (int32_t)stops;
        for (unsigned i = 0; i < stops; i++) {
            a->px[i] = (float)n32(&r) / 4096;
            n32(&r);
            if (n16(&r) != 0) return false; /* only RGB colours */
            for (int c = 0; c < 3; c++) a->v[i * 3 + (unsigned)c] = (float)n16(&r) / 65535;
            n16(&r);
            n16(&r);
        }
    } else
        return false;
    if (r.bad) return false;
    *a = ie_adjust_clean(a);
    return true;
}

static void s16v(ie_buf *b, float v) { pd_w16(b, (unsigned)(int)lrintf(v)); }
static void f32v(ie_buf *b, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    pd_w32(b, u);
}

/* White balance multiplies light, which a curve for each channel says well. */
static void white_curves(const ie_adjust *a, ie_buf *out) {
    const float t = a->v[0], tint = a->v[1];
    float gain[3] = { powf(2, 0.5f * t), powf(2, -0.5f * tint), powf(2, -0.5f * t) };
    const float y = 0.2126f * gain[0] + 0.7152f * gain[1] + 0.0722f * gain[2];
    static const float AT[5] = { 0, 0.25f, 0.5f, 0.75f, 1 };
    pd_w8(out, 0);
    pd_w16(out, 1);
    pd_w32(out, 2 | 4 | 8); /* red, green and blue */
    for (int c = 0; c < 3; c++) {
        const float k = gain[c] / y;
        float x[6], v[6];
        int n = 0;
        for (int i = 0; i < 5; i++) {
            const float out_at = ie_linear_to_srgb(fminf(ie_srgb_to_linear(AT[i]) * k, 1));
            x[n] = AT[i];
            v[n++] = out_at;
            /* Where it reaches white, the curve has a corner. */
            if (k > 1 && i < 4 && ie_srgb_to_linear(AT[i + 1]) * k > 1 && out_at < 1) {
                const float top = ie_linear_to_srgb(1 / k);
                if (top > AT[i] + 0.01f && top < AT[i + 1] - 0.01f) {
                    x[n] = top;
                    v[n++] = 1;
                }
            }
        }
        pd_w16(out, (unsigned)n);
        for (int i = 0; i < n; i++) {
            pd_w16(out, (unsigned)lrintf(v[i] * 255));
            pd_w16(out, (unsigned)lrintf(x[i] * 255));
        }
    }
}

const char *psd_adjust_write(const ie_adjust *a, ie_buf *out) {
    switch (a->type) {
    case IE_ADJUST_BALANCE:
        for (int i = 0; i < 9; i++) s16v(out, a->v[i] * 100);
        pd_w8(out, a->v[9] > 0.5f);
        pd_w8(out, 0);
        return "blnc";
    case IE_ADJUST_EXPOSURE:
        pd_w16(out, 1);
        for (int i = 0; i < 3; i++) f32v(out, a->v[i]);
        pd_w16(out, 0);
        return "expA";
    case IE_ADJUST_VIBRANCE: {
        pd_w32(out, 16);
        pd_out o;
        pd_begin(&o, out, "null");
        pd_put_long(&o, "vibrance", lrintf(a->v[0] * 100));
        pd_put_long(&o, "Strt", lrintf(a->v[1] * 100));
        pd_end(&o);
        return "vibA";
    }
    case IE_ADJUST_MONO: {
        static const char *const HUES[6] = { "Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt" };
        pd_w32(out, 16);
        pd_out o;
        pd_begin(&o, out, "null");
        for (int i = 0; i < 6; i++) pd_put_long(&o, HUES[i], lrintf(a->v[i] * 100));
        pd_put_bool(&o, "useTint", a->v[7] > 0);
        /* A colour of that hue, as far from grey as the amount. */
        uint8_t c[4] = { 0 };
        const float h = a->v[6] / 60;
        for (int k = 0; k < 3; k++) {
            const float t = fmodf((float)((5 - 2 * k + 6) % 6) + h, 6);
            const float part = fmaxf(0, fminf(1, fminf(t, 4 - t)));
            c[k] = (uint8_t)lrintf(255 * (0.75f + a->v[7] * (0.25f - part)));
        }
        put_colour(&o, "tintColor", c);
        pd_end(&o);
        return "blwh";
    }
    case IE_ADJUST_FILTER:
        pd_w16(out, 2);
        pd_w16(out, 0); /* RGB */
        for (int i = 0; i < 3; i++) pd_w16(out, (unsigned)lrintf(a->v[i] * 65535));
        pd_w16(out, 0);
        pd_w32(out, (uint32_t)lrintf(a->v[3] * 100));
        pd_w8(out, a->v[4] > 0.5f);
        pd_w8(out, 0);
        pd_w16(out, 0);
        return "phfl";
    case IE_ADJUST_MIXER: {
        const bool mono = a->v[12] > 0.5f;
        pd_w16(out, 1);
        pd_w16(out, mono);
        for (int set = 0; set < 4; set++) {
            const bool used = mono ? set == 0 : set < 3;
            for (int k = 0; k < 3; k++) s16v(out, used ? a->v[set * 3 + k] * 100 : 0);
            s16v(out, set == 3 && !mono ? 100 : 0);
            s16v(out, used ? a->v[9 + set] * 100 : 0);
        }
        return "mixr";
    }
    case IE_ADJUST_SELECTIVE:
        pd_w16(out, 1);
        pd_w16(out, a->v[36] > 0.5f);
        for (int i = 0; i < 4; i++) pd_w16(out, 0);
        for (int i = 0; i < 36; i++) s16v(out, a->v[i] * 100);
        return "selc";
    case IE_ADJUST_GRADIENT: {
        const int n = a->npts;
        pd_w16(out, 1);
        pd_w8(out, a->v[24] > 0.5f);
        pd_w8(out, 0);
        pd_w32(out, 0); /* no name */
        pd_w16(out, (unsigned)n);
        for (int i = 0; i < n; i++) {
            pd_w32(out, (uint32_t)lrintf(a->px[i] * 4096));
            pd_w32(out, 50);
            pd_w16(out, 0); /* RGB */
            for (int c = 0; c < 3; c++) pd_w16(out, (unsigned)lrintf(a->v[i * 3 + c] * 65535));
            pd_w16(out, 0);
            pd_w16(out, 0);
        }
        pd_w16(out, 2); /* solid from end to end */
        for (int i = 0; i < 2; i++) {
            pd_w32(out, (uint32_t)i * 4096);
            pd_w32(out, 50);
            pd_w16(out, 255);
        }
        pd_w16(out, 2);
        pd_w16(out, 4096); /* smoothness */
        pd_w16(out, 32);
        pd_w16(out, 0); /* not noise */
        pd_w32(out, 0);
        pd_w16(out, 0);
        pd_w16(out, 0);
        pd_w32(out, 4096);
        pd_w16(out, 3); /* RGB */
        for (int i = 0; i < 4; i++) pd_w16(out, 0);
        for (int i = 0; i < 4; i++) pd_w16(out, 0x8000);
        pd_w16(out, 0);
        return "grdm";
    }
    case IE_ADJUST_WHITE: white_curves(a, out); return "curv";
    default: return NULL;
    }
}
