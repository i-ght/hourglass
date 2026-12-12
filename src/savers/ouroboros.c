// The snake that eats its own tail, half light and half dark, after the drawing in the
// Chrysopoea of Cleopatra. The words inside it say "the all is one".
//
// The light half is the only lamp: it lights the page, the words, and the dark half. The
// snake swallows some of itself, which tightens the ring and puts out some of the light,
// then lets it out again. The dark half is wound from bands, as in Escher's "Spirals", so
// what has been swallowed shows inside.
//
// A place on the snake is how far back it is from the snout, and either how far out from its
// spine or how far round it. Round is 0 toward us, and a quarter turn at the ring's outside.
// Distances are in halves of the ring's height.
#include "hourglass.h"

static const float PI = 3.14159265358979323846f;
static const float LENGTH = 5.3f; // of the snake
static const float JAW = 0.3f;    // where the mouth ends

enum {
    TRACK = 1024, // points round the ring
    LAMPS = 30,
    ROWS = 512,   // of scales, at most
    ACROSS = 9,   // scales in a row
    STRANDS = 3,  // of the dark half
};

typedef enum { INK_LINE, INK_GLOW, INK_SOLID, INK_SCALE, INK_DISC, INK_COUNT } Ink;

typedef struct {
    float x, y;
} Point;

typedef struct {
    Point at, out; // out is a unit vector, away from the middle of the ring
} Spot;

typedef struct {
    SDL_Texture *ink, *vellum, *hide;
    Spot track[TRACK + 1];
    Point lamps[LAMPS];
    float lamp_powers[LAMPS];
    float rows[ROWS + 1]; // how far back each row of scales is
    int row_count;
    SDL_Vertex *vertices;
    int *indices;
    int quads, capacity;
} State;

typedef struct {
    float x, y, size, unit; // unit is 1 pixel at 1080p
    float head;      // how far round the ring the snout is, 0 to 1, clockwise
    float open;      // the mouth
    float swallowed; // 0 to 1
    float ring;      // its length. The rest of the snake is inside itself.
    float collar;    // where dark gives way to light
    float twist;     // how far round the bands have screwed
    double time;
} View;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

static float bell(const float x) { return SDL_expf(-x * x); }

static SDL_FColor mix_colors(const SDL_FColor a, const SDL_FColor b, const float t) {
    return (SDL_FColor){mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), mix(a.a, b.a, t)};
}

// 0 to 1, always the same for the same numbers
static float scatter(const int a, const int b) {
    Uint64 n = (Uint64)a * 0x9E3779B97F4A7C15u + (Uint64)b * 0xC2B2AE3D27D4EB4Fu;
    n = (n ^ n >> 31) * 0xD6E8FEB86659FD93u;
    return (float)((n ^ n >> 32) & 0xFFFFFF) / 0x1000000;
}

// ---- The snake's shape

// Half its width, that far back
static float get_girth(const float back) {
    static const Point KEYS[] = {{0.0f, 0.13f}, {0.34f, 0.152f}, {0.62f, 0.132f}, {1.1f, 0.15f}, {1.8f, 0.156f}, {2.5f, 0.146f},
                                 {3.1f, 0.116f}, {3.7f, 0.082f}, {4.3f, 0.054f}, {4.85f, 0.032f}, {5.3f, 0.008f}};
    enum { LAST = SDL_arraysize(KEYS) - 1 };
    if (back <= KEYS[0].x) return KEYS[0].y;
    if (back >= KEYS[LAST].x) return KEYS[LAST].y;
    int i = 0;
    while (back > KEYS[i + 1].x) i++;
    const Point a = KEYS[i], b = KEYS[i + 1], before = KEYS[SDL_max(i - 1, 0)], after = KEYS[SDL_min(i + 2, LAST)];
    const float wide = b.x - a.x, t = (back - a.x) / wide;
    const float leave = (b.y - before.y) / (b.x - before.x) * wide, arrive = (after.y - a.y) / (after.x - a.x) * wide;
    return (2 * t * t * t - 3 * t * t + 1) * a.y + (t * t * t - 2 * t * t + t) * leave + (3 * t * t - 2 * t * t * t) * b.y + (t * t * t - t * t) * arrive;
}

// The ring: the drawing's oval, swaying a little. The whole snake keeps to it, so its mouth
// and tail always meet.
static void lay_track(State *const s, const double time, const float ring) {
    enum { FINE = 2048 };
    Point p[FINE + 1];
    float lengths[FINE + 1];
    for (int i = 0; i <= FINE; i++) {
        const float a = 2 * PI * (i % FINE) / FINE;
        const float sway = 1 + 0.020f * SDL_sinf(3 * a + cycle(time / 11)) + 0.013f * SDL_sinf(5 * a - cycle(time / 7));
        p[i] = (Point){0.62f * sway * SDL_cosf(a), 0.82f * sway * SDL_sinf(a)};
        lengths[i] = i ? lengths[i - 1] + SDL_sqrtf((p[i].x - p[i - 1].x) * (p[i].x - p[i - 1].x) + (p[i].y - p[i - 1].y) * (p[i].y - p[i - 1].y)) : 0;
    }
    const float scale = ring / lengths[FINE];
    for (int i = 0, k = 0; i <= TRACK; i++) {
        const float along = lengths[FINE] * i / TRACK;
        while (k < FINE - 1 && lengths[k + 1] < along) k++;
        const float t = (along - lengths[k]) / (lengths[k + 1] - lengths[k]);
        s->track[i].at = (Point){scale * mix(p[k].x, p[k + 1].x, t), scale * mix(p[k].y, p[k + 1].y, t)};
    }
    for (int i = 0; i <= TRACK; i++) {
        const Point a = s->track[(i + TRACK - 1) % TRACK].at, b = s->track[(i + 1) % TRACK].at;
        const float dx = b.x - a.x, dy = b.y - a.y, d = SDL_sqrtf(dx * dx + dy * dy);
        s->track[i].out = (Point){dy / d, -dx / d};
    }
}

