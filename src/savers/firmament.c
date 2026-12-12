// An old star chart folds itself into the night sky.
//
// The chart (celestial_chart.jpg) shows the sky as two discs that touch at one point:
// right ascension 90, on the equator, in the middle of Orion, who is cut in half by
// it. That point is a hinge. Curl each disc into a bowl, close them like a book, and
// they are the celestial sphere, with us inside, looking at Orion made whole.
//
// Distances are in radii of that sphere. The hinge is at the origin, y is up, and z is
// toward us. Each disc is as wide as its bowl is round, so it bends without
// stretching along its meridians.
#include "firmament-data.h"
#include "hourglass.h"

static const float PI = 3.14159265358979323846f;

typedef enum { ARRIVED_NO, ARRIVED_YES } Arrived;
typedef enum { LABEL_HIDDEN, LABEL_PRINTED } Label;

// What to paint with: areas of the ink texture, which is 128 x 64
typedef enum { INK_GLOW, INK_STAR, INK_SPARK, INK_DOT, INK_LINE, INK_SOLID } Ink;

typedef struct {
    SDL_Vertex *vertices;
    int quads, capacity;
} Batch;

typedef struct {
    float x, y, z;
} Vec;

typedef struct {
    SDL_Texture *ink, *milky_way; // the latter's top half is printed, its bottom half real
    Batch paper, milk, drawing, light; // drawn in this order
    int *indices, indexed;
    float drawn[CONSTELLATION_COUNT]; // how much of each figure, 0 to 1
    Label names[CONSTELLATION_COUNT], star_names[STAR_COUNT]; // which have room on the chart
    Label sky_names[STAR_COUNT];                              // and in the sky
} State;

// Everything about one moment
typedef struct {
    float w, h, unit; // half size in pixels; unit = 1 pixel at 1080p
    Vec eye, right, up, ahead;
    float focus;
    float bend;  // 0 flat, 1 a bowl
    float close; // each disc's turn about the hinge, up to a right angle
    float page;  // how much of the sheet of paper is left
    float ink;   // and of the drawings on it
    float night; // how much the print has turned into sky
    Arrived arrived;
    float since; // we arrived, in seconds
    double time;
} View;

typedef struct {
    float x, y, size, angle; // center; height of a capital
    float width;             // of lines, in pixels
    float spacing;           // extra, as a share of size
    SDL_FColor color;
} Lettering;

// ---- Small things

static float smooth(const float from, const float to, const float x) {
    const float t = SDL_clamp((x - from) / (to - from), 0, 1);
    return t * t * t * (t * (t * 6 - 15) + 10);
}

static float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

static SDL_FColor mix_color(const SDL_FColor a, const SDL_FColor b, const float t) {
    return (SDL_FColor){mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), mix(a.a, b.a, t)};
}

static SDL_FColor fade(const SDL_FColor c, const float alpha) {
    return (SDL_FColor){c.r, c.g, c.b, c.a * alpha};
}

