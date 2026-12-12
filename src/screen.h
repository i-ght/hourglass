// One monitor: its window, renderer and saver instance.
#pragma once
#include "hourglass.h"

typedef enum { SCREEN_IDLE, SCREEN_STARTED } ScreenStatus;

typedef struct {
    SDL_DisplayID display;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Rect bounds; // in desktop coordinates
    float refresh_rate;
    ScreenStatus status;
    void *state; // the saver's
} Screen;

// Screens start zeroed. A stopped screen keeps its hidden window and renderer
// for the next start, on any monitor: SDL 3.4.2 segfaults if one Vulkan renderer
// is destroyed while others live.
Result screen_start(Screen *const s, const Saver *const saver, const SDL_DisplayID display,
                    const double time);
Result screen_place(Screen *const s); // (re)show the window on its monitor
void screen_draw(const Screen *const s, const Saver *const saver, const double time,
                 const double dt);
void screen_stop(Screen *const s, const Saver *const saver); // no-op unless started
