/* SPDX-License-Identifier: MIT */
/* Sources: the XML 1.0 and SVG 1.1 recommendations (W3C).
 *
 * A drawing can name another part of itself, and the library that draws it
 * copies that part into place. A small file can ask for more copies than any
 * computer can hold, or for more dashes along a line than it can make in a
 * lifetime. This file reads the text of a drawing, works out how much work it
 * asks for, and refuses the ones that ask for too much.
 *
 * It errs on the side of counting too much. It never changes the drawing. */
#include "formats.h"

#include <stdlib.h>
#include <string.h>

enum {
    MAX_ELEMENTS = 400000,      /* shapes and groups, once every copy is made */
    MAX_DEPTH    = 512,         /* elements inside elements, once every copy is made */
    MAX_DASHES   = 20000000
};

typedef struct text {
    const uint8_t *p;
    size_t         n;
} text;

/* One element of the drawing. Elements are kept in the order they open, so
 * an element and everything inside it are neighbours in the list. */
typedef struct element {
    size_t  size;               /* this element and all inside it */
    size_t  first_link;         /* links[] seen before this element opened */
    size_t  parent;             /* index of the element around it */
    double  weight;             /* size once every copy is made */
    size_t  chain;              /* how far the naming goes: a part that names a part ... */
    uint8_t state;              /* NEW, BUSY or DONE, for weigh() */
} element;

typedef struct named {
    text   id;
    size_t element;
} named;

enum { NEW = 0, BUSY, DONE };
#define NO_PARENT ((size_t)-1)

typedef struct guard {
    element *elements;
    size_t   element_count, element_cap;
    text    *links;             /* the ids that the drawing refers to, in order */
    size_t   link_count, link_cap;
    named   *names;             /* sorted once the whole text is read */
    size_t   name_count, name_cap;
    size_t   open;              /* the element being read, or NO_PARENT */
    size_t   nesting, deepest;  /* elements open now, and the most there were */
    size_t   longest_chain;
    double   length;            /* no line in the drawing is longer than this */
    bool     failed;            /* out of memory */
    bool     odd;               /* written in a way that hides what it names */
    bool     circular;          /* a part that is, in the end, made of itself */
} guard;

/* ---- small helpers ---- */