static float dot(const Vec a, const Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static Vec cross(const Vec a, const Vec b) {
    return (Vec){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

static Vec add(const Vec a, const Vec b, const float scale) {
    return (Vec){a.x + b.x * scale, a.y + b.y * scale, a.z + b.z * scale};
}

static float radians(const float degrees) { return degrees * PI / 180; }

// Repeatable noise, 0 to 1
static float noise(const int seed) {
    Uint32 n = (Uint32)seed * 2654435769u;
    n = (n ^ (n >> 15)) * 2246822519u;
    return (float)((n ^ (n >> 13)) & 0xFFFFFF) / 0x1000000;
}

// ---- Geometry

// The direction of a place in the sky from the middle of the closed sphere
static Vec sky_direction(const float ra, const float dec) {
    return (Vec){-SDL_sinf(dec), SDL_cosf(dec) * SDL_cosf(ra), -SDL_cosf(dec) * SDL_sinf(ra)};
}

// Where that place is now. from_pole is the angle from the nearer pole, which is
// the disc's center; side is 1 for the northern disc and -1 for the southern.
static Vec place(const View *const v, const float ra, const float from_pole, const float side) {
    const float k = SDL_max(v->bend, 1e-3f);
    const float rim = SDL_sinf(k * PI / 2) / k, radius = SDL_sinf(k * from_pole) / k;
    const float depth = (SDL_cosf(k * from_pole) - SDL_cosf(k * PI / 2)) / k;
    const float x = side * (radius * SDL_sinf(ra) - rim), y = radius * SDL_cosf(ra);
    const float c = SDL_cosf(v->close), s = SDL_sinf(v->close) * side;
    return (Vec){x * c - depth * s, y, -x * s - depth * c};
}

// How brightly the print is lit there: from over our left shoulder
static float shade(const View *const v, const float ra, const float from_pole, const float side) {
    static const Vec LIGHT = {-0.42f, 0.5f, 0.757f};
    const float lean = SDL_sinf(v->bend * from_pole), up = SDL_cosf(v->bend * from_pole);
    const float x = -side * lean * SDL_sinf(ra), y = -lean * SDL_cosf(ra);
    const float c = SDL_cosf(v->close), s = SDL_sinf(v->close) * side;
    const Vec normal = {x * c + up * s, y, -x * s + up * c};
    return SDL_clamp(0.32f + 0.9f * dot(normal, LIGHT), 0.25f, 1.15f);
}

static Vec place_star(const View *const v, const float ra, const float dec) {
    return place(v, ra, PI / 2 - SDL_fabsf(dec), dec >= 0 ? 1 : -1);
}

typedef struct {
    float x, y, depth; // depth is 0 if it's behind us
} Spot;

static Spot project(const View *const v, const Vec p) {
    const Vec d = add(p, v->eye, -1);
    const float depth = dot(d, v->ahead);
    if (depth < 0.08f) return (Spot){0, 0, 0};
    return (Spot){v->w + dot(d, v->right) * v->focus / depth, v->h - dot(d, v->up) * v->focus / depth,
                  depth};
}

static Spot on_page(const View *const v, const float x, const float y) {
    return project(v, (Vec){x, y, 0});
}

// ---- Painting

static SDL_Vertex *add_quad(Batch *const b) {
    if (b->quads == b->capacity) {
        const int capacity = b->capacity ? b->capacity * 2 : 8192;
        SDL_Vertex *const vertices = SDL_realloc(b->vertices, capacity * 4 * sizeof *vertices);
        if (!vertices) return NULL;
        b->vertices = vertices;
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
    if (b->quads)
        SDL_RenderGeometry(renderer, texture, b->vertices, b->quads * 4, s->indices, b->quads * 6);
    b->quads = 0;
}

static SDL_FRect ink_area(const Ink ink) {
    static const SDL_FRect AREAS[] = {
        [INK_GLOW] = {0, 0, 64, 64},    [INK_STAR] = {64, 0, 32, 32}, [INK_SPARK] = {96, 0, 24, 24},
        [INK_DOT] = {64, 32, 16, 16},   [INK_LINE] = {80, 32, 8, 8},  [INK_SOLID] = {92, 36, 1, 1},
    };
    const SDL_FRect a = AREAS[ink];
    return (SDL_FRect){(a.x + 0.5f) / 128, (a.y + 0.5f) / 64, (a.w - 1) / 128, (a.h - 1) / 64};
}

static void add_sprite(const View *const v, Batch *const b, const Ink ink, const float x, const float y,
                       const float half, const SDL_FColor color) {
    if (x < -half || y < -half || x > 2 * v->w + half || y > 2 * v->h + half) return;
    const SDL_FRect a = ink_area(ink);
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{x + (i % 2 ? half : -half), y + (i / 2 ? half : -half)}, color,
                            {a.x + a.w * (i % 2), a.y + a.h * (i / 2)}};
}

static void add_line(const View *const v, Batch *const b, const float ax, const float ay, const float bx,
                     const float by, const float width, const SDL_FColor color) {
    const float dx = bx - ax, dy = by - ay, length = SDL_sqrtf(dx * dx + dy * dy);
    if (length < 1e-3f || color.a < 0.004f) return;
    if (SDL_max(ax, bx) < 0 || SDL_max(ay, by) < 0 || SDL_min(ax, bx) > 2 * v->w ||
        SDL_min(ay, by) > 2 * v->h)
        return;
    const SDL_FRect a = ink_area(INK_LINE);
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    const float half = width / 2 + 0.6f; // the brush has soft edges
    const float nx = -dy / length * half, ny = dx / length * half;
    for (int i = 0; i < 4; i++) {
        const float side = i % 2 ? 1 : -1;
        q[i] = (SDL_Vertex){{(i / 2 ? bx : ax) + side * nx, (i / 2 ? by : ay) + side * ny}, color,
                            {a.x + a.w * (i % 2), a.y + a.h / 2}};
    }
}

static void add_edge(const View *const v, Batch *const b, const Vec from, const Vec to, const float width,
                     const SDL_FColor color) {
    const Spot p = project(v, from), q = project(v, to);
    if (p.depth > 0 && q.depth > 0) add_line(v, b, p.x, p.y, q.x, q.y, width, color);
}

static void page_line(const View *const v, Batch *const b, const float ax, const float ay, const float bx,
                      const float by, const float width, const SDL_FColor color) {
    add_edge(v, b, (Vec){ax, ay, 0}, (Vec){bx, by, 0}, width * v->unit, color);
}

typedef struct {
    float x, y, rx, ry; // on the page
    float from, to;     // in turns
} Arc;

static void page_arc(const View *const v, Batch *const b, const Arc a, const float width,
                     const int dashed, const SDL_FColor color) {
    enum { STEPS = 96 };
    const int steps = SDL_max((int)(STEPS * SDL_fabsf(a.to - a.from)), 8);
    for (int i = 0; i < steps; i += 1 + dashed) {
        const float p = 2 * PI * mix(a.from, a.to, (float)i / steps);
        const float q = 2 * PI * mix(a.from, a.to, (float)(i + 1) / steps);
        page_line(v, b, a.x + a.rx * SDL_cosf(p), a.y + a.ry * SDL_sinf(p), a.x + a.rx * SDL_cosf(q),
                  a.y + a.ry * SDL_sinf(q), width, color);
    }
}

// Fills a wedge of an ellipse.
static void page_fill(const View *const v, Batch *const b, const Arc a, const SDL_FColor color) {
    enum { STEPS = 32 };
    const SDL_FRect area = ink_area(INK_SOLID);
    const Spot middle = on_page(v, a.x, a.y);
    if (middle.depth <= 0 || color.a < 0.004f) return;
    for (int i = 0; i < STEPS; i++) {
        const float p = 2 * PI * mix(a.from, a.to, (float)i / STEPS);
        const float r = 2 * PI * mix(a.from, a.to, (float)(i + 1) / STEPS);
        const Spot c = on_page(v, a.x + a.rx * SDL_cosf(p), a.y + a.ry * SDL_sinf(p));
        const Spot d = on_page(v, a.x + a.rx * SDL_cosf(r), a.y + a.ry * SDL_sinf(r));
        SDL_Vertex *const q = add_quad(b);
        if (!q) return;
        const SDL_FPoint points[4] = {{middle.x, middle.y}, {middle.x, middle.y}, {c.x, c.y}, {d.x, d.y}};
        for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){points[k], color, {area.x, area.y}};
    }
}

static void page_box(const View *const v, Batch *const b, const float x, const float y,
                     const SDL_FColor color) {
    const SDL_FRect a = ink_area(INK_SOLID);
    const Spot p = on_page(v, -x, y), r = on_page(v, x, -y);
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{i % 2 ? r.x : p.x, i / 2 ? r.y : p.y}, color, {a.x, a.y}};
}

// ---- Lettering

static const char *get_glyph(const char *const *const font, const char c) {
    return font[c >= ' ' && c - ' ' < GLYPH_COUNT ? c - ' ' : 0];
}

static float glyph_width(const char *const glyph) { return (float)(glyph[1] - glyph[0]) / 21; }

static float measure(const char *const *const font, const char *const text, const float spacing) {
    float width = 0;
    for (const char *c = text; *c; c++) width += glyph_width(get_glyph(font, *c)) + spacing;
    return width - spacing;
}

// Draws one letter with its left edge at x along the line of writing.
static void add_letter(const View *const v, Batch *const b, const char *const glyph, const Lettering *const l,
                       const float x) {
    const float c = SDL_cosf(l->angle) * l->size, s = SDL_sinf(l->angle) * l->size;
    float px = 0, py = 0;
    Pen pen = PEN_UP;
    for (const char *p = glyph + 2; p[0] && p[1]; p += 2) {
        if (p[0] == ' ' && p[1] == 'R') {
            pen = PEN_UP;
            continue;
        }
        // Capitals run from -12 to 9; center them.
        const float u = x + (float)(p[0] - glyph[0]) / 21, w = (float)(p[1] - 'R' + 1.5f) / 21;
        const float qx = l->x + u * c - w * s, qy = l->y + u * s + w * c;
        if (pen == PEN_DOWN) add_line(v, b, px, py, qx, qy, l->width, l->color);
        px = qx;
        py = qy;
        pen = PEN_DOWN;
    }
}

static void write(const View *const v, Batch *const b, const char *const *const font, const char *const text,
                  const Lettering *const l) {
    if (l->color.a < 0.01f) return;
    const float width = measure(font, text, l->spacing), reach = width * l->size;
    if (l->x < -reach || l->x > 2 * v->w + reach || l->y < -reach || l->y > 2 * v->h + reach) return;
    float x = -width / 2;
    for (const char *c = text; *c; c++) {
        const char *const glyph = get_glyph(font, *c);
        add_letter(v, b, glyph, l, x);
        x += glyph_width(glyph) + l->spacing;
    }
}

// Writes along a circle on the page, centered at an angle clockwise from the top.
// size is in page units.
static void write_round(const View *const v, Batch *const b, const char *const text, const float x,
                        const float y, const float radius, const float angle, const float size,
                        const SDL_FColor color) {
    const float scale = v->focus / v->eye.z, width = measure(SERIF, text, 0.08f) * size;
    float along = -width / 2;
    for (const char *c = text; *c; c++) {
        const char *const glyph = get_glyph(SERIF, *c);
        const float half = glyph_width(glyph) * size / 2, a = angle + (along + half) / radius;
        const Spot p = on_page(v, x + radius * SDL_sinf(a), y + radius * SDL_cosf(a));
        const Lettering l = {p.x, p.y, size * scale, a, 1.1f * v->unit, 0, color};
        add_letter(v, b, glyph, &l, -half / size);
        along += 2 * half + 0.08f * size;
    }
}

static void write_page(const View *const v, Batch *const b, const char *const *const font,
                       const char *const text, const float x, const float y, const float size,
                       const float width, const SDL_FColor color) {
    const Spot p = on_page(v, x, y);
    const Lettering l = {p.x, p.y, size * v->focus / v->eye.z, 0, width * v->unit, 0.1f, color};
    write(v, b, font, text, &l);
}

// ---- The printed page. Its diagrams run, unlike the original's.

static const SDL_FColor NAVY = {0.16f, 0.19f, 0.32f, 1};
static const SDL_FColor CREAM = {0.955f, 0.93f, 0.86f, 1};
static const SDL_FColor YELLOW = {0.95f, 0.83f, 0.36f, 1};
static const SDL_FColor SKY = {0.012f, 0.019f, 0.05f, 1};
static const SDL_FColor SEA = {0.36f, 0.58f, 0.74f, 1};

static void add_globe(const View *const v, Batch *const b, const float x, const float y, const float radius,
                      const float light, const SDL_FColor color) {
    const Arc disc = {x, y, radius, radius, 0, 1};
    page_fill(v, b, disc, fade(color, v->ink));
    // The half away from the light, whose direction is in turns
    const Arc dark = {x, y, radius, radius, light + 0.25f, light + 0.75f};
    page_fill(v, b, dark, fade(NAVY, 0.72f * v->ink));
    page_arc(v, b, disc, 1, 0, fade(NAVY, v->ink));
}

static void add_planets(const View *const v, Batch *const b) {
    static const float YEARS[8] = {0.241f, 0.615f, 1, 1.881f, 11.86f, 29.46f, 84.0f, 164.8f};
    static const float RADII[8] = {0.1f, 0.155f, 0.215f, 0.275f, 0.47f, 0.82f, 1.35f, 1.95f};
    static const char *const NAMES[8] = {"", "", "", "MARS", "JUPITER", "", "", ""};
    static const double YEAR_SECONDS = 5;
    const float x = 0, y = 1.5f;
    const SDL_FColor ink = fade(NAVY, v->ink);

    for (int i = 0; i < 12; i++) {
        const float a = PI * i / 6;
        page_line(v, b, x + 0.06f * SDL_cosf(a), y + 0.06f * SDL_sinf(a), x + 0.47f * SDL_cosf(a),
                  y + 0.47f * SDL_sinf(a), 0.8f, fade(ink, 0.35f));
    }
    page_arc(v, b, (Arc){x, y, 0.37f, 0.37f, 0, 1}, 1, 1, ink);
    for (int i = 0; i < 8; i++) {
        // The outermost fit on the page only beside the sun; the discs cover the rest.
        const float top = 2.06f - y, turn = RADII[i] > top ? SDL_asinf(top / RADII[i]) / (2 * PI) : 0.25f;
        page_arc(v, b, (Arc){x, y, RADII[i], RADII[i], -0.25f, turn}, 1, 0, ink);
        page_arc(v, b, (Arc){x, y, RADII[i], RADII[i], 0.5f - turn, 0.75f}, 1, 0, ink);
        const float a = (float)(SDL_fmod(v->time / YEAR_SECONDS / YEARS[i] + i * 0.29, 1) * 2 * PI);
        const float px = x + RADII[i] * SDL_cosf(a), py = y + RADII[i] * SDL_sinf(a);
        if (py < 2.02f)
            add_globe(v, b, px, py, i < 4 ? 0.016f : 0.032f, a / (2 * PI) + 0.5f, i == 2 ? SEA : YELLOW);
        if (NAMES[i][0]) write_page(v, b, SANS, NAMES[i], x, y - RADII[i] + 0.035f, 0.032f, 0.9f, ink);
    }
    page_fill(v, b, (Arc){x, y, 0.045f, 0.045f, 0, 1}, fade(YELLOW, v->ink));
    page_arc(v, b, (Arc){x, y, 0.045f, 0.045f, 0, 1}, 1, 0, ink);
}

static void add_seasons(const View *const v, Batch *const b) {
    static const char *const NAMES[4] = {"Winter Solstice", "Vernal Equinox", "Summer Solstice", "Autumnal Equinox"};
    static const double YEAR_SECONDS = 24;
    const float x = 0, y = -1.66f, rx = 0.98f, ry = 0.265f;
    const SDL_FColor ink = fade(NAVY, v->ink);

    for (int i = 0; i < 40; i++) {
        const float a = 2 * PI * i / 40, reach = (i % 2 ? 0.2f : 0.28f) * (1 + 0.1f * SDL_sinf((float)SDL_fmod(v->time * 1.3, 2 * PI) + i));
        page_line(v, b, x + 0.06f * SDL_cosf(a), y + 0.06f * SDL_sinf(a), x + reach * SDL_cosf(a),
                  y + reach * SDL_sinf(a) * 0.75f, 1.5f, fade(YELLOW, 0.6f * v->ink));
    }
    page_arc(v, b, (Arc){x, y, rx, ry, 0, 1}, 1.2f, 0, ink);
    for (int i = 0; i < 12; i++) {
        const float a = PI * i / 6;
        for (int k = i % 3 ? 4 : 2; k < 20; k += i % 3 ? 2 : 1) {
            const float n = k / 20.0f, m = (k + 1) / 20.0f;
            page_line(v, b, x + n * rx * SDL_cosf(a), y + n * ry * SDL_sinf(a), x + m * rx * SDL_cosf(a),
                      y + m * ry * SDL_sinf(a), 0.8f, fade(ink, 0.5f));
        }
    }
    page_fill(v, b, (Arc){x, y, 0.05f, 0.05f, 0, 1}, fade(YELLOW, v->ink));
    page_arc(v, b, (Arc){x, y, 0.05f, 0.05f, 0, 1}, 1, 0, ink);

    const float now = (float)SDL_fmod(v->time / YEAR_SECONDS, 1);
    for (int i = 0; i < 5; i++) { // four printed, and one going round
        const float a = 2 * PI * (i < 4 ? i / 4.0f : now);
        const float px = x + rx * SDL_cosf(a), py = y + ry * SDL_sinf(a);
        const float light = SDL_atan2f(y - py, x - px) / (2 * PI), size = i < 4 ? 0.085f : 0.055f;
        add_globe(v, b, px, py, size, light, SEA);
        page_arc(v, b, (Arc){px, py, size * 0.45f, size, 0, 1}, 0.7f, 0, fade(ink, 0.6f));
        page_line(v, b, px - size, py, px + size, py, 0.7f, fade(ink, 0.6f));
    }
    write_page(v, b, SANS, NAMES[0], x + rx - 0.36f, y - 0.045f, 0.04f, 1.1f, ink);
    write_page(v, b, SANS, NAMES[2], x - rx + 0.37f, y - 0.045f, 0.04f, 1.1f, ink);
    write_page(v, b, SANS, NAMES[1], x, y + ry + 0.12f, 0.04f, 1.1f, ink);
    write_page(v, b, SANS, NAMES[3], x, y - ry - 0.115f, 0.04f, 1.1f, ink);
    write_round(v, b, "REVOLUTION OF THE EARTH", x, y - 1.95f, 2.08f, 0, 0.052f, ink);
}

static void add_moon(const View *const v, Batch *const b, const float x) {
    static const double MONTH_SECONDS = 14;
    static const char *const NAMES[4] = {"First Quarter", "New Moon", "Last Quarter", "Full Moon"};
    const float y = -1.62f, radius = 0.27f;
    const SDL_FColor ink = fade(NAVY, v->ink);

    page_arc(v, b, (Arc){x, y, radius, radius, 0, 1}, 1, 1, ink);
    add_globe(v, b, x, y, 0.075f, 0.25f, SEA);
    for (int i = 0; i < 9; i++) {
        const float a = 2 * PI * (i < 8 ? i / 8.0f : (float)SDL_fmod(v->time / MONTH_SECONDS, 1));
        add_globe(v, b, x + radius * SDL_cosf(a), y + radius * SDL_sinf(a), i < 8 ? 0.026f : 0.042f, 0.25f, YELLOW);
    }
    for (int i = -2; i <= 2; i++) {
        page_line(v, b, x + i * 0.1f, y + 0.5f, x + i * 0.1f, y + 0.4f, 1, ink);
        page_line(v, b, x + i * 0.1f, y + 0.4f, x + i * 0.1f - 0.015f, y + 0.43f, 1, ink);
        page_line(v, b, x + i * 0.1f, y + 0.4f, x + i * 0.1f + 0.015f, y + 0.43f, 1, ink);
    }
    write_page(v, b, SANS, NAMES[1], x, y + radius - 0.065f, 0.032f, 0.9f, ink);
    write_page(v, b, SANS, NAMES[3], x, y - radius + 0.065f, 0.032f, 0.9f, ink);
    write_page(v, b, SERIF, "ILLUMINATION OF THE MOON", x, y - 0.4f, 0.045f, 1, ink);
}

static void add_eclipse(const View *const v, Batch *const b, const float x) {
    static const double MONTH_SECONDS = 11;
    const float y = -1.62f, sun = x - 0.4f, earth = x + 0.18f, orbit = 0.15f;
    const SDL_FColor ink = fade(NAVY, v->ink), shadow = fade(NAVY, 0.28f * v->ink);
    const SDL_FRect area = ink_area(INK_SOLID);

    const float a = (float)(SDL_fmod(v->time / MONTH_SECONDS, 1) * 2 * PI);
    const float moon_x = earth + orbit * SDL_cosf(a), moon_y = y + orbit * SDL_sinf(a);
    const float bodies[2][4] = {{earth, y, 0.062f, 0.5f}, {moon_x, moon_y, 0.024f, 0.2f}};
    for (int i = 0; i < 2; i++) { // shadows taper away from the sun
        const float *const o = bodies[i];
        const float tilt = (o[1] - y) / (o[0] - sun);
        const Spot p[4] = {on_page(v, o[0], o[1] + o[2]), on_page(v, o[0], o[1] - o[2]),
                           on_page(v, o[0] + o[3], o[1] + o[3] * tilt + 0.2f * o[2]),
                           on_page(v, o[0] + o[3], o[1] + o[3] * tilt - 0.2f * o[2])};
        SDL_Vertex *const q = add_quad(b);
        if (!q) return;
        for (int k = 0; k < 4; k++) q[k] = (SDL_Vertex){{p[k].x, p[k].y}, shadow, {area.x, area.y}};
    }
    for (int i = -1; i <= 1; i += 2) {
        page_line(v, b, sun, y + i * 0.13f, earth, y + i * 0.062f, 0.8f, fade(ink, 0.6f));
        page_line(v, b, sun, y + i * 0.13f, earth, y - i * 0.062f, 0.8f, fade(ink, 0.35f));
    }
    page_fill(v, b, (Arc){sun, y, 0.13f, 0.13f, 0, 1}, fade(YELLOW, v->ink));
    page_arc(v, b, (Arc){sun, y, 0.13f, 0.13f, 0, 1}, 1, 0, ink);
    page_arc(v, b, (Arc){earth, y, orbit, orbit, 0, 1}, 0.8f, 0, ink);
    add_globe(v, b, earth, y, 0.062f, 0.5f, SEA);
    add_globe(v, b, moon_x, moon_y, 0.024f, 0.5f, YELLOW);
    write_page(v, b, SERIF, "ECLIPSES OF THE SUN AND MOON", x, y - 0.4f, 0.045f, 1, ink);
}

static void add_page(State *const s, const View *const v) {
    static const SDL_FColor AQUA = {0.80f, 0.865f, 0.865f, 1};
    if (v->arrived == ARRIVED_YES) return;
    Batch *const b = &s->paper;
    const SDL_FColor ink = fade(NAVY, v->ink);
    const float scale = v->focus / v->eye.z, wide = SDL_min(v->w / scale - 0.1f, 4.3f), top = 2.1f;

    // The paper darkens into sky, so nothing shows where the closing halves meet.
    const SDL_FRect solid = ink_area(INK_SOLID);
    SDL_Vertex *const q = add_quad(b);
    if (!q) return;
    for (int i = 0; i < 4; i++)
        q[i] = (SDL_Vertex){{i % 2 ? 2 * v->w : 0, i / 2 ? 2 * v->h : 0}, mix_color(SKY, CREAM, v->page),
                            {solid.x, solid.y}};
    if (v->page > 0) page_box(v, b, wide, top, mix_color(SKY, AQUA, v->page));
    if (v->ink <= 0) return;
    for (int i = 0; i < 2; i++) {
        const float x = wide - i * 0.025f, y = top - i * 0.025f, width = i ? 1 : 2.4f;
        page_line(v, b, -x, y, x, y, width, ink);
        page_line(v, b, -x, -y, x, -y, width, ink);
        page_line(v, b, -x, -y, -x, y, width, ink);
        page_line(v, b, x, -y, x, y, width, ink);
    }
    write_page(v, b, SANS, "CELESTIAL CHART", 0, top + 0.12f, 0.1f, 3, ink);

    add_planets(v, b);
    add_seasons(v, b);
    const float aside = (wide + 1.75f) / 2 + 0.15f;
    add_moon(v, b, aside);
    add_eclipse(v, b, -aside);
    write_round(v, b, "NORTHERN HEMISPHERE", -PI / 2, 0, PI / 2 + 0.2f, -0.72f, 0.1f, ink);
    write_round(v, b, "SOUTHERN HEMISPHERE", PI / 2, 0, PI / 2 + 0.2f, 0.72f, 0.1f, ink);
}

// ---- The discs, and the sphere they become

static void add_rims(State *const s, const View *const v) {
    const float alpha = 1 - smooth(0.2f, 0.9f, v->close);
    if (alpha <= 0) return;
    const SDL_FRect area = ink_area(INK_SOLID);
    const SDL_FColor ink = fade(NAVY, alpha);
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 72; i++) {
            const float a = radians(i * 5), next = radians(i * 5 + 5), in = PI / 2, out = PI / 2 + 0.095f;
            const Vec p[4] = {place(v, a, in, side), place(v, next, in, side), place(v, a, out, side),
                              place(v, next, out, side)};
            SDL_Vertex *const q = add_quad(&s->paper);
            if (!q) return;
            for (int k = 0; k < 4; k++) {
                const Spot t = project(v, p[k]);
                q[k] = (SDL_Vertex){{t.x, t.y}, fade(CREAM, alpha), {area.x, area.y}};
            }
            add_edge(v, &s->paper, p[2], p[3], 2.2f * v->unit, ink);
            add_edge(v, &s->paper, place(v, a, out + 0.02f, side), place(v, next, out + 0.02f, side),
                     v->unit, ink);
            add_edge(v, &s->paper, p[0], place(v, a, in + (i % 2 ? 0.012f : 0.024f), side), v->unit, ink);

        }

    // Numbers, away from the hinge where the rims overlap
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 36; i++) {
            if (SDL_abs(i * 10 - 90) < 25) continue;
            char text[8];
            SDL_snprintf(text, sizeof text, "%d", i ? i * 10 : 360);
            const float a = radians(i * 10);
            const Spot n = project(v, place(v, a, PI / 2 + 0.058f, side)), m = project(v, place(v, a, PI / 2, side));
            const float up = SDL_atan2f(n.y - m.y, n.x - m.x) + PI / 2;
            const float angle = SDL_cosf(up) < -0.01f ? up + PI : up;
            const Lettering l = {n.x, n.y, 0.042f * v->focus / n.depth, angle, v->unit, 0.05f, ink};
            write(v, &s->paper, SANS, text, &l);
        }
}

