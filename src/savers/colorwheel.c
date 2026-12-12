// A sun of rainbow rings throws turning rainbow rays over rippling water. The
// colors, the wheel and the horizon were measured from colorwheel.gif.
//
// Bands of color are drawn by looking up a position on the wheel, counted in bands,
// in a strip of palette. That position varies smoothly even where reflections bend,
// so the bands' edges stay sharp. The texture holds strips with ever softer edges,
// for where bands are squeezed: the rays' on top, then the sun's.
#include "hourglass.h"

enum {
    COLORS = 12,
    BAND_TEXELS = 128,
    STRIP = COLORS * BAND_TEXELS, // texture width
    BLURS = 11,                   // each twice as soft as the last
    SUN_BANDS = COLORS + 1,       // the last is clear
    COLUMNS = 144,                // of the water
    ROWS = 170,
    WAVES = 8,
};

static const float PI = 3.14159265358979323846f;

typedef struct {
    SDL_Texture *palette;
    Uint32 sun_pixels[BLURS * STRIP];
    SDL_Vertex *vertices;
    int *indices;
    int quads, capacity;
} State;

typedef struct {
    float w, h;
    float x, y;  // the sun's center, on the horizon
    float sun;   // its radius
    float focus; // pixels per unit of slope, for perspective
} View;

typedef struct {
    float x, y;      // screen
    float ray[2];    // which band of the rays shows here, in each layer of reflection
    float ring[2];   // which band of the sun
    float shade;
} Point;

// ---- Palette

static SDL_FColor get_color(const int band) {
    static const SDL_FColor PALETTE[COLORS] = {
        {0.000f, 0.400f, 0.733f, 1}, {0.000f, 0.667f, 0.800f, 1}, {0.004f, 0.667f, 0.000f, 1},
        {0.533f, 0.780f, 0.067f, 1}, {0.996f, 0.902f, 0.000f, 1}, {1.000f, 0.702f, 0.000f, 1},
        {1.000f, 0.596f, 0.000f, 1}, {0.941f, 0.431f, 0.106f, 1}, {0.902f, 0.173f, 0.192f, 1},
        {0.733f, 0.000f, 0.424f, 1}, {0.396f, 0.000f, 0.667f, 1}, {0.000f, 0.063f, 0.667f, 1},
    };
    return PALETTE[(band % COLORS + COLORS) % COLORS];
}

typedef struct {
    SDL_FColor upto[COLORS + 1]; // the sum of all earlier colors
} Totals;

static Totals add_up(void) {
    Totals t = {.upto = {{0, 0, 0, 1}}};
    for (int i = 0; i < COLORS; i++) {
        const SDL_FColor c = get_color(i), sum = t.upto[i];
        t.upto[i + 1] = (SDL_FColor){sum.r + c.r, sum.g + c.g, sum.b + c.b, 1};
    }
    return t;
}

// The sum of the colors from band 0 to here
static SDL_FColor total(const Totals *const t, const float at) {
    const float laps = SDL_floorf(at / COLORS), rest = at - laps * COLORS;
    const int band = SDL_clamp((int)rest, 0, COLORS - 1);
    const float part = rest - band;
    const SDL_FColor a = t->upto[band], b = t->upto[band + 1], all = t->upto[COLORS];
    return (SDL_FColor){laps * all.r + a.r + (b.r - a.r) * part, laps * all.g + a.g + (b.g - a.g) * part,
                        laps * all.b + a.b + (b.b - a.b) * part, 1};
}

// The average color from one position to another, in bands
static SDL_FColor average(const Totals *const t, const float from, const float to) {
    const SDL_FColor a = total(t, from), b = total(t, to);
    const float size = to - from;
    return (SDL_FColor){SDL_clamp((b.r - a.r) / size, 0, 1), SDL_clamp((b.g - a.g) / size, 0, 1),
                        SDL_clamp((b.b - a.b) / size, 0, 1), 1};
}

