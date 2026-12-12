#pragma once

// The court's plan in one place: its outline and floor levels, the flights of steps, the planters with their
// hedges, the piers, the lanterns and the pots, and the static solids that the floats' physics collides with. The
// modules that build the meshes, plant the planters, place the props and make the physics bodies all read it, so
// that none of them keeps a copy of a coordinate.
//
// Metres, y up, +x east, +z north; the bar pavilion stands at the south end. A place on the plan is (x, z) in a
// vec2. The levels and the floor's height are in shaders/CourtLevels.h, which the shaders read too.
//
// Where this file leaves the plan's tables (small shifts to resolve collisions, and what the plan left open):
// - Planter E0 runs south to the court's corner (z -24.94, as W1 does on the west). The plan's table ends it at
//   z -23.74, which leaves the corner square between S2 and E0 without a wall or a hedge.
// - Hedge runs stand on their planters' middle lines, 0.15 m in from an end that is not joined to another run.
//   Where two runs meet, one ends flush against the other's side, so that no run overlaps another. The row of WD
//   stands at the planter's back (x -17.45). ED's hedge has a gap where its bastion's palms stand (z -5.2 .. -2.0).
// - The piers stand on the upper floor in the corner of a flight's cheek line and the line of its top riser. At F2
//   and F3 they stand on the planters' walls there, 15 mm proud of the walls' faces (so each is 0.015 m nearer the
//   flight's middle than the cheek's line and 0.045 m farther south than the top riser's: its south face stands
//   15 mm proud of the south face of TW and TE). At F6 they stand flush with both lines on the terrace beside the
//   top step, 0.34 m north of NFW's and NFE's ends; a short wall of NFW's and NFE's build (kWalls) closes that gap.
// - The pergola's south row of posts stands at z 16.55, not 16.3: behind the course of stones at the head of F6
//   (which is as deep as the piers, to z 16.39), not on its back joint.
// - A parapet of the planters' build (kWalls) closes the terrace's edge behind the pavilion, between S1 and S2.
// - The two lanterns at the bar stand at the feet of the two middle columns of its front (x -3 and 2), in front of
//   them. The pots at the bar stand in front of the two outer columns (x -8 and 7).
// - The palm well beside planter PW stands at (-10.9, -8.05), 0.25 m north of the plan's place (Vegetation.h,
//   kPalmWells): 1.2 m of paving are clear between its kerb and PW's north-west corner (0.95 m before).
// - The wells' kerbs are of the planters' build (a ring of rendered wall under a limestone coping, 0.30 m high,
//   the coping's nose on the well's radius of 1.35 m), with a course of the paving's bands around each.
// - A course of the paving's bands along x (at the foot and the head of F2, F3 and F6, and along the planter walls
//   that run east-west) is 0.375 m deep or ends on the next line of the field's 0.5 m rows, where less than 0.2 m
//   of a row would be left between them: at most 0.5 m deep. The courses along z and the curved ones are 0.375 m.
// - Garden bed 1 (unchanged, as the plan has it) leaves 0.71 m of paving between its kerb (x -7.2) and the pool's
//   grate (x -6.49): 1.2 m from the water's edge there, where the plan asks for 2.4 m around the pool.
// - The eye walks no farther into the bar than the front edge of its counter (z -20.70) and not through its side
//   screens or its front columns (Architecture.h, kBarKeepOut).
// - The broadleaf trees and shrubs of the old garden that would reach over a wall of the court are planted
//   smaller (0.8 or 0.64 of their size) or left out, by the rule of the garden's infill (Vegetation.cpp,
//   clearOfCourt): 7 are smaller and 1 is left out, and every other plant stands as it stood.

#include "shaders/CourtLevels.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <vector>