static void add_surface(State *const s, const View *const v) {
    enum { ACROSS = 72, DOWN = 18 };
    static const SDL_FColor PRINT = {0.165f, 0.2f, 0.345f, 1};
    static const SDL_FColor PRINTED_MILK = {0.42f, 0.64f, 0.78f, 0.85f}, MILK = {0.66f, 0.72f, 0.95f, 0.62f};
    const SDL_FRect area = ink_area(INK_SOLID);
    const SDL_FColor color = mix_color(PRINT, SKY, v->night);

    for (int side = -1; side <= 1; side += 2) {
        Spot rows[2][ACROSS + 1];
        float lights[2][ACROSS + 1];
        for (int j = 0; j <= DOWN; j++) {
            Spot *const now = rows[j % 2], *const before = rows[(j + 1) % 2];
            float *const light = lights[j % 2], *const light_before = lights[(j + 1) % 2];
            for (int i = 0; i <= ACROSS; i++) {
                const float ra = radians(i % ACROSS * 5);
                now[i] = project(v, place(v, ra, radians(j * 5), side));
                light[i] = mix(shade(v, ra, radians(j * 5), side), 1, v->night);
            }
            for (int i = 0; j > 0 && i < ACROSS; i++) {
                const Spot p[4] = {before[i], before[i + 1], now[i], now[i + 1]};
                if (SDL_min(SDL_min(p[0].depth, p[1].depth), SDL_min(p[2].depth, p[3].depth)) <= 0) continue;
                SDL_Vertex *const q = add_quad(&s->paper);
                if (!q) return;
                const float lit[4] = {light_before[i], light_before[i + 1], light[i], light[i + 1]};
                for (int k = 0; k < 4; k++) {
                    const SDL_FColor c = {color.r * lit[k], color.g * lit[k], color.b * lit[k], color.a};
                    q[k] = (SDL_Vertex){{p[k].x, p[k].y}, c, {area.x, area.y}};
                }

                for (int real = 0; real < 2; real++) {
                    const SDL_FColor milk = real ? fade(MILK, v->night) : fade(PRINTED_MILK, 1 - v->night);
                    if (milk.a < 0.004f) continue;
                    SDL_Vertex *const m = add_quad(&s->milk);
                    if (!m) return;
                    for (int k = 0; k < 4; k++) {
                        const float from_pole = (j - 1 + k / 2) * 5 / 180.0f;
                        const float down = side > 0 ? from_pole : 1 - from_pole;
                        const SDL_FColor c = {milk.r * lit[k], milk.g * lit[k], milk.b * lit[k], milk.a};
                        m[k] = (SDL_Vertex){{p[k].x, p[k].y}, c,
                                            {(i + k % 2) / (float)ACROSS, (SDL_clamp(down, 0.003f, 0.997f) + real) / 2}};
                    }
                }
            }
        }
    }
}

