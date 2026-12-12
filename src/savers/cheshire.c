// A sun with a grin: a white crescent of teeth, shaped after smile.jpeg. The sun's rings
// of beams turn alternately clockwise and counterclockwise. Now and then it fades away
// and leaves only the grin.
//
// Distances are in radii of the sun's face, with y down.
#include "hourglass.h"

enum { STARS = 170 };

static const float PI = 3.14159265358979323846f;
static const SDL_FColor OUTLINE = {0.24f, 0.05f, 0.16f, 1};

typedef enum { INK_LINE, INK_GLOW, INK_SOLID, INK_COUNT } Ink;

typedef struct {
    float x, y, size, rate, phase;
} Star;

typedef struct {
    SDL_Texture *ink, *body; // the body is drawn apart, so that it can fade as one
    int w, h;
    SDL_Vertex *vertices;
    int *indices;
    int quads, capacity;
    Star stars[STARS];
} State;

typedef struct {
    float x, y, size; // the face's center and radius, in pixels
    float cosine, sine; // of its tilt
    float unit;       // 1 pixel at 1080p
} Face;

// How much of everything there is, 0 to 1, and what it's doing
typedef struct {
    float body, beams;
    double time;
} Mood;

typedef struct {
    int count;
    float from, length, width; // from the center; width is half, in radians at the base
    float wave;                // how much they snake
    float turn;                // in radians
    SDL_FColor root, tip;
} Beams;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static SDL_FColor mix_color(const SDL_FColor a, const SDL_FColor b, const float t) {
    return (SDL_FColor){mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), mix(a.a, b.a, t)};
}

static SDL_FColor shade(const SDL_FColor c, const float b, const float alpha) {
    return (SDL_FColor){c.r * b, c.g * b, c.b * b, c.a * alpha};
}

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

// ---- Painting

static SDL_Vertex *add_quad(State *const s) {
    if (s->quads == s->capacity) {
        const int capacity = s->capacity ? s->capacity * 2 : 4096;
        SDL_Vertex *const v = SDL_realloc(s->vertices, capacity * 4 * sizeof *v);
        if (v) s->vertices = v;
        int *const n = SDL_realloc(s->indices, capacity * 6 * sizeof *n);
        if (n) s->indices = n;
        if (!v || !n) return NULL;
        const int corner[6] = {0, 1, 2, 2, 1, 3};
        for (int i = s->capacity * 6; i < capacity * 6; i++) n[i] = i / 6 * 4 + corner[i % 6];
        s->capacity = capacity;
    }
    return &s->vertices[s->quads++ * 4];
}

static void flush(State *const s, SDL_Renderer *const renderer, const SDL_BlendMode mode) {
    SDL_SetTextureBlendMode(s->ink, mode);
    if (s->quads) SDL_RenderGeometry(renderer, s->ink, s->vertices, s->quads * 4, s->indices, s->quads * 6);
    s->quads = 0;
}

static float ink_x(const Ink ink, const int right) { return (ink + (0.5f + 31 * right) / 32) / INK_COUNT; }

// Corners in reading order
static void add_patch(State *const s, const SDL_FPoint *const p, const SDL_FColor *const c) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) q[i] = (SDL_Vertex){p[i], c[i], {(INK_SOLID + 0.5f) / INK_COUNT, 0.5f}};
}

static void add_glow(State *const s, const SDL_FPoint p, const float radius, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{p.x + (i % 2 ? radius : -radius), p.y + (i / 2 ? radius : -radius)}, color,
                            {ink_x(INK_GLOW, i % 2), (0.5f + 31 * (i / 2)) / 32}};
}

static void add_line(State *const s, const SDL_FPoint *const points, const int count, const float from_width,
                     const float to_width, const SDL_FColor color) {
    SDL_FPoint before[2] = {{0, 0}, {0, 0}};
    for (int i = 0; i < count; i++) {
        const SDL_FPoint a = points[SDL_max(i - 1, 0)], b = points[SDL_min(i + 1, count - 1)];
        const float dx = b.x - a.x, dy = b.y - a.y, length = SDL_max(SDL_sqrtf(dx * dx + dy * dy), 1e-3f);
        const float half = mix(from_width, to_width, (float)i / SDL_max(count - 1, 1)) / 2 + 0.6f;
        const float nx = -dy / length * half, ny = dx / length * half;
        const SDL_FPoint now[2] = {{points[i].x - nx, points[i].y - ny}, {points[i].x + nx, points[i].y + ny}};
        if (i > 0) {
            SDL_Vertex *const q = add_quad(s);
            if (!q) return;
            for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){k / 2 ? now[k % 2] : before[k % 2], color, {ink_x(INK_LINE, k % 2), 0.5f}};
        }
        before[0] = now[0];
        before[1] = now[1];
    }
}

