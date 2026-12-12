# hourglass

Screensavers for Linux, in C and [SDL3](https://libsdl.org). A modular reimagining of
[XScreenSaver](https://www.jwz.org/xscreensaver/).

## Build

```sh
sudo apt install build-essential pkg-config libsdl3-dev libwayland-dev wayland-protocols
./build.sh   # makes bin/hourglass
./clean.sh   # removes it
```

## Run

```sh
bin/hourglass hourglass             # play one now
bin/hourglass --idle 300 hourglass  # play it whenever you've been idle for 5 minutes
bin/hourglass --help                # list them all
```

It fills every monitor, including any you plug in while it plays. Move the mouse, click or
press a key to leave.

`--idle` needs a Wayland desktop that supports `ext-idle-notify`, such as KDE Plasma. Video
players and other apps that keep the screen awake hold it off. It doesn't lock the screen.

## Savers

| Name | |
|---|---|
| `cheshire` | The sun grins, fades away, and leaves the grin |
| `colorwheel` | A rainbow sun turns over rippling water |
| `dragon` | A line unfolds into a dragon curve, and straightens again |
| `firmament` | An old star chart folds itself into the night sky |
| `hello` | Hello, world! |
| `hourglass` | Black sand glows like lava as it falls |
| `orrery` | Sunlit planets fall out of line and back in |
| `ouroboros` | Half light, half dark, a snake swallows its tail and lets it out |
| `polestar` | Straight up from the North Pole, as the north star changes |
| `pulse` | A wave spreads through a checkerboard |
| `spiral-checkerboard` | A starry checkerboard twists into Escher's Print Gallery and back |
| `starfish` | A throbbing star leaves bands of color |
| `vortex` | Cool and quiet in, hot and noisy out, and round again |
| `whirlpool` | A whirlpool opens in a forest pool, and the trees pour in |

Four also run in a browser: open `codex.html` (the dragon curve), `ouroboros.html`, `pulse.html`
or `spiral-checkerboard.html`, and double-click for full screen.

## Add a saver

Put a file in `src/savers/` and rebuild. Nothing else needs to change.

```c
#include "hourglass.h"

static void draw(void *const state, const Frame *const f) {
    (void)state;
    const float x = (float)(f->w / 2.0 * (1 + SDL_sin(f->time)));
    SDL_SetRenderDrawColor(f->renderer, 255, 120, 0, 255);
    SDL_RenderFillRect(f->renderer, &(SDL_FRect){x - 50, f->h / 2.0f - 50, 100, 100});
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {.name = "square", .description = "A square swings", .draw = draw};
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
```

For one that remembers things between frames, add `init` and `quit`.
[`src/hourglass.h`](src/hourglass.h) explains them.

## Debug

Run `valgrind bin/hourglass hourglass` from this folder, so that it finds `.valgrindrc`, which
hides errors that come from graphics drivers and system libraries.

## Credits

Full notices are in the files named.

- `starfish.c` is ported from XScreenSaver, copyright (c) 1997-2018 Jamie Zawinski.
- `firmament-data.c` has stars, constellations and the Milky Way from
  [d3-celestial](https://github.com/ofrohn/d3-celestial), copyright (c) 2015 Olaf Frohn, and
  lettering from the Hershey Fonts, by Dr. A. V. Hershey of the U.S. National Bureau of
  Standards, in a format by James Hurt of Cognition, Inc.
- `polestar-data.c` has stars from the Yale Bright Star Catalogue, and precession by Vondrák,
  Capitaine and Wallace by way of [ERFA](https://github.com/liberfa/erfa), copyright (c)
  2013-2023 NumFOCUS Foundation.
