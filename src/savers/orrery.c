// Planets on crossed ellipses and on circles drift round a sun, surge ahead one
// orbit after another, and line up again. The orbits and timing were measured from
// system.gif: distances are in its pixels, and times in its frames.
//
// To spare OLED screens nothing stays put: the figure turns, resizes to fit the
// screen as it does, and drifts from side to side.
#include "hourglass.h"

enum {
    SECTORS = 32, // of a planet
    RAYS = 96,    // of the sun's glow
};

static const float PI = 3.14159265358979323846f;
static const float LOOP = 240;
static const float SURGE = 80; // an outer planet's; an inner one's takes twice as long
static const float DELAY = 8;  // between one orbit's surge and the next one out
static const float SUN_RADIUS = 7;

typedef enum { RINGS_NONE, RINGS_WIDE } PlanetRings;
typedef enum { HALF_BACK, HALF_FRONT } RingHalf;

typedef struct {
    SDL_FColor a, b; // mixed in bands and blotches
    float bands, blotches;
    PlanetRings rings;
} Kind;

typedef struct {
    float a, b;         // half-axes
    float cos_t, sin_t; // tilt
} Orbit;

typedef struct {
    SDL_Vertex *vertices;
    int *indices;
    int vertex_count, index_count, vertex_capacity, index_capacity;
} State;

typedef struct {
    float x, y, scale; // the sun's place on screen, and pixels per unit
    float turn;
} View;

// ---- Meshes

// Makes room; returns the number of the first new vertex, or -1 if out of memory.
static int reserve(State *const s, const int vertices, const int indices) {
    if (s->vertex_count + vertices > s->vertex_capacity) {
        const int capacity = (s->vertex_count + vertices) * 2;
        SDL_Vertex *const v = SDL_realloc(s->vertices, capacity * sizeof *v);
        if (!v) return -1;
        s->vertices = v;
        s->vertex_capacity = capacity;
    }
    if (s->index_count + indices > s->index_capacity) {
        const int capacity = (s->index_count + indices) * 2;
        int *const n = SDL_realloc(s->indices, capacity * sizeof *n);
        if (!n) return -1;
        s->indices = n;
        s->index_capacity = capacity;
    }
    return s->vertex_count;
}

static void add_vertex(State *const s, const float x, const float y, const SDL_FColor color) {
    s->vertices[s->vertex_count++] = (SDL_Vertex){.position = {x, y}, .color = color};
}

// Joins a grid of vertices, added row by row from base, into quads.
static void join(State *const s, const int base, const int rows, const int columns) {
    for (int r = 0; r + 1 < rows; r++)
        for (int c = 0; c + 1 < columns; c++) {
            const int i = base + r * columns + c;
            const int quad[6] = {i, i + 1, i + columns, i + columns, i + 1, i + columns + 1};
            for (int q = 0; q < 6; q++) s->indices[s->index_count++] = quad[q];
        }
}

static void flush(State *const s, SDL_Renderer *const renderer, const SDL_BlendMode mode) {
    SDL_SetRenderDrawBlendMode(renderer, mode);
    if (s->index_count)
        SDL_RenderGeometry(renderer, NULL, s->vertices, s->vertex_count, s->indices, s->index_count);
    s->vertex_count = s->index_count = 0;
}

// ---- Orbits

static Orbit outer_orbit(const View *const view, const int i, const int side) {
    const float tilt = side * PI / 4 + view->turn;
    return (Orbit){85 + 25 * i, 65 + 5 * i, SDL_cosf(tilt), SDL_sinf(tilt)};
}

static Orbit inner_orbit(const View *const view, const int i) {
    const float radius = 9.5f + 4.5f * i;
    return (Orbit){radius, radius, SDL_cosf(view->turn), SDL_sinf(view->turn)};
}

// From the sun
static SDL_FPoint at(const Orbit *const o, const float angle) {
    const float x = o->a * SDL_cosf(angle), y = o->b * SDL_sinf(angle);
    return (SDL_FPoint){x * o->cos_t - y * o->sin_t, x * o->sin_t + y * o->cos_t};
}

// Sunlight at a distance: gentler than the real inverse square
static float sunlight(const float distance) { return 1.15f / (1 + distance / 600); }