static SDL_FPoint on_face(const Face *const f, const float x, const float y) {
    return (SDL_FPoint){f->x + (x * f->cosine - y * f->sine) * f->size, f->y + (x * f->sine + y * f->cosine) * f->size};
}

// ---- Sky

static void add_sky(State *const s, const Face *const f, const Frame *const frame, const float body) {
    static const SDL_FColor DAY[3] = {{1.00f, 0.66f, 0.24f, 1}, {0.82f, 0.26f, 0.34f, 1}, {0.27f, 0.09f, 0.34f, 1}};
    static const SDL_FColor NIGHT[3] = {{0.055f, 0.03f, 0.08f, 1}, {0.03f, 0.018f, 0.05f, 1}, {0.012f, 0.008f, 0.025f, 1}};
    enum { AROUND = 48, OUT = 12 };
    const float reach = SDL_sqrtf((float)frame->w * frame->w + (float)frame->h * frame->h) * 0.62f;
    for (int j = 0; j < OUT; j++) {
        SDL_FColor c[2];
        for (int k = 0; k < 2; k++) {
            const float t = (float)(j + k) / OUT * 2;
            const int i = SDL_min((int)t, 1);
            c[k] = mix_color(mix_color(NIGHT[i], NIGHT[i + 1], t - i), mix_color(DAY[i], DAY[i + 1], t - i), body);
        }
        for (int i = 0; i < AROUND; i++) {
            SDL_FPoint p[4];
            for (int k = 0; k < 4; k++) {
                const float r = reach * (j + k / 2) / OUT, a = 2 * PI * ((i + k % 2) % AROUND) / AROUND;
                p[k] = (SDL_FPoint){f->x + r * SDL_cosf(a), f->y + r * SDL_sinf(a)};
            }
            const SDL_FColor colors[4] = {c[0], c[0], c[1], c[1]};
            add_patch(s, p, colors);
        }
    }
}

static void add_stars(State *const s, const Frame *const f, const Mood *const m, const float unit) {
    for (int i = 0; i < STARS; i++) {
        const Star *const star = &s->stars[i];
        const float b = (1 - m->body) * (0.45f + 0.4f * SDL_sinf(cycle(m->time * star->rate) + star->phase));
        add_glow(s, (SDL_FPoint){star->x * f->w, star->y * f->h}, star->size * unit, (SDL_FColor){0.85f * b, 0.8f * b, b, 1});
    }
}

// Broad shafts of light across the sky, in two sets that cross
static void add_shafts(State *const s, const Face *const f, const Frame *const frame, const Mood *const m) {
    static const struct { int count; double turns; float width, light; } SETS[2] = {{14, 1 / 75.0, 0.62f, 0.105f}, {20, -1 / 55.0, 0.5f, 0.085f}};
    enum { STEPS = 5 };
    const float reach = SDL_sqrtf((float)frame->w * frame->w + (float)frame->h * frame->h) * 0.62f;
    for (int set = 0; set < 2; set++)
        for (int i = 0; i < SETS[set].count; i++) {
            const float a = cycle(m->time * SETS[set].turns) + 2 * PI * i / SETS[set].count, half = PI / SETS[set].count * SETS[set].width;
            for (int side = 0; side < 2; side++)
                for (int k = 0; k < STEPS; k++) {
                    SDL_FPoint p[4];
                    SDL_FColor c[4];
                    for (int n = 0; n < 4; n++) {
                        const float t = (float)(k + n / 2) / STEPS, r = mix(0.02f * f->size, reach, t), edge = n % 2 ? (side ? half : -half) : 0;
                        p[n] = (SDL_FPoint){f->x + r * SDL_cosf(a + edge), f->y + r * SDL_sinf(a + edge)};
                        const float b = n % 2 ? 0 : SETS[set].light * (1 - t) * mix(0.16f, 1.5f, m->beams);
                        c[n] = (SDL_FColor){b, b * mix(0.5f, 0.78f, m->body), b * mix(1, 0.4f, m->body), 1};
                    }
                    add_patch(s, p, c);
                }
        }
}

