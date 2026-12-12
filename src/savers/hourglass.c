// An hourglass of black sand that glows like lava as it falls, and goes black again as it
// lands.
//
// The sand is simulated a grain at a time. In the bulbs, grains live on a grid: each falls
// if it can, or else slides to a side, so the funnel and the pile form by themselves. One
// that reaches the tube leaves the grid, heats up, and falls freely until it lands, when it
// joins the grid again and cools. When it has all run out, we turn the glass over.
//
// Where the sand lands, its weight dents the top of the pile every so often, and the dent
// runs off down both slopes as a ripple. That's a wave laid over the grid: it moves grains
// only as we draw them.
//
// Grid distances are in cells, y down. Others are in halves of the glass's height.
#include "hourglass.h"

enum {
    W = 300, // the grid
    H = 600,
    MOUTH = 273, // the last row above the tube
    GRAINS = 24500,
    MOST_FALLING = 1500,
};

static const float PI = 3.14159265358979323846f;
static const float TUBE = 1 - (MOUTH + 1) / (H / 2.0f), TUBE_WIDTH = 0.019f; // half its length and width

typedef enum { INK_LINE, INK_GLOW, INK_SOLID, INK_COUNT } Ink;
typedef enum { CELL_EMPTY, CELL_SAND, CELL_GLASS } Cell;
typedef enum { MOVE_NONE, MOVE_MADE } Move;
typedef enum { PHASE_RUN, PHASE_REST, PHASE_TURN } Phase;

typedef struct {
    float x, y, speed_x, speed_y;
    float heat;
    Uint8 tone;
} Grain;

typedef struct {
    SDL_Texture *ink, *sand;
    Uint8 cells[H][W], tones[H][W]; // a tone is a grain's own shade
    float heats[H][W];
    Uint32 pixels[H][W];
    Grain falling[MOST_FALLING];
    int falling_count;
    Uint64 seed;
    Phase phase;
    float since;    // the phase began, in seconds
    float turn;     // in radians
    float steps;    // owed to the grid
    float due;      // grains owed to the tube
    float landing;  // where they land, smoothed
    float flow;     // 0 to 1, smoothed
    float sinks[W], sink_speeds[W]; // how far each column of the pile is pushed down
    float pressing; // seconds left of making a dent
    int load;       // grains to land before the next dent
    int upset;      // whether this turn has tipped the sand yet
    SDL_Vertex *vertices;
    int *indices;
    int quads, capacity;
} State;

typedef struct {
    float x, y, size; // the glass's middle, and half its height, in pixels
    float cosine, sine;
    float unit; // 1 pixel at 1080p
} View;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static float chance(State *const s) { return SDL_randf_r(&s->seed); }

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

// Half the width inside the glass, at a height from -1 to 1
static float get_width(const float y) {
    static const float BULB = 0.43f;
    const float s = SDL_clamp((SDL_fabsf(y) - TUBE) / (1 - TUBE), 0, 1);
    const float opening = s < 0.1f ? 5 * s * s : s - 0.05f; // a cone, joined smoothly to the tube
    const float cone = TUBE_WIDTH + 1.22f * opening, round = BULB * SDL_sqrtf(SDL_max(1 - SDL_powf(SDL_fabsf(s - 0.68f) / 0.52f, 3.2f), 0));
    // The lesser of the two, with the corner between them rounded off
    const float soft = 0.05f, gap = SDL_max(soft - SDL_fabsf(cone - round), 0) / soft;
    return s < 0.25f ? cone : SDL_min(cone, round) - gap * gap * soft / 4;
}

// ---- The sand

static void move_grain(State *const s, const int x, const int y, const int to_x, const int to_y) {
    s->cells[to_y][to_x] = CELL_SAND;
    s->tones[to_y][to_x] = s->tones[y][x];
    s->heats[to_y][to_x] = s->heats[y][x];
    s->cells[y][x] = CELL_EMPTY;
    s->heats[y][x] = 0;
}

// Whether a grain can go there. Only feed_tube() lets them into the tube.
static int is_open(const State *const s, const int x, const int y) {
    return s->cells[y][x] == CELL_EMPTY && (y <= MOUTH || y >= H - 1 - MOUTH);
}

// Down is the nearest of eight ways across the grid, since the glass may be turning.
static const int WAYS[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};

