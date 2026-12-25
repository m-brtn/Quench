#pragma once

#include <quench/physics/Buoyancy.h>

#include <glm/gtc/quaternion.hpp>

#include <vector>

namespace quench {

// Compose a craft from independent displacement hulls, foils, sails and drives.
// SI, radians, +X starboard, +Y up, -Z bow. All stations relative to the centre of mass.
// One instance per boat. Step once per physics tick and apply the result at the COM.
// The host integrates gravity, contacts and the resulting motion of the rigid body.
struct BoatDynamics {
    struct Hull {
        glm::vec3 centre{}; // centre of the design waterplane
        float length = 6.f, beam = 2.f, draft = .35f;
        float dragArea = .04f; // effective axial Cd A (m²)
        // m/s for full dynamic lift, zero for displacement. Below about a third of it, and at any speed without it, the
        // hull resists drift and turning as a ship's does: in proportion to its way, and hardly at all at rest.
        float planingSpeed = 0.f;
        float share = 1.f; // relative displacement
    };
    struct Foil {
        glm::vec3 centre{};
        float area = 0.f;
        float helm = 0.f; // steering lock, zero for a fixed keel
    };
    struct Sail {
        glm::vec3 centre{}; // centre of effort
        float area = 0.f;
        float maxSheet = 1.4f;
        float incidence = .27f;
        float arm = 0.f;   // distance aft of mast or stay at this height when centred
        float sheet = 0.f; // signed boom angle, positive to port
    };
    enum class Propulsion { Propeller, Waterjet };
    struct Drive {
        Propulsion type = Propulsion::Propeller;
        glm::vec3 outlet{}, intake{};
        float thrust = 0.f;                     // propeller static thrust (N)
        float freeSpeed = 5.f;                  // propeller advance speed at zero thrust
        float helm = 0.f;                       // steering lock
        float diameter = .155f, jetSpeed = 0.f; // propeller or nozzle diameter, static exit speed
        // Waterjet: shaft speed of an idling engine, as a share of full. Without demand the bucket then balances the
        // jet, so that the boat gathers no way and the nozzle still steers. Zero stops the pump.
        float idle = 0.f;
        // Waterjet: the reverse bucket rides on the steering nozzle and turns with it. Going astern the stern then
        // follows the helm, as with an outboard, and an idling jet steers only a boat that has way on. False: the
        // bucket stays with the hull, and the bow follows the helm ahead, astern and in neutral.
        bool gateSteers = false;
        float command = 0.f;           // independent signed demand [-1,1]
        float rpm = 0.f, bucket = 0.f; // normalised shaft speed on demand and reverse deployment
        float load = 0.f;              // signed axial thrust (N) on the last tick
        // Before the reverse bucket and intake momentum. Distinguish a
        // working pump at zero net thrust from an idle or dry intake.
        float exitSpeed = 0.f, massFlow = 0.f; // waterjet, m/s and kg/s on the last tick
    };
    struct Motion {
        glm::vec3 position{};
        glm::quat rotation{1, 0, 0, 0};
        glm::vec3 velocity{}, angular{}; // world frame
    };
    struct Control {
        float helm = 0.f;         // [-1,1], positive turns to starboard
        float canvas = 1.f;       // [0,1], zero douses all sails, independent of drive demand
        float sheetLimit = 1.57f; // tighten the automatic trim
        float balance = 0.f;      // transverse shift of supported weight in metres, +X starboard
    };
    struct Loads {
        glm::vec3 force{}, torque{};   // world, includes all components
        glm::vec3 air{}, propulsion{}; // subsets, world
    };
    float mass = 1000.f;
    std::vector<Hull> hulls;
    std::vector<Foil> foils;
    std::vector<Sail> sails;
    std::vector<Drive> drives;

    // wind is a velocity towards the downwind direction. Sample the water at each station: its height, the current and,
    // in velocity.y, how fast the surface rises there. Without that a hull follows only the slopes it runs over.
    Loads step(float dt, const Motion& body, const Control& controls, glm::vec3 wind,
               const std::function<Buoyancy::Water(glm::vec3)>& waterAt);
};

} // namespace quench