static void add_orbit(State *const s, const View *const view, const Orbit *const o) {
    enum { SIDES = 192 };
    static const SDL_FColor LINE = {0.95f, 0.82f, 0.6f, 1};

    const int base = reserve(s, (SIDES + 1) * 4, SIDES * 18);
    if (base < 0) return;
    const float half = SDL_max(0.6f * view->scale, 1) / 2;
    const float offsets[4] = {-half - 0.5f, -half + 0.5f, half - 0.5f, half + 0.5f};

    for (int i = 0; i <= SIDES; i++) {
        const float t = 2 * PI * (i % SIDES) / SIDES, c = SDL_cosf(t), n = SDL_sinf(t);
        const float nx = o->b * c, ny = o->a * n, length = SDL_sqrtf(nx * nx + ny * ny);
        const float px = o->a * c, py = o->b * n, distance = SDL_sqrtf(px * px + py * py);
        const float alpha = 0.22f + 0.3f / (1 + distance * distance / 12000);
        for (int k = 0; k < 4; k++) {
            const float x = px * view->scale + offsets[k] * nx / length;
            const float y = py * view->scale + offsets[k] * ny / length;
            const SDL_FColor color = {LINE.r, LINE.g, LINE.b, k == 0 || k == 3 ? 0 : alpha};
            add_vertex(s, view->x + x * o->cos_t - y * o->sin_t, view->y + x * o->sin_t + y * o->cos_t,
                       color);
        }
    }
    join(s, base, SIDES + 1, 4);
}

// ---- Motion

// 0 to 1, slow at both ends
static float ease(const float x) {
    const float t = SDL_clamp(x, 0, 1), u = 1 - t;
    return t < 0.5f ? 4 * t * t * t : 1 - 4 * u * u * u;
}

// Half a turn of steady drift, and two surges of a quarter turn
static float outer_angle(const int i, const float time) {
    const float t = time - DELAY * i;
    return PI * time / LOOP + PI / 2 * (ease(t / SURGE) + ease(t / SURGE - 1));
}

// A full turn of drift, and one surge of a full turn. Every other one starts opposite.
static float inner_angle(const int i, const float time) {
    const float t = time - DELAY * i;
    return (i % 2 ? PI / 2 : -PI / 2) + 2 * PI * (time / LOOP + ease(t / (2 * SURGE)));
}

// An angle that goes round once in so many seconds
static float cycle(const double time, const double seconds) {
    return (float)(SDL_fmod(time / seconds, 1) * 2 * PI);
}

static View get_view(const Frame *const f) {
    static const double TURN_SECONDS = 600;
    static const double DRIFT_SECONDS = 420;
    static const float DRIFT = 0.12f; // of the screen's longer side, each way

    const float turn = cycle(f->time, TURN_SECONDS);
    // How far the longest orbits, 310 by 110, reach up and down at this angle. The
    // 0.02 rounds off the corner where one set takes over from the other.
    const float lean = SDL_sinf(2 * turn);
    const float reach = SDL_sqrtf(54100 + 42000 * SDL_sqrtf(lean * lean + 0.02f)) + 14;
    const float shorter = SDL_min(f->w, f->h), longer = SDL_max(f->w, f->h);
    const float scale = shorter / 2 / reach;

    const float room = SDL_max(longer / 2 - 325 * scale, 0);
    const float drift = SDL_min(DRIFT * longer, room) * SDL_sinf(cycle(f->time, DRIFT_SECONDS));
    return (View){
        .x = f->w / 2.0f + (f->w >= f->h ? drift : 0),
        .y = f->h / 2.0f + (f->w >= f->h ? 0 : drift),
        .scale = scale,
        .turn = turn,
    };
}

// ---- Sun

static void add_glow(State *const s, const View *const view, const double time) {
    const int steps = 24;
    const int base = reserve(s, steps * (RAYS + 1), (steps - 1) * RAYS * 6);
    if (base < 0) return;
    const float p1 = cycle(time, 23), p2 = cycle(time, 31), p3 = cycle(time, 17);

    for (int r = 0; r < steps; r++) {
        const float k = (float)r / (steps - 1), reach = k * k; // closer together near the sun
        for (int i = 0; i <= RAYS; i++) {
            const float a = 2 * PI * (i % RAYS) / RAYS;
            const float flicker = 1 + 0.10f * SDL_sinf(5 * a + p1) + 0.08f * SDL_sinf(8 * a - p2) +
                                  0.06f * SDL_sinf(13 * a + p3);
            const float distance = SUN_RADIUS * 0.8f + 230 * reach;
            const float fade = (1 - k) * (1 - k);
            const float near = SDL_expf(-reach * 26 / flicker) * fade;
            const float far = SDL_expf(-reach * 5) * fade;
            const SDL_FColor color = {0.85f * near + 0.34f * far, 0.48f * near + 0.16f * far,
                                      0.14f * near + 0.07f * far, 1};
            add_vertex(s, view->x + distance * view->scale * SDL_cosf(a),
                       view->y + distance * view->scale * SDL_sinf(a), color);
        }
    }
    join(s, base, steps, RAYS + 1);
}

