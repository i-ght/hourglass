// A forest pool. A whirlpool opens in it, and the trees pour in, after whirlpool.png.
//
// The funnel is a curved mirror. Looking down, flat water shows the sky overhead. The
// steeper the funnel gets, the nearer the horizon it reflects: sky, then treetops, then
// trunks, from across the pool. So a ring of trees stands round it, branches outward.
//
// We draw what the pool can see once, as a fisheye picture: straight up is its middle,
// and the trees stand inward from the horizon. Then each point of the water finds which
// part of that it reflects, and which part of the bed shows through it.
//
// Distances are in units of about the funnel's radius; z is up, from the still surface.
#include "hourglass.h"

enum {
    SECTORS = 184, // of the water's mesh
    INNER_RINGS = 28,
    TREE_RINGS = 86, // up to the edge of the reflected trees
    RINGS = 106,
    VIEWS = 3, // sizes of the fisheye picture, each half the last
    LEAVES = 22,
    SPECKS = 260,
    ARM_SETS = 3,
    BREEZES = 3,
};

static const float PI = 3.14159265358979323846f;
static const float VIEW_ANGLE = 1.95f; // from straight up to the fisheye's edge, below the horizon

typedef enum { INK_LINE, INK_GLOW, INK_SOLID, INK_COUNT } Ink;
typedef enum { WATER_STILL, WATER_READY } Water; // whether the pictures have been drawn

typedef struct {
    float x, y, z;
} Vec;

typedef struct {
    SDL_Vertex *vertices;
    int quads, capacity;
} Batch;

typedef struct {
    float radius, angle, heading;
    float size, age;
    int color;
} Floater;

typedef struct {
    SDL_Texture *ink, *bed, *views[VIEWS];
    Batch bottom, under, reflections[VIEWS], over;
    int *indices, indexed;
    Floater leaves[LEAVES], specks[SPECKS];
    Uint64 seed;
    Water water;
} State;

typedef struct {
    float w, h; // half size, pixels
    float unit; // 1 pixel at 1080p
    float focus;
    Vec eye, ahead, up;
    float pull; // how strong the whirlpool is, 0 to 1
    double time;
    float arms[ARM_SETS], wind[BREEZES], rings, glints, sway[2]; // how far round each is
} View;

typedef struct {
    float height, slope_x, slope_y;
    float relief; // how much ripples lean to the light
} Surface;

typedef struct {
    float x, y;       // screen
    float bed_u, bed_v, bed_light;
    float view_u, view_v, shine;
} Point;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static SDL_FColor mix_color(const SDL_FColor a, const SDL_FColor b, const float t) {
    return (SDL_FColor){mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), mix(a.a, b.a, t)};
}

static SDL_FColor scale_color(const SDL_FColor c, const float b) { return (SDL_FColor){c.r * b, c.g * b, c.b * b, c.a}; }

static float dot(const Vec a, const Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

static float pick(State *const s, const float from, const float to) { return mix(from, to, SDL_randf_r(&s->seed)); }

// ---- Painting

static SDL_Vertex *add_quad(Batch *const b) {
    if (b->quads == b->capacity) {
        const int capacity = b->capacity ? b->capacity * 2 : 4096;
        SDL_Vertex *const v = SDL_realloc(b->vertices, capacity * 4 * sizeof *v);
        if (!v) return NULL;
        b->vertices = v;
        b->capacity = capacity;
    }
    return &b->vertices[b->quads++ * 4];
}

static void draw_batch(State *const s, SDL_Renderer *const renderer, SDL_Texture *const texture,
                       const SDL_BlendMode mode, Batch *const b) {
    if (b->capacity > s->indexed) {
        int *const n = SDL_realloc(s->indices, b->capacity * 6 * sizeof *n);
        if (!n) return;
        const int corner[6] = {0, 1, 2, 2, 1, 3};
        for (int i = s->indexed * 6; i < b->capacity * 6; i++) n[i] = i / 6 * 4 + corner[i % 6];
        s->indices = n;
        s->indexed = b->capacity;
    }
    SDL_SetTextureBlendMode(texture, mode);
    if (b->quads) SDL_RenderGeometry(renderer, texture, b->vertices, b->quads * 4, s->indices, b->quads * 6);
    b->quads = 0;
}

static float ink_x(const Ink ink, const int right) { return (ink + (0.5f + 31 * right) / 32) / INK_COUNT; }

static void add_line(Batch *const b, const SDL_FPoint from, const SDL_FPoint to, const float from_width,
                     const float to_width, const SDL_FColor color) {
    const float dx = to.x - from.x, dy = to.y - from.y, length = SDL_sqrtf(dx * dx + dy * dy);
    if (length < 1e-3f) return;
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++) {
        const float half = ((i / 2 ? to_width : from_width) / 2 + 0.6f) * (i % 2 ? 1 : -1);
        const SDL_FPoint p = i / 2 ? to : from;
        q[i] = (SDL_Vertex){{p.x - dy / length * half, p.y + dx / length * half}, color, {ink_x(INK_LINE, i % 2), 0.5f}};
    }
}

