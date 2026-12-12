// A line unfolds into a dragon curve, after
// Dragon_Curve_unfolding_rectangular_numbered.gif.
//
// Each step swings a copy of the curve a quarter turn about its end, which doubles
// it. It's also what folding a strip of paper in half over and over, then opening
// every crease to a right angle, would give. So to start again, we open the creases
// the rest of the way, and the whole dragon straightens into a line.
#include "hourglass.h"

enum {
    LEVELS = 14,
    SEGMENTS = 1 << LEVELS,
    MOST_ROUNDING = 8, // points per corner
};

static const float PI = 3.14159265358979323846f;

typedef enum { STAGE_UNFOLD, STAGE_ADMIRE, STAGE_STRAIGHTEN } Stage;
typedef enum { INK_DISC, INK_GLOW, INK_LINE, INK_HAZE, INK_COUNT } Ink; // the last two are cross-sections
typedef enum { AIM_SNAP, AIM_FOLLOW } Aim;

typedef struct {
    Stage stage;
    int level;      // of the curve so far
    float progress; // through the stage, eased, 0 to 1
    float glint;    // where a light running along the curve is, 0 to 1
    int lap;
} Moment;

typedef struct {
    float angle, x, y, zoom; // what's in the middle of the screen, and pixels per unit
} Camera;

typedef struct {
    float x, y; // screen
    float along; // the curve, 0 to 1
    float glow;
} Dot;

typedef struct {
    SDL_Texture *ink; // the areas in Ink, side by side
    SDL_FPoint curve[SEGMENTS + 1]; // all the levels: each begins with the one before
    Sint8 turns[SEGMENTS];          // quarter turns made by each segment's start
    SDL_FPoint points[SEGMENTS + 1]; // the curve now
    int count;
    SDL_Vertex *vertices;
    int *indices;
    int vertex_count, index_count, vertex_capacity, index_capacity;
    Camera camera;
    Aim aim;
    int lap;
} State;

