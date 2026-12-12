// A throbbing, spinning star that leaves bands of color behind it.
//
// Ported from XScreenSaver's starfish.c and colors.c, which are:
//
//   xscreensaver, Copyright (c) 1997-2018 Jamie Zawinski <jwz@jwz.org>
//
//   Permission to use, copy, modify, distribute, and sell this software and its
//   documentation for any purpose is hereby granted without fee, provided that
//   the above copyright notice appear in all copies and that both that
//   copyright notice and this permission notice appear in supporting
//   documentation.  No representations are made about the suitability of this
//   software for any purpose.  It is provided "as is" without express or
//   implied warranty.
//
// Each step moves the outline a little and fills only what lies between the new
// outline and the last one, in the next color. Nothing is erased, so the bands
// build up like contour lines. Distances are in pixels, angles in radians.
#include "hourglass.h"

enum {
    COLORS = 200,
    MAX_CONTROLS = 105, // 3 * 35, see new_fish()
    MAX_CURVE = 64,     // line segments per control point
};

static const double PI = 3.14159265358979323846;

typedef enum { STYLE_BANDS, STYLE_BLOB } Style; // a blob shows just its latest band
typedef enum { MOTION_PULSE, MOTION_ZOOM } Motion; // zoom keeps inner points still
typedef enum { POINT_INNER, POINT_OUTER } PointKind;

typedef struct {
    double h, s, v; // 0-360, 0-1, 0-1
} Hsv;

typedef struct {
    Motion motion;
    int skip; // every skip'th control point is an inner one
    int controls;
    double radius[MAX_CONTROLS]; // negative while shrinking
    double min_radius, max_radius;
    double elasticity; // radial speed
    double angle;      // negative while turning backwards
    double spin, max_spin, spin_change;
} Fish;

typedef struct {
    int count; // 0 if there isn't one yet
    SDL_FPoint points[MAX_CONTROLS * MAX_CURVE]; // a loop
} Outline;

typedef struct {
    int row;
    float x;
} Crossing;

typedef struct {
    Uint64 seed;
    Style style;
    SDL_Texture *canvas;
    int w, h;

    SDL_FColor colors[COLORS];
    int color; // the next one

    Fish fish;
    double fish_age, lag; // seconds
    Outline outlines[2];  // this step's and the last's, by turns
    int current;

    // Scratch space for filling
    Crossing *crossings;
    int crossing_count, crossing_capacity;
    float *sorted;    // crossings' x, by row
    SDL_FRect *spans; // same capacity
    int *row_starts;  // h + 1
} State;

static int pick(State *const s, const int n) { return SDL_rand_r(&s->seed, n); }
static double pick_real(State *const s, const double n) { return SDL_randf_r(&s->seed) * n; }

// ---- Colors

static SDL_FColor to_rgb(const Hsv c) {
    const double h = SDL_fmod(c.h + 360, 360) / 60;
    const double s = SDL_clamp(c.s, 0, 1), v = SDL_clamp(c.v, 0, 1);
    const int side = (int)h;
    const double f = h - side;
    const float V = (float)v, p = (float)(v * (1 - s));
    const float q = (float)(v * (1 - s * f)), t = (float)(v * (1 - s * (1 - f)));
    switch (side) {
    case 0: return (SDL_FColor){V, t, p, 1};
    case 1: return (SDL_FColor){q, V, p, 1};
    case 2: return (SDL_FColor){p, V, t, 1};
    case 3: return (SDL_FColor){p, q, V, 1};
    case 4: return (SDL_FColor){t, p, V, 1};
    default: return (SDL_FColor){V, p, q, 1};
    }
}

static Hsv blend(const Hsv a, const Hsv b, const double hue_change, const double t) {
    return (Hsv){a.h + hue_change * t, a.s + (b.s - a.s) * t, a.v + (b.v - a.v) * t};
}

// As a fraction of the circle, the short way round
static double hue_distance(const Hsv a, const Hsv b) {
    const double d = SDL_fabs(a.h - b.h) / 360;
    return d > 0.5 ? 1 - d : d;
}

