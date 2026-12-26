/* SPDX-License-Identifier: MIT */
/* ICC colour profiles, with the arithmetic done by Little CMS. */
#include "ie/ie_colour.h"

#include "icc_data.h"
#include "ie/ie_composite.h"

#include <lcms2.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#  include <intrin.h>
#  define REF_ADD(p, v) (_InterlockedExchangeAdd((volatile long *)(p), (v)) + (v))
#else
#  define REF_ADD(p, v) __atomic_add_fetch((p), (v), __ATOMIC_ACQ_REL)
#endif

struct ie_profile {
    long refs;
    ie_profile_kind kind;
    bool srgb; /* as good as */
    char name[128];
    size_t len;
    uint8_t *icc;
};

struct ie_convert {
    cmsContext cms;
    cmsHTRANSFORM t;
    size_t numbers_in, numbers_out; /* per pixel */
    bool clean;                     /* floats, to be kept within limits */
    bool wide;                      /* 8 bits on either side, but more of them on the way */
    bool opaque;                    /* RGB from colours without alpha */
    ie_format from, to, mid_in, mid_out;
};

/* ---- opening and naming ---- */

static void quiet(cmsContext c, cmsUInt32Number code, const char *text) {
    (void)c;
    (void)code;
    (void)text;
}

static cmsContext new_context(void) {
    cmsContext c = cmsCreateContext(NULL, NULL);
    if (c) cmsSetLogErrorHandlerTHR(c, quiet);
    return c;
}

static cmsHPROFILE open_in(cmsContext c, const ie_profile *p) {
    return p ? cmsOpenProfileFromMemTHR(c, p->icc, (cmsUInt32Number)p->len) : cmsCreate_sRGBProfileTHR(c);
}

static ie_convert *convert_make(const ie_profile *from, ie_format from_fmt, const ie_profile *proof,
                                const ie_profile *to, ie_format to_fmt, ie_intent intent, bool black_point, bool warn,
                                bool trial);

/* Quick to make and slow to run. */
static ie_convert *trial_run(const ie_profile *p) {
    return convert_make(p, IE_FMT_RGBA16, NULL, NULL, IE_FMT_RGBA16, IE_INTENT_RELATIVE, false, false, true);
}

/* Do these numbers mean the same as in sRGB, for the eye? */
static bool like_srgb(const ie_profile *p) {
    const bool grey = p->kind == IE_PROFILE_GREY;
    if (!grey && p->kind != IE_PROFILE_RGB) return false;
    uint16_t in[125 * 4], out[125 * 4], one[125];
    for (int i = 0; i < 125; i++) {
        const int v[3] = { grey ? i * 2 : i % 5 * 62, grey ? i * 2 : i / 5 % 5 * 62, grey ? i * 2 : i / 25 * 62 };
        for (int k = 0; k < 3; k++) in[i * 4 + k] = (uint16_t)(v[k] * 65535 / 248);
        in[i * 4 + 3] = 65535;
        one[i] = in[i * 4];
    }
    ie_convert *c = trial_run(p);
    if (!c) return false;
    ie_convert_row(c, out, grey ? one : in, 125);
    ie_convert_free(c);
    for (int i = 0; i < 125; i++)
        for (int k = 0; k < 3; k++)
            if (abs(out[i * 4 + k] - in[i * 4 + k]) > 400) return false; /* 1.5 steps of 8 bits */
    return true;
}