// A line across the sky, in pieces short enough to bend
static void add_sky_line(const View *const v, Batch *const b, const float ra, const float dec,
                         const float to_ra, const float to_dec, const float width, const SDL_FColor color) {
    // While the discs are open, nothing joins them.
    if ((dec >= 0) != (to_dec >= 0) && v->close < PI / 2 - 0.01f) return;
    add_edge(v, b, place_star(v, ra, dec), place_star(v, to_ra, to_dec), width, color);
}

static void add_grid(State *const s, const View *const v) {
    static const SDL_FColor INK = {0.78f, 0.87f, 0.95f, 1}, GOLD = {1, 0.85f, 0.5f, 1};
    Batch *const b = &s->drawing;
    const SDL_FColor line = fade(INK, mix(0.5f, 0.07f, v->night));
    const float width = v->unit * mix(1, 0.8f, v->night);

    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < 36; i++)
            for (int j = i % 9 ? 2 : 0; j < 18; j++)
                add_edge(v, b, place(v, radians(i * 10), radians(j * 5), side),
                         place(v, radians(i * 10), radians(j * 5 + 5), side), width, line);
        for (int j = 1; j <= 9; j++)
            for (int i = 0; i < 72; i++)
                add_edge(v, b, place(v, radians(i * 5), radians(j * 10), side),
                         place(v, radians(i * 5 + 5), radians(j * 10), side), j == 9 ? width * 1.6f : width, line);
    }

    // The sun's path through the year
    const float tilt = radians(23.44f);
    for (int i = 0; i < 180; i += 1) {
        if (i % 3 == 2) continue;
        float ra[2], dec[2];
        for (int k = 0; k < 2; k++) {
            const float a = radians((i + k) * 2);
            ra[k] = SDL_atan2f(SDL_sinf(a) * SDL_cosf(tilt), SDL_cosf(a));
            dec[k] = SDL_asinf(SDL_sinf(a) * SDL_sinf(tilt));
        }
        add_sky_line(v, b, ra[0], dec[0], ra[1], dec[1], 1.4f * v->unit,
                     mix_color(fade(INK, 0.9f), fade(GOLD, 0.3f), v->night));
    }
}

