// Plays a saver on every monitor until the user does something.
#pragma once
#include "hourglass.h"

// Call once per process: windows are left for exit to clean up.
// On failure, SDL_GetError() says why.
Result player_run(const Saver *const saver);