// ---- The sun

static void add_beams(State *const s, const Face *const f, const Beams *const b, const Mood *const m) {
    enum { STEPS = 26 };
    if (b->length < 0.01f && b->length > -0.01f) return;
    for (int i = 0; i < b->count; i++) {
        const float at = b->turn + 2 * PI * i / b->count;
        SDL_FPoint left[STEPS + 1], right[STEPS + 1], middle[STEPS + 1];
        for (int k = 0; k <= STEPS; k++) {
            const float t = (float)k / STEPS, r = b->from + b->length * t;
            // A wave runs out along each, growing toward the tip.
            const float snake = b->wave * t * SDL_sinf(t * 7.5f - cycle(m->time * 0.42) + (i % 2) * PI) / SDL_max(r, 0.3f);
            const float half = b->width * (1 - t) * (1 + (b->wave != 0 ? 0.9f * t : 0.1f * t)) * b->from / SDL_max(r, 0.3f);
            for (int n = 0; n < 3; n++) {
                const float a = at + snake + (n - 1) * half;
                const SDL_FPoint p = {f->x + r * f->size * SDL_cosf(a), f->y + r * f->size * SDL_sinf(a)};
                *(n == 0 ? &left[k] : n == 1 ? &middle[k] : &right[k]) = p;
            }
        }
        for (int k = 0; k < STEPS; k++) { // folded down the middle, so one half is in shade
            const SDL_FColor near = mix_color(b->root, b->tip, (float)k / STEPS), far = mix_color(b->root, b->tip, (float)(k + 1) / STEPS);
            const SDL_FPoint lit[4] = {left[k], middle[k], left[k + 1], middle[k + 1]}, dim[4] = {middle[k], right[k], middle[k + 1], right[k + 1]};
            const SDL_FColor bright[4] = {near, near, far, far};
            const SDL_FColor dark[4] = {shade(near, 0.76f, 1), shade(near, 0.76f, 1), shade(far, 0.76f, 1), shade(far, 0.76f, 1)};
            add_patch(s, lit, bright);
            add_patch(s, dim, dark);
        }
        add_line(s, left, STEPS + 1, 3 * f->unit, 1.6f * f->unit, OUTLINE);
        add_line(s, right, STEPS + 1, 3 * f->unit, 1.6f * f->unit, OUTLINE);
    }
}

static void add_all_beams(State *const s, const Face *const f, const Mood *const m) {
    static const struct { int count; double turns; float length, width, wave; SDL_FColor root, tip; } RINGS[] = {
        {12, -1 / 44.0, 1.42f, 0.150f, 0.11f, {1.00f, 0.60f, 0.14f, 1}, {0.92f, 0.22f, 0.22f, 1}}, // long and wavy
        {12, 1 / 36.0, 0.98f, 0.175f, 0, {1.00f, 0.82f, 0.28f, 1}, {1.00f, 0.50f, 0.12f, 1}},      // straight
        {24, -1 / 27.0, 0.50f, 0.085f, 0.05f, {1.00f, 0.93f, 0.50f, 1}, {1.00f, 0.66f, 0.16f, 1}}, // small flames
        {36, 1 / 20.0, 0.24f, 0.075f, 0, {1.00f, 0.98f, 0.74f, 1}, {1.00f, 0.84f, 0.32f, 1}},      // a fringe
    };
    for (int i = 0; i < (int)SDL_arraysize(RINGS); i++) {
        const float breath = 1 + 0.05f * SDL_sinf(cycle(m->time / 5.5) - i * 1.1f);
        const Beams b = {
            .count = RINGS[i].count, .from = 0.95f, .length = RINGS[i].length * m->beams * breath, .width = RINGS[i].width,
            .wave = RINGS[i].wave, .turn = cycle(m->time * RINGS[i].turns), .root = RINGS[i].root, .tip = RINGS[i].tip,
        };
        add_beams(s, f, &b, m);
    }
}