// All the hues, at one saturation and brightness
static void make_rainbow(State *const s) {
    const Hsv from = {0, (66 + pick(s, 34)) / 100.0, (66 + pick(s, 34)) / 100.0};
    for (int i = 0; i < COLORS; i++)
        s->colors[i] = to_rgb(blend(from, from, 359, (double)i / COLORS));
}

// A smooth loop through 2 to 5 random colors
static void make_loop(State *const s) {
    enum { MAX_HUES = 5 };

    const int roll = pick(s, 20);
    const int n = roll <= 5 ? 2 : roll <= 15 ? 3 : roll <= 18 ? 4 : 5;
    Hsv c[MAX_HUES];
    double total_s = 0, total_v = 0;

    // Repick sets that are too gray or dark. (The totals carry over, as in the
    // original, so a second try nearly always passes.)
    do {
        for (int i = 0; i < n; i++) {
            double distance = 1;
            do {
                c[i] = (Hsv){pick(s, 360), pick_real(s, 1), 0.2 + pick_real(s, 0.8)};
                if (i > 0) {
                    const Hsv other = c[i + 1 == n ? 0 : i - 1];
                    const double dh = hue_distance(c[i], other);
                    const double ds = c[i].s - other.s, dv = c[i].v - other.v;
                    distance = SDL_sqrt(dh * dh + ds * ds + dv * dv);
                }
            } while (distance < 0.2);
            total_s += c[i].s;
            total_v += c[i].v;
        }
    } while (total_s / n < 0.2 || total_v / n < 0.3);

    if (n == 2) { // there and back
        const int half = COLORS / 2 + 1;
        for (int i = 0; i < half; i++)
            s->colors[i] = to_rgb(blend(c[0], c[1], c[1].h - c[0].h, (double)i / half));
        for (int i = half; i < COLORS; i++) s->colors[i] = s->colors[COLORS - i];
        return;
    }

    double length[MAX_HUES], around = 0;
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n, k = (i + 2) % n;
        const double ds = c[j].s - c[i].s, dv = c[j].v - c[i].v;
        length[i] = SDL_sqrt(hue_distance(c[i], c[j]) * hue_distance(c[j], c[k]) + ds * ds + dv * dv);
        around += length[i];
    }
    int done = 0;
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n, count = (int)(COLORS * length[i] / around);
        const double apart = c[j].h - c[i].h;
        const double short_way = apart > 180 ? apart - 360 : apart < -180 ? apart + 360 : apart;
        for (int k = 0; k < count && done < COLORS; k++)
            s->colors[done++] = to_rgb(blend(c[i], c[j], short_way, (double)k / count));
    }
    for (; done > 0 && done < COLORS; done++) s->colors[done] = s->colors[done - 1]; // rounding
}

static void new_colors(State *const s) {
    if (pick(s, 3)) make_loop(s);
    else make_rainbow(s);
    s->color = 0;
}

// ---- Motion

static void new_fish(State *const s) {
    const int skips[] = {2, 2, 2, 2, 3, 3, 3, 6, 6, 12};
    const int arms[] = {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 8, 8, 8, 10, 35};
    const double boost = s->style == STYLE_BLOB ? 3 : 1;

    double size = SDL_min(s->w, s->h) * (s->style == STYLE_BLOB ? 0.5 : 1.3);
    if (!pick(s, 20)) size *= pick_real(s, 0.35) + pick_real(s, 0.35) + 0.3;

    Fish *const f = &s->fish;
    f->skip = skips[pick(s, SDL_arraysize(skips))];
    f->motion = pick(s, f->skip == 2 ? 3 : 12) ? MOTION_PULSE : MOTION_ZOOM;
    f->controls = f->skip * arms[pick(s, (int)SDL_arraysize(arms) - (f->skip > 3 ? 4 : 0))];
    f->min_radius = 5;
    f->max_radius = size;
    for (int i = 0; i < f->controls; i++) f->radius[i] = i % f->skip ? size : 0;

    // Sums of three make middling values likelier.
    f->elasticity = boost * (pick_real(s, 5) + pick_real(s, 5) + pick_real(s, 5));
    f->spin = boost * (pick_real(s, 4) + pick_real(s, 4) + pick_real(s, 4)) / 360;
    f->max_spin = f->spin * 2;
    f->spin_change = 0.0004 + pick_real(s, 0.0002);
    f->angle = pick_real(s, 2 * PI) * (pick(s, 2) ? 1 : -1);

    s->fish_age = 0;
    s->outlines[0].count = s->outlines[1].count = 0;
}

