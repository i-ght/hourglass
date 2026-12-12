// Waits for the user to go idle, then plays. Wayland only (ext-idle-notify).
#pragma once
#include "hourglass.h"

// Runs play(saver) in a child process each time the user has been idle for that
// long. Apps that inhibit idling, like video players, hold it off.
// Returns only on failure; SDL_GetError() says why.
Result idle_run(const int seconds, const Saver *const saver,
                int (*const play)(const Saver *const saver));