/* The caller may change neither the bytes nor what they mean from here on. */
static ie_profile *profile_make(cmsContext c, cmsHPROFILE h, uint8_t *icc, size_t len) {
    ie_profile *p = (ie_profile *)calloc(1, sizeof *p);
    bool ok = p && h && icc;
    if (ok) {
        p->refs = 1;
        p->icc = icc;
        p->len = len;
        switch (cmsGetColorSpace(h)) {
        case cmsSigRgbData: p->kind = IE_PROFILE_RGB; break;
        case cmsSigGrayData: p->kind = IE_PROFILE_GREY; break;
        case cmsSigCmykData: p->kind = IE_PROFILE_CMYK; break;
        case cmsSigLabData: p->kind = IE_PROFILE_LAB; break;
        default: ok = false;
        }
        const cmsProfileClassSignature what = cmsGetDeviceClass(h);
        ok = ok && what != cmsSigLinkClass && what != cmsSigNamedColorClass;
        const cmsUInt32Number n = cmsGetProfileInfoUTF8(h, cmsInfoDescription, "en", "US", p->name, sizeof p->name);
        p->name[n < sizeof p->name ? n : sizeof p->name - 1] = 0;
        if (!p->name[0]) memcpy(p->name, "Unnamed profile", 16);
    }
    /* Try it now, so that nothing can go wrong later. */
    if (ok) {
        ie_convert *t = trial_run(p);
        ok = t != NULL;
        ie_convert_free(t);
    }
    if (ok) p->srgb = like_srgb(p);
    if (h) cmsCloseProfile(h);
    if (c) cmsDeleteContext(c);
    if (ok) return p;
    free(p);
    free(icc);
    return NULL;
}

ie_profile *ie_profile_from_bytes(const void *icc, size_t len) {
    if (!icc || len < 128 || len > 64u * 1024 * 1024) return NULL;
    cmsContext c = new_context();
    uint8_t *own = (uint8_t *)malloc(len);
    if (own) memcpy(own, icc, len);
    return profile_make(c, c && own ? cmsOpenProfileFromMemTHR(c, own, (cmsUInt32Number)len) : NULL, own, len);
}

/* Turns a profile that was just made into bytes, always the same ones. */
static ie_profile *profile_save(cmsContext c, cmsHPROFILE h) {
    cmsUInt32Number n = 0;
    uint8_t *own = h && cmsSaveProfileToMem(h, NULL, &n) && n >= 128 ? (uint8_t *)malloc(n) : NULL;
    if (own && !cmsSaveProfileToMem(h, own, &n)) {
        free(own);
        own = NULL;
    }
    static const uint8_t DAY[12] = { 0x07, 0xEA, 0, 1, 0, 1 }; /* not the time it is now */
    if (own) memcpy(own + 24, DAY, 12);
    if (h) cmsCloseProfile(h);
    h = own ? cmsOpenProfileFromMemTHR(c, own, n) : NULL;
    return profile_make(c, h, own, n);
}

static void set_name(cmsContext c, cmsHPROFILE h, const char *name) {
    cmsMLU *m = cmsMLUalloc(c, 1);
    if (m && cmsMLUsetASCII(m, "en", "US", name)) cmsWriteTag(h, cmsSigProfileDescriptionTag, m);
    cmsMLUfree(m);
}

/* The curve of sRGB goes on below 0 and above 1, as in a parametric curve of type 4. */
static cmsToneCurve *curve_of(cmsContext c, int kind) {
    static const double SRGB[5] = { 2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045 },
                        FILM[5] = { 1 / 0.45, 1 / 1.09929682680944, 0.09929682680944 / 1.09929682680944, 1 / 4.5,
                                    0.08124285829863151 };
    if (kind == 0) return cmsBuildGamma(c, 1.0);
    if (kind == 1) return cmsBuildParametricToneCurve(c, 4, SRGB);
    if (kind == 2) return cmsBuildParametricToneCurve(c, 4, FILM);
    return cmsBuildGamma(c, kind == 3 ? 563.0 / 256.0 : 1.8);
}

static ie_profile *rgb_make(const float xy[8], int curve, const char *name) {
    cmsContext c = new_context();
    if (!c) return NULL;
    const cmsCIExyY white = { (double)xy[6], (double)xy[7], 1 };
    const cmsCIExyYTRIPLE p = { { (double)xy[0], (double)xy[1], 1 },
                                { (double)xy[2], (double)xy[3], 1 },
                                { (double)xy[4], (double)xy[5], 1 } };
    cmsToneCurve *t = curve_of(c, curve), *all[3] = { t, t, t };
    cmsHPROFILE h = t ? cmsCreateRGBProfileTHR(c, &white, &p, all) : NULL;
    cmsFreeToneCurve(t);
    if (h) set_name(c, h, name);
    return profile_save(c, h);
}

