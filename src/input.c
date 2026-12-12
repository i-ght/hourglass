#include "input.h"

static const double GRACE_SECONDS = 0.5; // ignore input the windows' own appearance causes

// Mouse events are window-relative; compare in desktop coordinates so that
// crossing between monitors isn't a jump.
static Loop on_motion(Mouse *const mouse, const SDL_MouseMotionEvent *const e,
                      const Screens *const screens, const double elapsed) {
    static const float MOVE_THRESHOLD = 8; // ignore a jostled desk

    float x = e->x, y = e->y;
    for (int i = 0; i < screens->count; i++) {
        const Screen *const s = &screens->items[i];
        if (s->status != SCREEN_STARTED || SDL_GetWindowID(s->window) != e->windowID) continue;
        x += s->bounds.x;
        y += s->bounds.y;
    }
    if (elapsed < GRACE_SECONDS || mouse->status == MOUSE_UNSEEN) {
        *mouse = (Mouse){MOUSE_SEEN, x, y};
        return LOOP_RUN;
    }
    const float moved = SDL_fabsf(x - mouse->x) + SDL_fabsf(y - mouse->y);
    return moved > MOVE_THRESHOLD ? LOOP_STOP : LOOP_RUN;
}

Loop input_handle(Mouse *const mouse, const SDL_Event *const e, const Screens *const screens,
                  const double elapsed) {
    switch (e->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: // QUIT only follows the last window
        return LOOP_STOP;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_FINGER_DOWN:
        return elapsed < GRACE_SECONDS ? LOOP_RUN : LOOP_STOP;
    case SDL_EVENT_MOUSE_MOTION:
        return on_motion(mouse, &e->motion, screens, elapsed);
    }
    return LOOP_RUN;
}