static Uint32 pack(const SDL_FColor c) {
    const Uint8 bytes[4] = {(Uint8)(c.r * 255 + 0.5f), (Uint8)(c.g * 255 + 0.5f),
                            (Uint8)(c.b * 255 + 0.5f), (Uint8)(c.a * 255 + 0.5f)};
    Uint32 pixel;
    SDL_memcpy(&pixel, bytes, sizeof pixel);
    return pixel;
}

static float get_softness(const int blur) { return SDL_scalbnf(1.0f / BAND_TEXELS, blur); }

// The sun's bands spread outward, so its strips change every frame.
static void update_sun(State *const s, const float spread) {
    const Totals totals = add_up();
    for (int blur = 0; blur < BLURS; blur++) {
        const float half = get_softness(blur) / 2;
        for (int i = 0; i < STRIP; i++) {
            const float at = (i + 0.5f) * SUN_BANDS / STRIP;
            SDL_FColor c = average(&totals, at - half - spread, at + half - spread);
            c.a = SDL_clamp((COLORS - at) / (2 * half) + 0.5f, 0, 1);
            s->sun_pixels[blur * STRIP + i] = pack(c);
        }
    }
    const SDL_Rect area = {0, BLURS, STRIP, BLURS};
    SDL_UpdateTexture(s->palette, &area, s->sun_pixels, STRIP * sizeof *s->sun_pixels);
}

static Result make_palette(State *const s, SDL_Renderer *const renderer) {
    s->palette = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                   STRIP, BLURS * 2);
    if (!s->palette) return RESULT_FAILED;
    SDL_SetTextureBlendMode(s->palette, SDL_BLENDMODE_BLEND);

    const Totals totals = add_up();
    Uint32 strip[STRIP];
    for (int blur = 0; blur < BLURS; blur++) {
        const float half = get_softness(blur) / 2;
        for (int i = 0; i < STRIP; i++) {
            const float at = (i + 0.5f) / BAND_TEXELS;
            strip[i] = pack(average(&totals, at - half, at + half));
        }
        const SDL_Rect row = {0, blur, STRIP, 1};
        if (!SDL_UpdateTexture(s->palette, &row, strip, sizeof strip)) return RESULT_FAILED;
    }
    return RESULT_OK;
}

// ---- Drawing

// Where a strip soft enough for this many bands per pixel is, down the texture
static float get_strip(const float bands_per_pixel) {
    // Near enough log2, from how floats are stored; this is called a lot.
    const float texels = SDL_max(bands_per_pixel, 1e-6f) * BAND_TEXELS;
    Sint32 bits;
    SDL_memcpy(&bits, &texels, sizeof bits);
    const float blur = (float)bits / (1 << 23) - 127;
    return (SDL_clamp(blur, 0, BLURS - 1) + 0.5f) / (2 * BLURS);
}

// Where a position on the sun is along its strip, short of the ends, which join up
static float get_sun_texel(const float ring) {
    return SDL_clamp(ring / SUN_BANDS, 0.5f / STRIP, 1 - 0.5f / STRIP);
}

