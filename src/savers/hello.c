#include "hourglass.h"

static void draw(void *const state, const Frame *const f) {
    (void)state;
    const char *const msg = "Hello, world!";
    const float cell = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    const float len = (float)SDL_strlen(msg) * cell;
    const float scale = SDL_max(1.0f, SDL_floorf(f->w * 0.5f / len)); // ~half the width

    SDL_SetRenderScale(f->renderer, scale, scale);
    SDL_SetRenderDrawColor(f->renderer, 255, 255, 255, 255);
    SDL_RenderDebugText(f->renderer, (f->w / scale - len) / 2,
                        (f->h / scale - cell) / 2, msg);
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "hello",
        .description = "Hello, world!",
        .draw = draw,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
