#include "screen.h"

static Frame begin_frame(SDL_Renderer *const renderer, const double time, const double dt) {
    int w = 0, h = 0;
    SDL_SetRenderTarget(renderer, NULL);
    SDL_SetRenderScale(renderer, 1, 1);
    SDL_GetRenderOutputSize(renderer, &w, &h);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    return (Frame){.renderer = renderer, .w = w, .h = h, .time = time, .dt = dt};
}

static Result measure(Screen *const s) {
    const SDL_DisplayMode *const mode = SDL_GetDesktopDisplayMode(s->display);
    s->refresh_rate = mode ? mode->refresh_rate : 0;
    return SDL_GetDisplayBounds(s->display, &s->bounds) ? RESULT_OK : RESULT_FAILED;
}

static SDL_Window *create_window(const SDL_DisplayID display) {
    // The position picks the monitor, so it must be set at creation.
    const SDL_PropertiesID props = SDL_CreateProperties();
    const Sint64 pos = SDL_WINDOWPOS_CENTERED_DISPLAY(display);
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "hourglass");
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, pos);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, pos);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 1366);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 768);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                          SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    SDL_Window *const window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
}

// An existing window must be hidden first.
Result screen_place(Screen *const s) {
    if (measure(s) != RESULT_OK) return RESULT_FAILED;
    if (!s->window) {
        s->window = create_window(s->display);
        return s->window ? RESULT_OK : RESULT_FAILED;
    }
    const int pos = SDL_WINDOWPOS_CENTERED_DISPLAY(s->display);
    SDL_SetWindowFullscreen(s->window, false);
    SDL_SetWindowPosition(s->window, pos, pos);
    SDL_SetWindowFullscreen(s->window, true);
    SDL_RestoreWindow(s->window); // else it comes back minimized, if it was
    SDL_ShowWindow(s->window);
    SDL_SyncWindow(s->window);
    return RESULT_OK;
}

Result screen_start(Screen *const s, const Saver *const saver, const SDL_DisplayID display,
                    const double time) {
    s->display = display;
    if (screen_place(s) != RESULT_OK) return RESULT_FAILED;

    if (!s->renderer) s->renderer = SDL_CreateRenderer(s->window, NULL);
    if (s->renderer) {
        const Frame f = begin_frame(s->renderer, time, 0);
        s->state = NULL;
        if (!saver->init || saver->init(&s->state, &f) == RESULT_OK) {
            s->status = SCREEN_STARTED;
            return RESULT_OK;
        }
    }
    SDL_HideWindow(s->window);
    return RESULT_FAILED;
}

void screen_draw(const Screen *const s, const Saver *const saver, const double time,
                 const double dt) {
    const Frame f = begin_frame(s->renderer, time, dt);
    saver->draw(s->state, &f);
    SDL_RenderPresent(s->renderer);
}

void screen_stop(Screen *const s, const Saver *const saver) {
    if (s->status != SCREEN_STARTED) return;
    if (saver->quit) saver->quit(s->state);
    s->state = NULL;
    s->status = SCREEN_IDLE;
    SDL_HideWindow(s->window);
}