static Spot get_spot(const State *const s, const View *const v, const float back) {
    float turns = v->head + back / v->ring;
    turns -= SDL_floorf(turns);
    const float x = turns * TRACK;
    const int i = SDL_min((int)x, TRACK - 1);
    const Spot a = s->track[i], b = s->track[i + 1];
    const float t = x - i;
    return (Spot){{mix(a.at.x, b.at.x, t), mix(a.at.y, b.at.y, t)}, {mix(a.out.x, b.out.x, t), mix(a.out.y, b.out.y, t)}};
}

static Point reach(const Spot spot, const float out) { return (Point){spot.at.x + spot.out.x * out, spot.at.y + spot.out.y * out}; }

static SDL_FPoint show(const View *const v, const Point p) { return (SDL_FPoint){v->x + p.x * v->size, v->y + p.y * v->size}; }

// ---- Light

// What it swallows, it can't shine with.
static float get_glow(const View *const v) { return mix(1.5f, 0.5f, v->swallowed); }

static void place_lamps(State *const s, const View *const v) {
    for (int i = 0; i < LAMPS; i++) {
        const float back = mix(v->collar - 0.2f, v->ring, (i + 0.5f) / LAMPS);
        s->lamps[i] = get_spot(s, v, back).at;
        s->lamp_powers[i] = get_girth(back) * smooth(v->collar - 0.3f, v->collar + 0.5f, back) * get_glow(v) * (v->ring - v->collar) / 2.3f;
    }
}

// How much light reaches somewhere, and which way it's from
static float get_light(const State *const s, const Point p, Point *const from) {
    float sum = 0;
    Point way = {0, 0};
    for (int i = 0; i < LAMPS; i++) {
        const float dx = s->lamps[i].x - p.x, dy = s->lamps[i].y - p.y, d2 = dx * dx + dy * dy;
        const float light = s->lamp_powers[i] / (d2 + 0.07f), far = light / SDL_sqrtf(d2 + 1e-4f);
        sum += light;
        way.x += dx * far;
        way.y += dy * far;
    }
    if (from) *from = (Point){way.x / (sum + 1e-6f), way.y / (sum + 1e-6f)};
    return sum * 0.22f;
}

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

static void flush(State *const s, SDL_Renderer *const renderer, SDL_Texture *const texture, const SDL_BlendMode mode) {
    SDL_SetTextureBlendMode(texture, mode);
    if (s->quads) SDL_RenderGeometry(renderer, texture, s->vertices, s->quads * 4, s->indices, s->quads * 6);
    s->quads = 0;
}

static SDL_FPoint get_ink(const Ink ink, const float x, const float y) { return (SDL_FPoint){(ink + (0.5f + 63 * x) / 64) / INK_COUNT, (0.5f + 63 * y) / 64}; }

static void add_stamp(State *const s, const Ink ink, const SDL_FPoint p, const float radius, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) q[i] = (SDL_Vertex){{p.x + (i % 2 ? radius : -radius), p.y + (i / 2 ? radius : -radius)}, color, get_ink(ink, i % 2, i / 2)};
}

static void add_patch(State *const s, const SDL_FPoint *const p, const SDL_FColor *const c) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) q[i] = (SDL_Vertex){p[i], c[i], get_ink(INK_SOLID, 0.5f, 0.5f)};
}

// Tapers from one width to the other
static void add_line(State *const s, const SDL_FPoint a, const SDL_FPoint b, const float from_width, const float to_width, const SDL_FColor color) {
    const float dx = b.x - a.x, dy = b.y - a.y, length = SDL_sqrtf(dx * dx + dy * dy);
    if (length < 1e-3f) return;
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) {
        const SDL_FPoint p = i / 2 ? b : a;
        const float side = (i % 2 ? 1 : -1) * ((i / 2 ? to_width : from_width) / 2 + 0.6f) / length;
        q[i] = (SDL_Vertex){{p.x - dy * side, p.y + dx * side}, color, get_ink(INK_LINE, i % 2, 0.5f)};
    }
}

