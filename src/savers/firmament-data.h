// Real stars, constellation figures, the Milky Way and lettering; see the .c file.
#pragma once

enum {
    STAR_COUNT = 5044, // everything visible to the naked eye, to magnitude 6
    CONSTELLATION_COUNT = 89,
    FIGURE_POINT_COUNT = 893,
    MILKY_WAY_ROWS = 180,
    GLYPH_COUNT = 95, // from space to ~
};

typedef enum { PEN_DOWN, PEN_UP } Pen;

// Right ascension and declination are in degrees.
typedef struct {
    float ra, dec;
    float magnitude; // less is brighter
    float color;     // B-V: from about -0.3, blue, to 2, red
    const char *name; // or NULL
} StarData;

typedef struct {
    float ra, dec;
    Pen pen; // on the way here
} FigurePoint;

typedef struct {
    const char *name; // as on the chart; empty if it's part of another
    float ra, dec;
    int first_point, point_count;
} ConstellationData;

extern const StarData STARS_DATA[STAR_COUNT]; // brightest first
extern const FigurePoint FIGURE_POINTS[FIGURE_POINT_COUNT];
extern const ConstellationData CONSTELLATIONS[CONSTELLATION_COUNT];
// A row per degree down from the north pole. Pairs of letters: how many degrees of
// right ascension, plus 35, and how bright, from a to f.
extern const char *const MILKY_WAY[MILKY_WAY_ROWS];

// Each glyph is pairs of letters, offsets from R: its left and right edges, then
// points to draw lines through. " R" lifts the pen.
extern const char *const SANS[GLYPH_COUNT], *const SERIF[GLYPH_COUNT];