namespace squall::court {

// The floors (y) and the steps between them.
inline constexpr float kDeck = SQUALL_LEVEL_DECK, kTerrace = SQUALL_LEVEL_TERRACE, kNorth = SQUALL_LEVEL_NORTH,
                       kGarden = SQUALL_LEVEL_GARDEN;
inline constexpr float kRise = SQUALL_STEP_RISE, kTread = SQUALL_STEP_TREAD;

// The outline: the line of the retaining wall, counter-clockwise seen from above, from the south-west corner. A
// stepped T: the wide bar terrace, the narrower pool deck, the still narrower north terrace.
inline constexpr std::array<glm::vec2, 12> kOutline{{{-SQUALL_TERRACE_HALF_WIDTH, SQUALL_COURT_SOUTH},
                                                     {SQUALL_TERRACE_HALF_WIDTH, SQUALL_COURT_SOUTH},
                                                     {SQUALL_TERRACE_HALF_WIDTH, SQUALL_TERRACE_EDGE},
                                                     {SQUALL_DECK_EAST, SQUALL_TERRACE_EDGE},
                                                     {SQUALL_DECK_EAST, SQUALL_DECK_NORTH},
                                                     {SQUALL_NORTH_HALF_WIDTH, SQUALL_DECK_NORTH},
                                                     {SQUALL_NORTH_HALF_WIDTH, SQUALL_COURT_NORTH},
                                                     {-SQUALL_NORTH_HALF_WIDTH, SQUALL_COURT_NORTH},
                                                     {-SQUALL_NORTH_HALF_WIDTH, SQUALL_DECK_NORTH},
                                                     {SQUALL_DECK_WEST, SQUALL_DECK_NORTH},
                                                     {SQUALL_DECK_WEST, SQUALL_TERRACE_EDGE},
                                                     {-SQUALL_TERRACE_HALF_WIDTH, SQUALL_TERRACE_EDGE}}};

// The three levels as rectangles from a low to a high corner (x, z), from south to north. Together they are the
// outline's inside; the bay and the flights are cut into the terrace and the north terrace (floorAt has them).
struct Band {
    glm::vec2 low, high;
    float floor;
};
inline constexpr std::array<Band, 3> kBands{
    {{{-SQUALL_TERRACE_HALF_WIDTH, SQUALL_COURT_SOUTH}, {SQUALL_TERRACE_HALF_WIDTH, SQUALL_TERRACE_EDGE}, kTerrace},
     {{SQUALL_DECK_WEST, SQUALL_TERRACE_EDGE}, {SQUALL_DECK_EAST, SQUALL_DECK_NORTH}, kDeck},
     {{-SQUALL_NORTH_HALF_WIDTH, SQUALL_DECK_NORTH}, {SQUALL_NORTH_HALF_WIDTH, SQUALL_COURT_NORTH}, kNorth}}};

// The height of the court's floor at a place: a level, a tread of a flight or, outside the outline, the garden's
// soil (squallFloor of shaders/CourtLevels.h). What stands on the floor is not in it.
float floorAt(glm::vec2 xz);
// Whether a place lies inside the outline or on it (exactly where floorAt gives a floor of the court). With an
// inset (m, from -3 to 3): inside the outline moved inward by it, so at least that far from the wall's line; a
// negative inset moves the outline outward, into the garden.
bool inside(glm::vec2 xz, float inset = 0.0f);
// The place itself where it lies inside the outline moved inward by `inset` (m, from -3 to 3), else the nearest
// place that does: where a walking eye may stand.
glm::vec2 clampEye(glm::vec2 xz, float inset);

// A flight of steps, recessed into its upper level: risers of kRise with treads of kTread between them. Riser 0
// stands on the upper level's edge line; behind the last riser lies the upper floor.
struct Flight {
    const char* id;
    int risers;
    float lower, upper; // the floors it joins
    bool curved;
    // A straight flight: riser 0's face runs from a to b (the cheeks), and the flight goes `into` the upper level
    // (a unit vector).
    glm::vec2 a, b, into;
    // The curved flight F1: the risers are arcs about `centre`, riser 0 at `radius` and each next one kTread
    // farther out, south of the centre between the cheek lines x = centre.x -+ halfWidth.
    glm::vec2 centre;
    float radius, halfWidth;

