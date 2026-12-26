/* SPDX-License-Identifier: MIT */
/* The histogram of the view, counted tile by tile. */
#include "ie/ie_histogram.h"

#include "ie/ie_canvas.h"

#include <string.h>

#define MOST_PIXELS (1024 * 1024) /* of the reduced copy that is counted */

/* The view versions of all tiles of a level, in one number. */
static uint64_t stamp_of(const ie_doc *d, int level, int nx, int ny) {
    uint64_t s = 1469598103934665603u; /* FNV-1a */
    for (int ty = 0; ty < ny; ty++)
        for (int tx = 0; tx < nx; tx++) s = (s ^ ie_doc_view_version(d, level, tx, ty)) * 1099511628211u;
    return s;
}

bool ie_histogram_step(ie_histogram *h, ie_doc *d, int budget) {
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE) return true;
    const int w = ie_doc_width(d), height = ie_doc_height(d);
    int level = 0;
    while (level > ie_doc_min_level(d) && (int64_t)(w >> -level) * (height >> -level) > MOST_PIXELS) level--;
    const int step = 1 << -level;
    const int lw = (w + step - 1) / step, lh = (height + step - 1) / step;
    const int nx = (lw + IE_TILE_SIZE - 1) / IE_TILE_SIZE, ny = (lh + IE_TILE_SIZE - 1) / IE_TILE_SIZE;

    if (h->doc != d || h->level != level || h->width != w || h->height != height) {
        h->doc = d;
        h->level = level;
        h->width = w;
        h->height = height;
        h->counting = h->have = false;
    }
    if (!h->counting) {
        const uint64_t now = stamp_of(d, level, nx, ny);
        if (h->have && now == h->stamp) return true;
        h->counting = true;
        h->counting_stamp = now;
        h->next = 0;
        memset(h->work, 0, sizeof h->work);
    }
    for (; h->next < nx * ny; h->next++) {
        const int tx = h->next % nx, ty = h->next / nx;
        if (!ie_doc_view_prepare(d, level, tx, ty, &budget)) return false;
        const uint8_t *px = ie_doc_view_tile(d, level, tx, ty);
        if (!px) continue; /* nothing there */
        const int cw = lw - tx * IE_TILE_SIZE < IE_TILE_SIZE ? lw - tx * IE_TILE_SIZE : IE_TILE_SIZE;
        const int ch = lh - ty * IE_TILE_SIZE < IE_TILE_SIZE ? lh - ty * IE_TILE_SIZE : IE_TILE_SIZE;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                const uint8_t *p = px + (size_t)(y * IE_TILE_SIZE + x) * 4;
                if (!p[3]) continue;
                h->work[0][p[0]]++;
                h->work[1][p[1]]++;
                h->work[2][p[2]]++;
                h->work[3][(p[0] * 54 + p[1] * 183 + p[2] * 19 + 128) >> 8]++; /* Rec. 709 */
            }
    }
    memcpy(h->r, h->work[0], sizeof h->r);
    memcpy(h->g, h->work[1], sizeof h->g);
    memcpy(h->b, h->work[2], sizeof h->b);
    memcpy(h->l, h->work[3], sizeof h->l);
    h->serial++;
    h->counting = false;
    h->have = true;
    h->stamp = h->counting_stamp;
    return h->stamp == stamp_of(d, level, nx, ny);
}