static void add_disc(State *const s, const Face *const f) {
    static const SDL_FColor MIDDLE = {1, 0.93f, 0.52f, 1}, EDGE = {1, 0.68f, 0.18f, 1};
    enum { AROUND = 120, OUT = 6 };
    SDL_FPoint rim[AROUND + 1];
    for (int i = 0; i <= AROUND; i++) {
        const float a = 2 * PI * (i % AROUND) / AROUND;
        rim[i] = (SDL_FPoint){f->x + f->size * SDL_cosf(a), f->y + f->size * SDL_sinf(a)};
    }
    for (int j = 0; j < OUT; j++)
        for (int i = 0; i < AROUND; i++) {
            SDL_FPoint p[4];
            SDL_FColor c[4];
            for (int k = 0; k < 4; k++) {
                const float t = (float)(j + k / 2) / OUT;
                p[k] = (SDL_FPoint){mix(f->x, rim[i + k % 2].x, t), mix(f->y, rim[i + k % 2].y, t)};
                c[k] = mix_color(MIDDLE, EDGE, t * t);
            }
            add_patch(s, p, c);
        }
    add_line(s, rim, AROUND + 1, 4 * f->unit, 4 * f->unit, OUTLINE);
}

// ---- The grin, which outlasts the rest

// across is from -1 to 1, and down from 0 to 1, over the teeth.
static SDL_FPoint in_grin(const Face *const f, const float across, const float down) {
    static const float HALF = 0.78f, RISE = -0.08f; // half its width, and where its tips are
    static const float INNER = 0.63f, OUTER = 1; // how far each edge hangs, in half widths
    const float x = SDL_sinf(across * PI / 2), edges[2] = {INNER, OUTER};
    float y[2];
    for (int i = 0; i < 2; i++) { // each is an arc of a circle through both tips
        const float radius = (1 + edges[i] * edges[i]) / (2 * edges[i]), middle = edges[i] - radius;
        y[i] = middle + SDL_sqrtf(SDL_max(radius * radius - x * x, 0));
    }
    return on_face(f, HALF * x, RISE + HALF * mix(y[0], y[1], down));
}

static void add_grin(State *const s, const Face *const f) {
    static const SDL_FColor WHITE = {1, 1, 1, 1};
    enum { TEETH = 13, STEPS = 104 };
    const SDL_FColor whites[4] = {WHITE, WHITE, WHITE, WHITE};
    SDL_FPoint edges[2][STEPS + 1];
    for (int i = 0; i <= STEPS; i++)
        for (int k = 0; k < 2; k++) edges[k][i] = in_grin(f, 2.0f * i / STEPS - 1, k);
    for (int i = 0; i < STEPS; i++) {
        const SDL_FPoint p[4] = {edges[0][i], edges[0][i + 1], edges[1][i], edges[1][i + 1]};
        add_patch(s, p, whites);
    }
    for (int i = 1; i < TEETH; i++) {
        const SDL_FPoint line[2] = {in_grin(f, 2.0f * i / TEETH - 1, 0), in_grin(f, 2.0f * i / TEETH - 1, 1)};
        add_line(s, line, 2, 1.6f * f->unit, 1.6f * f->unit, OUTLINE);
    }
    for (int k = 0; k < 2; k++) add_line(s, edges[k], STEPS + 1, 3 * f->unit, 3 * f->unit, OUTLINE);
}

// ---- Time

static Mood get_mood(const double time) {
    static const float LAP = 56, FADE = 30, RETURN = 44; // seconds into each lap
    const float t = (float)SDL_fmod(time, LAP);
    const float back = SDL_clamp((t - RETURN) / 3.5f, 0, 1), away = 1 - smooth(FADE, FADE + 6, t);

    // The beams spring back, overshooting.
    const float spring = t < RETURN ? away : 1 - SDL_expf(-5 * back) * SDL_cosf(8.5f * back) * (1 - back);

    return (Mood){
        .body = t < RETURN ? away : smooth(0, 0.5f, back),
        .beams = SDL_max(spring, 0),
        .time = time,
    };
}

// ---- Saver