// Moves a grain down a cell if there's room, or else off to a side.
static Move nudge(State *const s, const int way, int *const x, int *const y) {
    const int level = way % 2 == 0, *const down = WAYS[way];
    int to_x = *x + down[0], to_y = *y + down[1];
    Move move = is_open(s, to_x, to_y) ? MOVE_MADE : MOVE_NONE;
    const int first = SDL_rand_r(&s->seed, 2) ? 1 : -1;
    for (int k = 0; k < 2 && move == MOVE_NONE; k++) {
        const int side = k ? -first : first;
        const int *const slide = WAYS[(way + side) & 7], *const across = WAYS[(way + 2 * side) & 7];
        if (level && !is_open(s, *x + across[0], *y + across[1])) continue;
        to_x = *x + slide[0];
        to_y = *y + slide[1];
        if (is_open(s, to_x, to_y)) {
            move = MOVE_MADE;
        } else if (level && is_open(s, *x + 2 * across[0], *y + 2 * across[1])) {
            // Gentler slopes hold, mostly.
            to_x += across[0];
            to_y += across[1];
            if (is_open(s, to_x, to_y) && chance(s) < 0.3f) move = MOVE_MADE;
        }
    }
    if (move == MOVE_NONE) return move;
    move_grain(s, *x, *y, to_x, to_y);
    *x = to_x;
    *y = to_y;
    return move;
}

// Moves every grain that can, up to so many cells.
static void settle(State *const s, const int reach) {
    const int way = (int)SDL_lroundf(s->turn / (PI / 4)) & 7, *const down = WAYS[way];
    for (int j = 1; j < H - 1; j++) {
        // The lowest go first, to make room for the rest.
        const int row = down[1] < 0 ? j : H - 1 - j;
        const int leftward = down[0] ? down[0] > 0 : SDL_rand_r(&s->seed, 2);
        for (int i = 1; i < W - 1; i++) {
            int x = leftward ? W - 1 - i : i, y = row;
            if (s->cells[y][x] != CELL_SAND) continue;
            for (int k = 0; k < reach && nudge(s, way, &x, &y) == MOVE_MADE; k++) {}
        }
    }
}

// Lets grains into the top of the tube.
static void feed_tube(State *const s, const float dt) {
    static const float PER_SECOND = 330;
    s->due = SDL_min(s->due + PER_SECOND * dt, 40);
    for (int tries = 0; s->due >= 1 && tries < 200; tries++) {
        const int x = W / 2 - 6 + SDL_rand_r(&s->seed, 13), y = MOUTH - SDL_rand_r(&s->seed, 3);
        if (s->cells[y][x] != CELL_SAND || s->falling_count == MOST_FALLING) continue;
        s->falling[s->falling_count++] = (Grain){
            .x = x + 0.5f, .y = y + 0.5f, .speed_x = 5 * (chance(s) - 0.5f), .speed_y = 50 + 30 * chance(s), .heat = 0.62f, .tone = s->tones[y][x]};
        s->cells[y][x] = CELL_EMPTY;
        s->due -= 1;
    }
}

static void land(State *const s, const Grain *const g, int x, int y) {
    while (y > 0 && s->cells[y][x] != CELL_EMPTY) y--; // another may have got there first
    s->cells[y][x] = CELL_SAND;
    s->tones[y][x] = g->tone;
    s->heats[y][x] = g->heat;
    s->landing = mix(s->landing, (float)y, 0.02f);
    s->load--;
}

// Dents the pile under what has landed, and lets the ripples run.
static void ripple(State *const s, const float dt) {
    enum { STEPS = 4, GRAINS_PER_DENT = 270 };
    static const float SPEED = 115, FADING = 0.9f; // cells a second, and how fast it dies away
    static const float DEPTH = 24, PRESS_SECONDS = 0.1f;
    if (s->load <= 0) {
        s->load = GRAINS_PER_DENT * 3 / 4 + SDL_rand_r(&s->seed, GRAINS_PER_DENT / 2);
        s->pressing = PRESS_SECONDS;
    }
    const float step = dt / STEPS, kept = SDL_expf(-FADING * step);
    for (int k = 0; k < STEPS; k++) {
        const float press = DEPTH * SDL_min(s->pressing, step) / PRESS_SECONDS;
        s->pressing = SDL_max(s->pressing - step, 0);
        for (int x = 1; x < W - 1; x++) {
            // A round hollow, and the rim that it pushes up
            const float d = SDL_fabsf(x + 0.5f - W / 2.0f), hollow = d / 10, rim = (d - 20) / 7;
            s->sinks[x] += press * (SDL_expf(-hollow * hollow) - 0.4f * SDL_expf(-rim * rim));
        }
        for (int x = 1; x < W - 1; x++)
            s->sink_speeds[x] += SPEED * SPEED * step * (s->sinks[x - 1] - 2 * s->sinks[x] + s->sinks[x + 1]);
        for (int x = 1; x < W - 1; x++) {
            // The glass soaks it up.
            const float edge = SDL_expf(-12 * step * smooth(105, 135, SDL_fabsf(x - W / 2.0f)));
            s->sink_speeds[x] *= kept * edge;
            s->sinks[x] = (s->sinks[x] + s->sink_speeds[x] * step) * kept * edge;
        }
    }
}