static SDL_FColor star_color(const float bv) {
    static const SDL_FColor STOPS[5] = {
        {0.62f, 0.74f, 1, 1}, {0.86f, 0.91f, 1, 1}, {1, 0.97f, 0.88f, 1}, {1, 0.82f, 0.6f, 1}, {1, 0.6f, 0.4f, 1}};
    const float t = SDL_clamp((bv + 0.3f) / 2 * 4, 0, 3.999f);
    return mix_color(STOPS[(int)t], STOPS[(int)t + 1], t - (int)t);
}

static void add_printed_star(State *const s, const View *const v, const StarData *const star, const Spot p) {
    static const SDL_FColor WHITE = {0.97f, 0.98f, 1, 1};
    const float alpha = 1 - v->night, u = v->unit * SDL_max(1, v->focus / p.depth / 230);
    if (alpha <= 0.01f) return;
    Batch *const b = &s->drawing;
    if (star->magnitude < 1.5f) add_sprite(v, b, INK_STAR, p.x, p.y, 9 * u, fade(YELLOW, alpha));
    else if (star->magnitude < 2.4f) add_sprite(v, b, INK_DOT, p.x, p.y, 5 * u, fade(YELLOW, alpha));
    else if (star->magnitude < 3.4f) add_sprite(v, b, INK_SPARK, p.x, p.y, 6 * u, fade(WHITE, alpha));
    else if (star->magnitude < 4.5f) add_sprite(v, b, INK_DOT, p.x, p.y, 2.1f * u, fade(WHITE, 0.95f * alpha));
    else if (star->magnitude < 5.1f) add_sprite(v, b, INK_DOT, p.x, p.y, 1.6f * u, fade(WHITE, 0.6f * alpha));
}