static float ease(const float x) {
    const float t = SDL_clamp(x, 0, 1);
    return t * t * t * (t * (t * 6 - 15) + 10);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

// ---- The curve

static void make_curve(State *const s) {
    int heading = 0, x = 0, y = 0;
    for (int i = 0; i < SEGMENTS; i++) {
        // The paper-folding rule: look at the bit left of the lowest one.
        if (i > 0) heading += ((i & -i) << 1) & i ? -1 : 1;
        s->turns[i] = (Sint8)heading;
        s->curve[i] = (SDL_FPoint){(float)x, (float)y};
        const int dx[4] = {1, 0, -1, 0};
        x += dx[heading & 3];
        y += dx[(heading + 3) & 3];
    }
    s->curve[SEGMENTS] = (SDL_FPoint){(float)x, (float)y};
}

static Moment get_moment(const double time) {
    static const double UNFOLD_SECONDS = 2.1, REST = 0.14; // part of it spent still
    static const double ADMIRE_SECONDS = 9, STRAIGHTEN_SECONDS = 13;
    const double unfolding = UNFOLD_SECONDS * LEVELS;
    const double loop = unfolding + ADMIRE_SECONDS + STRAIGHTEN_SECONDS, lap = SDL_floor(time / loop);
    const double t = time - lap * loop;

    Moment m = {.stage = STAGE_UNFOLD, .glint = -1, .lap = (int)lap};
    if (t < unfolding) {
        m.level = SDL_min((int)(t / UNFOLD_SECONDS), LEVELS - 1);
        m.progress = ease((float)((t / UNFOLD_SECONDS - m.level) / (1 - REST)));
    } else if (t < unfolding + ADMIRE_SECONDS) {
        m.stage = STAGE_ADMIRE;
        m.level = LEVELS;
        m.glint = (float)((t - unfolding) / ADMIRE_SECONDS) * 1.2f - 0.1f;
    } else {
        m.stage = STAGE_STRAIGHTEN;
        m.level = LEVELS;
        m.progress = ease((float)((t - unfolding - ADMIRE_SECONDS) / (STRAIGHTEN_SECONDS * 0.95)));
    }
    return m;
}

static void unfold(State *const s, const Moment *const m) {
    const int half = 1 << m->level;
    const SDL_FPoint pivot = s->curve[half];
    const float c = SDL_cosf(-PI / 2 * m->progress), n = SDL_sinf(-PI / 2 * m->progress);
    SDL_memcpy(s->points, s->curve, (half + 1) * sizeof *s->points);
    for (int i = 1; i <= half; i++) {
        const float x = s->curve[half - i].x - pivot.x, y = s->curve[half - i].y - pivot.y;
        s->points[half + i] = (SDL_FPoint){pivot.x + x * c - y * n, pivot.y + x * n + y * c};
    }
    s->count = 2 * half + 1;
}

static void straighten(State *const s, const Moment *const m) {
    enum { MOST_TURNS = 2 * LEVELS + 1 }; // headings stay well within LEVELS either way
    float cosines[MOST_TURNS], sines[MOST_TURNS];
    for (int i = 0; i < MOST_TURNS; i++) {
        const float a = (i - LEVELS) * PI / 2 * (1 - m->progress);
        cosines[i] = SDL_cosf(a);
        sines[i] = SDL_sinf(a);
    }
    float x = 0, y = 0;
    for (int i = 0; i < SEGMENTS; i++) {
        s->points[i] = (SDL_FPoint){x, y};
        x += cosines[s->turns[i] + LEVELS];
        y += sines[s->turns[i] + LEVELS];
    }
    s->points[SEGMENTS] = (SDL_FPoint){x, y};
    s->count = SEGMENTS + 1;
}

// ---- Camera

// Keeps the curve's two ends level, and all of it in view.
static void aim(State *const s, const Moment *const m, const Frame *const f) {
    static const float QUICKNESS = 14; // per second: enough to take off the edge
    const SDL_FPoint end = s->points[s->count - 1];
    const float angle = m->stage == STAGE_UNFOLD ? -PI / 4 * (m->level + m->progress) : -SDL_atan2f(end.y, end.x);
    const float c = SDL_cosf(angle), n = SDL_sinf(angle);

    float left = 0, right = 0, top = 0, bottom = 0;
    for (int i = 0; i < s->count; i++) {
        const float x = s->points[i].x * c - s->points[i].y * n, y = s->points[i].x * n + s->points[i].y * c;
        left = SDL_min(left, x);
        right = SDL_max(right, x);
        top = SDL_min(top, y);
        bottom = SDL_max(bottom, y);
    }
    const float zoom = SDL_min(f->w * 0.81f / SDL_max(right - left, 1e-3f), f->h * 0.81f / SDL_max(bottom - top, 1e-3f));
    const Camera want = {angle, (left + right) / 2, (top + bottom) / 2, zoom};

    // Starting again changes the scale, though not the picture.
    if (s->aim == AIM_SNAP || s->lap != m->lap) {
        s->camera = want;
        s->aim = AIM_FOLLOW;
        s->lap = m->lap;
        return;
    }
    const float t = 1 - SDL_expf(-QUICKNESS * (float)f->dt);
    s->camera.angle = angle;
    s->camera.x = mix(s->camera.x, want.x, t);
    s->camera.y = mix(s->camera.y, want.y, t);
    s->camera.zoom *= SDL_powf(want.zoom / s->camera.zoom, t);
}

static SDL_FPoint to_screen(const Camera *const k, const Frame *const f, const SDL_FPoint p) {
    const float c = SDL_cosf(k->angle), n = SDL_sinf(k->angle);
    return (SDL_FPoint){f->w / 2.0f + (p.x * c - p.y * n - k->x) * k->zoom,
                        f->h / 2.0f + (p.x * n + p.y * c - k->y) * k->zoom};
}

// ---- Painting

static SDL_FColor get_color(const float along, const float glow) {
    static const SDL_FColor STOPS[] = {
        {0.10f, 0.80f, 0.66f, 1}, {0.56f, 0.86f, 0.36f, 1}, {1.00f, 0.78f, 0.24f, 1},
        {1.00f, 0.42f, 0.18f, 1}, {0.90f, 0.14f, 0.36f, 1}, {0.56f, 0.24f, 0.86f, 1},
    };
    const int last = (int)SDL_arraysize(STOPS) - 1;
    const float t = SDL_clamp(along, 0, 1) * last;
    const int i = SDL_min((int)t, last - 1);
    const SDL_FColor a = STOPS[i], b = STOPS[i + 1];
    const float white = SDL_clamp(glow, 0, 1);
    return (SDL_FColor){mix(mix(a.r, b.r, t - i), 1, white), mix(mix(a.g, b.g, t - i), 1, white),
                        mix(mix(a.b, b.b, t - i), 1, white), 1};
}

static Result reserve(State *const s, const int vertices, const int indices) {
    if (s->vertex_count + vertices > s->vertex_capacity) {
        const int capacity = (s->vertex_count + vertices) * 2;
        SDL_Vertex *const v = SDL_realloc(s->vertices, capacity * sizeof *v);
        if (!v) return RESULT_FAILED;
        s->vertices = v;
        s->vertex_capacity = capacity;
    }
    if (s->index_count + indices > s->index_capacity) {
        const int capacity = (s->index_count + indices) * 2;
        int *const n = SDL_realloc(s->indices, capacity * sizeof *n);
        if (!n) return RESULT_FAILED;
        s->indices = n;
        s->index_capacity = capacity;
    }
    return RESULT_OK;
}

static void join(State *const s, const int a, const int b) {
    const int quad[6] = {a, a + 1, b, b, a + 1, b + 1};
    for (int i = 0; i < 6; i++) s->indices[s->index_count++] = quad[i];
}

static void flush(State *const s, SDL_Renderer *const renderer, const SDL_BlendMode mode) {
    SDL_SetTextureBlendMode(s->ink, mode);
    if (s->index_count)
        SDL_RenderGeometry(renderer, s->ink, s->vertices, s->vertex_count, s->indices, s->index_count);
    s->vertex_count = s->index_count = 0;
}

static float ink_x(const Ink ink, const int right) { return (ink + (0.5f + 63 * right) / 64) / INK_COUNT; }

static void add_sprite(State *const s, const SDL_FPoint p, const float radius, const Ink ink, const SDL_FColor color) {
    if (reserve(s, 4, 6) != RESULT_OK) return;
    const int base = s->vertex_count;
    for (int i = 0; i < 4; i++)
        s->vertices[s->vertex_count++] = (SDL_Vertex){
            {p.x + (i % 2 ? radius : -radius), p.y + (i / 2 ? radius : -radius)}, color,
            {ink_x(ink, i % 2), (0.5f + 63 * (i / 2)) / 64},
        };
    join(s, base, base + 2);
}

// Draws a ribbon through these dots.
static void add_ribbon(State *const s, const Dot *const dots, const int count, const Ink ink, const float width, const float alpha) {
    if (count < 2 || reserve(s, count * 2, count * 6) != RESULT_OK) return;
    const float half = width / 2 + 0.7f; // the ink has soft edges
    for (int i = 0; i < count; i++) {
        const Dot *const a = &dots[SDL_max(i - 1, 0)], *const b = &dots[SDL_min(i + 1, count - 1)];
        const float dx = b->x - a->x, dy = b->y - a->y, length = SDL_max(SDL_sqrtf(dx * dx + dy * dy), 1e-4f);
        SDL_FColor color = get_color(dots[i].along, dots[i].glow);
        color.a = ink == INK_HAZE && (i == 0 || i == count - 1) ? 0 : alpha; // its ends taper
        for (int k = 0; k < 2; k++) {
            const float side = k ? half : -half;
            s->vertices[s->vertex_count++] = (SDL_Vertex){
                {dots[i].x - dy / length * side, dots[i].y + dx / length * side}, color,
                {ink_x(ink, k), 0.5f},
            };
        }
        if (i > 0) join(s, s->vertex_count - 4, s->vertex_count - 2);
    }
}

// Where a point is along the curve, for its color. Both halves start out the same.
static float get_along(const State *const s, const Moment *const m, const float i) {
    const float whole = i / (s->count - 1);
    if (m->stage != STAGE_UNFOLD) return whole;
    return mix(whole < 0.5f ? 2 * whole : 2 - 2 * whole, whole, m->progress);
}

static float get_glow(const Moment *const m, const float along, const float half) {
    const float behind = (m->glint - along) * 14;
    const float glint = m->stage == STAGE_ADMIRE && behind > -0.5f ? SDL_expf(-behind * behind * (behind > 0 ? 0.6f : 8)) : 0;
    // The half that's moving is a little brighter.
    const float moving = m->stage == STAGE_UNFOLD && half > 0 ? 0.28f * SDL_sinf(PI * m->progress) : 0;
    return 0.85f * glint + moving;
}

// Turns the curve from first to last into dots, rounding its corners.
static int round_off(const State *const s, const Moment *const m, const Frame *const f, const int first,
                     const int last, Dot *const dots) {
    static const float ROUNDING = 0.34f; // of a segment
    const float size = s->camera.zoom * ROUNDING;
    const int steps = size > 24 ? MOST_ROUNDING - 1 : size > 8 ? 4 : size > 2.2f ? 2 : 1;
    const int middle = (s->count - 1) / 2;
    int count = 0;

    SDL_FPoint before = {0, 0}, here = to_screen(&s->camera, f, s->points[first]);
    SDL_FPoint after = to_screen(&s->camera, f, s->points[first + 1]);
    for (int i = first; i <= last; i++) {
        const int end = i == first || i == last;
        // The joint only becomes a corner once it has opened.
        const float round = m->stage == STAGE_UNFOLD && i == middle ? ROUNDING * ease(m->progress * 2 - 1) : ROUNDING;
        const SDL_FPoint p = end ? here : (SDL_FPoint){mix(here.x, before.x, round), mix(here.y, before.y, round)};
        const SDL_FPoint q = end ? here : (SDL_FPoint){mix(here.x, after.x, round), mix(here.y, after.y, round)};
        for (int k = 0; k <= (end ? 0 : steps); k++) {
            const float t = (float)k / steps, u = 1 - t;
            const Dot dot = {
                .x = u * u * p.x + 2 * u * t * here.x + t * t * q.x,
                .y = u * u * p.y + 2 * u * t * here.y + t * t * q.y,
                .along = get_along(s, m, end ? i : i + (2 * t - 1) * round),
            };
            // When segments are tiny, most of them don't matter.
            const Dot *const previous = &dots[SDL_max(count - 1, 0)];
            if (count > 0 && !end && SDL_fabsf(dot.x - previous->x) + SDL_fabsf(dot.y - previous->y) < 0.7f) continue;
            dots[count] = dot;
            dots[count++].glow = get_glow(m, dot.along, i > middle);
        }
        // Long straights need more than two colors.
        const int extra = i < last ? SDL_min((int)(96 / (last - first)), 95) : 0;
        for (int k = 1; k < extra; k++) {
            const float t = mix(i == first ? 0 : round, i + 1 == last ? 1 : 1 - ROUNDING, (float)k / extra);
            dots[count] = (Dot){mix(here.x, after.x, t), mix(here.y, after.y, t), get_along(s, m, i + t), 0};
            dots[count].glow = get_glow(m, dots[count].along, i + t > middle);
            count++;
        }
        before = here;
        here = after;
        if (i + 2 <= last) after = to_screen(&s->camera, f, s->points[i + 2]);
    }
    return count;
}

static void write_level(const Moment *const m, const Frame *const f) {
    const float scale = SDL_max(SDL_roundf(SDL_min(f->w, f->h) / 360.0f), 1), margin = 10;
    const float shown = m->stage == STAGE_STRAIGHTEN ? 1 - ease(m->progress * 4)
                        : m->stage == STAGE_UNFOLD && m->level == 0 ? ease(m->progress * 3) : 1;
    char text[32];
    SDL_snprintf(text, sizeof text, "%d", m->level + (m->stage == STAGE_UNFOLD && m->progress > 0.5f ? 1 : 0));
    SDL_SetRenderScale(f->renderer, scale, scale);
    SDL_SetRenderDrawBlendMode(f->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColorFloat(f->renderer, 0.75f, 0.72f, 0.85f, 0.55f * shown);
    SDL_RenderDebugText(f->renderer, margin, f->h / scale - margin - SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE, text);
    SDL_SetRenderDrawBlendMode(f->renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderScale(f->renderer, 1, 1);
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    static const SDL_FColor NIGHT = {0.022f, 0.018f, 0.042f, 1};
    static Dot dots[(SEGMENTS + 1) * MOST_ROUNDING + 128]; // scratch, so monitors can share it

    State *const s = state;
    const Moment m = get_moment(f->time);
    if (m.stage == STAGE_UNFOLD) unfold(s, &m);
    else straighten(s, &m);
    aim(s, &m, f);

    SDL_SetRenderDrawColorFloat(f->renderer, NIGHT.r, NIGHT.g, NIGHT.b, 1);
    SDL_RenderClear(f->renderer);

    // Straightened, it has to be as thick as the line it starts as.
    const float unit = SDL_min(f->w, f->h) / 1080.0f, thickest = 15 * unit;
    const float natural = SDL_clamp(s->camera.zoom * 0.4f, 1.5f * unit, thickest);
    const float width = m.stage == STAGE_STRAIGHTEN ? mix(natural, thickest, ease(m.progress * 5 - 4)) : natural;

    const int last = s->count - 1, middle = last / 2;
    const int parts = m.stage == STAGE_UNFOLD && m.progress < 0.5f ? 2 : 1; // folded back, it's two ribbons
    // A haze wider than the corners would bunch up inside them.
    const float straight = m.stage == STAGE_STRAIGHTEN ? ease(m.progress * 5 - 4) : 0;
    const float haze_width = mix(SDL_min(width * 6, s->camera.zoom * 0.62f), width * 6, straight);
    const float haze = 0.42f * SDL_max(SDL_clamp((s->camera.zoom - 8) / 40, 0, 1) * (m.stage != STAGE_STRAIGHTEN), straight);
    for (int pass = haze > 0 ? 0 : 1; pass < 2; pass++) {
        for (int i = 0; i < parts; i++) {
            const int from = i ? middle : 0, to = parts == 2 && !i ? middle : last;
            const int count = round_off(s, &m, f, from, to, dots);
            // Lying on the other, the second copy mustn't double its haze.
            const float own = i ? ease(m.progress * 4) : 1;
            add_ribbon(s, dots, count, pass ? INK_LINE : INK_HAZE, pass ? width : haze_width, pass ? 1 : haze * own);
        }
        if (pass) {
            const int ends[3] = {0, last, middle};
            for (int i = 0; i < (m.stage == STAGE_UNFOLD ? 3 : 2); i++)
                add_sprite(s, to_screen(&s->camera, f, s->points[ends[i]]), width / 2 + 0.5f, INK_DISC,
                           get_color(get_along(s, &m, ends[i]), 0));
        }
        flush(s, f->renderer, pass ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_ADD);
    }

    // The pivot
    if (m.stage == STAGE_UNFOLD) {
        const SDL_FPoint p = to_screen(&s->camera, f, s->points[middle]);
        const float lit = SDL_sinf(PI * m.progress), size = width * 0.75f + 4 * unit;
        add_sprite(s, p, size * 7, INK_GLOW, (SDL_FColor){1, 0.35f, 0.2f, 0.9f * lit});
        add_sprite(s, p, size, INK_DISC, (SDL_FColor){1, 0.8f, 0.7f, lit});
        flush(s, f->renderer, SDL_BLENDMODE_ADD);
    }
    write_level(&m, f);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    SDL_free(s->vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static SDL_Texture *make_ink(SDL_Renderer *const renderer) {
    enum { SIZE = 64 };
    SDL_Surface *const image = SDL_CreateSurface(SIZE * INK_COUNT, SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE * INK_COUNT; x++) {
            const float u = (x % SIZE + 0.5f) * 2 / SIZE - 1, v = (y + 0.5f) * 2 / SIZE - 1, r = SDL_sqrtf(u * u + v * v);
            const float edge = 1 - SDL_fabsf(u);
            const float alpha[INK_COUNT] = {
                [INK_DISC] = SDL_clamp((1 - r) * 8, 0, 1),
                [INK_GLOW] = SDL_expf(-r * r * 6) * SDL_clamp((1 - r) * 4, 0, 1),
                [INK_LINE] = SDL_clamp(edge * 5, 0, 1),
                [INK_HAZE] = edge * edge,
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
    make_curve(s);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "dragon",
        .description = "A line unfolds into a dragon curve, and straightens again",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
