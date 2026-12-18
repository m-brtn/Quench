#pragma once

#include <quench/audio/AudioSystem.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace quench::audio {

// One four-stroke engine and its driven propeller or coaxial pair. Use a distinct seed per engine.
struct EngineProfile {
    enum class Type { Aircraft, Marine };
    Type type = Type::Aircraft;
    unsigned cylinders = 4;
    unsigned blades = 2;
    float ratedRpm = 2650.f;
    std::uint32_t seed = 1;
    unsigned secondaryBlades = 0; // counter-rotating propeller on the same axis
    float ratedPropRpm = 0;       // 0 uses the type default
    float rpmResponse = 0;        // crank time constant in seconds, 0 uses the type default
    float hullResonance = 0;      // 0..1, transmission through the hull and engine enclosure
    float washGain = 1;           // linear gain for wake and propeller spray
    float exhaustPresence = 0;    // 0..1, paired marine exhaust pulses under load
    float lowPassHz = 0;          // final one-pole filter in Hz, 0 retains the default softening
    float propPitch = 0;          // marine advance in m/turn, 0 keeps the original fixed wash
    float wetExhaust = 0;         // 0..1, idle exhaust modulation at an immersed outlet
};

struct EngineInput {
    float rpm = 0;           // crankshaft, 0 stops ignition
    float load = 0;          // 0..1, independent of rpm
    float propRpm = 0;       // propeller shaft RPM, negative for astern
    float airSpeed = 0;      // m/s relative to air
    float waterSpeed = 0;    // m/s along the shaft, negative for astern
    float cabin = 0;         // 0 outside, 1 enclosed
    float propImmersion = 1; // 0..1, wetted fraction of propeller and outlet
};

// Continuous mono generator. Set independent targets on the game thread, then
// use playGenerator with a spatial emitter. Stop the handle when leaving the scene.
class EngineSynth final : public Generator {
public:
    explicit EngineSynth(EngineProfile profile = {});
    ~EngineSynth() override;
    void setInput(const EngineInput& input);
    std::uint32_t generate(float* out, std::uint32_t frames) override;

private:
    struct State;
    std::unique_ptr<State> m_state;
    std::atomic<float> m_rpm{}, m_load{}, m_prop{}, m_air{}, m_water{}, m_cabin{}, m_immersion{1.f};
};

} // namespace quench::audio