static void add_glow(Batch *const b, const float x, const float y, const float rx, const float ry, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{x + (i % 2 ? rx : -rx), y + (i / 2 ? ry : -ry)}, color, {ink_x(INK_GLOW, i % 2), (0.5f + 31 * (i / 2)) / 32}};
}

// A leaf from its stem to its tip. The midrib bends the light, so its halves differ.
static void add_leaf(Batch *const b, const SDL_FPoint *const rib, const SDL_FPoint *const left,
                     const SDL_FPoint *const right, const int count, const float width, const SDL_FColor color) {
    const float solid = ink_x(INK_SOLID, 0) + 0.4f / INK_COUNT;
    for (int side = 0; side < 2; side++) {
        const SDL_FPoint *const edge = side ? right : left;
        const SDL_FColor c = scale_color(color, side ? 0.78f : 1);
        for (int i = 0; i + 1 < count; i++) {
            SDL_Vertex *const q = add_quad(b);
            if (!q) return;
            const SDL_FPoint p[4] = {rib[i], edge[i], rib[i + 1], edge[i + 1]};
            for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){p[k], c, {solid, 0.5f}};
        }
        for (int i = 0; i + 1 < count; i++) add_line(b, edge[i], edge[i + 1], width * 0.4f, width * 0.4f, c);
    }
    for (int i = 0; i + 1 < count; i++) add_line(b, rib[i], rib[i + 1], width, width * 0.6f, scale_color(color, 0.62f));
}

static float leaf_width(const float t) { return 0.27f * SDL_powf(SDL_sinf(PI * SDL_powf(t, 0.75f)), 0.9f) * (1 + 0.05f * SDL_sinf(t * 34)); }

static SDL_FColor leaf_color(const int i) {
    static const SDL_FColor COLORS[] = {
        {0.86f, 0.42f, 0.10f, 1}, {0.93f, 0.66f, 0.16f, 1}, {0.72f, 0.20f, 0.10f, 1}, {0.62f, 0.36f, 0.16f, 1},
        {0.78f, 0.70f, 0.28f, 1}, {0.46f, 0.52f, 0.22f, 1},
    };
    return COLORS[i % (int)SDL_arraysize(COLORS)];
}

// ---- What the pool sees

typedef struct {
    float bearing, size; // the tree's direction, and the picture's width
    SDL_FColor color;
} Tree;

// Where something is in the fisheye: up is the angle above the horizon
static SDL_FPoint in_view(const Tree *const t, const float across, const float up) {
    const float from_top = PI / 2 - up, r = from_top / VIEW_ANGLE * t->size / 2;
    const float a = t->bearing + across / SDL_max(SDL_sinf(from_top), 0.35f);
    return (SDL_FPoint){t->size / 2 + r * SDL_cosf(a), t->size / 2 + r * SDL_sinf(a)};
}

static void grow_branch(State *const s, const Tree *const t, const float x, const float y, const float angle,
                        const float length, const float width, const int depth) {
    enum { BENDS = 3 };
    float px = x, py = y, a = angle;
    const float pixels = t->size / 2 / VIEW_ANGLE; // per radian
    for (int i = 0; i < BENDS; i++) {
        a += pick(s, -0.16f, 0.16f) - 0.05f * a; // lean back toward upright
        const float qx = px + SDL_sinf(a) * length / BENDS, qy = py + SDL_cosf(a) * length / BENDS;
        add_line(&s->over, in_view(t, px, py), in_view(t, qx, qy), width * (1 - 0.14f * i) * pixels,
                 width * (0.86f - 0.14f * i) * pixels, t->color);
        px = qx;
        py = qy;
        if (depth > 1 && i + 1 < BENDS && SDL_randf_r(&s->seed) < 0.55f)
            grow_branch(s, t, px, py, a + (SDL_randf_r(&s->seed) < 0.5f ? -1 : 1) * pick(s, 0.5f, 1.05f), length * pick(s, 0.4f, 0.62f), width * 0.45f, depth - 3);
    }
    if (depth <= 0) return;
    const float spread = pick(s, 0.22f, 0.55f), lean = pick(s, -0.15f, 0.15f);
    grow_branch(s, t, px, py, a - spread + lean, length * pick(s, 0.62f, 0.82f), width * 0.64f, depth - 1);
    grow_branch(s, t, px, py, a + spread + lean, length * pick(s, 0.62f, 0.82f), width * 0.6f, depth - 1);
}

static void grow_conifer(State *const s, const Tree *const t, const float height) {
    const float pixels = t->size / 2 / VIEW_ANGLE;
    add_line(&s->over, in_view(t, 0, -0.06f), in_view(t, 0, height), 0.02f * pixels, 0.002f * pixels, t->color);
    for (float y = 0.05f; y < height; y += 0.011f) {
        const float reach = (height - y) * 0.23f * pick(s, 0.6f, 1.1f);
        for (int side = -1; side <= 1; side += 2)
            add_line(&s->over, in_view(t, 0, y), in_view(t, side * reach, y - reach * 0.35f), 0.012f * pixels, 0.002f * pixels, t->color);
    }
}