static void fall(State *const s, const float dt) {
    static const float GRAVITY = 620; // cells a second, each second
    const float tube_end = H / 2 * (1 + TUBE);
    int kept = 0;
    for (int i = 0; i < s->falling_count; i++) {
        Grain g = s->falling[i];
        g.speed_y += GRAVITY * dt;
        // It heats in the tube, then fades all the way down.
        if (g.y < tube_end) g.heat = SDL_min(g.heat + 2.6f * dt, 1);
        else g.heat = SDL_min(g.heat, 1 - 0.74f * SDL_clamp((g.y - tube_end) / SDL_max(s->landing - tube_end, 1), 0, 1));

        const int steps = (int)(g.speed_y * dt) + 1;
        int landed = 0;
        for (int k = 0; k < steps && !landed; k++) {
            float x = g.x + g.speed_x * dt / steps;
            const float y = g.y + g.speed_y * dt / steps;
            const float wall = get_width(y * 2 / H - 1) * H / 2 - 1;
            if (SDL_fabsf(x - W / 2.0f) > wall) { // off the side of the tube
                g.speed_x *= -0.4f;
                x = W / 2.0f + SDL_clamp(x - W / 2.0f, -wall, wall);
            }
            const int row = SDL_min((int)y, H - 1), column = SDL_clamp((int)x, 1, W - 2);
            if (y > tube_end && s->cells[row][column] != CELL_EMPTY) {
                land(s, &g, SDL_clamp((int)g.x, 1, W - 2), SDL_min((int)g.y, H - 1));
                landed = 1;
            } else {
                g.x = x;
                g.y = y;
            }
        }
        if (!landed) s->falling[kept++] = g;
    }
    s->falling_count = kept;
}

static int count_above(const State *const s) {
    int count = s->falling_count;
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W; x++) count += s->cells[y][x] == CELL_SAND;
    return count;
}

// Half a turn swaps each cell with the one opposite.
static void tip_over(State *const s) {
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W; x++) {
            const int to_y = H - 1 - y, to_x = W - 1 - x;
            const Uint8 cell = s->cells[y][x], tone = s->tones[y][x];
            s->cells[y][x] = s->cells[to_y][to_x];
            s->tones[y][x] = s->tones[to_y][to_x];
            s->cells[to_y][to_x] = cell;
            s->tones[to_y][to_x] = tone;
            s->heats[y][x] = s->heats[to_y][to_x] = 0;
        }
    s->landing = H - 2;
}