    // How far behind riser 0's line riser k stands (m), and the height of the tread behind riser k.
    constexpr float riser(int k) const { return kTread * float(k); }
    constexpr float tread(int k) const { return k + 1 < risers ? lower + kRise * float(k + 1) : upper; }
};
inline constexpr std::array<Flight, 4> kFlights{{{"F1",
                                                  SQUALL_TERRACE_RISERS,
                                                  kDeck,
                                                  kTerrace,
                                                  true,
                                                  {},
                                                  {},
                                                  {},
                                                  {SQUALL_BAY_CENTRE},
                                                  SQUALL_BAY_RADIUS,
                                                  SQUALL_BAY_HALF_WIDTH},
                                                 {"F2",
                                                  SQUALL_TERRACE_RISERS,
                                                  kDeck,
                                                  kTerrace,
                                                  false,
                                                  {SQUALL_F2_WEST, SQUALL_TERRACE_EDGE},
                                                  {SQUALL_F2_EAST, SQUALL_TERRACE_EDGE},
                                                  {0, -1},
                                                  {},
                                                  0,
                                                  0},
                                                 {"F3",
                                                  SQUALL_TERRACE_RISERS,
                                                  kDeck,
                                                  kTerrace,
                                                  false,
                                                  {SQUALL_F3_WEST, SQUALL_TERRACE_EDGE},
                                                  {SQUALL_F3_EAST, SQUALL_TERRACE_EDGE},
                                                  {0, -1},
                                                  {},
                                                  0,
                                                  0},
                                                 {"F6",
                                                  SQUALL_NORTH_RISERS,
                                                  kDeck,
                                                  kNorth,
                                                  false,
                                                  {-SQUALL_F6_HALF_WIDTH, SQUALL_DECK_NORTH},
                                                  {SQUALL_F6_HALF_WIDTH, SQUALL_DECK_NORTH},
                                                  {0, 1},
                                                  {},
                                                  0,
                                                  0}}};

// The planters: masonry walls kPlanterWall thick under a limestone coping kCopingWidth wide and kCoping thick; the
// soil lies kSoilDrop under the coping.
inline constexpr float kPlanterWall = 0.22f, kCopingWidth = 0.30f, kCoping = 0.06f, kSoilDrop = 0.08f;
// What a planter's hedge is clipped to: none, medium (its top kMediumHedgeTop above the deck) or tall
// (kTallHedge of hedge above the wall's top, at least 2.2 m above the floor it faces).
enum class Hedge { None, Medium, Tall };
inline constexpr float kMediumHedgeTop = 1.70f, kTallHedge = 1.80f;
struct Planter {
    const char* id;
    glm::vec2 low, high;         // its extent (x, z), the walls' outer faces
    float wallTop;               // y of the coping's top
    float floor;                 // y of the lowest court floor it stands on: the foot of its walls
    std::array<Hedge, 2> hedges; // the classes of its hedge runs (kHedgeRuns has the runs), None where it has fewer
    bool flowers;                // planted with flowers (a hedged one: at the hedge's foot, in a front row)
    float bastion;               // the radius of a round bastion of the same height about `bastionCentre`, or 0
    glm::vec2 bastionCentre;