static void draw_sky(State *const s, const float size) {
    static const SDL_FColor TOP = {0.50f, 0.60f, 0.74f, 1}, MIDDLE = {0.72f, 0.77f, 0.82f, 1}, LOW = {0.90f, 0.84f, 0.74f, 1};
    static const SDL_FColor SUN = {1, 0.80f, 0.52f, 1}, BANK = {0.05f, 0.045f, 0.03f, 1};
    enum { AROUND = 72, DOWN = 26 };
    const float solid = ink_x(INK_SOLID, 0) + 0.4f / INK_COUNT;
    for (int j = 0; j < DOWN; j++)
        for (int i = 0; i < AROUND; i++) {
            SDL_Vertex *const q = add_quad(&s->over);
            if (!q) return;
            for (int k = 0; k < 4; k++) {
                const float angle = VIEW_ANGLE * (j + k / 2) / DOWN, a = 2 * PI * ((i + k % 2) % AROUND) / AROUND;
                const float r = (j + k / 2) * size / 2 / DOWN * (j + k / 2 == DOWN ? 1.5f : 1);
                const float low = smooth(0.75f, 1.5f, angle), sun = SDL_powf(0.5f + 0.5f * SDL_cosf(a - 0.7f), 5) * smooth(0.8f, 1.5f, angle);
                SDL_FColor c = mix_color(mix_color(TOP, MIDDLE, smooth(0, 0.9f, angle)), LOW, low);
                c = mix_color(mix_color(c, SUN, sun), BANK, smooth(1.55f, 1.64f, angle));
                q[k] = (SDL_Vertex){{size / 2 + r * SDL_cosf(a), size / 2 + r * SDL_sinf(a)}, c, {solid, 0.5f}};
            }
        }
    for (int i = 0; i < 150; i++) { // clouds, in streaks
        const float r = size / 2 * 0.75f * SDL_sqrtf(SDL_randf_r(&s->seed)), a = pick(s, 0, 2 * PI);
        const float x = size / 2 + r * SDL_cosf(a), y = size / 2 + r * SDL_sinf(a), wide = size * pick(s, 0.03f, 0.13f);
        const float white = SDL_randf_r(&s->seed) < 0.7f ? 1 : 0.42f;
        add_glow(&s->over, x, y, wide, wide * pick(s, 0.25f, 0.6f), (SDL_FColor){white, white * 0.98f, white * 0.97f, pick(s, 0.08f, 0.3f)});
    }
}

static void draw_trees(State *const s, const float size) {
    static const SDL_FColor FAR = {0.47f, 0.48f, 0.50f, 1}, NEAR = {0.045f, 0.035f, 0.03f, 1};
    enum { TREES = 78 };
    for (int i = 0; i < TREES; i++) { // the far ones first, pale with mist
        const float near = smooth(0.3f, 1, (float)i / (TREES - 1));
        const Tree t = {.bearing = i * 2.39996f + pick(s, -0.1f, 0.1f), .size = size, .color = mix_color(FAR, NEAR, smooth(0, 0.75f, near))};
        if (i % 6 == 4) grow_conifer(s, &t, mix(0.3f, 0.72f, near) * pick(s, 0.8f, 1.15f));
        else grow_branch(s, &t, 0, -0.07f, pick(s, -0.07f, 0.07f), mix(0.12f, 0.31f, near) * pick(s, 0.85f, 1.15f), mix(0.013f, 0.05f, near), near > 0.4f ? 6 : 5);
    }
}

static void draw_bed(State *const s, const float size) {
    static const SDL_FColor MUD = {0.20f, 0.155f, 0.10f, 1}, MOSS = {0.17f, 0.24f, 0.13f, 1};
    for (int i = 0; i < 260; i++) {
        const float r = size * pick(s, 0.03f, 0.12f);
        add_glow(&s->over, pick(s, 0, size), pick(s, 0, size), r, r * pick(s, 0.6f, 1),
                 (SDL_FColor){i % 3 ? MUD.r * pick(s, 0.4f, 1.6f) : MOSS.r, i % 3 ? MUD.g * pick(s, 0.5f, 1.5f) : MOSS.g, i % 3 ? MUD.b : MOSS.b, 0.5f});
    }
    for (int i = 0; i < 90; i++) { // stones
        const float x = pick(s, 0, size), y = pick(s, 0, size), r = size * 0.013f * SDL_powf(SDL_randf_r(&s->seed), 2) + size * 0.004f, b = pick(s, 0.1f, 0.2f);
        add_glow(&s->over, x + r * 0.25f, y + r * 0.3f, r * 1.7f, r * 1.5f, (SDL_FColor){0.03f, 0.03f, 0.02f, 0.8f});
        const float solid = ink_x(INK_SOLID, 0) + 0.4f / INK_COUNT, squash = pick(s, 0.65f, 0.95f), turn = pick(s, 0, PI);
        for (int k = 0; k < 24; k++) { // a wedge at a time, lit from one side
            const float a[2] = {2 * PI * k / 24, 2 * PI * (k + 1) / 24};
            SDL_Vertex *const q = add_quad(&s->over);
            if (!q) return;
            for (int c = 0; c < 4; c++) {
                const float ex = c / 2 * r * SDL_cosf(a[c % 2]), ey = c / 2 * r * squash * SDL_sinf(a[c % 2]);
                const float dx = ex * SDL_cosf(turn) - ey * SDL_sinf(turn), dy = ex * SDL_sinf(turn) + ey * SDL_cosf(turn);
                const float lit = b * (1.25f - 0.6f * (dx + dy) / r);
                q[c] = (SDL_Vertex){{x + dx, y + dy}, {lit, lit * 0.95f, lit * 0.86f, 1}, {solid, 0.5f}};
            }
        }
    }
    for (int i = 0; i < 620; i++) { // sunken leaves
        enum { STEPS = 9 };
        const float x = pick(s, 0, size), y = pick(s, 0, size), a = pick(s, 0, 2 * PI), length = size * pick(s, 0.015f, 0.036f);
        SDL_FPoint rib[STEPS], left[STEPS], right[STEPS];
        for (int k = 0; k < STEPS; k++) {
            const float t = (float)k / (STEPS - 1), wide = leaf_width(t), c = SDL_cosf(a + 0.5f * t) * length, n = SDL_sinf(a + 0.5f * t) * length;
            rib[k] = (SDL_FPoint){x + c * t, y + n * t};
            left[k] = (SDL_FPoint){rib[k].x - n * wide, rib[k].y + c * wide};
            right[k] = (SDL_FPoint){rib[k].x + n * wide, rib[k].y - c * wide};
        }
        add_glow(&s->over, x + SDL_cosf(a) * length / 2 + 3, y + SDL_sinf(a) * length / 2 + 4, length * 0.8f, length * 0.8f, (SDL_FColor){0.02f, 0.015f, 0.01f, 0.45f});
        add_leaf(&s->over, rib, left, right, STEPS, size / 1400, scale_color(mix_color(leaf_color(SDL_rand_r(&s->seed, 6)), (SDL_FColor){0.4f, 0.3f, 0.2f, 1}, pick(s, 0.2f, 0.8f)), pick(s, 0.3f, 0.75f)));
    }
}

