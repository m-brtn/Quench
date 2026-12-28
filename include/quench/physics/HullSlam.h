#pragma once

#include <quench/physics/BoatDynamics.h>

#include <array>
#include <cstdint>
#include <functional>

namespace quench {

// Where and how hard a hull's bottom strikes the water: a landing after a jump, a bow that drops into a trough, a
// chine that falls onto a wave. For the water it throws aside, its sound and what shakes on board. Calm running and
// slow heaving give nothing.
//
// The bottom is taken as a V at four stations along the hull, each side by itself. While such a section goes in, from
// the touch of its keel until its chine is under, it pushes the water out sideways as a jet (H. Wagner, 1932): by as
// much water as the wetted width sinks through, and the faster the harder they meet.
//
// One per hull. Call step once per physics tick with the state of the body. It applies no force: the hull's own model
// (BoatDynamics, Buoyancy) already has it.
class HullSlam {
public:
    struct Hull {
        glm::vec3 centre{}; // centre of the design waterplane, from the centre of mass (+X starboard, +Y up, -Z bow)
        float length = 6.f, beam = 2.f, draft = .35f;
        float deadrise = .35f; // rad: the angle of the V to the level
    };
    struct Impact {
        std::uint32_t count = 0; // of this side's blows so far. A new number is a new blow
        bool running = false;    // the bottom is still going in: the fields below grow
        float age = 0.f;         // s since it began
        float speed = 0.f;       // m/s at which the bottom and the water met
        float volume = 0.f;      // m³ of water pushed aside
        glm::vec3 place{};       // world: the middle of the struck line, at the chine and on the water
        float halfLength = 0.f;  // m of that line along the hull, to each side of `place`
    };
    // Below `quiet` m/s bottom and water part softly. Above `hard` every litre counts.
    static constexpr float quiet = 1.6f, hard = 2.6f;

    // Port, starboard. `waterAt` as in BoatDynamics::step.
    const std::array<Impact, 2>& step(float dt, const Hull& hull, const BoatDynamics::Motion& body,
                                      const std::function<Buoyancy::Water(glm::vec3)>& waterAt);
    const std::array<Impact, 2>& sides() const { return m_sides; }
    // After a jump of the body to another place. The count goes on.
    void reset();

private:
    struct Sum {
        float volume = 0.f, energy = 0.f, peak = 0.f, spent = 0.f;
        glm::vec3 place{};
        float along = 0.f, spread = 0.f;
    };
    std::array<Impact, 2> m_sides{};
    std::array<Sum, 2> m_sums{};
};

} // namespace quench