    // y of the soil's surface.
    constexpr float soil() const { return wallTop - kCoping - kSoilDrop; }
};
// PW and PE flank the bay's steps (festoon masts 1 and 2 and the palms of well 1 stand in them). TW and TE edge the
// terrace toward the deck. W1, S1, S2 and E0 are the terrace's boundary, ED, WD, NDW and NDE the deck's (ED's
// bastion holds the palms of well 3), NFW and NFE edge the north terrace toward the deck, and NW, NE and NN are its
// boundary.
inline constexpr std::array<Planter, 17> kPlanters{{
    {"PW", {-11.0f, -15.2f}, {-6.2f, -10.6f}, 0.57f, kDeck, {Hedge::None, Hedge::None}, true, 0, {}},
    {"PE", {6.2f, -15.2f}, {11.0f, -10.6f}, 0.57f, kDeck, {Hedge::None, Hedge::None}, true, 0, {}},
    {"TW", {-22.94f, -13.7f}, {-15.0f, -12.5f}, 0.84f, kDeck, {Hedge::Tall, Hedge::Medium}, true, 0, {}},
    {"TE", {16.5f, -13.7f}, {22.94f, -12.5f}, 0.84f, kDeck, {Hedge::Medium, Hedge::Tall}, true, 0, {}},
    {"W1", {-22.94f, -24.94f}, {-21.74f, -13.7f}, 0.84f, kTerrace, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"S1", {-21.74f, -24.94f}, {-8.6f, -23.74f}, 0.84f, kTerrace, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"S2", {7.6f, -24.94f}, {21.74f, -23.74f}, 0.84f, kTerrace, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"E0", {21.74f, -24.94f}, {22.94f, -13.7f}, 0.84f, kTerrace, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"ED", {19.8f, -12.5f}, {21.0f, 14.5f}, 0.45f, kDeck, {Hedge::Medium, Hedge::Medium}, true, 1.75f, {19.7f, -3.6f}},
    {"WD", {-18.0f, -12.5f}, {-16.4f, 14.5f}, 0.45f, kDeck, {Hedge::Medium, Hedge::None}, true, 0, {}},
    {"NDW", {-18.0f, 13.3f}, {-13.0f, 14.5f}, 0.45f, kDeck, {Hedge::Medium, Hedge::None}, false, 0, {}},
    {"NDE", {13.0f, 13.3f}, {21.0f, 14.5f}, 0.45f, kDeck, {Hedge::Medium, Hedge::None}, false, 0, {}},
    {"NFW", {-13.0f, 14.5f}, {-3.5f, 15.6f}, 0.83f, kDeck, {Hedge::None, Hedge::None}, true, 0, {}},
    {"NFE", {3.5f, 14.5f}, {13.0f, 15.6f}, 0.83f, kDeck, {Hedge::None, Hedge::None}, true, 0, {}},
    {"NW", {-13.0f, 15.6f}, {-11.8f, 21.94f}, 1.10f, kNorth, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"NE", {11.8f, 15.6f}, {13.0f, 21.94f}, 1.10f, kNorth, {Hedge::Tall, Hedge::None}, false, 0, {}},
    {"NN", {-11.8f, 20.74f}, {11.8f, 21.94f}, 1.10f, kNorth, {Hedge::Tall, Hedge::None}, false, 0, {}},
}};

// A straight run of hedge in a planter: a clipped block along the line from a to b (x, z), width() across, from
// the soil at base() up to top() (y). `left` and `right` say whether a camera inside the court can see the face on
// that hand when going from a to b, seen from above (going east, the left face looks north), and endA and endB
// whether it can see the run's ends (an end against a lower run or a pier shows above it). A face that looks out
// of the court and an end that stands against another run's side are not seen and need no finish.
inline constexpr float kTallHedgeWidth = 0.90f, kMediumHedgeWidth = 0.80f;
struct HedgeRun {
    int planter; // index into kPlanters
    Hedge kind;
    glm::vec2 a, b;
    bool left, right, endA, endB;