static void throb(Fish *const f) {
    for (int i = 0; i < f->controls; i++) {
        const PointKind kind = i % f->skip ? POINT_OUTER : POINT_INNER;
        if (kind == POINT_INNER && f->motion == MOTION_ZOOM) continue;

        // Fastest halfway, slowest at either end
        const double size = SDL_fabs(f->radius[i]);
        const double ratio = size / (f->max_radius - f->min_radius);
        const double speed = f->elasticity * (0.1 + 1.8 * (ratio > 0.5 ? 1 - ratio : ratio));
        const double sign = f->radius[i] >= 0 ? 1 : -1;
        const double next = size + sign * speed + (kind == POINT_INNER ? speed / 2 : 0);

        const double past_end = sign > 0 ? next - f->max_radius : f->min_radius - next;
        f->radius[i] = next * (past_end > 0 ? -sign : sign);
    }
}

static void spin(State *const s) {
    Fish *const f = &s->fish;
    const double sign = f->angle > 0 ? 1 : -1;
    const double angle = SDL_fabs(f->angle) + sign * f->spin;
    f->angle = sign * (angle > 2 * PI ? angle - 2 * PI : angle < 0 ? angle + 2 * PI : angle);

    f->spin += f->spin_change;
    if (SDL_fabs(f->spin) > f->max_spin) {
        f->spin_change = -f->spin_change;
    } else if (f->spin < 0) { // stopped: carry on, or turn back
        if (pick(s, 2)) {
            f->spin = 0;
            f->spin_change = SDL_fabs(f->spin_change);
        } else {
            f->spin = -f->spin;
            f->spin_change = -f->spin_change;
            f->angle = -f->angle;
        }
    }
    if (!pick(s, 120)) f->spin_change = -f->spin_change;
    if (!pick(s, 200)) f->spin_change *= pick(s, 2) ? 1.2 : 0.8;
}

// A closed B-spline around the control points
static void trace(const State *const s, Outline *const out) {
    const Fish *const f = &s->fish;
    SDL_FPoint c[MAX_CONTROLS];
    for (int i = 0; i < f->controls; i++) {
        const double a = i * 2 * PI / f->controls + SDL_fabs(f->angle);
        const double r = SDL_fabs(f->radius[i]);
        c[i] = (SDL_FPoint){(float)(s->w / 2.0 + r * SDL_cos(a)), (float)(s->h / 2.0 + r * SDL_sin(a))};
    }

    out->count = 0;
    for (int i = 0; i < f->controls; i++) {
        const SDL_FPoint p0 = c[i], p1 = c[(i + 1) % f->controls], p2 = c[(i + 2) % f->controls],
                         p3 = c[(i + 3) % f->controls];
        // Enough segments to stay within about a tenth of a pixel
        const float bend = SDL_max(SDL_fabsf(p0.x - 2 * p1.x + p2.x) + SDL_fabsf(p0.y - 2 * p1.y + p2.y),
                                   SDL_fabsf(p1.x - 2 * p2.x + p3.x) + SDL_fabsf(p1.y - 2 * p2.y + p3.y));
        const int segments = (int)SDL_clamp(SDL_ceilf(SDL_sqrtf(bend * 1.25f)), 1, MAX_CURVE);
        for (int k = 0; k < segments; k++) {
            const float t = (float)k / segments, u = 1 - t;
            const float b0 = u * u * u / 6, b1 = (3 * t * t * t - 6 * t * t + 4) / 6,
                        b3 = t * t * t / 6, b2 = 1 - b0 - b1 - b3;
            out->points[out->count++] = (SDL_FPoint){
                b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
                b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y,
            };
        }
    }
}

