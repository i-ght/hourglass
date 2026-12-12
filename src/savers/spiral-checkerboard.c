// A checkerboard, with stars behind it, twists into the grid of Escher's "Print
// Gallery", then keeps twisting until it is square again.
//
// Work in log-polar coordinates around the center: p = ln(radius), and v = the
// angle with the twist undone. The board's own coordinates are
//     x + iy = exp(u + iv),   u = (1 + c^2) p + h(v),   screen angle = v + c p
// With c = 0 and h = 0 that's a plain board. With c = ln(4) / (pi/2) and h = c v
// it's Escher's: conformal, and 4x bigger after each quarter turn. The board is
// redrawn 4x finer or coarser to suit the space, so it matches itself there and
// the jump is invisible. On the way, h has to fall back within each quarter; that
// fold narrows to nothing as the jump nears 4x, and the two sides meet up.
#include "hourglass.h"

enum {
    COLUMNS = 96, // per quarter turn, the rest follows by symmetry; divisible by 4
    BOARDS = 7,   // board textures, with squares of 4, 8, ... 256 texels
    STARS = 900,
};

static const float PI = 3.14159265358979323846f;
static const float LN4 = 1.38629436f;
static const float QUARTER = 1.57079632679489661923f; // turn

// Quads that share a texture
typedef struct {
    SDL_Texture *texture;
    SDL_Vertex *vertices;
    int quads, capacity;
} Batch;

typedef struct {
    float radius, angle; // radius 1 reaches the screen's corners
    float size, rate, phase;
    SDL_FColor color;
} Star;

typedef struct {
    Batch boards[BOARDS], stars;
    int *indices; // the same for every batch
    int indexed;  // in quads
    Star star[STARS];
} State;

typedef struct {
    float cos_v, sin_v;
    float x, y;   // board position at u = h(v)
    float detail; // log4 of how dense squares are there
} Column;

typedef enum { FOLD_OPEN, FOLD_SHUT } FoldStatus;

typedef struct {
    int first, last; // columns at its edges
    float width;     // radians
} Fold;

typedef struct {
    float sx, sy; // screen, from center
    float x, y;   // board
    float detail; // log4 of the smallest square worth drawing
} Point;

typedef struct {
    float w, h, unit; // half size; unit = 1 pixel at 1080p
} View;

static float ramp(const float lo, const float hi, const float x) {
    const float t = SDL_clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * t * (t * (t * 6 - 15) + 10);
}

static float ramp_slope(const float lo, const float hi, const float x) {
    const float t = SDL_clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return 30 * t * t * (t - 1) * (t - 1) / (hi - lo);
}

static float log4f(const float x) { return SDL_logf(x) / LN4; }

// Returns the next quad's 4 vertices, or NULL if out of memory.
static SDL_Vertex *add_quad(Batch *const b) {
    if (b->quads == b->capacity) {
        const int capacity = b->capacity ? b->capacity * 2 : 1024;
        SDL_Vertex *const v = SDL_realloc(b->vertices, capacity * 4 * sizeof *v);
        if (!v) return NULL;
        b->vertices = v;
        b->capacity = capacity;
    }
    return &b->vertices[b->quads++ * 4];
}

static void draw_batch(State *const s, SDL_Renderer *const renderer, const Batch *const b) {
    if (b->capacity > s->indexed) {
        int *const n = SDL_realloc(s->indices, b->capacity * 6 * sizeof *n);
        if (!n) return;
        const int corner[6] = {0, 1, 2, 2, 1, 3};
        for (int i = s->indexed * 6; i < b->capacity * 6; i++) n[i] = i / 6 * 4 + corner[i % 6];
        s->indices = n;
        s->indexed = b->capacity;
    }
    if (b->quads)
        SDL_RenderGeometry(renderer, b->texture, b->vertices, b->quads * 4, s->indices,
                           b->quads * 6);
}

// How strongly to draw squares of size 4^rank times the smallest. Adds up to 1
// over all sizes.
static float share(const float rank) {
    return ramp(0.4f, 0.6f, rank) - ramp(0.4f, 0.6f, rank - 1);
}

