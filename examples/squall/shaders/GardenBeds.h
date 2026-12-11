#ifndef SQUALL_GARDEN_BEDS_H
#define SQUALL_GARDEN_BEDS_H

// The raised planting beds on the deck, for the meshes (Architecture.h) and for the court's contact map: the low
// and the high corner (x, z; m) and the radius of the rounded corners.
#define SQUALL_BED_0_LOW -14.8f, 1.4f
#define SQUALL_BED_0_HIGH -12.1f, 11.8f
#define SQUALL_BED_0_CORNER 0.92f
#define SQUALL_BED_1_LOW -9.05f, -4.4f
#define SQUALL_BED_1_HIGH -7.2f, 0.6f
#define SQUALL_BED_1_CORNER 0.61f
// The contact map of the court (Architecture.cpp, the paving's fourth texture): over a square of SQUALL_CONTACT_SIDE
// metres from SQUALL_CONTACT_ORIGIN (x, z), red the distance from a place on the deck to the nearest thing that
// stands on it and green the distance to the nearest planting (a bed or a palm's well), both over
// SQUALL_CONTACT_REACH metres.
#define SQUALL_CONTACT_ORIGIN -24.0f, -26.0f
#define SQUALL_CONTACT_SIDE 48.0f
#define SQUALL_CONTACT_REACH 0.64f
// The foot of a bed's wall stands this far inside that outline, and the wall ends under the cap at this height.
#define SQUALL_BED_WALL_INSET 0.026f
#define SQUALL_BED_WALL_TOP 0.33f

#endif