static void draw_pictures(State *const s, SDL_Renderer *const renderer) {
    float w = 0, h = 0;
    SDL_GetTextureSize(s->views[0], &w, &h);
    SDL_SetRenderTarget(renderer, s->views[0]);
    draw_sky(s, w);
    draw_trees(s, w);
    draw_batch(s, renderer, s->ink, SDL_BLENDMODE_BLEND, &s->over);
    for (int i = 1; i < VIEWS; i++) {
        SDL_SetTextureBlendMode(s->views[i - 1], SDL_BLENDMODE_NONE);
        SDL_SetRenderTarget(renderer, s->views[i]);
        SDL_RenderTexture(renderer, s->views[i - 1], NULL, NULL);
    }

    SDL_GetTextureSize(s->bed, &w, &h);
    SDL_SetRenderTarget(renderer, s->bed);
    SDL_SetRenderDrawColorFloat(renderer, 0.13f, 0.11f, 0.07f, 1);
    SDL_RenderClear(renderer);
    draw_bed(s, w);
    draw_batch(s, renderer, s->ink, SDL_BLENDMODE_BLEND, &s->over);
    SDL_SetRenderTarget(renderer, NULL);
    s->water = WATER_READY;
}

// ---- The water

static const struct { float arms, wind, speed, size; } ARMS[ARM_SETS] = {{2, 4.6f, 0.23f, 0.042f}, {3, 8.5f, 0.29f, 0.026f}, {5, 10.5f, 0.35f, 0.014f}};
static const struct { float x, y, speed, size; } WIND[BREEZES] = {{2.1f, 1.3f, 0.19f, 0.010f}, {-1.7f, 2.9f, 0.27f, 0.008f}, {4.3f, -2.2f, 0.36f, 0.005f}};

// The funnel's steepness. It grows without limit toward the middle, nearly.
static float get_steepness(const View *const v, const float radius) {
    return 0.5f * v->pull / (SDL_powf(radius, 1.2f) + 0.05f + 0.3f * (1 - v->pull));
}

static float get_depth(const View *const v, const float radius) {
    float depth = 0, r = SDL_max(radius, 0.02f);
    for (; r < 4; r *= 1.22f) depth += get_steepness(v, r * 1.1f) * r * 0.22f;
    return depth * 0.42f; // shallower than it's steep, or it would hide its own far side
}

static Surface get_surface(const View *const v, const float x, const float y, const float radius, const float depth,
                           const float steepness) {
    Surface s = {.height = -depth};
    const float ox = x / radius, oy = y / radius, angle = SDL_atan2f(y, x), far = SDL_logf(radius + 0.02f);

    // Arms spiral in, and rings spread out.
    float out = steepness, around = 0;
    const float strong = v->pull * smooth(0.05f, 0.45f, radius) / (0.6f + radius * radius * 0.5f);
    for (int i = 0; i < ARM_SETS; i++) {
        const float a = ARMS[i].arms * angle + ARMS[i].wind * far - v->arms[i], c = SDL_cosf(a) * ARMS[i].size * strong;
        out += c * ARMS[i].wind * 0.3f;
        around += c * ARMS[i].arms * 0.3f;
    }
    out += 0.05f * v->pull * SDL_sinf(radius * 13 - v->rings) * smooth(0.5f, 1, radius) * SDL_expf(-radius * 0.9f);
    s.slope_x = out * ox - around * oy;
    s.slope_y = out * oy + around * ox;
    s.relief = (out - steepness) * (0.8f * ox + 0.6f * oy) + around * (0.6f * ox - 0.8f * oy);

    // A breath of wind
    for (int i = 0; i < BREEZES; i++) {
        const float c = SDL_cosf(WIND[i].x * x + WIND[i].y * y - v->wind[i]) * WIND[i].size;
        s.slope_x += WIND[i].x * c;
        s.slope_y += WIND[i].y * c;
    }
    return s;
}