ie_profile *ie_profile_from_primaries(const float xy[8], bool linear, const char *name) {
    for (int i = 0; i < 8; i++)
        if (!(fabsf(xy[i]) < 4.0f)) return NULL;
    if (!(xy[7] > 0.01f)) return NULL;
    return rgb_make(xy, linear ? 0 : 1, name);
}

ie_profile *ie_profile_builtin(ie_profile_id id) {
#define D65 0.3127f, 0.3290f
    static const float SRGB[8] = { 0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, D65 },
                       P3[8] = { 0.680f, 0.320f, 0.265f, 0.690f, 0.150f, 0.060f, D65 },
                       ADOBE[8] = { 0.64f, 0.33f, 0.21f, 0.71f, 0.15f, 0.06f, D65 },
                       R2020[8] = { 0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, D65 },
                       ROMM[8] = { 0.7347f, 0.2653f, 0.1596f, 0.8404f, 0.0366f, 0.0001f, 0.3457f, 0.3585f };
#undef D65
    switch (id) {
    case IE_PROFILE_SRGB: return rgb_make(SRGB, 1, "sRGB");
    case IE_PROFILE_DISPLAY_P3: return rgb_make(P3, 1, "Display P3");
    case IE_PROFILE_ADOBE_RGB: return rgb_make(ADOBE, 3, "Compatible with Adobe RGB (1998)");
    case IE_PROFILE_REC2020: return rgb_make(R2020, 2, "Rec. 2020");
    case IE_PROFILE_PROPHOTO: return rgb_make(ROMM, 4, "ProPhoto (ROMM RGB)");
    case IE_PROFILE_CMYK_EUROPE:
    case IE_PROFILE_CMYK_US: {
        const bool us = id == IE_PROFILE_CMYK_US;
        ie_profile *p = us ? ie_profile_from_bytes(icc_gracol, icc_gracol_size)
                           : ie_profile_from_bytes(icc_fogra39, icc_fogra39_size);
        if (p)
            snprintf(p->name, sizeof p->name, "%s",
                     us ? "Coated paper, US (GRACoL)" : "Coated paper, Europe (FOGRA39)");
        return p;
    }
    case IE_PROFILE_LAB_D50: {
        cmsContext c = new_context();
        cmsHPROFILE h = c ? cmsCreateLab4ProfileTHR(c, NULL) : NULL;
        if (h) set_name(c, h, "Lab (D50)");
        return profile_save(c, h);
    }
    case IE_PROFILE_ID_COUNT:
    default: return NULL;
    }
}

