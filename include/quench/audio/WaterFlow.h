#pragma once

#include <quench/audio/AudioSystem.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace quench::audio {

// One wetted region, e.g. a bow shoulder or a float. Use different seeds on
// each side. Size runs from 0 (light float) to 1 (displacement hull).
class WaterFlow final : public Generator {
public:
    // Rolling softens spray and adds overlapping ripples to the steady wash.
    enum class Texture { Open, Rolling };
    // streamGain (0..1) trims sustained pressure and foam independently of splashes.
    // sprayGain (0..1) trims splash hiss while preserving the low impact and bubbles.
    WaterFlow(float size, std::uint32_t seed, float streamGain = 1.f, float sprayGain = 1.f,
              Texture texture = Texture::Open);
    ~WaterFlow() override;
    // Game thread. Flow is speed through water in m/s weighted by immersion.
    // Agitation (0..1) tracks local wave activity, including while stationary.
    void setFlow(float speed, float agitation);
    // Retain the strongest impact (0..1) between audio callbacks.
    void splash(float strength);
    std::uint32_t generate(float* out, std::uint32_t frames) override;

private:
    struct State;
    std::unique_ptr<State> m_state;
    std::atomic<float> m_speed{}, m_agitation{}, m_hit{};
};

} // namespace quench::audio
