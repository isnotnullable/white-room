/* SPDX-License-Identifier: MIT */
/* Paths, outlines and their pixels. Curves are cut into straight pieces
 * (de Casteljau), an outline becomes a polygon of its own, and polygons are
 * filled with the exact area of each pixel that they cover. */
#include "doc_internal.h"
#include "ie/ie_platform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PI      3.14159265358979323846
#define KAPPA   0.5522847498307936 /* handle length of a quarter circle */
#define FLAT    0.1                /* pixels a straight piece may stray from its curve */
#define FAR_OUT 1.0e6
#define T       IE_TILE_SIZE

/* ---- paths ---- */

static ie_anchor corner(double x, double y, uint8_t flags) {
    const ie_anchor a = { x, y, x, y, x, y, flags };
    return a;
}

static void order(double *a, double *b) {
    if (*a > *b) {
        const double t = *a;
        *a = *b;
        *b = t;
    }
}

int ie_path_line(ie_anchor *out, int cap, double x0, double y0, double x1, double y1) {
    if (cap < 2) return 0;
    out[0] = corner(x0, y0, IE_ANCHOR_MOVE);
    out[1] = corner(x1, y1, 0);
    return 2;
}

int ie_path_rect(ie_anchor *out, int cap, double x0, double y0, double x1, double y1, double radius) {
    order(&x0, &x1);
    order(&y0, &y1);
    const double r = fmin(fmax(radius, 0), fmin(x1 - x0, y1 - y0) / 2);
    if (r <= 0) {
        if (cap < 4) return 0;
        out[0] = corner(x0, y0, IE_ANCHOR_MOVE | IE_ANCHOR_CLOSED);
        out[1] = corner(x1, y0, 0);
        out[2] = corner(x1, y1, 0);
        out[3] = corner(x0, y1, 0);
        return 4;
    }
    if (cap < 8) return 0;
    const double k = r * KAPPA;
    out[0] = corner(x0 + r, y0, IE_ANCHOR_MOVE | IE_ANCHOR_CLOSED);
    out[1] = corner(x1 - r, y0, 0);
    out[2] = corner(x1, y0 + r, 0);
    out[3] = corner(x1, y1 - r, 0);
    out[4] = corner(x1 - r, y1, 0);
    out[5] = corner(x0 + r, y1, 0);
    out[6] = corner(x0, y1 - r, 0);
    out[7] = corner(x0, y0 + r, 0);
    out[1].out_x += k;
    out[2].in_y -= k;
    out[3].out_y += k;
    out[4].in_x += k;
    out[5].out_x -= k;
    out[6].in_y += k;
    out[7].out_y -= k;
    out[0].in_x -= k;
    return 8;
}