static void add_vellum(State *const s, const View *const v, const Frame *const f) {
    enum { COLUMNS = 80, LINES = 50 };
    SDL_FColor colors[LINES + 1][COLUMNS + 1];
    for (int j = 0; j <= LINES; j++)
        for (int i = 0; i <= COLUMNS; i++) {
            const Point p = {((float)f->w * i / COLUMNS - v->x) / v->size, ((float)f->h * j / LINES - v->y) / v->size};
            const float light = get_light(s, p, NULL), b = 1 - SDL_expf(-1.05f * light);
            colors[j][i] = (SDL_FColor){0.055f + 0.86f * b, 0.048f + 0.66f * b, 0.052f + 0.40f * b, 1};
        }
    for (int j = 0; j < LINES; j++)
        for (int i = 0; i < COLUMNS; i++) {
            SDL_Vertex *const q = add_quad(s);
            if (!q) return;
            for (int k = 0; k < 4; k++) {
                const int x = i + k % 2, y = j + k / 2;
                const SDL_FPoint p = {(float)f->w * x / COLUMNS, (float)f->h * y / LINES};
                // The grain drifts along with the rest.
                q[k] = (SDL_Vertex){p, colors[y][x], {(p.x - v->x) / v->size / 1.6f + 8, (p.y - v->y) / v->size / 1.6f + 8}};
            }
        }
}

// "The all is one", traced from the drawing, in its pixels. Zeros end a stroke.
static void add_words(State *const s, const View *const v) {
    static const Sint16 STROKES[][2] = {
        {443, 364}, {451, 379}, {0, 0}, {414, 379}, {417, 381}, {419, 380}, {0, 0}, {393, 425}, {383, 428},
        {375, 436}, {370, 450}, {0, 0}, {370, 450}, {363, 452}, {355, 464}, {355, 474}, {361, 481}, {376, 488},
        {387, 487}, {390, 483}, {389, 465}, {0, 0}, {370, 450}, {380, 453}, {0, 0}, {380, 453}, {382, 462},
        {389, 465}, {0, 0}, {380, 453}, {390, 454}, {0, 0}, {390, 454}, {389, 465}, {0, 0}, {390, 454},
        {413, 456}, {427, 456}, {431, 454}, {445, 455}, {449, 460}, {450, 489}, {0, 0}, {481, 459}, {475, 464},
        {470, 483}, {467, 489}, {464, 490}, {0, 0}, {450, 489}, {448, 491}, {446, 502}, {446, 515}, {448, 517},
        {0, 0}, {450, 489}, {464, 490}, {0, 0}, {464, 490}, {461, 502}, {457, 509}, {448, 517}, {0, 0},
        {368, 546}, {375, 557}, {0, 0}, {566, 551}, {559, 552}, {0, 0}, {296, 581}, {303, 582}, {0, 0},
        {336, 601}, {333, 599}, {319, 599}, {310, 602}, {0, 0}, {336, 601}, {333, 621}, {333, 627}, {336, 629},
        {0, 0}, {336, 601}, {363, 601}, {375, 603}, {0, 0}, {375, 603}, {373, 614}, {376, 625}, {382, 629},
        {391, 629}, {394, 626}, {396, 617}, {394, 603}, {389, 599}, {375, 603}, {0, 0}, {459, 603}, {475, 603},
        {0, 0}, {459, 603}, {454, 601}, {439, 601}, {434, 605}, {0, 0}, {459, 603}, {456, 609}, {455, 621},
        {457, 630}, {0, 0}, {475, 603}, {474, 628}, {0, 0}, {475, 603}, {491, 602}, {498, 604}, {0, 0},
        {498, 604}, {498, 626}, {493, 630}, {474, 628}, {0, 0}, {498, 604}, {513, 603}, {524, 605}, {0, 0},
        {524, 605}, {523, 623}, {527, 627}, {546, 628}, {556, 624}, {0, 0}, {524, 605}, {538, 603}, {554, 608},
        {556, 624}, {0, 0}, {596, 605}, {596, 630}, {0, 0}, {626, 605}, {621, 614}, {620, 627}, {617, 630},
        {610, 632}, {596, 630}, {0, 0}, {556, 624}, {573, 631}, {594, 630}, {0, 0}, {474, 628}, {457, 630},
        {0, 0}, {457, 630}, {456, 637}, {0, 0}, {594, 630}, {593, 643}, {590, 648}, {589, 656}, {591, 664},
        {0, 0}, {594, 630}, {596, 630}, {0, 0},
    };
    const float scale = v->ring / 2600; // they shrink from the snake
    const SDL_FColor ink = {0.045f, 0.028f, 0.022f, 0.93f};
    for (int i = 0; i + 1 < (int)SDL_arraysize(STROKES); i++) {
        const Sint16 *const a = STROKES[i], *const b = STROKES[i + 1];
        if (!a[0]) continue;
        const float wide = 11 * scale * v->size;
        const SDL_FPoint p = show(v, (Point){(a[0] - 467) * scale, (a[1] - 520) * scale});
        add_stamp(s, INK_DISC, p, 0.87f * (wide / 2 + 0.6f), ink); // so that strokes join
        if (b[0]) add_line(s, p, show(v, (Point){(b[0] - 467) * scale, (b[1] - 520) * scale}), wide, wide, ink);
    }
}