static void advance(State *const s, const float dt) {
    static const float STEPS_PER_SECOND = 210, REST_SECONDS = 5, TURN_SECONDS = 3.4f;
    static const float COOLING = 1.5f; // of the heat left, a second
    s->since += dt;

    if (s->phase == PHASE_TURN) {
        const float t = SDL_clamp(s->since / TURN_SECONDS, 0, 1), eased = t * t * t * (t * (t * 6 - 15) + 10);
        // Past level, what was down is up: turn the sand over, and count back from there.
        if (eased > 0.55f && !s->upset) {
            tip_over(s);
            s->upset = 1;
        }
        s->turn = PI * (eased - (s->upset ? 1 : 0));
    }

    s->steps = SDL_min(s->steps + STEPS_PER_SECOND * dt, 12);
    // It pours when it's turned, and for a moment after.
    const int reach = s->phase == PHASE_TURN || (s->phase == PHASE_RUN && s->since < 2) ? 8 : 1;
    for (; s->steps >= 1; s->steps--) settle(s, reach);
    if (s->phase == PHASE_RUN && s->since > 0.5f) feed_tube(s, dt);
    fall(s, dt);
    ripple(s, dt);

    const float cooled = SDL_expf(-COOLING * dt);
    for (int y = H / 2; y < H; y++)
        for (int x = 0; x < W; x++)
            if (s->heats[y][x] > 0) s->heats[y][x] = s->heats[y][x] > 0.01f ? s->heats[y][x] * cooled : 0;
    s->flow = mix(s->flow, s->falling_count > 20 ? 1 : 0, 1 - SDL_expf(-4 * dt));

    // Next?
    const float over[] = {[PHASE_RUN] = 3, [PHASE_REST] = REST_SECONDS, [PHASE_TURN] = TURN_SECONDS};
    if (s->since < over[s->phase] || (s->phase == PHASE_RUN && count_above(s) > 12)) return;
    s->phase = s->phase == PHASE_RUN ? PHASE_REST : s->phase == PHASE_REST ? PHASE_TURN : PHASE_RUN;
    s->since = 0;
    s->upset = 0;
    s->turn = 0;
    s->due = 0;
}

// ---- Painting

static SDL_FPoint place(const View *const v, const float x, const float y) {
    return (SDL_FPoint){v->x + (x * v->cosine - y * v->sine) * v->size, v->y + (x * v->sine + y * v->cosine) * v->size};
}

static SDL_FPoint place_cell(const View *const v, const float x, const float y) { return place(v, (x - W / 2.0f) * 2 / H, y * 2 / H - 1); }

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

static void add_glow(State *const s, const SDL_FPoint p, const float radius, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{p.x + (i % 2 ? radius : -radius), p.y + (i / 2 ? radius : -radius)}, color, {ink_x(INK_GLOW, i % 2), (0.5f + 31 * (i / 2)) / 32}};
}

static void add_patch(State *const s, const SDL_FPoint *const p, const SDL_FColor *const c) {
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    for (int i = 0; i < 4; i++) q[i] = (SDL_Vertex){p[i], c[i], {(INK_SOLID + 0.5f) / INK_COUNT, 0.5f}};
}

static void add_line(State *const s, const SDL_FPoint a, const SDL_FPoint b, const float width, const SDL_FColor from, const SDL_FColor to) {
    const float dx = b.x - a.x, dy = b.y - a.y, length = SDL_sqrtf(dx * dx + dy * dy);
    if (length < 1e-3f) return;
    SDL_Vertex *const q = add_quad(s);
    if (!q) return;
    const float half = width / 2 + 0.6f, nx = -dy / length * half, ny = dx / length * half;
    for (int i = 0; i < 4; i++) {
        const SDL_FPoint p = i / 2 ? b : a;
        const float side = i % 2 ? 1 : -1;
        q[i] = (SDL_Vertex){{p.x + side * nx, p.y + side * ny}, i / 2 ? to : from, {ink_x(INK_LINE, i % 2), 0.5f}};
    }
}

// Black, then dull red, orange and nearly white
static SDL_FColor get_glow(const float heat) {
    static const SDL_FColor STOPS[] = {{0, 0, 0, 1}, {0.28f, 0.02f, 0.005f, 1}, {0.86f, 0.17f, 0.015f, 1}, {1, 0.47f, 0.06f, 1}, {1, 0.84f, 0.42f, 1}};
    const int last = (int)SDL_arraysize(STOPS) - 1;
    const float t = SDL_clamp(heat, 0, 1) * last;
    const int i = SDL_min((int)t, last - 1);
    const SDL_FColor a = STOPS[i], b = STOPS[i + 1];
    return (SDL_FColor){mix(a.r, b.r, t - i), mix(a.g, b.g, t - i), mix(a.b, b.b, t - i), 1};
}

// The top of the pile in a column, not counting loose grains
static int find_top(const State *const s, const int x) {
    int y = H / 2;
    while (y < H - 3 && !(s->cells[y][x] == CELL_SAND && s->cells[y + 1][x] == CELL_SAND && s->cells[y + 2][x] == CELL_SAND)) y++;
    return y;
}

// How far the top is pushed down: thin sand has less to give.
static float get_sink(const State *const s, const int x, const int top) {
    return s->sinks[x] * SDL_clamp((H - 3 - top) / 50.0f, 0, 1);
}