static SDL_FPoint project(const View *const v, const Vec p) {
    const Vec d = {p.x - v->eye.x, p.y - v->eye.y, p.z - v->eye.z};
    const float k = v->focus / SDL_max(dot(d, v->ahead), 0.1f);
    return (SDL_FPoint){v->w + d.x * k, v->h * 0.8f - dot(d, v->up) * k}; // the funnel hangs low
}

// How light the bed is. A whirlpool casts a round shadow with a bright rim, as its
// slopes bend sunlight outward.
static float get_light(const View *const v, const float x, const float y) {
    const float dx = x - 0.28f, dy = y + 0.22f, d = SDL_sqrtf(dx * dx + dy * dy);
    const float rim = (d - 1.12f) / 0.15f, outer = (d - 1.62f) / 0.1f;
    const float shadow = 1 - 0.45f * v->pull * SDL_expf(-d * d * 1.7f) + v->pull * (1.15f * SDL_expf(-rim * rim) + 0.5f * SDL_expf(-outer * outer));
    const float t = v->glints, a = SDL_sinf(3.1f * x + 1.9f * SDL_sinf(1.7f * y + t)), b = SDL_sinf(2.7f * y - 2.1f * SDL_sinf(1.9f * x - t));
    const float net = 1 - SDL_fabsf(a + b) / 2;
    return shadow * (0.6f + 0.8f * net * net * net);
}

static void find_point(const View *const v, const float x, const float y, const Surface w, const float steepness, Point *const p) {
    static const float BED_SIZE = 8; // what the picture of the bed covers

    const Vec at = {x, y, w.height};
    const SDL_FPoint spot = project(v, at);
    p->x = spot.x;
    p->y = spot.y;

    Vec look = {at.x - v->eye.x, at.y - v->eye.y, at.z - v->eye.z};
    const float far = SDL_sqrtf(dot(look, look));
    look = (Vec){look.x / far, look.y / far, look.z / far};
    const float steep = 1 / SDL_sqrtf(1 + w.slope_x * w.slope_x + w.slope_y * w.slope_y);
    const Vec normal = {-w.slope_x * steep, -w.slope_y * steep, steep};
    const float facing = -dot(look, normal);

    // What it reflects
    const Vec r = {look.x + 2 * facing * normal.x, look.y + 2 * facing * normal.y, look.z + 2 * facing * normal.z};
    const float level = SDL_max(SDL_sqrtf(r.x * r.x + r.y * r.y), 1e-5f), angle = SDL_acosf(SDL_clamp(r.z, -1, 1));
    // Trees sway, their tops the most.
    const float tops = smooth(0.35f, 0.8f, angle) * (1 - smooth(1.1f, 1.6f, angle));
    const float sway = 0.010f * tops * SDL_sinf(v->sway[0] + 5 * r.x) + 0.005f * tops * SDL_sinf(v->sway[1] + 11 * r.y);
    const float reach = SDL_min(angle / VIEW_ANGLE, 0.995f) / 2, ux = r.x / level, uy = r.y / level;
    p->view_u = 0.5f + reach * ux - sway * uy;
    p->view_v = 0.5f + reach * uy + sway * ux;
    const float graze = SDL_powf(1 - SDL_clamp(facing, 0, 1), 4);
    const float lost = 1 - smooth(1.1f, 3, steepness); // deep in, only dark water sees dark water
    p->shine = (0.5f + 0.5f * graze) * lost * SDL_clamp(1 + 3.2f * w.relief, 0.4f, 1.9f);

    // What shows through it: light bends toward the normal going in.
    const float into = 0.75f, depth = 1.05f + w.height * 0.4f;
    const float bent = into * facing - SDL_sqrtf(1 - into * into * (1 - facing * facing));
    const Vec d = {into * look.x + bent * normal.x, into * look.y + bent * normal.y, into * look.z + bent * normal.z};
    const float down = depth / SDL_max(-d.z, 0.35f), bx = x + d.x * down, by = y + d.y * down;
    p->bed_u = 0.5f + bx / BED_SIZE;
    p->bed_v = 0.5f + by / BED_SIZE;
    p->bed_light = get_light(v, bx, by) * mix(0.62f, 1.5f, smooth(0.5f, 1.2f, steepness)) * (1 - 0.93f * smooth(1.4f, 4.6f, steepness));
}