    constexpr const Planter& in() const { return kPlanters[static_cast<std::size_t>(planter)]; }
    constexpr float width() const { return kind == Hedge::Tall ? kTallHedgeWidth : kMediumHedgeWidth; }
    constexpr float base() const { return in().soil(); }
    constexpr float top() const { return kind == Hedge::Tall ? in().wallTop + kTallHedge : kMediumHedgeTop; }
};
inline constexpr std::array<HedgeRun, 16> kHedgeRuns{{
    // The terrace's boundary: W1, S1, S2, E0.
    {4, Hedge::Tall, {-22.34f, -24.79f}, {-22.34f, -13.55f}, false, true, false, false},
    {5, Hedge::Tall, {-21.89f, -24.34f}, {-8.75f, -24.34f}, true, false, false, true},
    {6, Hedge::Tall, {7.75f, -24.34f}, {21.89f, -24.34f}, true, false, true, false},
    {7, Hedge::Tall, {22.34f, -24.79f}, {22.34f, -13.55f}, true, false, false, false},
    // TW from the west: tall where it is the court's boundary, medium along the deck up to the pier of F2.
    {2, Hedge::Tall, {-22.79f, -13.10f}, {-18.0f, -13.10f}, true, true, false, true},
    {2, Hedge::Medium, {-18.0f, -13.10f}, {-15.45f, -13.10f}, true, true, false, true},
    // TE from the pier of F3: medium along the deck, tall where it is the boundary.
    {3, Hedge::Medium, {16.95f, -13.10f}, {21.0f, -13.10f}, true, true, true, false},
    {3, Hedge::Tall, {21.0f, -13.10f}, {22.79f, -13.10f}, true, true, true, false},
    // The deck's boundary: WD's back row, NDW, NDE, and ED south and north of its bastion.
    {9, Hedge::Medium, {-17.45f, -12.70f}, {-17.45f, 13.50f}, true, true, false, false},
    {10, Hedge::Medium, {-17.85f, 13.90f}, {-13.15f, 13.90f}, true, true, true, true},
    {11, Hedge::Medium, {13.15f, 13.90f}, {20.85f, 13.90f}, true, true, true, true},
    {8, Hedge::Medium, {20.40f, -12.70f}, {20.40f, -5.20f}, true, true, false, true},
    {8, Hedge::Medium, {20.40f, -2.00f}, {20.40f, 13.50f}, true, true, true, false},
    // The north terrace's boundary: NW, NN, NE.
    {14, Hedge::Tall, {-12.40f, 15.75f}, {-12.40f, 21.79f}, true, true, true, false},
    {16, Hedge::Tall, {-11.95f, 21.34f}, {11.95f, 21.34f}, false, true, false, false},
    {15, Hedge::Tall, {12.40f, 15.75f}, {12.40f, 21.79f}, true, true, true, false},
}};

// The stone piers at the heads of F2, F3 and F6, one on each side: kPier square, from the upper floor at `base`
// up to `top` (the top of the coping cap, 0.95 m above the floor). A lantern stands on each (kLanterns).
struct Pier {
    glm::vec3 base;
    float top;
};
inline constexpr float kPier = 0.45f;
inline constexpr std::array<Pier, 6> kPiers{{{{-15.21f, kTerrace, -13.49f}, kTerrace + 0.95f},
                                             {{-10.79f, kTerrace, -13.49f}, kTerrace + 0.95f},
                                             {{10.79f, kTerrace, -13.49f}, kTerrace + 0.95f},
                                             {{16.71f, kTerrace, -13.49f}, kTerrace + 0.95f},
                                             {{-3.725f, kNorth, 16.165f}, kNorth + 0.95f},
                                             {{3.725f, kNorth, 16.165f}, kNorth + 0.95f}}};

// Free-standing walls of the planters' build (kPlanterWall thick under the same coping) that hold no soil: its
// outer face runs from a to b (x, z) and the wall stands on the left of that way, seen from above; `top` is y of the
// coping's top and `floor` y of the court's floor behind it. SP is the parapet on the terrace's south edge behind
// the pavilion, between the ends of S1 and S2 (its outer face is the retaining wall). F6W and F6E lead from the
// north corners of NFW and NFE at the cheeks of F6 to the piers at its head; their outer faces look onto the
// flight's top tread.
struct Wall {
    const char* id;
    glm::vec2 a, b;
    float top, floor;
};
inline constexpr std::array<Wall, 3> kWalls{{{"SP", {-8.6f, -24.94f}, {7.6f, -24.94f}, 0.84f, kTerrace},
                                             {"F6W", {-3.5f, 15.6f}, {-3.5f, 15.94f}, 0.83f, kNorth},
                                             {"F6E", {3.5f, 15.94f}, {3.5f, 15.6f}, 0.83f, kNorth}}};

// The lanterns (a bronze frame, glass, a candle's glow): where each one's foot stands. About kLantern square and
// kLanternHeight high to the top of its cap, the flame kLanternFlame over the foot. The first six stand on the
// piers in kPiers' order, two on the deck at the foot of F1 before the planters' corners, two on the bar's floor
// at the feet of the two middle columns of its front.
inline constexpr float kLantern = 0.24f, kLanternHeight = 0.46f, kLanternFlame = 0.17f;
inline constexpr std::array<glm::vec3, 10> kLanterns{{{-15.21f, kTerrace + 0.95f, -13.49f},
                                                      {-10.79f, kTerrace + 0.95f, -13.49f},
                                                      {10.79f, kTerrace + 0.95f, -13.49f},
                                                      {16.71f, kTerrace + 0.95f, -13.49f},
                                                      {-3.725f, kNorth + 0.95f, 16.165f},
                                                      {3.725f, kNorth + 0.95f, 16.165f},
                                                      {-5.30f, kDeck, -10.20f},
                                                      {5.30f, kDeck, -10.20f},
                                                      {-3.0f, kTerrace, -17.25f},
                                                      {2.0f, kTerrace, -17.25f}}};

// The terracotta pots with flowering plants, in three sizes: the rim's outer radius (the pot's widest), the
// foot's radius, the rim's height over the floor and how far under the rim the soil lies.
enum class PotSize { Small, Medium, Large };
struct PotForm {
    float rim, foot, height, soil;
};
inline constexpr std::array<PotForm, 3> kPotForms{
    {{0.20f, 0.125f, 0.34f, 0.035f}, {0.28f, 0.175f, 0.48f, 0.04f}, {0.37f, 0.23f, 0.62f, 0.05f}}};
struct Pot {
    glm::vec3 base; // the middle of its foot, on the floor
    PotSize size;