// Draws a patch of the board and its three quarter-turn copies. smallest is the
// size in pixels of rank 0 squares.
static void add_patch(State *const s, const View *const view, const Point *const *const corners,
                      const float smallest) {
    static const SDL_FColor LIGHT = {0.86f, 0.79f, 0.66f, 1};

    float lo = corners[0]->detail, hi = lo;
    for (int i = 1; i < 4; i++) {
        lo = SDL_min(lo, corners[i]->detail);
        hi = SDL_max(hi, corners[i]->detail);
    }

    for (int level = (int)SDL_floorf(lo) + 1; level <= (int)SDL_floorf(hi) + 2; level++) {
        float strength[4], most = 0;
        for (int i = 0; i < 4; i++) {
            strength[i] = share(level - corners[i]->detail);
            most = SDL_max(most, strength[i]);
        }
        if (most < 0.004f) continue;

        // About one texel per pixel keeps edges smooth but sharp.
        const float pixels = smallest * SDL_powf(4, level - (lo + hi) / 2);
        const int board = (int)SDL_clamp(SDL_roundf(log4f(pixels) * 2) - 2, 0, BOARDS - 1);
        const float repeat = SDL_scalbnf(0.5f, -2 * level); // a texture is 2 squares wide

        float px[4], py[4];
        for (int i = 0; i < 4; i++) {
            px[i] = corners[i]->sx;
            py[i] = corners[i]->sy;
        }
        for (int turn = 0; turn < 4; turn++) {
            if (SDL_min(SDL_min(px[0], px[1]), SDL_min(px[2], px[3])) < view->w &&
                SDL_max(SDL_max(px[0], px[1]), SDL_max(px[2], px[3])) > -view->w &&
                SDL_min(SDL_min(py[0], py[1]), SDL_min(py[2], py[3])) < view->h &&
                SDL_max(SDL_max(py[0], py[1]), SDL_max(py[2], py[3])) > -view->h) {
                SDL_Vertex *const v = add_quad(&s->boards[board]);
                if (!v) return;
                for (int i = 0; i < 4; i++)
                    v[i] = (SDL_Vertex){
                        .position = {view->w + px[i], view->h + py[i]},
                        .color = {LIGHT.r * strength[i], LIGHT.g * strength[i],
                                  LIGHT.b * strength[i], 1},
                        // A quarter turn swaps the colors: shift by one square.
                        .tex_coord = {corners[i]->x * repeat + turn % 2 * 0.5f,
                                      corners[i]->y * repeat},
                    };
            }
            for (int i = 0; i < 4; i++) {
                const float x = px[i];
                px[i] = -py[i];
                py[i] = x;
            }
        }
    }
}

static Fold make_columns(Column *const columns, const float twist, const float c) {
    static const float FIRST_V = -0.43f; // off the axes and the fold

    const float fold = SDL_max(SDL_powf(1 - twist, 0.8f), 1e-5f); // width, in quarters
    const float lo = 0.5f - fold / 2, hi = 0.5f + fold / 2;

    // Give the fold about a third of the columns or more. Counts are multiples of
    // 4 so that the inner rings, which skip columns, still hit its edges.
    const float end = FIRST_V + QUARTER;
    const float from = QUARTER * lo, to = SDL_min(QUARTER * hi, end);
    const int inside = (int)(COLUMNS * (0.33f + 0.67f * (to - from) / QUARTER)) / 4 * 4;
    const int left = (int)((COLUMNS - inside) * (from - FIRST_V) / (QUARTER - (to - from))) / 4 * 4;
    const int right = COLUMNS - inside - left;

    for (int j = 0; j <= COLUMNS; j++) {
        const float v = j < left            ? FIRST_V + (from - FIRST_V) * j / left
                        : j < left + inside ? from + (to - from) * (j - left) / inside
                        : right             ? to + (end - to) * (j - left - inside) / right
                                            : end;

        const float q = v / QUARTER - SDL_floorf(v / QUARTER);
        const float h = twist * LN4 * (q - ramp(lo, hi, q));
        const float slope = twist * LN4 * (1 - ramp_slope(lo, hi, q)) / QUARTER;
        const float cv = SDL_cosf(v), sv = SDL_sinf(v), size = SDL_expf(h), a = 1 + c * c;
        const float xv = slope * cv - sv, yv = slope * sv + cv;
        const float xp = a * cv - c * xv, yp = a * sv - c * yv;
        columns[j] = (Column){
            .cos_v = cv, .sin_v = sv, .x = size * cv, .y = size * sv,
            .detail = log4f(size * SDL_sqrtf(SDL_max(xv * xv + xp * xp, yv * yv + yp * yp))),
        };
    }

    // The last column is the first, a quarter turn on. Any rounding would show.
    const Column *const first = &columns[0];
    columns[COLUMNS] = (Column){
        .cos_v = -first->sin_v, .sin_v = first->cos_v, .x = -first->y, .y = first->x,
        .detail = first->detail,
    };

    return (Fold){.first = left, .last = left + inside, .width = to - from};
}

// How many columns to step over, p = ln(radius / outer) from the center
static int get_stride(const float p) { return p > -1 ? 1 : p > -2.2f ? 2 : 4; }

