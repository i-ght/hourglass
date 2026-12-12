// Decides which input ends the show.
#pragma once
#include "screens.h"

typedef enum { LOOP_RUN, LOOP_STOP } Loop;
typedef enum { MOUSE_UNSEEN, MOUSE_SEEN } MouseStatus;

typedef struct {
    MouseStatus status;
    float x, y; // where it rested, in desktop coordinates
} Mouse;

// Mouse starts zeroed; zero it again when monitors change. elapsed is seconds
// since then.
Loop input_handle(Mouse *const mouse, const SDL_Event *const e, const Screens *const screens,
                  const double elapsed);