static void add_real_star(State *const s, const View *const v, const StarData *const star, const int i, const Spot p) {
    if (v->night <= 0.01f) return;
    const float strength = SDL_powf(10, -0.4f * star->magnitude * 0.55f); // 1 at magnitude 0
    const float rate = 2 + 5 * noise(i);
    const float twinkle = 1 + 0.22f * (float)SDL_sin(v->time * rate + 40 * noise(i + 7777)) *
                                  (float)SDL_sin(v->time * rate * 0.37 + i);
    const float bright = SDL_min(0.34f + 1.9f * strength, 1.35f) * twinkle * v->night;
    const SDL_FColor c = star_color(star->color);
    const float size = (3.9f + 19 * strength) * v->unit;

    Batch *const b = &s->light;
    add_sprite(v, b, INK_GLOW, p.x, p.y, size, (SDL_FColor){c.r * bright, c.g * bright, c.b * bright, 1});
    if (star->magnitude < 2.6f) { // a white heart, and a halo
        const float heart = v->night * twinkle;
        add_sprite(v, b, INK_GLOW, p.x, p.y, size * 0.45f, (SDL_FColor){heart, heart, heart, 1});
        const float halo = 0.2f * strength * v->night;
        add_sprite(v, b, INK_GLOW, p.x, p.y, size * 4, (SDL_FColor){c.r * halo, c.g * halo, c.b * halo, 1});
    }
}

static const float PRINTED_NAME = 9.4f, PRINTED_STAR_NAME = 7; // sizes at 1080p

// Prints each name only if nothing is in its way, constellations first.
static void choose_labels(State *const s) {
    enum { MOST = CONSTELLATION_COUNT + 128 };
    static const float SCALE = 230; // pixels per unit, flat, at 1080p
    const View flat = {.bend = 0, .close = 0};
    SDL_FRect used[MOST];
    int count = 0;

    for (int i = 0; i < CONSTELLATION_COUNT + STAR_COUNT && count < MOST; i++) {
        const int star = i - CONSTELLATION_COUNT;
        const char *const name = star < 0 ? CONSTELLATIONS[i].name : STARS_DATA[star].name;
        if (!name || !name[0] || (star >= 0 && STARS_DATA[star].magnitude > 2.1f)) continue;
        const float ra = star < 0 ? CONSTELLATIONS[i].ra : STARS_DATA[star].ra;
        const float dec = star < 0 ? CONSTELLATIONS[i].dec : STARS_DATA[star].dec;
        const float size = star < 0 ? PRINTED_NAME : PRINTED_STAR_NAME;
        const float width = measure(SANS, name, star < 0 ? 0.14f : 0.05f) * size;
        const Vec p = place_star(&flat, radians(ra), radians(dec));
        const SDL_FRect box = {p.x * SCALE - (star < 0 ? width / 2 : -8) - 2, -p.y * SCALE - size * 0.7f - 1,
                               width + 4, size * 1.4f + 2};

        // Inside its disc, not over the rim
        const float x = SDL_fabsf(p.x) * SCALE - PI / 2 * SCALE, y = SDL_fabsf(p.y) * SCALE;
        const float reach = SDL_fabsf(x) + width * (star < 0 ? 0.5f : 1);
        Label label = reach * reach + y * y < SDL_powf(PI / 2 * SCALE - 2, 2) ? LABEL_PRINTED : LABEL_HIDDEN;
        for (int k = 0; k < count; k++)
            if (SDL_HasRectIntersectionFloat(&box, &used[k])) label = LABEL_HIDDEN;
        if (label == LABEL_PRINTED) used[count++] = box;
        if (star < 0) s->names[i] = label;
        else s->star_names[star] = label;
    }
}

static void choose_sky_labels(State *const s) {
    const float apart = SDL_cosf(radians(3));
    for (int i = 0; i < STAR_COUNT; i++) {
        s->sky_names[i] = STARS_DATA[i].name ? LABEL_PRINTED : LABEL_HIDDEN;
        if (!STARS_DATA[i].name) continue;
        const Vec here = sky_direction(radians(STARS_DATA[i].ra), radians(STARS_DATA[i].dec));
        for (int k = 0; k < i; k++) // brighter ones
            if (s->sky_names[k] == LABEL_PRINTED &&
                dot(here, sky_direction(radians(STARS_DATA[k].ra), radians(STARS_DATA[k].dec))) > apart)
                s->sky_names[i] = LABEL_HIDDEN;
    }
}

static void add_stars(State *const s, const View *const v) {
    static const SDL_FColor NAME = {0.8f, 0.87f, 1, 1};
    for (int i = 0; i < STAR_COUNT; i++) {
        const StarData *const star = &STARS_DATA[i];
        const Spot p = project(v, place_star(v, radians(star->ra), radians(star->dec)));
        if (p.depth <= 0 || p.x < -90 || p.y < -90 || p.x > 2 * v->w + 90 || p.y > 2 * v->h + 90) continue;
        add_printed_star(s, v, star, p);
        add_real_star(s, v, star, i, p);

        if (!star->name) continue;
        const float size = mix(PRINTED_STAR_NAME, 10.5f, v->night) * v->unit;
        const float half = measure(SANS, star->name, 0.05f) * size / 2;
        const float printed = s->star_names[i] == LABEL_PRINTED ? 1 - smooth(0.1f, 0.5f, v->night) : 0;
        const float lit = s->sky_names[i] == LABEL_PRINTED ? 0.55f * smooth(0.5f, 1, v->night) : 0;
        const float shown = v->night > 0.5f ? lit : printed;
        const float clear = mix(8, 12 + SDL_max(0, 1.5f - star->magnitude) * 4, v->night) * v->unit;
        const Lettering l = {p.x + half + clear, p.y + size * 0.6f, size, 0,
                             mix(0.5f, 0.9f, v->night) * v->unit, 0.05f, fade(NAME, shown)};
        write(v, &s->drawing, SANS, star->name, &l);
    }
}

