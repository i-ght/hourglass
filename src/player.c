#include "player.h"
#include "input.h"
#include "screens.h"

typedef enum { LAYOUT_SAME, LAYOUT_CHANGED } Layout;

static double now(void) { return SDL_GetTicksNS() / 1e9; }

static Layout check_layout(const SDL_Event *const e) {
    switch (e->type) {
    case SDL_EVENT_DISPLAY_ADDED:
    case SDL_EVENT_DISPLAY_REMOVED:
    case SDL_EVENT_DISPLAY_MOVED:
    case SDL_EVENT_DISPLAY_ORIENTATION:
    case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
        return LAYOUT_CHANGED;
    }
    return LAYOUT_SAME;
}

static void play(const Saver *const saver, Screens *const screens) {
    static const double SETTLE_SECONDS = 0.25; // monitor changes come in bursts

    const double start = now();
    Mouse mouse = {.status = MOUSE_UNSEEN};
    double last = 0, changed = 0; // changed: when the monitors last did
    Layout layout = LAYOUT_SAME;

    for (Loop loop = LOOP_RUN; loop == LOOP_RUN;) {
        const double t = now() - start;

        for (SDL_Event e; SDL_PollEvent(&e);) {
            if (check_layout(&e) == LAYOUT_CHANGED) {
                layout = LAYOUT_CHANGED;
                mouse = (Mouse){.status = MOUSE_UNSEEN};
                changed = t;
            }
            if (input_handle(&mouse, &e, screens, t - changed) == LOOP_STOP) loop = LOOP_STOP;
        }
        if (loop == LOOP_STOP) break;

        if (layout == LAYOUT_CHANGED && t - changed > SETTLE_SECONDS) {
            if (screens_sync(screens, saver, t) != RESULT_OK)
                SDL_Log("hourglass: monitor skipped: %s", SDL_GetError());
            layout = LAYOUT_SAME;
            mouse = (Mouse){.status = MOUSE_UNSEEN};
            changed = now() - start; // moving windows causes input too
        }

        screens_draw(screens, saver, t, t - last);
        last = t;
    }
}

Result player_run(const Saver *const saver) {
    // Our own windows take focus from each other.
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    // By default SDL keeps the desktop awake, blocking auto-lock and monitor sleep.
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) return RESULT_FAILED;

    Screens screens = {.count = 0};
    const Result result = screens_sync(&screens, saver, 0);
    if (result == RESULT_OK) {
        SDL_HideCursor();
        play(saver, &screens);
    }

    screens_stop(&screens, saver);
    return result;
}

void player_quit(void) {
    int count = 0, vulkan = 0;
    SDL_Window **const windows = SDL_GetWindows(&count);
    for (int i = 0; windows && i < count; i++) {
        SDL_Renderer *const renderer = SDL_GetRenderer(windows[i]);
        const char *const name = renderer ? SDL_GetRendererName(renderer) : NULL;
        if (name && !SDL_strcmp(name, "vulkan")) vulkan++;
    }
    SDL_free(windows);

    // SDL 3.4.2 segfaults destroying a second Vulkan renderer. Then leave it all to
    // the system, which frees it when we exit.
    if (vulkan < 2) SDL_Quit();
}