static void add_water(State *const s, const View *const v, const SDL_FColor tint) {
    static const float INNER = 0.025f, THROAT = 0.45f, TREES = 2.1f;
    const float outer = 2.5f * SDL_max(1.35f, SDL_max(1.3f * v->w, 1.2f * v->h) / SDL_min(v->w, v->h)) + 0.4f;
    float cosines[SECTORS + 1], sines[SECTORS + 1];
    for (int i = 0; i <= SECTORS; i++) {
        cosines[i] = SDL_cosf(2 * PI * (i % SECTORS) / SECTORS);
        sines[i] = SDL_sinf(2 * PI * (i % SECTORS) / SECTORS);
    }

    float picture = 0, h = 0;
    SDL_GetTextureSize(s->views[0], &picture, &h);
    Point rows[2][SECTORS + 1];
    for (int j = 0; j <= RINGS; j++) {
        const float radius = j == 0             ? 1e-3f
                             : j <= INNER_RINGS ? INNER * SDL_powf(THROAT / INNER, (float)j / INNER_RINGS)
                             : j <= TREE_RINGS  ? mix(THROAT, TREES, (float)(j - INNER_RINGS) / (TREE_RINGS - INNER_RINGS))
                                                : mix(TREES, outer, (float)(j - TREE_RINGS) / (RINGS - TREE_RINGS));
        const float depth = get_depth(v, radius), steepness = get_steepness(v, radius);
        Point *const now = rows[j % 2], *const before = rows[(j + 1) % 2];
        for (int i = 0; i < SECTORS; i++) {
            const float x = radius * cosines[i], y = radius * sines[i];
            find_point(v, x, y, get_surface(v, x, y, radius, depth, steepness), steepness, &now[i]);
        }
        now[SECTORS] = now[0];
        for (int i = 0; j > 0 && i < SECTORS; i++) {
            const Point *const p[4] = {&before[i], &before[i + 1], &now[i], &now[i + 1]};
            if (SDL_max(SDL_max(p[0]->x, p[1]->x), SDL_max(p[2]->x, p[3]->x)) < 0 || SDL_min(SDL_min(p[0]->x, p[1]->x), SDL_min(p[2]->x, p[3]->x)) > 2 * v->w ||
                SDL_max(SDL_max(p[0]->y, p[1]->y), SDL_max(p[2]->y, p[3]->y)) < 0 || SDL_min(SDL_min(p[0]->y, p[1]->y), SDL_min(p[2]->y, p[3]->y)) > 2 * v->h)
                continue;
            SDL_Vertex *const q = add_quad(&s->bottom);
            if (!q) return;
            for (int k = 0; k < 4; k++) {
                const float b = p[k]->bed_light;
                q[k] = (SDL_Vertex){{p[k]->x, p[k]->y}, {tint.r * b, tint.g * b, tint.b * b, 1}, {p[k]->bed_u, p[k]->bed_v}};
            }

            // Where the trees are squeezed, use a smaller picture, or they'd sparkle.
            const float across = (SDL_fabsf(p[3]->view_u - p[2]->view_u) + SDL_fabsf(p[3]->view_v - p[2]->view_v)) /
                                 SDL_max(SDL_fabsf(p[3]->x - p[2]->x) + SDL_fabsf(p[3]->y - p[2]->y), 0.2f);
            const float along = (SDL_fabsf(p[2]->view_u - p[0]->view_u) + SDL_fabsf(p[2]->view_v - p[0]->view_v)) /
                                SDL_max(SDL_fabsf(p[2]->x - p[0]->x) + SDL_fabsf(p[2]->y - p[0]->y), 0.2f);
            const float texels = SDL_max(across, along) * picture;
            SDL_Vertex *const r = add_quad(&s->reflections[texels > 3.4f ? 2 : texels > 1.6f ? 1 : 0]);
            if (!r) return;
            for (int k = 0; k < 4; k++) {
                const float b = p[k]->shine;
                r[k] = (SDL_Vertex){{p[k]->x, p[k]->y}, {tint.r * b, tint.g * b, tint.b * b, 1}, {p[k]->view_u, p[k]->view_v}};
            }
        }
    }
}

// The whirlpool's tail, a twist of air going down
static void add_tail(State *const s, const View *const v) {
    enum { STEPS = 70 };
    if (v->pull < 0.05f) return;
    const float top = get_depth(v, 0.03f), length = 2.3f * smooth(0.1f, 1, v->pull);
    for (int strand = 0; strand < 5; strand++) { // the fifth is the core
        SDL_FPoint last = {0, 0};
        for (int i = 0; i <= STEPS; i++) {
            const float t = (float)i / STEPS, turn = t * 27 - cycle(v->time * 1.1) + strand * PI / 2;
            const float wide = strand == 4 ? 0 : 0.06f * (1 - t) * (1 - 0.3f * t) + 0.004f, sway = t * t * 0.16f;
            const Vec p = {wide * SDL_cosf(turn) + sway * SDL_sinf(cycle(v->time * 0.09) + 3 * t),
                           wide * SDL_sinf(turn) + sway * SDL_cosf(cycle(v->time * 0.07) + 2 * t), -top - t * length};
            const SDL_FPoint q = project(v, p);
            const float near = 0.5f + 0.5f * SDL_sinf(turn), alpha = v->pull * SDL_sqrtf(1 - t) * (0.3f + 0.7f * near) * smooth(0, 0.06f, t);
            const float thick = (strand == 4 ? 46 * (1 - t) + 3 : 2.4f - 1.4f * t) * v->unit, strong = strand == 4 ? 0.13f * v->pull * (1 - t) * smooth(0, 0.06f, t) : 0.75f * alpha;
            if (i) add_line(&s->under, last, q, thick, thick, (SDL_FColor){0.62f, 0.83f, 0.95f, strong});
            last = q;
        }
    }
}