// ---- Filling

static Result grow(State *const s) {
    const int capacity = s->crossing_capacity ? s->crossing_capacity * 2 : 16384;
    Crossing *const c = SDL_realloc(s->crossings, capacity * sizeof *c);
    if (c) s->crossings = c;
    float *const x = SDL_realloc(s->sorted, capacity * sizeof *x);
    if (x) s->sorted = x;
    SDL_FRect *const r = SDL_realloc(s->spans, capacity * sizeof *r);
    if (r) s->spans = r;
    if (!c || !x || !r) return RESULT_FAILED;
    s->crossing_capacity = capacity;
    return RESULT_OK;
}

// Finds where an outline crosses the middle of each row of pixels.
static Result cross_rows(State *const s, const Outline *const o) {
    for (int i = 0; i < o->count; i++) {
        const SDL_FPoint a = o->points[i], b = o->points[(i + 1) % o->count];
        const SDL_FPoint top = a.y < b.y ? a : b, bottom = a.y < b.y ? b : a;
        const int first = (int)SDL_max(SDL_ceilf(top.y - 0.5f), 0);
        const int end = (int)SDL_min(SDL_ceilf(bottom.y - 0.5f), s->h);
        for (int row = first; row < end; row++) {
            if (s->crossing_count == s->crossing_capacity && grow(s) != RESULT_OK)
                return RESULT_FAILED;
            const float t = (row + 0.5f - top.y) / (bottom.y - top.y);
            s->crossings[s->crossing_count++] = (Crossing){row, top.x + t * (bottom.x - top.x)};
        }
    }
    return RESULT_OK;
}

// Fills what's inside one outline but not both (the even-odd rule). Edges are
// hard on purpose: soft ones would leave a ghost of every step.
static void fill_between(State *const s, SDL_Renderer *const renderer) {
    s->crossing_count = 0;
    if (cross_rows(s, &s->outlines[0]) != RESULT_OK || cross_rows(s, &s->outlines[1]) != RESULT_OK)
        return;

    // Sort by row, then by x.
    int *const starts = s->row_starts;
    SDL_memset(starts, 0, (s->h + 1) * sizeof *starts);
    for (int i = 0; i < s->crossing_count; i++) starts[s->crossings[i].row + 1]++;
    for (int row = 0; row < s->h; row++) starts[row + 1] += starts[row];
    for (int i = s->crossing_count - 1; i >= 0; i--) {
        // Fill each row from its end, moving the end (the next row's start) back.
        s->sorted[--starts[s->crossings[i].row + 1]] = s->crossings[i].x;
    }

    int spans = 0;
    for (int row = 0; row < s->h; row++) {
        // Each start has moved back by one row.
        const int from = starts[row + 1], to = row + 2 <= s->h ? starts[row + 2] : s->crossing_count;
        for (int i = from + 1; i < to; i++) {
            const float x = s->sorted[i];
            int j = i;
            for (; j > from && s->sorted[j - 1] > x; j--) s->sorted[j] = s->sorted[j - 1];
            s->sorted[j] = x;
        }
        for (int i = from; i + 1 < to; i += 2) {
            const float left = SDL_clamp(SDL_ceilf(s->sorted[i] - 0.5f), 0, s->w);
            const float right = SDL_clamp(SDL_ceilf(s->sorted[i + 1] - 0.5f), 0, s->w);
            if (right > left) s->spans[spans++] = (SDL_FRect){left, row, right - left, 1};
        }
    }

    const SDL_FColor c = s->colors[s->color];
    SDL_SetRenderDrawColorFloat(renderer, c.r, c.g, c.b, 1);
    if (spans) SDL_RenderFillRects(renderer, s->spans, spans);
}