static bool is_space(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_name_char(uint8_t c) {
    return c > ' ' && c != '=' && c != '>' && c != '/' && c != '<' && c != '"' && c != '\'';
}

static bool same(text a, const char *word) {
    return a.n == strlen(word) && memcmp(a.p, word, a.n) == 0;
}

static bool starts(const uint8_t *p, size_t n, const char *word) {
    const size_t k = strlen(word);
    return n >= k && memcmp(p, word, k) == 0;
}

/* Makes room for one more item in a list. */
static bool grow(void **list, size_t count, size_t *cap, size_t item) {
    if (count < *cap) return true;
    const size_t bigger = *cap ? *cap * 2 : 256;
    void *p = realloc(*list, bigger * item);
    if (!p) return false;
    *list = p;
    *cap = bigger;
    return true;
}

static void add_link(guard *g, text to) {
    if (to.n == 0) return;
    if (to.p[0] == '&') {       /* a character written as a code */
        g->odd = true;
        return;
    }
    if (!grow((void **)&g->links, g->link_count, &g->link_cap, sizeof *g->links)) {
        g->failed = true;
        return;
    }
    g->links[g->link_count++] = to;
}

/* Reads a number at p[*i] and moves *i past it. False when there is none. */
static bool number(const uint8_t *p, size_t n, size_t *i, double *out) {
    size_t at = *i;
    double v = 0, place = 1;
    int exponent = 0;
    bool digits = false, negative = false;
    if (at < n && (p[at] == '-' || p[at] == '+')) at++;
    for (; at < n && p[at] >= '0' && p[at] <= '9'; at++) {
        v = v * 10 + (p[at] - '0');
        digits = true;
    }
    if (at < n && p[at] == '.') {
        for (at++; at < n && p[at] >= '0' && p[at] <= '9'; at++) {
            place /= 10;
            v += (p[at] - '0') * place;
            digits = true;
        }
    }
    if (!digits) return false;
    if (at + 1 < n && (p[at] == 'e' || p[at] == 'E')) {
        size_t e = at + 1;
        if (p[e] == '-' || p[e] == '+') {
            negative = p[e] == '-';
            e++;
        }
        if (e < n && p[e] >= '0' && p[e] <= '9') {
            for (; e < n && p[e] >= '0' && p[e] <= '9'; e++)
                if (exponent < 400) exponent = exponent * 10 + (p[e] - '0');
            at = e;
        }
    }
    for (int k = 0; k < exponent; k++) v = negative ? v / 10 : v * 10;
    *i = at;
    *out = v;                   /* the sign does not matter to a length */
    return true;
}

/* The sum of all numbers in a piece of text. */
static double sum_of_numbers(text t) {
    double sum = 0, v;
    for (size_t i = 0; i < t.n;) {
        if (number(t.p, t.n, &i, &v)) sum += v;
        else i++;
    }
    return sum;
}

/* ---- reading the text ---- */

/* Notes every url(#name) in a piece of text. */
static void find_urls(guard *g, text t) {
    for (size_t i = 0; i + 4 < t.n; i++) {
        if (t.p[i] != 'u' || !starts(t.p + i, t.n - i, "url(")) continue;
        size_t at = i + 4;
        while (at < t.n && (is_space(t.p[at]) || t.p[at] == '"' || t.p[at] == '\'')) at++;
        if (at < t.n && t.p[at] == '&') g->odd = true;
        if (at >= t.n || t.p[at] != '#') continue;
        text to = { t.p + at + 1, 0 };
        while (at + 1 + to.n < t.n && is_name_char(to.p[to.n]) && to.p[to.n] != ')') to.n++;
        add_link(g, to);
    }
}

static bool is_geometry(text name) {
    static const char *const NAMES[] = {
        "d", "points", "x", "y", "x1", "y1", "x2", "y2", "cx", "cy", "r", "rx", "ry", "width", "height" };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++)
        if (same(name, NAMES[i])) return true;
    return false;
}

/* The elements whose href brings another part of the drawing into them. A
 * plain hyperlink (<a href>) brings nothing. */
static bool copies_its_target(text tag) {
    static const char *const NAMES[] = {
        "use", "pattern", "linearGradient", "radialGradient", "textPath", "tref", "image", "feImage", "filter" };
    for (size_t i = tag.n; i > 0; i--) {                /* svg:use is use */
        if (tag.p[i - 1] != ':') continue;
        tag.p += i;
        tag.n -= i;
        break;
    }
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++)
        if (same(tag, NAMES[i])) return true;
    return false;
}

static void attribute(guard *g, text tag, text name, text value) {
    if (same(name, "id")) {
        if (memchr(value.p, '&', value.n)) g->odd = true;
        if (!grow((void **)&g->names, g->name_count, &g->name_cap, sizeof *g->names)) {
            g->failed = true;
            return;
        }
        g->names[g->name_count].id = value;
        g->names[g->name_count].element = g->element_count - 1;
        g->name_count++;
    } else if ((same(name, "href") || same(name, "xlink:href")) && copies_its_target(tag)) {
        size_t skip = 0;
        while (skip < value.n && is_space(value.p[skip])) skip++;
        if (skip < value.n && value.p[skip] == '&') g->odd = true;
        if (skip < value.n && value.p[skip] == '#') {
            const text to = { value.p + skip + 1, value.n - skip - 1 };
            add_link(g, to);
        }
    } else if (is_geometry(name)) {
        g->length += sum_of_numbers(value);
    }
    find_urls(g, value);
}

static void close_tag(guard *g) {
    if (g->open == NO_PARENT) return;
    const size_t parent = g->elements[g->open].parent;
    if (parent != NO_PARENT) g->elements[parent].size += g->elements[g->open].size;
    g->open = parent;
    g->nesting--;
}

