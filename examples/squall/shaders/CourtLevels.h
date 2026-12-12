#ifndef SQUALL_COURT_LEVELS_H
#define SQUALL_COURT_LEVELS_H

// The court's floor levels, one description for the meshes, the physics and the shaders: C++ includes it through
// Court.h (or as "shaders/CourtLevels.h"), a shader as "CourtLevels.h". Metres, y up, +x east, +z north; the bar
// pavilion stands at the south end.
//
//   D  the pool deck      y  0.00   x -18 .. 21, z -12.5 .. 14.5, and the bay that reaches into the terrace
//   T  the bar terrace    y +0.39   south of z = -12.5 between x -22.94 and 22.94, less the bay (3 risers)
//   N  the north terrace  y +0.65   x -13 .. 13, z 14.5 .. 21.94 (5 risers)
//      the garden         y -2.25   everything outside the court's outline
//
// The bay: around the pool's round end the deck reaches south into the terrace. For |x| < 6.2 and z < -4, with r
// the distance from (0, -4), the floor is the deck up to r = 9.50, then two treads (+0.13 to r = 9.86, +0.26 to
// r = 10.22) and the terrace beyond: three curved risers that face the pool (flight F1). This rule holds north of
// z = -12.5 too, where the arcs run out into the planters' faces at x = -6.2 and 6.2.
//
// The straight flights are recessed into the upper level, their first riser on the upper level's edge line:
//   F2  deck to terrace  x -15 .. -11    risers at z = -12.50, -12.86, -13.22
//   F3  deck to terrace  x  11 .. 16.5   risers at z = -12.50, -12.86, -13.22
//   F6  deck to north    x -3.5 .. 3.5   risers at z = 14.50, 14.86, 15.22, 15.58, 15.94
//
// A point on a riser's line, on a level's edge or on a flight's cheek belongs to one of the two floors beside it
// (the lower one on a riser, as far as a float can tell): ask for the floor at the middle of a tread, not on a line.

// The floors (y, m).
#define SQUALL_LEVEL_DECK 0.0f
#define SQUALL_LEVEL_TERRACE 0.39f
#define SQUALL_LEVEL_NORTH 0.65f
#define SQUALL_LEVEL_GARDEN -2.25f
// Every step of the court: the riser's height and the tread's depth.
#define SQUALL_STEP_RISE 0.13f
#define SQUALL_STEP_TREAD 0.36f
// The risers of a flight up to the terrace and up to the north terrace.
#define SQUALL_TERRACE_RISERS 3
#define SQUALL_NORTH_RISERS 5

// The outline's lines: the court ends at z = SOUTH and NORTH; the terrace is HALF_WIDTH wide to both sides of
// x = 0 and ends at z = TERRACE_EDGE, where the deck begins; the deck lies between x = DECK_WEST and DECK_EAST and
// ends at z = DECK_NORTH, where the north terrace begins, NORTH_HALF_WIDTH wide to both sides.
#define SQUALL_COURT_SOUTH -24.94f
#define SQUALL_COURT_NORTH 21.94f
#define SQUALL_TERRACE_HALF_WIDTH 22.94f
#define SQUALL_TERRACE_EDGE -12.5f
#define SQUALL_DECK_WEST -18.0f
#define SQUALL_DECK_EAST 21.0f
#define SQUALL_DECK_NORTH 14.5f
#define SQUALL_NORTH_HALF_WIDTH 13.0f

// The bay: its centre (the pool's round end, x and z), half its width and the radius of its first riser.
#define SQUALL_BAY_CENTRE 0.0f, -4.0f
#define SQUALL_BAY_HALF_WIDTH 6.2f
#define SQUALL_BAY_RADIUS 9.5f
// The straight flights' cheeks (x).
#define SQUALL_F2_WEST -15.0f
#define SQUALL_F2_EAST -11.0f
#define SQUALL_F3_WEST 11.0f
#define SQUALL_F3_EAST 16.5f
#define SQUALL_F6_HALF_WIDTH 3.5f

#ifdef __cplusplus
#include <glm/vec2.hpp>

#include <cmath>

