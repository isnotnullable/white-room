/* SPDX-License-Identifier: MIT */
#include "touch.h"

#define WAIT_NS   (70 * SDL_NS_PER_MS)  /* before a resting finger starts to draw */
#define SECOND_NS (300 * SDL_NS_PER_MS) /* a second finger this late no longer means the view */
#define TAP_NS    (300 * SDL_NS_PER_MS)

void touch_hints(void) {
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_PEN_TOUCH_EVENTS, "0");
}

void touch_init(touch *t, const touch_host *host, SDL_WindowID window) {
    SDL_zerop(t);
    t->host = *host;
    t->window = window;
    t->slop = 8;
    t->draw = true;
}

static void move_mouse(touch *t, float x, float y, bool down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.timestamp = SDL_GetTicksNS();
    e.motion.windowID = t->window;
    e.motion.which = SDL_TOUCH_MOUSEID;
    e.motion.state = down ? SDL_BUTTON_LMASK : 0;
    e.motion.x = x;
    e.motion.y = y;
    e.motion.xrel = x - t->mx;
    e.motion.yrel = y - t->my;
    t->mx = x;
    t->my = y;
    t->host.mouse(t->host.user, &e);
}

static void button(touch *t, bool down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.timestamp = SDL_GetTicksNS();
    e.button.windowID = t->window;
    e.button.which = SDL_TOUCH_MOUSEID;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = t->mx;
    e.button.y = t->my;
    t->host.mouse(t->host.user, &e);
}

static void press(touch *t) {
    move_mouse(t, t->x0, t->y0, false);
    button(t, true);
}

/* Nothing hovers once the finger is gone. */
static void lift(touch *t) {
    button(t, false);
    move_mouse(t, -1, -1, false);
}

static int find(const touch *t, SDL_FingerID id) {
    for (int i = 0; i < t->count; i++)
        if (t->finger[i].id == id) return i;
    return -1;
}

/* Middle of the first two fingers and the distance between them. */
static void pair(const touch *t, float *cx, float *cy, float *apart) {
    const float x = t->finger[0].x, y = t->finger[0].y;
    if (t->count < 2) {
        *cx = x;
        *cy = y;
        *apart = 0;
        return;
    }
    *cx = (x + t->finger[1].x) * 0.5f;
    *cy = (y + t->finger[1].y) * 0.5f;
    *apart = SDL_sqrtf((x - t->finger[1].x) * (x - t->finger[1].x) + (y - t->finger[1].y) * (y - t->finger[1].y));
}

static void down(touch *t, SDL_FingerID id, float x, float y, Uint64 now) {
    if (t->count == (int)SDL_arraysize(t->finger)) {
        t->moved = true;
        return;
    } /* a whole hand is not a tap */
    if (find(t, id) >= 0) return;
    const int i = t->count++;
    t->finger[i].id = id;
    t->finger[i].x = x;
    t->finger[i].y = y;
    t->most = SDL_max(t->most, t->count);
    if (i == 0) {
        t->x0 = x;
        t->y0 = y;
        t->t0 = now;
        t->most = 1;
        t->moved = false;
        if (!t->host.on_canvas(t->host.user, x, y)) {
            t->mode = TOUCH_UI;
            press(t);
        } else
            t->mode = t->draw ? TOUCH_WAIT : TOUCH_VIEW;
        return;
    }
    if (t->mode == TOUCH_WAIT)
        t->mode = TOUCH_VIEW;
    else if (t->mode == TOUCH_DRAW && now - t->t0 < SECOND_NS) { /* the first finger only came early */
        t->host.cancel(t->host.user);
        lift(t);
        t->mode = TOUCH_VIEW;
    }
}

static void motion(touch *t, SDL_FingerID id, float x, float y) {
    const int i = find(t, id);
    if (i < 0) return;
    float cx, cy, apart, cx2, cy2, apart2;
    pair(t, &cx, &cy, &apart);
    const float dx = x - t->x0, dy = y - t->y0;
    if (i == 0 && dx * dx + dy * dy > t->slop * t->slop) t->moved = true;
    switch (t->mode) {
    case TOUCH_VIEW: {
        const float fx = x - t->finger[i].x, fy = y - t->finger[i].y;
        /* Until a finger has really moved, this may still be a tap. */
        if (!t->moved && fx * fx + fy * fy <= t->slop * t->slop) return;
        t->moved = true;
        t->finger[i].x = x;
        t->finger[i].y = y;
        if (i > 1 || (t->count == 1 && t->most > 1)) return; /* left over from two fingers */
        pair(t, &cx2, &cy2, &apart2);
        t->host.view(t->host.user, cx2 - cx, cy2 - cy, apart > 1 && apart2 > 1 ? apart2 / apart : 1.0f, cx2, cy2);
        return;
    }
    case TOUCH_WAIT:
        t->finger[i].x = x;
        t->finger[i].y = y;
        if (i || !t->moved) return;
        t->mode = TOUCH_DRAW;
        press(t);
        move_mouse(t, x, y, true);
        return;
    case TOUCH_UI:
    case TOUCH_DRAW:
        t->finger[i].x = x;
        t->finger[i].y = y;
        if (i == 0) move_mouse(t, x, y, true);
        return;
    default:
        t->finger[i].x = x;
        t->finger[i].y = y;
        return;
    }
}

static void up(touch *t, SDL_FingerID id, bool cancelled, Uint64 now) {
    const int i = find(t, id);
    if (i < 0) return;
    if (i == 0) {
        if (t->mode == TOUCH_WAIT && !cancelled) {
            press(t);
            lift(t);
        } else if (t->mode == TOUCH_UI || t->mode == TOUCH_DRAW) {
            if (cancelled && t->mode == TOUCH_DRAW) t->host.cancel(t->host.user);
            lift(t);
        }
        if (t->mode != TOUCH_VIEW) t->mode = TOUCH_IGNORE; /* until the others are gone too */
    }
    if (cancelled) t->moved = true;
    t->count--;
    for (int k = i; k < t->count; k++) t->finger[k] = t->finger[k + 1];
    if (t->count) return;
    if (t->mode == TOUCH_VIEW && !t->moved && t->most > 1 && now - t->t0 < TAP_NS) t->host.tap(t->host.user, t->most);
    t->mode = TOUCH_NONE;
}

bool touch_event(touch *t, const SDL_Event *e, float w, float h) {
    if (e->type < SDL_EVENT_FINGER_DOWN || e->type > SDL_EVENT_FINGER_CANCELED) return false;
    const float x = e->tfinger.x * w, y = e->tfinger.y * h;
    const Uint64 now = e->tfinger.timestamp;
    switch (e->type) {
    case SDL_EVENT_FINGER_DOWN: down(t, e->tfinger.fingerID, x, y, now); break;
    case SDL_EVENT_FINGER_MOTION: motion(t, e->tfinger.fingerID, x, y); break;
    default: up(t, e->tfinger.fingerID, e->type == SDL_EVENT_FINGER_CANCELED, now); break;
    }
    return true;
}

bool touch_waiting(const touch *t) { return t->mode == TOUCH_WAIT && !t->tap_only; }

void touch_tick(touch *t, Uint64 now) {
    if (!touch_waiting(t) || now < t->t0 + WAIT_NS) return;
    t->mode = TOUCH_DRAW;
    press(t);
}

void touch_reset(touch *t) {
    if (t->mode == TOUCH_UI || t->mode == TOUCH_DRAW) lift(t);
    t->mode = TOUCH_NONE;
    t->count = t->most = 0;
}