/* Reads the tag that opens an element, from just after its '<'. Returns the
 * place after its '>'. */
static size_t open_tag(guard *g, const uint8_t *d, size_t n, size_t i) {
    if (!grow((void **)&g->elements, g->element_count, &g->element_cap, sizeof *g->elements)) {
        g->failed = true;
        return n;
    }
    element *e = &g->elements[g->element_count];
    memset(e, 0, sizeof *e);
    e->size = 1;
    e->first_link = g->link_count;
    e->parent = g->open;
    g->open = g->element_count++;
    if (++g->nesting > g->deepest) g->deepest = g->nesting;

    text tag = { d + i, 0 };                                /* the element's own name */
    while (i < n && is_name_char(d[i])) i++;
    tag.n = (size_t)(d + i - tag.p);
    bool closed = false;
    while (i < n && d[i] != '>') {
        if (d[i] == '/') closed = true;
        if (!is_name_char(d[i])) {
            i++;
            continue;
        }
        text name = { d + i, 0 }, value = { d + i, 0 };
        while (i < n && is_name_char(d[i])) i++;
        name.n = (size_t)(d + i - name.p);
        while (i < n && is_space(d[i])) i++;
        if (i >= n || d[i] != '=') continue;
        i++;
        while (i < n && is_space(d[i])) i++;
        if (i >= n || (d[i] != '"' && d[i] != '\'')) continue;
        const uint8_t quote = d[i++];
        value.p = d + i;
        while (i < n && d[i] != quote) i++;
        value.n = (size_t)(d + i - value.p);
        if (i < n) i++;
        closed = false;
        attribute(g, tag, name, value);
    }
    if (closed) close_tag(g);                               /* <rect ... /> */
    return i < n ? i + 1 : n;
}

/* The place after the next `end`, or n. */
static size_t skip_past(const uint8_t *d, size_t n, size_t i, const char *end) {
    const size_t k = strlen(end);
    for (; i + k <= n; i++)
        if (d[i] == (uint8_t)end[0] && memcmp(d + i, end, k) == 0) return i + k;
    return n;
}

static void read_all(guard *g, const uint8_t *d, size_t n) {
    size_t i = 0;
    while (i < n && !g->failed) {
        if (d[i] != '<') {                                  /* text between tags, such as a style sheet */
            text t = { d + i, 0 };
            while (i < n && d[i] != '<') i++;
            t.n = (size_t)(d + i - t.p);
            find_urls(g, t);
        } else if (starts(d + i, n - i, "<!--")) {
            i = skip_past(d, n, i, "-->");
        } else if (starts(d + i, n - i, "<![CDATA[")) {
            const size_t end = skip_past(d, n, i, "]]>");
            const text t = { d + i, end - i };
            find_urls(g, t);
            i = end;
        } else if (starts(d + i, n - i, "<!") || starts(d + i, n - i, "<?")) {
            i = skip_past(d, n, i, ">");
        } else if (starts(d + i, n - i, "</")) {
            close_tag(g);
            i = skip_past(d, n, i, ">");
        } else {
            i = open_tag(g, d, n, i + 1);
        }
    }
}

/* ---- adding it up ---- */

static int by_id(const void *a, const void *b) {
    const text x = ((const named *)a)->id, y = ((const named *)b)->id;
    if (x.n != y.n) return x.n < y.n ? -1 : 1;
    return memcmp(x.p, y.p, x.n);
}

static double weigh(guard *g, element *e, size_t calls);

/* The weight of the part with this id, 0 when there is none. Where several
 * parts share an id, the heaviest counts: which one the library takes is its
 * own business. */
