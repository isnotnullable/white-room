/* SPDX-License-Identifier: MIT */
/* Fingers and pens on a touch screen. One finger becomes a mouse, two fingers
 * move and zoom the view, and a tap with two or three fingers is undo or redo.
 * SDL's own finger-to-mouse translation must be off, see touch_hints. */
#ifndef APP_TOUCH_H
#define APP_TOUCH_H
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct touch_host {
    void  *user;
    void (*mouse)(void *user, const SDL_Event *e);     /* a motion or button event to handle like a mouse's */
    void (*view)(void *user, float dx, float dy, float zoom, float cx, float cy);  /* window coordinates */
    void (*cancel)(void *user);                        /* undo what the last press began */
    void (*tap)(void *user, int fingers);              /* 2 or 3 */
    bool (*on_canvas)(void *user, float x, float y);
} touch_host;

typedef enum touch_mode { TOUCH_NONE, TOUCH_UI, TOUCH_WAIT, TOUCH_DRAW, TOUCH_VIEW, TOUCH_IGNORE } touch_mode;

typedef struct touch {
    touch_host   host;
    SDL_WindowID window;
    float        slop;                  /* a finger that moves less stays put */
    bool         draw;                  /* fingers draw; otherwise one finger moves the view */
    bool         tap_only;              /* the tool acts on a click: wait for the finger to lift */
    touch_mode   mode;
    struct { SDL_FingerID id; float x, y; } finger[3];
    int          count, most;           /* fingers down now, and at most since the first */
    bool         moved;
    float        x0, y0, mx, my;        /* the first press; the last mouse position */
    Uint64       t0;
} touch;

/* Before SDL_Init. */
void touch_hints(void);
void touch_init(touch *t, const touch_host *host, SDL_WindowID window);
/* Finger events, with the window size. Returns true when e was one. */
bool touch_event(touch *t, const SDL_Event *e, float w, float h);
/* Once per frame. A press waits a moment, in case a second finger follows. */
void touch_tick(touch *t, Uint64 now_ns);
bool touch_waiting(const touch *t);
/* Forget all fingers, for example when the app goes to the background. */
void touch_reset(touch *t);

#ifdef __cplusplus
}
#endif
#endif