    constexpr const PotForm& form() const { return kPotForms[static_cast<std::size_t>(size)]; }
    // y of the rim's top and of the soil in it.
    constexpr float rim() const { return base.y + form().height; }
    constexpr float soil() const { return rim() - form().soil; }
};
// In groups, clear of the walking lines: at the foot of F1 before the corners of PW (three) and PE (two), in
// front of the bar's outer columns (two and two), at the cabana's two west corners and on the north terrace beside
// the piers of F6 (two west, one east).
inline constexpr std::array<Pot, 14> kPots{{{{-5.72f, kDeck, -10.86f}, PotSize::Large},
                                            {{-5.02f, kDeck, -10.98f}, PotSize::Medium},
                                            {{-5.80f, kDeck, -10.22f}, PotSize::Small},
                                            {{5.70f, kDeck, -10.88f}, PotSize::Large},
                                            {{5.84f, kDeck, -10.16f}, PotSize::Medium},
                                            {{-7.98f, kTerrace, -17.06f}, PotSize::Large},
                                            {{-7.26f, kTerrace, -17.22f}, PotSize::Medium},
                                            {{7.00f, kTerrace, -17.06f}, PotSize::Large},
                                            {{6.28f, kTerrace, -17.24f}, PotSize::Medium},
                                            {{14.62f, kDeck, 4.32f}, PotSize::Large},
                                            {{14.62f, kDeck, -1.30f}, PotSize::Medium},
                                            {{-4.45f, kNorth, 16.20f}, PotSize::Large},
                                            {{-5.06f, kNorth, 16.02f}, PotSize::Small},
                                            {{4.42f, kNorth, 16.16f}, PotSize::Medium}}};

// The pergola on the north terrace: timber posts kPergolaPost square at these x and z, each on a stone foot
// kPergolaFoot square, the underside of its beams kPergolaUnderside (y). The beams run along x, a pair at each row
// of posts; the rafters lie across them along z. No roof.
inline constexpr float kPergolaPost = 0.16f, kPergolaFoot = 0.26f, kPergolaUnderside = kNorth + 2.45f;
inline constexpr std::array<float, 4> kPergolaPostX{-5.6f, -1.9f, 1.9f, 5.6f};
inline constexpr std::array<float, 2> kPergolaPostZ{16.55f, 20.2f};

// A static solid of the court for the floats' physics: a box or an upright cylinder.
struct Solid {
    enum class Shape { Box, Cylinder };
    // What it stands for, so that a reader can leave a kind out or count them.
    enum class Kind { Floor, Step, Planter, Hedge, Pier, Post, Fitting };
    Shape shape = Shape::Box;
    Kind kind = Kind::Fitting;
    glm::vec3 centre{};    // the middle of the box, or of the cylinder's axis
    glm::vec3 half{};      // a box: half its sizes along its own x, y and z; a cylinder: (radius, half height, radius)
    float yaw = 0.0f;      // a box is turned by this angle about +y (rad, right-handed: glm::angleAxis(yaw, +y))
    float friction = 0.8f; // 0.8 for stone and what stands on it, 0.2 for glazed tiles and wet steel
};
// A box from a low to a high corner.
Solid box(Solid::Kind kind, glm::vec3 low, glm::vec3 high, float friction = 0.8f);
// A box in a frame at `origin` turned by `yaw` about +y, from `low` to `high` in that frame.
Solid turnedBox(Solid::Kind kind, glm::vec3 origin, float yaw, glm::vec3 low, glm::vec3 high, float friction = 0.8f);
// An upright cylinder that stands on `base`.
Solid post(Solid::Kind kind, glm::vec3 base, float radius, float height, float friction = 0.8f);

// The court's static solids: the raised floors of the terrace and the north terrace (from kSolidFoot up; the
// deck's own slab with the pool's basin in it is not here), one for each tread of each flight, each planter up to
// its wall's top (and ED's bastion), the free-standing walls, each hedge run above its planter (Kind::Hedge), the piers
// and the pergola's posts, and then what the bar's fitting-out, the props and the terrace sets add (barSolids,
// propsSolids, terraceSetSolids). The kerbs of the palms' wells are the floats' own bodies (Floats.cpp, from
// Vegetation.h).
inline constexpr float kSolidFoot = -0.5f;
std::vector<Solid> solids();

} // namespace squall::court
