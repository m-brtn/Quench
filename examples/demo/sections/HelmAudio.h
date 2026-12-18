#pragma once

#include <cmath>
#include <quench/audio/EngineSynth.h>
#include <quench/audio/WaterFlow.h>

#include <array>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <memory>

namespace demo {

// Acoustic estimates for the three playable boats in the Water demo.
struct HelmAudio {
    static constexpr float waterGain = .8f;
    // The throttle is a momentary thrust command. Use speed through the water
    // to model the engine coming up to speed under load, with reserve for a faster run.
    static float sportRpm(float load, float speed) {
        const float knots = speed / .514444f;
        const float underWay = glm::min(3500.f, 1450.f + 59.5f * knots);
        return glm::mix(650.f, underWay, load);
    }
    enum class Hull { Outboard, Sport, Yacht };

    // Acoustic profiles for the in-game drives. Pitch estimates affect sound only.
    static quench::audio::EngineProfile profile(Hull kind, unsigned side, float shaftMax) {
        using Profile = quench::audio::EngineProfile;
        if (kind == Hull::Outboard)
            return {.type = Profile::Type::Marine,
                    .cylinders = 4,
                    .blades = 3,
                    .ratedRpm = 5500.f,
                    .seed = 829u,
                    .ratedPropRpm = shaftMax,
                    .rpmResponse = .23f,
                    .hullResonance = .12f,
                    .washGain = .32f,
                    .exhaustPresence = .15f,
                    .lowPassHz = 3050.f,
                    .propPitch = .62f,
                    .wetExhaust = .9f};
        if (kind == Hull::Yacht)
            return {.type = Profile::Type::Marine,
                    .cylinders = 12,
                    .blades = 5,
                    .ratedRpm = 1950.f,
                    .seed = 173u + side * 336u,
                    .ratedPropRpm = shaftMax,
                    .rpmResponse = .595f,
                    .hullResonance = .74f,
                    .washGain = .31f,
                    .exhaustPresence = .07f,
                    .lowPassHz = 1560.f,
                    .propPitch = 2.85f,
                    .wetExhaust = .46f};
        return {.type = Profile::Type::Marine,
                .cylinders = 6,
                .blades = 3,
                .ratedRpm = 3500.f,
                .seed = 701u + side * 336u,
                .secondaryBlades = 4,
                .ratedPropRpm = shaftMax,
                .rpmResponse = .43f,
                .hullResonance = .52f,
                .washGain = .35f,
                .exhaustPresence = .12f,
                .lowPassHz = 1950.f,
                .propPitch = .70f,
                .wetExhaust = .75f};
    }

    struct Side {
        std::shared_ptr<quench::audio::EngineSynth> motor;
        std::shared_ptr<quench::audio::WaterFlow> flow;
        quench::audio::SoundHandle drive, bow;
        float previous = 0, rate = 0, agitation = 0, cooldown = 0;

        void updateFlow(float depth, float contact, float speed, float dt, Hull hull) {
            const bool sport = hull == Hull::Sport, yacht = hull == Hull::Yacht;
            const float wet = yacht   ? glm::smoothstep(-.65f, .05f, depth)
                              : sport ? glm::smoothstep(-.77f, -.30f, depth)
                                      : contact;
            if (dt > .0001f) {
                const float entry = glm::clamp((depth - previous) / dt, -8.f, 8.f);
                const float last = rate;
                rate += (entry - rate) * (-std::expm1(-dt * 27.f));
                const float activity = glm::smoothstep(.02f, yacht ? .68f : .95f, sport ? rate : std::abs(rate));
                agitation += (activity - agitation) * (-std::expm1(-dt * (activity > agitation ? 14.f : 4.f)));
                cooldown = glm::max(0.f, cooldown - dt);
                const float threshold = yacht ? .15f : .27f;
                if (cooldown == 0.f && last < threshold && rate >= threshold && wet > .08f) {
                    const float run = glm::smoothstep(0.f, yacht ? 4.f : sport ? 12.f : 25.f, speed);
                    flow->splash(wet * (.27f + .26f * run + .52f * glm::smoothstep(threshold, 1.45f, entry)) *
                                 (sport   ? .68f
                                  : yacht ? .56f
                                          : .74f));
                    cooldown = yacht ? .32f : .23f;
                }
            }
            previous = depth;
            flow->setFlow(speed * contact * (sport ? .65f + .35f * agitation : 1.f), wet * agitation);
        }
    };
    std::array<Side, 2> sides;
    Hull current = Hull::Sport;
    void stop(quench::audio::AudioSystem& mix) {
        for (auto& side : sides) {
            if (side.motor) mix.stop(side.drive, .06f);
            if (side.flow) mix.stop(side.bow, .06f);
            side = {};
        }
    }
};

} // namespace demo
