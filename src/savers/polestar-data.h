// How stars and the Earth's axis move over thousands of years; see the .c file.
#pragma once
#include "firmament-data.h"

enum { POLE_STAR_COUNT = 9, POLE_CYCLE_COUNT = 14 };

// Seconds of arc a year, toward greater right ascension and declination
typedef struct {
    float east, north;
} StarMotion;

typedef struct {
    int star; // in STARS_DATA
    const char *name;
} PoleStar;

extern const StarMotion STAR_MOTIONS[STAR_COUNT]; // in the order of STARS_DATA
extern const PoleStar POLE_STARS[POLE_STAR_COUNT]; // bright stars that have been near the pole

// The pole's x and y, in seconds of arc, are sums of powers of time, in centuries since
// 2000, and of waves: a period in centuries, then cosines' sizes in x and y, then sines'.
extern const double POLE_DRIFT[2][4], POLE_CYCLES[POLE_CYCLE_COUNT][5];