static void add_board(State *const s, const View *const view, const float outer, const float t) {
    static const float INNER_RADIUS = 2; // pixels
    static const float SQUARE = 90;      // size at the start, in 1080ths of the screen
    static const float TURNS = 2;        // quarter turns gained per loop; even, or colors swap
    static const float ZOOMS = 2;        // powers of 4 zoomed per loop; whole number

    const float twist = ramp(0.02f, 0.48f, t) * (1 - ramp(0.52f, 0.98f, t));
    const float c = twist * LN4 / QUARTER;
    // First the middle winds up; then the outside follows it round.
    const float turn = t < 0.5f ? 0 : -TURNS * QUARTER * (1 - twist);
    const float zoom = ZOOMS * LN4 * ramp(0, 1, t);

    Column columns[COLUMNS + 1];
    const Fold fold = make_columns(columns, twist, c);
    const float middle_x = SDL_cosf(QUARTER / 2), middle_y = SDL_sinf(QUARTER / 2);

    Point line[2][COLUMNS + 1];
    Point *now = line[0], *before = line[1];

    // Rings from the outside in. Smaller rings need fewer points.
    for (float radius = outer, p = 0; radius > INNER_RADIUS; radius = outer * SDL_expf(p)) {
        const int stride = get_stride(p);
        const float angle = c * p + turn;
        // Squares are even at first, smaller toward the middle when twisted.
        const float flat = SQUARE / 4 * view->unit;
        const float nested = SDL_max(0.03f * radius, 2.5f * view->unit);
        const float smallest = flat * SDL_powf(nested / flat, twist);
        const float scale = SDL_expf((1 + c * c) * p - zoom) * outer / (SQUARE * view->unit);
        const float detail = log4f(smallest * scale / radius);
        const float ct = radius * SDL_cosf(angle), st = radius * SDL_sinf(angle);

        for (int j = 0; j <= COLUMNS; j += stride) {
            const Column *const k = &columns[j];
            // A fold thinner than a pixel would show as dots, so shut it.
            const FoldStatus status =
                j >= fold.first && j <= fold.last && fold.width * radius < 1.5f ? FOLD_SHUT : FOLD_OPEN;
            const float x = status == FOLD_SHUT ? middle_x : k->cos_v;
            const float y = status == FOLD_SHUT ? middle_y : k->sin_v;
            now[j] = (Point){
                .sx = x * ct - y * st,
                .sy = y * ct + x * st,
                .x = k->x * scale,
                .y = k->y * scale,
                .detail = k->detail + detail,
            };
        }
        // Where the next ring in has half the points, merge pairs so no cracks show.
        const float next = p - stride * QUARTER / COLUMNS;
        for (int j = stride; get_stride(next) > stride && j < COLUMNS; j += 2 * stride)
            now[j] = now[j - stride];

        for (int j = 0; p < 0 && j < COLUMNS; j += stride) {
            const Point *const corners[4] = {&before[j], &before[j + stride], &now[j],
                                             &now[j + stride]};
            add_patch(s, view, corners, smallest);
        }

        Point *const swap = now;
        now = before;
        before = swap;
        p = next;
    }
}

static void add_stars(State *const s, const View *const view, const float outer,
                      const double time) {
    static const double STAR_TURN_SECONDS = 600;

    const float turn = (float)(SDL_fmod(time / STAR_TURN_SECONDS, 1) * 2 * PI);
    for (int i = 0; i < STARS; i++) {
        const Star *const star = &s->star[i];
        const float wave = 0.5f + 0.5f * (float)SDL_sin(time * star->rate + star->phase);
        const float glow = 0.25f + 0.75f * wave * wave * wave; // mostly dim, with flashes
        const float half = star->size * view->unit * (0.6f + 0.4f * glow);
        const float x = view->w + outer * star->radius * SDL_cosf(star->angle + turn);
        const float y = view->h + outer * star->radius * SDL_sinf(star->angle + turn);

        SDL_Vertex *const v = add_quad(&s->stars);
        if (!v) return;
        for (int k = 0; k < 4; k++)
            v[k] = (SDL_Vertex){
                .position = {x + (k % 2 ? half : -half), y + (k / 2 ? half : -half)},
                .color = {star->color.r * glow, star->color.g * glow, star->color.b * glow, 1},
                .tex_coord = {k % 2, k / 2},
            };
    }
}

static void draw(void *const state, const Frame *const f) {
    static const double LOOP_SECONDS = 40;
    static const SDL_FColor NIGHT = {0.02f, 0.025f, 0.09f, 1};

    State *const s = state;
    const View view = {f->w / 2.0f, f->h / 2.0f, SDL_min(f->w, f->h) / 1080.0f};
    const float outer = SDL_sqrtf(view.w * view.w + view.h * view.h);

    for (int i = 0; i < BOARDS; i++) s->boards[i].quads = 0;
    s->stars.quads = 0;
    add_board(s, &view, outer, (float)(SDL_fmod(f->time, LOOP_SECONDS) / LOOP_SECONDS));
    add_stars(s, &view, outer, f->time);

    SDL_SetRenderDrawColorFloat(f->renderer, NIGHT.r, NIGHT.g, NIGHT.b, 1);
    SDL_RenderClear(f->renderer);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_WRAP, SDL_TEXTURE_ADDRESS_WRAP);
    for (int i = 0; i < BOARDS; i++) draw_batch(s, f->renderer, &s->boards[i]);
    SDL_SetRenderTextureAddressMode(f->renderer, SDL_TEXTURE_ADDRESS_AUTO, SDL_TEXTURE_ADDRESS_AUTO);
    draw_batch(s, f->renderer, &s->stars);
}

