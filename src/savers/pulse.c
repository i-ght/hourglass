// A pulse spreads through a black and white checkerboard, after the animation of "an
// omnidirectional pulse wave on a 2D grid" (photon-sound-wave-...webp). Its shape, speed
// and fading were measured from that.
//
// Distances are in squares, from the middle of the middle square.
#include "hourglass.h"

enum { PIECES = 8 }; // each square is cut into this many, each way, so that it can bend

typedef struct {
    SDL_Vertex *vertices;
    int *indices;
    int vertex_count, index_count, vertex_capacity, index_capacity;
} State;

typedef struct {
    float middle, height; // of the pulse
} Pulse;

typedef struct {
    float x, y, size; // the board's middle, and a square's side, in pixels
} Board;

static Pulse get_pulse(const double time, const float reach) {
    static const float SPEED = 2.1f;  // squares per second
    static const float HEIGHT = 1.75f; // squares, at first
    static const float FADING = 5.25f;
    static const float PUSH = 0.45f; // seconds to burst open
    const float t = (float)SDL_fmod(time, PUSH + reach / SPEED);
    const float push = SDL_min(t / PUSH, 1), since = SDL_max(t - PUSH, 0);
    // Spreading over a wider and wider ring, it weakens.
    return (Pulse){SPEED * since, HEIGHT * push * push * (3 - 2 * push) / SDL_sqrtf(1 + FADING * since)};
}

// Where a point of the board has been moved to. All motion is straight in or out.
static SDL_FPoint place(const Board *const b, const Pulse *const p, const float x, const float y) {
    static const float WIDTH = 1.5f;
    const float far = SDL_sqrtf(x * x + y * y), s = (far - p->middle) / WIDTH;
    const float moved = SDL_max(far + p->height * s * SDL_expf((1 - s * s) / 2), 0); // it can't pass the middle
    const float k = b->size * (far > 1e-4f ? moved / far : 1);
    return (SDL_FPoint){b->x + x * k, b->y + y * k};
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

static void add_quad(State *const s, const int a, const int b, const int c, const int d) {
    const int quad[6] = {a, b, c, c, b, d};
    for (int i = 0; i < 6; i++) s->indices[s->index_count++] = quad[i];
}

static void add_square(State *const s, const Board *const b, const Pulse *const p, const int column, const int row) {
    enum { SIDE = PIECES + 1, EDGE = PIECES * 4 };
    if (reserve(s, SIDE * SIDE + EDGE, (PIECES * PIECES + EDGE) * 6) != RESULT_OK) return;

    SDL_FPoint points[SIDE * SIDE];
    for (int i = 0; i < SIDE * SIDE; i++)
        points[i] = place(b, p, column - 0.5f + (float)(i % SIDE) / PIECES, row - 0.5f + (float)(i / SIDE) / PIECES);

    // Its edge, clockwise, gets a fringe a pixel wide that fades out: half in, half out.
    int edge[EDGE];
    for (int i = 0; i < PIECES; i++) {
        edge[i] = i;
        edge[PIECES + i] = i * SIDE + PIECES;
        edge[2 * PIECES + i] = SIDE * SIDE - 1 - i;
        edge[3 * PIECES + i] = (PIECES - i) * SIDE;
    }
    SDL_FPoint out[EDGE];
    for (int i = 0; i < EDGE; i++) {
        const SDL_FPoint before = points[edge[(i + EDGE - 1) % EDGE]], after = points[edge[(i + 1) % EDGE]];
        const float dx = after.x - before.x, dy = after.y - before.y, length = SDL_sqrtf(dx * dx + dy * dy);
        const float half = SDL_min(0.5f, length / 4) / SDL_max(length, 1e-4f);
        out[i] = (SDL_FPoint){dy * half, -dx * half};
    }

    const int first = s->vertex_count;
    for (int i = 0; i < SIDE * SIDE; i++) s->vertices[s->vertex_count++] = (SDL_Vertex){points[i], {0, 0, 0, 1}, {0, 0}};
    for (int i = 0; i < EDGE; i++) {
        SDL_FPoint *const in = &s->vertices[first + edge[i]].position;
        const SDL_FPoint at = *in;
        *in = (SDL_FPoint){at.x - out[i].x, at.y - out[i].y};
        s->vertices[s->vertex_count++] = (SDL_Vertex){{at.x + out[i].x, at.y + out[i].y}, {0, 0, 0, 0}, {0, 0}};
    }
    for (int i = 0; i < PIECES * PIECES; i++) {
        const int at = first + i / PIECES * SIDE + i % PIECES;
        add_quad(s, at, at + 1, at + SIDE, at + SIDE + 1);
    }
    for (int i = 0; i < EDGE; i++) {
        const int next = (i + 1) % EDGE;
        add_quad(s, first + edge[i], first + edge[next], first + SIDE * SIDE + i, first + SIDE * SIDE + next);
    }
}

static void draw(void *const state, const Frame *const f) {
    static const float ROWS = 20; // on the screen's shorter side, as in the animation
    State *const s = state;
    const Board board = {f->w / 2.0f, f->h / 2.0f, SDL_min(f->w, f->h) / ROWS};
    const float across = board.x / board.size, down = board.y / board.size;
    const Pulse pulse = get_pulse(f->time, SDL_sqrtf(across * across + down * down) + 5.5f);

    const int columns = (int)across + 3, rows = (int)down + 3; // each way; some are pushed in from outside
    s->vertex_count = s->index_count = 0;
    for (int row = -rows; row <= rows; row++)
        for (int column = -columns; column <= columns; column++)
            if ((row + column) % 2 == 0) add_square(s, &board, &pulse, column, row);

    SDL_SetRenderDrawColorFloat(f->renderer, 1, 1, 1, 1);
    SDL_RenderClear(f->renderer);
    SDL_SetRenderDrawBlendMode(f->renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(f->renderer, NULL, s->vertices, s->vertex_count, s->indices, s->index_count);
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
        .name = "pulse",
        .description = "A wave spreads through a checkerboard",
        .init = init,
        .draw = draw,
        .quit = quit,
    };
    static SaverNode node = {.saver = &saver};
    saver_register(&node);
}
