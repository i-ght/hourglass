#include "screens.h"

static Screen *find_started(const Screens *const screens, const SDL_DisplayID display) {
    for (int i = 0; i < screens->count; i++) {
        Screen *const s = &screens->items[i];
        if (s->status == SCREEN_STARTED && s->display == display) return s;
    }
    return NULL;
}

static Screen *get_spare(Screens *const screens) {
    for (int i = 0; i < screens->count; i++)
        if (screens->items[i].status == SCREEN_IDLE) return &screens->items[i];

    Screen *const items =
        SDL_realloc(screens->items, (screens->count + 1) * sizeof *screens->items);
    if (!items) return NULL;
    screens->items = items;
    items[screens->count] = (Screen){.status = SCREEN_IDLE};
    return &items[screens->count++];
}

static void stop_missing(const Screens *const screens, const Saver *const saver,
                         const SDL_DisplayID *const displays, const int count) {
    for (int i = 0; i < screens->count; i++) {
        int d = 0;
        while (d < count && displays[d] != screens->items[i].display) d++;
        if (d == count) screen_stop(&screens->items[i], saver);
    }
}

// Waiting for vsync on every monitor in turn would slow all of them down, so
// only the fastest one sets the pace.
static Pace set_pace(const Screens *const screens) {
    const Screen *fastest = NULL;
    for (int i = 0; i < screens->count; i++) {
        const Screen *const s = &screens->items[i];
        if (s->status != SCREEN_STARTED) continue;
        SDL_SetRenderVSync(s->renderer, 0);
        if (!fastest || s->refresh_rate > fastest->refresh_rate) fastest = s;
    }
    return fastest && SDL_SetRenderVSync(fastest->renderer, 1) ? PACE_VSYNC : PACE_SLEEP;
}

Result screens_sync(Screens *const screens, const Saver *const saver, const double time) {
    int count = 0;
    SDL_DisplayID *const displays = SDL_GetDisplays(&count);
    if (!displays) return RESULT_FAILED;
    Result result = RESULT_OK;

    stop_missing(screens, saver, displays, count);
    // The window of an unplugged monitor lands on another one, and SDL minimizes
    // what was fullscreen there. Wayland can't unminimize, so re-show them all.
    for (int i = 0; i < screens->count; i++)
        if (screens->items[i].status == SCREEN_STARTED) SDL_HideWindow(screens->items[i].window);
    for (int i = 0; i < count; i++) {
        Screen *const playing = find_started(screens, displays[i]);
        Screen *const s = playing ? playing : get_spare(screens);
        const Result r = playing ? screen_place(s)
                         : s     ? screen_start(s, saver, displays[i], time)
                                 : RESULT_FAILED;
        if (r != RESULT_OK) result = r;
    }
    screens->pace = set_pace(screens);

    SDL_free(displays);
    return result;
}

void screens_draw(const Screens *const screens, const Saver *const saver, const double time,
                  const double dt) {
    for (int i = 0; i < screens->count; i++)
        if (screens->items[i].status == SCREEN_STARTED)
            screen_draw(&screens->items[i], saver, time, dt);
    if (screens->pace == PACE_SLEEP) SDL_Delay(16);
}

void screens_stop(Screens *const screens, const Saver *const saver) {
    for (int i = 0; i < screens->count; i++) screen_stop(&screens->items[i], saver);
    SDL_free(screens->items);
    *screens = (Screens){.count = 0};
}
