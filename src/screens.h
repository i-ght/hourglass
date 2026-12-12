// All monitors, kept in step with what's plugged in.
#pragma once
#include "screen.h"

typedef enum { PACE_SLEEP, PACE_VSYNC } Pace;

typedef struct {
    Screen *items; // idle ones are spares
    int count;
    Pace pace;
} Screens; // starts zeroed

// Starts savers on new monitors and stops them on missing ones. If a monitor
// fails, the rest still play; the next sync retries it.
Result screens_sync(Screens *const screens, const Saver *const saver, const double time);
// Waits for the next frame, even with no monitors.
void screens_draw(const Screens *const screens, const Saver *const saver, const double time,
                  const double dt);
void screens_stop(Screens *const screens, const Saver *const saver);