static void add_figures(State *const s, const View *const v) {
    static const SDL_FColor LINE = {0.3f, 0.42f, 0.72f, 1}, NAME = {1, 1, 1, 1}, LIT_NAME = {0.98f, 0.88f, 0.64f, 1};
    for (int i = 0; i < CONSTELLATION_COUNT; i++) {
        const ConstellationData *const c = &CONSTELLATIONS[i];
        const FigurePoint *const points = &FIGURE_POINTS[c->first_point];
        const float done = s->drawn[i] * c->point_count;
        for (int k = 1; k < c->point_count && k < done + 1 && s->drawn[i] > 0; k++) {
            if (points[k].pen == PEN_UP) continue;
            const Vec from = sky_direction(radians(points[k - 1].ra), radians(points[k - 1].dec));
            const Vec to = sky_direction(radians(points[k].ra), radians(points[k].dec));
            const Vec middle = {0, 0, 1};
            const float part = SDL_clamp(done - k + 1, 0, 1);
            const Vec end = {mix(from.x, to.x, part), mix(from.y, to.y, part), mix(from.z, to.z, part)};
            // Stop short of the stars themselves.
            const Vec a = add(from, add(to, from, -1), 0.05f), z = add(end, add(from, end, -1), part < 1 ? 0 : 0.05f);
            const float alpha = v->night;
            add_edge(v, &s->light, add(middle, a, 1), add(middle, z, 1), 5 * v->unit, fade(LINE, 0.28f * alpha));
            add_edge(v, &s->light, add(middle, a, 1), add(middle, z, 1), 1.5f * v->unit, fade(LINE, alpha));
            if (part < 1) { // the pen
                const Spot p = project(v, add(middle, end, 1));
                if (p.depth > 0) add_sprite(v, &s->light, INK_GLOW, p.x, p.y, 14 * v->unit, (SDL_FColor){0.7f, 0.8f, 1, 1});
            }
        }

        const Spot p = project(v, place_star(v, radians(c->ra), radians(c->dec)));
        if (p.depth <= 0 || !c->name[0]) continue;
        const float printed = s->names[i] == LABEL_PRINTED ? 1 - smooth(0.1f, 0.6f, v->night) : 0;
        const float lit = smooth(0.5f, 1, s->drawn[i]) * v->night;
        const Lettering small = {p.x, p.y, PRINTED_NAME * v->unit * SDL_max(1, v->focus / p.depth / 230), 0,
                                 0.9f * v->unit, 0.14f, fade(NAME, printed)};
        write(v, &s->drawing, SANS, c->name, &small);
        const Lettering large = {p.x, p.y, 14.5f * v->unit, 0, 1.5f * v->unit, 0.25f, fade(LIT_NAME, 0.85f * lit)};
        write(v, &s->light, SANS, c->name, &large);
    }
}

// Now and then
static void add_meteor(State *const s, const View *const v) {
    static const double EVERY_SECONDS = 7, LASTS_SECONDS = 0.7;
    if (v->arrived == ARRIVED_NO) return;
    const int which = (int)(v->time / EVERY_SECONDS);
    const double since = v->time - which * EVERY_SECONDS - 3 * noise(which);
    if (since < 0 || since > LASTS_SECONDS) return;

    const float t = (float)(since / LASTS_SECONDS), angle = radians(20 + 50 * noise(which + 99));
    const float x = 2 * v->w * noise(which + 11), y = v->h * noise(which + 22), way = noise(which + 5) > 0.5f ? 1 : -1;
    const float length = 520 * v->unit;
    for (int i = 0; i < 24; i++) {
        const float near = t - i * 0.012f, far = near - 0.012f;
        if (far < 0) break;
        const float glow = (1 - i / 24.0f) * SDL_sinf(t * PI);
        add_line(v, &s->light, x + way * near * length * SDL_cosf(angle), y + near * length * SDL_sinf(angle),
                 x + way * far * length * SDL_cosf(angle), y + far * length * SDL_sinf(angle),
                 (2.4f - i * 0.08f) * v->unit, (SDL_FColor){0.8f, 0.9f, 1, glow});
    }
}

// ---- Time

static View get_view(const Frame *const f) {
    static const double CHART_SECONDS = 14, FOLD_SECONDS = 17, TOUR_SECONDS = 105;
    const double loop = CHART_SECONDS + 2 * FOLD_SECONDS + TOUR_SECONDS;
    const double lap = SDL_floor(f->time / loop), t = f->time - lap * loop - CHART_SECONDS;

    // Fold, look round, unfold.
    const double back = FOLD_SECONDS + TOUR_SECONDS;
    const float fold = t < back ? (float)SDL_clamp(t / FOLD_SECONDS, 0, 1)
                                : (float)(1 - (t - back) / FOLD_SECONDS);
    // Linger on Orion at both ends.
    const float tour = smooth(0.05f, 0.95f, (float)SDL_clamp((t - FOLD_SECONDS) / TOUR_SECONDS, 0, 1));

    View v = {
        .w = f->w / 2.0f, .h = f->h / 2.0f, .unit = SDL_min(f->w, f->h) / 1080.0f,
        .bend = smooth(0, 0.7f, fold),
        .close = smooth(0.18f, 1, fold) * PI / 2,
        .page = 1 - smooth(0.06f, 0.44f, fold),
        .ink = 1 - smooth(0.03f, 0.27f, fold),
        .night = smooth(0.35f, 0.95f, fold),
        .arrived = fold >= 1 ? ARRIVED_YES : ARRIVED_NO,
        .since = (float)SDL_max(t - FOLD_SECONDS, 0),
        .time = f->time,
    };

    // Start far off with a long lens, so that the chart looks flat, and end in the middle.
    const float start = 14, scale = SDL_min(v.h / 2.34f, v.w / 3.45f);
    const float near = smooth(0.1f, 0.97f, fold), distance = SDL_powf(start, 1 - near);
    v.eye = (Vec){0, 0, distance};
    v.focus = distance * scale * SDL_powf(v.h * 1.32f / scale, near);

    // Once round the sky, by way of the north one time and the south the next
    const float ra = PI / 2 + 2 * PI * tour, swing = SDL_sinf(2 * PI * tour);
    const float dec = radians(52) * swing * swing * (SDL_fmod(lap, 2) < 1 ? 1 : -1);
    const float roll = PI / 2 * (1 - smooth(0.45f, 1, fold));
    v.ahead = sky_direction(ra, dec);
    const Vec north = {-SDL_cosf(dec), -SDL_sinf(dec) * SDL_cosf(ra), SDL_sinf(dec) * SDL_sinf(ra)};
    const Vec west = {0, SDL_sinf(ra), SDL_cosf(ra)};
    v.up = add((Vec){0, 0, 0}, north, SDL_cosf(roll));
    v.up = add(v.up, west, SDL_sinf(roll));
    v.right = cross(v.ahead, v.up);
    return v;
}