static void draw_sand(State *const s, SDL_Renderer *const renderer, const View *const v, const double time) {
    const float flicker = 0.9f + 0.1f * SDL_sinf(cycle(time * 1.7)) * SDL_sinf(cycle(time * 2.9));
    const int moment = (int)(time * 5); // glints change five times a second
    int tops[W];
    float sinks[W];
    for (int x = 0; x < W; x++) {
        tops[x] = find_top(s, x);
        sinks[x] = get_sink(s, x, tops[x]);
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            s->pixels[y][x] = 0;
            if (s->cells[y][x] == CELL_GLASS) continue;
            // The grain that a ripple has brought here. It's felt less, deeper down.
            const float from = y < H / 2 ? y : y - sinks[x] * SDL_expf(-SDL_max(y - tops[x], 0) / 45.0f);
            const int row = (int)SDL_ceilf(from);
            const Cell cell = row < H ? s->cells[row][x] : CELL_GLASS;
            const int grain = cell == CELL_GLASS ? y : row; // the floor doesn't move
            if (s->cells[grain][x] != CELL_SAND) continue;
            const int bare = s->cells[grain - 1][x] == CELL_EMPTY;
            const float cover = bare && grain == row ? 1 - (row - from) : 1; // of this cell

            // Black grains, a few of which catch the light, as do those on top
            const Uint8 tone = s->tones[grain][x];
            float light = 0.018f + 0.05f * tone / 255;
            if (tone > 250 && ((x * 7 + grain * 13 + tone + moment) % 5) == 0) light += 0.34f;
            if (bare) light += 0.09f;
            // A ripple's crest catches it too.
            if (y >= H / 2) light += 0.035f * SDL_clamp(-sinks[x], 0, 4) * SDL_expf(-SDL_max(from - tops[x], 0) / 5);

            // Lit from the tube, and from where they land
            const float dx = x - W / 2.0f, up = y - MOUTH, down = y - s->landing;
            const float at_mouth = s->flow * SDL_expf(-(dx * dx + up * up * 0.6f) / 340), at_pile = s->flow * SDL_expf(-(dx * dx * 0.35f + down * down) / 1100);
            const float heat = y < H / 2 ? 0.72f * at_mouth * (0.75f + 0.25f * tone / 255) : s->heats[grain][x];
            const SDL_FColor g = get_glow(heat);
            const float warm = flicker * (0.10f * at_pile + 0.05f * at_mouth) * (0.4f + 0.6f * tone / 255);
            const float r = SDL_min(light + g.r + warm, 1), gr = SDL_min(light + g.g + 0.36f * warm, 1), b = SDL_min(light * 1.12f + g.b + 0.06f * warm, 1);
            const Uint8 bytes[4] = {(Uint8)(r * 255), (Uint8)(gr * 255), (Uint8)(b * 255), (Uint8)(cover * 255)};
            SDL_memcpy(&s->pixels[y][x], bytes, sizeof bytes);
        }
    SDL_UpdateTexture(s->sand, NULL, s->pixels, W * sizeof s->pixels[0][0]);

    SDL_Vertex corners[4];
    for (int i = 0; i < 4; i++) corners[i] = (SDL_Vertex){place_cell(v, i % 2 ? W : 0, i / 2 ? H : 0), {1, 1, 1, 1}, {i % 2, i / 2}};
    const int order[6] = {0, 1, 2, 2, 1, 3};
    SDL_RenderGeometry(renderer, s->sand, corners, 4, order, 6);
}

