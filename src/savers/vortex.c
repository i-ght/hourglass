// A vortex that feeds itself, after vortex.webp: "Centrifugal and centripetal motion".
//
// The figure shows two horns. In one, flow spirals inward, speeding up and cooling, into
// a narrow tube. In the other it leaves a tube and spirals outward, slowing, heating and
// growing noisy. Here they share the tube, and what leaves one curls back round to the
// other. We circle it, then fall through.
//
// The flow runs along x, through circles that all ring the same hoop: the small ones
// hug it, and the large ones pass near the axis and then swing far out. That's toroidal
// coordinates. A particle on a circle moves faster, and spins faster, nearer the axis.
#include "hourglass.h"

enum {
    SHELLS = 96,     // circles of different sizes
    SAMPLES = 512,   // of each, evenly spaced in time
    PARTICLES = 2300,
    TRAIL = 18,      // points
};

static const float PI = 3.14159265358979323846f;

typedef enum { INK_LINE, INK_GLOW, INK_COUNT } Ink;

typedef struct {
    float x, radius; // along the axis and from it
    float spin;      // so far, in radians
    float way;       // round: 0 and 1 are outermost, 0.5 is the middle of the tube
} Sample;

typedef struct {
    Sample samples[SAMPLES + 1];
    float seconds; // to go round
} Shell;

typedef struct {
    int shell;
    float phase, angle;
    float seed, size;
} Particle;

typedef struct {
    SDL_Texture *ink;
    Shell shells[SHELLS];
    Particle particles[PARTICLES];
    SDL_Vertex *vertices;
    int *indices;
    int vertex_count, index_count, vertex_capacity, index_capacity;
} State;

typedef struct {
    float x, y, z;
} Vec;

typedef struct {
    float w, h, unit; // half size in pixels; unit = 1 pixel at 1080p
    Vec eye, right, up, ahead;
    float focus;
} View;