// Returns the next quad's 4 vertices, or NULL if out of memory.
static SDL_Vertex *add_quad(State *const s) {
    if (s->quads == s->capacity) {
        const int capacity = s->capacity ? s->capacity * 2 : 32768;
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

static void add_sky(State *const s, const View *const view, const float turn) {
    enum { SECTORS = 144, STEPS = 10 };
    const float reach = SDL_sqrtf(view->w * view->w + view->h * view->h);
    const float start = view->sun * 0.9f, grow = SDL_powf(reach / start, 1.0f / STEPS);

    // Turn the mesh with the rays, so that their edges run along its edges.
    float cosines[SECTORS + 1], sines[SECTORS + 1];
    for (int i = 0; i <= SECTORS; i++) {
        const float a = 2 * PI * (i % SECTORS) / SECTORS - turn * PI / 18;
        cosines[i] = SDL_cosf(a);
        sines[i] = SDL_sinf(a);
    }

    for (int i = 0; i < SECTORS; i++) {
        const float *const c = &cosines[i], *const n = &sines[i];
        float near = start;
        for (int step = 0; step < STEPS; step++, near *= grow) {
            const float strip = get_strip(18 / PI / near);
            SDL_Vertex *const v = add_quad(s);
            if (!v) return;
            for (int k = 0; k < 4; k++) {
                const float r = k / 2 ? near * grow : near;
                v[k] = (SDL_Vertex){
                    .position = {view->x + r * c[k % 2], view->y - r * n[k % 2]},
                    .color = {1, 1, 1, 1},
                    .tex_coord = {(i + k % 2) * 36.0f / SECTORS / COLORS, strip},
                };
            }
        }
    }

    // All the rays come first, or some would show through at the wedges' edges.
    const float edge = view->sun * SUN_BANDS / COLORS, strip = get_strip(COLORS / view->sun) + 0.5f;
    for (int i = 0; i < SECTORS; i++) {
        const float *const c = &cosines[i], *const n = &sines[i];
        SDL_Vertex *const v = add_quad(s);
        if (!v) return;
        for (int k = 0; k < 4; k++)
            v[k] = (SDL_Vertex){
                .position = {view->x + (k / 2 ? edge : 0) * c[k % 2],
                             view->y - (k / 2 ? edge : 0) * n[k % 2]},
                .color = {1, 1, 1, 1},
                .tex_coord = {get_sun_texel(k / 2 ? SUN_BANDS : 0), strip},
            };
    }
}

// A patch of water: the rays' reflection, then the sun's over it.
static void add_patch(State *const s, const Point *const *const p, const int layer, const float alpha) {
    const float width = SDL_max(SDL_fabsf(p[1]->x - p[0]->x), 0.5f);
    const float height = SDL_max(SDL_fabsf(p[2]->y - p[0]->y), 0.5f);

    // Rays are numbered round a circle of 36; keep corners on the same lap.
    float ray[4], ring[4], nearest = SUN_BANDS;
    for (int k = 0; k < 4; k++) {
        const float lap = SDL_roundf((p[k]->ray[layer] - p[0]->ray[layer]) / 36);
        ray[k] = p[k]->ray[layer] - 36 * lap;
        ring[k] = p[k]->ring[layer];
        nearest = SDL_min(nearest, ring[k]);
    }

    const float across = SDL_max(SDL_fabsf(ray[1] - ray[0]), SDL_fabsf(ray[3] - ray[2])) / width;
    const float down = SDL_max(SDL_fabsf(ray[2] - ray[0]), SDL_fabsf(ray[3] - ray[1])) / height;
    SDL_Vertex *const v = add_quad(s);
    if (!v) return;
    const float strip = get_strip(SDL_max(across, down));
    for (int k = 0; k < 4; k++) {
        const float b = p[k]->shade;
        v[k] = (SDL_Vertex){{p[k]->x, p[k]->y}, {b, b, b, alpha}, {ray[k] / COLORS, strip}};
    }

    if (nearest >= COLORS + 0.5f) return;
    const float ring_across = SDL_max(SDL_fabsf(ring[1] - ring[0]), SDL_fabsf(ring[3] - ring[2])) / width;
    const float ring_down = SDL_max(SDL_fabsf(ring[2] - ring[0]), SDL_fabsf(ring[3] - ring[1])) / height;
    SDL_Vertex *const d = add_quad(s);
    if (!d) return;
    const float sun_strip = get_strip(SDL_max(ring_across, ring_down)) + 0.5f;
    for (int k = 0; k < 4; k++) {
        const float b = p[k]->shade;
        d[k] = (SDL_Vertex){{p[k]->x, p[k]->y}, {b, b, b, alpha},
                            {get_sun_texel(ring[k]), sun_strip}};
    }
}

// ---- Water

typedef struct {
    float kx, kz;    // direction and tightness
    float height;
    float phase;
} Wave;

static void make_waves(Wave *const waves, const double time) {
    // Wavelength and height are in units of our eye's height above the water.
    static const float LENGTHS[WAVES] = {7.5f, 5.2f, 3.9f, 2.9f, 2.1f, 1.45f, 1.05f, 0.75f};
    static const float HEADINGS[WAVES] = {0.35f, -0.7f, 1.0f, -0.25f, 0.65f, -1.1f, 0.15f, 0.9f};
    static const float STEEPNESS = 0.085f;
    static const double SPEED = 0.45;

    for (int i = 0; i < WAVES; i++) {
        const float k = 2 * PI / LENGTHS[i];
        const double turns = time * SPEED * SDL_sqrtf(k) / (2 * PI) + i * 0.37;
        waves[i] = (Wave){
            .kx = k * SDL_sinf(HEADINGS[i]),
            .kz = k * SDL_cosf(HEADINGS[i]),
            .height = STEEPNESS / k * (i < 5 ? 1 : 0.6f),
            .phase = (float)(SDL_fmod(turns, 1) * 2 * PI),
        };
    }
}

// What a surface with this slope reflects: a band of the rays and of the sun
static void reflect(const View *const view, const float *const look, const float slope_x,
                    const float slope_z, const float turn, float *const ray, float *const ring) {
    const float size = 1 / (1 + slope_x * slope_x + slope_z * slope_z);
    const float into = (look[1] - slope_x * look[0] - slope_z * look[2]) * size;
    const float x = look[0] + 2 * into * slope_x, z = look[2] + 2 * into * slope_z;
    const float y = look[1] - 2 * into;
    *ray = SDL_atan2f(y, x) * 18 / PI + turn;

    // Sines, unlike tangents, stay tame for reflections from beside and behind us.
    const float aside = SDL_sqrtf(x * x + y * y), length = SDL_sqrtf(aside * aside + z * z);
    const float sun = view->sun / SDL_sqrtf(view->sun * view->sun + view->focus * view->focus);
    *ring = (z > 0 ? aside / length : 2 - aside / length) / sun * COLORS;
}

static void add_row(const View *const view, const Wave *const waves, const float below,
                    const float turn, Point *const row) {
    const float depth = view->focus / below; // distance, in eye heights
    float height[COLUMNS + 1] = {0}, slope_x[COLUMNS + 1] = {0}, slope_z[COLUMNS + 1] = {0};
    const float left = -view->x / view->focus * depth;
    const float step = view->w / COLUMNS / view->focus * depth;

    for (int i = 0; i < WAVES; i++) {
        const Wave *const w = &waves[i];
        // Waves too small to see at this distance would only shimmer.
        const float tight = SDL_sqrtf(w->kx * w->kx + w->kz * w->kz);
        const float spacing = depth * depth / view->focus; // one pixel down, on the water
        const float fade = 1 / (1 + SDL_powf(tight * spacing * 0.5f, 2));
        const float lift = w->height * fade;

        // Step along the row by turning (c, n) a little each time.
        const float a = w->kx * left + w->kz * depth + w->phase, da = w->kx * step;
        const float dc = SDL_cosf(da), dn = SDL_sinf(da);
        float c = SDL_cosf(a), n = SDL_sinf(a);
        for (int j = 0; j <= COLUMNS; j++) {
            height[j] += lift * n;
            slope_x[j] += lift * w->kx * c;
            slope_z[j] += lift * w->kz * c;
            const float next = c * dc - n * dn;
            n = n * dc + c * dn;
            c = next;
        }
    }

    // Far off, real waves are too small to see. Stand in some that look the same size
    // at any distance.
    const float far = SDL_clamp((depth - 10) / 30, 0, 1);
    for (int i = 0; i < 3 && far > 0; i++) {
        const float across = 34.0f + 23 * i, away = (17.0f - 4 * i) * SDL_logf(depth);
        for (int j = 0; j <= COLUMNS; j++) {
            const float x = (view->w * j / COLUMNS - view->x) / view->focus;
            const float a = across * x * (i % 2 ? -1 : 1) + away + waves[i].phase;
            slope_x[j] += 0.035f * far * SDL_cosf(a);
            slope_z[j] += 0.05f * far * SDL_sinf(a + 1.3f * SDL_sinf(across * 0.31f * x));
        }
    }

    for (int j = 0; j <= COLUMNS; j++) {
        const float look[3] = {left + step * j, height[j] - 1, depth};
        Point *const p = &row[j];
        p->x = view->w * j / COLUMNS;
        p->y = view->y - look[1] * view->focus / depth;
        reflect(view, look, slope_x[j], slope_z[j], turn, &p->ray[0], &p->ring[0]);
        reflect(view, look, slope_x[j] * 0.4f, slope_z[j] * 0.4f, turn, &p->ray[1], &p->ring[1]);

        // Still water seen at a slant mirrors best.
        const float distance = SDL_sqrtf(look[0] * look[0] + look[1] * look[1] + depth * depth);
        const float facing = SDL_clamp(-look[1] / distance, 0, 1);
        p->shade = 0.97f - 0.3f * facing - 0.25f * SDL_clamp(slope_z[j], -0.3f, 0.6f);
        p->shade = SDL_clamp(p->shade, 0, 1);
    }
}

static void add_water(State *const s, const View *const view, const double time, const float turn) {
    static const float SECOND_LAYER = 0.3f; // how much of a calmer reflection shows through

    Wave waves[WAVES];
    make_waves(waves, time);

    Point rows[2][COLUMNS + 1];
    const float first = 0.0015f * view->h, last = (view->h - view->y) * 1.35f;
    // From the horizon toward us, so nearer waves hide farther ones
    for (int i = 0; i <= ROWS; i++) {
        const float t = (float)i / ROWS;
        Point *const now = rows[i % 2], *const before = rows[(i + 1) % 2];
        add_row(view, waves, first + (last - first) * t * (0.2f + 0.8f * t), turn, now);
        for (int j = 0; i == 0 && j <= COLUMNS; j++) now[j].y = view->y;
        for (int j = 0; i > 0 && j < COLUMNS; j++) {
            const Point *const corners[4] = {&before[j], &before[j + 1], &now[j], &now[j + 1]};
            if (SDL_min(before[j].y, now[j].y) > view->h && SDL_min(before[j + 1].y, now[j + 1].y) > view->h)
                continue;
            add_patch(s, corners, 0, 1);
            add_patch(s, corners, 1, SECOND_LAYER);
        }
    }
}

// ---- Saver

static void draw(void *const state, const Frame *const f) {
    // For the colors to come round. The GIF takes 1.8, but filling a screen that
    // flashes fast enough to be a risk for photosensitive people: keep it over 4.
    static const double CYCLE_SECONDS = 15;

    State *const s = state;
    const float smaller = SDL_min(f->w, f->h);
    const View view = {
        .w = f->w, .h = f->h, .x = f->w / 2.0f, .y = f->h * 0.406f,
        .sun = smaller * 0.215f, .focus = smaller * 0.9f,
    };
    const float turn = (float)SDL_fmod(f->time / CYCLE_SECONDS, 1) * COLORS;

    update_sun(s, turn);
    s->quads = 0;
    add_sky(s, &view, turn);
    add_water(s, &view, f->time, turn);

    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_CLAMP);
    SDL_RenderGeometry(f->renderer, s->palette, s->vertices, s->quads * 4, s->indices, s->quads * 6);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
}

static void quit(void *const state) {
    State *const s = state;
    if (s->palette) SDL_DestroyTexture(s->palette);
    SDL_free(s->vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;
    if (make_palette(s, f->renderer) != RESULT_OK) {
        quit(s);
        return RESULT_FAILED;
    }
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "colorwheel",
        .description = "A rainbow sun turns over rippling water",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