static void add_sun(State *const s, const View *const view) {
    const float stops[5] = {0, 0.5f, 0.8f, 1, 1};
    const SDL_FColor colors[5] = {{1, 0.99f, 0.92f, 1}, {1, 0.96f, 0.78f, 1}, {1, 0.86f, 0.5f, 1},
                                  {1, 0.66f, 0.25f, 1}, {1, 0.6f, 0.2f, 0}};
    const int base = reserve(s, 5 * (RAYS + 1), 4 * RAYS * 6);
    if (base < 0) return;
    for (int r = 0; r < 5; r++)
        for (int i = 0; i <= RAYS; i++) {
            const float a = 2 * PI * (i % RAYS) / RAYS;
            const float radius = stops[r] * SUN_RADIUS * view->scale + (r == 4 ? 1 : 0);
            add_vertex(s, view->x + radius * SDL_cosf(a), view->y + radius * SDL_sinf(a), colors[r]);
        }
    join(s, base, 5, RAYS + 1);
}

// ---- Planets

// Half of a tilted ring, with the planet's shadow across it. to_sun is a direction.
static void add_planet_ring(State *const s, const SDL_FPoint center, const float radius,
                            const SDL_FPoint to_sun, const float light, const RingHalf half) {
    const float bands[5] = {1.35f, 1.45f, 1.8f, 2.1f, 2.2f};
    const float alphas[5] = {0, 0.75f, 0.45f, 0.8f, 0};
    const float lean_x = 0.94f, lean_y = -0.34f, flat = 0.3f;
    const int base = reserve(s, (SECTORS + 1) * 5, SECTORS * 4 * 6);
    if (base < 0) return;
    for (int i = 0; i <= SECTORS; i++) {
        const float a = PI * i / SECTORS + (half == HALF_FRONT ? 0 : PI);
        const float c = SDL_cosf(a), n = SDL_sinf(a) * flat;
        const float x = c * lean_x - n * lean_y, y = c * lean_y + n * lean_x;
        for (int k = 0; k < 5; k++) {
            const float px = x * bands[k], py = y * bands[k];
            const float behind = -(px * to_sun.x + py * to_sun.y);
            const float aside = SDL_fabsf(px * to_sun.y - py * to_sun.x);
            const float shade = behind > 0 ? SDL_clamp((aside - 0.8f) * 4, 0.08f, 1) : 1;
            const float b = light * shade;
            const SDL_FColor color = {0.92f * b, 0.8f * b, 0.6f * b, alphas[k]};
            add_vertex(s, center.x + px * radius, center.y + py * radius, color);
        }
    }
    join(s, base, SECTORS + 1, 5);
}