static SDL_FColor get_light_skin(const View *const v, const float back, const float round) {
    const SDL_FColor c = mix_colors((SDL_FColor){0.80f, 0.36f, 0.07f, 1}, (SDL_FColor){1, 0.93f, 0.70f, 1}, smooth(0.1f, 0.95f, SDL_cosf(round)));
    // It dims to embers, but keeps its heat where it's swallowed, past the dark of the throat.
    const float inside = back - v->ring, ember = v->swallowed * (1 - smooth(JAW, JAW + 0.3f, inside));
    const float b = 1.03f * mix(1, 0.06f, smooth(0.10f, JAW, inside) * (1 - smooth(JAW + 0.05f, JAW + 0.25f, inside)));
    return (SDL_FColor){c.r * b * mix(1, 0.90f, ember), c.g * b * mix(1, 0.52f, ember), c.b * b * mix(1, 0.28f, ember), 1};
}

static SDL_FColor get_dark_skin(const State *const s, const Spot spot, const float back, const float round) {
    const float facing = SDL_cosf(round), outward = SDL_sinf(round);
    Point from;
    const float light = get_light(s, reach(spot, outward * get_girth(back)), &from);
    const float side = SDL_max((from.x * spot.out.x + from.y * spot.out.y) * outward, 0);
    const float sheen = light * (0.035f * facing + 0.34f * side * side);
    return (SDL_FColor){0.012f + sheen, 0.012f + 0.74f * sheen, 0.018f + 0.46f * sheen, 1};
}

// The light half, from the tail up
static void add_body(State *const s, const View *const v, const float first, const float last) {
    enum { STEPS = 200, SIDES = 12 };
    SDL_FPoint old_points[SIDES + 1];
    SDL_FColor old_colors[SIDES + 1];
    for (int i = 0; i <= STEPS; i++) {
        const float back = mix(last, first, (float)i / STEPS);
        const Spot spot = get_spot(s, v, back);
        SDL_FPoint points[SIDES + 1];
        SDL_FColor colors[SIDES + 1];
        for (int k = 0; k <= SIDES; k++) {
            const float round = ((float)k / SIDES - 0.5f) * PI;
            const SDL_FColor c = get_light_skin(v, back, round);
            points[k] = show(v, reach(spot, SDL_sinf(round) * get_girth(back)));
            colors[k] = (SDL_FColor){c.r * 0.45f, c.g * 0.40f, c.b * 0.36f, 1}; // the shade between scales
        }
        for (int k = 0; i && k < SIDES; k++)
            add_patch(s, (SDL_FPoint[4]){old_points[k], old_points[k + 1], points[k], points[k + 1]}, (SDL_FColor[4]){old_colors[k], old_colors[k + 1], colors[k], colors[k + 1]});
        const float wide = 4.2f * v->unit * smooth(0, 0.03f, get_girth(back));
        for (int k = 0; i && k <= SIDES; k += SIDES) add_line(s, old_points[k], points[k], wide, wide, (SDL_FColor){0.05f, 0.025f, 0.015f, 1});
        SDL_memcpy(old_points, points, sizeof points);
        SDL_memcpy(old_colors, colors, sizeof colors);
    }
}

static void add_scales(State *const s, const View *const v, const float first, const float last) {
    // From the tail up, as each overlaps the one behind it
    for (int i = s->row_count - 2; i >= 0; i--) {
        const float start = s->rows[i], end = SDL_min(start + 1.75f * (s->rows[i + 1] - start), LENGTH);
        if (start < first || start >= last) continue;
        const Spot front = get_spot(s, v, start), rear = get_spot(s, v, end);
        const float front_width = get_girth(start), rear_width = get_girth(end);
        const int odd = i & 1;
        for (int j = 0; j < ACROSS + odd; j++) {
            const float middle = (j + (odd ? 0 : 0.5f)) / ACROSS - 0.5f, half = 0.56f / ACROSS;
            const float left = SDL_sinf(SDL_clamp(middle - half, -0.5f, 0.5f) * PI), right = SDL_sinf(SDL_clamp(middle + half, -0.5f, 0.5f) * PI);
            // The drawing's light half has dark spots.
            const float b = mix(0.90f, 1.12f, scatter(i, j + 100)) * (scatter(i, j + 200) < 0.06f ? 0.14f : 1);
            const SDL_FColor skin = get_light_skin(v, start, middle * PI), c = {SDL_min(skin.r * b, 1), SDL_min(skin.g * b, 1), SDL_min(skin.b * b, 1), 1};
            SDL_Vertex *const q = add_quad(s);
            if (!q) return;
            const Point corners[4] = {reach(front, left * front_width), reach(front, right * front_width), reach(rear, left * rear_width), reach(rear, right * rear_width)};
            for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){show(v, corners[k]), c, get_ink(INK_SCALE, k % 2, k / 2)};
        }
    }
}

// ---- The dark half

static const float WINDING = 6.6f; // radians round, for each unit back

// How much of the way round its bands cover: all of it at the neck, then they part to show
// what's inside. They close, and the gaps open again on the light half, until no dark is left.
static float get_cover(const View *const v, const float back) {
    const float shut = v->collar - 0.55f;
    if (back < shut) return 1 - 0.56f * smooth(JAW + 0.22f, JAW + 0.75f, back) * (1 - smooth(shut - 0.5f, shut, back));
    return 1 - smooth(shut, v->collar + 0.65f, back);
}