static Result resize(State *const s, const Frame *const f) {
    SDL_Texture *const body = SDL_CreateTexture(f->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, f->w, f->h);
    if (!body) return RESULT_FAILED;
    if (s->body) SDL_DestroyTexture(s->body);
    SDL_SetTextureBlendMode(body, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    s->body = body;
    s->w = f->w;
    s->h = f->h;
    return RESULT_OK;
}

static void draw(void *const state, const Frame *const f) {
    State *const s = state;
    if ((f->w != s->w || f->h != s->h) && resize(s, f) != RESULT_OK) return;
    const Mood m = get_mood(f->time);

    // Bob and sway; it's livelier, and kinder to screens.
    const float smaller = SDL_min(f->w, f->h), tilt = 0.09f * SDL_sinf(cycle(f->time / 11)) + 0.03f * SDL_sinf(cycle(f->time / 4.3));
    const Face face = {
        .x = f->w * (0.5f + 0.05f * SDL_sinf(cycle(f->time / 67))), .y = f->h * (0.5f + 0.022f * SDL_sinf(cycle(f->time / 8.5))),
        .size = smaller * 0.195f, .cosine = SDL_cosf(tilt), .sine = SDL_sinf(tilt), .unit = smaller / 1080,
    };

    add_sky(s, &face, f, m.body);
    flush(s, f->renderer, SDL_BLENDMODE_NONE);
    add_stars(s, f, &m, face.unit);
    add_shafts(s, &face, f, &m);
    const float glow = 0.5f * m.body;
    add_glow(s, (SDL_FPoint){face.x, face.y}, 4.2f * face.size, (SDL_FColor){glow, 0.62f * glow, 0.22f * glow, 1});
    const float lurking = 0.13f * (1 - m.body); // the grin lights the dark
    add_glow(s, on_face(&face, 0, 0.35f), 2.1f * face.size, (SDL_FColor){0.75f * lurking, 0.5f * lurking, lurking, 1});
    flush(s, f->renderer, SDL_BLENDMODE_ADD);

    if (m.body > 0.003f) {
        SDL_SetRenderTarget(f->renderer, s->body);
        SDL_SetRenderDrawColorFloat(f->renderer, 0, 0, 0, 0);
        SDL_RenderClear(f->renderer);
        add_all_beams(s, &face, &m);
        add_disc(s, &face);
        flush(s, f->renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderTarget(f->renderer, NULL);
        SDL_SetTextureColorModFloat(s->body, m.body, m.body, m.body);
        SDL_SetTextureAlphaModFloat(s->body, m.body);
        SDL_RenderTexture(f->renderer, s->body, NULL, NULL);
    }

    add_grin(s, &face);
    flush(s, f->renderer, SDL_BLENDMODE_BLEND);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->body) SDL_DestroyTexture(s->body);
    SDL_free(s->vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static SDL_Texture *make_ink(SDL_Renderer *const renderer) {
    enum { SIZE = 32 };
    SDL_Surface *const image = SDL_CreateSurface(SIZE * INK_COUNT, SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE * INK_COUNT; x++) {
            const float u = (x % SIZE + 0.5f) * 2 / SIZE - 1, w = (y + 0.5f) * 2 / SIZE - 1, r2 = u * u + w * w;
            const float alpha[INK_COUNT] = {
                [INK_LINE] = SDL_clamp((1 - SDL_fabsf(u)) * 3, 0, 1),
                [INK_GLOW] = SDL_expf(-r2 * 4) * SDL_clamp((1 - SDL_sqrtf(r2)) * 3, 0, 1),
                [INK_SOLID] = 1,
            };
            SDL_WriteSurfacePixelFloat(image, x, y, 1, 1, 1, alpha[x / SIZE]);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    s->ink = make_ink(f->renderer);
    if (!s->ink) {
        quit(s);
        return RESULT_FAILED;
    }
    // Nearby seeds start out alike, so scramble: monitors start moments apart.
    Uint64 seed = (SDL_GetPerformanceCounter() ^ (Uint64)(uintptr_t)s) * 0x9E3779B97F4A7C15u;
    for (int i = 0; i < STARS; i++)
        s->stars[i] = (Star){
            .x = SDL_randf_r(&seed), .y = SDL_randf_r(&seed), .size = 2.5f + 5 * SDL_powf(SDL_randf_r(&seed), 3),
            .rate = 0.1f + 0.4f * SDL_randf_r(&seed), .phase = SDL_randf_r(&seed) * 2 * PI,
        };
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "cheshire",
        .description = "The sun grins, fades away, and leaves the grin",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
