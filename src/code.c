// CLI: parses arguments, plays the chosen saver now or when idle.
#include "idle.h"
#include "player.h"
#include "registry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const DEFAULT_SAVER = "hello";

typedef enum { MODE_NOW, MODE_IDLE } Mode;

static void usage(FILE *const out) {
    fprintf(out,
            "usage: hourglass [--idle SECONDS] [saver]   (default: %s)\n\n"
            "  --idle SECONDS  keep running, and play whenever you've been idle that long\n\n"
            "savers:\n",
            DEFAULT_SAVER);
    for (const SaverNode *n = registry_first(); n; n = n->next)
        fprintf(out, "  %-20s  %s\n", n->saver->name, n->saver->description);
}

static int report(const Result result) {
    if (result == RESULT_OK) return 0;
    fprintf(stderr, "hourglass: %s\n", SDL_GetError());
    return 1;
}

static int play(const Saver *const saver) {
    const int code = report(player_run(saver));
    player_quit();
    return code;
}

// 0 if invalid
static int parse_seconds(const char *const text) {
    static const long MAX_IDLE_SECONDS = 7 * 24 * 60 * 60;

    char *end = NULL;
    const long n = strtol(text, &end, 10);
    return end != text && !*end && n > 0 && n <= MAX_IDLE_SECONDS ? (int)n : 0;
}

static int usage_error(void) {
    usage(stderr);
    return 2;
}

int main(const int argc, char **const argv) {
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        usage(stdout);
        return 0;
    }

    const Mode mode = argc > 1 && !strcmp(argv[1], "--idle") ? MODE_IDLE : MODE_NOW;
    const int seconds = mode == MODE_IDLE && argc > 2 ? parse_seconds(argv[2]) : 0;
    if (mode == MODE_IDLE && !seconds) return usage_error();

    const int next = mode == MODE_IDLE ? 3 : 1;
    const Saver *const saver =
        argc > next + 1 ? NULL : registry_find(argc > next ? argv[next] : DEFAULT_SAVER);
    if (!saver) return usage_error();

    return mode == MODE_IDLE ? report(idle_run(seconds, saver, play)) : play(saver);
}