int ie_path_ellipse(ie_anchor *out, int cap, double x0, double y0, double x1, double y1) {
    if (cap < 4) return 0;
    order(&x0, &x1);
    order(&y0, &y1);
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
    static const int dir[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
    for (int i = 0; i < 4; i++) {
        ie_anchor a = corner(cx + rx * dir[i][0], cy + ry * dir[i][1], IE_ANCHOR_SMOOTH);
        const double tx = -dir[i][1] * rx * KAPPA, ty = dir[i][0] * ry * KAPPA; /* along the way round */
        a.in_x -= tx;
        a.in_y -= ty;
        a.out_x += tx;
        a.out_y += ty;
        out[i] = a;
    }
    out[0].flags |= IE_ANCHOR_MOVE | IE_ANCHOR_CLOSED;
    return 4;
}

int ie_path_polygon(ie_anchor *out, int cap, double x0, double y0, double x1, double y1, int sides, double inner) {
    const bool star = inner > 0 && inner < 1;
    const int n = star ? sides * 2 : sides;
    if (sides < 3 || sides > 100 || n > cap) return 0;
    order(&x0, &x1);
    order(&y0, &y1);
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
    for (int i = 0; i < n; i++) {
        const double a = 2 * PI * i / n - PI / 2, r = star && (i & 1) ? inner : 1.0;
        out[i] = corner(cx + cos(a) * rx * r, cy + sin(a) * ry * r, i ? 0 : IE_ANCHOR_MOVE | IE_ANCHOR_CLOSED);
    }
    return n;
}

int ie_path_next(const ie_anchor *a, int n, int i) {
    if (i < 0 || i >= n) return -1;
    if (i + 1 < n && !(a[i + 1].flags & IE_ANCHOR_MOVE)) return i + 1;
    int first = i;
    while (first > 0 && !(a[first].flags & IE_ANCHOR_MOVE)) first--;
    return (a[first].flags & IE_ANCHOR_CLOSED) && first != i ? first : -1;
}

static void curve_at(const ie_anchor *p, const ie_anchor *q, double t, double *x, double *y) {
    const double u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
    *x = a * p->x + b * p->out_x + c * q->in_x + d * q->x;
    *y = a * p->y + b * p->out_y + c * q->in_y + d * q->y;
}

double ie_path_nearest(const ie_anchor *a, int n, double x, double y, int *at, double *t) {
    double best = 1e300;
    *at = -1;
    *t = 0;
    for (int i = 0; i < n; i++) {
        const int j = ie_path_next(a, n, i);
        if (j < 0) continue;
        double lo = 0, step = 1.0 / 32;
        for (int k = 0; k <= 32; k++) {
            double px, py;
            curve_at(&a[i], &a[j], k * step, &px, &py);
            const double d = hypot(px - x, py - y);
            if (d < best) {
                best = d;
                *at = i;
                *t = k * step;
            }
        }
        if (*at != i) continue;
        for (int round = 0; round < 20; round++) { /* close in around the best sample */
            step /= 2;
            lo = *t;
            for (int k = -1; k <= 1; k += 2) {
                const double u = fmin(fmax(lo + k * step, 0), 1);
                double px, py;
                curve_at(&a[i], &a[j], u, &px, &py);
                const double d = hypot(px - x, py - y);
                if (d < best) {
                    best = d;
                    *t = u;
                }
            }
        }
    }
    return best;
}

static double mix(double a, double b, double t) { return a + (b - a) * t; }

bool ie_path_split(ie_anchor *a, int *n, int i, double t) {
    const int j = ie_path_next(a, *n, i);
    if (j < 0 || !(t > 0 && t < 1)) return false;
    ie_anchor p = a[i], q = a[j], m = corner(0, 0, 0);
    const bool straight = p.out_x == p.x && p.out_y == p.y && q.in_x == q.x && q.in_y == q.y;
    if (straight) {
        m = corner(mix(p.x, q.x, t), mix(p.y, q.y, t), 0);
    } else {
        const double ax = mix(p.x, p.out_x, t), ay = mix(p.y, p.out_y, t);
        const double bx = mix(p.out_x, q.in_x, t), by = mix(p.out_y, q.in_y, t);
        const double cx = mix(q.in_x, q.x, t), cy = mix(q.in_y, q.y, t);
        m.in_x = mix(ax, bx, t);
        m.in_y = mix(ay, by, t);
        m.out_x = mix(bx, cx, t);
        m.out_y = mix(by, cy, t);
        m.x = mix(m.in_x, m.out_x, t);
        m.y = mix(m.in_y, m.out_y, t);
        m.flags = IE_ANCHOR_SMOOTH;
        a[i].out_x = ax;
        a[i].out_y = ay;
        a[j].in_x = cx;
        a[j].in_y = cy;
    }
    memmove(&a[i + 2], &a[i + 1], (size_t)(*n - i - 1) * sizeof *a);
    a[i + 1] = m;
    ++*n;
    return true;
}

void ie_path_remove(ie_anchor *a, int *n, int i) {
    if (i < 0 || i >= *n) return;
    /* The next anchor takes over as the first of its part. */
    if ((a[i].flags & IE_ANCHOR_MOVE) && i + 1 < *n && !(a[i + 1].flags & IE_ANCHOR_MOVE))
        a[i + 1].flags |= a[i].flags & (IE_ANCHOR_MOVE | IE_ANCHOR_CLOSED);
    memmove(&a[i], &a[i + 1], (size_t)(*n - i - 1) * sizeof *a);
    --*n;
}

/* ---- the layer's copy ---- */

static bool near_enough(double v) { return v > -FAR_OUT && v < FAR_OUT; } /* false for NaN */

layer_shape *doc_shape_new(const ie_shape *s) {
    if (!s || s->n < 1 || s->n > IE_SHAPE_MAX_ANCHORS) return NULL;
    for (int i = 0; i < s->n; i++) {
        const ie_anchor *a = &s->anchors[i];
        if (!near_enough(a->x) || !near_enough(a->y) || !near_enough(a->in_x) || !near_enough(a->in_y) ||
            !near_enough(a->out_x) || !near_enough(a->out_y))
            return NULL;
    }
    layer_shape *c = (layer_shape *)malloc(sizeof *c + (size_t)s->n * sizeof *s->anchors);
    if (!c) return NULL;
    ie_anchor *a = (ie_anchor *)(c + 1);
    memcpy(a, s->anchors, (size_t)s->n * sizeof *a);
    a[0].flags |= IE_ANCHOR_MOVE;
    c->refs = 1;
    c->s = *s;
    c->s.anchors = a;
    ie_shape_style *st = &c->s.style;
    st->width = st->width > 0 ? fminf(st->width, 4096) : 0;
    st->dash = st->dash >= 0.5f ? fminf(st->dash, 4096) : 0;
    st->gap = st->gap >= 0.5f ? fminf(st->gap, 4096) : 0;
    if (st->cap < IE_CAP_BUTT || st->cap > IE_CAP_SQUARE) st->cap = IE_CAP_BUTT;
    if (st->join < IE_JOIN_MITRE || st->join > IE_JOIN_BEVEL) st->join = IE_JOIN_MITRE;
    return c;
}

void doc_shape_unref(layer_shape *s) {
    if (s && --s->refs == 0) free(s);
}

/* The shape moved by the matrix of ie_doc_transform. The outline's width follows
 * the change in area. NULL without memory or when it goes too far. */
layer_shape *doc_shape_move(const layer_shape *s, const double m[6]) {
    layer_shape *c = doc_shape_new(&s->s);
    if (!c) return NULL;
    ie_anchor *a = (ie_anchor *)(c + 1);
    bool ok = true;
    for (int i = 0; i < c->s.n; i++) {
        double *p[3] = { &a[i].x, &a[i].in_x, &a[i].out_x };
        for (int k = 0; k < 3; k++) {
            const double x = p[k][0], y = p[k][1];
            p[k][0] = m[0] * x + m[1] * y + m[2];
            p[k][1] = m[3] * x + m[4] * y + m[5];
            ok = ok && near_enough(p[k][0]) && near_enough(p[k][1]);
        }
    }
    const float by = (float)sqrt(fabs(m[0] * m[4] - m[1] * m[3]));
    c->s.style.width = fminf(c->s.style.width * by, 4096);
    c->s.style.dash = fminf(c->s.style.dash * by, 4096);
    c->s.style.gap = fminf(c->s.style.gap * by, 4096);
    if (ok) return c;
    free(c);
    return NULL;
}

/* ---- polylines and polygons ---- */

typedef struct pt {
    double x, y;
} pt;

typedef struct pts {
    pt *p;
    int n, cap;
    bool failed;
} pts;

static void add(pts *l, double x, double y) {
    if (l->n == l->cap) {
        const int cap = l->cap ? l->cap * 2 : 256;
        pt *p = cap <= 1 << 22 ? (pt *)realloc(l->p, (size_t)cap * sizeof *p) : NULL;
        if (!p) {
            l->failed = true;
            return;
        }
        l->p = p;
        l->cap = cap;
    }
    l->p[l->n].x = x;
    l->p[l->n].y = y;
    l->n++;
}

typedef struct edge {
    double x0, y0, x1, y1;
} edge;

typedef struct edges {
    edge *e;
    int n, cap;
    double x0, y0, x1, y1; /* bounds */
    bool failed;
} edges;

static void add_edge(edges *l, pt a, pt b) {
    l->x0 = fmin(l->x0, fmin(a.x, b.x));
    l->x1 = fmax(l->x1, fmax(a.x, b.x));
    l->y0 = fmin(l->y0, fmin(a.y, b.y));
    l->y1 = fmax(l->y1, fmax(a.y, b.y));
    /* Flat edges are kept: they cover nothing, but a tile they cross is not all alike. */
    if (a.y == b.y && a.x == b.x) return;
    if (l->n == l->cap) {
        const int cap = l->cap ? l->cap * 2 : 256;
        edge *e = cap <= 1 << 22 ? (edge *)realloc(l->e, (size_t)cap * sizeof *e) : NULL;
        if (!e) {
            l->failed = true;
            return;
        }
        l->e = e;
        l->cap = cap;
    }
    const edge e = { a.x, a.y, b.x, b.y };
    l->e[l->n++] = e;
}

static void add_ring(edges *l, const pt *p, int n) {
    for (int i = 0; i < n; i++) add_edge(l, p[i], p[(i + 1) % n]);
}

/* The points after p0 of a cubic curve, ending with p3. */
static void flatten(pts *out, pt p0, pt p1, pt p2, pt p3, int depth) {
    const double dx = p3.x - p0.x, dy = p3.y - p0.y, len = hypot(dx, dy);
    double d1, d2;
    if (len > 1e-9) {
        d1 = fabs((p1.x - p0.x) * dy - (p1.y - p0.y) * dx) / len;
        d2 = fabs((p2.x - p0.x) * dy - (p2.y - p0.y) * dx) / len;
        /* Handles that reach past the ends make the curve turn back. */
        const double a1 = ((p1.x - p0.x) * dx + (p1.y - p0.y) * dy) / len;
        const double a2 = ((p2.x - p0.x) * dx + (p2.y - p0.y) * dy) / len;
        d1 = fmax(d1, fmax(-a1, a1 - len));
        d2 = fmax(d2, fmax(-a2, a2 - len));
    } else {
        d1 = hypot(p1.x - p0.x, p1.y - p0.y);
        d2 = hypot(p2.x - p0.x, p2.y - p0.y);
    }
    if (depth >= 16 || fmax(d1, d2) <= FLAT) {
        add(out, p3.x, p3.y);
        return;
    }
    const pt a = { (p0.x + p1.x) / 2, (p0.y + p1.y) / 2 }, b = { (p1.x + p2.x) / 2, (p1.y + p2.y) / 2 };
    const pt c = { (p2.x + p3.x) / 2, (p2.y + p3.y) / 2 }, ab = { (a.x + b.x) / 2, (a.y + b.y) / 2 };
    const pt bc = { (b.x + c.x) / 2, (b.y + c.y) / 2 }, m = { (ab.x + bc.x) / 2, (ab.y + bc.y) / 2 };
    flatten(out, p0, a, ab, m, depth + 1);
    flatten(out, m, bc, c, p3, depth + 1);
}

/* The part of the path that starts at anchor `first`, as points without
 * repeats. Returns the index after it. */
static int part_points(const ie_shape *s, int first, pts *out, bool *closed) {
    const ie_anchor *a = s->anchors;
    int end = first + 1;
    while (end < s->n && !(a[end].flags & IE_ANCHOR_MOVE)) end++;
    *closed = (a[first].flags & IE_ANCHOR_CLOSED) && end - first > 1;
    out->n = 0;
    add(out, a[first].x, a[first].y);
    const int curves = end - first - (*closed ? 0 : 1);
    for (int i = 0; i < curves && !out->failed; i++) {
        const ie_anchor *p = &a[first + i], *q = &a[first + i + 1 < end ? first + i + 1 : first];
        const pt p0 = { p->x, p->y }, p1 = { p->out_x, p->out_y }, p2 = { q->in_x, q->in_y }, p3 = { q->x, q->y };
        if (p->x == p->out_x && p->y == p->out_y && q->x == q->in_x && q->y == q->in_y)
            add(out, q->x, q->y);
        else
            flatten(out, p0, p1, p2, p3, 0);
    }
    int n = 0;
    for (int i = 0; i < out->n; i++)
        if (!n || hypot(out->p[i].x - out->p[n - 1].x, out->p[i].y - out->p[n - 1].y) > 1e-6) out->p[n++] = out->p[i];
    if (*closed && n > 1 && hypot(out->p[0].x - out->p[n - 1].x, out->p[0].y - out->p[n - 1].y) <= 1e-6) n--;
    out->n = n;
    return end;
}

/* Points around c from angle a0, turning by `turn`, without the two ends. */
static void arc(pts *out, pt c, double r, double a0, double turn) {
    const double step = 2 * acos(fmax(1 - FLAT / fmax(r, FLAT), 0));
    const int n = (int)ceil(fabs(turn) / fmax(step, 0.01));
    for (int i = 1; i < n; i++) add(out, c.x + r * cos(a0 + turn * i / n), c.y + r * sin(a0 + turn * i / n));
}

/* One side of an outline at the corner p, from the piece with direction u to
 * the one with direction v; `side` is +1 or -1 and h half the width. */
static void join(pts *out, pt p, pt u, pt v, double h, double side, int kind) {
    const pt n0 = { -u.y * side, u.x * side }, n1 = { -v.y * side, v.x * side };
    const double cross = u.x * v.y - u.y * v.x, dot = u.x * v.x + u.y * v.y;
    const pt mitre = { (n0.x + n1.x) / (1 + dot), (n0.y + n1.y) / (1 + dot) };
    if (dot > 0.98) { /* nearly straight, as between the pieces of a curve */
        add(out, p.x + mitre.x * h, p.y + mitre.y * h);
        return;
    }
    add(out, p.x + n0.x * h, p.y + n0.y * h);
    if (cross * side > 0)
        add(out, p.x, p.y); /* the inner side */
    else if (kind == IE_JOIN_ROUND) {
        const double a0 = atan2(n0.y, n0.x);
        double turn = atan2(n1.y, n1.x) - a0;
        while (turn > PI) turn -= 2 * PI;
        while (turn < -PI) turn += 2 * PI;
        /* Turning right back, both ways are as long: go round the far end. */
        if (dot < -0.999) turn = -side * PI;
        arc(out, p, h, a0, turn);
    } else if (kind == IE_JOIN_MITRE && dot > -0.875) /* up to four times the width */
        add(out, p.x + mitre.x * h, p.y + mitre.y * h);
    add(out, p.x + n1.x * h, p.y + n1.y * h);
}

static pt along(pt a, pt b) {
    const double len = hypot(b.x - a.x, b.y - a.y);
    const pt u = { (b.x - a.x) / len, (b.y - a.y) / len };
    return u;
}

/* The end of an open line at p, going out in direction u: from the side on the
 * left of u to the one on the right. */
static void cap_end(pts *out, pt p, pt u, double h, int kind) {
    const pt n = { -u.y, u.x };
    const double ext = kind == IE_CAP_SQUARE ? h : 0;
    add(out, p.x + n.x * h + u.x * ext, p.y + n.y * h + u.y * ext);
    if (kind == IE_CAP_ROUND) arc(out, p, h, atan2(n.y, n.x), -PI);
    add(out, p.x - n.x * h + u.x * ext, p.y - n.y * h + u.y * ext);
}

/* The outline of a polyline without repeated points, added to e. */
static void stroke_line(edges *e, const pt *p, int n, bool closed, const ie_shape_style *st, pts *side) {
    const double h = st->width / 2;
    if (n < 2) {
        if (n == 1 && st->cap != IE_CAP_BUTT) { /* a dot */
            const pt u = { 1, 0 }, back = { -1, 0 };
            side->n = 0;
            cap_end(side, p[0], u, h, st->cap);
            cap_end(side, p[0], back, h, st->cap);
            add_ring(e, side->p, side->n);
        }
        return;
    }
    if (closed && n < 3) closed = false;
    for (int s = 0; s < 2; s++) {
        const double sign = s ? -1 : 1;
        side->n = 0;
        if (closed) {
            for (int i = 0; i < n; i++)
                join(side, p[i], along(p[(i + n - 1) % n], p[i]), along(p[i], p[(i + 1) % n]), h, sign, st->join);
            if (s) { /* the two rings run opposite ways, so that they make a band */
                for (int i = 0, j = side->n - 1; i < j; i++, j--) {
                    const pt t = side->p[i];
                    side->p[i] = side->p[j];
                    side->p[j] = t;
                }
            }
            add_ring(e, side->p, side->n);
        }
    }
    if (closed) return;
    side->n = 0; /* there on one side, round the end, back on the other */
    const pt first = along(p[1], p[0]), last = along(p[n - 2], p[n - 1]);
    for (int i = 1; i + 1 < n; i++) join(side, p[i], along(p[i - 1], p[i]), along(p[i], p[i + 1]), h, 1, st->join);
    cap_end(side, p[n - 1], last, h, st->cap);
    for (int i = n - 2; i > 0; i--) join(side, p[i], along(p[i + 1], p[i]), along(p[i], p[i - 1]), h, 1, st->join);
    cap_end(side, p[0], first, h, st->cap);
    add_ring(e, side->p, side->n);
}

static void stroke_part(edges *e, const pts *line, bool closed, const ie_shape_style *st, pts *side, pts *piece) {
    if (st->dash <= 0 || line->n < 2) {
        stroke_line(e, line->p, line->n, closed, st, side);
        return;
    }
    const double dash = st->dash, gap = st->gap > 0 ? st->gap : st->dash;
    const int pieces = closed ? line->n : line->n - 1;
    double left = dash;
    bool on = true;
    int count = 0;
    piece->n = 0;
    add(piece, line->p[0].x, line->p[0].y);
    for (int i = 0; i < pieces && count < 100000; i++) {
        pt a = line->p[i];
        const pt b = line->p[(i + 1) % line->n];
        double len = hypot(b.x - a.x, b.y - a.y);
        const pt u = along(a, b);
        while (len > left && count < 100000) {
            a.x += u.x * left;
            a.y += u.y * left;
            len -= left;
            if (on) {
                add(piece, a.x, a.y);
                stroke_line(e, piece->p, piece->n, false, st, side);
                count++;
            }
            on = !on;
            left = on ? dash : gap;
            piece->n = 0;
            add(piece, a.x, a.y);
        }
        left -= len;
        if (on && len > 1e-6) add(piece, b.x, b.y);
    }
    if (on && piece->n > 1) stroke_line(e, piece->p, piece->n, false, st, side);
}

static bool build_edges(const ie_shape *s, edges *fill, edges *outline) {
    pts line = { 0 }, side = { 0 }, piece = { 0 };
    for (int i = 0; i < s->n;) {
        bool closed;
        i = part_points(s, i, &line, &closed);
        if (line.failed) break;
        if (s->style.fill && line.n > 2) add_ring(fill, line.p, line.n);
        if (s->style.stroke && s->style.width > 0) stroke_part(outline, &line, closed, &s->style, &side, &piece);
    }
    const bool ok = !line.failed && !side.failed && !piece.failed && !fill->failed && !outline->failed;
    free(line.p);
    free(side.p);
    free(piece.p);
    return ok;
}

/* ---- coverage ---- */

/* What a tile covers: acc holds, for each row, the change of coverage from one
 * pixel to the next. */
#define ACC_W (T + 2)

static double area_under(double u) { return u <= 0 ? 0 : u < 1 ? u * u / 2 : u - 0.5; }

/* A piece of an edge inside one row, with 0 <= x <= T; dy is its height with
 * the sign of its direction. A pixel is covered as far as it lies to the right. */
static void row_piece(float *row, double xa, double xb, double dy) {
    if (xa > xb) {
        const double t = xa;
        xa = xb;
        xb = t;
    }
    const int first = (int)xa, last = (int)xb;
    double before = 0;
    for (int c = first; c <= last; c++) {
        double f;
        if (xb - xa < 1e-7)
            f = fmin(fmax(c + 1 - (xa + xb) / 2, 0), 1);
        else
            f = (area_under(c + 1 - xa) - area_under(c + 1 - xb)) / (xb - xa);
        const double v = dy * f;
        row[c] += (float)(v - before);
        before = v;
    }
    row[last + 1] += (float)(dy - before);
}

/* An edge into the tile whose top left corner is (ox, oy). */
static void tile_edge(float *acc, const edge *e, double ox, double oy) {
    const double dir = e->y1 > e->y0 ? 1 : -1;
    double x0 = e->x0 - ox, y0 = e->y0 - oy, x1 = e->x1 - ox, y1 = e->y1 - oy;
    if (y0 > y1) {
        double t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
    }
    const double top = fmax(y0, 0), bottom = fmin(y1, T);
    if (top >= bottom || fmin(x0, x1) >= T) return;
    const double slope = (x1 - x0) / (y1 - y0);
    for (int row = (int)top; row < T && row < bottom; row++) {
        const double a = fmax(top, row), b = fmin(bottom, row + 1);
        const double xa = x0 + (a - y0) * slope, xb = x0 + (b - y0) * slope;
        float *r = acc + row * ACC_W;
        /* Cut where it leaves the tile; what is left of it counts at its edge. */
        double cut[4] = { 0, 1, 1, 1 };
        int n = 1;
        if (xa != xb) {
            const double t0 = (0 - xa) / (xb - xa), t1 = (T - xa) / (xb - xa);
            const double lo = fmin(t0, t1), hi = fmax(t0, t1);
            if (lo > 0 && lo < 1) cut[n++] = lo;
            if (hi > 0 && hi < 1) cut[n++] = hi;
        }
        cut[n] = 1;
        for (int k = 0; k < n; k++) {
            const double p = xa + (xb - xa) * cut[k], q = xa + (xb - xa) * cut[k + 1];
            if ((p + q) / 2 >= T) continue;
            row_piece(r, fmin(fmax(p, 0), T), fmin(fmax(q, 0), T), (b - a) * (cut[k + 1] - cut[k]) * dir);
        }
    }
}

static float covered(float winding, bool even_odd) {
    float a = fabsf(winding);
    if (even_odd) {
        a = fmodf(a, 2.0f);
        return a > 1 ? 2 - a : a;
    }
    return a > 1 ? 1 : a;
}

static void tile_cover(float *acc, const edge *const *list, int n, double ox, double oy, bool even_odd, float *cover) {
    memset(acc, 0, (size_t)T * ACC_W * sizeof *acc);
    for (int i = 0; i < n; i++) tile_edge(acc, list[i], ox, oy);
    for (int y = 0; y < T; y++) {
        float sum = 0;
        for (int x = 0; x < T; x++) {
            sum += acc[y * ACC_W + x];
            cover[y * T + x] = covered(sum, even_odd);
        }
    }
}

/* One of the two layers of paint, seen from one row of tiles. */
typedef struct paint_row {
    const edge **list; /* the edges that reach the row */
    int n;
    uint8_t *busy; /* per column: an edge runs through the tile */
    float *flat;   /* per column: the coverage of a tile without one */
} paint_row;

static bool row_make(paint_row *r, const edges *e, int64_t ty, int64_t tx0, int cols, bool even_odd) {
    const double oy = (double)ty * T;
    r->list = (const edge **)malloc((size_t)(e->n ? e->n : 1) * sizeof *r->list);
    r->busy = (uint8_t *)calloc((size_t)cols, 1);
    r->flat = (float *)malloc((size_t)cols * sizeof *r->flat);
    float *wind = (float *)calloc((size_t)cols + 1, sizeof *wind);
    r->n = 0;
    if (!r->list || !r->busy || !r->flat || !wind) {
        free(wind);
        return false;
    }
    const double mid = oy + T / 2.0 + 0.5 / 1024; /* the line that decides for a whole tile */
    for (int i = 0; i < e->n; i++) {
        const edge *g = &e->e[i];
        const double top = fmin(g->y0, g->y1), bottom = fmax(g->y0, g->y1);
        if (bottom <= oy || top >= oy + T) continue;
        r->list[r->n++] = g;
        const double a = fmax(top, oy), b = fmin(bottom, oy + T);
        const bool level = g->y0 == g->y1;
        const double slope = level ? 0 : (g->x1 - g->x0) / (g->y1 - g->y0);
        const double xa = level ? g->x0 : g->x0 + (a - g->y0) * slope, xb = level ? g->x1 : g->x0 + (b - g->y0) * slope;
        const double left = floor(fmin(xa, xb) / T) - (double)tx0, right = floor(fmax(xa, xb) / T) - (double)tx0;
        for (int c = left < 0 ? 0 : (int)fmin(left, cols); c <= right && c < cols; c++) r->busy[c] = 1;
        if (top <= mid && bottom > mid) {
            const double x = g->x0 + (mid - g->y0) * slope;
            const double c = floor(x / T) - (double)tx0 + 1; /* the first tile wholly right of it */
            if (c < cols) wind[c < 0 ? 0 : (int)c] += g->y1 > g->y0 ? 1.0f : -1.0f;
        }
    }
    float sum = 0;
    for (int c = 0; c < cols; c++) {
        sum += wind[c];
        r->flat[c] = covered(sum, even_odd);
    }
    free(wind);
    return true;
}

static void row_free(paint_row *r) {
    free(r->list);
    free(r->busy);
    free(r->flat);
}

/* ---- pixels ---- */

typedef struct inks {
    float fill[4], stroke[4]; /* straight, in the document's numbers, 0..65535 */
} inks;

/* The fill with the outline over it, at one coverage each. Writes RGBA8 or
 * RGBA16. */
static void shade(const inks *k, float cf, float cs, bool deep, void *out, size_t i) {
    const float af = cf * k->fill[3] / 65535.0f, as = cs * k->stroke[3] / 65535.0f;
    const float below = af * (1 - as), a = as + below;
    float v[4] = { 0, 0, 0, a * 65535.0f };
    for (int c = 0; c < 3 && a > 0; c++) v[c] = (k->stroke[c] * as + k->fill[c] * below) / a;
    if (deep) {
        uint16_t *o = (uint16_t *)out + i * 4;
        for (int c = 0; c < 4; c++) o[c] = (uint16_t)(v[c] + 0.5f);
        if (!o[3]) o[0] = o[1] = o[2] = 0;
    } else {
        uint8_t *o = (uint8_t *)out + i * 4;
        for (int c = 0; c < 4; c++) o[c] = (uint8_t)(v[c] / 257.0f + 0.5f);
        if (!o[3]) o[0] = o[1] = o[2] = 0;
    }
}

typedef struct tile_job {
    void *dst;
    int col;
    int64_t tx, ty;
    const paint_row *fill, *stroke;
} tile_job;

typedef struct tile_jobs {
    tile_job *j;
    const inks *ink;
    ie_format fmt;
    bool even_odd;
    bool *failed; /* one per job */
} tile_jobs;

static void paint_tile(void *user, int i) {
    const tile_jobs *all = (const tile_jobs *)user;
    const tile_job *j = &all->j[i];
    const bool deep = all->fmt != IE_FMT_RGBA8, convert = all->fmt == IE_FMT_RGBA32F;
    float *acc = (float *)malloc((size_t)T * ACC_W * sizeof *acc);
    float *cf = (float *)malloc((size_t)T * T * sizeof *cf), *cs = (float *)malloc((size_t)T * T * sizeof *cs);
    uint16_t *row = convert ? (uint16_t *)malloc((size_t)T * 4 * sizeof *row) : NULL;
    if (!acc || !cf || !cs || (convert && !row)) {
        all->failed[i] = true;
        goto done;
    }
    const double ox = (double)j->tx * T, oy = (double)j->ty * T;
    for (int k = 0; k < 2; k++) {
        const paint_row *r = k ? j->stroke : j->fill;
        float *c = k ? cs : cf;
        if (r->busy[j->col])
            tile_cover(acc, r->list, r->n, ox, oy, !k && all->even_odd, c);
        else
            for (size_t p = 0; p < (size_t)T * T; p++) c[p] = r->flat[j->col];
    }
    for (int y = 0; y < T; y++) {
        const size_t at = (size_t)y * T;
        void *out = convert ? (void *)row : (uint8_t *)j->dst + at * ie_format_bpp(all->fmt);
        const size_t step = deep ? 8 : 4;
        for (int x = 0; x < T; x++) /* most pixels are like the one before */
            if (x && cf[at + x] == cf[at + x - 1] && cs[at + x] == cs[at + x - 1])
                memcpy((uint8_t *)out + (size_t)x * step, (const uint8_t *)out + (size_t)(x - 1) * step, step);
            else
                shade(all->ink, cf[at + x], cs[at + x], deep, out, (size_t)x);
        if (convert) ie_rgba_convert(all->fmt, (uint8_t *)j->dst + at * ie_format_bpp(all->fmt), IE_FMT_RGBA16, row, T);
    }
done:
    free(acc);
    free(cf);
    free(cs);
    free(row);
}

static void ink_of(const ie_doc *d, float out[4], const uint8_t rgba[4]) {
    uint8_t rgb[3];
    doc_rgb_in(d, IE_CH_COLOUR, rgb, rgba);
    for (int c = 0; c < 3; c++) out[c] = rgb[c] * 257.0f;
    out[3] = rgba[3] * 257.0f;
}

/* The pixels of a shape, in the document's format. They reach up to one canvas
 * beyond the canvas on every side. NULL without memory. */
layer_px *doc_shape_render(const ie_doc *d, const ie_shape *s) {
    edges fill = { 0 }, outline = { 0 };
    fill.x0 = fill.y0 = outline.x0 = outline.y0 = 1e300;
    fill.x1 = fill.y1 = outline.x1 = outline.y1 = -1e300;
    layer_px *px = doc_px_new(d->fmt);
    bool ok = px && build_edges(s, &fill, &outline);
    const double x0 = fmax(fmin(fill.x0, outline.x0), -(double)d->w),
                 y0 = fmax(fmin(fill.y0, outline.y0), -(double)d->h);
    const double x1 = fmin(fmax(fill.x1, outline.x1), 2.0 * d->w), y1 = fmin(fmax(fill.y1, outline.y1), 2.0 * d->h);
    if (ok && x0 < x1 && y0 < y1) {
        const int64_t tx0 = (int64_t)floor(x0 / T), ty0 = (int64_t)floor(y0 / T);
        const int cols = (int)((int64_t)ceil(x1 / T) - tx0), rows = (int)((int64_t)ceil(y1 / T) - ty0);
        inks ink;
        ink_of(d, ink.fill, s->style.fill_rgba);
        ink_of(d, ink.stroke, s->style.stroke_rgba);
        paint_row *fr = (paint_row *)calloc((size_t)rows, sizeof *fr),
                  *sr = (paint_row *)calloc((size_t)rows, sizeof *sr);
        tile_job *jobs = (tile_job *)malloc((size_t)rows * (size_t)cols * sizeof *jobs);
        bool *failed = (bool *)calloc((size_t)rows * (size_t)cols, sizeof *failed);
        ok = fr && sr && jobs && failed;
        int n = 0;
        /* Tiles that no edge runs through and that look alike share their pixels. */
        ie_tile *same = NULL;
        float same_fill = -1, same_stroke = -1;
        for (int y = 0; ok && y < rows; y++) {
            ok = row_make(&fr[y], &fill, ty0 + y, tx0, cols, s->style.even_odd) &&
                 row_make(&sr[y], &outline, ty0 + y, tx0, cols, false);
            for (int x = 0; ok && x < cols; x++) {
                const bool whole = !fr[y].busy[x] && !sr[y].busy[x];
                const float a = fr[y].flat[x], b = sr[y].flat[x];
                if (whole && a * ink.fill[3] <= 0 && b * ink.stroke[3] <= 0) continue;
                const ie_tile_key k = ie_key(0, tx0 + x, ty0 + y);
                if (whole && same && a == same_fill && b == same_stroke) {
                    ie_tile_unref(ie_tile_store_swap(px->store, k, ie_tile_ref(same)));
                    ok = ie_tile_store_get(px->store, k) != NULL;
                    continue;
                }
                void *dst = ie_tile_store_write(px->store, k);
                if (!dst) {
                    ok = false;
                } else if (whole) {
                    uint8_t one[PX_MOST];
                    uint16_t wide[4];
                    if (d->fmt == IE_FMT_RGBA32F) {
                        shade(&ink, a, b, true, wide, 0);
                        ie_rgba_convert(d->fmt, one, IE_FMT_RGBA16, wide, 1);
                    } else
                        shade(&ink, a, b, d->fmt == IE_FMT_RGBA16, one, 0);
                    const size_t bpp = ie_format_bpp(d->fmt);
                    for (size_t p = 0; p < (size_t)T * T; p++) memcpy((uint8_t *)dst + p * bpp, one, bpp);
                    same = (ie_tile *)ie_tile_store_get(px->store, k);
                    same_fill = a;
                    same_stroke = b;
                } else {
                    const tile_job j = { dst, x, tx0 + x, ty0 + y, &fr[y], &sr[y] };
                    jobs[n++] = j;
                }
            }
        }
        if (ok && n) {
            const tile_jobs all = { jobs, &ink, d->fmt, s->style.even_odd, failed };
            ie_parallel(n, paint_tile, (void *)&all);
            for (int i = 0; i < n; i++) ok = ok && !failed[i];
        }
        for (int y = 0; y < rows; y++) {
            if (fr) row_free(&fr[y]);
            if (sr) row_free(&sr[y]);
        }
        free(fr);
        free(sr);
        free(jobs);
        free(failed);
    }
    free(fill.e);
    free(outline.e);
    if (!ok) {
        doc_px_unref(px);
        return NULL;
    }
    px->wide = doc_px_outside(d, px);
    return px;
}

/* ---- as text ----
 * Whole numbers only, so that no locale can change them; lengths are in
 * thousandths of a pixel. */

#define UNIT 1000.0

static long long milli(double v) { return llround(v * UNIT); }

char *ie_shape_write(const ie_shape *s) {
    const size_t cap = 256 + (size_t)s->n * 160;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    const ie_shape_style *st = &s->style;
    const uint8_t *f = st->fill_rgba, *k = st->stroke_rgba;
    size_t at = (size_t)snprintf(out, cap, "1 %d %d %d %d %d %d %d %d %d %d %d %lld %lld %lld %d %d %d", st->fill,
                                 st->stroke, st->even_odd, f[0], f[1], f[2], f[3], k[0], k[1], k[2], k[3],
                                 milli(st->width), milli(st->dash), milli(st->gap), (int)st->cap, (int)st->join, s->n);
    for (int i = 0; i < s->n && at < cap; i++) {
        const ie_anchor *a = &s->anchors[i];
        at += (size_t)snprintf(out + at, cap - at, " %lld %lld %lld %lld %lld %lld %d", milli(a->x), milli(a->y),
                               milli(a->in_x), milli(a->in_y), milli(a->out_x), milli(a->out_y), a->flags);
    }
    return out;
}

static bool next_number(const char **p, long long *v) {
    char *end;
    *v = strtoll(*p, &end, 10);
    const bool ok = end != *p && *v > -(1LL << 40) && *v < (1LL << 40);
    *p = end;
    return ok;
}

bool ie_shape_read(const char *text, ie_shape *s, ie_anchor **anchors) {
    long long h[18];
    for (int i = 0; i < 18; i++)
        if (!next_number(&text, &h[i])) return false;
    if (h[0] != 1 || h[17] < 1 || h[17] > IE_SHAPE_MAX_ANCHORS) return false;
    memset(s, 0, sizeof *s);
    ie_shape_style *st = &s->style;
    st->fill = h[1] != 0;
    st->stroke = h[2] != 0;
    st->even_odd = h[3] != 0;
    for (int c = 0; c < 4; c++) {
        st->fill_rgba[c] = (uint8_t)h[4 + c];
        st->stroke_rgba[c] = (uint8_t)h[8 + c];
    }
    st->width = (float)((double)h[12] / UNIT);
    st->dash = (float)((double)h[13] / UNIT);
    st->gap = (float)((double)h[14] / UNIT);
    st->cap = (int32_t)(h[15] & 3);
    st->join = (int32_t)(h[16] & 3);
    s->n = (int)h[17];
    ie_anchor *a = (ie_anchor *)calloc((size_t)s->n, sizeof *a);
    if (!a) return false;
    for (int i = 0; i < s->n; i++) {
        long long v[7];
        for (int k = 0; k < 7; k++)
            if (!next_number(&text, &v[k])) {
                free(a);
                return false;
            }
        a[i].x = (double)v[0] / UNIT;
        a[i].y = (double)v[1] / UNIT;
        a[i].in_x = (double)v[2] / UNIT;
        a[i].in_y = (double)v[3] / UNIT;
        a[i].out_x = (double)v[4] / UNIT;
        a[i].out_y = (double)v[5] / UNIT;
        a[i].flags = (uint8_t)v[6];
    }
    s->anchors = a;
    *anchors = a;
    return true;
}