static void quit(void *const state) {
    State *const s = state;
    for (int i = 0; i < BOARDS; i++) {
        if (s->boards[i].texture) SDL_DestroyTexture(s->boards[i].texture);
        SDL_free(s->boards[i].vertices);
    }
    if (s->stars.texture) SDL_DestroyTexture(s->stars.texture);
    SDL_free(s->stars.vertices);
    SDL_free(s->indices);
    SDL_free(s);
}

// Grayscale, size x size, with each texel's brightness (0 to 1) from shade().
static SDL_Texture *make_texture(SDL_Renderer *const renderer, const int size,
                                 float (*const shade)(const int x, const int y, const int size)) {
    SDL_Surface *const image = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32);
    if (!image) return NULL;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float b = shade(x, y, size);
            SDL_WriteSurfacePixelFloat(image, x, y, b, b, b, 1);
        }
    SDL_Texture *const texture = SDL_CreateTextureFromSurface(renderer, image);
    SDL_DestroySurface(image);
    return texture;
}

static float shade_board(const int x, const int y, const int size) {
    return (x * 2 / size + y * 2 / size) % 2 ? 0 : 1;
}

// A bright core with four thin spikes
static float shade_star(const int x, const int y, const int size) {
    const float dx = SDL_fabsf((x + 0.5f) * 2 / size - 1), dy = SDL_fabsf((y + 0.5f) * 2 / size - 1);
    const float core = SDL_expf(-(dx * dx + dy * dy) * 60);
    const float across = SDL_expf(-dy * 40) * (1 - dx) * (1 - dx) * (1 - dx);
    const float down = SDL_expf(-dx * 40) * (1 - dy) * (1 - dy) * (1 - dy);
    const float edge = ramp(0, 0.15f, 1 - SDL_max(dx, dy));
    return SDL_min(core + 0.7f * (across + down), 1.0f) * edge;
}

static void scatter_stars(State *const s) {
    const SDL_FColor colors[4] = {
        {1, 1, 1, 1}, {0.65f, 0.8f, 1, 1}, {1, 0.85f, 0.55f, 1}, {1, 0.7f, 0.85f, 1}};
    Uint64 seed = SDL_GetPerformanceCounter();
    for (int i = 0; i < STARS; i++) {
        const float big = SDL_randf_r(&seed);
        s->star[i] = (Star){
            .radius = SDL_sqrtf(SDL_randf_r(&seed)), // even over the area
            .angle = SDL_randf_r(&seed) * 2 * PI,
            .size = 9 + 60 * big * big * big * big * big * big,
            .rate = 0.6f + 2.4f * SDL_randf_r(&seed),
            .phase = SDL_randf_r(&seed) * 2 * PI,
            .color = colors[SDL_rand_r(&seed, 4)],
        };
    }
}

static Result init(void **const state, const Frame *const f) {
    State *const s = SDL_calloc(1, sizeof *s);
    if (!s) return RESULT_FAILED;

    s->stars.texture = make_texture(f->renderer, 64, shade_star);
    Result result = s->stars.texture ? RESULT_OK : RESULT_FAILED;
    for (int i = 0; i < BOARDS && result == RESULT_OK; i++) {
        s->boards[i].texture = make_texture(f->renderer, 8 << i, shade_board);
        if (!s->boards[i].texture) result = RESULT_FAILED;
        else SDL_SetTextureBlendMode(s->boards[i].texture, SDL_BLENDMODE_ADD);
    }
    if (result != RESULT_OK) {
        quit(s);
        return result;
    }

    // Stars are drawn last but fade out over light squares, so they look behind.
    const SDL_BlendMode behind = SDL_ComposeCustomBlendMode(
        SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
        SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
    if (!SDL_SetTextureBlendMode(s->stars.texture, behind))
        SDL_SetTextureBlendMode(s->stars.texture, SDL_BLENDMODE_ADD);

    scatter_stars(s);
    *state = s;
    return RESULT_OK;
}

__attribute__((constructor)) static void add_saver(void) {
    static const Saver saver = {
        .name = "spiral-checkerboard",
        .description = "A starry checkerboard twists into Escher's Print Gallery and back",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
