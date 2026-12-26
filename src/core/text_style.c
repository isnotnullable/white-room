/* SPDX-License-Identifier: MIT */
/* The runs of style over a text, and how they are stored. */
#include "ie/ie_text.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void base_style(const ie_text *t, ie_text_style *s) {
    memset(s, 0, sizeof *s);
    s->size = t->size;
    s->spacing = t->spacing;
    s->baseline = t->baseline;
    memcpy(s->rgb, t->rgb, 3);
    s->flags = t->flags;
}

void ie_text_style_at(const ie_text *t, int at, ie_text_style *out) {
    base_style(t, out);
    for (int i = 0; i < t->nruns && i < IE_TEXT_MAX_RUNS && (i == 0 || t->runs[i].start <= at); i++)
        *out = t->runs[i].style;
}

static bool same(const ie_text_style *a, const ie_text_style *b) {
    return a->size == b->size && a->spacing == b->spacing && a->baseline == b->baseline && a->flags == b->flags &&
           a->font == b->font && !memcmp(a->rgb, b->rgb, 3);
}

const char *ie_text_font_name(const ie_text *t, int font) {
    return font > 0 && font <= t->nfonts && font < IE_TEXT_MAX_FONTS ? t->fonts[font - 1] : t->font;
}

/* Drop runs that say nothing new and fonts that nobody uses. A single style
 * moves into the text's own fields. */
static void tidy(ie_text *t) {
    const int len = (int)strlen(t->text);
    int n = 0;
    for (int i = 0; i < t->nruns; i++) {
        const ie_text_run r = t->runs[i];
        if (r.start >= len && n) continue;
        if (n && t->runs[n - 1].start >= r.start) n--; /* an empty one */
        if (n && same(&t->runs[n - 1].style, &r.style)) continue;
        t->runs[n++] = r;
    }
    t->nruns = n;
    bool used[IE_TEXT_MAX_FONTS] = { false };
    for (int i = 0; i < n; i++) used[t->runs[i].style.font % IE_TEXT_MAX_FONTS] = true;
    if (n == 1) {
        const ie_text_style s = t->runs[0].style;
        if (s.font) memcpy(t->font, ie_text_font_name(t, s.font), sizeof t->font);
        t->size = s.size;
        t->spacing = s.spacing;
        t->baseline = s.baseline;
        memcpy(t->rgb, s.rgb, 3);
        t->flags = s.flags;
        t->nruns = 0;
        t->nfonts = 0;
    } else if (n) {
        int to[IE_TEXT_MAX_FONTS] = { 0 }, kept = 0;
        for (int f = 1; f <= t->nfonts && f < IE_TEXT_MAX_FONTS; f++)
            if (used[f]) {
                if (kept != f - 1) memcpy(t->fonts[kept], t->fonts[f - 1], sizeof t->fonts[0]);
                to[f] = ++kept;
            }
        t->nfonts = kept;
        for (int i = 0; i < n; i++) t->runs[i].style.font = (uint8_t)to[t->runs[i].style.font % IE_TEXT_MAX_FONTS];
    }
}

int ie_text_font(ie_text *t, const char *name) {
    char cut[256];
    snprintf(cut, sizeof cut, "%s", name);
    if (!strcmp(t->font, cut)) return 0;
    for (int i = 0; i < t->nfonts; i++)
        if (!strcmp(t->fonts[i], cut)) return i + 1;
    if (t->nfonts >= IE_TEXT_MAX_FONTS - 1) return -1;
    memcpy(t->fonts[t->nfonts], cut, sizeof cut);
    return ++t->nfonts;
}

/* The index of a run that starts at byte `at`, splitting one if need be. */
static int split(ie_text *t, int at) {
    int i = 0;
    while (i < t->nruns && t->runs[i].start < at) i++;
    if (i < t->nruns && t->runs[i].start == at) return i;
    memmove(t->runs + i + 1, t->runs + i, (size_t)(t->nruns - i) * sizeof *t->runs);
    t->runs[i].start = (uint16_t)at;
    t->runs[i].style = t->runs[i - 1].style;
    t->nruns++;
    return i;
}