ie_profile *ie_profile_with_curve(const ie_profile *p, bool linear) {
    static const char LINEAR[] = " (linear)";
    static const cmsTagSignature KEEP[] = { cmsSigRedColorantTag, cmsSigGreenColorantTag, cmsSigBlueColorantTag,
                                            cmsSigMediaWhitePointTag, cmsSigChromaticAdaptationTag };
    if (p && p->kind != IE_PROFILE_RGB) return NULL;
    cmsContext c = new_context();
    cmsHPROFILE from = c ? open_in(c, p) : NULL;
    if (!from || !cmsIsMatrixShaper(from)) {
        if (from) cmsCloseProfile(from);
        if (c) cmsDeleteContext(c);
        return NULL;
    }
    cmsHPROFILE h = cmsCreateProfilePlaceholder(c);
    cmsToneCurve *t = curve_of(c, linear ? 0 : 1);
    bool ok = h && t;
    if (ok) {
        cmsSetProfileVersion(h, 4.4);
        cmsSetDeviceClass(h, cmsSigDisplayClass);
        cmsSetColorSpace(h, cmsSigRgbData);
        cmsSetPCS(h, cmsSigXYZData);
        for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) {
            const void *v = cmsReadTag(from, KEEP[i]);
            if (v) ok = cmsWriteTag(h, KEEP[i], v) && ok;
        }
        ok = ok && cmsWriteTag(h, cmsSigRedTRCTag, t) && cmsLinkTag(h, cmsSigGreenTRCTag, cmsSigRedTRCTag) &&
             cmsLinkTag(h, cmsSigBlueTRCTag, cmsSigRedTRCTag);
        char name[160];
        snprintf(name, sizeof name, "%s", ie_profile_name(p));
        const size_t n = strlen(name), k = sizeof LINEAR - 1;
        const bool has = n > k && !strcmp(name + n - k, LINEAR);
        if (linear && !has) snprintf(name + n, sizeof name - n, "%s", LINEAR);
        if (!linear && has) name[n - k] = 0;
        set_name(c, h, name);
    }
    cmsFreeToneCurve(t);
    /* Display P3 is the one with this curve that people know; let it be itself again. */
    ie_profile *known = ok && !linear ? ie_profile_builtin(IE_PROFILE_DISPLAY_P3) : NULL;
    cmsHPROFILE k = known ? open_in(c, known) : NULL;
    bool same = k != NULL;
    for (size_t i = 0; same && i < 3; i++) {
        const cmsCIEXYZ *a = (const cmsCIEXYZ *)cmsReadTag(from, KEEP[i]),
                        *b = (const cmsCIEXYZ *)cmsReadTag(k, KEEP[i]);
        same = a && b && fabs(a->X - b->X) < 1e-4 && fabs(a->Y - b->Y) < 1e-4 && fabs(a->Z - b->Z) < 1e-4;
    }
    if (k) cmsCloseProfile(k);
    if (same) {
        cmsCloseProfile(h);
        cmsCloseProfile(from);
        cmsDeleteContext(c);
        return known;
    }
    ie_profile_unref(known);
    cmsCloseProfile(from);
    if (!ok) {
        if (h) cmsCloseProfile(h);
        h = NULL;
    }
    return profile_save(c, h);
}

bool ie_profile_is_linear(const ie_profile *p) {
    static const cmsTagSignature TRC[3] = { cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag };
    if (!p || p->kind != IE_PROFILE_RGB) return false;
    cmsContext c = new_context();
    cmsHPROFILE h = c ? open_in(c, p) : NULL;
    bool yes = h && cmsIsMatrixShaper(h);
    for (int i = 0; yes && i < 3; i++) {
        const cmsToneCurve *t = (const cmsToneCurve *)cmsReadTag(h, TRC[i]);
        yes = t && cmsIsToneCurveLinear(t);
    }
    if (h) cmsCloseProfile(h);
    if (c) cmsDeleteContext(c);
    return yes;
}

ie_profile *ie_profile_ref(const ie_profile *p) {
    ie_profile *q = (ie_profile *)(uintptr_t)p;
    if (q) (void)REF_ADD(&q->refs, 1);
    return q;
}

void ie_profile_unref(ie_profile *p) {
    if (!p || REF_ADD(&p->refs, -1) > 0) return;
    free(p->icc);
    free(p);
}

const char *ie_profile_name(const ie_profile *p) { return p ? p->name : "sRGB"; }
ie_profile_kind ie_profile_kind_of(const ie_profile *p) { return p ? p->kind : IE_PROFILE_RGB; }
bool ie_profile_is_srgb(const ie_profile *p) { return !p || p->srgb; }
const void *ie_profile_bytes(const ie_profile *p, size_t *len) {
    *len = p ? p->len : 0;
    return p ? p->icc : NULL;
}
bool ie_profile_same(const ie_profile *a, const ie_profile *b) {
    if (a == b) return true;
    return a && b && a->len == b->len && !memcmp(a->icc, b->icc, a->len);
}

/* ---- converting ---- */