typedef struct {
    float x, y, depth; // depth is 0 if it's behind us
} Spot;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * t * (t * (t * 6 - 15) + 10);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static float dot(const Vec a, const Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static Vec cross(const Vec a, const Vec b) {
    return (Vec){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

static Vec add(const Vec a, const Vec b, const float scale) {
    return (Vec){a.x + b.x * scale, a.y + b.y * scale, a.z + b.z * scale};
}

static Vec normalize(const Vec v) { return add((Vec){0, 0, 0}, v, 1 / SDL_max(SDL_sqrtf(dot(v, v)), 1e-6f)); }

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

// ---- The flow

static void make_shell(Shell *const shell, const float size) {
    enum { STEPS = 4096 };
    static const float HOOP = 2.3f;     // radius
    static const float STRETCH = 2.1f; // of the tube
    static const float REACH = 3;       // beyond which distances are drawn in
    static const float SPEED = 0.15f, SPIN = 1.9f;

    // First find how long each step round takes, then space samples evenly in time.
    const float wide = (SDL_expf(size) + SDL_expf(-size)) / 2, tall = (SDL_expf(size) - SDL_expf(-size)) / 2;
    float total = 0;
    for (int pass = 0; pass < 2; pass++) {
        float time = 0, spin = 0;
        int next = 0;
        for (int i = 0; i <= STEPS; i++) {
            const float way = (float)i / STEPS, a = 2 * PI * (1 - way), d = wide - SDL_cosf(a);
            const float x = HOOP * SDL_sinf(a) / d * STRETCH, radius = HOOP * tall / d;
            if (pass) {
                const float far = SDL_sqrtf(x * x + radius * radius), t = far / REACH;
                const float nearer = far > 1e-4f ? REACH * SDL_logf(t + SDL_sqrtf(t * t + 1)) / far : 1;
                for (; next <= SAMPLES && time >= total * next / SAMPLES * 0.99999f; next++)
                    shell->samples[next] = (Sample){x * nearer, radius * nearer, spin, way};
            }
            if (i == STEPS) break;
            const float step = 1 / (SPEED * SDL_powf(d + 0.16f, 1.25f)) / STEPS;
            time += step;
            spin += step * SPIN / SDL_powf(radius * radius + 0.06f, 0.62f);
        }
        total = time;
        if (pass)
            for (; next <= SAMPLES; next++) shell->samples[next] = (Sample){shell->samples[0].x, shell->samples[0].radius, spin, 1};
    }
    shell->seconds = total;
}

// Where a particle is at a time, and how far round
static Vec locate(const State *const s, const Particle *const p, const double time, float *const way) {
    const Shell *const shell = &s->shells[p->shell];
    const double turns = time / shell->seconds + p->phase, laps = SDL_floor(turns);
    const float at = (float)(turns - laps) * SAMPLES;
    const int i = SDL_min((int)at, SAMPLES - 1);
    const Sample a = shell->samples[i], b = shell->samples[i + 1];
    const float t = at - i, x = mix(a.x, b.x, t), radius = mix(a.radius, b.radius, t);
    const double before = SDL_fmod(laps * shell->samples[SAMPLES].spin, 2 * PI);
    const float angle = p->angle + (float)before + mix(a.spin, b.spin, t);
    *way = mix(a.way, b.way, t);

    // What's leaving grows turbulent, and settles again far out.
    const float noise = 0.26f * smooth(0.53f, 0.72f, *way) * (1 - smooth(0.8f, 0.99f, *way)) * SDL_min(radius, 2);
    const float n = (float)SDL_fmod(time * 1.7, 2 * PI * 100) + p->seed;
    const float dx = noise * SDL_sinf(1.9f * n + 3 * angle), dr = noise * SDL_sinf(2.7f * n + p->seed * 1.7f);
    const float da = noise * 0.5f * SDL_sinf(2.3f * n + p->seed * 0.6f);
    return (Vec){x + dx, (radius + dr) * SDL_cosf(angle + da), (radius + dr) * SDL_sinf(angle + da)};
}

// Cool on the way in, white in the tube, hot on the way out, then embers
static SDL_FColor get_color(const float way) {
    static const struct { float at; SDL_FColor color; } STOPS[] = {
        {0.00f, {0.10f, 0.10f, 0.30f, 1}}, {0.22f, {0.06f, 0.28f, 0.75f, 1}}, {0.40f, {0.10f, 0.66f, 1.00f, 1}},
        {0.49f, {0.75f, 0.95f, 1.00f, 1}}, {0.53f, {1.00f, 0.92f, 0.72f, 1}}, {0.62f, {1.00f, 0.56f, 0.16f, 1}},
        {0.78f, {0.85f, 0.18f, 0.10f, 1}}, {1.00f, {0.10f, 0.10f, 0.30f, 1}},
    };
    int i = 0;
    while (i < (int)SDL_arraysize(STOPS) - 2 && way > STOPS[i + 1].at) i++;
    const float t = SDL_clamp((way - STOPS[i].at) / (STOPS[i + 1].at - STOPS[i].at), 0, 1);
    const SDL_FColor a = STOPS[i].color, b = STOPS[i + 1].color;
    return (SDL_FColor){mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), 1};
}

// ---- Camera

static View get_view(const Frame *const f) {
    // Circle from the side to the mouth, fall through while turning to look back, and
    // circle on.
    static const float CIRCLE = 18, DIVE = 22;
    static const float DISTANCE = 6.6f;
    const float t = (float)SDL_fmod(f->time, CIRCLE * 2 + DIVE);
    const float circled = smooth(0, CIRCLE, t - 1), dived = smooth(0, DIVE, t - CIRCLE);
    const float turned = smooth(0.5f, 0.86f, dived), returned = smooth(0, CIRCLE, t - CIRCLE - DIVE);

    // Our angle about the vertical, then the way we look
    const float at = PI / 2 * (t < CIRCLE + DIVE ? 1 + circled : returned);
    const float look = at + PI + (t < CIRCLE + DIVE ? PI * turned : 0);
    Vec eye = {DISTANCE * SDL_cosf(at) + (t < CIRCLE + DIVE ? 2 * DISTANCE * dived : 0), 0, DISTANCE * SDL_sinf(at)};
    Vec ahead = {SDL_cosf(look), 0, SDL_sinf(look)};
    // Rise a little while circling, and look down at the middle.
    const float rise = SDL_sinf(PI * (t < CIRCLE ? circled : returned));
    eye.y = 1.9f * rise * rise;
    ahead.y = -eye.y / DISTANCE;

    const float roll = 2 * PI * smooth(0.05f, 0.6f, dived);
    View v = {
        .w = f->w / 2.0f, .h = f->h / 2.0f, .unit = SDL_min(f->w, f->h) / 1080.0f,
        .eye = eye, .ahead = normalize(ahead),
        .focus = SDL_min(f->w, f->h) / 2.0f * 1.45f,
    };
    const Vec level = normalize(cross(v.ahead, (Vec){0, 1, 0})), over = cross(level, v.ahead);
    v.right = add(add((Vec){0, 0, 0}, level, SDL_cosf(roll)), over, SDL_sinf(roll));
    v.up = cross(v.right, v.ahead);
    return v;
}

static Spot project(const View *const v, const Vec p) {
    const Vec d = add(p, v->eye, -1);
    const float depth = dot(d, v->ahead);
    if (depth < 0.12f) return (Spot){0, 0, 0};
    return (Spot){v->w + dot(d, v->right) * v->focus / depth, v->h - dot(d, v->up) * v->focus / depth, depth};
}

// ---- Painting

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

static float ink_x(const Ink ink, const int right) { return (ink + (0.5f + 31 * right) / 32) / INK_COUNT; }

static void join(State *const s, const int a, const int b) {
    const int quad[6] = {a, a + 1, b, b, a + 1, b + 1};
    for (int i = 0; i < 6; i++) s->indices[s->index_count++] = quad[i];
}

static void add_glow(State *const s, const float x, const float y, const float radius, const SDL_FColor color) {
    if (reserve(s, 4, 6) != RESULT_OK) return;
    const int base = s->vertex_count;
    for (int i = 0; i < 4; i++)
        s->vertices[s->vertex_count++] = (SDL_Vertex){
            {x + (i % 2 ? radius : -radius), y + (i / 2 ? radius : -radius)}, color,
            {ink_x(INK_GLOW, i % 2), (0.5f + 31 * (i / 2)) / 32}};
    join(s, base, base + 2);
}

// Dimmer with distance, and when so close that it would fill the view
static float get_presence(const float depth) { return smooth(0.1f, 0.9f, depth) / (1 + depth * depth / 90); }

static void add_particle(State *const s, const View *const v, const Particle *const p, const double time) {
    static const double GAP_SECONDS = 0.03;
    if (reserve(s, TRAIL * 2, TRAIL * 6) != RESULT_OK) return;

    Spot spots[TRAIL];
    float ways[TRAIL];
    int count = 0;
    for (; count < TRAIL; count++) {
        spots[count] = project(v, locate(s, p, time - count * GAP_SECONDS, &ways[count]));
        if (spots[count].depth <= 0) break;
    }
    if (count < 2) return;

    for (int i = 0; i < count; i++) {
        const Spot a = spots[SDL_max(i - 1, 0)], b = spots[SDL_min(i + 1, count - 1)], at = spots[i];
        const float dx = b.x - a.x, dy = b.y - a.y, length = SDL_max(SDL_sqrtf(dx * dx + dy * dy), 1e-3f);
        const float point = i == 0 ? 0.15f : i == 1 ? 0.8f : 1; // the head
        const float width = SDL_min(0.026f * p->size * v->focus / at.depth, 12 * v->unit) * point;
        const float half = SDL_max(width, 1.2f * v->unit) / 2 + 0.6f, tail = 1 - (float)i / (TRAIL - 1);
        const float thin = SDL_min(width / point / (1.2f * v->unit), 1); // too thin to draw: draw it fainter
        const float b1 = tail * tail * thin * get_presence(at.depth);
        const SDL_FColor c = get_color(ways[i]), color = {c.r * b1, c.g * b1, c.b * b1, 1};
        for (int k = 0; k < 2; k++) {
            const float side = k ? half : -half;
            s->vertices[s->vertex_count++] = (SDL_Vertex){
                {at.x - dy / length * side, at.y + dx / length * side}, color, {ink_x(INK_LINE, k), 0.5f}};
        }
        if (i > 0) join(s, s->vertex_count - 4, s->vertex_count - 2);
    }

    const Spot head = spots[0];
    const float radius = SDL_clamp(0.1f * p->size * v->focus / head.depth, 2 * v->unit, 46 * v->unit);
    if (head.x < -radius || head.y < -radius || head.x > 2 * v->w + radius || head.y > 2 * v->h + radius) return;
    const float b2 = 0.75f * get_presence(head.depth);
    const SDL_FColor c = get_color(ways[0]);
    add_glow(s, head.x, head.y, radius, (SDL_FColor){c.r * b2, c.g * b2, c.b * b2, 1});
}

// The tube shines, and lights the mouths of both horns.
static void add_core(State *const s, const View *const v, const double time) {
    enum { BEADS = 41 };
    const float breath = 1 + 0.12f * SDL_sinf(cycle(time / 5.3));
    for (int i = 0; i < BEADS; i++) {
        const float x = mix(-2.6f, 2.6f, (float)i / (BEADS - 1)), near = SDL_expf(-x * x * 0.55f);
        const Spot p = project(v, (Vec){x, 0, 0});
        if (p.depth <= 0) continue;
        const float b = 0.075f * near * breath * get_presence(p.depth) * smooth(0.3f, 4, p.depth);
        const SDL_FColor c = get_color(0.5f + 0.05f * x);
        add_glow(s, p.x, p.y, 1.1f * v->focus / p.depth, (SDL_FColor){c.r * b, c.g * b, c.b * b, 1});
    }
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    static const SDL_FColor NIGHT = {0.012f, 0.014f, 0.03f, 1};
    State *const s = state;
    const View v = get_view(f);

    SDL_SetRenderDrawColorFloat(f->renderer, NIGHT.r, NIGHT.g, NIGHT.b, 1);
    SDL_RenderClear(f->renderer);
    s->vertex_count = s->index_count = 0;
    add_core(s, &v, f->time);
    for (int i = 0; i < PARTICLES; i++) add_particle(s, &v, &s->particles[i], f->time);
    if (s->index_count)
        SDL_RenderGeometry(f->renderer, s->ink, s->vertices, s->vertex_count, s->indices, s->index_count);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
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
            const float b = x < SIZE ? SDL_clamp((1 - SDL_fabsf(u)) * 1.8f, 0, 1)
                                     : SDL_expf(-r2 * 5) * SDL_clamp((1 - SDL_sqrtf(r2)) * 3, 0, 1);
            SDL_WriteSurfacePixelFloat(image, x, y, b, b, b, 1);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_ADD);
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
    for (int i = 0; i < SHELLS; i++) make_shell(&s->shells[i], 0.13f + 1.5f * SDL_powf((i + 0.5f) / SHELLS, 1.6f));

    // Nearby seeds start out alike, so scramble: monitors start moments apart.
    Uint64 seed = (SDL_GetPerformanceCounter() ^ (Uint64)(uintptr_t)s) * 0x9E3779B97F4A7C15u;
    for (int i = 0; i < PARTICLES; i++)
        s->particles[i] = (Particle){
            .shell = SDL_rand_r(&seed, SHELLS),
            .phase = SDL_randf_r(&seed),
            .angle = SDL_randf_r(&seed) * 2 * PI,
            .seed = SDL_randf_r(&seed) * 100,
            .size = 0.6f + 1.1f * SDL_powf(SDL_randf_r(&seed), 3),
        };
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "vortex",
        .description = "Cool and quiet in, hot and noisy out, and round again",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