// A sphere at p (from the sun), lit by the sun. spin turns its surface.
static void add_planet(State *const s, const View *const view, const SDL_FPoint p, const float size,
                       const Kind *const kind, const float spin) {
    enum { RINGS = 8 };
    static const float SUN_HEIGHT = 0.35f; // toward us, so we see a bit more than half-lit planets

    const float radius = size * view->scale;
    const SDL_FPoint center = {view->x + p.x * view->scale, view->y + p.y * view->scale};
    const float distance = SDL_max(SDL_sqrtf(p.x * p.x + p.y * p.y), 1e-3f);
    const SDL_FPoint to_sun = {-p.x / distance, -p.y / distance};
    const float light = sunlight(distance), norm = 1 / SDL_sqrtf(1 + SUN_HEIGHT * SUN_HEIGHT);
    const float cs = SDL_cosf(spin), ss = SDL_sinf(spin);

    if (kind->rings == RINGS_WIDE) add_planet_ring(s, center, radius, to_sun, light, HALF_BACK);

    const int base = reserve(s, (RINGS + 2) * (SECTORS + 1), (RINGS + 1) * SECTORS * 6);
    if (base < 0) return;
    for (int r = 0; r < RINGS + 2; r++) {
        // Closer together toward the edge, where the surface curves away; then a
        // soft edge one pixel wide.
        const float k = SDL_min((float)r / RINGS, 1), out = SDL_sinf(k * PI / 2);
        const float z = SDL_cosf(k * PI / 2);
        const float reach = r <= RINGS ? out * SDL_max(radius - 0.5f, 0) : radius + 0.5f;
        for (int i = 0; i <= SECTORS; i++) {
            const float a = 2 * PI * (i % SECTORS) / SECTORS, c = SDL_cosf(a), n = SDL_sinf(a);
            const float x = out * c, y = out * n;

            const float north = 0.34f * x + 0.94f * y, east = 0.94f * x - 0.34f * y;
            const float u = east * cs + z * ss, v = z * cs - east * ss; // turned with the surface
            const float blotch = SDL_sinf(3.1f * u + 1.7f * north) + SDL_sinf(2.3f * v - 2.9f * north);
            const float mix = 0.5f + 0.5f * SDL_sinf(kind->bands * north + kind->blotches * blotch);

            const float facing = (x * to_sun.x + y * to_sun.y + z * SUN_HEIGHT) * norm;
            const float day = SDL_clamp(facing * 1.25f + 0.06f, 0, 1);
            const float b = light * (0.025f + day);
            const float glint = 0.35f * light * SDL_powf(SDL_max(facing, 0), 12);
            const SDL_FColor color = {
                SDL_min((kind->a.r + (kind->b.r - kind->a.r) * mix) * b + glint, 1),
                SDL_min((kind->a.g + (kind->b.g - kind->a.g) * mix) * b + glint * 0.95f, 1),
                SDL_min((kind->a.b + (kind->b.b - kind->a.b) * mix) * b + glint * 0.8f, 1),
                r <= RINGS ? 1 : 0,
            };
            add_vertex(s, center.x + reach * c, center.y + reach * n, color);
        }
    }
    join(s, base, RINGS + 2, SECTORS + 1);

    if (kind->rings == RINGS_WIDE) add_planet_ring(s, center, radius, to_sun, light, HALF_FRONT);
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    enum { ORBITS = 10 };
    static const double LOOP_SECONDS = 7;
    static const SDL_FColor SKY = {0.012f, 0.013f, 0.028f, 1};
    static const Kind KINDS[] = {
        {{0.36f, 0.52f, 0.85f, 1}, {0.85f, 0.92f, 0.95f, 1}, 2.5f, 2.6f, RINGS_NONE}, // ocean and cloud
        {{0.86f, 0.42f, 0.24f, 1}, {0.55f, 0.24f, 0.16f, 1}, 1.5f, 2.2f, RINGS_NONE}, // rust
        {{0.93f, 0.80f, 0.60f, 1}, {0.68f, 0.44f, 0.28f, 1}, 9.0f, 0.7f, RINGS_NONE}, // striped giant
        {{0.50f, 0.85f, 0.86f, 1}, {0.68f, 0.94f, 0.92f, 1}, 4.0f, 0.2f, RINGS_NONE}, // pale ice
        {{0.95f, 0.82f, 0.52f, 1}, {0.78f, 0.60f, 0.36f, 1}, 7.0f, 0.3f, RINGS_WIDE}, // ringed gold
        {{0.62f, 0.60f, 0.58f, 1}, {0.36f, 0.34f, 0.34f, 1}, 2.0f, 3.2f, RINGS_NONE}, // bare rock
        {{0.22f, 0.34f, 0.88f, 1}, {0.40f, 0.60f, 0.98f, 1}, 5.0f, 0.6f, RINGS_NONE}, // deep blue
        {{0.72f, 0.48f, 0.86f, 1}, {0.46f, 0.26f, 0.62f, 1}, 6.0f, 1.0f, RINGS_NONE}, // violet
    };

    State *const s = state;
    const View view = get_view(f);
    const float now = (float)(SDL_fmod(f->time, LOOP_SECONDS) / LOOP_SECONDS) * LOOP;
    const int kinds = SDL_arraysize(KINDS);

    SDL_SetRenderDrawColorFloat(f->renderer, SKY.r, SKY.g, SKY.b, 1);
    SDL_RenderClear(f->renderer);
    add_glow(s, &view, f->time);
    flush(s, f->renderer, SDL_BLENDMODE_ADD);

    for (int i = 0; i < ORBITS; i++) {
        const Orbit inner = inner_orbit(&view, i);
        add_orbit(s, &view, &inner);
        for (int side = -1; side <= 1; side += 2) {
            const Orbit outer = outer_orbit(&view, i, side);
            add_orbit(s, &view, &outer);
        }
    }
    add_sun(s, &view);

    for (int i = 0; i < ORBITS; i++) {
        const Orbit inner = inner_orbit(&view, i);
        const Kind *const rock = &KINDS[i % 2 ? 5 : 1];
        add_planet(s, &view, at(&inner, inner_angle(i, now)), 1.5f + 0.1f * i, rock,
                   cycle(f->time, 5 + i));
    }
    for (int i = 0; i < ORBITS; i++)
        for (int side = 0; side < 2; side++) {
            const Orbit outer = outer_orbit(&view, i, side ? 1 : -1);
            for (int half = 0; half < 2; half++) { // two to an orbit, opposite
                const int kind = (i * 3 + side * 2 + half * 5) % kinds;
                add_planet(s, &view, at(&outer, outer_angle(i, now) + half * PI), 3.2f + 0.9f * i,
                           &KINDS[kind], cycle(f->time, 7 + kind));
            }
        }
    flush(s, f->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawBlendMode(f->renderer, SDL_BLENDMODE_NONE);
}

static void quit(void *const state) {
    State *const s = state;
    SDL_free(s->vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static Result init(void **const state, const Frame *const f) {
    (void)f;
    *state = SDL_calloc(1, sizeof(State));
    return *state ? RESULT_OK : RESULT_FAILED;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "orrery",
        .description = "Sunlit planets fall out of line and back in",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