// How brightly what's been swallowed lights the inside there
static float get_inner_light(const View *const v, const float back) {
    const float tail = LENGTH - v->ring; // how far back the tip of it is
    return smooth(tail + 0.12f, tail - 0.35f, back) * mix(0.45f, 1, smooth(0.01f, 0.07f, get_girth(v->ring + SDL_min(back, tail))));
}

typedef enum { SIDE_NEAR, SIDE_FAR } Side;
typedef enum { LAYER_SKIN, LAYER_SCALES, LAYER_EDGES } Layer;

static void add_bands(State *const s, const View *const v, const Side side, const Layer layer) {
    enum { STEPS = 250, SIDES = 9 };
    const float first = JAW, last = v->collar + 0.65f, middle = side == SIDE_FAR ? PI : 0;
    const int low = (int)SDL_floorf((middle - 3 - v->twist - WINDING * last) * STRANDS / (2 * PI)), high = (int)SDL_ceilf((middle + 3 - v->twist - WINDING * first) * STRANDS / (2 * PI));
    for (int n = low; n <= high; n++) {
        SDL_Vertex old[SIDES + 1] = {0};
        int had = 0, row = 0;
        for (int i = 0; i <= STEPS; i++) {
            const float back = mix(first, last, (float)i / STEPS), cover = get_cover(v, back);
            const float round = n * 2 * PI / STRANDS + v->twist + WINDING * back, half = cover * PI / STRANDS;
            const float from = SDL_max(round - half, middle - PI / 2), to = SDL_min(round + half, middle + PI / 2);
            if (to <= from) {
                had = 0;
                continue;
            }
            while (row < s->row_count - 2 && s->rows[row + 1] < back) row++;
            const float along = row + SDL_max(back - s->rows[row], 0) / (s->rows[row + 1] - s->rows[row]);
            const float girth = get_girth(back) * (side == SIDE_FAR ? 0.96f : 1), inner = get_inner_light(v, back), gap = smooth(0, 0.12f, 1 - cover);
            const int lit = back > v->collar - 0.55f; // it lies on the light half
            const Spot spot = get_spot(s, v, back);
            SDL_Vertex now[SIDES + 1];
            for (int k = 0; k <= SIDES; k++) {
                const float a = mix(from, to, (float)k / SIDES);
                SDL_FColor c;
                SDL_FPoint uv = get_ink(INK_SOLID, 0.5f, 0.5f);
                if (side == SIDE_FAR) {
                    const float glow = 0.02f + inner * mix(0.16f, 0.46f, -SDL_cosf(a));
                    c = (SDL_FColor){0.02f + 0.72f * glow, 0.015f + 0.30f * glow, 0.018f + 0.07f * glow, 1};
                } else {
                    c = get_dark_skin(s, spot, back, a);
                }
                if (layer == LAYER_SCALES) {
                    const float lift = side == SIDE_FAR ? 1.4f : 1.9f;
                    c = (SDL_FColor){c.r * lift, c.g * lift, c.b * lift, smooth(JAW + 0.12f, JAW + 0.45f, back)};
                    uv = (SDL_FPoint){(a - v->twist) * ACROSS / PI, along / 2};
                }
                now[k] = (SDL_Vertex){show(v, reach(spot, SDL_sinf(a) * girth)), c, uv};
            }
            for (int k = 0; had && layer != LAYER_EDGES && k < SIDES; k++) {
                SDL_Vertex *const q = add_quad(s);
                if (!q) return;
                q[0] = old[k];
                q[1] = old[k + 1];
                q[2] = now[k];
                q[3] = now[k + 1];
            }
            for (int k = 0; had && layer == LAYER_EDGES && k <= SIDES; k += SIDES) {
                // Either the snake's outline, or the band's own edge, which catches the light inside
                const int outline = k ? to >= middle + PI / 2 : from <= middle - PI / 2;
                const float b = lit ? 0 : side == SIDE_FAR ? 0.12f * inner : inner;
                const SDL_FColor c = outline ? (SDL_FColor){0.05f, 0.025f, 0.015f, 1} : (SDL_FColor){0.035f + 0.96f * b, 0.02f + 0.50f * b, 0.018f + 0.14f * b, gap};
                add_line(s, old[k].position, now[k].position, 2.4f * v->unit, 2.4f * v->unit, c);
            }
            SDL_memcpy(old, now, sizeof now);
            had = 1;
        }
    }
}