// ---- What floats

static void launch(State *const s, Floater *const f, const float from, const float to) {
    *f = (Floater){.radius = pick(s, from, to), .angle = pick(s, 0, 2 * PI), .heading = pick(s, 0, 2 * PI), .size = pick(s, 0.7f, 1.3f), .color = SDL_rand_r(&s->seed, 6)};
}

static void drift(State *const s, const View *const v, Floater *const f, const float dt, const float edge) {
    const float spin = v->pull * 0.85f / SDL_powf(f->radius * f->radius + 0.05f, 0.68f) + 0.012f;
    f->angle -= spin * dt; // clockwise, like the arms
    f->heading -= (spin * 0.75f + 0.05f * SDL_sinf(f->size * 40 + f->age * 0.3f)) * dt;
    f->radius -= v->pull * 0.048f / SDL_powf(f->radius + 0.1f, 0.75f) * dt * (0.7f + 0.3f * f->size);
    f->age += dt;
    if (f->radius < 0.09f) launch(s, f, edge * 0.75f, edge);
}

static void add_floating_leaf(State *const s, const View *const v, const Floater *const f) {
    enum { STEPS = 13 };
    const float x = f->radius * SDL_cosf(f->angle), y = f->radius * SDL_sinf(f->angle);
    const float depth = get_depth(v, f->radius), steepness = get_steepness(v, f->radius);
    const Surface w = get_surface(v, x, y, f->radius, depth, steepness);
    const float sinking = smooth(0.09f, 0.4f, f->radius), length = 0.19f * f->size * mix(0.35f, 1, sinking);
    const float c = SDL_cosf(f->heading), n = SDL_sinf(f->heading), shown = smooth(0, 3, f->age) * smooth(0.09f, 0.2f, f->radius);

    SDL_FPoint rib[STEPS], left[STEPS], right[STEPS];
    for (int i = 0; i < STEPS; i++) {
        const float t = (float)i / (STEPS - 1), along = (t - 0.5f) * length, wide = leaf_width(t) * length, curl = (t - 0.5f) * (t - 0.5f) * 0.16f * length;
        for (int k = 0; k < 3; k++) {
            const float side = (k - 1) * wide, dx = along * c - side * n, dy = along * n + side * c;
            const float lift = (w.slope_x * dx + w.slope_y * dy) * 0.6f + curl + SDL_fabsf(side) * 0.25f;
            const SDL_FPoint p = project(v, (Vec){x + dx, y + dy, w.height + 0.01f + lift});
            *(k == 0 ? &left[i] : k == 1 ? &rib[i] : &right[i]) = p;
        }
    }
    const SDL_FPoint shadow = project(v, (Vec){x + 0.16f, y - 0.14f, w.height - 0.5f});
    const float spread = length * 0.62f * v->focus / 5.4f;
    add_glow(&s->under, shadow.x, shadow.y, spread, spread * 0.9f, (SDL_FColor){0.01f, 0.01f, 0.01f, 0.65f * shown});
    // The water dimples round it.
    const SDL_FPoint middle = rib[STEPS / 2];
    add_glow(&s->over, middle.x, middle.y, spread * 1.15f, spread, (SDL_FColor){0.04f, 0.05f, 0.06f, 0.35f * shown});
    const float facing = 0.8f + 0.25f * (w.slope_x * 0.6f + w.slope_y * 0.5f) / (1 + steepness);
    SDL_FColor color = scale_color(leaf_color(f->color), facing * mix(0.45f, 1, sinking));
    color.a = shown;
    add_leaf(&s->over, rib, left, right, STEPS, 1.6f * v->unit, color);
}

static void add_speck(State *const s, const View *const v, const Floater *const f) {
    const float spin = v->pull * 0.85f / SDL_powf(f->radius * f->radius + 0.05f, 0.68f);
    const float depth = get_depth(v, f->radius), behind = f->angle + SDL_min(spin * 0.018f, 0.3f) + 0.0015f / f->radius;
    const SDL_FPoint a = project(v, (Vec){f->radius * SDL_cosf(f->angle), f->radius * SDL_sinf(f->angle), -depth});
    const SDL_FPoint b = project(v, (Vec){f->radius * SDL_cosf(behind), f->radius * SDL_sinf(behind), -depth});
    const float size = (0.6f + 0.7f * f->size) * v->unit, alpha = 0.36f * smooth(0, 4, f->age) * smooth(0.09f, 0.25f, f->radius);
    add_line(&s->over, b, a, size * 0.4f, size, (SDL_FColor){0.95f, 0.93f, 0.82f, alpha});
}

// ---- Saver

