// Lying at the North Pole, looking straight up, for thousands of years.
//
// Whatever is overhead there is true north, the still middle of the turning sky. But the
// Earth's axis wobbles round, about once in 26,000 years, so that point creeps from star to
// star. It's the pole that moves, but we stay under it, so to us the sky slides by instead.
//
// Positions are worked out for each year: stars from their own motion, and the pole from a
// model of precession meant for such spans. Time slows when a bright star nears the middle.
#include "hourglass.h"
#include "polestar-data.h"

enum {
    ACROSS = 72, // the Milky Way's mesh
    DOWN = 36,
    CLOCK_STEPS = 2000,
    PATH_POINTS = 601, // where the pole goes
    CAPTIONS = 8,
};

static const float PI = 3.14159265358979323846f;
static const float FIRST_YEAR = -26000, LAST_YEAR = 26000; // 1 BC is 0, 2 BC is -1 and so on
static const float RUN_SECONDS = 30;

typedef enum { INK_LINE, INK_GLOW, INK_SOLID, INK_COUNT } Ink;

typedef struct {
    float x, y, z;
} Vec;

typedef struct {
    SDL_Vertex *vertices;
    int quads, capacity;
} Batch;

typedef struct {
    SDL_Texture *ink, *milky_way;
    Batch milk, light, ground, drawing; // drawn in this order
    int *indices, indexed;
    Vec stars[STAR_COUNT], motions[STAR_COUNT]; // in 2000, and per year
    Vec now[STAR_COUNT];
    int figure_stars[FIGURE_POINT_COUNT]; // or -1
    Vec sky[DOWN + 1][ACROSS + 1], path[PATH_POINTS];
    float years[CLOCK_STEPS + 1]; // reached by each step of the run
    float caption_starts[CAPTIONS], caption_ends[CAPTIONS]; // in seconds of the run; -1 if not shown
    float star_years[POLE_STAR_COUNT]; // when each was first nearest the pole
} State;

typedef struct {
    float w, h, unit; // half size in pixels; unit = 1 pixel at 1080p
    float scale;      // pixels per radian from straight up
    Vec up, across, down; // the pole, then screen directions
    float year, rate; // rate: years a second
    float run;        // seconds since it began, going on through the rest at the end
    float ending;     // how much it has settled there
    double time;
} View;

typedef struct {
    float x, y, angle; // on screen, and from straight up
} Spot;

typedef struct {
    float x, y, size; // center; height of a capital
    float width, spacing;
    SDL_FColor color;
} Lettering;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static SDL_FColor fade(const SDL_FColor c, const float alpha) { return (SDL_FColor){c.r, c.g, c.b, c.a * alpha}; }