// The spines down the dark half's back
static void add_crest(State *const s, const View *const v) {
    enum { EVERY = 2, BENDS = 6 };
    for (int i = 0; i < s->row_count; i += EVERY) {
        const float back = s->rows[i];
        // They grow only where there's a band to grow from.
        const float round = (PI / 2 - v->twist - WINDING * back) * STRANDS / (2 * PI), off = SDL_fabsf(round - SDL_roundf(round)) * 2, cover = get_cover(v, back);
        const float rooted = cover > 0.98f ? 1 : smooth(cover, cover - 0.25f, off);
        const float size = smooth(0.55f, 0.95f, back) * (1 - smooth(v->collar - 0.3f, v->collar + 0.2f, back)) * mix(0.75f, 1.15f, scatter(i, 7)) * rooted;
        if (size <= 0.02f) continue;
        const float sway = 0.012f * SDL_sinf(cycle(v->time / 2.3) - back * 5);
        const float width = get_girth(back);
        SDL_FPoint p[BENDS + 1];
        for (int k = 0; k <= BENDS; k++) { // out, then curving back
            const float far = (float)k / BENDS, along = (0.02f + (0.115f + sway) * far * far) * size;
            p[k] = show(v, reach(get_spot(s, v, back + along), width - 0.02f + (0.02f + 0.072f * size) * far * (1.5f - 0.5f * far)));
        }
        SDL_FPoint old_edges[2];
        for (int k = 0; k <= BENDS; k++) {
            const SDL_FPoint a = p[SDL_max(k - 1, 0)], b = p[SDL_min(k + 1, BENDS)];
            const float dx = b.x - a.x, dy = b.y - a.y, half = (0.028f * size * v->size * (1 - (float)k / BENDS) + 0.6f) / (SDL_sqrtf(dx * dx + dy * dy) + 1e-3f);
            const SDL_FPoint edges[2] = {{p[k].x + dy * half, p[k].y - dx * half}, {p[k].x - dy * half, p[k].y + dx * half}};
            SDL_Vertex *const q = k ? add_quad(s) : NULL;
            for (int m = 0; q && m < 4; m++) q[m] = (SDL_Vertex){m / 2 ? edges[m % 2] : old_edges[m % 2], {0.014f, 0.012f, 0.016f, 1}, get_ink(INK_LINE, m % 2, 0.5f)};
            SDL_memcpy(old_edges, edges, sizeof edges);
        }
    }
}

// Half of the mouth: side is 1 for the upper jaw, outside, or -1 for the lower.
static void add_jaw(State *const s, const View *const v, const int side) {
    enum { STEPS = 28, SIDES = 6 };
    const float length = side > 0 ? 0.40f : 0.25f, full = get_girth(v->ring), gape = (side > 0 ? 0.06f + 0.20f * v->open : 0.10f + 0.34f * v->open) + 1.1f * full;
    const float girth = get_girth(JAW);
    SDL_FPoint old_points[SIDES + 1];
    SDL_FColor old_colors[SIDES + 1];
    for (int i = 0; i <= STEPS; i++) {
        const float t = (float)i / STEPS, ahead = t * length, back = JAW - ahead;
        // The upper ends in a beak that hooks down, like the drawing's.
        const float hook = side > 0 ? -0.052f * t * t * t : 0;
        const float outer = girth * (1 - (side > 0 ? 0.72f * SDL_powf(t, 2.1f) : 0.80f * SDL_powf(t, 1.5f))) + hook, inner = 0.45f * full * (1 - t) + (side > 0 ? 0.030f : 0.012f) * t + hook;
        const Spot spot = get_spot(s, v, back);
        const float lips = mix(inner, outer, 1 - SDL_powf(t, 7));
        SDL_FPoint points[SIDES + 1];
        SDL_FColor colors[SIDES + 1];
        for (int k = 0; k <= SIDES; k++) {
            const float across = (float)k / SIDES, out = side * (mix(inner, lips, across) + gape * ahead);
            points[k] = show(v, reach(spot, out));
            colors[k] = get_dark_skin(s, spot, SDL_max(back, 0), side * across * 1.35f);
        }
        for (int k = 0; i && k < SIDES; k++)
            add_patch(s, (SDL_FPoint[4]){old_points[k], old_points[k + 1], points[k], points[k + 1]}, (SDL_FColor[4]){old_colors[k], old_colors[k + 1], colors[k], colors[k + 1]});
        const SDL_FColor edge = {0.03f, 0.02f, 0.018f, 1};
        for (int k = 0; i && k <= SIDES; k += SIDES) add_line(s, old_points[k], points[k], 2.2f * v->unit, 2.2f * v->unit, edge);
        SDL_memcpy(old_points, points, sizeof points);
        SDL_memcpy(old_colors, colors, sizeof colors);
    }
}

static void add_disc(State *const s, const View *const v, const float back, const float out, const float length, const float height, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) {
        const Point p = reach(get_spot(s, v, back + (i % 2 ? length : -length)), out + (i / 2 ? height : -height));
        q[i] = (SDL_Vertex){show(v, p), color, get_ink(INK_DISC, i % 2, i / 2)};
    }
}

// A crescent, as drawn, and a spark in it
static void add_eye(State *const s, const View *const v) {
    static const double BLINK_EVERY = 6.5;
    static const float BACK = 0.40f, OUT = 0.058f, RADIUS = 0.040f;
    const SDL_FColor white = {1, 0.93f, 0.74f, 1}, black = {0.008f, 0.006f, 0.008f, 1};
    const float since = (float)SDL_fmod(v->time, BLINK_EVERY), lid = 1 - 0.95f * bell((since - 3) / 0.09f);
    add_disc(s, v, BACK, OUT, RADIUS * 1.1f, RADIUS * lid, white);
    add_disc(s, v, BACK - 0.003f, OUT + 0.013f * lid, RADIUS * 0.90f, RADIUS * 0.80f * lid, black);
    add_disc(s, v, BACK - 0.008f, OUT + 0.010f * lid, RADIUS * 0.22f, RADIUS * 0.22f * lid, white);
}

