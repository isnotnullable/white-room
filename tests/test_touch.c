/* SPDX-License-Identifier: MIT */
/* What fingers on a touch screen turn into. */
#include "touch.h"

#include <stdio.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

static struct {
    int downs, ups, moves, cancels, taps, views;
    float x, y, dx, dy, zoom;
    bool held;
} g;

static void on_mouse(void *u, const SDL_Event *e) {
    (void)u;
    if (e->type == SDL_EVENT_MOUSE_MOTION) {
        g.moves++;
        if (e->motion.x >= 0) {
            g.x = e->motion.x;
            g.y = e->motion.y;
        }
    } else if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        CHECK(!g.held);
        g.downs++;
        g.held = true;
        CHECK(e->button.x == g.x && e->button.y == g.y);
    } else {
        CHECK(g.held);
        g.ups++;
        g.held = false;
    }
}
static void on_view(void *u, float dx, float dy, float zoom, float cx, float cy) {
    (void)u;
    (void)cx;
    (void)cy;
    g.views++;
    g.dx += dx;
    g.dy += dy;
    g.zoom *= zoom;
}
static void on_cancel(void *u) {
    (void)u;
    CHECK(g.held);
    g.cancels++;
}
static void on_tap(void *u, int n) {
    (void)u;
    g.taps = n;
}
static bool on_canvas(void *u, float x, float y) {
    (void)u;
    (void)x;
    return y < 800;
} /* below are buttons */

static touch t;
static Uint64 now;

static void start(void) {
    const touch_host h = { NULL, on_mouse, on_view, on_cancel, on_tap, on_canvas };
    memset(&g, 0, sizeof g);
    g.zoom = 1;
    now = 1000000000;
    touch_init(&t, &h, 1);
}

static void send(Uint32 type, SDL_FingerID id, float x, float y, int ms) {
    SDL_Event e;
    SDL_zero(e);
    now += (Uint64)ms * SDL_NS_PER_MS;
    e.type = type;
    e.tfinger.timestamp = now;
    e.tfinger.fingerID = id;
    e.tfinger.x = x / 400;
    e.tfinger.y = y / 1000;
    touch_tick(&t, now);
    CHECK(touch_event(&t, &e, 400, 1000));
}
#define DOWN(id, x, y, ms) send(SDL_EVENT_FINGER_DOWN, id, x, y, ms)
#define MOVE(id, x, y, ms) send(SDL_EVENT_FINGER_MOTION, id, x, y, ms)
#define UP(id, x, y, ms)   send(SDL_EVENT_FINGER_UP, id, x, y, ms)

static void test_button(void) {
    start();
    DOWN(1, 50, 900, 0);
    CHECK(g.held); /* at once */
    UP(1, 50, 900, 40);
    CHECK(g.downs == 1 && g.ups == 1 && !g.held);
}

static void test_stroke(void) {
    start();
    DOWN(1, 100, 100, 0);
    CHECK(!g.held && touch_waiting(&t));
    MOVE(1, 103, 100, 10);
    CHECK(!g.held);
    MOVE(1, 130, 100, 10);
    CHECK(g.held && SDL_fabsf(g.x - 130) < 0.01f);
    DOWN(2, 300, 300, 900); /* a resting hand does not disturb it */
    MOVE(2, 330, 330, 10);
    MOVE(1, 150, 120, 10);
    CHECK(g.held && !g.cancels && !g.views);
    UP(1, 150, 120, 10);
    CHECK(!g.held);
    MOVE(2, 200, 200, 10);
    CHECK(!g.held && !g.views);
    UP(2, 200, 200, 10);
    CHECK(g.downs == 1 && g.ups == 1 && !g.taps);
}

