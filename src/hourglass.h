// The contract between the host (src/*.c) and screensavers (savers/*.c).
#pragma once
#include <SDL3/SDL.h>

typedef enum { RESULT_OK, RESULT_FAILED } Result;

// One frame on one monitor.
typedef struct {
    SDL_Renderer *const renderer;
    const int w, h;        // output size in pixels; may change between frames
    const double time, dt; // seconds since the show began / since last frame
} Frame;

// Each monitor runs its own instance, so keep mutable data in *state, not in
// globals. Textures belong to the renderer (monitor) that created them, so free
// them in quit: monitors come and go mid-show, and renderers get reused.
typedef struct {
    const char *const name, *const description;
    Result (*const init)(void **const state, const Frame *const f); // optional
    void (*const draw)(void *const state, const Frame *const f); // host clears and presents
    void (*const quit)(void *const state); // optional; runs only if init succeeded
} Saver;

typedef struct SaverNode {
    const Saver *const saver;
    const struct SaverNode *next; // set by the host
} SaverNode;

void saver_register(SaverNode *const node); // in registry.c

// Put once in each saver file: SAVER(.name = "foo", .draw = draw, ...)
#define SAVER(...)                                        \
    static const Saver saver_ = {__VA_ARGS__};            \
    static SaverNode node_ = {.saver = &saver_};          \
    __attribute__((constructor)) static void reg_(void) { \
        saver_register(&node_);                           \
    }