static void change(ie_text_style *o, unsigned what, const ie_text_style *s) {
    if (what & IE_TEXT_SET_FONT) o->font = s->font;
    if (what & IE_TEXT_SET_SIZE) o->size = s->size;
    if (what & IE_TEXT_SET_SPACING) o->spacing = s->spacing;
    if (what & IE_TEXT_SET_BASELINE) o->baseline = s->baseline;
    if (what & IE_TEXT_SET_COLOUR) memcpy(o->rgb, s->rgb, 3);
    static const unsigned BIT[4][2] = { { IE_TEXT_SET_BOLD, IE_TEXT_BOLD },
                                        { IE_TEXT_SET_ITALIC, IE_TEXT_ITALIC },
                                        { IE_TEXT_SET_UNDERLINE, IE_TEXT_UNDERLINE },
                                        { IE_TEXT_SET_STRIKE, IE_TEXT_STRIKE } };
    for (int i = 0; i < 4; i++)
        if (what & BIT[i][0]) o->flags = (uint8_t)((o->flags & ~BIT[i][1]) | (s->flags & BIT[i][1]));
}

bool ie_text_set_style(ie_text *t, int from, int to, unsigned what, const ie_text_style *s) {
    const int len = (int)strlen(t->text);
    if (from < 0) from = 0;
    if (to > len) to = len;
    if (len && from >= to) return true;
    if (t->nruns + 2 > IE_TEXT_MAX_RUNS && !(from == 0 && to == len)) return false;
    if (!t->nruns) {
        t->runs[0].start = 0;
        base_style(t, &t->runs[0].style);
        t->nruns = 1;
    }
    int a = 0, b = t->nruns;
    if (from > 0 || to < len) {
        a = split(t, from);
        b = to < len ? split(t, to) : t->nruns;
    }
    for (int i = a; i < b; i++) change(&t->runs[i].style, what, s);
    tidy(t);
    return true;
}

void ie_text_replace(ie_text *t, const char *text) {
    const size_t was = strlen(t->text);
    size_t now = strlen(text);
    if (now >= sizeof t->text) now = sizeof t->text - 1;
    size_t head = 0, tail = 0;
    while (head < was && head < now && t->text[head] == text[head]) head++;
    while (tail < was - head && tail < now - head && t->text[was - 1 - tail] == text[now - 1 - tail]) tail++;
    const size_t gone_to = was - tail, new_to = now - tail;
    for (int i = 1; i < t->nruns; i++) {
        const size_t at = t->runs[i].start;
        /* Typing right after a run goes on in its style. */
        if (at >= gone_to && at > head)
            t->runs[i].start = (uint16_t)(at - gone_to + new_to);
        else if (at >= head)
            t->runs[i].start = (uint16_t)new_to;
    }
    memmove(t->text, text, now);
    t->text[now] = 0;
    if (t->nruns) tidy(t);
}

/* ---- for files ----
 * "1", the settings, then the path, the fonts and the runs. Numbers are whole,
 * in millionths, so that no locale can touch them. */
#define UNIT      1000000.0
#define WRITE_MAX 32768

typedef struct out {
    char *s;
    size_t n;
} out;

static void put(out *o, double v) {
    if (o->n < WRITE_MAX) o->n += (size_t)snprintf(o->s + o->n, WRITE_MAX - o->n, " %lld", llround(v * UNIT));
}

char *ie_text_write(const ie_text *t, bool *failed) {
    if (!t->flags && !t->spacing && !t->baseline && !t->paragraph && !t->box_w && !t->box_h && !t->m[0] && !t->m[1] &&
        !t->m[2] && !t->m[3] && !t->path_n && !t->nruns)
        return NULL;
    out o = { (char *)malloc(WRITE_MAX), 1 };
    if (!o.s) {
        *failed = true;
        return NULL;
    }
    o.s[0] = '1';
    o.s[1] = 0;
    const double head[] = { t->flags,  t->spacing,   t->baseline,    t->paragraph, t->box_w,
                            t->box_h,  t->m[0],      t->m[1],        t->m[2],      t->m[3],
                            t->path_n, t->path_flip, t->path_offset, t->nfonts,    t->nruns };
    for (size_t i = 0; i < sizeof head / sizeof *head; i++) put(&o, head[i]);
    for (int i = 0; i < t->path_n; i++) {
        const ie_anchor *a = &t->path[i];
        const double v[7] = { a->x, a->y, a->in_x, a->in_y, a->out_x, a->out_y, a->flags };
        for (int k = 0; k < 7; k++) put(&o, v[k]);
    }
    for (int i = 0; i < t->nfonts && o.n < WRITE_MAX; i++) /* the length, then the bytes */
        o.n += (size_t)snprintf(o.s + o.n, WRITE_MAX - o.n, " %zu:%s", strlen(t->fonts[i]), t->fonts[i]);
    for (int i = 0; i < t->nruns; i++) {
        const ie_text_run *r = &t->runs[i];
        const double v[9] = { r->start,        r->style.font,   r->style.size,   r->style.spacing, r->style.baseline,
                              r->style.rgb[0], r->style.rgb[1], r->style.rgb[2], r->style.flags };
        for (int k = 0; k < 9; k++) put(&o, v[k]);
    }
    if (o.n >= WRITE_MAX) {
        free(o.s);
        *failed = true;
        return NULL;
    }
    return o.s;
}