static float dot(const Vec a, const Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static Vec cross(const Vec a, const Vec b) {
    return (Vec){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

static Vec add(const Vec a, const Vec b, const float scale) {
    return (Vec){a.x + b.x * scale, a.y + b.y * scale, a.z + b.z * scale};
}

static Vec normalize(const Vec v) { return add((Vec){0, 0, 0}, v, 1 / SDL_max(SDL_sqrtf(dot(v, v)), 1e-9f)); }

static float radians(const float degrees) { return degrees * PI / 180; }

static float cycle(const double turns) { return (float)(SDL_fmod(turns, 1) * 2 * PI); }

static float noise(const int seed) {
    Uint32 n = (Uint32)seed * 2654435769u;
    n = (n ^ (n >> 15)) * 2246822519u;
    return (float)((n ^ (n >> 13)) & 0xFFFFFF) / 0x1000000;
}

// ---- The sky over the ages. Directions are in the equator and equinox of 2000.

static Vec direction(const float ra, const float dec) {
    return (Vec){SDL_cosf(dec) * SDL_cosf(ra), SDL_cosf(dec) * SDL_sinf(ra), SDL_sinf(dec)};
}

static Vec get_pole(const double year) {
    static const double SECOND = 3.14159265358979323846 / 648000;
    const double t = (year - 2000) / 100;
    double x = 0, y = 0, power = 1;
    for (int i = 0; i < POLE_CYCLE_COUNT; i++) {
        const double *const c = POLE_CYCLES[i], a = 2 * 3.14159265358979323846 * t / c[0];
        x += SDL_cos(a) * c[1] + SDL_sin(a) * c[3];
        y += SDL_cos(a) * c[2] + SDL_sin(a) * c[4];
    }
    for (int i = 0; i < 4; i++, power *= t) {
        x += POLE_DRIFT[0][i] * power;
        y += POLE_DRIFT[1][i] * power;
    }
    x *= SECOND;
    y *= SECOND;
    return (Vec){(float)x, (float)y, (float)SDL_sqrt(SDL_max(1 - x * x - y * y, 0))};
}

static float path_year(const int i) { return mix(FIRST_YEAR, LAST_YEAR, (float)i / (PATH_POINTS - 1)); }

static Vec get_star(const State *const s, const int i, const float year) { return normalize(add(s->stars[i], s->motions[i], year - 2000)); }

// How well a star marks north, 0 to 1. The brighter it is, the farther off it may be.
static float get_merit(const int star, const float angle) {
    const float magnitude = STARS_DATA[star].magnitude, limit = radians(magnitude < 1.5f ? 8.5f : magnitude < 2.6f ? 8 : 5.2f);
    return 1 - smooth(limit * 0.55f, limit, angle);
}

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

static void draw_batch(State *const s, SDL_Renderer *const renderer, SDL_Texture *const texture, const SDL_BlendMode mode, Batch *const b) {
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

static void add_glow(Batch *const b, const float x, const float y, const float radius, const SDL_FColor color) {
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{x + (i % 2 ? radius : -radius), y + (i / 2 ? radius : -radius)}, color, {ink_x(INK_GLOW, i % 2), (0.5f + 31 * (i / 2)) / 32}};
}

static void add_line(Batch *const b, const SDL_FPoint from, const SDL_FPoint to, const float width, const SDL_FColor start, const SDL_FColor end) {
    const float dx = to.x - from.x, dy = to.y - from.y, length = SDL_sqrtf(dx * dx + dy * dy);
    if (length < 1e-3f || start.a + end.a < 0.004f) return;
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    const float half = width / 2 + 0.6f, nx = -dy / length * half, ny = dx / length * half;
    for (int i = 0; i < 4; i++) {
        const SDL_FPoint p = i / 2 ? to : from;
        const float side = i % 2 ? 1 : -1;
        q[i] = (SDL_Vertex){{p.x + side * nx, p.y + side * ny}, i / 2 ? end : start, {ink_x(INK_LINE, i % 2), 0.5f}};
    }
}

static void add_ring(Batch *const b, const float x, const float y, const float radius, const float width, const SDL_FColor color) {
    enum { SIDES = 48 };
    SDL_FPoint last = {x + radius, y};
    for (int i = 1; i <= SIDES; i++) {
        const float a = 2 * PI * i / SIDES;
        const SDL_FPoint p = {x + radius * SDL_cosf(a), y + radius * SDL_sinf(a)};
        add_line(b, last, p, width, color, color);
        last = p;
    }
}

// Centers text at a place, or ends it there (align 1), or starts it there (align -1).
static void write(Batch *const b, const char *const text, const Lettering *const l, const int align) {
    if (l->color.a < 0.01f) return;
    float width = -l->spacing;
    for (const char *c = text; *c; c++) width += (float)(SANS[*c - ' '][1] - SANS[*c - ' '][0]) / 21 + l->spacing;
    float left = l->x - width * l->size * (align + 1) / 2;
    for (const char *c = text; *c; c++) {
        const char *const glyph = SANS[*c - ' '];
        SDL_FPoint last = {0, 0};
        Pen pen = PEN_UP;
        for (const char *p = glyph + 2; p[0] && p[1]; p += 2) {
            if (p[0] == ' ' && p[1] == 'R') {
                pen = PEN_UP;
                continue;
            }
            const SDL_FPoint q = {left + (float)(p[0] - glyph[0]) / 21 * l->size, l->y + (p[1] - 'R' + 1.5f) / 21 * l->size};
            if (pen == PEN_DOWN) add_line(b, last, q, l->width, l->color, l->color);
            last = q;
            pen = PEN_DOWN;
        }
        left += ((float)(glyph[1] - glyph[0]) / 21 + l->spacing) * l->size;
    }
}

// ---- Looking up

// Angles from straight up are distances from the middle, so it's round, horizon and all.
static Spot look(const View *const v, const Vec d) {
    const float a = dot(d, v->across), b = dot(d, v->down), level = SDL_sqrtf(a * a + b * b);
    const float angle = SDL_atan2f(level, dot(d, v->up)), k = level > 1e-7f ? angle / level * v->scale : 0;
    return (Spot){v->w + a * k, v->h + b * k, angle};
}

static SDL_FPoint at(const Spot p) { return (SDL_FPoint){p.x, p.y}; }

static void add_milky_way(State *const s, const View *const v) {
    static const SDL_FColor MILK = {0.60f, 0.68f, 0.95f, 0.55f};
    static const float EDGE = 2; // radians; below that is ground
    Spot rows[2][ACROSS + 1];
    for (int j = 0; j <= DOWN; j++) {
        Spot *const now = rows[j % 2], *const before = rows[(j + 1) % 2];
        for (int i = 0; i <= ACROSS; i++) now[i] = look(v, s->sky[j][i]);
        for (int i = 0; j > 0 && i < ACROSS; i++) {
            const Spot *const p[4] = {&before[i], &before[i + 1], &now[i], &now[i + 1]};
            if (SDL_max(SDL_max(p[0]->angle, p[1]->angle), SDL_max(p[2]->angle, p[3]->angle)) > EDGE) continue;
            SDL_Vertex *const q = add_quad(&s->milk);
            if (!q) return;
            for (int k = 0; k < 4; k++)
                q[k] = (SDL_Vertex){at(*p[k]), MILK, {(i + k % 2) / (float)ACROSS, SDL_clamp((j - 1 + k / 2) / (float)DOWN, 0.003f, 0.997f)}};
        }
    }
}

static SDL_FColor star_color(const float bv) {
    static const SDL_FColor STOPS[5] = {{0.62f, 0.74f, 1, 1}, {0.86f, 0.91f, 1, 1}, {1, 0.97f, 0.88f, 1}, {1, 0.82f, 0.6f, 1}, {1, 0.6f, 0.4f, 1}};
    const float t = SDL_clamp((bv + 0.3f) / 2 * 4, 0, 3.999f), k = t - (int)t;
    const SDL_FColor a = STOPS[(int)t], b = STOPS[(int)t + 1];
    return (SDL_FColor){mix(a.r, b.r, k), mix(a.g, b.g, k), mix(a.b, b.b, k), 1};
}

static void add_stars(State *const s, const View *const v) {
    static const float TRAIL = 0.42f; // radians round the pole, as in a long exposure
    for (int i = 0; i < STAR_COUNT; i++) {
        s->now[i] = get_star(s, i, v->year);
        const Spot p = look(v, s->now[i]);
        if (p.angle > 1.7f || p.x < -40 || p.y < -40 || p.x > 2 * v->w + 40 || p.y > 2 * v->h + 40) continue;
        const float strength = SDL_powf(10, -0.4f * STARS_DATA[i].magnitude * 0.55f), low = 1 - 0.6f * smooth(1.1f, 1.55f, p.angle);
        const float twinkle = 1 + 0.15f * SDL_sinf(cycle(v->time * (0.4 + noise(i))) + i);
        const float bright = SDL_min(0.32f + 1.8f * strength, 1.3f) * twinkle * low;
        const SDL_FColor c = star_color(STARS_DATA[i].color);
        add_glow(&s->light, p.x, p.y, (3.6f + 17 * strength) * v->unit, (SDL_FColor){c.r * bright, c.g * bright, c.b * bright, 1});
        if (STARS_DATA[i].magnitude < 2.6f) {
            add_glow(&s->light, p.x, p.y, (1.8f + 7 * strength) * v->unit, (SDL_FColor){low, low, low, 1});
            add_glow(&s->light, p.x, p.y, (16 + 70 * strength) * v->unit, (SDL_FColor){0.17f * strength * c.r, 0.17f * strength * c.g, 0.17f * strength * c.b, 1});
        }

        if (STARS_DATA[i].magnitude > 4.9f) continue;
        const float x = p.x - v->w, y = p.y - v->h, far = SDL_sqrtf(x * x + y * y);
        const int steps = SDL_clamp((int)(far * TRAIL / (14 * v->unit)), 3, 16);
        const float faint = SDL_min(0.05f + 0.5f * strength, 0.34f) * low;
        SDL_FPoint last = at(p);
        for (int k = 1; k <= steps; k++) { // stars go counterclockwise, so trails go the other way
            const float a = TRAIL * k / steps, cs = SDL_cosf(a), sn = SDL_sinf(a), b0 = faint * (1 - (k - 1.0f) / steps), b1 = faint * (1 - (float)k / steps);
            const SDL_FPoint q = {v->w + x * cs - y * sn, v->h + x * sn + y * cs};
            add_line(&s->light, last, q, 1.3f * v->unit, fade(c, b0), fade(c, b1));
            last = q;
        }
    }
}

static void add_figures(State *const s, const View *const v) {
    static const SDL_FColor LINE = {0.34f, 0.48f, 0.85f, 0.30f}, NAME = {0.66f, 0.76f, 1, 1};
    for (int i = 0; i < CONSTELLATION_COUNT; i++) {
        const ConstellationData *const c = &CONSTELLATIONS[i];
        Spot last = {0, 0, 0};
        for (int k = c->first_point; k < c->first_point + c->point_count; k++) {
            const FigurePoint *const f = &FIGURE_POINTS[k];
            const Spot p = look(v, s->figure_stars[k] >= 0 ? s->now[s->figure_stars[k]] : direction(radians(f->ra), radians(f->dec)));
            if (f->pen == PEN_DOWN && p.angle < 1.6f && last.angle < 1.6f) {
                const SDL_FPoint a = {mix(last.x, p.x, 0.07f), mix(last.y, p.y, 0.07f)}, b = {mix(last.x, p.x, 0.93f), mix(last.y, p.y, 0.93f)};
                add_line(&s->light, a, b, 1.2f * v->unit, LINE, LINE);
            }
            last = p;
        }
        const Spot p = look(v, direction(radians(c->ra), radians(c->dec)));
        const Lettering l = {p.x, p.y, 11 * v->unit, v->unit, 0.22f, fade(NAME, 0.34f * (1 - smooth(0.75f, 1.1f, p.angle)) * smooth(0.12f, 0.22f, p.angle))};
        if (c->name[0]) write(&s->light, c->name, &l, 0);
    }
}

static void write_year(char *const text, const int size, const int year) {
    const int n = year > 0 ? year : 1 - year;
    char digits[16];
    if (n >= 10000) SDL_snprintf(digits, sizeof digits, "%d,%03d", n / 1000, n % 1000);
    else SDL_snprintf(digits, sizeof digits, "%d", n);
    SDL_snprintf(text, size, year > 0 ? "AD %s" : "%s BC", digits);
}

// The nearest year with a round name
static int round_year(const float year, const int to) {
    const int n = (int)SDL_roundf((year > 0 ? year : 1 - year) / to) * to;
    return year > 0 ? SDL_max(n, 1) : 1 - n;
}

// The line the crosshair has traced among the stars
static void add_path(State *const s, const View *const v) {
    static const SDL_FColor GOLD = {1, 0.76f, 0.32f, 1};
    static const float LAP = 25800; // years for the pole to come round
    Spot last = look(v, s->path[0]);
    for (int i = 0; i < PATH_POINTS; i++) {
        const float ago = v->year - path_year(i);
        // The newest piece ends at the crosshair.
        const Spot p = ago >= 0 ? look(v, s->path[i]) : (Spot){v->w, v->h, 0};
        const float alpha = mix(1, 0.6f, smooth(0, 6000, ago)) * mix(1, 0.6f, smooth(LAP * 0.9f, LAP * 1.1f, ago));
        add_line(&s->light, at(last), at(p), 13 * v->unit, fade(GOLD, 0.13f * alpha), fade(GOLD, 0.13f * alpha));
        add_line(&s->light, at(last), at(p), 3.2f * v->unit, fade(GOLD, alpha), fade(GOLD, alpha));
        if (ago < 0) break;
        last = p;
    }

    // A bead every thousand years, and a date every five, for the latest lap
    for (int k = (int)SDL_ceilf(FIRST_YEAR / 1000); k <= (int)(v->year / 1000); k++) {
        const float year = round_year(k * 1000.0f + (k > 0 ? 0 : 1), 1000), ago = v->year - year;
        const float alpha = smooth(0, 60, ago) * mix(1, 0.75f, smooth(0, 6000, ago)) * (1 - smooth(LAP * 0.84f, LAP * 0.93f, ago));
        if (alpha <= 0 || year < FIRST_YEAR - 1) continue;
        const Spot p = look(v, get_pole(year));
        add_glow(&s->light, p.x, p.y, 8 * v->unit, fade(GOLD, alpha));
        if (k % 5) continue;
        char text[24];
        write_year(text, sizeof text, (int)year);
        const Lettering l = {p.x, p.y + 20 * v->unit, 11 * v->unit, v->unit, 0.1f, fade(GOLD, alpha * smooth(0.06f, 0.14f, p.angle))};
        write(&s->light, text, &l, 0);
    }
}

// The middle, and whichever star is marking it
static void add_marks(State *const s, const View *const v) {
    static const SDL_FColor GOLD = {1, 0.85f, 0.5f, 1}, QUIET = {0.62f, 0.68f, 0.8f, 1};
    Batch *const b = &s->drawing;
    const float u = v->unit, breath = 1 + 0.08f * SDL_sinf(cycle(v->time / 4));
    for (int i = 0; i < 4; i++) {
        const float a = PI / 2 * i, c = SDL_cosf(a), n = SDL_sinf(a), in = 13 * breath * u, out = 24 * breath * u;
        add_line(b, (SDL_FPoint){v->w + c * in, v->h + n * in}, (SDL_FPoint){v->w + c * out, v->h + n * out}, 1.6f * u, fade(GOLD, 0.85f), fade(GOLD, 0.85f));
    }

    float best = 0, second = 0;
    int north = 0;
    for (int i = 0; i < POLE_STAR_COUNT; i++) {
        const Spot p = look(v, s->now[POLE_STARS[i].star]);
        const float merit = get_merit(POLE_STARS[i].star, p.angle);
        if (merit > best) {
            second = best;
            best = merit;
            north = i;
        } else if (merit > second) {
            second = merit;
        }
        // Those already passed keep a mark.
        const float past = smooth(0, 300, v->year - s->star_years[i]) * (1 - smooth(0, 0.2f, merit)) * mix(0.5f, 0.85f, v->ending);
        if (past > 0.01f) {
            const float away = p.x >= v->w ? 1 : -1;
            const Lettering was = {p.x + away * 19 * u, p.y, 12.5f * u, 1.1f * u, 0.12f, fade(GOLD, past)};
            add_ring(b, p.x, p.y, 12 * u, 1.2f * u, fade(GOLD, past));
            write(b, POLE_STARS[i].name, &was, away > 0 ? -1 : 1);
        }
        if (merit <= 0.01f) continue;
        const float shine = 0.8f * merit; // some are dim; help them
        add_glow(&s->light, p.x, p.y, 15 * u, (SDL_FColor){shine, 0.95f * shine, 0.85f * shine, 1});
        add_ring(b, p.x, p.y, (22 + 5 * (1 - merit)) * u, 1.5f * u, fade(GOLD, 0.7f * merit));
        char text[48];
        SDL_snprintf(text, sizeof text, "%.1f degrees from north", p.angle * 180 / PI);
        const float side = p.x >= v->w ? 1 : -1;
        const Lettering name = {p.x + side * 36 * u, p.y - 8 * u, 21 * u, 1.9f * u, 0.16f, fade(GOLD, merit)};
        const Lettering note = {p.x + side * 36 * u, p.y + 17 * u, 10.5f * u, u, 0.1f, fade(QUIET, 0.9f * merit)};
        write(b, POLE_STARS[i].name, &name, side > 0 ? -1 : 1);
        write(b, text, &note, side > 0 ? -1 : 1);
    }

    char text[64];
    const float x = v->w, y = 2 * v->h - 74 * u;
    SDL_snprintf(text, sizeof text, "North Star: %s", POLE_STARS[north].name);
    const Lettering is = {x, y, 20 * u, 1.8f * u, 0.14f, fade(GOLD, smooth(0.05f, 0.5f, best) * SDL_clamp((best - second) * 5, 0, 1))};
    const Lettering none = {x, y, 16 * u, 1.3f * u, 0.14f, fade(QUIET, 0.75f * (1 - smooth(0, 0.06f, best)))};
    write(b, text, &is, 0);
    write(b, "No star marks north", &none, 0);
}

static const struct { float year; const char *text; } HISTORY[CAPTIONS] = {
    {-19999, "Ice sheets cover Canada and Scandinavia."},
    {-15999, "About now, people paint the cave at Lascaux."},
    {-9599, "The Ice Age ends. Soon there will be farms."},
    {-3199, "Someone in Mesopotamia invents writing."},
    {-2559, "The Great Pyramid goes up."},
    {-699, "Homer's Odysseus steers by the Great Bear."},
    {1609, "Galileo points a telescope at the sky."},
    {2012, "You are here."},
};

static void add_dates(State *const s, const View *const v) {
    static const SDL_FColor WHITE = {0.94f, 0.96f, 1, 1}, QUIET = {0.70f, 0.76f, 0.88f, 1};
    const float u = v->unit;
    char text[24];
    // While it races, the last digits would only be a blur.
    write_year(text, sizeof text, round_year(v->year, v->rate > 600 ? 100 : v->rate > 40 || v->year < -3000 ? 10 : 1));
    const Lettering date = {44 * u, 2 * v->h - 78 * u, 44 * u, 3.4f * u, 0.12f, WHITE};
    write(&s->drawing, text, &date, -1);
    for (int i = 0; i < CAPTIONS; i++) {
        if (s->caption_ends[i] < 0) continue;
        const float alpha = smooth(0, 0.5f, v->run - s->caption_starts[i]) * (1 - smooth(-0.5f, 0, v->run - s->caption_ends[i]));
        const Lettering l = {46 * u, 2 * v->h - 32 * u, 14 * u, 1.2f * u, 0.1f, fade(QUIET, alpha)};
        // With its own date, as the years may have raced on
        char when[24], caption[96];
        write_year(when, sizeof when, (int)HISTORY[i].year);
        SDL_snprintf(caption, sizeof caption, "%s: %s", when, HISTORY[i].text);
        write(&s->drawing, caption, &l, -1);
    }
}

// ---- Round about: the northern lights, then ice to the horizon

static SDL_FPoint around(const View *const v, const float bearing, const float angle) {
    return (SDL_FPoint){v->w + angle * v->scale * SDL_cosf(bearing), v->h + angle * v->scale * SDL_sinf(bearing)};
}

static void add_aurora(State *const s, const View *const v) {
    enum { CURTAIN = 240 };
    const float solid = ink_x(INK_SOLID, 0) + 0.4f / INK_COUNT, t1 = cycle(v->time / 61), t2 = cycle(v->time / 37), t3 = cycle(v->time / 9.7);
    float glow[CURTAIN + 1], foot[CURTAIN + 1];
    for (int i = 0; i <= CURTAIN; i++) {
        const float a = 2 * PI * (i % CURTAIN) / CURTAIN;
        const float broad = 0.5f + 0.5f * SDL_sinf(2 * a + t1 + 0.9f * SDL_sinf(3 * a - t2)), rays = 0.72f + 0.28f * SDL_sinf(41 * a + 3 * SDL_sinf(5 * a + t2) + t3);
        glow[i] = 0.40f * broad * broad * rays;
        foot[i] = 1.44f - 0.07f * SDL_sinf(3 * a + t2) - 0.03f * SDL_sinf(11 * a - t1);
    }
    static const struct { float up; SDL_FColor color; } ROWS[] = {{-0.05f, {0, 0, 0, 1}}, {0, {0.12f, 1, 0.52f, 1}}, {0.14f, {0.08f, 0.55f, 0.42f, 1}}, {0.46f, {0.16f, 0.06f, 0.26f, 1}}, {0.7f, {0, 0, 0, 1}}};
    for (int j = 0; j + 1 < (int)SDL_arraysize(ROWS); j++)
        for (int i = 0; i < CURTAIN; i++) {
            SDL_Vertex *const q = add_quad(&s->light);
            if (!q) return;
            for (int k = 0; k < 4; k++) {
                const int n = i + k % 2, row = j + k / 2;
                const SDL_FColor c = ROWS[row].color;
                q[k] = (SDL_Vertex){around(v, 2 * PI * n / CURTAIN, foot[n] - ROWS[row].up), {c.r * glow[n], c.g * glow[n], c.b * glow[n], 1}, {solid, 0.5f}};
            }
        }
}

static void add_ice(State *const s, const View *const v) {
    enum { POINTS = 720 };
    static const SDL_FColor EDGE = {0.17f, 0.25f, 0.32f, 1}, NEAR = {0.035f, 0.05f, 0.075f, 1}, RIM = {0.36f, 0.62f, 0.62f, 0.6f};
    const float solid = ink_x(INK_SOLID, 0) + 0.4f / INK_COUNT, beyond = SDL_sqrtf(v->w * v->w + v->h * v->h) / v->scale + 0.2f;
    SDL_FPoint top[POINTS + 1], low[POINTS + 1], out[POINTS + 1];
    for (int i = 0; i <= POINTS; i++) {
        const int n = i % POINTS;
        const float a = 2 * PI * n / POINTS;
        // Pressure ridges: jagged blocks, in clumps
        const float clump = smooth(0.1f, 1, 0.5f + 0.5f * SDL_sinf(5 * a + 2 * SDL_sinf(2 * a)) * SDL_sinf(3 * a + 1));
        const float block = mix(noise(n / 9), noise(n / 9 + 1), (n % 9) / 9.0f) * 0.6f + noise(n / 3 + 5000) * 0.4f;
        const float horizon = PI / 2 - 0.012f - 0.085f * clump * block;
        top[i] = around(v, a, horizon);
        low[i] = around(v, a, horizon + 0.16f);
        out[i] = around(v, a, SDL_max(beyond, 2));
    }
    for (int i = 0; i < POINTS; i++) {
        const SDL_FPoint p[6] = {top[i], top[i + 1], low[i], low[i + 1], out[i], out[i + 1]};
        for (int row = 0; row < 2; row++) {
            SDL_Vertex *const q = add_quad(&s->ground);
            if (!q) return;
            for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){p[row * 2 + k], row * 2 + k < 2 ? EDGE : NEAR, {solid, 0.5f}};
        }
    }
    for (int i = 0; i < POINTS; i++) add_line(&s->ground, top[i], top[i + 1], 1.2f * v->unit, RIM, RIM);
}

// ---- Time

static View get_view(const State *const s, const Frame *const f) {
    static const float START_SECONDS = 5, END_SECONDS = 14, REWIND_SECONDS = 9;
    static const float TURN_SECONDS = 170; // for the sky; the days themselves would be a blur
    const float loop = START_SECONDS + RUN_SECONDS + END_SECONDS + REWIND_SECONDS, t = (float)SDL_fmod(f->time, loop);
    const float back = SDL_clamp((t - loop + REWIND_SECONDS) / REWIND_SECONDS, 0, 1), rewound = back * back * back * (back * (back * 6 - 15) + 10);
    const float run = SDL_clamp(t - START_SECONDS, 0, RUN_SECONDS) * (1 - rewound), step = run / RUN_SECONDS * CLOCK_STEPS;
    const int i = SDL_min((int)step, CLOCK_STEPS - 1);

    View v = {
        .w = f->w / 2.0f, .h = f->h / 2.0f, .unit = SDL_min(f->w, f->h) / 1080.0f, .time = f->time,
        .scale = SDL_min(f->w, f->h) / 2.0f / radians(56), .year = mix(s->years[i], s->years[i + 1], step - i),
        .rate = run > 0 && run < RUN_SECONDS ? (s->years[i + 1] - s->years[i]) * CLOCK_STEPS / RUN_SECONDS : 0,
        .run = SDL_max(t - START_SECONDS, 0) * (1 - rewound),
        .ending = smooth(START_SECONDS + RUN_SECONDS, START_SECONDS + RUN_SECONDS + 1.5f, t) * (1 - smooth(0, 0.08f, back)),
    };
    v.up = get_pole(v.year);
    // Face so that the middle of the pole's circle, in Draco, keeps its bearing but for the turning.
    const Vec middle = direction(radians(270), radians(66.56f));
    const Vec toward = normalize(add(middle, v.up, -dot(middle, v.up))), side = cross(v.up, toward);
    const float turned = 2 * PI * (SDL_min(t, loop - REWIND_SECONDS) * (1 - rewound)) / TURN_SECONDS, c = SDL_cosf(turned), n = SDL_sinf(turned);
    v.across = add(add((Vec){0, 0, 0}, toward, c), side, n);
    v.down = add(add((Vec){0, 0, 0}, toward, -n), side, c);
    return v;
}

// Spends the run's seconds on years, more where a star is marking north.
static void make_clock(State *const s) {
    enum { SAMPLES = 5000 };
    static const float SHOWN_SECONDS = 7.5f, TOO_SHORT = 1.2f;
    float spent[SAMPLES + 1];
    spent[0] = 0;
    for (int i = 0; i < SAMPLES; i++) {
        const float year = mix(FIRST_YEAR, LAST_YEAR, (i + 0.5f) / SAMPLES);
        const Vec pole = get_pole(year);
        float best = 0;
        for (int k = 0; k < POLE_STAR_COUNT; k++)
            best = SDL_max(best, get_merit(POLE_STARS[k].star, SDL_acosf(SDL_clamp(dot(pole, get_star(s, POLE_STARS[k].star, year)), -1, 1))));
        spent[i + 1] = spent[i] + 1 + 1.6f * best + 2.5f * smooth(1000, 1900, year) * (1 - smooth(2100, 2600, year));
    }
    int at_sample = 0;
    for (int i = 0; i <= CLOCK_STEPS; i++) {
        const float want = spent[SAMPLES] * i / CLOCK_STEPS;
        while (at_sample < SAMPLES - 1 && spent[at_sample + 1] < want) at_sample++;
        const float part = (want - spent[at_sample]) / (spent[at_sample + 1] - spent[at_sample]);
        s->years[i] = mix(FIRST_YEAR, LAST_YEAR, SDL_min((at_sample + part) / SAMPLES, 1));
    }
    for (int k = 0; k < POLE_STAR_COUNT; k++) {
        float most = 0;
        s->star_years[k] = LAST_YEAR + 1000; // never, unless
        for (int i = 0; i <= CLOCK_STEPS; i++) {
            const float near = SDL_acosf(SDL_clamp(dot(get_pole(s->years[i]), get_star(s, POLE_STARS[k].star, s->years[i])), -1, 1));
            const float merit = get_merit(POLE_STARS[k].star, near) / (1 + near);
            if (merit > most) {
                most = merit;
                s->star_years[k] = s->years[i];
            } else if (most > 0 && merit <= 0) {
                break; // it has had its turn
            }
        }
    }

    // Each caption stays until the next. If that's too soon to read it, leave it out.
    float next = RUN_SECONDS + 1000;
    for (int i = CAPTIONS - 1; i >= 0; i--) {
        s->caption_starts[i] = s->caption_ends[i] = -1;
        if (HISTORY[i].year < FIRST_YEAR || HISTORY[i].year > LAST_YEAR) continue;
        int k = 0;
        while (k < CLOCK_STEPS && s->years[k] < HISTORY[i].year - 0.5f) k++;
        const float start = RUN_SECONDS * k / CLOCK_STEPS;
        if (next - start < TOO_SHORT) continue;
        s->caption_starts[i] = start;
        s->caption_ends[i] = HISTORY[i].year >= LAST_YEAR - 1 ? next : SDL_min(start + SHOWN_SECONDS, next);
        next = start;
    }
}

static void chart_sky(State *const s) {
    static const float SECOND = 3.14159265358979323846f / 648000;
    for (int i = 0; i < STAR_COUNT; i++) {
        const float ra = radians(STARS_DATA[i].ra), dec = radians(STARS_DATA[i].dec);
        const Vec east = {-SDL_sinf(ra), SDL_cosf(ra), 0}, north = {-SDL_sinf(dec) * SDL_cosf(ra), -SDL_sinf(dec) * SDL_sinf(ra), SDL_cosf(dec)};
        s->stars[i] = direction(ra, dec);
        s->motions[i] = add(add((Vec){0, 0, 0}, east, STAR_MOTIONS[i].east * SECOND), north, STAR_MOTIONS[i].north * SECOND);
    }
    // Figures are drawn between stars, so let them move with those.
    for (int k = 0; k < FIGURE_POINT_COUNT; k++) {
        const Vec d = direction(radians(FIGURE_POINTS[k].ra), radians(FIGURE_POINTS[k].dec));
        float nearest = SDL_cosf(radians(0.2f));
        s->figure_stars[k] = -1;
        for (int i = 0; i < STAR_COUNT; i++) {
            const float near = dot(d, s->stars[i]);
            if (near > nearest) {
                nearest = near;
                s->figure_stars[k] = i;
            }
        }
    }
    for (int j = 0; j <= DOWN; j++)
        for (int i = 0; i <= ACROSS; i++) s->sky[j][i] = direction(2 * PI * (i % ACROSS) / ACROSS, PI / 2 - PI * j / DOWN);
    for (int i = 0; i < PATH_POINTS; i++) s->path[i] = get_pole(path_year(i));
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    static const SDL_FColor NIGHT = {0.010f, 0.016f, 0.042f, 1};
    State *const s = state;
    const View v = get_view(s, f);

    add_milky_way(s, &v);
    add_stars(s, &v);
    add_figures(s, &v);
    add_path(s, &v);
    add_aurora(s, &v);
    add_ice(s, &v);
    add_marks(s, &v);
    add_dates(s, &v);

    SDL_SetRenderDrawColorFloat(f->renderer, NIGHT.r, NIGHT.g, NIGHT.b, 1);
    SDL_RenderClear(f->renderer);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_CLAMP);
    draw_batch(s, f->renderer, s->milky_way, SDL_BLENDMODE_BLEND, &s->milk);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_ADD, &s->light);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->ground);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->drawing);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->milky_way) SDL_DestroyTexture(s->milky_way);
    SDL_free(s->milk.vertices);
    SDL_free(s->light.vertices);
    SDL_free(s->ground.vertices);
    SDL_free(s->drawing.vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static SDL_Texture *make_ink(SDL_Renderer *const renderer) {
    enum { SIZE = 32 };
    SDL_Surface *const image = SDL_CreateSurface(SIZE * INK_COUNT, SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE * INK_COUNT; x++) {
            const float u = (x % SIZE + 0.5f) * 2 / SIZE - 1, w = (y + 0.5f) * 2 / SIZE - 1, r = SDL_sqrtf(u * u + w * w);
            const float alpha[INK_COUNT] = {
                [INK_LINE] = SDL_clamp((1 - SDL_fabsf(u)) * 2.2f, 0, 1),
                [INK_GLOW] = (SDL_expf(-r * r * 9) * 0.9f + SDL_expf(-r * 4.5f) * 0.25f) * SDL_clamp((1 - r) * 4, 0, 1),
                [INK_SOLID] = 1,
            };
            SDL_WriteSurfacePixelFloat(image, x, y, 1, 1, 1, SDL_min(alpha[x / SIZE], 1));
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static SDL_Texture *make_milky_way(SDL_Renderer *const renderer) {
    enum { COLUMNS = 360, REACH = 3 };
    static const float SPREAD = 2; // degrees
    float levels[MILKY_WAY_ROWS][COLUMNS] = {{0}};
    for (int row = 0; row < MILKY_WAY_ROWS; row++) {
        int x = 0;
        for (const char *p = MILKY_WAY[row]; p[0] && p[1]; p += 2)
            for (int n = p[0] - 35; n > 0 && x < COLUMNS; n--, x++) levels[row][x] = (p[1] - 'a') / 5.0f;
    }
    SDL_Surface *const image = SDL_CreateSurface(COLUMNS, MILKY_WAY_ROWS, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < MILKY_WAY_ROWS; y++)
        for (int x = 0; x < COLUMNS; x++) {
            float sum = 0, weight = 0;
            for (int j = -REACH; j <= REACH; j++)
                for (int i = -REACH; i <= REACH; i++) {
                    const float k = SDL_expf(-(i * i + j * j) / (SPREAD * SPREAD));
                    sum += k * levels[SDL_clamp(y + j, 0, MILKY_WAY_ROWS - 1)][(x + i + COLUMNS) % COLUMNS];
                    weight += k;
                }
            SDL_WriteSurfacePixelFloat(image, x, y, 1, 1, 1, SDL_powf(sum / weight, 0.8f));
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    s->ink = make_ink(f->renderer);
    s->milky_way = make_milky_way(f->renderer);
    if (!s->ink || !s->milky_way) {
        quit(s);
        return RESULT_FAILED;
    }
    chart_sky(s);
    make_clock(s);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "polestar",
        .description = "Straight up from the North Pole, as the north star changes",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
