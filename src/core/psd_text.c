/* SPDX-License-Identifier: MIT */
/* Type layers. The "TySh" block and its descriptors are in Adobe's published
 * "Photoshop File Formats Specification"; the engine data inside is not, and
 * its names follow the MIT-licensed ag-psd. */
#include "psd_int.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double be64(const uint8_t *p) {
    uint64_t u = 0;
    for (int i = 0; i < 8; i++) u = u << 8 | p[i];
    double f;
    memcpy(&f, &u, 8);
    return f - f == 0 ? f : 0;
}

static float within(double v, double lo, double hi) { return (float)(!(v >= lo) ? lo : v > hi ? hi : v); }

/* One style run of the engine data: its own values over the normal sheet. */
static const pd_node *sheet_value(const pd_node *run, const pd_node *normal, const char *key) {
    const pd_node *v = pd_get(run, key);
    return v ? v : pd_get(normal, key);
}
static double sheet_num(const pd_node *run, const pd_node *normal, const char *key, double def) {
    const pd_node *v = sheet_value(run, normal, key);
    return v && !v->child && !v->str ? v->num : def;
}

typedef struct run_style {
    ie_text_style st;
    double line;
    bool rough;
} run_style;

static void read_style(const pd_node *s, const pd_node *normal, const pd_node *fonts, double scale, ie_text *t,
                       run_style *out) {
    memset(out, 0, sizeof *out);
    const double size = sheet_num(s, normal, "FontSize", 12);
    out->st.size = within(size * scale, 1, 4000);
    out->st.spacing = within(sheet_num(s, normal, "Tracking", 0), -10000, 10000);
    out->st.baseline = within(sheet_num(s, normal, "BaselineShift", 0) * scale, -1e5, 1e5);
    const pd_node *colour = sheet_value(s, normal, "FillColor/Values");
    for (int c = 0; c < 3; c++) {
        char at[2] = { (char)('1' + c), 0 }; /* the first is alpha */
        out->st.rgb[c] = (uint8_t)(within(pd_num(colour, at, 0), 0, 1) * 255 + 0.5f);
    }
    if (sheet_num(s, normal, "FauxBold", 0) != 0) out->st.flags |= IE_TEXT_BOLD;
    if (sheet_num(s, normal, "FauxItalic", 0) != 0) out->st.flags |= IE_TEXT_ITALIC;
    if (sheet_num(s, normal, "Underline", 0) != 0) out->st.flags |= IE_TEXT_UNDERLINE;
    if (sheet_num(s, normal, "Strikethrough", 0) != 0) out->st.flags |= IE_TEXT_STRIKE;
    const long font = (long)sheet_num(s, normal, "Font", 0);
    char at[24];
    snprintf(at, sizeof at, "%ld/Name", font >= 0 && font < 100000 ? font : 0);
    const char *name = pd_str(fonts, at);
    if (!t->font[0]) snprintf(t->font, sizeof t->font, "%s", name);
    if (name[0] && strcmp(name, t->font)) {
        const int k = ie_text_font(t, name);
        if (k >= 0)
            out->st.font = (uint8_t)k;
        else
            out->rough = true;
    }
    /* Auto leading is this editor's 1; a set one counts from the usual 1.2. */
    out->line = 1;
    if (sheet_num(s, normal, "AutoLeading", 1) == 0 && size > 0)
        out->line = sheet_num(s, normal, "Leading", size * 1.2) / (size * 1.2);
    if (fabs(sheet_num(s, normal, "HorizontalScale", 1) - 1) > 0.01 ||
        fabs(sheet_num(s, normal, "VerticalScale", 1) - 1) > 0.01 || sheet_num(s, normal, "FontCaps", 0) != 0 ||
        sheet_num(s, normal, "FontBaseline", 0) != 0 || sheet_num(s, normal, "StrokeFlag", 0) != 0)
        out->rough = true;
}

/* The text with \n for both kinds of line end, without the one that engine data
 * ends with. False when it does not fit. */