// Figures near where we're looking draw themselves; the rest undo themselves.
static void update_figures(State *const s, const View *const v, const double dt) {
    static const float SECONDS = 3.5f;
    const float near = mix(0.965f, 0.84f, smooth(4, 12, v->since)); // Orion goes first
    for (int i = 0; i < CONSTELLATION_COUNT; i++) {
        const ConstellationData *const c = &CONSTELLATIONS[i];
        const float facing = dot(v->ahead, sky_direction(radians(c->ra), radians(c->dec)));
        const float step = (float)dt / SECONDS;
        const float change = v->arrived == ARRIVED_YES && facing > near ? step
                             : v->arrived == ARRIVED_NO || facing < 0.72f ? -step : 0;
        s->drawn[i] = SDL_clamp(s->drawn[i] + change, 0, 1);
    }
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    State *const s = state;
    const View v = get_view(f);
    update_figures(s, &v, f->dt);

    add_page(s, &v);
    add_rims(s, &v);
    add_surface(s, &v);
    add_grid(s, &v);
    add_stars(s, &v);
    add_figures(s, &v);
    add_meteor(s, &v);

    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_CLAMP);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->paper);
    draw_batch(s, f->renderer, s->milky_way, SDL_BLENDMODE_BLEND, &s->milk);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_BLEND, &s->drawing);
    draw_batch(s, f->renderer, s->ink, SDL_BLENDMODE_ADD, &s->light);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->ink) SDL_DestroyTexture(s->ink);
    if (s->milky_way) SDL_DestroyTexture(s->milky_way);
    SDL_free(s->paper.vertices);
    SDL_free(s->milk.vertices);
    SDL_free(s->drawing.vertices);
    SDL_free(s->light.vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static SDL_Texture *make_texture(SDL_Renderer *const renderer, const int w, const int h, const Uint8 *const alpha) {
    SDL_Surface *const image = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) SDL_WriteSurfacePixel(image, x, y, 255, 255, 255, alpha[y * w + x]);
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

// How dark the ink is at a point from -1 to 1 across its area
static float shade_ink(const Ink ink, const float x, const float y, const float pixel) {
    const float r = SDL_sqrtf(x * x + y * y), a = SDL_atan2f(y, x);
    switch (ink) {
    case INK_GLOW: return (SDL_expf(-r * r * 9) * 0.9f + SDL_expf(-r * 4.5f) * 0.25f) * SDL_clamp((1 - r) * 4, 0, 1);
    case INK_STAR: return SDL_clamp((mix(0.48f, 0.94f, SDL_powf(0.5f + 0.5f * SDL_cosf(8 * a), 1.4f)) - r) / pixel + 0.5f, 0, 1);
    case INK_SPARK: {
        const float p = SDL_powf(SDL_fabsf(x), 0.55f) + SDL_powf(SDL_fabsf(y), 0.55f);
        return SDL_clamp((0.98f - p) / pixel * 0.9f + 0.5f, 0, 1);
    }
    case INK_DOT: return SDL_clamp((0.85f - r) / pixel + 0.5f, 0, 1);
    case INK_LINE: return SDL_clamp((1 - SDL_fabsf(x)) * 2.2f, 0, 1);
    case INK_SOLID: return 1;
    }
    return 0;
}

static SDL_Texture *make_ink(SDL_Renderer *const renderer) {
    enum { W = 128, H = 64 };
    static const struct { Ink ink; int x, y, size; } AREAS[] = {
        {INK_GLOW, 0, 0, 64}, {INK_STAR, 64, 0, 32}, {INK_SPARK, 96, 0, 24},
        {INK_DOT, 64, 32, 16}, {INK_LINE, 80, 32, 8}, {INK_SOLID, 90, 34, 6},
    };
    Uint8 alpha[W * H] = {0};
    for (int i = 0; i < (int)SDL_arraysize(AREAS); i++)
        for (int y = 0; y < AREAS[i].size; y++)
            for (int x = 0; x < AREAS[i].size; x++) {
                const float size = AREAS[i].size, u = (x + 0.5f) * 2 / size - 1, w = (y + 0.5f) * 2 / size - 1;
                alpha[(AREAS[i].y + y) * W + AREAS[i].x + x] =
                    (Uint8)(255 * SDL_clamp(shade_ink(AREAS[i].ink, u, w, 2 / size), 0, 1));
            }
    return make_texture(renderer, W, H, alpha);
}

static SDL_Texture *make_milky_way(SDL_Renderer *const renderer) {
    enum { COLUMNS = 360, SCALE = 2, W = COLUMNS * SCALE, H = MILKY_WAY_ROWS * SCALE };
    float *const levels = SDL_calloc(COLUMNS * MILKY_WAY_ROWS * 2, sizeof *levels);
    Uint8 *const alpha = SDL_malloc(W * H * 2);
    if (!levels || !alpha) {
        SDL_free(levels);
        SDL_free(alpha);
        return NULL;
    }
    float *const printed = levels, *const real = levels + COLUMNS * MILKY_WAY_ROWS;
    for (int row = 0; row < MILKY_WAY_ROWS; row++) {
        int x = 0;
        for (const char *p = MILKY_WAY[row]; p[0] && p[1]; p += 2)
            for (int n = p[0] - 35; n > 0 && x < COLUMNS; n--, x++) {
                printed[row * COLUMNS + x] = p[1] > 'a';
                real[row * COLUMNS + x] = (p[1] - 'a') / 5.0f;
            }
    }

    // Blur a little, so that it can be enlarged: crisp for print, soft for real.
    for (int y = 0; y < H * 2; y++)
        for (int x = 0; x < W; x++) {
            const float *const from = y < H ? printed : real;
            const float u = (x + 0.5f) / SCALE - 0.5f, w = (y % H + 0.5f) / SCALE - 0.5f, spread = y < H ? 0.9f : 2;
            const int reach = y < H ? 2 : 4, cx = (int)SDL_floorf(u), cy = (int)SDL_floorf(w);
            float sum = 0, weight = 0;
            for (int j = cy - reach; j <= cy + reach + 1; j++)
                for (int i = cx - reach; i <= cx + reach + 1; i++) {
                    const float dx = (i - u) / spread, dy = (j - w) / spread, k = SDL_expf(-(dx * dx + dy * dy));
                    const int row = SDL_clamp(j, 0, MILKY_WAY_ROWS - 1), column = (i + COLUMNS) % COLUMNS;
                    sum += k * from[row * COLUMNS + column];
                    weight += k;
                }
            const float level = sum / weight;
            const float a = y < H ? SDL_clamp((level - 0.42f) * 7, 0, 1) : SDL_powf(level, 0.8f);
            alpha[y * W + x] = (Uint8)(255 * a);
        }
    SDL_Texture *const texture = make_texture(renderer, W, H * 2, alpha);
    SDL_free(levels);
    SDL_free(alpha);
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
    choose_labels(s);
    choose_sky_labels(s);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "firmament",
        .description = "An old star chart folds itself into the night sky",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