static cmsUInt32Number layout(const ie_profile *p, ie_format fmt, size_t *numbers) {
    const ie_profile_kind k = ie_profile_kind_of(p);
    if (k == IE_PROFILE_RGB) {
        *numbers = 4;
        return fmt == IE_FMT_RGBA32F ? TYPE_RGBA_FLT : fmt == IE_FMT_RGBA16 ? TYPE_RGBA_16 : TYPE_RGBA_8;
    }
    const bool deep = fmt == IE_FMT_RGBA16;
    if (fmt == IE_FMT_RGBA32F) return 0;
    *numbers = k == IE_PROFILE_GREY ? 1 : k == IE_PROFILE_CMYK ? 4 : 3;
    if (k == IE_PROFILE_GREY) return deep ? TYPE_GRAY_16 : TYPE_GRAY_8;
    if (k == IE_PROFILE_CMYK) return deep ? TYPE_CMYK_16 : TYPE_CMYK_8;
    return deep ? TYPE_Lab_16 : TYPE_Lab_8;
}

static cmsUInt32Number flags_for(const ie_profile *a, const ie_profile *b, ie_format fmt, bool black_point) {
    cmsUInt32Number f = cmsFLAGS_NOCACHE | (black_point ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0);
    if (ie_profile_kind_of(a) == IE_PROFILE_RGB && ie_profile_kind_of(b) == IE_PROFILE_RGB) f |= cmsFLAGS_COPY_ALPHA;
    /* Tables made in advance would cut off what lies outside 0..1. */
    return f | (fmt == IE_FMT_RGBA32F ? cmsFLAGS_NOOPTIMIZE : cmsFLAGS_HIGHRESPRECALC);
}