// What's falling, and the light it gives
static void add_lava(State *const s, const View *const v, const double time) {
    const float cell = v->size * 2 / H, flicker = 0.88f + 0.12f * SDL_sinf(cycle(time * 2.3)) * SDL_sinf(cycle(time * 3.7));
    const float middle_sink = get_sink(s, W / 2, find_top(s, W / 2));
    for (int i = 0; i < s->falling_count; i++) {
        const Grain *const g = &s->falling[i];
        const SDL_FColor c = get_glow(g->heat), none = {c.r, c.g, c.b, 0};
        // Those about to land follow the top of the pile down.
        const float y = g->y + middle_sink * smooth(60, 0, s->landing - g->y);
        const SDL_FPoint p = place_cell(v, g->x, y), q = place_cell(v, g->x - g->speed_x * 0.014f, y - g->speed_y * 0.014f);
        add_line(s, q, p, 1.1f * cell, none, (SDL_FColor){c.r, c.g, c.b, 0.85f});
        if (i % 4 == 0) add_glow(s, p, 12 * cell * (0.4f + g->heat), (SDL_FColor){c.r, c.g, c.b, 0.13f * flicker});
    }
    const float b = s->flow * flicker;
    add_glow(s, place_cell(v, W / 2.0f, H / 2.0f), 0.34f * v->size, (SDL_FColor){0.42f * b, 0.14f * b, 0.02f * b, 1});
    add_glow(s, place_cell(v, W / 2.0f, H * 0.56f), 0.95f * v->size, (SDL_FColor){0.17f * b, 0.05f * b, 0.01f * b, 1});
    add_glow(s, place_cell(v, W / 2.0f, s->landing), 0.4f * v->size, (SDL_FColor){0.10f * b, 0.022f * b, 0.004f * b, 1});
}

static void add_room(State *const s, const View *const v, const Frame *const f) {
    static const SDL_FColor MIDDLE = {0.235f, 0.215f, 0.215f, 1}, EDGE = {0.045f, 0.042f, 0.052f, 1};
    enum { AROUND = 48, OUT = 40 };
    const float reach = SDL_sqrtf((float)f->w * f->w + (float)f->h * f->h) * 0.6f;
    for (int j = 0; j < OUT; j++)
        for (int i = 0; i < AROUND; i++) {
            SDL_FPoint p[4];
            SDL_FColor c[4];
            for (int k = 0; k < 4; k++) {
                const float t = (float)(j + k / 2) / OUT, a = 2 * PI * ((i + k % 2) % AROUND) / AROUND, d = smooth(0, 1, t);
                p[k] = (SDL_FPoint){v->x + t * reach * SDL_cosf(a), v->y + t * reach * SDL_sinf(a)};
                c[k] = (SDL_FColor){mix(MIDDLE.r, EDGE.r, d), mix(MIDDLE.g, EDGE.g, d), mix(MIDDLE.b, EDGE.b, d), 1};
            }
            add_patch(s, p, c);
        }
}

static void add_glass(State *const s, const View *const v, const float flow) {
    enum { STEPS = 120 };
    static const float THICK = 0.011f;
    const SDL_FColor lit = {0.86f, 0.90f, 0.96f, 0.5f}, dim = {0.72f, 0.78f, 0.86f, 0.22f};
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < STEPS; i++) {
            const float y0 = 2.0f * i / STEPS - 1, y1 = 2.0f * (i + 1) / STEPS - 1, w0 = get_width(y0), w1 = get_width(y1);
            add_line(s, place(v, side * (w0 + THICK), y0), place(v, side * (w1 + THICK), y1), 1.8f * v->unit, lit, lit);
            add_line(s, place(v, side * w0, y0), place(v, side * w1, y1), 1.2f * v->unit, dim, dim);
            // The lava shows in the glass near the tube.
            const float near = 0.8f * flow * SDL_expf(-y0 * y0 * 26);
            const SDL_FColor warm = {1, 0.46f, 0.1f, near};
            add_line(s, place(v, side * (w0 + THICK / 2), y0), place(v, side * (w1 + THICK / 2), y1), THICK * v->size, warm, warm);
            // Streaks of light down the bulbs, brighter on the left, whichever side that is
            const float bulb = smooth(0.36f, 0.6f, SDL_fabsf(y0)) * (1 - smooth(0.78f, 0.97f, SDL_fabsf(y0)));
            const float left = 0.5f - 0.5f * side * v->cosine;
            const SDL_FColor streak = {1, 1, 1, bulb * mix(0.07f, 0.17f, left)};
            add_line(s, place(v, side * w0 * 0.84f, y0), place(v, side * w1 * 0.84f, y1), mix(6, 13, left) * v->unit, streak, streak);
        }
}