/* The next number, within lo and hi; anything else spoils the lot. */
static double get(const char **p, double lo, double hi, bool *ok) {
    char *end = NULL;
    const long long v = *ok ? strtoll(*p, &end, 10) : 0;
    const double x = (double)v / UNIT;
    if (!*ok || end == *p || !(x >= lo && x <= hi)) {
        *ok = false;
        return lo > 0 ? lo : 0;
    }
    *p = end;
    return x;
}

bool ie_text_read(const char *s, ie_text *t) {
    if (s[0] != '1' || s[1] != ' ') return false;
    const char *p = s + 1;
    ie_text *n = (ie_text *)malloc(sizeof *n);
    if (!n) return false;
    *n = *t;
    bool ok = true;
    n->flags = (uint8_t)get(&p, 0, 15, &ok);
    n->spacing = (float)get(&p, -10000, 10000, &ok);
    n->baseline = (float)get(&p, -1e5, 1e5, &ok);
    n->paragraph = (float)get(&p, -1e5, 1e5, &ok);
    n->box_w = (float)get(&p, 0, 1e6, &ok);
    n->box_h = (float)get(&p, 0, 1e6, &ok);
    for (int i = 0; i < 4; i++) n->m[i] = (float)get(&p, -999, 999, &ok);
    n->path_n = (int32_t)get(&p, 0, IE_TEXT_MAX_ANCHORS, &ok);
    n->path_flip = get(&p, 0, 1, &ok) != 0;
    n->path_offset = (float)get(&p, -1e7, 1e7, &ok);
    n->nfonts = (int32_t)get(&p, 0, IE_TEXT_MAX_FONTS - 1, &ok);
    n->nruns = (int32_t)get(&p, 0, IE_TEXT_MAX_RUNS, &ok);
    for (int i = 0; ok && i < n->path_n; i++) {
        ie_anchor *a = &n->path[i];
        double *v[6] = { &a->x, &a->y, &a->in_x, &a->in_y, &a->out_x, &a->out_y };
        for (int k = 0; k < 6; k++) *v[k] = get(&p, -1e6, 1e6, &ok);
        a->flags = (uint8_t)get(&p, 0, 7, &ok);
    }
    for (int i = 0; ok && i < n->nfonts; i++) {
        char *end = NULL;
        const unsigned long len = *p == ' ' ? strtoul(p + 1, &end, 10) : 0;
        ok = end && *end == ':' && len < sizeof n->fonts[0] && strlen(end + 1) >= len;
        if (!ok) break;
        memcpy(n->fonts[i], end + 1, len);
        n->fonts[i][len] = 0;
        p = end + 1 + len;
    }
    for (int i = 0; ok && i < n->nruns; i++) {
        ie_text_run *r = &n->runs[i];
        r->start = (uint16_t)get(&p, i ? n->runs[i - 1].start + 1 : 0, i ? IE_TEXT_MAX - 1 : 0, &ok);
        r->style.font = (uint8_t)get(&p, 0, n->nfonts, &ok);
        r->style.size = (float)get(&p, 0.5, 1e6, &ok);
        r->style.spacing = (float)get(&p, -10000, 10000, &ok);
        r->style.baseline = (float)get(&p, -1e5, 1e5, &ok);
        for (int k = 0; k < 3; k++) r->style.rgb[k] = (uint8_t)get(&p, 0, 255, &ok);
        r->style.flags = (uint8_t)get(&p, 0, 15, &ok);
    }
    if (ok) *t = *n;
    free(n);
    return ok;
}