static double weigh_named(guard *g, text id, size_t calls, size_t *chain) {
    named key;
    key.id = id;
    key.element = 0;
    size_t low = 0, high = g->name_count;
    while (low < high) {                    /* the first entry that is not before the id */
        const size_t middle = low + (high - low) / 2;
        if (by_id(&g->names[middle], &key) < 0) low = middle + 1;
        else high = middle;
    }
    double heaviest = 0;
    for (size_t k = low; k < g->name_count && by_id(&g->names[k], &key) == 0; k++) {
        element *part = &g->elements[g->names[k].element];
        const double w = weigh(g, part, calls);
        if (w > heaviest) heaviest = w;
        if (part->chain > *chain) *chain = part->chain;
    }
    return heaviest;
}

/* How many elements this one comes to when every part it names is copied in. */
static double weigh(guard *g, element *e, size_t calls) {
    if (e->state == DONE) return e->weight;
    if (e->state == BUSY) {                 /* we came back to where we started */
        g->circular = true;
        return 0;
    }
    if (calls > MAX_DEPTH) {                /* also keeps this function off the end of the stack */
        g->longest_chain = MAX_DEPTH + 1;
        return 0;
    }
    e->state = BUSY;
    const size_t index = (size_t)(e - g->elements), after = index + e->size;
    const size_t last_link = after < g->element_count ? g->elements[after].first_link : g->link_count;
    double w = (double)e->size;
    size_t chain = 0;
    for (size_t k = e->first_link; k < last_link && w <= MAX_ELEMENTS; k++)
        w += weigh_named(g, g->links[k], calls + 1, &chain);
    e->chain = chain + 1;
    if (e->chain > g->longest_chain) g->longest_chain = e->chain;
    e->weight = w;
    e->state = DONE;
    return w;
}

/* The shortest run of "stroke-dasharray" values in the text, or 0. */
static double shortest_dashes(const uint8_t *d, size_t n) {
    static const char WORD[] = "stroke-dasharray";
    const size_t k = sizeof WORD - 1;
    double shortest = 0;
    for (size_t i = 0; i + k <= n; i++) {
        if (d[i] != 's' || memcmp(d + i, WORD, k) != 0) continue;
        text values = { d + i + k, 0 };
        size_t at = i + k;
        while (at < n && (is_space(d[at]) || d[at] == '=' || d[at] == ':' || d[at] == '"' || d[at] == '\'')) at++;
        values.p = d + at;
        while (at < n && d[at] != ';' && d[at] != '"' && d[at] != '\'' && d[at] != '}' && d[at] != '<') at++;
        values.n = (size_t)(d + at - values.p);
        const double run = sum_of_numbers(values);
        if (run > 0 && (shortest == 0 || run < shortest)) shortest = run;
    }
    return shortest;
}

bool svg_guard(const uint8_t *data, size_t len, fmt_err e) {
    guard g;
    memset(&g, 0, sizeof g);
    g.open = NO_PARENT;
    read_all(&g, data, len);

    double elements = (double)g.element_count;
    bool chained = false;
    if (!g.failed && !g.odd) {
        if (g.name_count) qsort(g.names, g.name_count, sizeof *g.names, by_id);
        size_t chain = 0;
        for (size_t k = 0; k < g.link_count && elements <= MAX_ELEMENTS; k++)
            elements += weigh_named(&g, g.links[k], 1, &chain);
        /* Each step along a chain can be as deep as the drawing itself. */
        chained = elements > MAX_ELEMENTS || (g.longest_chain + 1) * g.deepest > MAX_DEPTH;
    }
    /* A line is drawn once for each copy of it, and dashed each time. */
    const double copies = g.element_count ? elements / (double)g.element_count : 1;
    const double dash = shortest_dashes(data, len);
    const bool dashed = dash > 0 && g.length * 8 * copies / dash > MAX_DASHES;
    const bool failed = g.failed, odd = g.odd || g.circular;
    free(g.elements);
    free(g.links);
    free(g.names);

    if (failed) return fmt_fail(e, "Out of memory.");
    if (odd) return fmt_fail(e, "The SVG drawing names its parts in a way that is not supported.");
    if (chained) return fmt_fail(e, "The SVG drawing repeats its parts too many times to open.");
    if (dashed) return fmt_fail(e, "The SVG drawing has a dashed line with too many dashes to open.");
    return true;
}