static void test_hold_and_tap(void) {
    start();
    DOWN(1, 100, 100, 0);
    touch_tick(&t, now + 100 * SDL_NS_PER_MS);
    CHECK(g.held); /* a dot grows under a resting finger */
    UP(1, 100, 100, 200);
    CHECK(g.downs == 1 && g.ups == 1);
    start();
    t.tap_only = true;
    DOWN(1, 100, 100, 0);
    touch_tick(&t, now + 200 * SDL_NS_PER_MS);
    CHECK(!g.held);
    UP(1, 100, 100, 250);
    CHECK(g.downs == 1 && g.ups == 1);
}

static void test_pinch(void) {
    start();
    DOWN(1, 100, 100, 0);
    DOWN(2, 200, 100, 30);
    MOVE(1, 50, 100, 10);
    MOVE(2, 250, 100, 10);
    CHECK(!g.downs && g.views == 2 && SDL_fabsf(g.zoom - 2) < 0.01f && SDL_fabsf(g.dx) < 0.01f);
    MOVE(1, 60, 150, 10);
    MOVE(2, 260, 150, 10);
    CHECK(SDL_fabsf(g.dx - 10) < 0.01f && SDL_fabsf(g.dy - 50) < 0.01f);
    UP(1, 60, 150, 10);
    const int before = g.views;
    MOVE(2, 100, 300, 10); /* the last finger neither draws nor moves the view */
    CHECK(g.views == before && !g.downs);
    UP(2, 100, 300, 10);
    CHECK(!g.taps);
    DOWN(1, 100, 100, 100);
    MOVE(1, 150, 100, 10);
    CHECK(g.held);
    UP(1, 150, 100, 10);
}

/* The second finger comes just after the first began a stroke. */
static void test_late_pinch(void) {
    start();
    DOWN(1, 100, 100, 0);
    MOVE(1, 130, 100, 10);
    CHECK(g.held);
    DOWN(2, 200, 100, 80);
    CHECK(!g.held && g.cancels == 1);
    MOVE(2, 240, 100, 10);
    CHECK(g.views == 1 && g.downs == 1);
    UP(2, 240, 100, 10);
    UP(1, 130, 100, 10);
    CHECK(g.ups == 1 && !g.taps);
}

static void test_taps(void) {
    start();
    DOWN(1, 100, 100, 0);
    DOWN(2, 200, 100, 20);
    MOVE(2, 202, 101, 10);
    UP(1, 100, 100, 50);
    UP(2, 200, 100, 20);
    CHECK(g.taps == 2 && !g.views && !g.downs);
    start();
    DOWN(1, 100, 100, 0);
    DOWN(2, 200, 100, 20);
    DOWN(3, 300, 100, 20);
    UP(3, 300, 100, 50);
    UP(1, 100, 100, 10);
    UP(2, 200, 100, 20);
    CHECK(g.taps == 3);
    start();
    DOWN(1, 100, 100, 0);
    DOWN(2, 200, 100, 20);
    UP(1, 100, 100, 900);
    UP(2, 200, 100, 20);
    CHECK(!g.taps);
}

static void test_pen_mode(void) {
    start();
    t.draw = false;
    DOWN(1, 100, 100, 0);
    MOVE(1, 140, 130, 200);
    CHECK(!g.downs && g.dx == 40 && g.dy == 30 && g.zoom == 1);
    UP(1, 140, 130, 10);
    CHECK(!g.taps && !g.downs);
}

static void test_lost_fingers(void) {
    start();
    DOWN(1, 100, 100, 0);
    MOVE(1, 140, 130, 20);
    send(SDL_EVENT_FINGER_CANCELED, 1, 140, 130, 10);
    CHECK(g.cancels == 1 && !g.held);
    DOWN(1, 100, 100, 100);
    MOVE(1, 140, 130, 20);
    touch_reset(&t);
    CHECK(!g.held && t.count == 0);
    MOVE(1, 150, 130, 20);
    UP(1, 150, 130, 20);
    CHECK(!g.held && g.downs == 2 && g.ups == 2);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    test_button();
    test_stroke();
    test_hold_and_tap();
    test_pinch();
    test_late_pinch();
    test_taps();
    test_pen_mode();
    test_lost_fingers();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