// ---- Saver

// 0 to 1 and back: down in three gulps, and out in one long breath
static float get_swallowed(const float beat, float *const open) {
    enum { SWALLOWS = 3 };
    static const float DOWN = 0.46f, HOLD = 0.53f, OUT = 0.95f;
    const float gulp = SDL_clamp(beat / DOWN, 0, 1) * SWALLOWS, part = gulp - SDL_floorf(gulp);
    *open = beat < DOWN ? smooth(0, 0.35f, part) * (1 - smooth(0.6f, 0.95f, part)) : 0.45f * smooth(HOLD, HOLD + 0.1f, beat) * (1 - smooth(OUT - 0.1f, OUT, beat));
    if (beat < DOWN) return (SDL_floorf(gulp) + smooth(0.15f, 0.95f, part)) / SWALLOWS;
    return 1 - smooth(HOLD, OUT, beat);
}

static View get_view(const Frame *const f) {
    static const double LAP_SECONDS = 40, SWALLOW_SECONDS = 17, TWIST_SECONDS = 60, DRIFT_SECONDS = 311;
    static const float LEAST = 0.45f, MOST = 1.5f; // swallowed
    const float size = SDL_min(f->h * 0.425f, f->w * 0.50f);
    // It drifts, to spare the screen.
    const float room = SDL_max(f->w / 2.0f - size, 0), drift = SDL_min(0.12f * f->w, room) * SDL_sinf(cycle(f->time / DRIFT_SECONDS));
    View v = {.x = f->w / 2.0f + drift, .y = f->h / 2.0f, .size = size, .unit = size / 459, .time = f->time};
    v.head = (float)(1 - SDL_fmod(f->time / LAP_SECONDS + 0.44, 1)); // it starts as drawn
    v.swallowed = get_swallowed((float)SDL_fmod(f->time / SWALLOW_SECONDS, 1), &v.open);
    v.ring = LENGTH - mix(LEAST, MOST, v.swallowed);
    v.collar = 2.35f + 0.2f * v.swallowed;
    v.twist = cycle(f->time / TWIST_SECONDS) - 2.4f * v.swallowed;
    return v;
}