// A turned bar of dark bronze: shaded across, as if round
static void add_bar(State *const s, const View *const v, const float x, const float y, const float half_wide, const float half_tall) {
    enum { STEPS = 16 };
    for (int i = 0; i < STEPS; i++) {
        SDL_FPoint p[4];
        SDL_FColor c[4];
        for (int k = 0; k < 4; k++) {
            const float t = 2.0f * (i + k % 2) / STEPS - 1, from_shine = t + 0.45f * v->cosine, shine = SDL_expf(-from_shine * from_shine * 14), round = SDL_sqrtf(SDL_max(1 - t * t, 0));
            const float b = 0.05f + 0.16f * round + 0.42f * shine;
            p[k] = place(v, x + t * half_wide, y + (k / 2 ? half_tall : -half_tall));
            c[k] = (SDL_FColor){b, b * 0.76f, b * 0.52f, 1};
        }
        add_patch(s, p, c);
    }
    const SDL_FColor edge = {0.02f, 0.015f, 0.012f, 1};
    for (int side = -1; side <= 1; side += 2) {
        add_line(s, place(v, x + side * half_wide, y - half_tall), place(v, x + side * half_wide, y + half_tall), v->unit, edge, edge);
        add_line(s, place(v, x - half_wide, y + side * half_tall), place(v, x + half_wide, y + side * half_tall), v->unit, edge, edge);
    }
}

static void add_frame(State *const s, const View *const v) {
    for (int side = -1; side <= 1; side += 2) {
        add_bar(s, v, side * 0.53f, 0, 0.017f, 1.035f);
        for (int k = -1; k <= 1; k++) add_bar(s, v, side * 0.53f, k * 0.5f, 0.027f, k ? 0.018f : 0.034f);
    }
    for (int end = -1; end <= 1; end += 2) {
        add_bar(s, v, 0, end * 1.018f, 0.47f, 0.02f);
        add_bar(s, v, 0, end * 1.058f, 0.61f, 0.026f);
        add_bar(s, v, 0, end * 1.096f, 0.585f, 0.014f);
    }
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    State *const s = state;
    // Small steps, so that a slow frame doesn't change how sand behaves
    for (float left = SDL_min((float)f->dt, 0.1f); left > 0; left -= 1 / 60.0f) advance(s, SDL_min(left, 1 / 60.0f));

    const float size = SDL_min(f->w, f->h) * 0.39f; // fits however it's turned
    const View v = {.x = f->w / 2.0f, .y = f->h / 2.0f, .size = size, .cosine = SDL_cosf(s->turn), .sine = SDL_sinf(s->turn), .unit = size / 421};
    add_room(s, &v, f);
    flush(s, f->renderer, SDL_BLENDMODE_NONE);
    draw_sand(s, f->renderer, &v, f->time);
    add_lava(s, &v, f->time);
    flush(s, f->renderer, SDL_BLENDMODE_ADD);
    add_glass(s, &v, s->flow);
    add_frame(s, &v);
    flush(s, f->renderer, SDL_BLENDMODE_BLEND);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->sand) SDL_DestroyTexture(s->sand);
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
                [INK_LINE] = SDL_clamp((1 - SDL_fabsf(u)) * 2.4f, 0, 1),
                [INK_GLOW] = SDL_expf(-r2 * 4) * SDL_clamp((1 - SDL_sqrtf(r2)) * 3, 0, 1),
                [INK_SOLID] = 1,
            };
            SDL_WriteSurfacePixelFloat(image, x, y, 1, 1, 1, alpha[x / SIZE]);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static void fill(State *const s) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float wide = get_width((y + 0.5f) * 2 / H - 1) * H / 2;
            s->cells[y][x] = y == 0 || y == H - 1 || SDL_fabsf(x + 0.5f - W / 2.0f) > wide ? CELL_GLASS : CELL_EMPTY;
        }
    int left = GRAINS;
    for (int y = MOUTH; y > 0 && left > 0; y--)
        for (int x = 0; x < W && left > 0; x++)
            if (s->cells[y][x] == CELL_EMPTY) {
                s->cells[y][x] = CELL_SAND;
                s->tones[y][x] = (Uint8)SDL_rand_r(&s->seed, 256);
                left--;
            }
    s->landing = H - 2;
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    // Nearby seeds start out alike, so scramble: monitors start moments apart.
    s->seed = (SDL_GetPerformanceCounter() ^ (Uint64)(uintptr_t)s) * 0x9E3779B97F4A7C15u;
    s->ink = make_ink(f->renderer);
    s->sand = SDL_CreateTexture(f->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, W, H);
    if (!s->ink || !s->sand) {
        quit(s);
        return RESULT_FAILED;
    }
    SDL_SetTextureBlendMode(s->sand, SDL_BLENDMODE_BLEND);
    fill(s);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "hourglass",
        .description = "Black sand glows like lava as it falls",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