namespace squall {
#define SQUALL_LEVELS_FN inline
#define SQUALL_LEVELS_XZ glm::vec2
#define SQUALL_LEVELS_ABS(v) std::abs(v)
#define SQUALL_LEVELS_SQRT(v) std::sqrt(v)
#else
#define SQUALL_LEVELS_FN
#define SQUALL_LEVELS_XZ float2
#define SQUALL_LEVELS_ABS(v) abs(v)
#define SQUALL_LEVELS_SQRT(v) sqrt(v)
#endif

// The floor of a flight `into` metres behind the line of its first riser (toward the upper level): the lower
// floor up to that line, a tread higher after each of its `risers` risers and the upper floor behind the last.
SQUALL_LEVELS_FN float squallFlight(float into, int risers, float lower, float upper) {
    float height = lower;
    for (int k = 0; k < risers; ++k) {
        if (into > SQUALL_STEP_TREAD * float(k)) {
            height = k + 1 < risers ? lower + SQUALL_STEP_RISE * float(k + 1) : upper;
        }
    }
    return height;
}

// The height of the court's floor at a place (x east, z north; m): a level, a tread of a flight or, outside the
// outline, the garden's soil. The pool's basin, the planters and everything else that stands on the floor are not
// in it.
SQUALL_LEVELS_FN float squallFloor(float x, float z) {
    if (z < SQUALL_COURT_SOUTH || z > SQUALL_COURT_NORTH) return SQUALL_LEVEL_GARDEN;
    if (z > SQUALL_DECK_NORTH) {
        if (SQUALL_LEVELS_ABS(x) > SQUALL_NORTH_HALF_WIDTH) return SQUALL_LEVEL_GARDEN;
        if (SQUALL_LEVELS_ABS(x) < SQUALL_F6_HALF_WIDTH) {
            return squallFlight(z - SQUALL_DECK_NORTH, SQUALL_NORTH_RISERS, SQUALL_LEVEL_DECK, SQUALL_LEVEL_NORTH);
        }
        return SQUALL_LEVEL_NORTH;
    }
    const SQUALL_LEVELS_XZ bay = SQUALL_LEVELS_XZ(SQUALL_BAY_CENTRE);
    if (SQUALL_LEVELS_ABS(x - bay.x) < SQUALL_BAY_HALF_WIDTH && z < bay.y) {
        const float r = SQUALL_LEVELS_SQRT((x - bay.x) * (x - bay.x) + (z - bay.y) * (z - bay.y));
        return squallFlight(r - SQUALL_BAY_RADIUS, SQUALL_TERRACE_RISERS, SQUALL_LEVEL_DECK, SQUALL_LEVEL_TERRACE);
    }
    if (SQUALL_LEVELS_ABS(x) > SQUALL_TERRACE_HALF_WIDTH) return SQUALL_LEVEL_GARDEN;
    if (z >= SQUALL_TERRACE_EDGE) {
        if (x >= SQUALL_DECK_WEST && x <= SQUALL_DECK_EAST) return SQUALL_LEVEL_DECK;
        // The terrace's own edge beside the deck is still the court.
        return z == SQUALL_TERRACE_EDGE ? SQUALL_LEVEL_TERRACE : SQUALL_LEVEL_GARDEN;
    }
    if ((x > SQUALL_F2_WEST && x < SQUALL_F2_EAST) || (x > SQUALL_F3_WEST && x < SQUALL_F3_EAST)) {
        return squallFlight(SQUALL_TERRACE_EDGE - z, SQUALL_TERRACE_RISERS, SQUALL_LEVEL_DECK, SQUALL_LEVEL_TERRACE);
    }
    return SQUALL_LEVEL_TERRACE;
}

// The same at a point (x, z).
SQUALL_LEVELS_FN float squallFloor(SQUALL_LEVELS_XZ xz) { return squallFloor(xz.x, xz.y); }

#undef SQUALL_LEVELS_FN
#undef SQUALL_LEVELS_XZ
#undef SQUALL_LEVELS_ABS
#undef SQUALL_LEVELS_SQRT
#ifdef __cplusplus
} // namespace squall
#endif

#endif