static void draw(void *const state, const Frame *const f) {
    State *const s = state;
    const View v = get_view(f);
    lay_track(s, f->time, v.ring);
    place_lamps(s, &v);

    add_vellum(s, &v, f);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_WRAP);
    flush(s, f->renderer, s->vellum, SDL_BLENDMODE_NONE);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
    add_words(s, &v);
    // The dark half sheds dark.
    for (int i = 0; i < LAMPS; i++) {
        const float back = mix(0.1f, v.collar, (i + 0.5f) / LAMPS);
        add_stamp(s, INK_GLOW, show(&v, get_spot(s, &v, back).at), 0.46f * v.size, (SDL_FColor){0.01f, 0.008f, 0.015f, mix(0.11f, 0.15f, v.swallowed)});
    }
    flush(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND);
    for (int i = 0; i < LAMPS; i++) {
        const float p = s->lamp_powers[i];
        add_stamp(s, INK_GLOW, show(&v, s->lamps[i]), (0.16f + 1.6f * p) * v.size, (SDL_FColor){0.68f * p, 0.36f * p, 0.10f * p, 1});
    }
    flush(s, f->renderer, s->ink, SDL_BLENDMODE_ADD);

    // From the far side to the near: the dark half's far bands, the light half and what's
    // swallowed of it, then the near bands
    add_crest(s, &v);
    for (int side = SIDE_FAR; side >= SIDE_NEAR; side--) {
        add_bands(s, &v, side, LAYER_SKIN);
        flush(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND);
        add_bands(s, &v, side, LAYER_SCALES);
        SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_WRAP);
        flush(s, f->renderer, s->hide, SDL_BLENDMODE_BLEND);
        SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
        add_bands(s, &v, side, LAYER_EDGES);
        if (side == SIDE_FAR) {
            const float ends[] = {LENGTH, 3.1f, v.collar - 0.5f};
            for (int i = 0; i < 2; i++) {
                add_body(s, &v, ends[i + 1], ends[i]);
                add_scales(s, &v, ends[i + 1], ends[i]);
            }
        }
    }
    add_jaw(s, &v, -1);
    add_jaw(s, &v, 1);
    add_eye(s, &v);
    flush(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND);

    // Its glare, and that of what's inside
    for (int i = 0; i < LAMPS; i++) {
        const float p = s->lamp_powers[i];
        add_stamp(s, INK_GLOW, show(&v, s->lamps[i]), (0.08f + 1.2f * p) * v.size, (SDL_FColor){0.55f * p, 0.32f * p, 0.11f * p, 1});
    }
    enum { EMBERS = 16 };
    for (int i = 0; i < EMBERS; i++) {
        const float back = mix(JAW + 0.35f, v.collar - 0.7f, (i + 0.5f) / EMBERS), b = 0.11f * get_inner_light(&v, back) * smooth(0, 0.3f, 1 - get_cover(&v, back));
        add_stamp(s, INK_GLOW, show(&v, get_spot(s, &v, back).at), 0.24f * v.size, (SDL_FColor){b, 0.42f * b, 0.08f * b, 1});
    }
    flush(s, f->renderer, s->ink, SDL_BLENDMODE_ADD);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->vellum) SDL_DestroyTexture(s->vellum);
    if (s->hide) SDL_DestroyTexture(s->hide);
    SDL_free(s->vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

// A scale: round at the back, with a dark rim and a ridge down the middle. Far is 1 at its
// edge.
static float shade_scale(const float u, const float w, float *const far) {
    *far = SDL_sqrtf(u * u + (w > -0.2f ? (w + 0.2f) * (w + 0.2f) / 1.44f : 0));
    return mix(0.36f, 1, smooth(0.98f, 0.74f, *far)) * mix(0.74f, 1, smooth(-1, 0.3f, w)) * (0.88f + 0.12f * bell(u / 0.2f));
}

// Scales that tile: one across, and two rows
static SDL_Texture *make_hide(SDL_Renderer *const renderer) {
    enum { WIDE = 48, TALL = 96 };
    SDL_Surface *const image = SDL_CreateSurface(WIDE, TALL, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < TALL; y++)
        for (int x = 0; x < WIDE; x++) {
            const float across = (x + 0.5f) / WIDE, along = (y + 0.5f) * 2 / TALL;
            float b = 0.3f;
            for (int row = (int)along; row >= (int)along - 1; row--) // the one in front lies on top
                for (int k = -1; k <= 1; k++) {
                    float far;
                    const float shade = shade_scale((across - k - (row & 1 ? 0 : 0.5f)) / 0.56f, (along - row) * 2 / 1.75f - 1, &far);
                    b = mix(b, shade, SDL_clamp((1 - far) * 12, 0, 1));
                }
            SDL_WriteSurfacePixelFloat(image, x, y, b, b, b, 1);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static SDL_Texture *make_ink(SDL_Renderer *const renderer) {
    enum { SIZE = 64 };
    SDL_Surface *const image = SDL_CreateSurface(SIZE * INK_COUNT, SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE * INK_COUNT; x++) {
            const float u = (x % SIZE + 0.5f) * 2 / SIZE - 1, w = (y + 0.5f) * 2 / SIZE - 1, r2 = u * u + w * w;
            float far;
            const float shade = shade_scale(u, w, &far);
            const float alpha[INK_COUNT] = {
                [INK_LINE] = SDL_clamp((1 - SDL_fabsf(u)) * 3, 0, 1),
                [INK_GLOW] = SDL_expf(-r2 * 4) * SDL_clamp((1 - SDL_sqrtf(r2)) * 3, 0, 1),
                [INK_SOLID] = 1,
                [INK_DISC] = SDL_clamp((1 - SDL_sqrtf(r2)) * 14, 0, 1),
                [INK_SCALE] = SDL_clamp((1 - far) * 12, 0, 1),
            };
            const float b = x / SIZE == INK_SCALE ? shade : 1;
            SDL_WriteSurfacePixelFloat(image, x, y, b, b, b, alpha[x / SIZE]);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

// Smooth noise that tiles
static float get_noise(const float x, const float y, const int cells, const int kind) {
    const int i = (int)x, j = (int)y;
    const float u = smooth(0, 1, x - i), w = smooth(0, 1, y - j);
    float corners[4];
    for (int k = 0; k < 4; k++) corners[k] = scatter((i + k % 2) % cells + (j + k / 2) % cells * cells, kind);
    return mix(mix(corners[0], corners[1], u), mix(corners[2], corners[3], u), w);
}

static SDL_Texture *make_vellum(SDL_Renderer *const renderer) {
    enum { SIZE = 512 };
    SDL_Surface *const image = SDL_CreateSurface(SIZE, SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) {
            float b = 0.80f;
            for (int cells = 4, k = 0; cells <= 256; cells *= 2, k++)
                b += (get_noise((float)x * cells / SIZE, (float)y * cells / SIZE, cells, k) - 0.5f) * (k < 3 ? 0.13f : 0.075f);
            SDL_WriteSurfacePixelFloat(image, x, y, SDL_clamp(b, 0, 1), SDL_clamp(b * 0.99f, 0, 1), SDL_clamp(b * 0.96f, 0, 1), 1);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    s->ink = make_ink(f->renderer);
    s->vellum = make_vellum(f->renderer);
    s->hide = make_hide(f->renderer);
    if (!s->ink || !s->vellum || !s->hide) {
        quit(s);
        return RESULT_FAILED;
    }
    // Scales are as long as they're wide, so rows crowd together toward the tail.
    for (float back = JAW; s->row_count <= ROWS && back < LENGTH; s->row_count++) {
        s->rows[s->row_count] = back;
        back += SDL_max(get_girth(back) * 0.27f, 0.006f);
    }
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "ouroboros",
        .description = "Half light, half dark, a snake swallows its tail and lets it out",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