static bool read_string(const char *s, char *out, size_t cap) {
    size_t n = strlen(s);
    if (n && (s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    if (n >= cap) return false;
    for (size_t i = 0; i < n; i++) out[i] = s[i] == '\r' || s[i] == 3 ? '\n' : s[i];
    out[n] = 0;
    return true;
}

static bool same_style(const ie_text_style *a, const ie_text_style *b) {
    return a->size == b->size && a->spacing == b->spacing && a->baseline == b->baseline &&
           !memcmp(a->rgb, b->rgb, 3) && a->flags == b->flags && a->font == b->font;
}

static bool read_engine(const pd_node *e, double scale, ie_text *t, const char **why, bool *rough) {
    const pd_node *dict = pd_get(e, "EngineDict"), *res = pd_get(e, "ResourceDict");
    if (!res) res = pd_get(e, "DocumentResources");
    const char *text = pd_str(dict, "Editor/Text");
    if (!dict || !res) {
        *why = "damaged text";
        return false;
    }
    if (!read_string(text, t->text, sizeof t->text)) {
        *why = "a very long text";
        return false;
    }
    const long which = (long)pd_num(res, "TheNormalStyleSheet", 0);
    char path[64];
    snprintf(path, sizeof path, "StyleSheetSet/%ld/StyleSheetData", which >= 0 && which < 1000 ? which : 0);
    const pd_node *normal = pd_get(res, path), *fonts = pd_get(res, "FontSet");

    const pd_node *run = pd_get(dict, "StyleRun/RunArray"), *len = pd_get(dict, "StyleRun/RunLengthArray");
    run = run ? run->child : NULL;
    len = len ? len->child : NULL;
    size_t at = 0, bytes = strlen(t->text);
    run_style first;
    read_style(run ? pd_get(run, "StyleSheet/StyleSheetData") : NULL, normal, fonts, scale, t, &first);
    t->size = first.st.size;
    t->spacing = first.st.spacing;
    t->baseline = first.st.baseline;
    t->flags = first.st.flags;
    memcpy(t->rgb, first.st.rgb, 3);
    t->line = within(first.line, 0.1, 10);
    *rough |= first.rough;
    ie_text_style last = first.st;
    int nruns = 0;
    t->runs[0].start = 0;
    t->runs[0].style = first.st;
    for (; run && len && at < bytes; run = run->next, len = len->next) {
        run_style r;
        read_style(pd_get(run, "StyleSheet/StyleSheetData"), normal, fonts, scale, t, &r);
        *rough |= r.rough;
        if (nruns && !same_style(&r.st, &last)) {
            if (nruns >= IE_TEXT_MAX_RUNS) {
                *rough = true;
                break;
            }
            t->runs[nruns].start = (uint16_t)at;
            t->runs[nruns].style = r.st;
            nruns++;
            last = r.st;
        } else if (!nruns) {
            nruns = 1;
            last = r.st;
        }
        /* Lengths count UTF-16 units; runs here count bytes. */
        for (long units = (long)len->num; units > 0 && at < bytes;) {
            const char *s = t->text + at;
            const uint32_t c = pd_utf8_next(&s);
            units -= c >= 0x10000 ? 2 : 1;
            at = (size_t)(s - t->text);
        }
    }
    t->nruns = nruns > 1 ? nruns : 0;

    const pd_node *para = pd_get(dict, "ParagraphRun/RunArray");
    const int just = (int)pd_num(para, "0/ParagraphSheet/Properties/Justification", 0);
    t->align = just == 1 ? IE_ALIGN_RIGHT : just == 2 ? IE_ALIGN_CENTRE : just >= 3 ? IE_ALIGN_JUSTIFY : IE_ALIGN_LEFT;
    for (const pd_node *p = para ? para->child : NULL; p; p = p->next)
        if ((int)pd_num(p, "ParagraphSheet/Properties/Justification", 0) != just) *rough = true;
    t->paragraph = within(pd_num(para, "0/ParagraphSheet/Properties/SpaceAfter", 0) * scale, -1e5, 1e5);
    return true;
}

bool psd_text_read(const uint8_t *p, size_t n, ie_text *t, const char **why, bool *rough) {
    *why = "damaged text";
    *rough = false;
    memset(t, 0, sizeof *t);
    if (n < 2 + 48 + 2 + 4) return false;
    double m[6];
    for (int i = 0; i < 6; i++) m[i] = be64(p + 2 + i * 8);
    size_t at = 2 + 48 + 2 + 4, used = 0;
    pd_node *d = pd_parse(p + at, n - at, &used);
    if (!d) return false;
    at += used;
    pd_node *warp = n - at > 6 ? pd_parse(p + at + 6, n - at - 6, NULL) : NULL;
    bool ok = false;
    const pd_node *data = pd_get(d, "EngineData");
    pd_node *e = data && data->data ? pd_parse_engine(data->data, data->len) : NULL;
    const double shape = pd_num(e, "EngineDict/Rendered/Shapes/Children/0/ShapeType", 0);
    const char *style = pd_str(warp, "warpStyle"), *way = pd_str(d, "Ornt");
    if (style[0] && strcmp(style, "warpNone"))
        *why = "warped text";
    else if (!strcmp(way, "Vrtc"))
        *why = "vertical text";
    else if (pd_get(d, "textPath") || (shape != 0 && shape != 1))
        *why = "text on a path";
    else if (e) {
        /* x' = xx x + yx y + tx, y' = xy x + yy y + ty */
        const double a = m[0], c = m[1], b = m[2], dd = m[3];
        const bool plain = fabs(b) < 1e-4 && fabs(c) < 1e-4 && a > 0 && fabs(a - dd) < 1e-4;
        const double scale = plain ? a : 1;
        ok = read_engine(e, scale, t, why, rough);
        double x = 0, y = 0;
        const char *cookie = "EngineDict/Rendered/Shapes/Children/0/Cookie/Photoshop";
        const pd_node *ps = pd_get(e, cookie);
        if (shape == 1) {
            x = pd_num(ps, "BoxBounds/0", 0);
            y = pd_num(ps, "BoxBounds/1", 0);
            t->box_w = within((pd_num(ps, "BoxBounds/2", 0) - x) * scale, 0, 1e6);
            t->box_h = within((pd_num(ps, "BoxBounds/3", 0) - y) * scale, 0, 1e6);
        }
        t->x = a * x + b * y + m[4];
        t->y = c * x + dd * y + m[5];
        if (!plain) {
            const double k[4] = { a, b, c, dd };
            for (int i = 0; i < 4; i++) t->m[i] = within(k[i], -999, 999);
        }
        if (!(fabs(t->x) < 1e6) || !(fabs(t->y) < 1e6)) ok = false;
    }
    pd_free(e);
    pd_free(warp);
    pd_free(d);
    return ok;
}

/* ---- writing ---- */

static void put(ie_buf *b, const char *fmt, ...) {
    char s[256];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof s)
        b->failed = true;
    else
        ie_buf_append(b, s, (size_t)n);
}
/* A number, with a point whatever the locale says. */
static void put_num(ie_buf *b, double v) {
    if (!(fabs(v) < 1e12)) v = 0;
    const long long k = llround(fabs(v) * 100000);
    put(b, "%s%lld.%05lld", v < 0 && k ? "-" : "", k / 100000, k % 100000);
}
static void put_nums(ie_buf *b, const char *name, const double *v, int n) {
    put(b, "/%s [", name);
    for (int i = 0; i < n; i++) {
        put(b, " ");
        put_num(b, v[i]);
    }
    put(b, " ]\n");
}
static void put_byte(ie_buf *b, unsigned v) {
    if (v == '(' || v == ')' || v == '\\') pd_w8(b, '\\');
    pd_w8(b, v);
}
/* (text) in UTF-16, lines ending in \r; `end` adds one more. */
static void put_string(ie_buf *b, const char *s, bool end) {
    ie_buf_append(b, "(\xFE\xFF", 3);
    for (;;) {
        uint32_t c = pd_utf8_next(&s);
        const bool last = !c;
        if (last && !end) break;
        if (last || c == '\n') c = '\r';
        if (c >= 0x10000) {
            c -= 0x10000;
            const unsigned hi = 0xD800 | (c >> 10 & 1023), lo = 0xDC00 | (c & 1023);
            put_byte(b, hi >> 8);
            put_byte(b, hi & 255);
            put_byte(b, lo >> 8);
            put_byte(b, lo & 255);
        } else {
            put_byte(b, c >> 8);
            put_byte(b, c & 255);
        }
        if (last) break;
    }
    put(b, ")");
}

/* The name PSD wants has no spaces. */
static void font_name(ie_buf *b, const ie_text *t, int font) {
    const char *from = ie_text_font_name(t, font);
    char s[256];
    size_t k = 0;
    for (const char *c = from; *c && k < sizeof s - 1; c++)
        if (*c != ' ') s[k++] = *c;
    s[k] = 0;
    put_string(b, k ? s : "ArialMT", false);
}

static void style_sheet(ie_buf *b, const ie_text_style *s, double line) {
    put(b, "/StyleSheetData <<\n/Font %d\n/FontSize ", s->font);
    put_num(b, s->size);
    put(b, "\n/FauxBold %s\n/FauxItalic %s\n", s->flags & IE_TEXT_BOLD ? "true" : "false",
        s->flags & IE_TEXT_ITALIC ? "true" : "false");
    put(b, "/Underline %s\n/Strikethrough %s\n", s->flags & IE_TEXT_UNDERLINE ? "true" : "false",
        s->flags & IE_TEXT_STRIKE ? "true" : "false");
    const bool autoline = fabs(line - 1) < 1e-4;
    put(b, "/AutoLeading %s\n", autoline ? "true" : "false");
    if (!autoline) {
        put(b, "/Leading ");
        put_num(b, line * 1.2 * s->size);
        put(b, "\n");
    }
    put(b, "/Tracking %ld\n/BaselineShift ", lround(s->spacing));
    put_num(b, s->baseline);
    const double v[4] = { 1, s->rgb[0] / 255.0, s->rgb[1] / 255.0, s->rgb[2] / 255.0 };
    put(b, "\n/FillColor << /Type 1\n");
    put_nums(b, "Values", v, 4);
    put(b, ">>\n>>\n");
}

static long units_of(const char *s, size_t from, size_t to) {
    long n = 0;
    for (const char *p = s + from; p < s + to;) {
        const uint32_t c = pd_utf8_next(&p);
        if (!c) break;
        n += c >= 0x10000 ? 2 : 1;
    }
    return n;
}

static void paragraph(ie_buf *b, const ie_text *t) {
    const int just = t->align == IE_ALIGN_RIGHT     ? 1
                     : t->align == IE_ALIGN_CENTRE  ? 2
                     : t->align == IE_ALIGN_JUSTIFY ? 3
                                                    : 0;
    put(b, "/Properties <<\n/Justification %d\n/SpaceAfter ", just);
    put_num(b, t->paragraph);
    put(b, "\n/AutoLeading 1.2\n>>\n");
}

static void resources(ie_buf *b, const ie_text *t, const ie_text_style *first, const char *name) {
    put(b, "/%s <<\n/TheNormalStyleSheet 0\n/TheNormalParagraphSheet 0\n", name);
    put(b, "/KinsokuSet [ ]\n/MojiKumiSet [ ]\n");
    put(b, "/ParagraphSheetSet [ <<\n/Name ");
    put_string(b, "Normal RGB", false);
    put(b, "\n/DefaultStyleSheet 0\n");
    paragraph(b, t);
    put(b, ">> ]\n/StyleSheetSet [ <<\n/Name ");
    put_string(b, "Normal RGB", false);
    put(b, "\n");
    style_sheet(b, first, t->line);
    put(b, ">> ]\n/FontSet [\n");
    for (int i = 0; i <= t->nfonts && i < IE_TEXT_MAX_FONTS; i++) {
        put(b, "<< /Name ");
        font_name(b, t, i);
        put(b, "\n/Script 0 /FontType 1 /Synthetic 0 >>\n");
    }
    put(b, "]\n/SuperscriptSize .583 /SuperscriptPosition .333\n");
    put(b, "/SubscriptSize .583 /SubscriptPosition .333\n/SmallCapSize .7\n>>\n");
}

static void engine_data(ie_buf *b, const ie_text *t) {
    const size_t n = strlen(t->text);
    const ie_text_style plain = { t->size, t->spacing, t->baseline, { t->rgb[0], t->rgb[1], t->rgb[2] }, t->flags, 0 };
    const ie_text_style *first = t->nruns ? &t->runs[0].style : &plain;
    put(b, "\n\n<<\n/EngineDict <<\n/Editor << /Text ");
    put_string(b, t->text, true);
    put(b, " >>\n/ParagraphRun <<\n/DefaultRunData << /ParagraphSheet << /DefaultStyleSheet 0 /Properties << >> >> "
           "/Adjustments << /Axis [ 1.0 0.0 1.0 ] /XY [ 0.0 0.0 ] >> >>\n/RunArray [\n");
    size_t at = 0;
    for (;;) { /* one run for each paragraph */
        const char *end = strchr(t->text + at, '\n');
        put(b, "<< /ParagraphSheet << /DefaultStyleSheet 0\n");
        paragraph(b, t);
        put(b, ">> /Adjustments << /Axis [ 1.0 0.0 1.0 ] /XY [ 0.0 0.0 ] >> >>\n");
        if (!end) break;
        at = (size_t)(end - t->text) + 1;
    }
    put(b, "]\n/RunLengthArray [");
    for (at = 0;;) {
        const char *end = strchr(t->text + at, '\n');
        const size_t to = end ? (size_t)(end - t->text) + 1 : n;
        put(b, " %ld", units_of(t->text, at, to) + (end ? 0 : 1));
        if (!end) break;
        at = to;
    }
    put(b, " ]\n/IsJoinable 1\n>>\n/StyleRun <<\n/DefaultRunData << /StyleSheet << /StyleSheetData << >> >> >>\n");
    put(b, "/RunArray [\n");
    const int runs = t->nruns ? t->nruns : 1;
    for (int i = 0; i < runs; i++) {
        put(b, "<< /StyleSheet <<\n");
        style_sheet(b, t->nruns ? &t->runs[i].style : &plain, t->line);
        put(b, ">> >>\n");
    }
    put(b, "]\n/RunLengthArray [");
    for (int i = 0; i < runs; i++) {
        const size_t from = t->nruns ? t->runs[i].start : 0, to = i + 1 < runs ? t->runs[i + 1].start : n;
        put(b, " %ld", units_of(t->text, from < n ? from : n, to < n ? to : n) + (i + 1 < runs ? 0 : 1));
    }
    put(b, " ]\n/IsJoinable 2\n>>\n");
    put(b, "/AntiAlias 4\n/UseFractionalGlyphWidths true\n");
    const int box = t->box_w > 0;
    put(b, "/Rendered << /Version 1 /Shapes << /WritingDirection 0 /Children [ <<\n");
    put(b, "/ShapeType %d /Procession 0 /Lines << /WritingDirection 0 /Children [ ] >>\n", box);
    put(b, "/Cookie << /Photoshop <<\n/ShapeType %d\n", box);
    if (box) {
        const double v[4] = { 0, 0, t->box_w, t->box_h > 0 ? t->box_h : t->size * 100 };
        put_nums(b, "BoxBounds", v, 4);
    } else {
        const double v[2] = { 0, 0 };
        put_nums(b, "PointBase", v, 2);
    }
    put(b, "/Base << /ShapeType %d /TransformPoint0 [ 1.0 0.0 ] /TransformPoint1 [ 0.0 1.0 ] "
           "/TransformPoint2 [ 0.0 0.0 ] >>\n>> >>\n>> ] >> >>\n>>\n",
        box);
    resources(b, t, first, "ResourceDict");
    resources(b, t, first, "DocumentResources");
    put(b, ">>");
}

bool psd_text_write(const ie_text *t, ie_buf *out) {
    if (t->path_n > 1 || !t->text[0]) return false;
    ie_buf e, s;
    memset(&e, 0, sizeof e);
    memset(&s, 0, sizeof s);
    engine_data(&e, t);
    pd_w16(out, 1);
    const bool plain = !t->m[0] && !t->m[1] && !t->m[2] && !t->m[3];
    const double m[6] = { plain ? 1 : t->m[0], plain ? 0 : t->m[2], plain ? 0 : t->m[1],
                          plain ? 1 : t->m[3], t->x,                t->y };
    for (int i = 0; i < 6; i++) pd_wf64(out, m[i]);
    pd_w16(out, 50);
    pd_w32(out, 16);
    /* The descriptor's own copy of the text, with \r for line ends. */
    for (const char *c = t->text; *c; c++) {
        const char ch = *c == '\n' ? '\r' : *c;
        ie_buf_append(&s, &ch, 1);
    }
    ie_buf_append(&s, "", 1);
    pd_out o;
    pd_begin(&o, out, "TxLr");
    if (!s.failed) pd_put_text(&o, "Txt ", (const char *)s.data);
    pd_put_enum(&o, "textGridding", "textGridding", "None");
    pd_put_enum(&o, "Ornt", "Ornt", "Hrzn");
    pd_put_enum(&o, "AntA", "Annt", "AnSm");
    pd_put_long(&o, "TextIndex", 0);
    pd_put_data(&o, "EngineData", e.data, e.len);
    pd_end(&o);
    pd_w16(out, 1);
    pd_w32(out, 16);
    pd_begin(&o, out, "warp");
    pd_put_enum(&o, "warpStyle", "warpStyle", "warpNone");
    pd_put_double(&o, "warpValue", 0);
    pd_put_double(&o, "warpPerspective", 0);
    pd_put_double(&o, "warpPerspectiveOther", 0);
    pd_put_enum(&o, "warpRotate", "Ornt", "Hrzn");
    pd_end(&o);
    for (int i = 0; i < 4; i++) pd_w32(out, 0); /* bounds: remade by the reader */
    if (e.failed || s.failed) out->failed = true;
    ie_buf_free(&e);
    ie_buf_free(&s);
    return !out->failed;
}