// ---- Saver

static void clear(SDL_Renderer *const renderer, const SDL_FColor c) {
    SDL_SetRenderDrawColorFloat(renderer, c.r, c.g, c.b, 1);
    SDL_RenderClear(renderer);
}

static void step(State *const s, SDL_Renderer *const renderer) {
    const SDL_FColor black = {0, 0, 0, 1};
    s->current = 1 - s->current;
    trace(s, &s->outlines[s->current]);
    throb(&s->fish);
    spin(s);

    if (s->outlines[1 - s->current].count) {
        if (s->style == STYLE_BLOB) clear(renderer, black);
        fill_between(s, renderer);
    }
    s->color = (s->color + 1) % COLORS;
}

static Result resize(State *const s, const Frame *const f) {
    SDL_Texture *const canvas = SDL_CreateTexture(f->renderer, SDL_PIXELFORMAT_RGBA32,
                                                  SDL_TEXTUREACCESS_TARGET, f->w, f->h);
    int *const starts = SDL_malloc((f->h + 1) * sizeof *starts);
    if (!canvas || !starts) {
        if (canvas) SDL_DestroyTexture(canvas);
        SDL_free(starts);
        return RESULT_FAILED;
    }
    if (s->canvas) SDL_DestroyTexture(s->canvas);
    SDL_free(s->row_starts);
    SDL_SetTextureBlendMode(canvas, SDL_BLENDMODE_NONE);
    s->canvas = canvas;
    s->row_starts = starts;
    s->w = f->w;
    s->h = f->h;

    new_colors(s);
    new_fish(s);
    const SDL_FColor black = {0, 0, 0, 1};
    SDL_SetRenderTarget(f->renderer, s->canvas);
    clear(f->renderer, s->style == STYLE_BLOB ? black : s->colors[0]);
    SDL_SetRenderTarget(f->renderer, NULL);
    return RESULT_OK;
}

static void draw(void *const state, const Frame *const f) {
    static const double STEP_SECONDS = 0.01;      // for bands
    static const double BLOB_STEP_SECONDS = 0.03; // for blobs
    static const double FISH_SECONDS = 30;
    static const double MAX_LAG_SECONDS = 0.1; // after a stall, don't race to catch up

    State *const s = state;
    if ((f->w != s->w || f->h != s->h) && resize(s, f) != RESULT_OK) return;

    const double step_seconds = s->style == STYLE_BLOB ? BLOB_STEP_SECONDS : STEP_SECONDS;
    s->lag = SDL_min(s->lag + f->dt, MAX_LAG_SECONDS);
    SDL_SetRenderTarget(f->renderer, s->canvas);
    for (; s->lag >= step_seconds; s->lag -= step_seconds) {
        step(s, f->renderer);
        s->fish_age += step_seconds;
        if (s->fish_age > FISH_SECONDS) {
            // The next one draws over this one, usually in the same colors.
            if (!pick(s, 10)) new_colors(s);
            new_fish(s);
        }
    }
    SDL_SetRenderTarget(f->renderer, NULL);
    SDL_RenderTexture(f->renderer, s->canvas, NULL, NULL);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->canvas) SDL_DestroyTexture(s->canvas);
    SDL_free(s->row_starts);
    SDL_free(s->crossings);
    SDL_free(s->sorted);
    SDL_free(s->spans);
    SDL_free(s);
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    // Nearby seeds start out alike, so scramble: monitors start moments apart.
    s->seed = (SDL_GetPerformanceCounter() ^ (Uint64)(uintptr_t)s) * 0x9E3779B97F4A7C15u;
    s->style = pick(s, 3) ? STYLE_BANDS : STYLE_BLOB;
    if (resize(s, f) != RESULT_OK) {
        quit(s);
        return RESULT_FAILED;
    }
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "starfish",
        .description = "A throbbing star leaves bands of color (from XScreenSaver)",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
