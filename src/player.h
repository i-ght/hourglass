// Plays a saver on every monitor until the user does something.
#pragma once
#include "hourglass.h"

// On failure, SDL_GetError() says why. Call once per process, then player_quit().
Result player_run(const Saver *const saver);
void player_quit(void);