static View get_view(const Frame *const f) {
    static const double CALM = 11, OPENING = 17, OPEN = 40, CLOSING = 16;
    const double t = SDL_fmod(f->time, CALM + OPENING + OPEN + CLOSING);
    const float opened = (float)SDL_clamp((t - CALM * 0.5) / OPENING, 0, 1), closed = (float)SDL_clamp((t - CALM * 0.5 - OPENING - OPEN) / CLOSING, 0, 1);
    const float far = 5.39f, lean = 0.38f; // we look down, a little aslant
    const float breath = 1 + 0.05f * SDL_sinf(cycle(f->time / 13));
    View v = {
        .w = f->w / 2.0f, .h = f->h / 2.0f, .unit = SDL_min(f->w, f->h) / 1080.0f,
        .focus = SDL_min(f->w, f->h) * 0.375f * far,
        .eye = {0, -far * SDL_sinf(lean), far * SDL_cosf(lean)},
        .ahead = {0, SDL_sinf(lean), -SDL_cosf(lean)},
        .up = {0, SDL_cosf(lean), SDL_sinf(lean)},
        .pull = smooth(0, 1, opened) * (1 - smooth(0, 1, closed)) * breath,
        .time = f->time,
        .rings = cycle(f->time * 0.55), .glints = cycle(f->time * 0.11), .sway = {cycle(f->time * 0.17), cycle(f->time * 0.43)},
    };
    for (int i = 0; i < ARM_SETS; i++) v.arms[i] = -cycle(f->time * ARMS[i].speed * ARMS[i].arms); // clockwise
    for (int i = 0; i < BREEZES; i++) v.wind[i] = cycle(f->time * WIND[i].speed);
    return v;
}

// Pale day, gold evening, blue dusk, and back
static SDL_FColor get_tint(const double time) {
    static const SDL_FColor TINTS[] = {{1, 1, 1, 1}, {1, 0.86f, 0.66f, 1}, {0.60f, 0.66f, 0.90f, 1}};
    static const double SECONDS = 84 * 3;
    const float t = (float)SDL_fmod(time / SECONDS, 1) * 3;
    return mix_color(TINTS[(int)t % 3], TINTS[((int)t + 1) % 3], smooth(0.45f, 1, t - (int)t));
}

static void draw(void *const state, const Frame *const f) {
    State *const s = state;
    if (s->water == WATER_STILL) draw_pictures(s, f->renderer);
    const View v = get_view(f);
    const SDL_FColor tint = get_tint(f->time);
    const float edge = 1.7f * SDL_max(1.35f, SDL_max(v.w, v.h) / SDL_min(v.w, v.h)) + 0.3f, dt = SDL_min((float)f->dt, 0.1f);

    add_water(s, &v, tint);
    for (int i = 0; i < SPECKS; i++) {
        drift(s, &v, &s->specks[i], dt, edge);
        add_speck(s, &v, &s->specks[i]);
    }
    for (int i = 0; i < LEAVES; i++) {
        drift(s, &v, &s->leaves[i], dt, edge);
        add_floating_leaf(s, &v, &s->leaves[i]);
    }
    add_tail(s, &v);

    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_CLAMP, SDL_TEXTURE_ADDRESS_CLAMP);
    draw_batch(s, f->renderer, s->bed, SDL_BLENDMODE_NONE, &s->bottom);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->under);
    // Reflections add to what's under them, so the bed shows best through dark trees.
    for (int i = 0; i < VIEWS; i++) draw_batch(s, f->renderer, s->views[i], SDL_BLENDMODE_ADD, &s->reflections[i]);
    SDL_SetTextureColorModFloat(s->ink, tint.r, tint.g, tint.b);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->over);
    SDL_SetTextureColorModFloat(s->ink, 1, 1, 1);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->bed) SDL_DestroyTexture(s->bed);
    for (int i = 0; i < VIEWS; i++) {
        if (s->views[i]) SDL_DestroyTexture(s->views[i]);
        SDL_free(s->reflections[i].vertices);
    }
    SDL_free(s->bottom.vertices);
    SDL_free(s->under.vertices);
    SDL_free(s->over.vertices);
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
                [INK_GLOW] = SDL_expf(-r2 * 3.5f) * SDL_clamp((1 - SDL_sqrtf(r2)) * 3, 0, 1),
                [INK_SOLID] = 1,
            };
            SDL_WriteSurfacePixelFloat(image, x, y, 1, 1, 1, alpha[x / SIZE]);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static Result init(void **const state, const Frame *const f) {
    enum { PICTURE = 2048 };
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    // Nearby seeds start out alike, so scramble: monitors start moments apart.
    s->seed = (SDL_GetPerformanceCounter() ^ (Uint64)(uintptr_t)s) * 0x9E3779B97F4A7C15u;

    s->ink = make_ink(f->renderer);
    s->bed = SDL_CreateTexture(f->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, PICTURE, PICTURE);
    Result result = s->ink && s->bed ? RESULT_OK : RESULT_FAILED;
    for (int i = 0; i < VIEWS; i++) {
        s->views[i] = SDL_CreateTexture(f->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, PICTURE >> i, PICTURE >> i);
        if (!s->views[i]) result = RESULT_FAILED;
    }
    if (result != RESULT_OK) {
        quit(s);
        return result;
    }
    for (int i = 0; i < LEAVES; i++) launch(s, &s->leaves[i], 0.5f, 2.6f);
    for (int i = 0; i < SPECKS; i++) launch(s, &s->specks[i], 0.3f, 2.8f);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "whirlpool",
        .description = "A whirlpool opens in a forest pool, and the trees pour in",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