static ie_convert *convert_make(const ie_profile *from, ie_format from_fmt, const ie_profile *proof,
                                const ie_profile *to, ie_format to_fmt, ie_intent intent, bool black_point, bool warn,
                                bool trial) {
    static const cmsUInt32Number INTENT[IE_INTENT_COUNT] = { INTENT_PERCEPTUAL, INTENT_RELATIVE_COLORIMETRIC,
                                                             INTENT_SATURATION, INTENT_ABSOLUTE_COLORIMETRIC };
    if ((unsigned)intent >= IE_INTENT_COUNT) return NULL;
    ie_convert *c = (ie_convert *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->cms = new_context();
    /* The fast way for 8 bits is wrong by up to six steps in dark colours, and 20 for Lab. */
    c->wide = from_fmt == IE_FMT_RGBA8 || to_fmt == IE_FMT_RGBA8;
    c->opaque = ie_profile_kind_of(from) != IE_PROFILE_RGB && ie_profile_kind_of(to) == IE_PROFILE_RGB;
    c->from = from_fmt;
    c->to = to_fmt;
    if (c->wide && from_fmt == IE_FMT_RGBA8) from_fmt = to_fmt == IE_FMT_RGBA32F ? to_fmt : IE_FMT_RGBA16;
    if (c->wide && to_fmt == IE_FMT_RGBA8) to_fmt = from_fmt == IE_FMT_RGBA32F ? from_fmt : IE_FMT_RGBA16;
    c->mid_in = from_fmt;
    c->mid_out = to_fmt;
    const cmsUInt32Number tin = layout(from, from_fmt, &c->numbers_in), tout = layout(to, to_fmt, &c->numbers_out);
    cmsHPROFILE a = c->cms ? open_in(c->cms, from) : NULL, b = c->cms ? open_in(c->cms, to) : NULL,
                p = proof && c->cms ? open_in(c->cms, proof) : NULL;
    if (a && b && tin && tout && (p || !proof)) {
        const cmsUInt32Number f = flags_for(from, to, to_fmt == IE_FMT_RGBA32F ? to_fmt : from_fmt, black_point) |
                                  (trial ? cmsFLAGS_NOOPTIMIZE : 0);
        if (p) {
            static const cmsUInt16Number GREY[cmsMAXCHANNELS] = { 0x8000, 0x8000, 0x8000 };
            cmsSetAlarmCodesTHR(c->cms, GREY);
            /* From the printed picture to the screen, only the paper's tint is a matter of choice. */
            const cmsUInt32Number back = intent == IE_INTENT_ABSOLUTE ? INTENT_ABSOLUTE_COLORIMETRIC
                                                                      : INTENT_RELATIVE_COLORIMETRIC;
            c->t = cmsCreateProofingTransformTHR(c->cms, a, tin, b, tout, p, INTENT[intent], back,
                                                 f | cmsFLAGS_SOFTPROOFING | (warn ? cmsFLAGS_GAMUTCHECK : 0));
        } else
            c->t = cmsCreateTransformTHR(c->cms, a, tin, b, tout, INTENT[intent], f);
    }
    if (a) cmsCloseProfile(a);
    if (b) cmsCloseProfile(b);
    if (p) cmsCloseProfile(p);
    c->clean = c->to == IE_FMT_RGBA32F;
    if (c->t) return c;
    ie_convert_free(c);
    return NULL;
}

ie_convert *ie_convert_new(const ie_profile *from, ie_format from_fmt, const ie_profile *to, ie_format to_fmt,
                           ie_intent intent, bool black_point) {
    return convert_make(from, from_fmt, NULL, to, to_fmt, intent, black_point, false, false);
}

ie_convert *ie_convert_new_proof(const ie_profile *from, const ie_profile *proof, const ie_profile *to,
                                 ie_intent intent, bool black_point, bool warn, ie_format fmt) {
    return convert_make(from, fmt, proof, to, fmt, intent, black_point, warn && proof, false);
}

/* As ie_rgba_convert, but also for pixels of 1 or 3 numbers. */
static void change_depth(size_t numbers, ie_format to, void *dst, ie_format from, const void *src, size_t n) {
    if (numbers == 4) {
        ie_rgba_convert(to, dst, from, src, n);
        return;
    }
    n *= numbers;
    if (to == from)
        memcpy(dst, src, n * (ie_format_bpp(to) / 4));
    else if (to == IE_FMT_RGBA16)
        for (size_t i = 0; i < n; i++) ((uint16_t *)dst)[i] = (uint16_t)(((const uint8_t *)src)[i] * 257);
    else
        for (size_t i = 0; i < n; i++) ((uint8_t *)dst)[i] = (uint8_t)((((const uint16_t *)src)[i] + 128) / 257);
}

void ie_convert_row(const ie_convert *c, void *dst, const void *src, size_t n) {
    if (c->wide) {
        uint8_t *to = (uint8_t *)dst;
        float a[256 * 4], b[256 * 4]; /* any format fits */
        for (size_t k, left = n; left; left -= k) {
            k = left < 256 ? left : 256;
            change_depth(c->numbers_in, c->mid_in, a, c->from, src, k);
            cmsDoTransform(c->t, a, b, (cmsUInt32Number)k);
            change_depth(c->numbers_out, c->to, to, c->mid_out, b, k);
            src = (const uint8_t *)src + k * c->numbers_in * (ie_format_bpp(c->from) / 4);
            to += k * c->numbers_out * (ie_format_bpp(c->to) / 4);
        }
    } else
        cmsDoTransform(c->t, src, dst, (cmsUInt32Number)n);
    for (size_t i = 0; c->opaque && i < n; i++)
        if (c->to == IE_FMT_RGBA8)
            ((uint8_t *)dst)[i * 4 + 3] = 255;
        else
            ((uint16_t *)dst)[i * 4 + 3] = 65535;
    if (!c->clean) return;
    float *o = (float *)dst;
    for (size_t i = 0; i < n * 4; i++) o[i] = o[i] > -IE_F32_MOST ? (o[i] < IE_F32_MOST ? o[i] : IE_F32_MOST) : 0.0f;
}

void ie_convert_free(ie_convert *c) {
    if (!c) return;
    if (c->t) cmsDeleteTransform(c->t);
    if (c->cms) cmsDeleteContext(c->cms);
    free(c);
}
